// cry_exposure - host-call exposure matrix for the built Cry.vst3 (incident
// investigation).  Each case drives the real bundle with a host behaviour a DAW
// may legally or illegally produce and checks the output for: non-finite values,
// samples above a bound, and *stale host content* (the host's output buffers are
// pre-filled with a full-scale 15 kHz sine before every call, so any output
// sample the plug-in leaves unwritten shows up as that tone).
//
//   cry_exposure BUNDLE
//
// Output: one line per case, "PASS"/"FAIL" plus numbers.  Null sink only.
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include <cmath>
#include <numbers>
#include <cstdio>
#include <functional>
#include <limits>
#include <string>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {
int gFail = 0;
constexpr double kFs = 48000.0;
constexpr int kMax = 512;

struct Inst {
    IPtr<PlugProvider> provider;
    IPtr<IComponent> comp;
    FUnknownPtr<IAudioProcessor> proc;
    HostProcessData data;
    ParameterChanges changes;
    int latency = 0;
    bool open(VST3::Hosting::Module::Ptr& m, int32 sampleSize = kSample32) {
        for (auto& ci : m->getFactory().classInfos())
            if (ci.category() == kVstAudioEffectClass) { provider = owned(new PlugProvider(m->getFactory(), ci, true)); break; }
        if (!provider || !provider->initialize()) return false;
        comp = provider->getComponentPtr();
        proc = FUnknownPtr<IAudioProcessor>(comp);
        SpeakerArrangement arr = SpeakerArr::kStereo;
        proc->setBusArrangements(&arr, 1, &arr, 1);
        ProcessSetup setup{kRealtime, sampleSize, kMax, kFs};
        proc->setupProcessing(setup);
        comp->activateBus(kAudio, kInput, 0, true);
        comp->activateBus(kAudio, kOutput, 0, true);
        comp->setActive(true);
        latency = int(proc->getLatencySamples());
        data.prepare(*comp, 8192, sampleSize);
        data.inputParameterChanges = &changes;
        proc->setProcessing(true);
        return true;
    }
    void close() { proc->setProcessing(false); comp->setActive(false); data.unprepare(); }
};

struct Stats { double maxAbs = 0; long nonfinite = 0; long stale = 0; double hfCorr = 0; };

double staleSine(int64_t n) { return 0.999 * std::sin(2 * std::numbers::pi * 15000.0 * double(n) / kFs); }

// Run `blocks` calls. prep(callIndex, n) may change the call (channel counts, pointers...)
Stats run(Inst& a, int64_t total, std::function<int(int64_t)> blockLen,
          std::function<void(int64_t, int, Inst&)> prep, double pitchNorm = 0.5, bool hold = true,
          std::function<float(int64_t, int)> input = nullptr) {
    Stats s;
    int64_t pos = 0, call = 0;
    while (pos < total) {
        const int n = int(std::min<int64_t>(blockLen(call), total - pos));
        a.changes.clearQueue();
        if (call == 0) {
            int32 idx = 0;
            if (auto* q = a.changes.addParameterData(0, idx)) { int32 pi; q->addPoint(0, pitchNorm, pi); }
            if (auto* q = a.changes.addParameterData(1, idx)) { int32 pi; q->addPoint(0, hold ? 1.0 : 0.0, pi); }
        }
        a.data.numSamples = n;
        a.data.inputs[0].numChannels = 2; a.data.outputs[0].numChannels = 2;
        for (int c = 0; c < 2; ++c) {
            float* i = a.data.inputs[0].channelBuffers32[c];
            float* o = a.data.outputs[0].channelBuffers32[c];
            for (int k = 0; k < n; ++k) {
                const int64_t g = pos + k;
                i[k] = input ? input(g, c) : float(0.25 * std::sin(2 * std::numbers::pi * 220.0 * g / kFs + c));
                o[k] = float(staleSine(g));   // host garbage: whatever the buffer held before
            }
        }
        float* savedIn[2] = {a.data.inputs[0].channelBuffers32[0], a.data.inputs[0].channelBuffers32[1]};
        const int32 savedNumIn = a.data.numInputs;
        if (prep) prep(call, n, a);
        a.proc->process(a.data);
        a.data.inputs[0].channelBuffers32[0] = savedIn[0]; a.data.inputs[0].channelBuffers32[1] = savedIn[1];
        a.data.numInputs = savedNumIn;
        for (int c = 0; c < 2; ++c) {
            const float* o = a.data.outputs[0].channelBuffers32[c];
            if (!o) continue;
            int run = 0;   // a stale buffer matches the pre-fill on consecutive samples; chance matches do not
            for (int k = 0; k < n; ++k) {
                const double y = o[k];
                if (!std::isfinite(y)) { ++s.nonfinite; run = 0; continue; }
                s.maxAbs = std::max(s.maxAbs, std::abs(y));
                if (y != 0.0 && std::abs(y - staleSine(pos + k)) < 1e-6) { if (++run == 4) s.stale += 4; else if (run > 4) ++s.stale; }
                else run = 0;
            }
        }
        pos += n; ++call;
    }
    return s;
}

void report(const char* name, const Stats& s, double bound = 1.0) {
    const bool ok = s.nonfinite == 0 && s.stale == 0 && s.maxAbs <= bound;
    if (!ok) ++gFail;
    std::printf("%-58s %s  maxAbs=%.4f nonfinite=%ld staleHostSamples=%ld\n", name, ok ? "PASS" : "FAIL", s.maxAbs, s.nonfinite, s.stale);
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::string err;
    auto module = VST3::Hosting::Module::create(argv[1], err);
    if (!module) { std::printf("cannot load: %s\n", err.c_str()); return 1; }
    PluginContextFactory::instance().setPluginContext(new HostApplication);
    const int64_t T = int64_t(kFs * 2);
    auto fixed = [](int64_t) { return 512; };

    { Inst a; a.open(module); report("baseline 512 blocks, pitch 0, HOLD", run(a, T, fixed, nullptr)); a.close(); }
    { Inst a; a.open(module); report("output wider than input (in 1 ch, out 2 ch)", run(a, T, fixed, [](int64_t, int, Inst& i) { i.data.inputs[0].numChannels = 1; })); a.close(); }
    { Inst a; a.open(module); report("input with 0 channels, out 2 ch", run(a, T, fixed, [](int64_t, int, Inst& i) { i.data.inputs[0].numChannels = 0; })); a.close(); }
    { Inst a; a.open(module); report("numInputs = 0 (input bus missing), out 2 ch", run(a, T, fixed, [](int64_t, int, Inst& i) { i.data.numInputs = 0; })); a.close(); }
    { Inst a; a.open(module); report("block larger than maxSamplesPerBlock (4096 > 512)", run(a, T, [](int64_t) { return 4096; }, nullptr)); a.close(); }
    { Inst a; a.open(module); report("interleaved zero-sample calls", run(a, T, [](int64_t c) { return (c % 3 == 1) ? 0 : 333; }, nullptr)); a.close(); }
    { Inst a; a.open(module);
      report("in-place buffers (output pointer == input pointer)", run(a, T, fixed, [](int64_t, int n, Inst& i) {
          for (int c = 0; c < 2; ++c) { float* o = i.data.outputs[0].channelBuffers32[c]; const float* in = i.data.inputs[0].channelBuffers32[c]; for (int k = 0; k < n; ++k) o[k] = in[k]; i.data.inputs[0].channelBuffers32[c] = o; }
      })); a.close(); }
    { Inst a; a.open(module);
      report("setProcessing off/on every 37 calls", run(a, T, fixed, [](int64_t call, int, Inst& i) { if (call % 37 == 36) { i.proc->setProcessing(false); i.proc->setProcessing(true); } })); a.close(); }
    { Inst a; a.open(module);
      report("NaN/Inf bursts in the input", run(a, T, fixed, nullptr, 0.5, true, [](int64_t g, int c) {
          if (g % 9000 < 7) return c ? std::numeric_limits<float>::infinity() : std::numeric_limits<float>::quiet_NaN();
          return float(0.25 * std::sin(2 * std::numbers::pi * 220.0 * g / kFs)); }), 1.0); a.close(); }
    { Inst a; a.open(module);
      report("NaN/Inf bursts in the input, pitch -3 st", run(a, T, fixed, nullptr, 0.5 - 3.0 / 24.0, true, [](int64_t g, int c) {
          if (g % 9000 < 7) return c ? std::numeric_limits<float>::infinity() : std::numeric_limits<float>::quiet_NaN();
          return float(0.25 * std::sin(2 * std::numbers::pi * 220.0 * g / kFs)); }), 1.0); a.close(); }
    { Inst a; a.open(module);
      report("hot input (+24 dBFS sine), pitch -12 st HOLD (bound 40)", run(a, T, fixed, nullptr, 0.0, true, [](int64_t g, int) {
          return float(15.85 * std::sin(2 * std::numbers::pi * 220.0 * g / kFs)); }), 40.0); a.close(); }
    { Inst a; a.open(module);
      report("legit 15 kHz input tone, pitch 0 (must pass through)", run(a, T, fixed, nullptr, 0.5, true, [](int64_t g, int) {
          return float(0.5 * std::sin(2 * std::numbers::pi * 15000.0 * g / kFs + 1.0)); }), 1.0); a.close(); }
    std::printf("%s (%d failing case%s)\n", gFail ? "EXPOSURE FAILURES" : "ALL CASES PASS", gFail, gFail == 1 ? "" : "s");
    return gFail ? 1 : 0;
}

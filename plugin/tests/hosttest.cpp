// glide_hosttest - loads the built Cry.vst3 through the SDK hosting classes
// and checks host-facing contracts on the real binary. This is an in-process
// harness, NOT a DAW test.
//
//   glide_hosttest path/to/Cry.vst3
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/moduleinfo/moduleinfoparser.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "../source/glide_ids.h"
#include "../source/glide_state.h"
#include "cry_version.h"
#include "glide/pitch_math.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <functional>
#include <numbers>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

static int gFail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++gFail; std::printf("  FAIL: " __VA_ARGS__); std::printf("\n"); } else { std::printf("  ok: " __VA_ARGS__); std::printf("\n"); } } while (0)

struct Instance {
    IPtr<PlugProvider> provider;
    IPtr<IComponent> comp;
    FUnknownPtr<IAudioProcessor> proc;
    IPtr<IEditController> ctrl;
    HostProcessData data;
    ParameterChanges changes;
    ParameterChanges outChanges;
    ProcessContext ctx{};
    // Transport: when set, called per block with the block's first sample; fills ctx.
    std::function<void(int64_t, ProcessContext&)> transport;
    std::function<void(int64_t, int, Instance&)> onBlock;   // after each process() call
    double appliedSt = 0.0;   // last kCurrentPitchId value reported by the processor (st)
    int block = 512;
    int32 latency = 0;

    bool open(VST3::Hosting::Module::Ptr& module, int maxBlock, int32 mode, bool stereo = true) {
        auto factory = module->getFactory();
        for (auto& ci : factory.classInfos())
            if (ci.category() == kVstAudioEffectClass) { provider = owned(new PlugProvider(factory, ci, true)); break; }
        if (!provider || !provider->initialize()) return false;
        comp = provider->getComponentPtr();
        proc = FUnknownPtr<IAudioProcessor>(comp);
        ctrl = provider->getControllerPtr();
        block = maxBlock;
        SpeakerArrangement arr = stereo ? SpeakerArr::kStereo : SpeakerArr::kMono;
        proc->setBusArrangements(&arr, 1, &arr, 1);
        ProcessSetup setup{mode, kSample32, maxBlock, 48000.0};
        if (proc->setupProcessing(setup) != kResultOk) return false;
        comp->activateBus(kAudio, kInput, 0, true);
        comp->activateBus(kAudio, kOutput, 0, true);
        comp->setActive(true);
        latency = int32(proc->getLatencySamples());
        data.prepare(*comp, maxBlock, kSample32);
        data.inputParameterChanges = &changes;
        data.outputParameterChanges = &outChanges;
        data.processMode = mode;
        proc->setProcessing(true);
        return true;
    }
    void close() {
        proc->setProcessing(false);
        comp->setActive(false);
        data.unprepare();
    }
    // Process the whole input; paramFn(blockStart, n, changes) may add points.
    std::vector<std::vector<float>> run(const std::vector<std::vector<float>>& x,
                                        std::function<void(int64_t, int, ParameterChanges&)> paramFn,
                                        std::function<int()> blockGen = nullptr) {
        const size_t len = x[0].size();
        const int nch = int(x.size());
        std::vector<std::vector<float>> y(nch, std::vector<float>(len, 0.f));
        size_t pos = 0;
        while (pos < len) {
            const int n = int(std::min<size_t>(blockGen ? blockGen() : block, len - pos));
            changes.clearQueue();
            outChanges.clearQueue();
            if (paramFn) paramFn(int64_t(pos), n, changes);
            data.processContext = nullptr;
            if (transport) { transport(int64_t(pos), ctx); data.processContext = &ctx; }
            data.numSamples = n;
            for (int c = 0; c < nch; ++c) {
                std::copy(x[c].begin() + pos, x[c].begin() + pos + n, data.inputs[0].channelBuffers32[c]);
            }
            proc->process(data);
            for (int32 k = 0; k < outChanges.getParameterCount(); ++k) {
                IParamValueQueue* q = outChanges.getParameterData(k);
                int32 off; ParamValue v;
                if (q && q->getParameterId() == 100 && q->getPointCount() > 0 && q->getPoint(q->getPointCount() - 1, off, v) == kResultOk)
                    appliedSt = Glide::cryNormToSt(v);
            }
            if (onBlock) onBlock(int64_t(pos), n, *this);
            for (int c = 0; c < nch; ++c)
                std::copy(data.outputs[0].channelBuffers32[c], data.outputs[0].channelBuffers32[c] + n, y[c].begin() + pos);
            pos += n;
        }
        return y;
    }
};

static void addPoint(ParameterChanges& ch, ParamID id, int32 off, double v) {
    int32 idx = 0;
    if (IParamValueQueue* q = ch.addParameterData(id, idx)) { int32 pi; q->addPoint(off, v, pi); }
}

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: glide_hosttest Cry.vst3\n"); return 2; }
    std::string err;
    auto module = VST3::Hosting::Module::create(argv[1], err);
    if (!module) { std::printf("cannot load: %s\n", err.c_str()); return 1; }
    PluginContextFactory::instance().setPluginContext(new HostApplication);

    // ---- 0. identity: stable class IDs and names, release version everywhere the host reads it ----
    std::printf("[identity and version (expected %s)]\n", CRY_VERSION_STR);
    {
        auto factory = module->getFactory();
        int effects = 0, controllers = 0;
        for (auto& ci : factory.classInfos()) {
            const bool fx = ci.category() == kVstAudioEffectClass;
            effects += fx; controllers += ci.category() == kVstComponentControllerClass;
            // the IDs v1.0.0 shipped with, written out here so a change in glide_ids.h cannot pass unnoticed
            static const FUID v100Proc(0x2A29481B, 0x14F54E1B, 0x961C794C, 0x9C51CAC0);
            static const FUID v100Ctrl(0xF36A1251, 0x6D5A4C5F, 0xBBE6CCB2, 0x0D0E2FC5);
            const VST3::UID want = VST3::UID::fromTUID(fx ? v100Proc.toTUID() : v100Ctrl.toTUID());
            CHECK(ci.ID() == want, "%s class ID unchanged since v1.0.0 (%s)", ci.category().c_str(), ci.ID().toString().c_str());
            CHECK(ci.version() == CRY_VERSION_STR, "%s class version '%s'", ci.name().c_str(), ci.version().c_str());
            if (fx) CHECK(ci.name() == "Cry", "effect name '%s'", ci.name().c_str());
        }
        CHECK(effects == 1 && controllers == 1, "one effect and one controller class (%d, %d)", effects, controllers);
        CHECK(factory.info().vendor() == "R4N-WAV", "vendor '%s'", factory.info().vendor().c_str());
        if (auto path = VST3::Hosting::Module::getModuleInfoPath(argv[1])) {
            std::ifstream f(*path);
            std::stringstream ss; ss << f.rdbuf();
            auto mi = ModuleInfoLib::parseJson(ss.str(), nullptr);
            CHECK(mi && mi->version == CRY_VERSION_STR, "moduleinfo.json version '%s'", mi ? mi->version.c_str() : "(unparsed)");
        } else {
            std::printf("  (no moduleinfo.json in this bundle)\n");
        }
    }

    const size_t len = 48000 * 2;
    std::vector<std::vector<float>> x(2, std::vector<float>(len));
    for (size_t i = 0; i < len; ++i) {
        x[0][i] = float(0.5 * std::sin(2 * std::numbers::pi * 440.0 * i / 48000));
        x[1][i] = float(0.3 * std::sin(2 * std::numbers::pi * 440.0 * i / 48000 + 0.5));
    }

    // ---- 1. interior automation offsets reach the engine at their samples ---
    std::printf("[interior offsets 7 and 31]\n");
    {
        Instance a;
        if (!a.open(module, 512, kRealtime)) { std::printf("open failed\n"); return 1; }
        const int64_t blk = 512 * 20;
        auto y = a.run(x, [&](int64_t start, int, ParameterChanges& ch) {
            if (start == blk) {
                int32 idx = 0;
                IParamValueQueue* q = ch.addParameterData(0, idx);
                int32 pi; q->addPoint(7, 0.5, pi); q->addPoint(31, 0.75, pi);
            }
        });
        const int L = a.latency;
        int64_t first = -1;
        for (size_t i = L; i < len; ++i)
            if (std::abs(double(y[0][i]) - double(x[0][i - L])) > 1e-6) { first = int64_t(i) - L; break; }
        std::printf("  latency %d samples; first audible deviation at input sample %lld (block start %lld)\n", L, (long long)first, (long long)blk);
        // d[n] first becomes non-zero at n = offset(7) + 2: r[8] > 1 is integrated into d[9]
        CHECK(first == blk + 9, "pitch starts moving at block offset 8 (first output effect at +9), got +%lld", (long long)(first - blk));
        a.close();
    }

    // ---- 2. block partition independence through the plug-in ---------------
    std::printf("[block partitions with sample-accurate automation]\n");
    {
        // a host sends the corner points of a piecewise-linear lane + block ends
        auto lane = [](int64_t n) { const double t = n / 48000.0; return t < 0.3 ? 0.5 : t < 0.5 ? 0.5 + 0.25 * (t - 0.3) / 0.2 : t < 1.2 ? 0.75 : 0.4; };
        auto fn = [&](int64_t start, int n, ParameterChanges& ch) {
            int32 idx = 0;
            IParamValueQueue* q = ch.addParameterData(0, idx);
            int32 pi;
            for (int i = 0; i < n; ++i) {
                const int64_t g = start + i;
                const bool corner = g == int64_t(0.3 * 48000) || g == int64_t(0.5 * 48000) || g == int64_t(1.2 * 48000) || g == int64_t(1.2 * 48000) - 1;
                if (corner || i == n - 1) q->addPoint(i, lane(g), pi);
            }
        };
        Instance a, b;
        a.open(module, 1024, kRealtime); b.open(module, 1024, kRealtime);
        unsigned s = 1;
        auto ya = a.run(x, fn, [] { return 1024; });
        auto yb = b.run(x, fn, [&] { s = s * 1103515245u + 12345u; return int(1 + (s >> 16) % 1024); });
        double m = 0;
        for (int c = 0; c < 2; ++c) for (size_t i = 0; i < len; ++i) m = std::max(m, std::abs(double(ya[c][i]) - double(yb[c][i])));
        // The Max engine (always on in Cry) agrees across block partitions to float rounding.
        CHECK(m < 1e-7, "1024-sample blocks vs random 1..1024 blocks: max difference %g (< 1e-7, -140 dB)", m);
        a.close(); b.close();
    }

    // ---- 3. Cry always runs Max: what you hear live is what the export renders --
    std::printf("[live vs offline export parity]\n");
    {
        auto fn = [&](int64_t start, int, ParameterChanges& ch) { if (start == 0) addPoint(ch, 0, 0, 0.5 + 7.0 / 24.0); };   // +7 st
        Instance live, exportI;
        live.open(module, 512, kRealtime); exportI.open(module, 512, kOffline);
        auto yl = live.run(x, fn);
        auto ye = exportI.run(x, fn);
        double dle = 0;
        for (size_t i = 0; i < len; ++i) dle = std::max(dle, std::abs(double(yl[0][i]) - ye[0][i]));
        CHECK(live.latency == exportI.latency, "same reported latency live (%d) and offline (%d)", live.latency, exportI.latency);
        CHECK(dle == 0.0, "live == offline export (max diff %g)", dle);
        live.close(); exportI.close();
    }

    // ---- 4. state round trip ------------------------------------------------
    std::printf("[state round trip]\n");
    {
        Instance a, b;
        a.open(module, 512, kRealtime); b.open(module, 512, kRealtime);
        a.run(std::vector<std::vector<float>>(2, std::vector<float>(2048, 0.f)), [&](int64_t start, int, ParameterChanges& ch) {
            if (start == 0) { addPoint(ch, 0, 0, 0.625); addPoint(ch, 1, 0, 1.0); }
        });
        auto* ms = new MemoryStream;
        a.comp->getState(ms);
        ms->seek(0, IBStream::kIBSeekSet, nullptr);
        CHECK(b.comp->setState(ms) == kResultOk, "processor accepts its own state");
        ms->seek(0, IBStream::kIBSeekSet, nullptr);
        CHECK(b.ctrl->setComponentState(ms) == kResultOk, "controller accepts component state");
        CHECK(std::abs(b.ctrl->getParamNormalized(0) - 0.625) < 1e-12, "pitch restored (+3 st)");
        CHECK(b.ctrl->getParamNormalized(1) == 1.0, "FORMANT restored (HOLD)");
        String128 str;
        b.ctrl->getParamStringByValue(0, 0.625, str);
        char s8[64]; int i = 0; for (; str[i] && i < 63; ++i) s8[i] = char(str[i]); s8[i] = 0;
        CHECK(std::string(s8) == "+3.00 st", "display of +3 st: '%s'", s8);
        b.ctrl->getParamStringByValue(0, 0.5 + 1e-7, str);
        i = 0; for (; str[i] && i < 63; ++i) s8[i] = char(str[i]); s8[i] = 0;
        CHECK(std::string(s8) == "0.00 st", "no '-0.00' near zero: '%s'", s8);
        ParamValue v = 0;
        b.ctrl->getParamValueByString(0, (TChar*)STR16("-250 cents"), v);
        CHECK(std::abs(v - (0.5 - 2.5 / 24.0)) < 1e-12, "parses '-250 cents' -> %.6f", v);
        b.ctrl->getParamValueByString(0, (TChar*)STR16("+7,5 st"), v);
        CHECK(std::abs(v - (0.5 + 7.5 / 24.0)) < 1e-12, "parses '+7,5 st' (comma decimal) -> %.6f", v);
        // invalid state is rejected
        auto* bad = new MemoryStream;
        int32 junk = 0x1234; bad->write(&junk, 4, nullptr); bad->seek(0, IBStream::kIBSeekSet, nullptr);
        CHECK(b.comp->setState(bad) != kResultOk, "garbage state rejected");
        ms->release(); bad->release();
        a.close(); b.close();
    }

    // ---- 5. mono bus, bypass keeps latency ---------------------------------
    std::printf("[mono + bypass]\n");
    {
        Instance a;
        a.open(module, 256, kRealtime, false);
        std::vector<std::vector<float>> xm = {x[0]};
        auto y = a.run(xm, [&](int64_t start, int, ParameterChanges& ch) {
            if (start == 0) { addPoint(ch, 3, 0, 1.0); addPoint(ch, 0, 0, 0.75); }
        });
        double m = 0;
        for (size_t i = a.latency + 1000; i < len; ++i) m = std::max(m, std::abs(double(y[0][i]) - xm[0][i - a.latency]));
        CHECK(m == 0.0, "bypass (+6 st set) = input delayed by reported latency %d, max diff %g", a.latency, m);
        a.close();
    }

    // ---- 6. theme: per instance in the controller state, round trip ------
    std::printf("[theme in controller state]\n");
    {
        Instance a;
        a.open(module, 512, kRealtime);
        auto* ms = new MemoryStream;
        const uint32 magic = 0x45595243, ver = 1; const int32 theme = 3;   // 'CRYE' v1, Ultramarine
        ms->write((void*)&magic, 4, nullptr); ms->write((void*)&ver, 4, nullptr); ms->write((void*)&theme, 4, nullptr);
        ms->seek(0, IBStream::kIBSeekSet, nullptr);
        CHECK(a.ctrl->setState(ms) == kResultOk, "controller accepts a saved theme");
        auto* out = new MemoryStream;
        CHECK(a.ctrl->getState(out) == kResultOk, "controller writes its state");
        int64 size = 0; out->tell(&size);
        int32 got[3] = {0, 0, -1};
        out->seek(0, IBStream::kIBSeekSet, nullptr);
        out->read(got, 12, nullptr);
        CHECK(size == 12 && got[2] == 3, "theme survives the round trip (%d)", got[2]);
        ms->release(); out->release();
        a.close();
    }
    std::printf("\n%s (%d failures)\n", gFail ? "FAILED" : "ALL PASSED", gFail);
    return gFail ? 1 : 0;
}

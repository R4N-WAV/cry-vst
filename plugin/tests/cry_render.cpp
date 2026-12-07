// cry_render - renders a WAV through the built Cry.vst3, automating PITCH like a DAW lane.
//
//   cry_render Cry.vst3 in.wav out.wav curve.csv [follow|hold]
//
// curve.csv: "seconds,semitones" breakpoints (linear in semitones between them, held after the last).
// The lane is sent to the plug-in as sample-accurate automation points every 16 samples, as a DAW does
// for a drawn curve. Host mode is offline (export). The output is latency-trimmed (the plug-in reports
// its latency; the tail is drained with silence) so it lines up sample-for-sample with the input.
// This loads the real plug-in binary through the VST3 SDK hosting classes; it is not a DAW.
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "../source/glide_ids.h"
#include "glide/wav_io.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

struct Bp { double t, p; };

static std::vector<Bp> loadCurve(const char* path) {
    std::vector<Bp> v;
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        for (auto& c : line) if (c == ';' || c == '\t') c = ',';
        std::stringstream ss(line);
        Bp b{}; char comma;
        if (ss >> b.t >> comma >> b.p) v.push_back(b);
    }
    return v;
}

static double curveAt(const std::vector<Bp>& c, double t) {
    if (c.empty()) return 0.0;
    if (t <= c.front().t) return c.front().p;
    for (size_t i = 1; i < c.size(); ++i)
        if (t < c[i].t) {
            const double a = (t - c[i - 1].t) / std::max(1e-12, c[i].t - c[i - 1].t);
            return c[i - 1].p + a * (c[i].p - c[i - 1].p);
        }
    return c.back().p;
}

int main(int argc, char** argv) {
    if (argc < 5) { std::printf("usage: cry_render Cry.vst3 in.wav out.wav curve.csv [follow|hold]\n"); return 2; }
    const bool hold = argc > 5 && std::strcmp(argv[5], "hold") == 0;
    std::string err;
    auto module = VST3::Hosting::Module::create(argv[1], err);
    if (!module) { std::printf("cannot load plug-in: %s\n", err.c_str()); return 1; }
    PluginContextFactory::instance().setPluginContext(new HostApplication);
    glide::WavData in;
    if (!glide::readWav(argv[2], in, &err)) { std::printf("cannot read %s: %s\n", argv[2], err.c_str()); return 1; }
    const auto curve = loadCurve(argv[4]);
    const int nch = int(std::min<size_t>(2, in.ch.size()));
    const double sr = in.sampleRate;
    const int block = 512;

    IPtr<PlugProvider> provider;
    auto factory = module->getFactory();
    for (auto& ci : factory.classInfos())
        if (ci.category() == kVstAudioEffectClass) { provider = owned(new PlugProvider(factory, ci, true)); break; }
    if (!provider || !provider->initialize()) { std::printf("plug-in init failed\n"); return 1; }
    IPtr<IComponent> comp = provider->getComponentPtr();
    FUnknownPtr<IAudioProcessor> proc(comp);
    SpeakerArrangement arr = nch == 1 ? SpeakerArr::kMono : SpeakerArr::kStereo;
    if (proc->setBusArrangements(&arr, 1, &arr, 1) != kResultOk) { std::printf("bus arrangement refused\n"); return 1; }
    ProcessSetup setup{kOffline, kSample32, block, sr};
    proc->setupProcessing(setup);
    comp->activateBus(kAudio, kInput, 0, true);
    comp->activateBus(kAudio, kOutput, 0, true);
    comp->setActive(true);
    const int latency = int(proc->getLatencySamples());
    HostProcessData data;
    data.prepare(*comp, block, kSample32);
    ParameterChanges changes;
    data.inputParameterChanges = &changes;
    data.processMode = kOffline;
    proc->setProcessing(true);

    const size_t len = in.frames(), total = len + size_t(latency);
    std::vector<std::vector<float>> out(nch, std::vector<float>(total, 0.f));
    for (size_t pos = 0; pos < total; pos += block) {
        const int n = int(std::min<size_t>(block, total - pos));
        changes.clearQueue();
        int32 idx = 0;
        if (pos == 0) {   // FORMANT and IN at the start
            if (auto* q = changes.addParameterData(Glide::kTimbreId, idx)) { int32 pi; q->addPoint(0, hold ? 1.0 : 0.0, pi); }
            if (auto* q = changes.addParameterData(Glide::kBypassId, idx)) { int32 pi; q->addPoint(0, 0.0, pi); }
        }
        if (auto* q = changes.addParameterData(Glide::kPitchId, idx)) {
            int32 pi;
            for (int i = 0; i < n; i += 16) q->addPoint(i, Glide::cryStToNorm(curveAt(curve, double(pos + i) / sr)), pi);
            q->addPoint(n - 1, Glide::cryStToNorm(curveAt(curve, double(pos + n - 1) / sr)), pi);
        }
        data.numSamples = n;
        for (int c = 0; c < nch; ++c)
            for (int i = 0; i < n; ++i)
                data.inputs[0].channelBuffers32[c][i] = pos + i < len ? float(in.ch[c][pos + i]) : 0.f;
        proc->process(data);
        for (int c = 0; c < nch; ++c)
            std::copy(data.outputs[0].channelBuffers32[c], data.outputs[0].channelBuffers32[c] + n, out[c].begin() + pos);
    }
    proc->setProcessing(false);
    comp->setActive(false);
    data.unprepare();

    glide::WavData w;
    w.sampleRate = sr;
    w.ch.assign(nch, std::vector<double>(len));
    for (int c = 0; c < nch; ++c)
        for (size_t i = 0; i < len; ++i) w.ch[c][i] = out[c][i + latency];
    if (!glide::writeWav(argv[3], w, 32, &err)) { std::printf("cannot write %s: %s\n", argv[3], err.c_str()); return 1; }
    std::printf("rendered %s (latency %d samples trimmed, formant %s)\n", argv[3], latency, hold ? "HOLD" : "FOLLOW");
    return 0;
}

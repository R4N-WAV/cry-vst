// cry_soak - long-run exposure harness for the built Cry.vst3 (incident: sustained
// high tone at Pitch 0 / HOLD after ~5-6 minutes of looping in FL Studio).
//
// Loads the real bundle through the SDK hosting classes, loops a WAV through it for
// a long time and writes NOTHING audible: the output goes to statistics only (a null
// sink).  Per block it checks the output against the latency-aligned input and logs
// per-second statistics, so the first divergence is located in absolute samples and
// seconds.  Optional: a short diagnostic dump around the first anomaly (never for
// listening; it may contain a full-level fault).
//
//   cry_soak BUNDLE --in loop.wav --seconds 420 [--rate 48000] [--block 512 | --block random:SEED]
//            [--pitch-norm 0.5] [--formant hold|follow] [--loop-beats 16 --bpm 120]
//            [--script bend-return] [--dump first_anomaly.wav] [--report every_s]
//
// Not a DAW test: FL Studio's scheduling, Smart Disable and its own buffers are not modelled.
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "glide/wav_io.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <random>
#include <string>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

struct Biquad {   // RBJ high-pass, used only as a band detector
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void hp(double f, double fs, double q = 0.7071) {
        const double w = 2 * std::numbers::pi * f / fs, c = std::cos(w), s = std::sin(w), al = s / (2 * q), a0 = 1 + al;
        b0 = (1 + c) / 2 / a0; b1 = -(1 + c) / a0; b2 = b0; a1 = -2 * c / a0; a2 = (1 - al) / a0;
    }
    double run(double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};

double db(double p) { return 10.0 * std::log10(std::max(p, 1e-30)); }

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: cry_soak BUNDLE --in x.wav --seconds S ...\n"); return 2; }
    std::string bundle = argv[1], inPath, dump, blockSpec = "512", script = "none", formant = "hold";
    double seconds = 420, rate = 48000, pitchNorm = 0.5, bpm = 120, loopBeats = 0, reportEvery = 30, tol = 1e-6;
    int maxBlock = 4096;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) std::exit(2); return argv[++i]; };
        if (a == "--in") inPath = next();
        else if (a == "--seconds") seconds = std::stod(next());
        else if (a == "--rate") rate = std::stod(next());
        else if (a == "--block") blockSpec = next();
        else if (a == "--max-block") maxBlock = std::stoi(next());
        else if (a == "--pitch-norm") pitchNorm = std::stod(next());
        else if (a == "--formant") formant = next();
        else if (a == "--bpm") bpm = std::stod(next());
        else if (a == "--loop-beats") loopBeats = std::stod(next());
        else if (a == "--script") script = next();
        else if (a == "--dump") dump = next();
        else if (a == "--report") reportEvery = std::stod(next());
        else if (a == "--tol") tol = std::stod(next());
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
    }
    glide::WavData src;
    if (!glide::readWav(inPath, src) || src.ch.empty()) { std::fprintf(stderr, "cannot read %s\n", inPath.c_str()); return 1; }
    const int nch = 2;
    if (src.ch.size() == 1) src.ch.push_back(src.ch[0]);
    const size_t loopLen = src.ch[0].size();

    std::string err;
    auto module = VST3::Hosting::Module::create(bundle, err);
    if (!module) { std::fprintf(stderr, "load failed: %s\n", err.c_str()); return 1; }
    IPtr<PlugProvider> provider;
    for (auto& ci : module->getFactory().classInfos())
        if (ci.category() == kVstAudioEffectClass) { provider = owned(new PlugProvider(module->getFactory(), ci, true)); break; }
    if (!provider || !provider->initialize()) { std::fprintf(stderr, "init failed\n"); return 1; }
    IPtr<IComponent> comp = provider->getComponentPtr();
    FUnknownPtr<IAudioProcessor> proc(comp);
    SpeakerArrangement arr = SpeakerArr::kStereo;
    proc->setBusArrangements(&arr, 1, &arr, 1);
    ProcessSetup setup{kRealtime, kSample32, maxBlock, rate};
    proc->setupProcessing(setup);
    comp->activateBus(kAudio, kInput, 0, true);
    comp->activateBus(kAudio, kOutput, 0, true);
    comp->setActive(true);
    const int L = int(proc->getLatencySamples());
    HostProcessData data;
    data.prepare(*comp, maxBlock, kSample32);
    ParameterChanges changes, outChanges;
    data.inputParameterChanges = &changes;
    data.outputParameterChanges = &outChanges;
    data.processMode = kRealtime;
    proc->setProcessing(true);

    std::mt19937 rng(12345);
    bool randomBlocks = false;
    int fixedBlock = 512;
    if (blockSpec.rfind("random:", 0) == 0) { randomBlocks = true; rng.seed(uint32_t(std::stoul(blockSpec.substr(7)))); }
    else fixedBlock = std::stoi(blockSpec);
    std::uniform_int_distribution<int> bdist(1, maxBlock);

    auto addPoint = [&](ParamID id, int32 off, double v) {
        int32 idx = 0;
        if (IParamValueQueue* q = changes.addParameterData(id, idx)) { int32 pi; q->addPoint(off, v, pi); }
    };

    const int64_t total = int64_t(seconds * rate);
    std::vector<std::deque<float>> delay(nch);   // latency-aligned input
    Biquad hpIn[2], hpOut[2];
    for (int c = 0; c < nch; ++c) { hpIn[c].hp(12000.0, rate, 0.7071); hpOut[c].hp(12000.0, rate, 0.7071); }
    double eIn = 0, eOut = 0, eHfIn = 0, eHfOut = 0, maxAbs = 0, maxErr = 0, segErr = 0, segAbs = 0, eErr = 0;
    int64_t secStart = 0, firstMismatch = -1, firstNonfinite = -1, firstHf = -1, nonfinite = 0, mismatches = 0;
    double worstHfExcess = -300;
    int64_t pos = 0;
    int64_t nBlocks = 0;
    const int64_t dumpLen = int64_t(rate);   // 1 s before/after
    std::vector<std::vector<float>> ringOut(nch, std::vector<float>(size_t(dumpLen), 0.f));
    std::vector<std::vector<float>> dumpBuf;
    int64_t dumpUntil = -1;
    // Pitch script: "none" = constant pitchNorm; "bend-return" = 10 s at pitchNorm, a 2 s
    // excursion to -3 st and back, then pitchNorm for the rest.
    auto pitchAt = [&](int64_t n) {
        if (script == "bend-return") {
            const double t = double(n) / rate;
            if (t >= 10 && t < 11) return 0.5 - 3.0 / 24.0 * (t - 10);
            if (t >= 11 && t < 12) return 0.5 - 3.0 / 24.0 * (12 - t);
        }
        return pitchNorm;
    };
    double lastPitch = -1;
    const auto wall0 = std::chrono::steady_clock::now();
    ProcessContext ctx{};
    std::printf("bundle=%s in=%s loop=%zu rate=%.0f block=%s latency=%d pitchNorm=%.17g formant=%s script=%s seconds=%.1f\n",
                bundle.c_str(), inPath.c_str(), loopLen, rate, blockSpec.c_str(), L, pitchNorm, formant.c_str(), script.c_str(), seconds);
    std::printf("columns: t_s samples in_rms_dB out_rms_dB hf_in_dB hf_out_dB seg_max_abs seg_max_err seg_err_rms_dB(rel in) nonfinite\n");
    while (pos < total) {
        const int n = int(std::min<int64_t>(randomBlocks ? bdist(rng) : fixedBlock, total - pos));
        changes.clearQueue(); outChanges.clearQueue();
        if (nBlocks == 0) addPoint(1, 0, formant == "hold" ? 1.0 : 0.0);
        const double pv = pitchAt(pos);
        if (pv != lastPitch || script != "none") { addPoint(0, 0, pv); lastPitch = pv; }
        // transport: playing, PPQ loops every loopBeats (like an FL pattern loop)
        ctx.state = ProcessContext::kPlaying | ProcessContext::kTempoValid | ProcessContext::kProjectTimeMusicValid;
        ctx.tempo = bpm; ctx.sampleRate = rate;
        double beat = double(pos) * bpm / (60.0 * rate);
        if (loopBeats > 0) beat = std::fmod(beat, loopBeats);
        ctx.projectTimeMusic = beat;
        ctx.projectTimeSamples = int64(pos);
        data.processContext = &ctx;
        data.numSamples = n;
        for (int c = 0; c < nch; ++c) {
            float* b = data.inputs[0].channelBuffers32[c];
            for (int i = 0; i < n; ++i) b[i] = src.ch[size_t(c)][size_t((pos + i) % int64_t(loopLen))];
        }
        proc->process(data);
        for (int c = 0; c < nch; ++c) {
            const float* in = data.inputs[0].channelBuffers32[c];
            const float* o = data.outputs[0].channelBuffers32[c];
            for (int i = 0; i < n; ++i) {
                delay[c].push_back(in[i]);
                float d = 0.f;
                if (int(delay[c].size()) > L) { d = delay[c].front(); delay[c].pop_front(); }
                const double y = o[i];
                const int64_t ab = pos + i;
                if (!std::isfinite(y)) { ++nonfinite; if (firstNonfinite < 0) firstNonfinite = ab; continue; }
                maxAbs = std::max(maxAbs, std::abs(y));
                const double e = std::abs(y - d);
                if (e > maxErr) maxErr = e;
                segErr = std::max(segErr, e); segAbs = std::max(segAbs, std::abs(y)); eErr += e * e;
                if (e > tol && script == "none" && pitchNorm == 0.5) { ++mismatches; if (firstMismatch < 0) firstMismatch = ab; }
                eIn += double(d) * d; eOut += y * y;
                const double hi = hpIn[c].run(d), ho = hpOut[c].run(y);
                eHfIn += hi * hi; eHfOut += ho * ho;
                ringOut[c][size_t(ab % dumpLen)] = float(y);
            }
        }
        pos += n; ++nBlocks;
        if (!dump.empty() && dumpUntil < 0 && (firstNonfinite >= 0 || firstHf >= 0 || (firstMismatch >= 0 && pitchNorm == 0.5))) {
            dumpUntil = pos + dumpLen;
            dumpBuf.assign(nch, {});
            for (int c = 0; c < nch; ++c) for (int64_t k = pos - dumpLen; k < pos; ++k) dumpBuf[c].push_back(k >= 0 ? ringOut[c][size_t(k % dumpLen)] : 0.f);
        }
        if (dumpUntil >= 0 && !dumpBuf.empty() && dumpBuf[0].size() < size_t(2 * dumpLen)) {
            for (int c = 0; c < nch; ++c) for (int i = 0; i < n; ++i) dumpBuf[c].push_back(data.outputs[0].channelBuffers32[c][i]);
        }
        if (pos - secStart >= int64_t(rate) || pos >= total) {
            const double cnt = double(pos - secStart) * nch;
            const double hfExcess = db(eHfOut / cnt) - db(eHfIn / cnt);
            const bool hfFlag = db(eHfOut / cnt) > -50.0 && hfExcess > 12.0;
            if (hfFlag && firstHf < 0) firstHf = pos;
            worstHfExcess = std::max(worstHfExcess, db(eHfOut / cnt) > -80 ? hfExcess : -300.0);
            const double t = double(pos) / rate;
            if (std::fmod(t + 1e-9, reportEvery) < double(pos - secStart) / rate || hfFlag || pos >= total)
                std::printf("%8.1f %11lld %7.2f %7.2f %7.2f %7.2f %8.5f %10.3g %7.2f %lld%s\n", t, (long long)pos, db(eIn / cnt), db(eOut / cnt),
                            db(eHfIn / cnt), db(eHfOut / cnt), segAbs, segErr, db(eErr / std::max(eIn, 1e-30)), (long long)nonfinite, hfFlag ? "  <-- HF excess" : "");
            eIn = eOut = eHfIn = eHfOut = eErr = 0; segErr = segAbs = 0; secStart = pos;
        }
    }
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - wall0).count();
    std::printf("SUMMARY samples=%lld seconds=%.3f blocks=%lld wall=%.1fs maxAbs=%.6f maxErrVsDry=%.3g nonfinite=%lld firstNonfinite=%lld "
                "mismatches(>tol, exact-unity runs only)=%lld firstMismatch=%lld firstHfExcess=%lld worstHfExcessDb=%.2f\n",
                (long long)pos, double(pos) / rate, (long long)nBlocks, wall, maxAbs, maxErr, (long long)nonfinite, (long long)firstNonfinite,
                (long long)mismatches, (long long)firstMismatch, (long long)firstHf, worstHfExcess);
    if (!dump.empty() && !dumpBuf.empty()) {
        glide::WavData a; a.sampleRate = rate;
        a.ch.resize(nch);
        for (int c = 0; c < nch; ++c) a.ch[c].assign(dumpBuf[c].begin(), dumpBuf[c].end());
        glide::writeWav(dump, a, 32);
        std::printf("diagnostic dump (NOT for listening): %s\n", dump.c_str());
    }
    proc->setProcessing(false);
    comp->setActive(false);
    data.unprepare();
    return 0;
}

// glide_render - standalone render harness.
//
//   glide_render --in src.wav --out dst.wav --curve bend.csv [options]
//
// curve CSV: "seconds,semitones" breakpoints, linear in semitones between
// them, held after the last point (a repeated time gives a step).
// Output is latency-trimmed and has exactly the input's length (the engine is
// drained with zeros), so it can be compared sample-for-sample with the input.
#include "glide/automation.h"
#include "glide/glide_processor.h"
#include "glide/pitch_math.h"
#include "glide/wav_io.h"
#include "wsola_reference.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace glide;

namespace {

struct Breakpoint { double t, p; };

std::vector<Breakpoint> loadCurve(const std::string& path) {
    std::vector<Breakpoint> v;
    std::ifstream f(path);
    if (!f) { std::fprintf(stderr, "cannot open curve %s\n", path.c_str()); std::exit(2); }
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        for (auto& ch : line) if (ch == ';' || ch == '\t') ch = ',';
        std::stringstream ss(line);
        std::string a, b;
        if (!std::getline(ss, a, ',') || !std::getline(ss, b, ',')) continue;
        try { v.push_back({std::stod(a), std::stod(b)}); } catch (...) {}
    }
    return v;
}

// Command trajectory evaluator: per-sample semitones at t = n/F.
std::vector<double> evalCurve(const std::vector<Breakpoint>& bp, size_t len, double F) {
    std::vector<double> p(len, 0.0);
    if (bp.empty()) return p;
    size_t j = 0;
    for (size_t n = 0; n < len; ++n) {
        const double t = double(n) / F;
        while (j + 1 < bp.size() && bp[j + 1].t <= t) ++j;
        if (t < bp[0].t) { p[n] = bp[0].p; continue; }
        if (j + 1 >= bp.size()) { p[n] = bp[j].p; continue; }
        const double span = bp[j + 1].t - bp[j].t;
        p[n] = span > 0 ? bp[j].p + (bp[j + 1].p - bp[j].p) * (t - bp[j].t) / span : bp[j + 1].p;
    }
    return p;
}

void usage() {
    std::fprintf(stderr,
        "glide_render --in IN.wav --out OUT.wav [--curve C.csv | --const ST]\n"
        "  [--timbre Q] [--engine spectral|wsola] [--kernel sv|fc]\n"
        "  [--quality online|max] [--N n --H h] [--block n|random[:seed]]\n"
        "  [--host-automation] [--offline] [--no-trim] [--bits 16|24|32]\n"
        "  [--voicing on|off] [--taps-off sat,eq,echo,width] [--mix m] [--bpm b]\n"
        "  [--set key=value ...] [--dump-command cmd.wav] [--wsola-frame n --wsola-radius n]\n");
}

void applySet(EngineConfig& c, const std::string& kv) {
    const auto eq = kv.find('=');
    if (eq == std::string::npos) { std::fprintf(stderr, "bad --set %s\n", kv.c_str()); std::exit(2); }
    const std::string k = kv.substr(0, eq);
    const double v = std::stod(kv.substr(eq + 1));
    std::map<std::string, double*> d = {
        {"peakRelDb", &c.peakRelDb}, {"peakAbsDbFS", &c.peakAbsDbFS}, {"silenceDbFS", &c.silenceDbFS},
        {"trackSfCents", &c.trackSfCents}, {"trackSaDb", &c.trackSaDb}, {"trackGateCents", &c.trackGateCents},
        {"regionMaxSemitones", &c.regionMaxSemitones}, {"bandsPerOctave", &c.bandsPerOctave},
        {"hiTaperStart", &c.hiTaperStart}, {"hiTaperEnd", &c.hiTaperEnd}, {"loTaperHz", &c.loTaperHz},
        {"recoverySettleSec", &c.recoverySettleSec}, {"recoveryCents", &c.recoveryCents},
        {"timbreMaxDb", &c.timbreMaxDb}, {"timbreKnotsPerOctave", &c.timbreKnotsPerOctave},
        {"timbreLambda", &c.timbreLambda}, {"timbreEps", &c.timbreEps}, {"timbreWref", &c.timbreWref},
        {"timbreKernelOct", &c.timbreKernelOct}, {"timbreSlewDbPerSec", &c.timbreSlewDbPerSec},
        {"debugSingleRegionHz", &c.debugSingleRegionHz}};
    if (auto it = d.find(k); it != d.end()) { *it->second = v; return; }
    if (k == "maxPeaks") { c.maxPeaks = int(v); return; }
    if (k == "timbreEstimator") { c.timbreEstimator = int(v); return; }
    if (k == "timbreEdgeOct") { c.timbreEdgeOct = v; return; }
    if (k == "timbreSmoothSec") { c.timbreSmoothSec = v; return; }
    if (k == "timbrePeakRangeDb") { c.timbrePeakRangeDb = v; return; }
    if (k == "timbreProminenceDb") { c.timbreProminenceDb = v; return; }
    if (k == "timbreKneeDb") { c.timbreKneeDb = v; return; }
    if (k == "timbrePruneDb") { c.timbrePruneDb = v; return; }
    if (k == "timbreDetrend") { c.timbreDetrend = v != 0; return; }
    if (k == "dormantFrames") { c.dormantFrames = int(v); return; }
    if (k == "regionMinHalfBins") { c.regionMinHalfBins = int(v); return; }
    if (k == "phaseRecovery") { c.phaseRecovery = v != 0; return; }
    if (k == "newbornCoherentPhase") { c.newbornCoherentPhase = v != 0; return; }
    if (k == "newbornInherit") { c.newbornInherit = v != 0; return; }
    if (k == "slopePrediction") { c.slopePrediction = v != 0; return; }
    if (k == "transientReanchor") { c.transientReanchor = int(v); return; }
    if (k == "onsetRiseDb") { c.onsetRiseDb = v; return; }
    if (k == "onsetFloorDbFS") { c.onsetFloorDbFS = v; return; }
    std::fprintf(stderr, "unknown --set key %s\n", k.c_str());
    std::exit(2);
}

} // namespace

int main(int argc, char** argv) {
    std::string inPath, outPath, curvePath, dumpPath, engineName = "spectral", kernel = "sv", quality = "max", block = "512";
    double constP = 0.0, timbre = 0.0; bool haveConst = false, hostAuto = false, offline = false, trim = true;
    int N = 0, H = 0, bits = 32;
    std::vector<std::string> sets;
    bool voicing = false; double mixV = 1.0, bpm = 120.0;
    std::string tapsOff;   // comma list of private stages to switch off: sat,eq,echo,width
    WsolaParams wp;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) { usage(); std::exit(2); } return argv[++i]; };
        if (a == "--in") inPath = next();
        else if (a == "--out") outPath = next();
        else if (a == "--curve") curvePath = next();
        else if (a == "--const") { constP = std::stod(next()); haveConst = true; }
        else if (a == "--timbre") timbre = std::stod(next());
        else if (a == "--engine") engineName = next();
        else if (a == "--kernel") kernel = next();
        else if (a == "--quality") quality = next();
        else if (a == "--N") N = std::stoi(next());
        else if (a == "--H") H = std::stoi(next());
        else if (a == "--block") block = next();
        else if (a == "--host-automation") hostAuto = true;
        else if (a == "--offline") offline = true;
        else if (a == "--no-trim") trim = false;
        else if (a == "--bits") bits = std::stoi(next());
        else if (a == "--set") sets.push_back(next());
        else if (a == "--voicing") voicing = next() == "on";   // v1.5.0 product voicing (default off: neutral core)
        else if (a == "--mix") mixV = std::stod(next());
        else if (a == "--taps-off") tapsOff = next();
        else if (a == "--bpm") bpm = std::stod(next());
        else if (a == "--dump-command") dumpPath = next();
        else if (a == "--wsola-frame") wp.frame = std::stoi(next());
        else if (a == "--wsola-radius") wp.searchRadius = std::stoi(next());
        else { usage(); return 2; }
    }
    if (inPath.empty() || outPath.empty()) { usage(); return 2; }
    WavData in;
    std::string err;
    if (!readWav(inPath, in, &err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    const double F = in.sampleRate;
    const size_t len = in.frames();
    const int nch = int(in.ch.size());

    std::vector<Breakpoint> bp;
    if (!curvePath.empty()) bp = loadCurve(curvePath);
    else if (haveConst) bp = {{0.0, constP}};
    std::vector<double> pitch = evalCurve(bp, len, F);
    std::vector<double> timb(len, timbre);

    WavData out;
    out.sampleRate = F;
    const auto t0 = std::chrono::steady_clock::now();
    std::string statsJson;

    if (engineName == "wsola") {
        renderWsola(in, pitch, wp, out);
    } else {
        const Quality q = quality == "online" ? Quality::Online : Quality::Max;
        GlideProcessor proc;
        EngineConfig cfg = profileConfig(q, F);
        if (N > 0) cfg.fftSize = N;
        if (H > 0) cfg.hop = H;
        cfg.kernel = kernel == "fc" ? Kernel::FrameConstant : Kernel::SampleVarying;
        for (auto& s : sets) applySet(cfg, s);
        // both profiles get the same overrides: the harness renders one engine
        proc.setProfileOverride(Quality::Online, cfg);
        proc.setProfileOverride(Quality::Max, cfg);
        int maxBlock = 1024;
        std::mt19937 rng(1234);
        bool randomBlocks = false;
        if (block.rfind("random", 0) == 0) {
            randomBlocks = true;
            if (block.size() > 7) rng.seed(unsigned(std::stoul(block.substr(7))));
        } else maxBlock = std::max(1, std::stoi(block));
        proc.setNeutral(!voicing);
        { VoicingTaps t; t.sat = tapsOff.find("sat") == std::string::npos; t.eq = tapsOff.find("eq") == std::string::npos;
          t.echo = tapsOff.find("echo") == std::string::npos; t.width = tapsOff.find("width") == std::string::npos; proc.setVoicingTaps(t); }
        proc.prepare(F, maxBlock, nch);
        proc.setQuality(q);
        proc.setOffline(offline);
        const int L = proc.latencySamples();
        const size_t total = len + size_t(L);
        std::vector<std::vector<double>> src(nch, std::vector<double>(total, 0.0)), dst(nch, std::vector<double>(total, 0.0));
        for (int c = 0; c < nch; ++c) std::copy(in.ch[c].begin(), in.ch[c].end(), src[c].begin());
        std::vector<double> cmd(total);
        for (size_t n = 0; n < total; ++n) cmd[n] = n < len ? pitch[n] : (len ? pitch[len - 1] : 0.0);
        std::vector<double> tim(total, timbre);

        // Optionally route the command through the VST3-style queue reconstruction.
        AutomationLane lane(semitonesToNormalized(cmd.empty() ? 0.0 : cmd[0]));
        std::vector<AutomationPoint> pts, scratch;
        scratch.reserve(64);
        std::vector<double> norm(maxBlock);
        std::vector<double> blockCmd(maxBlock);

        size_t pos = 0;
        std::uniform_int_distribution<int> dist(1, maxBlock);
        while (pos < total) {
            const int n = int(std::min<size_t>(total - pos, size_t(randomBlocks ? dist(rng) : maxBlock)));
            const double* ip[16]; double* op[16];
            for (int c = 0; c < nch && c < 16; ++c) { ip[c] = src[c].data() + pos; op[c] = dst[c].data() + pos; }
            const double* pc = cmd.data() + pos;
            if (hostAuto) {
                // a host sends the breakpoint samples inside the block + the block end
                pts.clear();
                for (int i = 0; i < n; ++i) {
                    const size_t g = pos + i;
                    bool corner = (i == n - 1);
                    if (!corner && g > 0 && g + 1 < total) {
                        const double d1 = cmd[g] - cmd[g - 1], d2 = cmd[g + 1] - cmd[g];
                        corner = std::abs(d2 - d1) > 1e-12;
                    }
                    if (corner) pts.push_back({i, semitonesToNormalized(cmd[g])});
                }
                lane.render(pts, std::span<double>(norm.data(), n), scratch);
                for (int i = 0; i < n; ++i) blockCmd[i] = normalizedToSemitones(norm[i]);
                pc = blockCmd.data();
                for (int i = 0; i < n; ++i) cmd[pos + i] = blockCmd[i];   // record what the kernel saw
            }
            proc.setTransport(bpm, false);
            std::vector<double> mixBlk(size_t(n), mixV);
            proc.process<double>(ip, op, nch, n, pc, tim.data() + pos, mixBlk.data());
            pos += n;
        }
        out.ch.assign(nch, std::vector<double>());
        for (int c = 0; c < nch; ++c) {
            if (trim) out.ch[c].assign(dst[c].begin() + L, dst[c].begin() + L + long(len));
            else out.ch[c] = dst[c];
        }
        if (hostAuto) for (size_t n = 0; n < len; ++n) pitch[n] = cmd[n];
        const auto& st = proc.engine(proc.effectiveQuality()).stats();
        char buf[512];
        std::snprintf(buf, sizeof buf,
            "{\"latency\":%d,\"N\":%d,\"H\":%d,\"kernel\":\"%s\",\"frames\":%llu,\"identityFrames\":%llu,"
            "\"regions\":%llu,\"peaks\":%llu,\"births\":%llu,\"onsets\":%llu,\"guardFaults\":%llu,\"guardUnityChecked\":%llu,\"routeSamples\":%llu}",
            L, proc.engine(proc.effectiveQuality()).config().fftSize, proc.engine(proc.effectiveQuality()).config().hop,
            kernel.c_str(), (unsigned long long)st.framesSynthesized, (unsigned long long)st.identityFrames,
            (unsigned long long)st.regionsSynthesized, (unsigned long long)st.peaksTotal, (unsigned long long)st.birthsTotal, (unsigned long long)st.onsets,
            (unsigned long long)proc.guard().stats().faults, (unsigned long long)proc.guard().stats().unityChecked, (unsigned long long)proc.diag().routeSamples);
        statsJson = buf;
    }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!writeWav(outPath, out, bits, &err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    if (!dumpPath.empty()) {
        WavData cmdw; cmdw.sampleRate = F; cmdw.ch = {pitch};
        writeWav(dumpPath, cmdw, 64, &err);
    }
    std::printf("{\"engine\":\"%s\",\"seconds\":%.4f,\"realtimeFactor\":%.3f%s%s}\n", engineName.c_str(), secs,
                secs / (double(len) / F), statsJson.empty() ? "" : ",\"stats\":", statsJson.c_str());
    return 0;
}

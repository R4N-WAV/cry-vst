// cry_bench - callback-deadline harness for Cry's processing path (pack §2).
//
// Drives glide::GlideProcessor the way the Cry VST3 processor does (stereo,
// float32 buffers, DAW pitch lane, the quality Cry ships), one host-sized
// callback at a time, and times every callback with a steady clock around the
// complete process call.  For each nonempty callback u = 100*T*F/B percent of
// the nominal deadline is recorded.  Optionally writes the rendered output so
// two builds can be compared sample by sample on identical input/commands.
//
//   cry_bench --in src.wav [--seconds 20] [--block 512] [--rate 48000]
//             [--scenario first|hold3|toggle|sweep|scoop|jitter|zero|hold12]
//             [--formant follow|hold] [--quality max|online] [--out out.wav]
//             [--csv times.csv] [--repeat n]
//
// Not a DAW measurement: it times the engine in this process on this machine.
#include "glide/glide_processor.h"
#include "glide/wav_io.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace glide;

namespace {

double scenarioPitch(const std::string& sc, double t) {
    if (sc == "zero") return 0.0;
    if (sc == "first") return t < 2.0 ? 0.0 : 0.01;                      // smallest UI step after 2 s at zero
    if (sc == "hold3") return 3.0;
    if (sc == "hold12") return 12.0;
    if (sc == "toggle") return (int(std::floor(t)) % 2) ? 3.0 : 0.0;     // 0 <-> +3 every second
    if (sc == "jitter") return (int(std::floor(t * 10.0)) % 2) ? 0.01 : -0.01;
    if (sc == "scoop") {                                                  // fast scoop: 0 -> +3 st in 100 ms, hold, back in 100 ms
        const double ph = std::fmod(t, 1.0);
        return ph < 0.1 ? 30.0 * ph : ph < 0.5 ? 3.0 : ph < 0.6 ? 3.0 - 30.0 * (ph - 0.5) : 0.0;
    }
    if (sc == "sweep") {                                                  // continuous gesture across zero
        // triangle -3..+3 st, 4 s period (3 st/s), starts at 0 going up
        const double ph = std::fmod(t, 4.0) / 4.0;
        const double tri = ph < 0.25 ? 4 * ph : ph < 0.75 ? 2 - 4 * ph : 4 * ph - 4;
        return 3.0 * tri;
    }
    std::fprintf(stderr, "unknown scenario %s\n", sc.c_str());
    std::exit(2);
}

double pct(std::vector<double> v, double q) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const size_t i = std::min(v.size() - 1, size_t(std::ceil(q * double(v.size()))) - (q > 0 ? 1 : 0));
    return v[i];
}

} // namespace

int main(int argc, char** argv) {
    std::string in, out, csv, sc = "hold3", formant = "follow", quality = "max";
    double seconds = 20.0, rate = 0.0;
    int block = 512, repeat = 1;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) { std::fprintf(stderr, "missing value for %s\n", a.c_str()); std::exit(2); } return argv[++i]; };
        if (a == "--in") in = next();
        else if (a == "--out") out = next();
        else if (a == "--csv") csv = next();
        else if (a == "--scenario") sc = next();
        else if (a == "--formant") formant = next();
        else if (a == "--quality") quality = next();
        else if (a == "--seconds") seconds = std::stod(next());
        else if (a == "--rate") rate = std::stod(next());
        else if (a == "--block") block = std::stoi(next());
        else if (a == "--repeat") repeat = std::stoi(next());
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
    }
    if (in.empty()) { std::fprintf(stderr, "cry_bench --in src.wav [options]\n"); return 2; }
    WavData src;
    std::string err;
    if (!readWav(in, src, &err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 2; }
    const double F = rate > 0 ? rate : src.sampleRate;   // fixture is reused as-is at another rate when asked
    const size_t total = size_t(seconds * F);
    // stereo source, looped: mono fixtures get a slightly different right channel
    // (gain + 3-sample offset) so the two channels are not bit-identical
    std::vector<std::vector<float>> x(2, std::vector<float>(total));
    const size_t L = src.frames();
    for (size_t n = 0; n < total; ++n) {
        const size_t s = n % L;
        if (src.ch.size() >= 2) { x[0][n] = float(src.ch[0][s]); x[1][n] = float(src.ch[1][s]); }
        else { x[0][n] = float(src.ch[0][s]); x[1][n] = float(0.9 * src.ch[0][(s + L - 3) % L]); }
    }
    std::vector<double> p(total), q(total, formant == "hold" ? 1.0 : 0.0);
    for (size_t n = 0; n < total; ++n) p[n] = scenarioPitch(sc, double(n) / F);

    std::vector<std::vector<float>> y(2, std::vector<float>(total));
    std::vector<double> u;     // % of deadline per callback, all repeats
    double worstT = 0.0;
    uint64_t misses = 0;
    double firstBendPct = -1.0;
    EngineStats st{};
    for (int r = 0; r < repeat; ++r) {
        GlideProcessor gp;
#ifndef CRY_BENCH_V100   // the same harness builds against the v1.0.0 engine for baseline renders
        // experiments: CRY_CHEB=0 exact path, n>0 one-piece order; CRY_Q fixed pieces; CRY_PO piece order;
        // CRY_TH pieceTheta; CRY_TOL sharedTol; CRY_FB maxFallback; CRY_MAXQ maxPieces
        const char* envs[] = {"CRY_CHEB", "CRY_Q", "CRY_PO", "CRY_TH", "CRY_TOL", "CRY_FB", "CRY_MAXQ"};
        bool any = false;
        for (const char* k : envs) any |= std::getenv(k) != nullptr;
        if (any) {
            for (int qi = 0; qi < 2; ++qi) {
                EngineConfig c = profileConfig(Quality(qi), F);
                if (const char* e = std::getenv("CRY_CHEB")) { c.chebOrder = std::atoi(e); if (c.chebOrder <= 0) c.sharedSynthesis = false; }
                if (const char* t = std::getenv("CRY_Q")) c.forcePieces = std::atoi(t);
                if (const char* t = std::getenv("CRY_PO")) c.pieceOrder = std::atoi(t);
                if (const char* t = std::getenv("CRY_TH")) c.pieceTheta = std::atof(t);
                if (const char* t = std::getenv("CRY_TOL")) c.sharedTol = std::atof(t);
                if (const char* t = std::getenv("CRY_FB")) c.maxFallback = std::atoi(t);
                if (const char* t = std::getenv("CRY_MAXQ")) c.maxPieces = std::atoi(t);
                gp.setProfileOverride(Quality(qi), c);
            }
        }
#endif
        gp.prepare(F, block, 2);
        gp.setQuality(quality == "online" ? Quality::Online : Quality::Max);
        gp.reset();
        bool bent = false;
        for (size_t pos = 0; pos < total; pos += size_t(block)) {
            const int n = int(std::min<size_t>(size_t(block), total - pos));
            const float* ip[2] = {x[0].data() + pos, x[1].data() + pos};
            float* op[2] = {y[0].data() + pos, y[1].data() + pos};
            const auto t0 = std::chrono::steady_clock::now();
            gp.process<float>(ip, op, 2, n, p.data() + pos, q.data() + pos);
            const double T = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            const double pc = 100.0 * T * F / double(n);
            u.push_back(pc);
            worstT = std::max(worstT, T);
            if (pc > 100.0) ++misses;
            if (!bent && r == 0) {
                for (int i = 0; i < n; ++i) if (p[pos + i] != 0.0) { bent = true; break; }
                if (bent) firstBendPct = pc;
            }
        }
        st = gp.engine(gp.effectiveQuality()).stats();
    }
    if (!csv.empty()) {
        if (FILE* f = std::fopen(csv.c_str(), "w")) { for (double v : u) std::fprintf(f, "%.4f\n", v); std::fclose(f); }
    }
    if (!out.empty()) {
        WavData w; w.sampleRate = F; w.ch.assign(2, std::vector<double>(total));
        for (int c = 0; c < 2; ++c) for (size_t n = 0; n < total; ++n) w.ch[c][n] = y[c][n];
        writeWav(out, w, 32);
    }
    const double fs = double(st.framesSynthesized ? st.framesSynthesized : 1);
    std::printf("scenario=%s formant=%s quality=%s F=%.0f B=%d callbacks=%zu\n", sc.c_str(), formant.c_str(), quality.c_str(), F, block, u.size());
    std::printf("  %%deadline p50=%.1f p95=%.1f p99=%.1f p99.9=%.1f max=%.1f  first-bend=%.1f  over-deadline=%llu  worst=%.3f ms\n",
                pct(u, 0.5), pct(u, 0.95), pct(u, 0.99), pct(u, 0.999), pct(u, 1.0), firstBendPct,
                (unsigned long long)misses, worstT * 1e3);
    std::printf("  frames=%llu identity=%llu regions/synth-frame=%.1f peaks/frame=%.1f mean=%.1f%%\n",
                (unsigned long long)st.framesSynthesized, (unsigned long long)st.identityFrames,
                double(st.regionsSynthesized) / std::max(1.0, fs - double(st.identityFrames)),
                double(st.peaksTotal) / double(std::max<uint64_t>(1, st.framesAnalyzed)),
                [&] { double s = 0; for (double v : u) s += v; return s / std::max<size_t>(1, u.size()); }());
#ifndef CRY_BENCH_V100
    std::printf("  grains Q1/2/4/8=%llu/%llu/%llu/%llu onset=%llu split=%llu  shared=%llu fallback=%llu demoted=%llu inverseFFT/frame=%.1f forwardFFT/frame=%.1f chebTerms/frame=%.1f\n",
                (unsigned long long)st.grainsByPieces[0], (unsigned long long)st.grainsByPieces[1], (unsigned long long)st.grainsByPieces[2],
                (unsigned long long)st.grainsByPieces[3], (unsigned long long)st.onsetGrains, (unsigned long long)st.splitGrains, (unsigned long long)st.regionsShared, (unsigned long long)st.regionsFallback, (unsigned long long)st.regionsDemoted,
                double(st.inverseFFTs) / fs, double(st.forwardFFTs) / std::max(1.0, double(st.framesAnalyzed)),
                double(st.chebTermsUsed) / std::max(1.0, fs - double(st.identityFrames)));
#endif
    return 0;
}

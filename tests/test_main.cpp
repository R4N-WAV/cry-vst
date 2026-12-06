// Glide numerical fixtures and contract tests (no third-party framework).
#include "glide/automation.h"
#include "glide/draw_curve.h"
#include "glide/glide_processor.h"
#include "glide/pitch_math.h"
#include "glide/spectral_engine.h"

#include <cmath>
#include <cstdlib>
#include <complex>
#include <cstdio>
#include <functional>
#include <numbers>
#include <random>
#include <string>
#include <vector>

using namespace glide;

static int gFail = 0, gPass = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++gFail; std::printf("  FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond); std::printf(__VA_ARGS__); std::printf("\n"); } else ++gPass; } while (0)
#define NEAR(a, b, tol) CHECK(std::abs(double(a) - double(b)) <= (tol), "%s=%.12g vs %.12g (tol %g)", #a, double(a), double(b), double(tol))

static void section(const char* s) { std::printf("[%s]\n", s); }

// ---------------------------------------------------------------- helpers ----
static double dbRms(const std::vector<double>& e, size_t a, size_t b) {
    double s = 0; for (size_t i = a; i < b; ++i) s += e[i] * e[i];
    return 10 * std::log10(std::max(s / double(b - a), 1e-32));
}

// Render mono/stereo through a SpectralEngine with given per-sample pitch,
// returning latency-trimmed output of the same length.
static std::vector<std::vector<double>> renderEngine(const EngineConfig& cfg, double F,
        const std::vector<std::vector<double>>& x, const std::vector<double>& p,
        std::function<int()> blockGen = nullptr, int* latOut = nullptr, const std::vector<double>* q = nullptr) {
    SpectralEngine e;
    const int nch = int(x.size());
    e.prepare(F, nch, cfg);
    const int L = e.latencySamples();
    if (latOut) *latOut = L;
    const size_t len = x[0].size(), total = len + L;
    std::vector<std::vector<double>> src(nch, std::vector<double>(total, 0.0)), dst(nch, std::vector<double>(total, 0.0));
    for (int c = 0; c < nch; ++c) std::copy(x[c].begin(), x[c].end(), src[c].begin());
    std::vector<double> pc(total), qc(total, 0.0);
    for (size_t n = 0; n < total; ++n) { pc[n] = n < len ? p[n] : p.back(); if (q) qc[n] = n < len ? (*q)[n] : q->back(); }
    size_t pos = 0;
    while (pos < total) {
        int n = blockGen ? blockGen() : 512;
        n = int(std::min<size_t>(n, total - pos));
        const double* ip[2]; double* op[2];
        for (int c = 0; c < nch; ++c) { ip[c] = src[c].data() + pos; op[c] = dst[c].data() + pos; }
        e.process(ip, op, nch, n, pc.data() + pos, qc.data() + pos);
        pos += n;
    }
    std::vector<std::vector<double>> y(nch);
    for (int c = 0; c < nch; ++c) y[c].assign(dst[c].begin() + L, dst[c].begin() + L + long(len));
    return y;
}

// Frequency of a (near) pure tone in x[a..b) by FFT peak + quadratic interpolation on log magnitude.
static double measureFreq(const std::vector<double>& x, size_t a, size_t b, double F, double fGuess) {
    // Coarse-to-fine DTFT maximisation with a Hann window (accurate to ~0.01 Hz).
    const size_t n = b - a;
    std::vector<double> w(n);
    for (size_t i = 0; i < n; ++i) w[i] = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / (n - 1));
    auto mag = [&](double f) {
        std::complex<double> s = 0; const double om = 2 * std::numbers::pi * f / F;
        for (size_t i = 0; i < n; ++i) s += x[a + i] * w[i] * std::polar(1.0, -om * double(i));
        return std::abs(s);
    };
    double best = fGuess, step = fGuess * 0.08;
    for (int it = 0; it < 40; ++it) {
        double m0 = mag(best), mp = mag(best + step), mm = mag(best - step);
        if (mp > m0) best += step; else if (mm > m0) best -= step; else step *= 0.5;
        if (step < 1e-4) break;
    }
    return best;
}

// ------------------------------------------------------------------ tests ----
static void testPitchMath() {
    section("pitch math (§3 table)");
    NEAR(normalizedToSemitones(0.5), 0.0, 0);
    NEAR(semitonesToRatio(normalizedToSemitones(0.5)), 1.0, 0);
    NEAR(semitonesToNormalized(7.0), 0.6458333333, 1e-10);
    NEAR(semitonesToRatio(7.0), 1.498307, 1e-6);
    const double table[][3] = {{-24, 0.0, 0.25}, {-12, 0.25, 0.5}, {-3, 0.4375, 0.840896}, {0, 0.5, 1},
                               {3, 0.5625, 1.189207}, {7, 0.6458333, 1.498307}, {12, 0.75, 2}, {24, 1.0, 4}};
    for (auto& r : table) {
        NEAR(semitonesToNormalized(r[0]), r[1], 1e-7);
        NEAR(semitonesToRatio(r[0]), r[2], 1e-6);
        NEAR(normalizedToSemitones(semitonesToNormalized(r[0])), r[0], 1e-12);
    }
    // endpoints: within 0.01 cent
    for (double p : {-24.0, -7.0, 0.0, 7.0, 24.0}) {
        const double back = normalizedToSemitones(semitonesToNormalized(p));
        CHECK(std::abs(back - p) * 100.0 < 0.01, "endpoint %g -> %g", p, back);
    }
    NEAR(normalizedToSemitones(std::nan("")), -24.0, 0);   // invalid clamps
    // §7 reference numbers: 40 Hz, 50 ms, 0 -> +12 st
    NEAR(rampCycles(40.0, 1.0, 12.0 / 0.05, 0.05), 2.88539008, 1e-8);
    NEAR(40.0 * std::sqrt(2.0) * 0.05, 2.82842712, 1e-8);
    const double deg = 360.0 * (rampCycles(40.0, 1.0, 240.0, 0.05) - 40.0 * std::sqrt(2.0) * 0.05);
    NEAR(deg, 20.5, 0.1);
    // discrete recurrence vs oracle
    BendPhase bp; double acc = 0; const double F = 48000;
    const int n = int(0.05 * F);
    double cycles = 0;
    for (int i = 0; i < n; ++i) { const double r = std::exp2((12.0 * i / n) / 12.0); cycles += 40.0 * r / F; bp.advance(40.0, r, 1 / F); acc += 40.0 * (r - 1) / F; }
    NEAR(cycles, rampCycles(40.0, 1.0, 240.0, 0.05), 5e-4);   // left-Riemann bound f(r1-r0)/(2F)=4.2e-4
    NEAR(std::remainder(acc * kTau, kTau), bp.radians, 1e-9);
}

static void testAutomation() {
    section("automation queue reconstruction (§3)");
    std::vector<AutomationPoint> scratch; scratch.reserve(16);
    AutomationLane lane(0.5);
    std::vector<double> out(64);
    // interior points at offsets 7 and 31 must reach the kernel
    std::vector<AutomationPoint> pts = {{7, 0.75}, {31, 0.25}};
    lane.render(pts, out, scratch);
    NEAR(out[7], 0.75, 0);
    NEAR(out[31], 0.25, 0);
    NEAR(out[3], 0.5 + 0.25 * 4.0 / 8.0, 1e-15);   // previous endpoint acts as offset -1
    NEAR(out[19], 0.75 + (0.25 - 0.75) * 12.0 / 24.0, 1e-15);
    NEAR(out[63], 0.25, 0);                        // hold after last point
    // empty queue holds
    lane.render({}, out, scratch);
    CHECK(out[0] == 0.25 && out[63] == 0.25, "held %g", out[0]);
    // first point at 0 takes effect there
    std::vector<AutomationPoint> p0 = {{0, 1.0}};
    lane.render(p0, out, scratch);
    NEAR(out[0], 1.0, 0);
    // duplicates: last wins; NaN rejected; clamping
    std::vector<AutomationPoint> dup = {{10, 0.2}, {10, 0.6}, {20, std::nan("")}, {30, 7.0}};
    lane.render(dup, out, scratch);
    NEAR(out[10], 0.6, 0);
    NEAR(out[30], 1.0, 0);
    // step: adjacent old/new points
    std::vector<AutomationPoint> step = {{15, 1.0}, {16, 0.5}};
    lane.render(step, out, scratch);
    NEAR(out[15], 1.0, 0); NEAR(out[16], 0.5, 0);
    // zero-sample flush does not advance time but updates state
    std::vector<AutomationPoint> fl = {{0, 0.3}};
    lane.render(fl, std::span<double>(out.data(), 0), scratch);
    NEAR(lane.current(), 0.3, 0);
}

static void testDrawCurve() {
    section("DRAW curve (§3)");
    DrawCurve c;
    c.loopBeats = 4.0;
    c.points = {{0.0, 0.0, SegmentShape::Curved, 0.7}, {1.0, 7.0, SegmentShape::Hold, 0.5}, {2.0, 3.0, SegmentShape::Linear, 0.5}, {3.0, -2.0, SegmentShape::Linear, 0.5}};
    CHECK(c.sanitize(), "sanitize");
    NEAR(c.evaluate(0.0), 0.0, 0);
    NEAR(c.evaluate(1.0), 7.0, 0);         // exact cutoff: new point wins
    NEAR(c.evaluate(1.999), 7.0, 0);       // hold
    NEAR(c.evaluate(2.0), 3.0, 0);
    NEAR(c.evaluate(2.5), 0.5, 1e-12);     // linear
    NEAR(c.evaluate(3.5), -1.0, 1e-12);    // wraps toward first point at beat 4
    NEAR(c.evaluate(4.0), 0.0, 0);         // loop
    NEAR(c.evaluate(-0.5), c.evaluate(3.5), 1e-12);   // negative positions, positive modulo
    NEAR(c.evaluate(1e6 + 1.0), 7.0, 1e-9);
    // curved: endpoints preserved and monotone
    double prev = -1e9; bool mono = true;
    for (int i = 0; i <= 1000; ++i) { const double v = c.evaluate(i / 1000.0); if (v < prev - 1e-12) mono = false; prev = v; }
    CHECK(mono, "curved segment monotone");
    for (double k : {0.0, 0.5, 1.0}) { NEAR(shapeInterp(SegmentShape::Curved, k, 0.0), 0.0, 0); NEAR(shapeInterp(SegmentShape::Curved, k, 1.0), 1.0, 0); }
    // serialization
    auto bytes = c.serialize();
    DrawCurve d;
    CHECK(DrawCurve::deserialize(bytes, d), "roundtrip");
    CHECK(d.points.size() == c.points.size(), "count");
    for (double b = -3; b < 9; b += 0.37) NEAR(d.evaluate(b), c.evaluate(b), 0);
    auto bad = bytes; bad[8] = 0xFF; bad[9] = 0xFF; bad[15] = 0x7F;   // corrupt loop length -> NaN
    DrawCurve e; (void)DrawCurve::deserialize(bad, e);
    auto trunc = bytes; trunc.resize(trunc.size() - 3);
    CHECK(!DrawCurve::deserialize(trunc, e), "truncated rejected");
    // transport: stopped holds; local clock when position missing
    DrawClock clk; clk.reset();
    std::vector<double> o(480);
    TransportInfo t; t.playing = true; t.hasPosition = true; t.ppq = 0.5; t.hasTempo = true; t.tempo = 120;
    clk.render(c, t, 48000, o);
    NEAR(o[0], c.evaluate(0.5), 1e-12);
    NEAR(o[479], c.evaluate(0.5 + 479 * 120.0 / 60.0 / 48000.0), 1e-12);
    TransportInfo stop; stop.playing = false;
    clk.render(c, stop, 48000, o);
    CHECK(o[0] == clk.lastPitch() && o[479] == clk.lastPitch(), "stopped holds");
    TransportInfo nopos; nopos.playing = true;
    clk.render(c, nopos, 48000, o);
    CHECK(clk.usingLocalClock(), "local clock flagged");
}

static void testLatencyAndUnity() {
    section("latency, unity-from-reset, block partitions");
    const double F = 48000;
    for (auto [N, H] : {std::pair{1024, 256}, {2048, 256}, {2048, 512}, {4096, 512}}) {
        EngineConfig cfg; cfg.fftSize = N; cfg.hop = H;
        const size_t len = 20000;
        std::vector<std::vector<double>> x(2, std::vector<double>(len, 0.0));
        std::mt19937 rng(7); std::normal_distribution<double> g(0, 0.2);
        for (size_t i = 0; i < len; ++i) { x[0][i] = g(rng); x[1][i] = g(rng); }
        x[0][100] = 1.0;  // impulse
        std::vector<double> p(len, 0.0);
        int L = 0;
        auto y = renderEngine(cfg, F, x, p, nullptr, &L);
        double maxErr = 0;
        for (int c = 0; c < 2; ++c) for (size_t i = 0; i < len; ++i) maxErr = std::max(maxErr, std::abs(y[c][i] - x[c][i]));
        CHECK(maxErr == 0.0, "N=%d H=%d unity-from-reset not bit-exact: %g", N, H, maxErr);
        std::printf("  N=%d H=%d latency=%d samples (%.1f ms), unity max err %g\n", N, H, L, 1000.0 * L / F, maxErr);
    }
    // block partition parity during a bend
    EngineConfig cfg; cfg.fftSize = 2048; cfg.hop = 256;
    const size_t len = 48000;
    std::vector<std::vector<double>> x(2, std::vector<double>(len));
    for (size_t i = 0; i < len; ++i) {
        x[0][i] = 0.3 * std::sin(2 * std::numbers::pi * 220 * i / F) + 0.1 * std::sin(2 * std::numbers::pi * 660 * i / F);
        x[1][i] = 0.25 * std::sin(2 * std::numbers::pi * 220 * i / F + 0.3);
    }
    std::vector<double> p(len);
    for (size_t i = 0; i < len; ++i) p[i] = 7.0 * std::sin(2 * std::numbers::pi * 1.3 * i / F);
    auto y1 = renderEngine(cfg, F, x, p, [] { return 1; });
    std::mt19937 rng(3); std::uniform_int_distribution<int> d(1, 1024);
    auto y2 = renderEngine(cfg, F, x, p, [&] { return d(rng); });
    auto y3 = renderEngine(cfg, F, x, p, [] { return 1024; });
    double m12 = 0, m13 = 0;
    for (int c = 0; c < 2; ++c) for (size_t i = 0; i < len; ++i) { m12 = std::max(m12, std::abs(y1[c][i] - y2[c][i])); m13 = std::max(m13, std::abs(y1[c][i] - y3[c][i])); }
    CHECK(m12 == 0.0 && m13 == 0.0, "partition parity: %g %g", m12, m13);
}

// Reproduce the §7 idealised probe through the C++ engine (known frequency, one region).
static void testSection7() {
    section("§7 probe reproduction (known frequency, single region)");
    const double F = 48000; const int N = 1024, H = 256;
    const double f = F * 8 / N;   // 375 Hz, bin centred
    const size_t len = 48000;
    std::vector<double> pt(len), x(len), truth(len);
    auto interp = [](double n) {
        const double xs[] = {0, 12000, 14400, 24000, 30000}, ys[] = {0, 0, 12, 12, 0};
        if (n >= 30000) return 0.0;
        for (int i = 0; i < 4; ++i) if (n <= xs[i + 1]) return ys[i] + (ys[i + 1] - ys[i]) * (n - xs[i]) / (xs[i + 1] - xs[i]);
        return 0.0;
    };
    double delta = 0;
    for (size_t n = 0; n < len; ++n) {
        pt[n] = interp(double(n));
        x[n] = std::cos(2 * std::numbers::pi * f * n / F);
        truth[n] = std::cos(2 * std::numbers::pi * f * n / F + delta);
        delta += 2 * std::numbers::pi * f / F * (std::exp2(pt[n] / 12) - 1);
    }
    // The probe measures the exact kernel against its oracle (the shared
    // synthesis is bounded separately against this exact path).
    EngineConfig cfg; cfg.fftSize = N; cfg.hop = H; cfg.debugSingleRegionHz = f; cfg.phaseRecovery = false; cfg.sharedSynthesis = false;
    cfg.hiTaperStart = 0.999; cfg.hiTaperEnd = 0.9999; cfg.loTaperHz = 1e-6;
    auto y = renderEngine(cfg, F, {x}, pt);
    std::vector<double> e(len);
    for (size_t n = 0; n < len; ++n) e[n] = y[0][n] - truth[n];
    struct Seg { const char* name; size_t a, b; double expectDb; } segs[] = {
        {"unity", 2048, 10000, -300}, {"up", 12000, 14400, -75.11}, {"hold", 15000, 23000, -74.90}, {"down", 24000, 30000, -74.98}};
    for (auto& s : segs) {
        double pk = 0; for (size_t i = s.a; i < s.b; ++i) pk = std::max(pk, std::abs(e[i]));
        const double db = dbRms(e, s.a, s.b);
        std::printf("  %-6s peak %.8f  rms %.2f dB (brief: %.2f)\n", s.name, pk, db, s.expectDb);
        if (s.expectDb < -200) CHECK(db < -200, "unity segment");
        else NEAR(db, s.expectDb, 0.5);
    }
}

static void testHeldPitch() {
    section("held pitch accuracy with the estimator (isolated tones)");
    const double F = 48000;
    for (double f0 : {110.0, 440.0, 1234.5}) {
        for (double st : {-12.0, -7.0, 2.0, 7.0, 12.0}) {
            const size_t len = 72000;
            std::vector<double> x(len), p(len, st);
            for (size_t n = 0; n < len; ++n) x[n] = 0.5 * std::sin(2 * std::numbers::pi * f0 * n / F);
            EngineConfig cfg; cfg.fftSize = 4096; cfg.hop = 512;
            auto y = renderEngine(cfg, F, {x}, p);
            const double target = f0 * std::exp2(st / 12);
            const double fm = measureFreq(y[0], 24000, 60000, F, target);
            const double ce = centsError(fm, target);
            CHECK(std::abs(ce) < 2.0, "f0=%g st=%g cents=%g", f0, st, ce);
            // amplitude preserved
            double s = 0; for (size_t i = 24000; i < 60000; ++i) s += y[0][i] * y[0][i];
            const double rms = std::sqrt(s / 36000);
            CHECK(std::abs(20 * std::log10(rms / (0.5 / std::sqrt(2)))) < 0.5, "f0=%g st=%g level %g dB", f0, st, 20 * std::log10(rms / (0.5 / std::sqrt(2))));
        }
    }
}

static void testStereo() {
    section("stereo: dual mono, anti-phase, silence");
    const double F = 48000; const size_t len = 48000;
    std::vector<double> m(len), p(len);
    std::mt19937 rng(11); std::normal_distribution<double> g(0, 0.02);
    for (size_t n = 0; n < len; ++n) {
        m[n] = 0.3 * std::sin(2 * std::numbers::pi * 196 * n / F) + 0.15 * std::sin(2 * std::numbers::pi * 392 * n / F + 1) + g(rng);
        p[n] = n < 12000 ? 0.0 : std::min(5.0, (double(n) - 12000) / 4800.0 * 5.0);
    }
    EngineConfig cfg;
    auto y = renderEngine(cfg, F, {m, m}, p);
    double dm = 0; for (size_t i = 0; i < len; ++i) dm = std::max(dm, std::abs(y[0][i] - y[1][i]));
    CHECK(dm == 0.0, "dual mono differs by %g", dm);
    std::vector<double> neg(len); for (size_t i = 0; i < len; ++i) neg[i] = -m[i];
    auto z = renderEngine(cfg, F, {m, neg}, p);
    double ap = 0, lev = 0; for (size_t i = 0; i < len; ++i) { ap = std::max(ap, std::abs(z[0][i] + z[1][i])); lev = std::max(lev, std::abs(z[0][i])); }
    // 1e-6: the v1.1.0 shared synthesis transforms are single precision (~ -120 dB)
    CHECK(ap < 1e-6 && lev > 0.1, "anti-phase not preserved: %g (level %g)", ap, lev);
    std::vector<double> sil(len, 0.0);
    auto s = renderEngine(cfg, F, {sil, sil}, p);
    double sm = 0; bool finite = true;
    for (size_t i = 0; i < len; ++i) { sm = std::max(sm, std::abs(s[0][i])); finite = finite && std::isfinite(s[0][i]); }
    CHECK(finite && sm == 0.0, "silence -> %g", sm);
    // non-finite input is rejected
    std::vector<double> bad = m; bad[5000] = std::nan(""); bad[6000] = INFINITY;
    auto b = renderEngine(cfg, F, {bad}, p);
    bool fin = true; for (double v : b[0]) fin = fin && std::isfinite(v);
    CHECK(fin, "non-finite input leaked");
}

// v1.1.0 shared synthesis against the exact per-region path (the oracle):
// bounded residual on dense stereo material through a bend, a hold and a
// fast reversal, and a bounded number of inverse transforms per grain.
static void testSharedSynthesis() {
    section("shared synthesis vs exact per-region path");
    const double F = 48000; const size_t len = 4 * 48000;
    std::vector<double> l(len), r(len), p(len);
    std::mt19937 rng(5); std::normal_distribution<double> g(0, 0.01);
    for (size_t n = 0; n < len; ++n) {
        const double t = double(n) / F;
        double a = 0, b = 0;
        for (int h = 1; h <= 12; ++h) {
            const double vib = 0.004 * std::sin(2 * std::numbers::pi * 5.5 * t);
            a += 0.3 / h * std::sin(2 * std::numbers::pi * 220 * h * (t + vib / (2 * std::numbers::pi * 5.5)));
            b += 0.25 / h * std::sin(2 * std::numbers::pi * 331 * h * t + h);
        }
        l[n] = a + 0.5 * b + g(rng); r[n] = 0.6 * a - b + g(rng);
        p[n] = t < 0.5 ? 0.0 : t < 1.5 ? 4.0 * (t - 0.5) : t < 2.5 ? 4.0 : 4.0 - 24.0 * (t - 2.5);   // ramp, hold, fast reversal
        if (p[n] < -7.0) p[n] = -7.0;
    }
    EngineConfig ex; ex.sharedSynthesis = false;
    EngineConfig sh;
    auto ye = renderEngine(ex, F, {l, r}, p);
    auto ys = renderEngine(sh, F, {l, r}, p);
    for (int c = 0; c < 2; ++c) {
        std::vector<double> d(len);
        double ref = 0; for (size_t i = 0; i < len; ++i) { d[i] = ys[c][i] - ye[c][i]; ref += ye[c][i] * ye[c][i]; }
        const double db = dbRms(d, 0, len) - 10 * std::log10(ref / len);
        std::printf("  ch%d residual %.1f dB rel. signal\n", c, db);
        CHECK(db < -45.0, "shared vs exact residual %.1f dB", db);
    }
    SpectralEngine e; e.prepare(F, 2, sh);
    std::vector<float> dummy;
    const auto& st = [&]() -> const EngineStats& {
        std::vector<double> o0(512), o1(512);
        for (size_t pos = 0; pos + 512 <= len; pos += 512) {
            const double* ip[2] = {l.data() + pos, r.data() + pos}; double* op[2] = {o0.data(), o1.data()};
            e.process(ip, op, 2, 512, p.data() + pos, nullptr);
        }
        return e.stats();
    }();
    const double synth = double(st.framesSynthesized - st.identityFrames);
    const double perGrain = double(st.inverseFFTs) / std::max(1.0, synth);
    std::printf("  inverse FFTs per synthesized grain %.1f (shared %llu, exact %llu, demoted %llu regions)\n", perGrain,
                (unsigned long long)st.regionsShared, (unsigned long long)st.regionsFallback, (unsigned long long)st.regionsDemoted);
    // worst case per grain: every (piece, term) of the largest basis for both channels, paired two per
    // transform, the onset transform per channel and maxFallback exact regions per channel
    // (a grain split at a command step has one piece more)
    const double worst = std::max(double(sh.chebOrder), (sh.maxPieces + 1.0) * std::max(sh.pieceOrder, sh.chebOrder / sh.maxPieces)) + 2.0 + 2.0 * sh.maxFallback;
    CHECK(perGrain <= worst, "too many transforms per grain: %.1f (bound %.0f)", perGrain, worst);
    CHECK(perGrain <= 0.25 * 2.0 * double(st.regionsSynthesized) / std::max(1.0, synth), "average transforms per grain %.1f not below a quarter of the exact path's", perGrain);
}

static void testOnsetCausality() {
    // Before the command first moves, the shared path must reproduce the exact
    // per-region path (the oracle) to rounding: a series fitted over a grain
    // that contains the onset would otherwise put its fit error before it.
    // (Both paths may differ from dry there: grains that contain the onset
    // apply the band-edge taper for the coming shift, as v1.0.0 does.)
    section("shared synthesis: before the first pitch command it equals the exact path");
    const double F = 48000; const size_t len = 48000;
    std::vector<double> x(len);
    std::mt19937 rng(9); std::normal_distribution<double> g(0, 0.02);
    for (size_t n = 0; n < len; ++n) {
        double a = 0;
        for (int h = 1; h <= 16; ++h) a += 0.25 / h * std::sin(2 * std::numbers::pi * 196.0 * h * n / F + h);
        x[n] = a + g(rng);
    }
    EngineConfig sh;                                    // shipped defaults: shared synthesis
    EngineConfig ex = sh; ex.sharedSynthesis = false;   // oracle
    double worst = 0.0, after = 0.0, eAfter = 0.0, sAfter = 0.0;
    for (int k = 0; k < 8; ++k) {
        const size_t on = 20000 + size_t(k) * 263;   // onsets at different positions inside the grains
        std::vector<double> p(len, 0.0);
        for (size_t n = on; n < len; ++n) p[n] = k % 2 ? 0.01 : std::min(3.0, 30.0 * double(n - on) / F);
        auto ys = renderEngine(sh, F, {x}, p);
        auto ye = renderEngine(ex, F, {x}, p);
        for (size_t n = 0; n <= on; ++n) worst = std::max(worst, std::abs(ys[0][n] - ye[0][n]));
        for (size_t n = on + 1; n < len; ++n) {
            const double d = ys[0][n] - ye[0][n];
            after = std::max(after, std::abs(d)); eAfter += d * d; sAfter += ye[0][n] * ye[0][n];
        }
    }
    std::printf("  max |shared - exact| up to the onset sample %.3g; after it: peak %.3g, rms %.1f dB rel. signal\n",
                worst, after, 10 * std::log10(eAfter / sAfter));
    // float transforms (fallback regions) leave ~1e-9; a series error would be ~1e-4
    CHECK(worst < 1e-8, "shared path differs from the exact path before the command: %.3g", worst);
}

static void testReturnToZero() {
    section("return to zero: phase recovery reaches exact dry");
    const double F = 48000; const size_t len = 6 * 48000;
    std::vector<double> x(len), p(len);
    for (size_t n = 0; n < len; ++n) {
        x[n] = 0.4 * std::sin(2 * std::numbers::pi * 330 * n / F) + 0.2 * std::sin(2 * std::numbers::pi * 660 * n / F);
        const double t = n / F;
        p[n] = t < 0.5 ? 0 : t < 0.7 ? 3 * (t - 0.5) / 0.2 : t < 1.2 ? 3 : t < 1.4 ? 3 * (1.4 - t) / 0.2 : 0.0;
    }
    EngineConfig cfg;
    auto y = renderEngine(cfg, F, {x}, p);
    size_t firstExact = len;
    for (size_t i = len - 1; i > 48000; --i) if (y[0][i] != x[i]) { firstExact = i + 1; break; }
    std::printf("  output equals dry exactly from t=%.3f s (zero reached at 1.40 s)\n", firstExact / F);
    CHECK(firstExact < len - 48000, "never returned to exact dry");
    // during recovery the pitch stays within the configured detune
    const double fm = measureFreq(y[0], size_t(1.6 * F), size_t(2.0 * F), F, 330);
    CHECK(std::abs(centsError(fm, 330)) < cfg.recoveryCents + 1.0, "recovery detune %g cents", centsError(fm, 330));
}

static void testProcessorContract() {
    section("GlideProcessor: common latency, bypass, offline forcing, switching");
    GlideProcessor gp;
    gp.prepare(48000, 256, 2);
    const int L = gp.latencySamples();
    const int lo = gp.engine(Quality::Online).latencySamples(), hi = gp.engine(Quality::Max).latencySamples();
    std::printf("  online L=%d, max L=%d, core L=%d, reported common L=%d (%.1f ms)\n", lo, hi, gp.coreLatencySamples(), L, L / 48.0);
    CHECK(gp.coreLatencySamples() == std::max(lo, hi), "common core latency");
    CHECK(L == gp.coreLatencySamples() + gp.voicing().latencySamples(), "reported latency = core + voicing");
    // v1.5.0: the neutral (development) core is exact delayed dry at unity; the product
    // adds the faint base saturation there (deliberate revision of the v1.1.0 test).
    gp.setNeutral(true);
    for (Quality q : {Quality::Online, Quality::Max}) {
        gp.setQuality(q); gp.reset();
        const size_t len = 30000;
        std::vector<float> a(len), b(len), oa(len), ob(len);
        std::mt19937 rng(5); std::uniform_real_distribution<float> u(-0.5f, 0.5f);
        for (size_t i = 0; i < len; ++i) { a[i] = u(rng); b[i] = u(rng); }
        size_t pos = 0;
        while (pos < len) {
            const int n = int(std::min<size_t>(256, len - pos));
            const float* ip[2] = {a.data() + pos, b.data() + pos}; float* op[2] = {oa.data() + pos, ob.data() + pos};
            gp.process<float>(ip, op, 2, n, nullptr, nullptr);
            pos += n;
        }
        double err = 0; for (size_t i = L; i < len; ++i) err = std::max(err, double(std::abs(oa[i] - a[i - L])));
        CHECK(err == 0.0, "quality %d neutral unity delayed dry err %g", int(q), err);
    }
    gp.setNeutral(false);
    gp.setQuality(Quality::Online);
    gp.setOffline(true);
    CHECK(gp.effectiveQuality() == Quality::Max, "offline forces Max");
    gp.setOffline(false);
    CHECK(gp.effectiveQuality() == Quality::Online, "online restored");
    // bypass = delayed dry, latency preserved
    gp.reset(); gp.setBypass(true); gp.reset();
    const size_t len = 4000;
    std::vector<double> a(len), o(len);
    for (size_t i = 0; i < len; ++i) a[i] = std::sin(i * 0.01);
    std::vector<double> pc(len, 7.0);
    const double* ip[1] = {a.data()}; double* op[1] = {o.data()};
    GlideProcessor mono; mono.prepare(48000, 4000, 1); mono.setBypass(true); mono.reset();
    mono.process<double>(ip, op, 1, int(len), pc.data(), nullptr);
    double err = 0; for (size_t i = mono.latencySamples(); i < len; ++i) err = std::max(err, std::abs(o[i] - a[i - mono.latencySamples()]));
    CHECK(err == 0.0, "bypass delayed dry err %g", err);
}

int main() {
    testPitchMath();
    testAutomation();
    testDrawCurve();
    testLatencyAndUnity();
    testSection7();
    testHeldPitch();
    testStereo();
    testSharedSynthesis();
    testOnsetCausality();
    testReturnToZero();
    testProcessorContract();
    std::printf("\n%d checks passed, %d failed\n", gPass, gFail);
    return gFail ? 1 : 0;
}

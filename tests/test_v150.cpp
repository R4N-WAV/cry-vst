// Cry v1.5.0 contract tests: settled-unity route, output guard (fault injection),
// MIX / IN-OUT routing and the private voicing stages.  Linked with the diagnostic
// engine build (GLIDE_FAULT_INJECTION); the plug-in never contains the hooks.
#include "glide/glide_processor.h"
#include "glide/voicing.h"

#include <cmath>
#include <complex>
#include <cstdio>
#include <functional>
#include <numbers>
#include <random>
#include <string>
#include <vector>

using namespace glide;

static int gFail = 0, gPass = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++gFail; std::printf("  FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond); std::printf(__VA_ARGS__); std::printf("\n"); } else { ++gPass; std::printf("  ok: "); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
static void section(const char* s) { std::printf("[%s]\n", s); }

constexpr double F = 48000.0;
constexpr double kPi = std::numbers::pi_v<double>;

using Sig = std::vector<std::vector<double>>;

static Sig strings(size_t len, unsigned seed = 1) {
    // a stereo, bowed-string-like test signal: harmonic stack with vibrato, slow
    // swells, decorrelated noise; deterministic
    Sig x(2, std::vector<double>(len));
    std::mt19937 rng(seed); std::normal_distribution<double> nd(0, 1);
    double ph = 0, ph2 = 0;
    for (size_t i = 0; i < len; ++i) {
        const double t = i / F;
        const double f = 196.0 * std::exp2(0.25 / 12.0 * std::sin(2 * kPi * 5.2 * t));
        ph += 2 * kPi * f / F; ph2 += 2 * kPi * 1.5 * f / F;
        double s = 0;
        for (int h = 1; h <= 18; ++h) s += std::sin(h * ph + 0.3 * h) / (h * 1.2);
        double s2 = 0;
        for (int h = 1; h <= 10; ++h) s2 += std::sin(h * ph2 + 0.7 * h) / (h * 1.5);
        const double env = 0.12 * (0.6 + 0.4 * std::sin(2 * kPi * 0.37 * t));
        x[0][i] = env * (s + 0.4 * s2) + 0.004 * nd(rng);
        x[1][i] = env * (0.8 * s - 0.3 * s2) + 0.004 * nd(rng);
    }
    return x;
}

struct RunOpts {
    std::function<double(size_t)> pitch = [](size_t) { return 0.0; };
    std::function<double(size_t)> mix = [](size_t) { return 1.0; };
    double timbre = 1.0;   // HOLD
    std::function<int()> block = [] { return 512; };
    bool neutral = false;
    double bpm = 120.0;
    std::function<void(GlideProcessor&)> setup;
};

static Sig run(const Sig& x, const RunOpts& o, GlideProcessor* keep = nullptr) {
    GlideProcessor local;
    GlideProcessor& gp = keep ? *keep : local;
    gp.setQuality(Quality::Max);
    gp.setNeutral(o.neutral);
    gp.prepare(F, 512, int(x.size()));
    if (o.setup) o.setup(gp);
    const size_t len = x[0].size();
    Sig y(x.size(), std::vector<double>(len, 0.0));
    std::vector<double> p(len), q(len, o.timbre), m(len);
    for (size_t i = 0; i < len; ++i) { p[i] = o.pitch(i); m[i] = o.mix(i); }
    size_t pos = 0;
    while (pos < len) {
        const int n = int(std::min<size_t>(size_t(o.block()), len - pos));
        const double* ip[2]; double* op[2];
        for (size_t c = 0; c < x.size(); ++c) { ip[c] = x[c].data() + pos; op[c] = y[c].data() + pos; }
        gp.setTransport(o.bpm, false);
        gp.process<double>(ip, op, int(x.size()), n, p.data() + pos, q.data() + pos, m.data() + pos);
        pos += size_t(n);
    }
    return y;
}

static double toneDb(const std::vector<double>& y, size_t a, size_t b, double hz) {   // RMS of the hz component
    std::complex<double> acc = 0;
    for (size_t i = a; i < b; ++i) acc += y[i] * std::polar(1.0, -2 * kPi * hz * double(i) / F);
    const double amp = 2.0 * std::abs(acc) / double(b - a);
    return 20 * std::log10(std::max(amp, 1e-15));
}

// Independent expected unity transfer: base saturation on dry delayed by the core latency.
static Sig expectedUnity(const Sig& x, int coreL) {
    Saturator s; s.prepare(int(x.size()), VoicingConfig{}.satK);
    const size_t len = x[0].size();
    Sig y(x.size(), std::vector<double>(len, 0.0));
    std::vector<double> a(len, VoicingConfig{}.satA0), d(len);
    for (size_t c = 0; c < x.size(); ++c) {
        for (size_t i = 0; i < len; ++i) d[i] = i >= size_t(coreL) ? x[c][i - coreL] : 0.0;
        s.process(int(c), d.data(), y[c].data(), a.data(), int(len));
    }
    return y;
}

static void testUnityRoute() {
    section("settled unity: product output == independent unity transfer; first non-zero sample engages");
    const size_t len = size_t(6 * F);
    const Sig x = strings(len);
    GlideProcessor gp;
    RunOpts o;
    const Sig y = run(x, o, &gp);
    const Sig e = expectedUnity(x, gp.coreLatencySamples());
    double err = 0;
    for (int c = 0; c < 2; ++c) for (size_t i = 0; i < len; ++i) err = std::max(err, std::abs(y[c][i] - e[c][i]));
    CHECK(err == 0.0, "Pitch 0 / HOLD for 6 s: max |product - independent unity transfer| = %g", err);
    CHECK(gp.guard().stats().faults == 0 && gp.guard().stats().unityChecked > 0, "guard: %llu unity samples checked, %llu faults",
          (unsigned long long)gp.guard().stats().unityChecked, (unsigned long long)gp.guard().stats().faults);
    // exact neutral: the neutral core is exactly delayed dry
    RunOpts on; on.neutral = true;
    GlideProcessor gn;
    const Sig yn = run(x, on, &gn);
    const int L = gn.latencySamples();
    double en = 0; for (size_t i = size_t(L); i < len; ++i) en = std::max(en, std::abs(yn[0][i] - x[0][i - L]));
    CHECK(en == 0.0, "neutral core at settled zero: exact delayed dry (err %g)", en);

    // +0.01 st at t = 3 s must engage (no dead zone), and nothing changes before the grain reaches it
    for (double cents : {+1.0, -1.0}) {
        RunOpts ob; ob.neutral = true;
        const size_t t0 = size_t(3 * F);
        ob.pitch = [=](size_t i) { return i >= t0 ? cents / 100.0 : 0.0; };
        GlideProcessor gb;
        const Sig yb = run(x, ob, &gb);
        size_t first = len;
        for (size_t i = size_t(L); i < len; ++i) if (std::abs(yb[0][i] - x[0][i - L]) > 1e-9) { first = i - size_t(L); break; }
        CHECK(first < len && first + 4096 >= t0 && first <= t0 + 8, "%+.0f cent at input %zu: output first departs from dry at input index %zu", cents, t0, first);
        // the engine really shifts: phase drift vs dry grows over the remaining 3 s
        double d2 = 0; for (size_t i = len - 4800; i < len; ++i) d2 += (yb[0][i] - x[0][i - L]) * (yb[0][i] - x[0][i - L]);
        CHECK(d2 > 1e-6, "%+.0f cent: output differs from dry at the end (residual energy %g)", cents, d2);
    }

    // a bend, then back to zero: the route re-engages, the engine is settled, output returns
    // to the exact unity transfer
    RunOpts br;
    br.pitch = [](size_t i) { const double t = i / F; return (t > 1.0 && t < 2.0) ? -3.0 * std::sin(kPi * (t - 1.0)) : 0.0; };
    GlideProcessor g2;
    const Sig y2 = run(x, br, &g2);
    double tailErr = 0;
    for (int c = 0; c < 2; ++c) for (size_t i = size_t(4.0 * F); i < len; ++i) tailErr = std::max(tailErr, std::abs(y2[c][i] - e[c][i]));
    CHECK(tailErr == 0.0, "after a -3 st bend returns to 0: exact unity transfer again from 4 s (err %g); engine settles %llu",
          tailErr, (unsigned long long)g2.diag().engineSettles);
    CHECK(g2.guard().stats().faults == 0, "no guard fault across the bend (%llu)", (unsigned long long)g2.guard().stats().faults);
}

static void testFaultInjection() {
    section("fault injection (diagnostic build): nothing escapes to the host buffer");
    const size_t len = size_t(5 * F);
    const Sig x = strings(len, 3);
    struct Case { const char* name; FaultInject f; double pitch; bool expectFault; };
    const Case cases[] = {
        {"finite 15 kHz full-level tone in the core, unity", FaultInject::CoreTone, 0.0, false},
        {"NaN in the core, unity", FaultInject::CoreNaN, 0.0, false},
        {"Inf in the core, unity", FaultInject::CoreInf, 0.0, false},
        {"finite tone after voicing (last wet stage), unity", FaultInject::PostVoicingTone, 0.0, true},
        {"finite tone after MIX (final stage), unity", FaultInject::FinalTone, 0.0, true},
        {"NaN in the core, -3 st", FaultInject::CoreNaN, -3.0, true},
        {"Inf in the core, +5 st", FaultInject::CoreInf, 5.0, true},
        {"poisoned engine phase state, -12 st", FaultInject::EngineState, -12.0, true},
    };
    for (const auto& cs : cases) {
        GlideProcessor gp;
        RunOpts o;
        o.pitch = [&](size_t) { return cs.pitch; };
        o.setup = [&](GlideProcessor& g) { g.injectFault(cs.f, int64_t(2.0 * F), int64_t(0.5 * F)); };
        const Sig y = run(x, o, &gp);
        long nonfinite = 0; double mx = 0;
        for (int c = 0; c < 2; ++c) for (double v : y[c]) { if (!std::isfinite(v)) ++nonfinite; else mx = std::max(mx, std::abs(v)); }
        const double tone = toneDb(y[0], size_t(2.0 * F), size_t(2.5 * F), 15000.0);
        const double toneIn = toneDb(x[0], size_t(2.0 * F) - size_t(gp.latencySamples()), size_t(2.5 * F) - size_t(gp.latencySamples()), 15000.0);
        const auto& st = gp.guard().stats();
        const bool ok = nonfinite == 0 && mx < 1.0 && tone < -60.0 && (cs.expectFault ? st.faults > 0 : true);
        CHECK(ok, "%-52s nonfinite=%ld max=%.3f 15k=%.1f dBFS (input %.1f) faults=%llu first@%lld (inject@%lld) latched=%d",
              cs.name, nonfinite, mx, tone, toneIn, (unsigned long long)st.faults, (long long)st.firstFaultSample,
              (long long)(2.0 * F), int(st.latched));
        if (cs.expectFault && st.firstFaultSample >= 0 && cs.f != FaultInject::EngineState)
            CHECK(st.firstFaultSample <= int64_t(2.0 * F) && st.firstFaultSample + 512 > int64_t(2.0 * F),
                  "  contained in the block that contained the first faulty sample");
    }
}

static void testNoFalseTrips() {
    section("guard: zero false trips on valid loud / bright / moving material");
    const size_t len = size_t(12 * F);
    Sig x = strings(len, 7);
    // hot passage (+12 dB) and a legit bright tone
    for (size_t i = size_t(4 * F); i < size_t(6 * F); ++i) for (int c = 0; c < 2; ++c) x[c][i] *= 4.0;
    for (size_t i = size_t(7 * F); i < size_t(9 * F); ++i) for (int c = 0; c < 2; ++c) x[c][i] += 0.3 * std::sin(2 * kPi * 15000.0 * i / F + c);
    const std::pair<const char*, std::function<double(size_t)>> gestures[] = {
        {"zero", [](size_t) { return 0.0; }},
        {"-12 held", [](size_t) { return -12.0; }},
        {"+12 held", [](size_t) { return 12.0; }},
        {"sweep +-12, reversals", [](size_t i) { return 12.0 * std::sin(2 * kPi * 0.31 * i / F); }},
        {"fast steps 0/+7/-7", [](size_t i) { const int k = int(i / (0.25 * F)) % 3; return k == 0 ? 0.0 : k == 1 ? 7.0 : -7.0; }},
        {"tiny bends +-1 cent through zero", [](size_t i) { return 0.01 * std::sin(2 * kPi * 0.5 * i / F); }},
    };
    for (const auto& [name, fn] : gestures) {
        for (double timbre : {0.0, 1.0}) {
            GlideProcessor gp;
            RunOpts o; o.pitch = fn; o.timbre = timbre;
            unsigned s = 9; o.block = [&s] { s = s * 1103515245u + 12345u; return int(1 + (s >> 16) % 512); };
            const Sig y = run(x, o, &gp);
            (void)y;
            CHECK(gp.guard().stats().faults == 0, "%-34s %s: faults=%llu (unity samples checked %llu)", name, timbre ? "HOLD  " : "FOLLOW",
                  (unsigned long long)gp.guard().stats().faults, (unsigned long long)gp.guard().stats().unityChecked);
        }
    }
}

static void testMixBypass() {
    section("MIX and IN/OUT routing");
    const size_t len = size_t(3 * F);
    const Sig x = strings(len, 11);
    GlideProcessor g0; RunOpts o0; o0.pitch = [](size_t) { return -5.0; }; o0.mix = [](size_t) { return 0.0; };
    const Sig y0 = run(x, o0, &g0);
    const int L = g0.latencySamples();
    double e0 = 0; for (int c = 0; c < 2; ++c) for (size_t i = size_t(L); i < len; ++i) e0 = std::max(e0, std::abs(y0[c][i] - x[c][i - L]));
    CHECK(e0 == 0.0, "MIX 0 at -5 st: exact aligned dry (err %g)", e0);
    GlideProcessor gb; RunOpts ob; ob.pitch = [](size_t) { return 7.0; }; ob.setup = [](GlideProcessor& g) { g.setBypass(true); g.reset(); };
    const Sig yb = run(x, ob, &gb);
    double eb = 0; for (int c = 0; c < 2; ++c) for (size_t i = size_t(L); i < len; ++i) eb = std::max(eb, std::abs(yb[c][i] - x[c][i - L]));
    CHECK(eb == 0.0, "IN/OUT = OUT at +7 st: exact aligned dry, same latency (err %g)", eb);
    // midpoint against the explicit sum of the two end-point renders
    GlideProcessor g1, gh; RunOpts o1; o1.pitch = [](size_t) { return -5.0; };
    RunOpts oh = o1; oh.mix = [](size_t) { return 0.5; };
    const Sig y1 = run(x, o1, &g1), yh = run(x, oh, &gh);
    double eh = 0; for (int c = 0; c < 2; ++c) for (size_t i = size_t(L) + 4800; i < len; ++i) eh = std::max(eh, std::abs(yh[c][i] - 0.5 * (y1[c][i] + y0[c][i])));
    CHECK(eh < 1e-12, "MIX 0.5 == 0.5 dry + 0.5 wet (err %g)", eh);
    // unity at 50%: aligned transfer
    GlideProcessor gu; RunOpts ou; ou.mix = [](size_t) { return 0.5; };
    const Sig yu = run(x, ou, &gu);
    const Sig eu = expectedUnity(x, gu.coreLatencySamples());
    double ue = 0; for (int c = 0; c < 2; ++c) for (size_t i = size_t(L) + 4800; i < len; ++i) ue = std::max(ue, std::abs(yu[c][i] - (0.5 * x[c][i - L] + 0.5 * eu[c][i])));
    CHECK(ue < 1e-12, "MIX 0.5 at unity == 0.5 aligned dry + 0.5 unity transfer (err %g)", ue);
}

static void testSaturation() {
    section("saturation law (isolated, oversampled branch): THD and fundamental gain");
    for (double lev : {-30.0, -18.0, -6.0, 0.0}) {
        for (double u : {0.0, 0.5, 1.0}) {
            const double a = 0.012 + 0.075 * u;
            Saturator s; s.prepare(1, 2.4);
            const size_t len = 96000;
            std::vector<double> x(len), y(len), al(len, a);
            for (size_t i = 0; i < len; ++i) x[i] = std::pow(10.0, lev / 20) * std::sin(2 * kPi * 1000.0 * i / F);
            s.process(0, x.data(), y.data(), al.data(), int(len));
            // 1000 Hz in 48 kHz: exact bins over 0.5 s windows
            const size_t a0 = 48000, b0 = 96000;
            const double fund = toneDb(y, a0, b0, 1000.0);
            double hp = 0;
            for (int h = 2; h <= 20; ++h) { if (h * 1000.0 >= F / 2) break; hp += std::pow(10.0, toneDb(y, a0, b0, 1000.0 * h) / 10.0); }
            const double thd = 100.0 * std::sqrt(hp) / std::pow(10.0, fund / 20.0);
            std::printf("    %+5.0f dBFS u=%.1f THD %.5f %%  fundamental gain %+.4f dB\n", lev, u, thd, fund - lev);
            if (lev == 0.0 && u == 1.0) CHECK(thd > 0.5 && thd < 1.5 && fund - lev > -0.6, "0 dBFS u=1: THD %.3f%% (pack seed ~0.92%%)", thd);
            if (lev == -30.0 && u == 0.0) CHECK(thd < 0.01, "-30 dBFS u=0: THD %.5f%% (faint)", thd);
        }
    }
    // aliasing: a strong clean 15 kHz sine at u = 1 must not create low-frequency aliases
    Saturator s; s.prepare(1, 2.4);
    const size_t len = 96000;
    std::vector<double> x(len), y(len), al(len, 0.087);
    for (size_t i = 0; i < len; ++i) x[i] = 0.9 * std::sin(2 * kPi * 15000.0 * i / F);
    s.process(0, x.data(), y.data(), al.data(), int(len));
    // 3rd harmonic 45 kHz would alias to 3 kHz in a naive implementation
    const double alias = toneDb(y, 48000, 96000, 3000.0);
    CHECK(alias < -100.0, "0.9 FS 15 kHz sine at u=1: alias at 3 kHz %.1f dBFS (naive law would give about -55)", alias);
}

static void testVoicingStages() {
    section("voicing stages: zero at u=0, symmetry, width mono fold-down, tape repeat times and loop gain");
    // tape return: unit impulse through the voicing chain alone at u = 1, 120 BPM
    {
        Voicing v; v.prepare(F, 2, 512);
        VoicingTaps t; t.sat = false; t.eq = false; t.width = false; v.setTaps(t);
        const size_t len = 30000;
        std::vector<double> l(len, 0.0), r(len, 0.0), u(len, 1.0);
        l[100] = 1.0;
        for (size_t pos = 0; pos < len; pos += 512) {
            const int n = int(std::min<size_t>(512, len - pos));
            double* ch[2] = {l.data() + pos, r.data() + pos};
            v.process(ch, 2, n, u.data() + pos, 120.0, false);
        }
        const int D = Saturator::kDelay;
        double area[3];
        for (int k = 1; k <= 3; ++k) { area[k - 1] = 0; for (size_t i = 100 + D + 6000 * k - 2; i < 100 + D + 6000 * (k + 1) - 2; ++i) area[k - 1] += l[i]; }
        double pre = 0; for (size_t i = 100 + D + 2; i < 100 + D + 6000 - 2; ++i) pre += std::abs(l[i]);
        std::printf("    repeat areas %.8f %.8f %.8f  (ratio %.6f, %.6f)\n", area[0], area[1], area[2], area[1] / area[0], area[2] / area[1]);
        const double want = std::pow(10.0, VoicingConfig{}.echoReturnDb / 20.0);   // v1.6.0: -30 dB (v1.5.0: -48)
        CHECK(std::abs(area[0] - want) < 2e-6 * want / 0.00398107 && std::abs(area[1] / area[0] - 0.5) < 2e-5 && pre < 1e-12,
              "120 BPM: repeats every 6000 samples, first area %.8f (%.0f dB), loop ratio %.7f (0.5)", area[0], VoicingConfig{}.echoReturnDb, area[1] / area[0]);
    }
    // 90 BPM delay 8000
    {
        Voicing v; v.prepare(F, 1, 512);
        VoicingTaps t; t.sat = false; t.eq = false; t.width = false; v.setTaps(t);
        const size_t len = 20000;
        std::vector<double> l(len, 0.0), u(len, 1.0);
        l[0] = 1.0;
        for (size_t pos = 0; pos < len; pos += 512) { const int n = int(std::min<size_t>(512, len - pos)); double* ch[1] = {l.data() + pos}; v.process(ch, 1, n, u.data() + pos, 90.0, false); }
        size_t pk = 1000; for (size_t i = 1000; i < 12000; ++i) if (std::abs(l[i]) > std::abs(l[pk])) pk = i;
        CHECK(pk >= size_t(Saturator::kDelay + 8000) && pk < size_t(Saturator::kDelay + 8010), "90 BPM: first repeat peak at %zu (delay 8000 + %d)", pk, Saturator::kDelay);
    }
    // half strength at +-6: return amplitude half of +-12
    {
        double rets[2];
        int k = 0;
        for (double uu : {0.5, 1.0}) {
            Voicing v; v.prepare(F, 1, 512);
            VoicingTaps t; t.sat = false; t.eq = false; t.width = false; v.setTaps(t);
            std::vector<double> l(20000, 0.0), u(20000, uu); l[0] = 1.0;
            for (size_t pos = 0; pos < 20000; pos += 512) { const int n = int(std::min<size_t>(512, 20000 - pos)); double* ch[1] = {l.data() + pos}; v.process(ch, 1, n, u.data() + pos, 120.0, false); }
            double a = 0; for (size_t i = 6000; i < 12000; ++i) a += l[i];
            rets[k++] = a;
        }
        CHECK(std::abs(rets[0] / rets[1] - 0.5) < 1e-9, "return at u=0.5 is half of u=1 (ratio %.9f): linear in u, not quadratic", rets[0] / rets[1]);
    }
    // no old repeats on a new bend after zero
    {
        Voicing v; v.prepare(F, 1, 512);
        VoicingTaps t; t.sat = false; t.eq = false; t.width = false; v.setTaps(t);
        const size_t len = size_t(4 * F);
        std::vector<double> l(len, 0.0), u(len, 0.0);
        for (size_t i = 0; i < len; ++i) {
            const double tt = i / F;
            u[i] = (tt < 1.0) ? 1.0 : (tt >= 2.0 ? 1.0 : 0.0);
            l[i] = tt < 0.9 ? 0.5 * std::sin(2 * kPi * 440 * tt) : 0.0;   // program stops before zero
        }
        for (size_t pos = 0; pos < len; pos += 512) { const int n = int(std::min<size_t>(512, len - pos)); double* ch[1] = {l.data() + pos}; v.process(ch, 1, n, u.data() + pos, 120.0, false); }
        double after = 0; for (size_t i = size_t(2.0 * F); i < len; ++i) after = std::max(after, std::abs(l[i]));
        CHECK(after == 0.0, "after a return to zero and a new bend on silence: no old repeats (max %g)", after);
    }
    // EQ and width exactly zero at u = 0; width mono fold-down; sign symmetry is structural (u = |p|/12)
    {
        const size_t len = size_t(2 * F);
        Sig x = strings(len, 5);
        for (double uu : {0.0, 1.0}) {
            Voicing v; v.prepare(F, 2, 512);
            VoicingTaps t; t.sat = false; t.echo = false; v.setTaps(t);
            Sig y = x;
            std::vector<double> u(len, uu);
            for (size_t pos = 0; pos < len; pos += 512) { const int n = int(std::min<size_t>(512, len - pos)); double* ch[2] = {y[0].data() + pos, y[1].data() + pos}; v.process(ch, 2, n, u.data() + pos, 120.0, false); }
            double diff = 0, mono = 0;
            for (size_t i = Saturator::kDelay; i < len; ++i) {
                diff = std::max(diff, std::abs(y[0][i] - x[0][i - Saturator::kDelay]));
                // mono fold-down vs EQ-only reference is not separable here; check width alone below
            }
            if (uu == 0.0) CHECK(diff == 0.0, "EQ + width at u=0: exact (delayed) input (err %g)", diff);
            (void)mono;
        }
        // width alone: mono fold-down is exact for every delta.  v1.6.0 ships no added width (widthMaxDb 0);
        // the mechanism is still verified at the v1.5.0 calibration (0.12 dB).
        VoicingConfig wc; wc.widthMaxDb = 0.12;
        Voicing v; v.prepare(F, 2, 512, wc);
        VoicingTaps t; t.sat = false; t.echo = false; t.eq = false; v.setTaps(t);
        // a narrow stereo source (correlated, small side) so the guard allows width
        Sig n2(2, std::vector<double>(len));
        for (size_t i = 0; i < len; ++i) { const double s = std::sin(2 * kPi * 1200 * i / F) * 0.3; n2[0][i] = s * 1.05; n2[1][i] = s * 0.95; }
        Sig y = n2; std::vector<double> u(len, 1.0);
        for (size_t pos = 0; pos < len; pos += 512) { const int n = int(std::min<size_t>(512, len - pos)); double* ch[2] = {y[0].data() + pos, y[1].data() + pos}; v.process(ch, 2, n, u.data() + pos, 120.0, false); }
        double monoErr = 0, sideIn = 0, sideOut = 0;
        for (size_t i = size_t(F); i < len; ++i) {
            const size_t k = i - Saturator::kDelay;
            monoErr = std::max(monoErr, std::abs(0.5 * (y[0][i] + y[1][i]) - 0.5 * (n2[0][k] + n2[1][k])));
            sideIn += std::pow(0.5 * (n2[0][k] - n2[1][k]), 2); sideOut += std::pow(0.5 * (y[0][i] - y[1][i]), 2);
        }
        const double gainDb = 10 * std::log10(sideOut / sideIn);
        CHECK(20 * std::log10(std::max(monoErr, 1e-300)) < -110.0 && gainDb > 0.05 && gainDb <= 0.15,
              "width at u=1 on narrow stereo: side +%.3f dB (<= 0.15), mono residual %.1f dBFS (< -110)", gainDb, 20 * std::log10(std::max(monoErr, 1e-300)));
        // side-heavy material (the owner's strings case): restraint
        Sig sh(2, std::vector<double>(len));
        for (size_t i = 0; i < len; ++i) { const double a = std::sin(2 * kPi * 1500 * i / F) * 0.3, b = std::sin(2 * kPi * 1500 * i / F + 2.6) * 0.3; sh[0][i] = a; sh[1][i] = b; }
        Voicing v2; v2.prepare(F, 2, 512, wc); v2.setTaps(t);
        Sig y2 = sh;
        for (size_t pos = 0; pos < len; pos += 512) { const int n = int(std::min<size_t>(512, len - pos)); double* ch[2] = {y2[0].data() + pos, y2[1].data() + pos}; v2.process(ch, 2, n, u.data() + pos, 120.0, false); }
        double s0 = 0, s1 = 0;
        for (size_t i = size_t(F); i < len; ++i) { const size_t k = i - Saturator::kDelay; s0 += std::pow(sh[0][k] - sh[1][k], 2); s1 += std::pow(y2[0][i] - y2[1][i], 2); }
        CHECK(10 * std::log10(s1 / s0) < 0.005, "side-dominant source: added side %.4f dB (guard wins)", 10 * std::log10(s1 / s0));
        // hard-left: no leak into the silent channel
        Sig hl(2, std::vector<double>(len, 0.0));
        for (size_t i = 0; i < len; ++i) hl[0][i] = 0.3 * std::sin(2 * kPi * 900 * i / F);
        Voicing v3; v3.prepare(F, 2, 512, wc); v3.setTaps(t);
        for (size_t pos = 0; pos < len; pos += 512) { const int n = int(std::min<size_t>(512, len - pos)); double* ch[2] = {hl[0].data() + pos, hl[1].data() + pos}; v3.process(ch, 2, n, u.data() + pos, 120.0, false); }
        double leak = 0; for (size_t i = 0; i < len; ++i) leak = std::max(leak, std::abs(hl[1][i]));
        CHECK(leak < 1e-6, "hard-left source at u=1: right channel stays silent (max %g)", leak);
        // v1.6.0 default: the width stage adds nothing at full bend
        Voicing v4; v4.prepare(F, 2, 512); v4.setTaps(t);
        Sig y4 = n2;
        for (size_t pos = 0; pos < len; pos += 512) { const int n = int(std::min<size_t>(512, len - pos)); double* ch[2] = {y4[0].data() + pos, y4[1].data() + pos}; v4.process(ch, 2, n, u.data() + pos, 120.0, false); }
        double werr = 0; for (size_t i = Saturator::kDelay; i < len; ++i) for (int c = 0; c < 2; ++c) werr = std::max(werr, std::abs(y4[c][i] - n2[c][i - Saturator::kDelay]));
        CHECK(werr == 0.0, "v1.6.0 default: width stage adds no side gain at u=1 (max diff %g)", werr);
    }
}

static void testPartitions() {
    section("full product: block-partition independence");
    const size_t len = size_t(4 * F);
    const Sig x = strings(len, 13);
    RunOpts a; a.pitch = [](size_t i) { return 9.0 * std::sin(2 * kPi * 0.4 * i / F); }; a.mix = [](size_t i) { return i < 96000 ? 1.0 : 0.7; };
    RunOpts b = a; unsigned s = 3; b.block = [&s] { s = s * 1103515245u + 12345u; const int k = int(s >> 16) % 6; const int sizes[6] = {1, 63, 64, 257, 512, 511}; return sizes[k]; };
    GlideProcessor ga, gb;
    const Sig ya = run(x, a, &ga), yb = run(x, b, &gb);
    double m = 0; for (int c = 0; c < 2; ++c) for (size_t i = 0; i < len; ++i) m = std::max(m, std::abs(ya[c][i] - yb[c][i]));
    CHECK(m < 1e-9, "512 blocks vs 1/63/64/257/511/512 mix: max diff %g", m);
}

int main() {
    testUnityRoute();
    testFaultInjection();
    testNoFalseTrips();
    testMixBypass();
    testSaturation();
    testVoicingStages();
    testPartitions();
    std::printf("\n%d checks passed, %d failed\n", gPass, gFail);
    return gFail ? 1 : 0;
}

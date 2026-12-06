// Cry v1.6.0 tests (SDK-free): semitone text and wire conversion, formant Hold law, voicing, phase.
#include "../plugin/source/cry_pitch_text.h"
#include "glide/glide_processor.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <functional>
#include <cstdio>
#include <numbers>
#include <random>
#include <string>
#include <vector>

namespace PT = Cry::PitchText;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, ...) do { if (cond) { ++g_pass; } else { ++g_fail; std::printf("  FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
#define OK(cond, ...) do { if (cond) { ++g_pass; std::printf("  ok: "); std::printf(__VA_ARGS__); std::printf("\n"); } else { ++g_fail; std::printf("  FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static void testPitchText() {
    std::printf("[pitch text: canonical conversion, all 2401 cent values, parser]\n");
    // Data Pack §2 table
    struct Row { const char* typed; double n; const char* shown; };
    const Row rows[] = {{"-12", 0.0, "-12.00 st"}, {"-2", 5.0 / 12.0, "-2.00 st"}, {"-0.01", 1199.0 / 2400.0, "-0.01 st"},
                        {"0", 0.5, "0.00 st"}, {"+0.01", 1201.0 / 2400.0, "+0.01 st"}, {"+2.5", 29.0 / 48.0, "+2.50 st"}, {"+12", 1.0, "+12.00 st"}};
    for (const auto& r : rows) {
        double st = 99;
        const bool ok = PT::parse(r.typed, st, nullptr);
        const double n = PT::stToNorm(st);
        CHECK(ok && std::abs(n - r.n) < 1e-15 && PT::format(PT::normToSt(r.n)) == r.shown, "%s -> n %.17g (want %.17g) shown %s", r.typed, n, r.n, PT::format(PT::normToSt(r.n)).c_str());
    }
    OK(true, "Data Pack table: -12, -2 (5/12), -0.01, 0 (.5), +0.01, +2.5 (29/48), +12");
    // every cent: n -> text -> n within display precision; text -> n -> text identical
    double worst = 0.0; int textMismatch = 0;
    for (int c = -1200; c <= 1200; ++c) {
        const double n = (c + 1200) / 2400.0;
        const std::string t = PT::format(PT::normToSt(n));
        double st = 99;
        if (!PT::parse(t, st, nullptr)) { ++textMismatch; continue; }
        worst = std::max(worst, std::abs(st - c / 100.0));
        if (PT::format(st) != t) ++textMismatch;
        // typed plain number
        char b[32]; std::snprintf(b, sizeof b, "%.2f", c / 100.0);
        double st2 = 99;
        if (!PT::parse(b, st2, nullptr) || std::abs(PT::stToNorm(st2) - n) > 1e-12) ++textMismatch;
    }
    OK(worst <= 0.005 && textMismatch == 0, "2401 cent values round-trip: worst %.2g st (<= 0.005), %d text mismatches", worst, textMismatch);
    // display never shows -0.00
    OK(PT::format(-1e-9) == "0.00 st" && PT::format(-0.004) == "0.00 st" && PT::format(PT::normToSt(0.5 - 1e-12)) == "0.00 st", "no negative zero in the display");
    // accepted forms
    struct In { const char* s; double st; };
    const In good[] = {{"\xE2\x88\x92" "2", -2.0}, {"\xE2\x80\x93" "2", -2.0}, {"-2 st", -2.0}, {"  -2.00st  ", -2.0}, {"- 2", -2.0},
                       {"0.5", 0.5}, {"+0,5", 0.5}, {"-3,25", -3.25}, {"7", 7.0}, {"-250c", -2.5}, {"+50 ct", 0.5}, {"-327 cents", -3.27},
                       {"12", 12.0}, {"-12.004", -12.0}, {"2 semitones", 2.0}, {"2 SEMI", 2.0}, {".5", 0.5}, {"\xC2\xA0" "-1", -1.0}};
    int bad = 0;
    for (const auto& g : good) { double st = 99; if (!PT::parse(g.s, st, nullptr) || std::abs(st - g.st) > 1e-12) { ++bad; std::printf("    rejected/wrong: '%s' -> %g\n", g.s, st); } }
    OK(bad == 0, "accepted: U+2212 and en-dash minus, st/semitones/cents units, comma decimal, '0.5' = +0.50 st, whitespace around");
    const char* rejects[] = {"", "  ", "st", "-", "+-2", "--2", "2-", "1 2", "1.2.3", "1,2.3", "2 stx", "2st junk", "nan", "inf", "1e3", "12.01", "-13", "+0x10", "2 % ", "5 Hz"};
    bad = 0;
    for (const char* r : rejects) { double st = 77; if (PT::parse(r, st, nullptr) || st != 77) { ++bad; std::printf("    accepted: '%s'\n", r); } }
    OK(bad == 0, "rejected (value unchanged): trailing junk, two separators, split digits, non-finite, exponent, out of range, other units");
    std::string hint; double st = 1;
    PT::parse("13", st, &hint);
    OK(hint.find("-12.00 to +12.00") != std::string::npos && st == 1, "out-of-range input gives a range hint: '%s'", hint.c_str());
    // UTF-16 round trip of the minus sign
    char16_t w[16]; PT::utf8ToUtf16("\xE2\x88\x92" "2.00 st", w, 16);
    OK(w[0] == 0x2212 && PT::utf16ToUtf8(w) == "\xE2\x88\x92" "2.00 st", "UTF-8 <-> UTF-16 keeps U+2212");
    // host clip mapping (Data Pack §2 fallback)
    double q = 0;
    OK(PT::clipPoint(-2.0, 0.0, 1.0, q) && std::abs(q - 0.4166666666666667) < 1e-15, "clip point for -2 st at 0..1: %.9f (41.666667 %%)", q);
    OK(PT::clipPoint(-2.0, 0.25, 0.75, q) && std::abs(q - (5.0 / 12.0 - 0.25) / 0.5) < 1e-15 && !PT::clipPoint(-2.0, 0.5, 0.5, q) && !PT::clipPoint(-2.0, 0.5, 1.0, q),
       "clip limits a..b: q=(n-a)/(b-a); a=b and unreachable values flagged");
    // the rendered pitch for -2 st from 220 Hz
    OK(std::abs(220.0 * std::pow(2.0, PT::normToSt(5.0 / 12.0) / 12.0) - 195.99771799087) < 1e-9, "wire 5/12 -> ratio 2^(-2/12): 220 Hz -> 195.998 Hz");
}

// ---------------------------------------------------------------- phase contract (Data Pack §3)
using glide::GlideProcessor; using glide::Quality;
constexpr double kF = 48000.0;
constexpr double kPi = std::numbers::pi_v<double>;
using Sig = std::vector<std::vector<double>>;

static Sig render(const Sig& x, double st, double mix, Quality q = Quality::Max, bool voicing = true, GlideProcessor* keep = nullptr,
                  bool bypass = false) {
    GlideProcessor local; GlideProcessor& gp = keep ? *keep : local;
    gp.setQuality(q);
    gp.setNeutral(!voicing);
    gp.prepare(kF, 512, int(x.size()));
    gp.setBypass(bypass); gp.reset();
    const size_t len = x[0].size();
    Sig y(x.size(), std::vector<double>(len, 0.0));
    std::vector<double> p(512, st), t(512, 1.0), m(512, mix);
    for (size_t pos = 0; pos < len; pos += 512) {
        const int n = int(std::min<size_t>(512, len - pos));
        const double* ip[2]; double* op[2];
        for (size_t c = 0; c < x.size(); ++c) { ip[c] = x[c].data() + pos; op[c] = y[c].data() + pos; }
        gp.setTransport(120.0, false);
        gp.process<double>(ip, op, int(x.size()), n, p.data(), t.data(), m.data());
    }
    return y;
}
static Sig chirp(size_t len, double gain = 0.25) {   // 20 Hz .. 20 kHz log sweep, both channels
    Sig x(2, std::vector<double>(len));
    const double T = len / kF, f1 = 20.0, f2 = 20000.0, k = std::log(f2 / f1);
    for (size_t i = 0; i < len; ++i) { const double t = i / kF; x[0][i] = x[1][i] = gain * std::sin(2 * kPi * f1 * T / k * (std::exp(t / T * k) - 1.0)); }
    return x;
}
static Sig strings(size_t len, unsigned seed) {   // harmonic stack with vibrato plus a little noise
    Sig x(2, std::vector<double>(len));
    std::mt19937 rng(seed); std::normal_distribution<double> nd(0, 1);
    double ph = 0;
    for (size_t i = 0; i < len; ++i) {
        const double t = i / kF;
        ph += 2 * kPi * 196.0 * std::exp2(0.25 / 12.0 * std::sin(2 * kPi * 5.2 * t)) / kF;
        double s = 0; for (int h = 1; h <= 18; ++h) s += std::sin(h * ph + 0.3 * h) / (h * 1.2);
        x[0][i] = x[1][i] = 0.12 * s + 0.003 * nd(rng);
    }
    return x;
}
static double maxErrDelayed(const Sig& y, const Sig& x, int L, size_t from = 0) {
    double e = 0;
    for (size_t c = 0; c < y.size(); ++c) for (size_t i = std::max<size_t>(from, size_t(L)); i < y[c].size(); ++i) e = std::max(e, std::abs(y[c][i] - x[c][i - size_t(L)]));
    return e;
}
static double energy(const std::vector<double>& v, size_t a, size_t b) { double e = 0; for (size_t i = a; i < b; ++i) e += v[i] * v[i]; return e; }
// GCC-PHAT lag of b relative to a (positive: b late), integer search +-maxLag over [a0, a0 + n)
static int gccLag(const std::vector<double>& a, const std::vector<double>& b, size_t a0, size_t n, int maxLag, double* peakOut = nullptr) {
    double best = -1e300; int bl = 0;
    for (int l = -maxLag; l <= maxLag; ++l) {
        double s = 0, ea = 0, eb = 0;
        for (size_t i = a0; i < a0 + n; ++i) { const double u = a[i], v = b[i + l]; s += u * v; ea += u * u; eb += v * v; }
        const double r = s / std::sqrt(ea * eb + 1e-300);
        if (std::abs(r) > best) { best = std::abs(r); bl = l; if (peakOut) *peakOut = r; }
    }
    return bl;
}

static void testPhase() {
    std::printf("[phase: impulse/sweep nulls at unity for MIX 0/50/100, both qualities; stereo relations through the shifter]\n");
    const size_t len = size_t(2.0 * kF);
    // impulse and sweep at unity, every MIX position, both qualities, voicing on (the shipping graph)
    for (Quality q : {Quality::Online, Quality::Max}) {
        GlideProcessor g0; Sig imp(2, std::vector<double>(len, 0.0)); imp[0][1000] = imp[1][1000] = 0.5;
        for (double mix : {0.0, 0.5, 1.0}) {
            const Sig y = render(imp, 0.0, mix, q, true, &g0);
            const int L = g0.latencySamples();
            size_t pk = 0; for (size_t i = 0; i < len; ++i) if (std::abs(y[0][i]) > std::abs(y[0][pk])) pk = i;
            const double rest = energy(y[0], 0, len) - y[0][pk] * y[0][pk];
            CHECK(pk == size_t(1000 + L) && y[0][pk] == 0.5 && y[1][pk] == 0.5 && rest == 0.0, "impulse q%d mix %.1f: peak at %zu (want %d), %g, residual %g", int(q), mix, pk, 1000 + L, y[0][pk], rest);
            const Sig xs = chirp(len);
            const Sig ys = render(xs, 0.0, mix, q, true, &g0);
            const double e = maxErrDelayed(ys, xs, L);
            CHECK(e == 0.0, "sweep null q%d mix %.1f: max |y - x(n-L)| = %g", int(q), mix, e);
        }
        OK(true, "%s: unity impulse lands exactly at the reported latency L=%d, amplitude 1, nothing else; 20 Hz-20 kHz sweep nulls exactly at MIX 0/50/100",
           q == Quality::Max ? "Max" : "Online", g0.latencySamples());
    }
    {   // reported latency is identical in every state and quality
        GlideProcessor a, b, c; a.setQuality(Quality::Online); a.prepare(kF, 512, 2); b.setQuality(Quality::Max); b.prepare(kF, 512, 2);
        c.setQuality(Quality::Max); c.setBypass(true); c.prepare(kF, 512, 2);
        OK(a.latencySamples() == b.latencySamples() && b.latencySamples() == c.latencySamples(), "reported latency %d samples (%.2f ms) in Online, Max and bypass; tail %d samples",
           b.latencySamples(), 1000.0 * b.latencySamples() / kF, b.tailSamples());
    }
    // deliberately wide / side-only and hard-panned sources survive unity (Preserve)
    {
        Sig side = strings(len, 3); for (size_t i = 0; i < len; ++i) side[1][i] = -side[0][i];
        Sig hard = strings(len, 4); std::fill(hard[1].begin(), hard[1].end(), 0.0);
        GlideProcessor g; const Sig ys = render(side, 0.0, 1.0, Quality::Max, true, &g); const Sig yh = render(hard, 0.0, 1.0, Quality::Max, true, &g);
        OK(maxErrDelayed(ys, side, g.latencySamples()) == 0.0 && maxErrDelayed(yh, hard, g.latencySamples()) == 0.0,
           "side-only (R = -L) and hard-left sources pass unity untouched (exact delayed dry)");
    }
    {   // the shipped voicing (saturation, tone, tape return, width) is channel-symmetric
        Sig mono = strings(len, 6); GlideProcessor g;
        const Sig y = render(mono, 7.0, 1.0, Quality::Max, true, &g);
        double d = 0; for (size_t i = 0; i < len; ++i) d = std::max(d, std::abs(y[0][i] - y[1][i]));
        OK(d == 0.0, "+7 st with voicing: identical channels stay identical (max diff %g): no asymmetric tap or polarity", d);
    }
    // stereo relations through the shifter at +7 st and -5 st (pitch-only: voicing off)
    for (double st : {7.0, -5.0}) {
        const size_t a0 = size_t(0.8 * kF), b0 = len - 4800;
        Sig mono = strings(len, 5);
        GlideProcessor g; const Sig ym = render(mono, st, 1.0, Quality::Max, false, &g);
        double dm = 0; for (size_t i = 0; i < len; ++i) dm = std::max(dm, std::abs(ym[0][i] - ym[1][i]));
        Sig inv = mono; for (auto& v : inv[1]) v = -v;
        const Sig yi = render(inv, st, 1.0, Quality::Max, false, &g);
        double di = 0; for (size_t i = 0; i < len; ++i) di = std::max(di, std::abs(yi[0][i] + yi[1][i]));
        Sig lonly = mono; std::fill(lonly[1].begin(), lonly[1].end(), 0.0);
        const Sig yl = render(lonly, st, 1.0, Quality::Max, false, &g);
        const double leak = 10 * std::log10((energy(yl[1], a0, b0) + 1e-300) / energy(yl[0], a0, b0));
        Sig del = mono; for (size_t i = len; i-- > 0;) del[1][i] = i >= 12 ? mono[1][i - 12] : 0.0;
        const Sig yd = render(del, st, 1.0, Quality::Max, false, &g);
        double pk = 0; const int lag = gccLag(yd[0], yd[1], a0, size_t(0.5 * kF), 40, &pk);
        Sig half = mono; for (auto& v : half[1]) v *= 0.5;   // panned left by 6 dB
        const Sig yp = render(half, st, 1.0, Quality::Max, false, &g);
        const double pan = 10 * std::log10(energy(yp[1], a0, b0) / energy(yp[0], a0, b0));
        CHECK(dm == 0.0, "%+g st: identical channels stay identical (max diff %g)", st, dm);
        CHECK(di < 1e-7, "%+g st: inverted pair stays exactly inverted (max |L+R| %g)", st, di);
        CHECK(leak < -100.0, "%+g st: L-only input leaves R silent (%.1f dB)", st, leak);
        // a phase-locked shifter keeps each partial's interchannel phase (so its mono-fold cancellation), hence an
        // interchannel time offset tau becomes tau / r: 12 -> 8 samples at +7 st, 12 -> 16 at -5 st
        const int want = int(std::lround(12.0 / std::exp2(st / 12.0)));
        auto fold = [](const Sig& v, size_t a, size_t b) { double f = 0, e = 0; for (size_t i = a; i < b; ++i) { const double m = 0.5 * (v[0][i] + v[1][i]); f += m * m; e += 0.5 * (v[0][i] * v[0][i] + v[1][i] * v[1][i]); } return 10 * std::log10(f / e); };
        const double foldIn = fold(del, a0, b0), foldOut = fold(yd, a0, b0);
        CHECK(lag == want && pk > 0.9, "%+g st: R delayed 12 samples -> %d samples late (want %d = 12/r; r %.3f)", st, lag, want, pk);
        CHECK(std::abs(foldOut - foldIn) < 0.2, "%+g st: delayed pair mono-fold loss preserved (in %.3f dB, out %.3f dB)", st, foldIn, foldOut);
        CHECK(std::abs(pan + 6.0206) < 0.05, "%+g st: -6.02 dB pan preserved (%.3f dB)", st, pan);
        OK(dm == 0.0 && di < 1e-7 && leak < -100.0 && lag == want && std::abs(pan + 6.0206) < 0.05 && std::abs(foldOut - foldIn) < 0.2,
           "%+g st: mono exact, inverted %.1g, L-only R %.0f dB, 12-sample delay -> %d (IPD kept, fold %.2f -> %.2f dB), -6 dB pan -> %.3f dB",
           st, di, leak, lag, foldIn, foldOut, pan);
    }
}

// ---------------------------------------------------------------- confirmed input repair (Data Pack §3)
static std::vector<float> f32(const std::vector<double>& v) { return std::vector<float>(v.begin(), v.end()); }
static Sig broadband(size_t len, unsigned seed) {   // strings plus a breathy noise layer, dual mono
    Sig x = strings(len, seed);
    std::mt19937 rng(seed + 100); std::normal_distribution<double> nd(0, 1);
    for (size_t i = 0; i < len; ++i) x[0][i] = x[1][i] = x[0][i] + 0.03 * nd(rng);
    return x;
}
static Sig delayCh(const Sig& x, int ch, int d, double gain) {
    Sig y = x;
    for (size_t i = 0; i < x[0].size(); ++i) y[ch][i] = gain * (i >= size_t(d) ? x[ch][i - size_t(d)] : 0.0);
    return y;
}
static glide::AlignProposal est(const Sig& x) { const auto l = f32(x[0]), r = f32(x[1]); return glide::estimateAlignment(l.data(), r.data(), l.size(), kF); }

static void testInputRepair() {
    std::printf("[input repair: conservative proposal, abstention, exact applied path, Preserve default]\n");
    const size_t len = size_t(1.0 * kF);
    const Sig base = broadband(len, 21);
    {
        const auto p = est(delayCh(base, 1, 7, -1.0));
        OK(p.ok && p.setting.lag == 7 && p.setting.invertR && p.improveDb >= 12.0, "R 7 samples late and inverted -> proposal lag %+d, invert %d, frac %.3f, C %.3f, %d/%d windows, held-out +%.1f dB: '%s'",
           p.setting.lag, int(p.setting.invertR), p.lagFrac, p.coherence, p.consistent, p.windows, p.improveDb, p.reason.c_str());
        const auto q = est(delayCh(base, 0, 5, 1.0));
        OK(q.ok && q.setting.lag == -5 && !q.setting.invertR, "L 5 samples late -> lag %+d, invert %d (+%.1f dB): '%s'", q.setting.lag, int(q.setting.invertR), q.improveDb, q.reason.c_str());
        const auto r = est(delayCh(base, 1, 0, -1.0));
        OK(r.ok && r.setting.lag == 0 && r.setting.invertR, "R inverted only -> polarity proposal: '%s' (same samples as a side-only effect: user decides)", r.reason.c_str());
    }
    {   // abstentions
        const auto a = est(base);
        OK(!a.ok && a.alreadyAligned, "identical channels: no proposal ('%s')", a.reason.c_str());
        Sig tone(2, std::vector<double>(len)); for (size_t i = 0; i < len; ++i) { tone[0][i] = 0.3 * std::sin(2 * kPi * 440.0 * i / kF); tone[1][i] = 0.3 * std::sin(2 * kPi * 440.0 * (double(i) - 9) / kF); }
        const auto b = est(tone);
        OK(!b.ok, "periodic tone with a 9-sample offset: no proposal ('%s')", b.reason.c_str());
        Sig hard = base; std::fill(hard[1].begin(), hard[1].end(), 0.0);
        const auto c = est(hard);
        OK(!c.ok, "hard pan: no proposal ('%s')", c.reason.c_str());
        const Sig other = broadband(len, 77); Sig wide = base; wide[1] = other[1];
        const auto d = est(wide);
        OK(!d.ok, "unrelated L/R sources: no proposal ('%s')", d.reason.c_str());
        Sig frac = base;   // 3.5-sample delay by a windowed-sinc fractional delay
        for (size_t i = 0; i < len; ++i) { double acc = 0; for (int k = -32; k <= 32; ++k) { const long j = long(i) - 3 - k; if (j < 0 || j >= long(len)) continue;
            const double t = k - 0.5; acc += base[1][size_t(j)] * std::sin(kPi * t) / (kPi * t) * (0.5 + 0.5 * std::cos(kPi * k / 33.0)); } frac[1][i] = acc; }
        const auto e = est(frac);
        OK(!e.ok, "3.5-sample (fractional) offset: integer repair not proposed ('%s')", e.reason.c_str());
        Sig noisy = delayCh(base, 1, 7, -1.0);
        std::mt19937 rng(5); std::normal_distribution<double> nd(0, 1);
        for (size_t i = 0; i < len; ++i) { noisy[0][i] += 0.08 * nd(rng); noisy[1][i] += 0.08 * nd(rng); }
        const auto f = est(noisy);
        OK(!f.ok, "same fault buried in independent per-channel noise (low coherence): no proposal ('%s')", f.reason.c_str());
    }
    {   // the applied path through the shipping processor
        const size_t L2 = size_t(3.0 * kF);
        const Sig src = broadband(L2, 31);
        const Sig bad = delayCh(src, 1, 7, -1.0);
        const glide::AlignSetting fix{7, true};
        auto runWith = [&](const glide::AlignSetting& s, double mix, bool bypass, GlideProcessor& g) {
            g.setQuality(Quality::Max); g.prepare(kF, 512, 2); g.setBypass(bypass); g.reset(); g.setInputAlign(s);
            Sig y(2, std::vector<double>(L2, 0.0));
            std::vector<double> p(512, 0.0), t(512, 1.0), m(512, mix);
            for (size_t pos = 0; pos < L2; pos += 512) {
                const int n = int(std::min<size_t>(512, L2 - pos));
                const double* ip[2] = {bad[0].data() + pos, bad[1].data() + pos}; double* op[2] = {y[0].data() + pos, y[1].data() + pos};
                g.setTransport(120.0, false); g.process<double>(ip, op, 2, n, p.data(), t.data(), m.data());
            }
            return y;
        };
        GlideProcessor g1; const Sig y = runWith(fix, 1.0, false, g1);
        const int Lt = g1.latencySamples();
        double dLR = 0; for (size_t i = size_t(Lt) + 2048; i < L2; ++i) dLR = std::max(dLR, std::abs(y[0][i] - y[1][i]));
        double eL = 0; for (size_t i = size_t(Lt) + 2048; i < L2; ++i) eL = std::max(eL, std::abs(y[0][i] - bad[0][i - size_t(Lt) - 7]));
        OK(dLR == 0.0 && eL == 0.0 && g1.guard().stats().faults == 0, "applied at Pitch 0: L delayed 7, R inverted -> channels identical (max diff %g), L exact (%g), latency unchanged %d, guard faults %llu",
           dLR, eL, Lt, (unsigned long long)g1.guard().stats().faults);
        GlideProcessor g0; const Sig y0 = runWith(fix, 0.0, false, g0);
        GlideProcessor gb; const Sig yb = runWith(fix, 1.0, true, gb);
        OK(maxErrDelayed(y0, bad, Lt) == 0.0 && maxErrDelayed(yb, bad, Lt) == 0.0, "MIX 0 and IN/OUT bypass stay the original (unrepaired) input exactly");
        GlideProcessor gp; const Sig yp = runWith(glide::AlignSetting{}, 1.0, false, gp);
        OK(maxErrDelayed(yp, bad, Lt) == 0.0 && gp.guard().stats().unityChecked > 0, "Preserve (default): exact delayed input, unity oracle active");
        GlideProcessor g2; const Sig y2 = runWith(fix, 1.0, false, g2);
        double rep = 0; for (int c = 0; c < 2; ++c) for (size_t i = 0; i < L2; ++i) rep = std::max(rep, std::abs(y2[c][i] - y[c][i]));
        OK(rep == 0.0, "deterministic recall: a second instance with the stored setting renders bit-identically");
        // Apply then Reset mid-stream: complementary 20 ms fades, back to exact delayed input
        GlideProcessor gr; gr.setQuality(Quality::Max); gr.prepare(kF, 512, 2); gr.reset();
        Sig yr(2, std::vector<double>(L2, 0.0)); std::vector<double> p(512, 0.0), t(512, 1.0), m(512, 1.0);
        for (size_t pos = 0; pos < L2; pos += 512) {
            if (pos == 512 * 40) gr.setInputAlign(fix);
            if (pos == 512 * 120) gr.setInputAlign({});
            const int n = int(std::min<size_t>(512, L2 - pos));
            const double* ip[2] = {bad[0].data() + pos, bad[1].data() + pos}; double* op[2] = {yr[0].data() + pos, yr[1].data() + pos};
            gr.process<double>(ip, op, 2, n, p.data(), t.data(), m.data());
        }
        double jump = 0; for (int c = 0; c < 2; ++c) for (size_t i = 1; i < L2; ++i) jump = std::max(jump, std::abs(yr[c][i] - yr[c][i - 1]));
        double src1 = 0; for (int c = 0; c < 2; ++c) for (size_t i = 1; i < L2; ++i) src1 = std::max(src1, std::abs(bad[c][i] - bad[c][i - 1]));
        const double back = maxErrDelayed(yr, bad, Lt, size_t(512 * 120) + size_t(Lt) + 960);
        OK(back == 0.0 && jump <= src1 * 1.05 && gr.guard().stats().faults == 0, "Apply at 0.43 s, Reset at 1.28 s: no step beyond the source's own (%.3g vs %.3g), exact input again after the fade, guard faults %llu",
           jump, src1, (unsigned long long)gr.guard().stats().faults);
    }
}

int main() {
    testPitchText();
    testPhase();
    testInputRepair();
    std::printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

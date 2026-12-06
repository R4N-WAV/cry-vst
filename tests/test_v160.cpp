// Cry v1.6.0 tests (SDK-free): semitone text and wire conversion, formant Hold law, voicing, phase.
#include "../plugin/source/cry_pitch_text.h"
#include "glide/glide_processor.h"
#include <cmath>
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

int main() {
    testPitchText();
    std::printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

// Cry - the one canonical Pitch conversion and its text forms (v1.6.0).
// SDK-free and header-only so the controller, the editor and the SDK-free tests share it.
//
//   wire (VST3 normalized)  n in [0, 1]
//   physical pitch          p = 24 n - 12 semitones        (n = (p + 12) / 24)
//   ratio                   r = 2^(p / 12)
//
// Display precision (0.01 st) is separate from DSP precision: the wire value is never rounded here.
#pragma once
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <system_error>

namespace Cry::PitchText {

inline constexpr double kRangeSt = 12.0;
inline double normToSt(double n) noexcept {
    if (!(n >= 0.0)) n = 0.0;
    if (n > 1.0) n = 1.0;
    return 2.0 * kRangeSt * n - kRangeSt;
}
inline double stToNorm(double p) noexcept {
    if (!(p >= -kRangeSt)) p = -kRangeSt;
    if (p > kRangeSt) p = kRangeSt;
    return (p + kRangeSt) / (2.0 * kRangeSt);
}

// "-2.00 st", "+0.01 st", "0.00 st" (never "-0.00").
inline std::string format(double st) {
    char buf[32];
    double r = std::round(st * 100.0) / 100.0;
    if (r == 0.0 || !std::isfinite(r)) r = 0.0;
    if (r == 0.0) std::snprintf(buf, sizeof buf, "0.00 st");
    else std::snprintf(buf, sizeof buf, "%+.2f st", r);
    return buf;
}

// UTF-16 (VST3 TChar) <-> UTF-8 without loss, so a typed U+2212 minus survives the round trip.
inline std::string utf16ToUtf8(const char16_t* s) {
    std::string out;
    for (; s && *s; ++s) {
        uint32_t c = *s;
        if (c >= 0xD800 && c <= 0xDBFF && s[1] >= 0xDC00 && s[1] <= 0xDFFF) { c = 0x10000 + ((c - 0xD800) << 10) + (uint32_t(s[1]) - 0xDC00); ++s; }
        if (c < 0x80) out.push_back(char(c));
        else if (c < 0x800) { out.push_back(char(0xC0 | (c >> 6))); out.push_back(char(0x80 | (c & 0x3F))); }
        else if (c < 0x10000) { out.push_back(char(0xE0 | (c >> 12))); out.push_back(char(0x80 | ((c >> 6) & 0x3F))); out.push_back(char(0x80 | (c & 0x3F))); }
        else { out.push_back(char(0xF0 | (c >> 18))); out.push_back(char(0x80 | ((c >> 12) & 0x3F))); out.push_back(char(0x80 | ((c >> 6) & 0x3F))); out.push_back(char(0x80 | (c & 0x3F))); }
    }
    return out;
}
// Writes at most cap-1 UTF-16 units plus a terminator.
inline void utf8ToUtf16(const std::string& s, char16_t* out, size_t cap) {
    size_t o = 0;
    for (size_t i = 0; i < s.size() && o + 1 < cap;) {
        const unsigned char b = static_cast<unsigned char>(s[i]);
        uint32_t c = 0xFFFD; size_t len = 1;
        if (b < 0x80) c = b;
        else if ((b >> 5) == 6 && i + 1 < s.size()) { c = ((b & 0x1F) << 6) | (s[i + 1] & 0x3F); len = 2; }
        else if ((b >> 4) == 14 && i + 2 < s.size()) { c = ((b & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F); len = 3; }
        else if ((b >> 3) == 30 && i + 3 < s.size()) { c = ((b & 0x07) << 18) | ((s[i + 1] & 0x3F) << 12) | ((s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F); len = 4; }
        i += len;
        if (c >= 0x10000) {
            if (o + 2 >= cap) break;
            c -= 0x10000; out[o++] = char16_t(0xD800 + (c >> 10)); out[o++] = char16_t(0xDC00 + (c & 0x3FF));
        } else out[o++] = char16_t(c);
    }
    out[o] = 0;
}

enum class ParseError { None, Empty, Syntax, NotFinite, OutOfRange };

// Semitone text -> semitones.  Accepted (case-insensitive, surrounding whitespace ignored):
//   sign:     '+', ASCII '-', U+2212 minus, U+2013 en dash (at most one, before the number)
//   number:   digits with at most one decimal separator, '.' or ',' (locale comma)
//   unit:     none / "st" / "semi" / "semitone(s)" -> semitones;  "c" / "ct" / "cent(s)" -> cents
// Whitespace is allowed only between sign and number and between number and unit.
// "0.5" means +0.50 st.  Anything else (trailing junk, two separators, digits split by spaces,
// non-finite, beyond +-12 st by more than half a display step) is rejected: the caller keeps the value.
inline ParseError parse(const std::string& text, double& st) {
    // normalise the sign characters to ASCII
    std::string s;
    for (size_t i = 0; i < text.size();) {
        const unsigned char b = static_cast<unsigned char>(text[i]);
        if (b == 0xE2 && i + 2 < text.size()) {
            const unsigned char b1 = static_cast<unsigned char>(text[i + 1]), b2 = static_cast<unsigned char>(text[i + 2]);
            if ((b1 == 0x88 && b2 == 0x92) || (b1 == 0x80 && b2 == 0x93)) { s.push_back('-'); i += 3; continue; }   // U+2212, U+2013
        }
        if (b == 0xC2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xA0) { s.push_back(' '); i += 2; continue; }   // NBSP
        s.push_back(char(b)); ++i;
    }
    auto isWs = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    size_t a = 0, b = s.size();
    while (a < b && isWs(s[a])) ++a;
    while (b > a && isWs(s[b - 1])) --b;
    if (a == b) return ParseError::Empty;
    size_t i = a;
    bool neg = false;
    if (s[i] == '+' || s[i] == '-') { neg = s[i] == '-'; ++i; while (i < b && isWs(s[i])) ++i; }
    std::string num;
    bool sep = false, digit = false;
    for (; i < b; ++i) {
        const char c = s[i];
        if (c >= '0' && c <= '9') { num.push_back(c); digit = true; }
        else if (c == '.' || c == ',') { if (sep) return ParseError::Syntax; sep = true; num.push_back('.'); }
        else break;
    }
    if (!digit) return ParseError::Syntax;
    while (i < b && isWs(s[i])) ++i;
    std::string unit;
    for (; i < b; ++i) unit.push_back(char(s[i] >= 'A' && s[i] <= 'Z' ? s[i] - 'A' + 'a' : s[i]));
    double scale;
    if (unit.empty() || unit == "st" || unit == "semi" || unit == "semitone" || unit == "semitones") scale = 1.0;
    else if (unit == "c" || unit == "ct" || unit == "cent" || unit == "cents") scale = 0.01;
    else return ParseError::Syntax;
    double v = 0.0;
    const auto res = std::from_chars(num.data(), num.data() + num.size(), v);
    if (res.ec != std::errc() || res.ptr != num.data() + num.size()) return ParseError::Syntax;
    v *= scale;
    if (neg) v = -v;
    if (!std::isfinite(v)) return ParseError::NotFinite;
    if (std::abs(v) > kRangeSt + 0.005) return ParseError::OutOfRange;
    st = v == 0.0 ? 0.0 : std::fmax(-kRangeSt, std::fmin(kRangeSt, v));
    return ParseError::None;
}
inline bool parse(const std::string& text, double& st, std::string* hint) {
    const ParseError e = parse(text, st);
    if (hint) {
        switch (e) {
        case ParseError::None: hint->clear(); break;
        case ParseError::OutOfRange: *hint = "Pitch range is -12.00 to +12.00 st"; break;
        default: *hint = "Type semitones, e.g. -2 or +0.5 (-12 to +12)"; break;
        }
    }
    return e == ParseError::None;
}

// Linear host-clip equivalent of a pitch: where a host-owned automation point must be typed as a
// fraction of a clip whose limits are a..b (normalized, default 0..1).  Returns false when the clip
// cannot reach it (a == b, or outside [a, b]).
inline bool clipPoint(double st, double a, double b, double& q) {
    const double n = stToNorm(st);
    if (!(std::abs(b - a) > 1e-12)) return false;
    q = (n - a) / (b - a);
    return q >= -1e-12 && q <= 1.0 + 1e-12;
}

} // namespace Cry::PitchText

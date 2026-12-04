#include "glide/draw_curve.h"
#include "glide/pitch_math.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace glide {

double shapeInterp(SegmentShape s, double k, double x) noexcept {
    x = std::clamp(x, 0.0, 1.0);
    switch (s) {
    case SegmentShape::Hold: return 0.0;
    case SegmentShape::Linear: return x;
    case SegmentShape::Curved: {
        k = std::clamp(k, 0.0, 1.0);
        return (1.0 - k) * x + k * (3.0 * x * x - 2.0 * x * x * x);
    }
    }
    return x;
}

static double posmod(double a, double m) noexcept {
    double r = std::fmod(a, m);
    if (r < 0.0) r += m;
    if (r >= m) r = 0.0;   // guard against rounding to m
    return r;
}

double DrawCurve::evaluate(double projectBeat) const noexcept {
    if (points.empty()) return 0.0;
    if (points.size() == 1) return points[0].pitch;
    const bool loop = loopBeats > 0.0;
    const double x = loop ? posmod(projectBeat, loopBeats) : projectBeat;

    // Find the last point with beat <= x (the new point wins exactly at its cutoff).
    auto it = std::upper_bound(points.begin(), points.end(), x,
                               [](double v, const CurvePoint& p) { return v < p.beat; });
    const CurvePoint* a;
    const CurvePoint* b;
    double aBeat, bBeat;
    if (it == points.begin()) {
        if (!loop) return points.front().pitch;
        a = &points.back(); b = &points.front();
        aBeat = a->beat - loopBeats; bBeat = b->beat;
    } else if (it == points.end()) {
        a = &points.back();
        if (!loop) return a->pitch;
        b = &points.front();
        aBeat = a->beat; bBeat = b->beat + loopBeats;
    } else {
        a = &*(it - 1); b = &*it;
        aBeat = a->beat; bBeat = b->beat;
    }
    const double span = bBeat - aBeat;
    if (!(span > 0.0)) return a->pitch;
    const double g = shapeInterp(a->shape, a->curve, (x - aBeat) / span);
    return a->pitch + (b->pitch - a->pitch) * g;
}

bool DrawCurve::sanitize() {
    bool ok = true;
    if (!std::isfinite(loopBeats) || loopBeats < 0.0) { loopBeats = 4.0; ok = false; }
    loopBeats = std::min(loopBeats, 4096.0);
    if (!std::isfinite(snapBeats) || snapBeats < 0.0) { snapBeats = 0.25; ok = false; }
    std::vector<CurvePoint> v;
    v.reserve(points.size());
    for (auto p : points) {
        if (!std::isfinite(p.beat) || !std::isfinite(p.pitch) || !std::isfinite(p.curve)) { ok = false; continue; }
        if (p.beat < 0.0) { p.beat = 0.0; ok = false; }
        if (loopBeats > 0.0 && p.beat >= loopBeats) { ok = false; continue; }
        p.pitch = std::clamp(p.pitch, -kPitchRangeSt, kPitchRangeSt);
        p.curve = std::clamp(p.curve, 0.0, 1.0);
        if (static_cast<uint8_t>(p.shape) > 2) { p.shape = SegmentShape::Linear; ok = false; }
        v.push_back(p);
    }
    std::stable_sort(v.begin(), v.end(), [](const CurvePoint& a, const CurvePoint& b) { return a.beat < b.beat; });
    std::vector<CurvePoint> u;
    for (auto& p : v) {
        if (!u.empty() && u.back().beat == p.beat) { u.back() = p; ok = false; }
        else u.push_back(p);
    }
    if (u.size() > static_cast<size_t>(kMaxPoints)) { u.resize(kMaxPoints); ok = false; }
    points = std::move(u);
    return ok;
}

namespace {
constexpr uint32_t kMagic = 0x57415244; // 'DRAW'
constexpr uint32_t kVersion = 1;
void putU32(std::vector<uint8_t>& b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i))); }
void putF64(std::vector<uint8_t>& b, double d) { uint64_t v; std::memcpy(&v, &d, 8); for (int i = 0; i < 8; ++i) b.push_back(uint8_t(v >> (8 * i))); }
struct Reader {
    std::span<const uint8_t> s; size_t pos = 0; bool ok = true;
    uint32_t u32() { if (pos + 4 > s.size()) { ok = false; return 0; } uint32_t v = 0; for (int i = 0; i < 4; ++i) v |= uint32_t(s[pos + i]) << (8 * i); pos += 4; return v; }
    double f64() { if (pos + 8 > s.size()) { ok = false; return 0; } uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= uint64_t(s[pos + i]) << (8 * i); pos += 8; double d; std::memcpy(&d, &v, 8); return d; }
};
}

std::vector<uint8_t> DrawCurve::serialize() const {
    std::vector<uint8_t> b;
    putU32(b, kMagic); putU32(b, kVersion);
    putF64(b, loopBeats); putF64(b, snapBeats); putU32(b, snapSemitone ? 1u : 0u);
    putU32(b, static_cast<uint32_t>(points.size()));
    for (const auto& p : points) { putF64(b, p.beat); putF64(b, p.pitch); putU32(b, uint32_t(p.shape)); putF64(b, p.curve); }
    return b;
}

bool DrawCurve::deserialize(std::span<const uint8_t> bytes, DrawCurve& out) {
    Reader r{bytes};
    if (r.u32() != kMagic || !r.ok) return false;
    const uint32_t ver = r.u32();
    if (!r.ok || ver != kVersion) return false;
    DrawCurve c;
    c.loopBeats = r.f64(); c.snapBeats = r.f64(); c.snapSemitone = r.u32() != 0;
    const uint32_t n = r.u32();
    if (!r.ok || n > static_cast<uint32_t>(kMaxPoints)) return false;
    c.points.resize(n);
    for (auto& p : c.points) {
        p.beat = r.f64(); p.pitch = r.f64();
        const uint32_t s = r.u32();
        if (s > 2) return false;
        p.shape = SegmentShape(s); p.curve = r.f64();
    }
    if (!r.ok) return false;
    for (auto& p : c.points) if (!std::isfinite(p.beat) || !std::isfinite(p.pitch) || !std::isfinite(p.curve)) return false;
    if (!std::isfinite(c.loopBeats) || !std::isfinite(c.snapBeats)) return false;
    c.sanitize();
    out = std::move(c);
    return true;
}

DrawCurve DrawCurve::defaultCurve() {
    DrawCurve c;
    c.loopBeats = 4.0;
    c.points = {{0.0, 0.0, SegmentShape::Hold, 0.5}};
    return c;
}

void DrawClock::render(const DrawCurve& curve, const TransportInfo& t, double sampleRate, std::span<double> out) noexcept {
    if (t.hasTempo && t.tempo > 0.0 && std::isfinite(t.tempo)) tempo_ = t.tempo;
    if (!t.playing) {
        // Stopped: hold. If nothing evaluated yet, evaluate at the reported position.
        if (!haveLast_) {
            const double b = (t.hasPosition && std::isfinite(t.ppq)) ? t.ppq : beat_;
            lastPitch_ = curve.evaluate(b); haveLast_ = true;
        }
        if (t.hasPosition && std::isfinite(t.ppq)) beat_ = t.ppq;
        localClock_ = false;
        for (auto& v : out) v = lastPitch_;
        return;
    }
    localClock_ = !(t.hasPosition && std::isfinite(t.ppq));
    const double start = localClock_ ? beat_ : t.ppq;
    const double beatsPerSample = tempo_ / (60.0 * sampleRate);
    for (size_t i = 0; i < out.size(); ++i) out[i] = curve.evaluate(start + static_cast<double>(i) * beatsPerSample);
    beat_ = start + static_cast<double>(out.size()) * beatsPerSample;
    if (!out.empty()) lastPitch_ = out.back();
    haveLast_ = true;
}

} // namespace glide

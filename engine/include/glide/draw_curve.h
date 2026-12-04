// Glide - DRAW mode: a tempo-aware internal pitch curve (§3).
#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace glide {

enum class SegmentShape : uint8_t { Hold = 0, Linear = 1, Curved = 2 };

struct CurvePoint {
    double beat = 0.0;     // quarter-note position inside the loop, [0, loopBeats)
    double pitch = 0.0;    // semitones, clamped to ±24
    SegmentShape shape = SegmentShape::Linear;  // shape of the segment leaving this point
    double curve = 0.5;    // k in [0,1] for Curved: g=(1-k)x+k(3x^2-2x^3)
};

struct DrawCurve {
    static constexpr int kMaxPoints = 256;
    std::vector<CurvePoint> points;   // sorted by beat, unique beats
    double loopBeats = 4.0;           // > 0: loop length anchored at project beat 0. 0: no loop
    double snapBeats = 0.25;          // editor-only: grid for beat snap (0 = off)
    bool snapSemitone = true;         // editor-only: semitone snap

    // Evaluate the curve at an absolute project beat (quarter notes).
    double evaluate(double projectBeat) const noexcept;

    // Sort, clamp, drop non-finite/duplicate points. Returns false if the
    // result had to be altered materially (e.g. too many points).
    bool sanitize();

    // Versioned binary serialization (little-endian, version 1).
    std::vector<uint8_t> serialize() const;
    static bool deserialize(std::span<const uint8_t> bytes, DrawCurve& out);

    static DrawCurve defaultCurve();
};

// Segment interpolation, exposed for tests.
double shapeInterp(SegmentShape s, double k, double x) noexcept;

// Converts host transport information to beat positions for DRAW mode.
// Policy (documented and deterministic):
//  * playing with valid ppq+tempo: beat(i) = ppq + i * tempo/(60 F)
//  * playing without a valid position: local clock continuing from the last
//    known beat (0 after reset) at the last known tempo (120 bpm default)
//  * stopped: the curve output is held at its last evaluated value.
struct TransportInfo {
    bool playing = false;
    bool hasPosition = false;
    double ppq = 0.0;
    bool hasTempo = false;
    double tempo = 120.0;
};

class DrawClock {
public:
    void reset() noexcept { beat_ = 0.0; tempo_ = 120.0; lastPitch_ = 0.0; haveLast_ = false; }
    // Writes pitch in semitones for each sample of the block.
    void render(const DrawCurve& curve, const TransportInfo& t, double sampleRate, std::span<double> outSemitones) noexcept;
    bool usingLocalClock() const noexcept { return localClock_; }
    double lastPitch() const noexcept { return lastPitch_; }
    double beat() const noexcept { return beat_; }
    void setHeldPitch(double p) noexcept { lastPitch_ = p; haveLast_ = true; }
private:
    double beat_ = 0.0, tempo_ = 120.0, lastPitch_ = 0.0;
    bool haveLast_ = false, localClock_ = false;
};

} // namespace glide

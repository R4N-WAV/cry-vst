// Glide - pitch/host-value mathematics (§3 of the research brief).
#pragma once
#include <cmath>
#include <cstdint>
#include <numbers>

namespace glide {

inline constexpr double kPitchRangeSt = 24.0;   // ±24 semitones, fixed initial range
inline constexpr double kTau = 2.0 * std::numbers::pi_v<double>;

// p = 48u - 24 ; u = (p + 24) / 48
inline double normalizedToSemitones(double u) noexcept {
    if (!(u >= 0.0)) u = 0.0;           // also catches NaN
    if (u > 1.0) u = 1.0;
    return 2.0 * kPitchRangeSt * u - kPitchRangeSt;
}
inline double semitonesToNormalized(double p) noexcept {
    if (!(p >= -kPitchRangeSt)) p = -kPitchRangeSt;
    if (p > kPitchRangeSt) p = kPitchRangeSt;
    return (p + kPitchRangeSt) / (2.0 * kPitchRangeSt);
}
inline double semitonesToRatio(double p) noexcept { return std::exp2(p / 12.0); }
inline double ratioToSemitones(double r) noexcept { return 12.0 * std::log2(r); }
inline double centsError(double fMeasured, double fTarget) noexcept {
    return 1200.0 * std::log2(fMeasured / fTarget);
}

// Continuous-time oracle: output cycles accumulated over T seconds on a
// constant input f while pitch ramps linearly in semitones at v st/s from
// ratio rStart.  f rStart expm1(bT)/b with b = ln2 v / 12.
inline double rampCycles(double f, double rStart, double vStPerSec, double T) noexcept {
    const double b = std::numbers::ln2_v<double> * vStPerSec / 12.0;
    if (b == 0.0) return f * rStart * T;
    return f * rStart * std::expm1(b * T) / b;
}

// The core phase reference (brief §8). Read radians for sample n before
// advancing to n+1.  The original waveform already carries sourceHz, so only
// the (r-1) excess is integrated.
struct BendPhase {
    double radians = 0.0;
    void advance(double sourceHz, double pitchRatio, double inverseRate) noexcept {
        radians = std::remainder(radians + kTau * inverseRate * sourceHz * (pitchRatio - 1.0), kTau);
    }
};

} // namespace glide

// Glide - reconstruction of host automation queues into per-sample values (§3).
//
// Contract (VST3 IParamValueQueue semantics):
//  * The previous block's final value acts as a point at offset -1.
//  * Straight segments are drawn to each supplied point; a point at offset 0
//    takes effect at sample 0.
//  * After the last point its value is held; an empty queue holds state.
//  * Duplicate offsets coalesce deterministically: the last one wins.
//  * Invalid (non-finite) values are rejected, normalized input is clamped,
//    offsets outside [0, numSamples) are clamped into the block.
//  * No extra smoothing is applied to the host trajectory.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace glide {

struct AutomationPoint {
    int32_t offset = 0;        // sample offset within the block
    double normalized = 0.0;   // host value in [0,1]
};

class AutomationLane {
public:
    explicit AutomationLane(double initialNormalized = 0.5) noexcept : current_(initialNormalized) {}

    void reset(double normalized) noexcept { current_ = clamp01(normalized); }
    double current() const noexcept { return current_; }

    // Fills out[0..numSamples) with the normalized value at each sample and
    // updates the held state.  `points` need not be sorted; scratch is used to
    // sort/coalesce without allocating if it has enough capacity.
    // Returns the number of points accepted.
    int render(std::span<const AutomationPoint> points, std::span<double> out,
               std::vector<AutomationPoint>& scratch);

    static double clamp01(double v) noexcept { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }

private:
    double current_;
};

} // namespace glide

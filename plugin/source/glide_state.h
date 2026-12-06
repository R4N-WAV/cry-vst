// Glide VST3 - versioned component state shared by processor and controller.
#pragma once
#include "glide/draw_curve.h"
#include "pluginterfaces/base/ibstream.h"
#include <cstdint>
#include <vector>

namespace Glide {

struct ComponentState {
    static constexpr uint32_t kMagic = 0x53595243;  // 'CRYS'
    static constexpr uint32_t kVersion = 2;      // v2 (Cry 1.5.0) appends MIX; v1 loads with MIX = 100%
    double pitchNorm = 0.5;
    double timbre = 0.0;
    int32_t mode = 0;
    int32_t bypass = 0;
    int32_t quality = 1;
    double mix = 1.0;        // normalized MIX, 1 = fully wet (default and every pre-1.5.0 state)
    glide::DrawCurve curve = glide::DrawCurve::defaultCurve();

    bool write(Steinberg::IBStream* s) const;
    // Validates version, ranges, point counts, order and finiteness before
    // anything is published; returns false and leaves *this untouched on error.
    bool read(Steinberg::IBStream* s);
};

} // namespace Glide

// Glide VST3 - permanent identifiers. Never renumber a released parameter ID.
#pragma once
#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/vst/vsttypes.h"

namespace Glide {

static const Steinberg::FUID kProcessorUID(0x8AB1B29C, 0xB0C64B1A, 0xB53D013C, 0xDE96547F);
static const Steinberg::FUID kControllerUID(0x68CB939C, 0xA74046D2, 0x8943F7D9, 0xA96A6A63);

enum ParamIds : Steinberg::Vst::ParamID {
    kPitchId = 0,        // continuous, -24..+24 semitones, normalized u: p = 48u - 24
    kTimbreId = 1,       // 0 = Sampled .. 1 = Natural (experimental)
    kModeId = 2,         // 0 = DAW, 1 = DRAW
    kBypassId = 3,       // host bypass (latency preserved)
    kQualityId = 4,      // 0 = Online, 1 = Max audition
    kCurrentPitchId = 100,  // read-only: commanded pitch actually applied (for display)
    kStatusId = 101,        // read-only bit field, see StatusBits
};

enum StatusBits : int {
    kStatusOffline = 1 << 0,     // host declared offline: Max forced
    kStatusMax = 1 << 1,         // Max engine active
    kStatusLocalClock = 1 << 2,  // DRAW running on the documented local clock
    kStatusStopped = 1 << 3,     // DRAW holding (transport stopped)
    kStatusOverload = 1 << 4,    // processing exceeded 90% of the block budget recently
};
constexpr int kStatusBitsCount = 5;

inline constexpr const char* kMsgCurve = "glide.curve";
inline constexpr const char* kMsgCurveAttr = "data";

} // namespace Glide

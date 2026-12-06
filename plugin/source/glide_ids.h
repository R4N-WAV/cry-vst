// Cry VST3 - permanent identifiers. Never renumber a released parameter ID.
// (Sources keep the engine's "Glide" namespace; the product is Cry.)
#pragma once
#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/vst/vsttypes.h"
#include <algorithm>
#include "cry_pitch_text.h"

namespace Glide {

static const Steinberg::FUID kProcessorUID(0x2A29481B, 0x14F54E1B, 0x961C794C, 0x9C51CAC0);
static const Steinberg::FUID kControllerUID(0xF36A1251, 0x6D5A4C5F, 0xBBE6CCB2, 0x0D0E2FC5);

enum ParamIds : Steinberg::Vst::ParamID {
    kPitchId = 0,        // continuous, -12..+12 semitones, normalized u: p = 24u - 12
    kTimbreId = 1,       // FORMANT switch: 0 = FOLLOW (Sampled timbre), 1 = HOLD (Natural timbre)
    kBypassId = 3,       // IN/OUT: host bypass (latency preserved); 1 = OUT
    kMixId = 5,          // MIX (v1.5.0): 0..1 linear dry/wet, default 1 = fully wet; old sessions load at 1
    kCurrentPitchId = 100,  // read-only: commanded pitch actually applied (for display)
    kStatusId = 101,        // read-only bit field, see StatusBits
};
// The engine also knows a DRAW source and an Online quality; Cry always runs DAW automation at Max quality.

enum StatusBits : int {
    kStatusOffline = 1 << 0,     // host declared offline
    kStatusMax = 1 << 1,         // Max engine active
    kStatusLocalClock = 1 << 2,
    kStatusStopped = 1 << 3,
    kStatusOverload = 1 << 4,    // processing exceeded 90% of the block budget recently
};
constexpr int kStatusBitsCount = 5;

inline constexpr const char* kMsgCurve = "glide.curve";
inline constexpr const char* kMsgCurveAttr = "data";
// v1.6.0 confirmed input repair (controller <-> processor)
inline constexpr const char* kMsgAlignAnalyze = "cry.align.analyze";   // controller -> processor
inline constexpr const char* kMsgAlignResult = "cry.align.result";     // processor -> controller: ok, aligned, lag, inv, rate, text
inline constexpr const char* kMsgAlignSet = "cry.align.set";           // controller -> processor: lag, inv, rate (0/0: Preserve)

// Cry's pitch range: +-12 semitones.  One canonical conversion (cry_pitch_text.h) for controller, editor
// and processor: p = 24 n - 12 st.
inline constexpr double kCryRangeSt = Cry::PitchText::kRangeSt;
inline double cryNormToSt(double u) noexcept { return Cry::PitchText::normToSt(u); }
inline double cryStToNorm(double p) noexcept { return Cry::PitchText::stToNorm(p); }

} // namespace Glide

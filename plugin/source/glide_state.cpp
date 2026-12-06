#include "glide_state.h"
#include "base/source/fstreamer.h"
#include <cmath>

using namespace Steinberg;

namespace Glide {

bool ComponentState::write(IBStream* s) const {
    IBStreamer w(s, kLittleEndian);
    const auto blob = curve.serialize();
    return w.writeInt32u(kMagic) && w.writeInt32u(kVersion) && w.writeDouble(pitchNorm) && w.writeDouble(timbre) &&
           w.writeInt32(mode) && w.writeInt32(bypass) && w.writeInt32(quality) &&
           w.writeInt32u(uint32(blob.size())) && (blob.empty() || w.writeRaw(blob.data(), int32(blob.size())) == int32(blob.size())) &&
           w.writeDouble(mix);
}

bool ComponentState::read(IBStream* s) {
    IBStreamer r(s, kLittleEndian);
    uint32 magic = 0, ver = 0, len = 0;
    ComponentState st;
    if (!r.readInt32u(magic) || magic != kMagic) return false;
    if (!r.readInt32u(ver) || ver < 1 || ver > kVersion) return false;
    if (!r.readDouble(st.pitchNorm) || !r.readDouble(st.timbre)) return false;
    if (!r.readInt32(st.mode) || !r.readInt32(st.bypass) || !r.readInt32(st.quality)) return false;
    if (!r.readInt32u(len) || len > 1u << 20) return false;
    std::vector<uint8_t> blob(len);
    if (len && r.readRaw(blob.data(), int32(len)) != int32(len)) return false;
    st.mix = 1.0;   // v1 (Cry 1.0.0 / 1.1.0): fully wet, the historical routing
    if (ver >= 2 && !r.readDouble(st.mix)) return false;
    if (!std::isfinite(st.pitchNorm) || !std::isfinite(st.timbre) || !std::isfinite(st.mix)) return false;
    st.mix = std::min(1.0, std::max(0.0, st.mix));
    if (st.mode < 0 || st.mode > 1 || st.quality < 0 || st.quality > 1 || st.bypass < 0 || st.bypass > 1) return false;
    st.pitchNorm = std::min(1.0, std::max(0.0, st.pitchNorm));
    st.timbre = std::min(1.0, std::max(0.0, st.timbre));
    if (!glide::DrawCurve::deserialize(blob, st.curve)) return false;
    *this = std::move(st);
    return true;
}

} // namespace Glide

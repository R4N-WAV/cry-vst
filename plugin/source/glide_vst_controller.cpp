#include "glide_vst_controller.h"
#include "glide/pitch_math.h"
#include "glide_ids.h"
#include "glide_state.h"
#include "base/source/fstreamer.h"
#include "pluginterfaces/base/ustring.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "base/source/fobject.h"

#if GLIDE_WITH_EDITOR
#include "glide_editor.h"
#endif

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace Glide {

std::string formatSemitones(double st) {
    char buf[32];
    double r = std::round(st * 100.0) / 100.0;
    if (r == 0.0) r = 0.0;   // never "-0.00"
    if (r == 0.0) std::snprintf(buf, sizeof buf, "0.00 st");
    else std::snprintf(buf, sizeof buf, "%+.2f st", r);
    return buf;
}

// Accepts "7", "+7.5", "-3,25" (comma decimal), "7 st", "-250c", "-250 cents", "+50ct".
bool parseSemitones(const std::string& text, double& st) {
    std::string s;
    for (char c : text) if (!std::isspace(static_cast<unsigned char>(c))) s.push_back(c == ',' ? '.' : c);
    std::string lower = s;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    double scale = 1.0;
    auto strip = [&](const char* suf) {
        const size_t n = std::strlen(suf);
        if (lower.size() >= n && lower.compare(lower.size() - n, n, suf) == 0) { lower.resize(lower.size() - n); return true; }
        return false;
    };
    if (strip("cents") || strip("cent") || strip("ct") || strip("c")) scale = 0.01;
    else if (strip("semitones") || strip("st")) scale = 1.0;
    if (lower.empty()) return false;
    const char* b = lower.data();
    const char* e = b + lower.size();
    if (*b == '+') ++b;
    double v = 0.0;
    auto res = std::from_chars(b, e, v);
    if (res.ec != std::errc() || res.ptr != e || !std::isfinite(v)) return false;
    st = std::clamp(v * scale, -glide::kPitchRangeSt, glide::kPitchRangeSt);
    return true;
}

static std::string toUtf8(const TChar* s) {
    std::string out;
    for (; s && *s; ++s) out.push_back(*s < 128 ? char(*s) : '?');
    return out;
}
static void toTChar(const std::string& s, String128 out) {
    size_t i = 0;
    for (; i < s.size() && i < 127; ++i) out[i] = TChar(static_cast<unsigned char>(s[i]));
    out[i] = 0;
}

PitchParameter::PitchParameter(ParamID id, int32 flags, const TChar* title) {
    info.id = id;
    UString(info.title, str16BufferSize(String128)).assign(title);
    UString(info.shortTitle, str16BufferSize(String128)).assign(STR16("Pitch"));
    UString(info.units, str16BufferSize(String128)).assign(STR16("st"));
    info.stepCount = 0;
    info.defaultNormalizedValue = 0.5;
    info.flags = flags;
    info.unitId = kRootUnitId;
    setNormalized(0.5);
}
void PitchParameter::toString(ParamValue v, String128 string) const {
    toTChar(formatSemitones(glide::normalizedToSemitones(v)), string);
}
bool PitchParameter::fromString(const TChar* string, ParamValue& v) const {
    double st;
    if (!parseSemitones(toUtf8(string), st)) return false;
    v = glide::semitonesToNormalized(st);
    return true;
}
ParamValue PitchParameter::toPlain(ParamValue v) const { return glide::normalizedToSemitones(v); }
ParamValue PitchParameter::toNormalized(ParamValue p) const { return glide::semitonesToNormalized(p); }

TimbreParameter::TimbreParameter(ParamID id, int32 flags, const TChar* title) {
    info.id = id;
    UString(info.title, str16BufferSize(String128)).assign(title);
    UString(info.shortTitle, str16BufferSize(String128)).assign(STR16("Timbre"));
    UString(info.units, str16BufferSize(String128)).assign(STR16("%"));
    info.stepCount = 0;
    info.defaultNormalizedValue = 0.0;
    info.flags = flags;
    info.unitId = kRootUnitId;
    setNormalized(0.0);
}
void TimbreParameter::toString(ParamValue v, String128 string) const {
    char buf[48];
    const int pct = int(std::lround(v * 100.0));
    if (pct == 0) std::snprintf(buf, sizeof buf, "Sampled");
    else if (pct == 100) std::snprintf(buf, sizeof buf, "Natural");
    else std::snprintf(buf, sizeof buf, "%d%% Natural", pct);
    toTChar(buf, string);
}
bool TimbreParameter::fromString(const TChar* string, ParamValue& v) const {
    std::string s = toUtf8(string);
    std::string l = s;
    std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (l.find("sampled") != std::string::npos) { v = 0; return true; }
    if (l == "natural") { v = 1; return true; }
    double x = 0;
    const char* b = l.data();
    auto res = std::from_chars(b, b + l.size(), x);
    if (res.ec != std::errc() || !std::isfinite(x)) return false;
    v = std::clamp(x / 100.0, 0.0, 1.0);
    return true;
}

tresult PLUGIN_API GlideVstController::initialize(FUnknown* context) {
    const tresult res = EditController::initialize(context);
    if (res != kResultOk) return res;
    parameters.addParameter(new PitchParameter(kPitchId, ParameterInfo::kCanAutomate, STR16("Pitch")));
    parameters.addParameter(new TimbreParameter(kTimbreId, ParameterInfo::kCanAutomate, STR16("Timbre")));
    auto* mode = new StringListParameter(STR16("Mode"), kModeId, nullptr, ParameterInfo::kCanAutomate | ParameterInfo::kIsList);
    mode->appendString(STR16("DAW"));
    mode->appendString(STR16("DRAW"));
    parameters.addParameter(mode);
    parameters.addParameter(STR16("Bypass"), nullptr, 1, 0, ParameterInfo::kCanAutomate | ParameterInfo::kIsBypass, kBypassId);
    auto* q = new StringListParameter(STR16("Playback quality"), kQualityId, nullptr, ParameterInfo::kIsList);
    q->appendString(STR16("Online"));
    q->appendString(STR16("Max audition"));
    parameters.addParameter(q);
    auto* cur = new PitchParameter(kCurrentPitchId, ParameterInfo::kIsReadOnly | ParameterInfo::kIsHidden, STR16("Applied pitch"));
    parameters.addParameter(cur);
    parameters.addParameter(STR16("Status"), nullptr, 0, 0, ParameterInfo::kIsReadOnly | ParameterInfo::kIsHidden, kStatusId);
    return kResultOk;
}

tresult PLUGIN_API GlideVstController::setComponentState(IBStream* state) {
    ComponentState st;
    if (!st.read(state)) return kResultFalse;
    setParamNormalized(kPitchId, st.pitchNorm);
    setParamNormalized(kTimbreId, st.timbre);
    setParamNormalized(kModeId, st.mode);
    setParamNormalized(kBypassId, st.bypass);
    setParamNormalized(kQualityId, st.quality);
    curve_ = st.curve;
    if (onCurveReplaced) onCurveReplaced();
    return kResultOk;
}

// Controller state: editor-only view settings (do not affect sound).
tresult PLUGIN_API GlideVstController::setState(IBStream* state) {
    IBStreamer r(state, kLittleEndian);
    uint32 magic = 0, ver = 0;
    double beats = 4, range = 12;
    if (!r.readInt32u(magic) || magic != 0x45444C47 || !r.readInt32u(ver) || ver != 1) return kResultFalse;
    if (!r.readDouble(beats) || !r.readDouble(range)) return kResultFalse;
    if (std::isfinite(beats) && beats > 0 && beats <= 64) editorBeatsVisible = beats;
    if (std::isfinite(range) && range >= 1 && range <= 24) editorRangeSt = range;
    return kResultOk;
}
tresult PLUGIN_API GlideVstController::getState(IBStream* state) {
    IBStreamer w(state, kLittleEndian);
    return (w.writeInt32u(0x45444C47) && w.writeInt32u(1) && w.writeDouble(editorBeatsVisible) && w.writeDouble(editorRangeSt)) ? kResultOk : kResultFalse;
}

void GlideVstController::setCurve(const glide::DrawCurve& c) {
    curve_ = c;
    curve_.sanitize();
    const auto blob = curve_.serialize();
    if (IMessage* msg = allocateMessage()) {
        msg->setMessageID(kMsgCurve);
        msg->getAttributes()->setBinary(kMsgCurveAttr, blob.data(), uint32(blob.size()));
        sendMessage(msg);
        msg->release();
    }
    // Ask the host to mark the project dirty (sound-affecting change).
    if (FUnknownPtr<IComponentHandler2> h2(componentHandler); h2) h2->setDirty(true);
}

void GlideVstController::editParam(ParamID id, double normalized) {
    normalized = std::clamp(normalized, 0.0, 1.0);
    beginEdit(id);
    setParamNormalized(id, normalized);
    performEdit(id, normalized);
    endEdit(id);
}

IPlugView* PLUGIN_API GlideVstController::createView(FIDString name) {
#if GLIDE_WITH_EDITOR
    if (FIDStringsEqual(name, ViewType::kEditor)) return new GlideEditor(this);
#else
    (void)name;
#endif
    return nullptr;
}

} // namespace Glide

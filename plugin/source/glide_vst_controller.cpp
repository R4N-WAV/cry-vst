#include "glide_vst_controller.h"
#include "cry_theme.h"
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
#include "cry_editor.h"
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
    st = std::clamp(v * scale, -kCryRangeSt, kCryRangeSt);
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
    toTChar(formatSemitones(cryNormToSt(v)), string);
}
bool PitchParameter::fromString(const TChar* string, ParamValue& v) const {
    double st;
    if (!parseSemitones(toUtf8(string), st)) return false;
    v = cryStToNorm(st);
    return true;
}
ParamValue PitchParameter::toPlain(ParamValue v) const { return cryNormToSt(v); }
ParamValue PitchParameter::toNormalized(ParamValue p) const { return cryStToNorm(p); }

std::string formatPercent(double norm) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.0f %%", std::round(std::clamp(norm, 0.0, 1.0) * 1000.0) / 10.0);
    return buf;
}

bool parsePercent(const std::string& text, double& norm) {
    std::string s;
    for (char c : text) if (!std::isspace(static_cast<unsigned char>(c))) s.push_back(c == ',' ? '.' : c);
    if (!s.empty() && s.back() == '%') s.pop_back();
    if (s.empty()) return false;
    const char* b = s.data(); const char* e = b + s.size();
    if (*b == '+') ++b;
    double v = 0.0;
    auto res = std::from_chars(b, e, v);
    if (res.ec != std::errc() || res.ptr != e || !std::isfinite(v)) return false;
    norm = std::clamp(v / 100.0, 0.0, 1.0);
    return true;
}

MixParameter::MixParameter(ParamID id, int32 flags, const TChar* title) {
    info.id = id;
    UString(info.title, str16BufferSize(String128)).assign(title);
    UString(info.shortTitle, str16BufferSize(String128)).assign(STR16("Mix"));
    UString(info.units, str16BufferSize(String128)).assign(STR16("%"));
    info.stepCount = 0;
    info.defaultNormalizedValue = 1.0;
    info.flags = flags;
    info.unitId = kRootUnitId;
    setNormalized(1.0);
}
void MixParameter::toString(ParamValue v, String128 string) const { toTChar(formatPercent(v), string); }
bool MixParameter::fromString(const TChar* string, ParamValue& v) const {
    double n;
    if (!parsePercent(toUtf8(string), n)) return false;
    v = n;
    return true;
}
ParamValue MixParameter::toNormalized(ParamValue plain) const { return std::clamp(plain / 100.0, 0.0, 1.0); }

tresult PLUGIN_API GlideVstController::initialize(FUnknown* context) {
    const tresult res = EditController::initialize(context);
    if (res != kResultOk) return res;
    parameters.addParameter(new PitchParameter(kPitchId, ParameterInfo::kCanAutomate, STR16("Pitch")));
    auto* formant = new StringListParameter(STR16("Formant"), kTimbreId, nullptr, ParameterInfo::kCanAutomate | ParameterInfo::kIsList);
    formant->appendString(STR16("Follow"));   // 0: formants follow the pitch (sampled timbre)
    formant->appendString(STR16("Hold"));     // 1: formants held (natural timbre)
    parameters.addParameter(formant);
    parameters.addParameter(STR16("In/Out"), nullptr, 1, 0, ParameterInfo::kCanAutomate | ParameterInfo::kIsBypass, kBypassId);
    // v1.5.0: appended after the v1.0.0 parameters so their indices are unchanged
    parameters.addParameter(new MixParameter(kMixId, ParameterInfo::kCanAutomate, STR16("Mix")));
    auto* cur = new PitchParameter(kCurrentPitchId, ParameterInfo::kIsReadOnly | ParameterInfo::kIsHidden, STR16("Applied pitch"));
    parameters.addParameter(cur);
    parameters.addParameter(STR16("Status"), nullptr, 0, 0, ParameterInfo::kIsReadOnly | ParameterInfo::kIsHidden, kStatusId);
    theme_ = Cry::loadLastTheme();   // a new instance starts in the theme changed last; a project load overrides it
    return kResultOk;
}

tresult PLUGIN_API GlideVstController::setComponentState(IBStream* state) {
    ComponentState st;
    if (!st.read(state)) return kResultFalse;
    setParamNormalized(kPitchId, st.pitchNorm);
    setParamNormalized(kTimbreId, st.timbre >= 0.5 ? 1.0 : 0.0);
    setParamNormalized(kBypassId, st.bypass);
    setParamNormalized(kMixId, st.mix);   // 1.0 for every pre-1.5.0 state
    return kResultOk;
}

// Controller state: the instance's theme (view only, does not affect sound).
static constexpr uint32 kCtrlMagic = 0x45595243;   // 'CRYE'
tresult PLUGIN_API GlideVstController::setState(IBStream* state) {
    IBStreamer r(state, kLittleEndian);
    uint32 magic = 0, ver = 0;
    int32 theme = 0;
    if (!r.readInt32u(magic) || magic != kCtrlMagic || !r.readInt32u(ver) || ver != 1 || !r.readInt32(theme)) return kResultFalse;
    if (theme >= 0 && theme < Cry::kThemeCount && theme != theme_) {
        theme_ = theme;
        if (onThemeChanged) onThemeChanged();
    }
    return kResultOk;
}
tresult PLUGIN_API GlideVstController::getState(IBStream* state) {
    IBStreamer w(state, kLittleEndian);
    return (w.writeInt32u(kCtrlMagic) && w.writeInt32u(1) && w.writeInt32(theme_)) ? kResultOk : kResultFalse;
}

void GlideVstController::setTheme(int theme) {
    if (theme < 0 || theme >= Cry::kThemeCount) return;
    Cry::saveLastTheme(theme);   // newest change wins for the next new instance, even if unchanged here
    if (theme == theme_) return;
    theme_ = theme;
    if (onThemeChanged) onThemeChanged();
    if (FUnknownPtr<IComponentHandler2> h2(componentHandler); h2) h2->setDirty(true);   // saved with the project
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
    if (FIDStringsEqual(name, ViewType::kEditor)) return new CryEditor(this);
#else
    (void)name;
#endif
    return nullptr;
}

} // namespace Glide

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

std::string formatSemitones(double st) { return Cry::PitchText::format(st); }

// v1.6.0: the shared parser (signs incl. U+2212, '.' or ',' decimal, st/cents units; out-of-range rejected).
bool parseSemitones(const std::string& text, double& st) { return Cry::PitchText::parse(text, st, nullptr); }

static std::string toUtf8(const TChar* s) { return Cry::PitchText::utf16ToUtf8(reinterpret_cast<const char16_t*>(s)); }
static void toTChar(const std::string& s, String128 out) { Cry::PitchText::utf8ToUtf16(s, reinterpret_cast<char16_t*>(out), 128); }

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
    alignLag_ = st.alignLag; alignInv_ = st.alignInvert != 0; alignRate_ = st.alignRate;   // Preserve for pre-1.6.0 states
    alignProposal_ = {};
    return kResultOk;
}

void GlideVstController::requestAlignAnalysis() {
    if (IMessage* m = allocateMessage()) {
        m->setMessageID(kMsgAlignAnalyze);
        sendMessage(m);
        m->release();
    }
}

void GlideVstController::applyAlign(int lag, bool inv, double rate) {
    if (IMessage* m = allocateMessage()) {
        m->setMessageID(kMsgAlignSet);
        m->getAttributes()->setInt("lag", lag);
        m->getAttributes()->setInt("inv", inv ? 1 : 0);
        m->getAttributes()->setFloat("rate", rate);
        if (sendMessage(m) == kResultOk) { alignLag_ = lag; alignInv_ = inv; alignRate_ = rate; }
        m->release();
    }
    if (FUnknownPtr<IComponentHandler2> h2(componentHandler); h2) h2->setDirty(true);   // stored with the project
}

tresult PLUGIN_API GlideVstController::notify(IMessage* message) {
    if (message && std::strcmp(message->getMessageID(), kMsgAlignResult) == 0) {
        auto* a = message->getAttributes();
        int64 ok = 0, al = 0, lag = 0, inv = 0; double rate = 48000.0;
        a->getInt("ok", ok); a->getInt("aligned", al); a->getInt("lag", lag); a->getInt("inv", inv); a->getFloat("rate", rate);
        String128 t{};
        a->getString("text", t, sizeof(t));
        alignProposal_ = {ok != 0, al != 0, int(lag), inv != 0, rate, Cry::PitchText::utf16ToUtf8(reinterpret_cast<const char16_t*>(t)), true};
        if (onAlignResult) onAlignResult();
        return kResultOk;
    }
    return EditController::notify(message);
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

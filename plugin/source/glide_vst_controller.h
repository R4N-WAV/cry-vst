// Cry VST3 - edit controller.
#pragma once
#include "public.sdk/source/vst/vsteditcontroller.h"
#include <functional>
#include <string>

namespace Glide {

// Pitch: continuous, units "st", correctly rounded signed display.
class PitchParameter : public Steinberg::Vst::Parameter {
public:
    PitchParameter(Steinberg::Vst::ParamID id, Steinberg::int32 flags, const Steinberg::Vst::TChar* title);
    void toString(Steinberg::Vst::ParamValue normValue, Steinberg::Vst::String128 string) const override;
    bool fromString(const Steinberg::Vst::TChar* string, Steinberg::Vst::ParamValue& normValue) const override;
    Steinberg::Vst::ParamValue toPlain(Steinberg::Vst::ParamValue v) const override;
    Steinberg::Vst::ParamValue toNormalized(Steinberg::Vst::ParamValue plain) const override;
};

// MIX: continuous 0..1, displayed as percent ("100 %"); parses "50", "50 %", "50%".
class MixParameter : public Steinberg::Vst::Parameter {
public:
    MixParameter(Steinberg::Vst::ParamID id, Steinberg::int32 flags, const Steinberg::Vst::TChar* title);
    void toString(Steinberg::Vst::ParamValue normValue, Steinberg::Vst::String128 string) const override;
    bool fromString(const Steinberg::Vst::TChar* string, Steinberg::Vst::ParamValue& normValue) const override;
    Steinberg::Vst::ParamValue toPlain(Steinberg::Vst::ParamValue v) const override { return 100.0 * v; }
    Steinberg::Vst::ParamValue toNormalized(Steinberg::Vst::ParamValue plain) const override;
};

std::string formatPercent(double norm);
bool parsePercent(const std::string& text, double& norm);

// Text helpers shared by the parameter and the editor (exposed for tests).
std::string formatSemitones(double st);
bool parseSemitones(const std::string& text, double& st);

class GlideVstController : public Steinberg::Vst::EditController {
public:
    static Steinberg::FUnknown* createInstance(void*) { return (Steinberg::Vst::IEditController*)new GlideVstController; }

    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) override;
    Steinberg::tresult PLUGIN_API setComponentState(Steinberg::IBStream* state) override;
    Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) override;
    Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) override;
    Steinberg::IPlugView* PLUGIN_API createView(Steinberg::FIDString name) override;

    void editParam(Steinberg::Vst::ParamID id, double normalized);  // begin/perform/end
    int latencySamples() const { return latency_; }

    // Theme: per instance (controller state); the theme changed last becomes the default of new instances.
    int theme() const { return theme_; }
    void setTheme(int theme);                 // user changed it (secret switch): saved globally, project dirty
    std::function<void()> onThemeChanged;     // editor hook

    // Private diagnostics: the last UI routing decision per control ("host-menu" / "local-menu").
    void noteUiEvent(Steinberg::Vst::ParamID id, const char* what) { lastUiParam_ = id; lastUiEvent_ = what; }
    const char* lastUiEvent() const { return lastUiEvent_; }
    Steinberg::Vst::ParamID lastUiParam() const { return lastUiParam_; }

    // v1.6.0 confirmed input repair (default Preserve).  The processor estimates on request; the user
    // applies or resets.  Result text arrives asynchronously (onAlignResult).
    struct AlignInfo { bool ok = false, aligned = false; int lag = 0; bool inv = false; double rate = 48000.0; std::string text; bool valid = false; };
    void requestAlignAnalysis();
    void applyAlign(int lag, bool inv, double rate);   // (0, false): Preserve
    const AlignInfo& alignProposal() const { return alignProposal_; }
    int alignLag() const { return alignLag_; }
    bool alignInvert() const { return alignInv_; }
    double alignRate() const { return alignRate_; }
    std::function<void()> onAlignResult;
    Steinberg::tresult PLUGIN_API notify(Steinberg::Vst::IMessage* message) override;

private:
    AlignInfo alignProposal_;
    int alignLag_ = 0; bool alignInv_ = false; double alignRate_ = 48000.0;
    const char* lastUiEvent_ = "";
    Steinberg::Vst::ParamID lastUiParam_ = 0;
    int latency_ = 0;
    int theme_ = 0;
};

} // namespace Glide

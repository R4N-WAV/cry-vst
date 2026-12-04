// Glide VST3 - edit controller.
#pragma once
#include "glide/draw_curve.h"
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

class TimbreParameter : public Steinberg::Vst::Parameter {
public:
    TimbreParameter(Steinberg::Vst::ParamID id, Steinberg::int32 flags, const Steinberg::Vst::TChar* title);
    void toString(Steinberg::Vst::ParamValue normValue, Steinberg::Vst::String128 string) const override;
    bool fromString(const Steinberg::Vst::TChar* string, Steinberg::Vst::ParamValue& normValue) const override;
};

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

    // Editor access
    const glide::DrawCurve& curve() const { return curve_; }
    void setCurve(const glide::DrawCurve& c);    // sanitizes, sends to processor
    void editParam(Steinberg::Vst::ParamID id, double normalized);  // begin/perform/end
    int latencySamples() const { return latency_; }
    double editorBeatsVisible = 4.0, editorRangeSt = 12.0;   // editor-only state (persisted by controller)
    std::function<void()> onCurveReplaced;   // editor hook (state loads)

private:
    glide::DrawCurve curve_ = glide::DrawCurve::defaultCurve();
    int latency_ = 0;
};

} // namespace Glide

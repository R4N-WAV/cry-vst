// Glide VST3 - audio processor adapter. SDK types stop here; the engine is SDK-free.
#pragma once
#include "glide/automation.h"
#include "glide/draw_curve.h"
#include "glide/glide_processor.h"
#include "public.sdk/source/vst/vstaudioeffect.h"
#include <array>
#include <atomic>
#include <vector>

namespace Glide {

class GlideVstProcessor : public Steinberg::Vst::AudioEffect {
public:
    GlideVstProcessor();
    ~GlideVstProcessor() override;
    static Steinberg::FUnknown* createInstance(void*) { return (Steinberg::Vst::IAudioProcessor*)new GlideVstProcessor; }

    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) override;
    Steinberg::tresult PLUGIN_API terminate() override;
    Steinberg::tresult PLUGIN_API setBusArrangements(Steinberg::Vst::SpeakerArrangement* inputs, Steinberg::int32 numIns,
                                                     Steinberg::Vst::SpeakerArrangement* outputs, Steinberg::int32 numOuts) override;
    Steinberg::tresult PLUGIN_API canProcessSampleSize(Steinberg::int32 symbolicSampleSize) override;
    Steinberg::tresult PLUGIN_API setupProcessing(Steinberg::Vst::ProcessSetup& setup) override;
    Steinberg::tresult PLUGIN_API setActive(Steinberg::TBool state) override;
    Steinberg::tresult PLUGIN_API setProcessing(Steinberg::TBool state) override;
    Steinberg::tresult PLUGIN_API process(Steinberg::Vst::ProcessData& data) override;
    Steinberg::uint32 PLUGIN_API getLatencySamples() override;
    Steinberg::uint32 PLUGIN_API getTailSamples() override;
    Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) override;
    Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) override;
    Steinberg::tresult PLUGIN_API notify(Steinberg::Vst::IMessage* message) override;

private:
    template <typename T> void processAudio(Steinberg::Vst::ProcessData& data);
    void readParameters(Steinberg::Vst::ProcessData& data);
    void publishCurve(glide::DrawCurve* c);   // UI/state thread
    void adoptPendingCurve();                 // audio thread
    void reclaimRetired();                    // non-audio thread

    glide::GlideProcessor engine_;
    glide::AutomationLane pitchLane_{0.5}, timbreLane_{0.0}, mixLane_{1.0};
    glide::DrawClock drawClock_;
    std::vector<glide::AutomationPoint> pitchPts_, timbrePts_, mixPts_, scratch_, subP_, subT_, subM_;
    std::vector<double> normBuf_, dawSt_, drawSt_, timbreBuf_, cmdSt_, mixBuf_;
    std::vector<float> zeros32_;
    std::vector<double> zeros64_;
    // transport continuity for the tape return (seek vs continuous play)
    bool havePpq_ = false; double nextPpq_ = 0.0;

    // lock-free curve hand-over (UI -> audio): pending slot + retired slots
    glide::DrawCurve* activeCurve_ = nullptr;
    std::atomic<glide::DrawCurve*> pendingCurve_{nullptr};
    std::array<std::atomic<glide::DrawCurve*>, 8> retired_{};
    glide::DrawCurve stateCurve_;   // last curve seen by state/UI thread (for getState)

    // parameters as last applied (audio thread)
    int mode_ = 0, modeChangeOffset_ = -1, newMode_ = 0;
    bool bypass_ = false;
    int quality_ = 1;   // Cry always runs the Max engine
    double timbreNorm_ = 0.0;
    // state hand-off: setState (non-audio) -> audio thread, and mirrors for getState
    std::atomic<bool> stateDirty_{false};
    std::atomic<double> pitchNormShared_{0.5}, timbreShared_{0.0}, mixShared_{1.0};
    std::atomic<int> modeShared_{0}, bypassShared_{0}, qualityShared_{1};
    double lastCmdSt_ = 0.0;

    // v1.6.0 confirmed input repair: stored setting (state/UI thread -> audio thread) and a short
    // capture of the input for the estimator (audio thread writes relaxed atomics; notify() copies).
    std::atomic<int> alignLagShared_{0}, alignInvShared_{0};
    std::atomic<double> alignRateShared_{48000.0};
    std::atomic<bool> alignDirty_{false};
    std::vector<std::atomic<float>> cap_[2];
    std::atomic<int64_t> capWrite_{0};
    size_t capMask_ = 0;
    template <typename T> void captureInput(const T* const* ip, int nch, int n);
    void applyAlignSetting();          // audio thread (or setActive)
    double sampleRate_ = 48000.0;
    int maxBlock_ = 1024, channels_ = 2;
    bool offline_ = false;
    int status_ = -1, lastStatusSent_ = -1;
    double lastPitchSent_ = -1.0;
    int overloadHold_ = 0;
};

} // namespace Glide

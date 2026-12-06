// Glide - top-level engine (brief §6, §8). SDK-free; the VST3 adapter and the
// render harness both drive this class.
//
// v1.5.0 signal contract (Cry):
//   input -> [guard captures its own copy]
//         -> pitch core (spectral engine, latency Lc)
//         -> settled-unity route: where the pitch command has been exactly 0 long enough,
//            the core output is replaced by latency-aligned dry (explicit ramps; the engine
//            keeps running on real input and its phase state is settled to identity)
//         -> private voicing (saturation, tone, tape return, width; latency Lv)
//         -> MIX with latency-aligned dry, then IN/OUT (bypass) to aligned dry
//         -> output guard (validate before commit; dry fallback, latch, counters)
// Reported latency L = Lc + Lv in every state (bypass, MIX 0, neutral core).
#pragma once
#include "glide/input_align.h"
#include "glide/output_guard.h"
#include "glide/spectral_engine.h"
#include "glide/voicing.h"
#include <memory>
#include <vector>

namespace glide {

enum class Quality : uint8_t { Online = 0, Max = 1 };

// The profile table. Durations are defined at 48 kHz and scaled to the rate.
EngineConfig profileConfig(Quality q, double sampleRate);

#ifdef GLIDE_FAULT_INJECTION
enum class FaultInject : uint8_t { None, CoreTone, CoreNaN, CoreInf, EngineState, PostVoicingTone, FinalTone };
#endif

struct ProcessorDiag {   // private development / harness view
    uint64_t routeSamples = 0;     // output samples on the settled-unity route
    uint64_t engineSettles = 0;    // times the engine phase state was settled to identity
    uint64_t guardReinits = 0;     // re-initialisations requested by the guard
};

class GlideProcessor {
public:
    void prepare(double sampleRate, int maxBlock, int channels);
    void reset();

    // Playback selection (Online / Max audition).
    void setQuality(Quality q);
    Quality quality() const noexcept { return selected_; }
    // Host-declared offline rendering forces Max regardless of the selection.
    void setOffline(bool offline);
    Quality effectiveQuality() const noexcept { return offline_ ? Quality::Max : selected_; }

    void setBypass(bool b) noexcept { bypassTarget_ = b; }

    // v1.6.0 confirmed stereo input repair (default Preserve).  Applied to the wet input only (the
    // pitch core sees it, also at Pitch 0); MIX 0 and IN/OUT bypass stay the original input.
    // Audio thread; a change crossfades over 20 ms.  Max lag: 2 ms at the prepared rate.
    void setInputAlign(const AlignSetting& s) noexcept { aligner_.setTarget(s); }
    const AlignSetting& inputAlign() const noexcept { return aligner_.target(); }
    int maxAlignLag() const noexcept { return alignMaxLag_; }
    bool bypass() const noexcept { return bypassTarget_; }

    // Host transport for the tape return: validated quarter-note tempo (<= 0 unknown) and
    // whether the position jumped (seek) at the start of the next process() call.
    void setTransport(double bpm, bool jumped) noexcept { bpm_ = bpm; jump_ = jump_ || jumped; }

    // Private (development harness only): neutral core disables the voicing stages
    // (pure delay of Lv instead), taps switch individual stages.
    void setNeutral(bool neutral) noexcept { neutral_ = neutral; }
    void setVoicingTaps(const VoicingTaps& t) { taps_ = t; voicing_.setTaps(t); }
    void setUnityRoute(bool on) noexcept { unityRouteOn_ = on; }
    const Voicing& voicing() const noexcept { return voicing_; }
    const OutputGuard& guard() const noexcept { return guard_; }
    const ProcessorDiag& diag() const noexcept { return diag_; }
#ifdef GLIDE_FAULT_INJECTION
    void injectFault(FaultInject f, int64_t atOutputSample, int64_t length) { inj_ = f; injAt_ = atOutputSample; injLen_ = length; }
#endif

    // Fixed common latency: the largest supported profile, shorter paths padded, plus voicing.
    int latencySamples() const noexcept { return latency_; }
    int coreLatencySamples() const noexcept { return coreLatency_; }
    int tailSamples() const noexcept { return latency_ + voicing_.tailSamples(); }
    int maxBlock() const noexcept { return maxBlock_; }
    int channels() const noexcept { return channels_; }
    const SpectralEngine& engine(Quality q) const noexcept { return *eng_[int(q)]; }

    // Override profile configs (harness / tests). Must be followed by prepare().
    void setProfileOverride(Quality q, const EngineConfig& cfg) { override_[int(q)] = cfg; hasOverride_[int(q)] = true; }

    // Audio: numSamples <= maxBlock is not required (internally chunked).
    // pitchSt / timbre are per-sample command values on the input timeline.
    // mix: per-sample MIX (0..1) on the output timeline, or null for 1.
    template <typename T>
    void process(const T* const* in, T* const* out, int numChannels, int numSamples,
                 const double* pitchSt, const double* timbre, const double* mix = nullptr);

private:
    void processChunk(const double* const* in, double* const* out, int nch, int n,
                      const double* p, const double* q, const double* mix, bool record);
    void runEngine(int idx, const double* const* in, double* const* out, int nch, int n,
                   const double* p, const double* q);
    void runCore(const double* const* in, double* const* out, int n, const double* p, const double* q);
    void switchTo(Quality q);

    double F_ = 48000.0;
    int maxBlock_ = 512, channels_ = 2, latency_ = 0, coreLatency_ = 0, voiceLatency_ = 0;
    std::unique_ptr<SpectralEngine> eng_[2];
    int pad_[2] = {0, 0};
    std::vector<std::vector<double>> padRing_[2];
    int64_t padPos_[2] = {0, 0};
    EngineConfig override_[2];
    bool hasOverride_[2] = {false, false};

    Quality selected_ = Quality::Online;
    bool offline_ = false;
    int active_ = 0;          // engine index producing output
    int fadingFrom_ = -1;     // engine index being faded out
    int fadePos_ = 0, fadeLen_ = 0;

    // history for warm switching
    int histLen_ = 0; int64_t histPos_ = 0; int64_t histCount_ = 0;
    std::vector<std::vector<double>> histIn_;
    std::vector<double> histP_, histQ_;

    // bypass: delayed dry with crossfade
    bool bypassTarget_ = false;
    double bypassMix_ = 0.0;  // 0 = wet, 1 = dry
    double bypassStep_ = 0.0;
    std::vector<std::vector<double>> dryRing_;   // input history for the aligned dry paths
    int64_t inPos_ = 0; int dryLen_ = 0;

    // settled-unity route
    bool unityRouteOn_ = true;
    InputAligner aligner_;
    int alignMaxLag_ = 96;
    int64_t alignQuiet_ = INT64_MAX / 4;   // input samples since the repair was last active
    std::vector<int64_t> lastNzRing_;   // last input index with a non-zero command, as of each input index
    std::vector<double> cmdRing_;       // command (st) per input index, for the voicing u
    int cmdLen_ = 0;
    int64_t lastNz_ = INT64_MIN / 4;
    bool settled_ = false;              // engine settled for the current zero run
    int wOut_ = 0, wAhead_ = 0, wReset_ = 0, ramp_ = 0;
    double routeGain_ = 1.0;            // 1: aligned dry replaces the core
    int64_t routeFull_ = 0;             // consecutive output samples with routeGain_ == 1

    // voicing, MIX, guard
    Voicing voicing_;
    VoicingTaps taps_{};
    bool neutral_ = false;
    std::vector<std::vector<double>> neutralRing_; int64_t neutralPos_ = 0;
    double mixSm_ = 1.0, mixA_ = 0.0; bool mixInit_ = false;
    double bpm_ = 0.0; bool jump_ = false;
    OutputGuard guard_;
    ProcessorDiag diag_{};
#ifdef GLIDE_FAULT_INJECTION
    FaultInject inj_ = FaultInject::None; int64_t injAt_ = 0, injLen_ = 0;
    void inject(FaultInject stage, double* const* buf, int nch, int n);
#endif
    int64_t outPos_ = 0;

    // scratch
    static constexpr int kMaxCh = 16;
    std::vector<std::vector<double>> bufIn_, bufOut_, bufAlt_, bufFade_, convIn_, convOut_;
    std::vector<double> pScratch_, qScratch_, zeros_, uBuf_, mixBuf_, bypBuf_;
    std::vector<uint8_t> unityBuf_;
};

extern template void GlideProcessor::process<float>(const float* const*, float* const*, int, int, const double*, const double*, const double*);
extern template void GlideProcessor::process<double>(const double* const*, double* const*, int, int, const double*, const double*, const double*);

} // namespace glide

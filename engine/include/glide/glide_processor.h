// Glide - top-level engine (brief §6, §8). SDK-free; the VST3 adapter and the
// render harness both drive this class.
#pragma once
#include "glide/spectral_engine.h"
#include <memory>
#include <vector>

namespace glide {

enum class Quality : uint8_t { Online = 0, Max = 1 };

// The profile table. Durations are defined at 48 kHz and scaled to the rate.
EngineConfig profileConfig(Quality q, double sampleRate);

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
    bool bypass() const noexcept { return bypassTarget_; }

    // Fixed common latency: the largest supported profile, shorter paths padded.
    int latencySamples() const noexcept { return latency_; }
    int maxBlock() const noexcept { return maxBlock_; }
    int channels() const noexcept { return channels_; }
    const SpectralEngine& engine(Quality q) const noexcept { return *eng_[int(q)]; }

    // Override profile configs (harness / tests). Must be followed by prepare().
    void setProfileOverride(Quality q, const EngineConfig& cfg) { override_[int(q)] = cfg; hasOverride_[int(q)] = true; }

    // Audio: numSamples <= maxBlock is not required (internally chunked).
    // pitchSt / timbre are per-sample command values on the input timeline.
    template <typename T>
    void process(const T* const* in, T* const* out, int numChannels, int numSamples,
                 const double* pitchSt, const double* timbre);

private:
    void processChunk(const double* const* in, double* const* out, int nch, int n,
                      const double* p, const double* q, bool record);
    void runEngine(int idx, const double* const* in, double* const* out, int nch, int n,
                   const double* p, const double* q);
    void switchTo(Quality q);

    double F_ = 48000.0;
    int maxBlock_ = 512, channels_ = 2, latency_ = 0;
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
    std::vector<std::vector<double>> dryRing_;
    int64_t dryPos_ = 0; int dryLen_ = 0;

    // scratch
    static constexpr int kMaxCh = 16;
    std::vector<std::vector<double>> bufIn_, bufOut_, bufAlt_, bufFade_, convIn_, convOut_;
    std::vector<double> pScratch_, qScratch_, zeros_;
};

extern template void GlideProcessor::process<float>(const float* const*, float* const*, int, int, const double*, const double*);
extern template void GlideProcessor::process<double>(const double* const*, double* const*, int, int, const double*, const double*);

} // namespace glide

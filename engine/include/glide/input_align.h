// Cry v1.6.0 - confirmed stereo input repair (Data Pack §3).  Default: Preserve (nothing applied).
//
// A sample pair with one channel inverted or late can be a recording fault or a deliberate spatial
// effect: the processor never decides.  On request the estimator looks at a short buffered excerpt
// (outside the audio thread) and proposes an interchannel lag / polarity only when the evidence is
// unambiguous; the user applies it and can reset it.  The applier works only on the wet input:
// host bypass and MIX 0 stay the original signal.
//
// Convention: lag > 0 means R is late by lag samples (generalized cross-correlation of
// X_R conj(X_L) peaks at +lag).  Repair delays the early channel by |lag| (no added latency) and
// optionally inverts R.  Only integer lags are applied; a proposal whose fractional part would leave
// a large residual fails the held-out validation instead of being applied approximately.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace glide {

struct AlignSetting {
    int lag = 0;           // samples, R late if > 0
    bool invertR = false;
    bool active() const noexcept { return lag != 0 || invertR; }
    bool operator==(const AlignSetting& o) const noexcept { return lag == o.lag && invertR == o.invertR; }
};

struct AlignProposal {
    bool ok = false;            // a repair is proposed
    bool alreadyAligned = false; // evidence is clear and the channels are already aligned
    AlignSetting setting;
    double lagFrac = 0.0;       // estimated lag with the parabolic fraction (samples)
    double lagMs = 0.0;
    double coherence = 0.0;     // median magnitude-squared coherence over informative bins
    double improveDb = 0.0;     // held-out normalised-error improvement of the integer repair
    int windows = 0, consistent = 0;
    std::string reason;         // why there is no proposal (or a short summary)
};

struct AlignEstimatorConfig {
    double maxLagMs = 2.0;
    double minCoherence = 0.9;
    double runnerUpMax = 0.7;
    double lagTolerance = 0.2;      // samples
    int minWindows = 4;
    double minImproveDb = 12.0;
    double silenceDb = -60.0;       // per-channel frame RMS floor (dBFS)
};

// Non-real-time (allocates).  l, r: at least ~0.5 s at fs; the first two thirds estimate, the last
// third validates.
AlignProposal estimateAlignment(const float* l, const float* r, size_t n, double fs, const AlignEstimatorConfig& cfg = {});
std::string describeAlignment(const AlignSetting& s, double fs);   // "R 0.25 ms late, polarity inverted"

// Real-time applier: two ring reads per sample; a change of setting crossfades (20 ms, complementary).
class InputAligner {
public:
    void prepare(double fs, int maxLag);
    void reset();
    void setTarget(const AlignSetting& s) noexcept;
    const AlignSetting& target() const noexcept { return cur_; }
    bool active() const noexcept { return cur_.active() || fade_ > 0; }
    void process(double* l, double* r, int n) noexcept;
private:
    double read(int ch, const AlignSetting& s, int64_t i) const noexcept;
    std::vector<double> ring_[2];
    int len_ = 1, fadeLen_ = 960, fade_ = 0;
    int64_t pos_ = 0;
    AlignSetting cur_, prev_;
};

} // namespace glide

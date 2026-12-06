// Cry - private post-pitch voicing (internal; no public controls or names).
//
// All stages are driven by u = clamp(|p| / 12, 0, 1), the magnitude of the pitch
// command on the timeline of the audible wet sample.  Sign makes no difference.
//   Saturation : y = x + alpha(u) (h(x) - x), h = tanh(k x)/k, 4x oversampled
//                difference branch, alpha(u) = a0 + a1 u (faint floor at u = 0).
//   Tone       : parallel broad bell (+) and soft top shelf (-), exactly zero at u = 0,
//                top cut scaled by a linked, slow brightness estimate.
//   Tape return: 1/16 note at host quarter-note tempo, loop gain 0.5, one-pole tape
//                high cut in the loop, return amplitude a_d * u; cleared after zero.
//   Width      : L' = M + S + d S_hi, R' = M - S - d S_hi, guarded by the upper-band
//                side/mid ratio; zero at u = 0; mono fold-down unchanged.
// Everything is preallocated in prepare(); process functions do not allocate.
#pragma once
#include <cstdint>
#include <vector>

namespace glide {

struct VoicingConfig {
    // saturation.  v1.6.0: level-normalised odd law h = s (tanh(g x/s)/g - x/s), s = linked peak level
    // (attack satAtkSec, release satRelSec, floor satFloor), so the added harmonics keep the same relative
    // level at every input level; alpha(u) = satA0 + satA1 u with satA0 = 0 (Pitch 0: no saturation).
    double satK = 2.4;                // fixed-k law (v1.5.0; still used when satLevelNorm is false)
    double satA0 = 0.0, satA1 = 0.10; // v1.5.0: 0.012, 0.075 (fixed k)
    bool satLevelNorm = true;
    double satG = 1.0, satFloor = 0.004, satAtkSec = 0.020, satRelSec = 0.150;
    // tone
    double eqBellHz = 320.0, eqBellQ = 0.65, eqBellMaxDb = 0.12;
    double eqShelfHz = 5500.0, eqShelfMaxDb = -0.25;
    double eqDetectAttack = 0.150, eqDetectRelease = 0.500;
    // tape return
    double echoReturnDb = -30.0;      // a_d at u = 1 (v1.5.0: -48, measured inaudible: -54 dB re wet)
    double echoFeedback = 0.5;        // loop coefficient (fixed)
    double echoCutHz = 5000.0;        // one-pole tape high cut in the loop
    double echoMinBpm = 10.0, echoMaxBpm = 999.0;
    // width
    double widthMaxDb = 0.0;          // side upper-band gain increment at u = 1 (v1.6.0: no added width; v1.5.0: 0.12)
    double widthHpHz = 250.0;
    double widthGuardLoDb = -6.0, widthGuardHiDb = 0.0;
    double widthDetectSec = 0.100, widthSmoothSec = 0.100;
    // control smoothing (return amplitude, EQ gains)
    double controlSmoothSec = 0.010;
};

// Stage switches for the private development harness only (A/B taps).
struct VoicingTaps { bool sat = true, eq = true, echo = true, width = true; };

// 4x polyphase oversampled saturation difference branch with linear-phase FIRs.
// Base-rate group delay is exactly kDelay samples; the direct path is delayed to match.
class Saturator {
public:
    static constexpr int kOS = 4;
    static constexpr int kDelay = 24;              // base-rate samples
    static constexpr int kTaps = 2 * kDelay * kOS + 1;   // 193 at the 4x rate
    void prepare(int channels, double k);
    void reset();
    // in -> out (may alias); alpha per sample (already aligned to the input).  kPer: optional per-sample
    // law constant k (level-normalised law, k = g / s); null: the fixed k of prepare().
    void process(int ch, const double* in, double* out, const double* alpha, int n, const double* kPer = nullptr);
private:
    int channels_ = 0;
    double k_ = 2.4;
    std::vector<double> h_;                       // prototype low-pass, kTaps, gain kOS for interpolation
    std::vector<std::vector<double>> upHist_;     // per channel: base-rate input history (kTaps/kOS + 1)
    std::vector<std::vector<double>> dnHist_;     // per channel: 4x-rate residual history (kTaps)
    std::vector<std::vector<double>> direct_;     // per channel: direct-path delay line (kDelay + 1)
    std::vector<int> upPos_, dnPos_, dPos_;
};

struct VoicingProbe {   // diagnostics for the harness (last block)
    double u = 0, satAlpha = 0, eqBellDb = 0, eqShelfDb = 0, echoReturn = 0, widthDelta = 0, widthQdb = 0;
    bool echoActive = false;
};

class Voicing {
public:
    void prepare(double sampleRate, int channels, int maxBlock, const VoicingConfig& cfg = {});
    void reset();
    // ch[c] processed in place. uIn: per-sample u aligned with the input of this stage.
    // bpm: validated host quarter-note tempo for this block (<= 0: unknown).
    // transportJump: the host position jumped (seek): clear the tape line.
    void process(double* const* ch, int nch, int n, const double* uIn, double bpm, bool transportJump);
    int latencySamples() const noexcept { return Saturator::kDelay; }
    int tailSamples() const noexcept;
    void setTaps(const VoicingTaps& t) { taps_ = t; }
    const VoicingProbe& probe() const noexcept { return probe_; }
    // every u-driven stage is exactly neutral (EQ gains 0, width 0, tape line clear)
    bool settledZero() const noexcept { return gBell_ == 0.0 && gShelf_ == 0.0 && delta_ == 0.0 && !echoLive_ && retGain_ == 0.0; }
    // Unity-transfer oracle helpers: the base saturation alpha at u.
    double satAlpha(double u) const noexcept { return cfg_.satA0 + cfg_.satA1 * u; }
private:
    void processEcho(double* const* ch, int nch, int n, const double* u, double bpm, bool jump);
    VoicingConfig cfg_{};
    VoicingTaps taps_{};
    VoicingProbe probe_{};
    double F_ = 48000.0;
    int channels_ = 2, maxBlock_ = 512;
    Saturator sat_;
    std::vector<double> alpha_, uDel_, tmp_, satKBuf_;
    double satLevel_ = 0.0, satAtkA_ = 0.0, satRelA_ = 0.0;
    std::vector<double> uRing_; int uPos_ = 0;    // u delayed by the saturator latency
    // tone
    double bellB0_ = 0, bellB2_ = 0, bellA1_ = 0, bellA2_ = 0;   // RBJ band-pass (constant 0 dB peak)
    std::vector<double> bz1_, bz2_;
    double shelfA_ = 0;                                          // one-pole high-pass for the shelf
    std::vector<double> sx1_, sy1_;
    double detHiA_ = 0, detAllA_ = 0, detAtk_ = 0, detRel_ = 0;
    std::vector<double> dHp1x_, dHp1y_;
    double pHi_ = 0, pAll_ = 0, eqC_ = 0.5;
    double gBell_ = 0, gShelf_ = 0, ctlA_ = 0, kbDb_ = 0, ksDb_ = 0, kb_ = 0, ks_ = 0;
    uint32_t ctlTick_ = 0, wTick_ = 0;
    double wGuard_ = 0.0;
    // tape
    std::vector<std::vector<double>> line_;
    std::vector<double> tapeLp_;
    int64_t wpos_ = 0;
    int lineLen_ = 0;
    double delaySamples_ = 0, lastBpm_ = 0;
    double retGain_ = 0;      // smoothed a_d * u
    bool echoLive_ = false;   // line holds content
    int64_t zeroRun_ = 0;     // samples with u == 0 and return settled
    double tapeA_ = 0;
    // width
    double wHpA_ = 0;
    std::vector<double> wSx1_, wSy1_, wMx1_, wMy1_;
    double pS_ = 0, pM_ = 0, detA_ = 0, delta_ = 0, deltaA_ = 0;
};

} // namespace glide

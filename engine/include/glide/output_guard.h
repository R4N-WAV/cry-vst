// Cry - independent output integrity guard (v1.5.0).
//
// The guard owns its own copy of the input (a separately allocated ring, sanitised
// on capture) and its own instance of the base saturation, so it can compute the
// known unity transfer without reading any state of the pitch engine or the voicing.
// Every block is staged privately and validated before it is copied to the host:
//   * any NaN/Inf                                   -> fault
//   * |y| above a bound tied to recent input level  -> fault
//   * settled unity: |y - expected unity transfer| > tolerance -> fault
// On a fault the whole staged span is replaced by aligned dry (blended from the last
// safe sample over a few samples), the fault is latched for a recovery period during
// which the caller must discard and re-initialise the suspect state, and counters and
// a fixed-size flight recorder are updated.  Three faults within ten seconds latch dry
// until the next prepare().  No allocation, locks or I/O after prepare().
#pragma once
#include "glide/voicing.h"
#include <atomic>
#include <cstdint>
#include <vector>

namespace glide {

enum GuardFault : uint32_t {
    kFaultNone = 0,
    kFaultNonFinite = 1u << 0,
    kFaultOverBound = 1u << 1,
    kFaultUnityMismatch = 1u << 2,
};

struct GuardStats {
    uint64_t blocks = 0, samples = 0;
    uint64_t faults = 0, nonfinite = 0, overBound = 0, unityMismatch = 0;
    uint64_t unityChecked = 0;          // samples compared against the unity oracle
    int64_t firstFaultSample = -1, lastFaultSample = -1;
    double maxUnityErr = 0.0;           // largest |y - expected| on checked samples
    bool latched = false;
};

struct FlightRecord {
    int64_t sample = 0;                 // first output sample of the block
    float inPeak = 0, outPeak = 0, outRms = 0;
    uint32_t fault = 0;
    uint8_t route = 0;                  // 1: settled unity route, 2: recovery dry, 3: latched dry
};

class OutputGuard {
public:
    static constexpr int kRecords = 64;
    // latency: total wet latency (samples); unityDelay: latency of the core (before voicing)
    void prepare(double sampleRate, int channels, int maxBlock, int latency, int coreLatency, double satK, double satA0);
    void reset();
    // 1. capture the block's raw input (before anything else touches it).
    void capture(const double* const* in, int nch, int n);
    // aligned dry for sample i of the current block (valid after capture()).
    double dry(int ch, int i) const noexcept;
    // 2. validate staged output; expected unity transfer applies where unity[i] != 0.
    //    mix/bypass: per-sample effective mix and bypass amount used to build the expectation.
    //    Returns the fault bits. On a fault the staged block has been replaced.
    uint32_t validate(double* const* staged, int nch, int n, const uint8_t* unity, const double* mix,
                      const double* bypass, bool satTap);
    bool inRecovery() const noexcept { return recovery_ > 0 || stats_.latched; }
    // the caller re-initialised its state after a fault: clear the request flag
    bool takeReinitRequest() noexcept { const bool r = reinit_; reinit_ = false; return r; }
    const GuardStats& stats() const noexcept { return stats_; }
    const FlightRecord& record(int i) const noexcept { return rec_[size_t(i) % kRecords]; }
    uint64_t recordCount() const noexcept { return recCount_.load(std::memory_order_acquire); }
private:
    double F_ = 48000.0;
    int channels_ = 2, maxBlock_ = 512, latency_ = 0, coreLatency_ = 0, recoveryLen_ = 0;
    std::vector<std::vector<double>> ring_;   // own input copy
    int64_t inCount_ = 0, outCount_ = 0;
    int ringLen_ = 0;
    std::vector<std::vector<double>> dryBlk_, expBlk_;   // aligned dry and expected unity transfer
    Saturator sat_;
    static constexpr int kWarm = 64;   // > the saturator's FIR memory in base samples
    std::vector<double> satAlpha_, warm_;
    bool expReady_ = false;
    double satA0_ = 0.012;
    double peakHold_ = 0.0, peakDecay_ = 0.0;
    std::vector<double> lastSafe_;
    int recovery_ = 0;
    bool reinit_ = false;
    int64_t faultTimes_[3] = {INT64_MIN, INT64_MIN, INT64_MIN};
    GuardStats stats_{};
    FlightRecord rec_[kRecords]{};
    std::atomic<uint64_t> recCount_{0};
};

} // namespace glide

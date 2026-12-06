// Built without fast-math so the finite checks below cannot be optimised away
// (see CMakeLists.txt: this file is compiled with -fno-finite-math-only / /fp:precise).
#include "glide/output_guard.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace glide {

namespace {
// bit-level finiteness test: independent of compiler floating-point assumptions
inline bool finiteBits(double v) noexcept {
    uint64_t b; std::memcpy(&b, &v, sizeof b);
    return ((b >> 52) & 0x7FF) != 0x7FF;
}
constexpr int kBlend = 32;      // samples to blend from the last safe sample into dry
constexpr int kFadeBack = 480;  // samples to cross back from dry after recovery (10 ms at 48 kHz)
}

void OutputGuard::prepare(double sampleRate, int channels, int maxBlock, int latency, int coreLatency, double satK, double satA0) {
    F_ = sampleRate; channels_ = std::max(1, channels); maxBlock_ = std::max(1, maxBlock);
    latency_ = latency; coreLatency_ = coreLatency; satA0_ = satA0;
    ringLen_ = latency + maxBlock_ + kWarm + 2;
    ring_.assign(channels_, std::vector<double>(size_t(ringLen_), 0.0));
    dryBlk_.assign(channels_, std::vector<double>(size_t(maxBlock_), 0.0));
    expBlk_.assign(channels_, std::vector<double>(size_t(maxBlock_), 0.0));
    sat_.prepare(channels_, satK);
    satAlpha_.assign(size_t(maxBlock_ + kWarm), satA0);
    warm_.assign(size_t(maxBlock_ + kWarm), 0.0);
    lastSafe_.assign(channels_, 0.0);
    peakDecay_ = std::exp(-1.0 / (3.0 * F_));
    recoveryLen_ = latency + int(0.1 * F_);
    reset();
}

void OutputGuard::reset() {
    for (auto& r : ring_) std::fill(r.begin(), r.end(), 0.0);
    inCount_ = outCount_ = 0;
    sat_.reset();
    std::fill(lastSafe_.begin(), lastSafe_.end(), 0.0);
    peakHold_ = 0.0;
    recovery_ = 0; reinit_ = false;
    for (auto& t : faultTimes_) t = INT64_MIN;
    stats_ = GuardStats{};
    recCount_.store(0, std::memory_order_release);
}

void OutputGuard::capture(const double* const* in, int nch, int n) {
    for (int i = 0; i < n; ++i) {
        const int64_t idx = inCount_ + i;
        const size_t s = size_t(idx % ringLen_);
        double pk = 0.0;
        for (int c = 0; c < channels_; ++c) {
            double v = (c < nch && in && in[c]) ? in[c][i] : 0.0;
            if (!finiteBits(v)) v = 0.0;
            ring_[size_t(c)][s] = v;
            pk = std::max(pk, std::abs(v));
        }
        peakHold_ = std::max(pk, peakHold_ * peakDecay_);
        // aligned dry for this output sample, and the core-aligned dry fed to the guard's saturator
        const int64_t dIdx = idx - latency_, cIdx = idx - coreLatency_;
        for (int c = 0; c < channels_; ++c) {
            dryBlk_[size_t(c)][size_t(i)] = dIdx >= 0 ? ring_[size_t(c)][size_t(dIdx % ringLen_)] : 0.0;
            expBlk_[size_t(c)][size_t(i)] = cIdx >= 0 ? ring_[size_t(c)][size_t(cIdx % ringLen_)] : 0.0;
        }
    }
    inCount_ += n;
    expReady_ = false;   // the expected unity transfer is computed in validate(), only when needed
}

double OutputGuard::dry(int ch, int i) const noexcept { return dryBlk_[size_t(ch)][size_t(i)]; }

uint32_t OutputGuard::validate(double* const* staged, int nch, int n, const uint8_t* unity, const double* mix,
                               const double* bypass, bool satTap) {
    uint32_t fault = kFaultNone;
    const double bound = 6.0 * peakHold_ + 0.05;
    double outPk = 0.0, outE = 0.0, inPk = 0.0;
    nch = std::min(nch, channels_);
    bool anyUnity = false;
    for (int i = 0; unity && i < n; ++i) if (unity[i]) { anyUnity = true; break; }
    if (satA0_ == 0.0) satTap = false;   // v1.6.0: no saturation at unity, the expected wet is the aligned dry
    if (anyUnity && satTap && !expReady_) {
        // Independent expected wet at unity: the guard's own saturator, base alpha, run from a reset state
        // over kWarm samples of the guard's own input history before the block. The oversampling FIRs have
        // finite memory (< kWarm samples), so this equals a continuously running instance exactly.
        const int64_t first = inCount_ - n - coreLatency_ - kWarm;
        for (int c = 0; c < channels_; ++c) {
            double* w = warm_.data();
            for (int i = 0; i < kWarm + n; ++i) {
                const int64_t idx = first + i;
                w[i] = idx >= 0 ? ring_[size_t(c)][size_t(idx % ringLen_)] : 0.0;
            }
            sat_.reset();
            sat_.process(c, w, w, satAlpha_.data(), kWarm + n);
            std::copy(w + kWarm, w + kWarm + n, expBlk_[size_t(c)].begin());
        }
        expReady_ = true;
    }
    for (int c = 0; c < nch; ++c) {
        const double* y = staged[c];
        const double* d = dryBlk_[size_t(c)].data();
        const double* e = expBlk_[size_t(c)].data();
        for (int i = 0; i < n; ++i) {
            const double v = y[i];
            if (!finiteBits(v)) { fault |= kFaultNonFinite; ++stats_.nonfinite; continue; }
            const double a = std::abs(v);
            if (a > bound) { fault |= kFaultOverBound; ++stats_.overBound; }
            outPk = std::max(outPk, a); outE += v * v;
            inPk = std::max(inPk, std::abs(d[i]));
            if (unity && unity[i]) {
                const double m = mix ? mix[i] : 1.0, b = bypass ? bypass[i] : 0.0;
                const double wet = satTap ? e[i] : d[i];
                double ex = m == 1.0 ? wet : (m == 0.0 ? d[i] : (1.0 - m) * d[i] + m * wet);
                ex = b == 0.0 ? ex : (b == 1.0 ? d[i] : ex + (d[i] - ex) * b);
                const double err = std::abs(v - ex);
                ++stats_.unityChecked;
                stats_.maxUnityErr = std::max(stats_.maxUnityErr, err);
                if (err > 1e-6 * std::max(1.0, std::abs(ex))) { fault |= kFaultUnityMismatch; ++stats_.unityMismatch; }
            }
        }
    }
    const int64_t first = outCount_;
    uint8_t route = 0;
    if (fault) {
        ++stats_.faults;
        if (stats_.firstFaultSample < 0) stats_.firstFaultSample = first;
        stats_.lastFaultSample = first;
        faultTimes_[0] = faultTimes_[1]; faultTimes_[1] = faultTimes_[2]; faultTimes_[2] = first;
        if (faultTimes_[0] != INT64_MIN && first - faultTimes_[0] <= int64_t(10.0 * F_)) stats_.latched = true;
        recovery_ = recoveryLen_;
        reinit_ = true;
    }
    // replace / blend: fault, recovery period or latched -> aligned dry
    if (fault || recovery_ > 0 || stats_.latched) {
        route = stats_.latched ? 3 : 2;
        for (int c = 0; c < nch; ++c) {
            double* y = staged[c];
            const double* d = dryBlk_[size_t(c)].data();
            const double l0 = lastSafe_[size_t(c)];
            const double off = l0 - (n > 0 ? d[0] : 0.0);
            for (int i = 0; i < n; ++i) {
                const double k = i < kBlend ? 1.0 - double(i + 1) / kBlend : 0.0;
                y[i] = d[i] + off * k;   // from the last proven-safe sample, never from a corrupt one
            }
        }
        if (!fault && !stats_.latched) recovery_ = std::max(0, recovery_ - n);
        if (recovery_ == 0 && !stats_.latched) recovery_ = -kFadeBack;   // fade back next blocks
    } else if (recovery_ < 0) {
        // crossfade from dry back to the validated output
        for (int i = 0; i < n && recovery_ < 0; ++i, ++recovery_) {
            const double g = 1.0 + double(recovery_) / kFadeBack;   // 0 -> 1
            for (int c = 0; c < nch; ++c) {
                const double d = dryBlk_[size_t(c)][size_t(i)];
                staged[c][i] = d + (staged[c][i] - d) * g;
            }
        }
    }
    for (int c = 0; c < nch; ++c) if (n > 0) lastSafe_[size_t(c)] = staged[c][n - 1];
    if (unity && n > 0 && unity[n - 1] && route == 0) route = 1;
    FlightRecord& r = rec_[size_t(stats_.blocks % kRecords)];
    r.sample = first; r.inPeak = float(inPk); r.outPeak = float(outPk);
    r.outRms = float(std::sqrt(outE / std::max(1, n * nch))); r.fault = fault; r.route = route;
    recCount_.store(stats_.blocks + 1, std::memory_order_release);
    ++stats_.blocks; stats_.samples += uint64_t(n);
    outCount_ += n;
    return fault;
}

} // namespace glide

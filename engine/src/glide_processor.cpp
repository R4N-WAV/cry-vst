#include "glide/glide_processor.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace glide {

EngineConfig profileConfig(Quality q, double sampleRate) {
    EngineConfig c;
    // Scale frame sizes with the sample rate (durations defined at 48 kHz).
    int scale = 1;
    while (sampleRate > 48000.0 * scale * 1.4) scale *= 2;
    if (q == Quality::Online) {
        c.fftSize = 2048 * scale;
        c.hop = 512 * scale;    // N/4
    } else {
        c.fftSize = 4096 * scale;
        c.hop = 512 * scale;    // N/8
    }
    return c;
}

void GlideProcessor::prepare(double sampleRate, int maxBlock, int channels) {
    F_ = sampleRate;
    maxBlock_ = std::max(1, maxBlock);
    channels_ = std::clamp(channels, 1, kMaxCh);
    int L[2];
    int nMax = 0, hMax = 0;
    for (int i = 0; i < 2; ++i) {
        if (!eng_[i]) eng_[i] = std::make_unique<SpectralEngine>();
        const EngineConfig cfg = hasOverride_[i] ? override_[i] : profileConfig(Quality(i), sampleRate);
        eng_[i]->prepare(sampleRate, channels_, cfg);
        L[i] = eng_[i]->latencySamples();
        nMax = std::max(nMax, cfg.fftSize); hMax = std::max(hMax, cfg.hop);
    }
    coreLatency_ = std::max(L[0], L[1]);
    for (int i = 0; i < 2; ++i) {
        pad_[i] = coreLatency_ - L[i];
        padRing_[i].assign(channels_, std::vector<double>(size_t(pad_[i]) + 1, 0.0));
    }
    alignMaxLag_ = int(std::ceil(0.002 * sampleRate));
    aligner_.prepare(sampleRate, alignMaxLag_);
    voicing_.prepare(sampleRate, channels_, maxBlock_);
    voicing_.setTaps(taps_);
    voiceLatency_ = voicing_.latencySamples();
    latency_ = coreLatency_ + voiceLatency_;

    // settled-unity route windows (input samples), derived from the grain geometry:
    //   wAhead_: a grain reaches N/2 + H ahead of a command change (look-ahead available: Lc > wAhead_)
    //   wOut_  : the route starts N/2 + H after the last non-zero command
    //   ramp_  : explicit transition, 10 ms
    //   wReset_: the engine is settled late enough that every output sample it can still
    //            change is already fully on the dry route
    wAhead_ = nMax / 2 + hMax;
    wOut_ = nMax / 2 + hMax;
    ramp_ = std::max(16, int(0.010 * F_));
    wReset_ = coreLatency_ + nMax + ramp_ + wOut_;
    cmdLen_ = coreLatency_ + maxBlock_ + 4;
    lastNzRing_.assign(size_t(cmdLen_), INT64_MIN / 4);
    cmdRing_.assign(size_t(cmdLen_), 0.0);

    histLen_ = 2 * coreLatency_ + 2 * maxBlock_;
    histIn_.assign(channels_, std::vector<double>(histLen_, 0.0));
    histP_.assign(histLen_, 0.0);
    histQ_.assign(histLen_, 0.0);
    dryLen_ = latency_ + maxBlock_ + 2;
    dryRing_.assign(channels_, std::vector<double>(dryLen_, 0.0));
    neutralRing_.assign(channels_, std::vector<double>(size_t(voiceLatency_) + 1, 0.0));
    bufIn_.assign(channels_, std::vector<double>(maxBlock_));
    bufOut_.assign(channels_, std::vector<double>(maxBlock_));
    bufAlt_.assign(channels_, std::vector<double>(maxBlock_));
    bufFade_.assign(channels_, std::vector<double>(maxBlock_));
    convIn_.assign(kMaxCh, std::vector<double>(maxBlock_));
    convOut_.assign(kMaxCh, std::vector<double>(maxBlock_));
    zeros_.assign(maxBlock_, 0.0);
    pScratch_.assign(maxBlock_, 0.0);
    qScratch_.assign(maxBlock_, 0.0);
    uBuf_.assign(maxBlock_, 0.0);
    mixBuf_.assign(maxBlock_, 1.0);
    bypBuf_.assign(maxBlock_, 0.0);
    unityBuf_.assign(maxBlock_, 0);
    bypassStep_ = 1.0 / std::max(1.0, 0.010 * F_);
    mixA_ = 1.0 - std::exp(-1.0 / (0.020 * F_));
    guard_.prepare(sampleRate, channels_, maxBlock_, latency_, coreLatency_, VoicingConfig{}.satK, VoicingConfig{}.satA0);
    reset();
}

void GlideProcessor::reset() {
    for (auto& e : eng_) if (e) e->reset();
    for (int i = 0; i < 2; ++i) { for (auto& r : padRing_[i]) std::fill(r.begin(), r.end(), 0.0); padPos_[i] = 0; }
    for (auto& r : histIn_) std::fill(r.begin(), r.end(), 0.0);
    std::fill(histP_.begin(), histP_.end(), 0.0);
    std::fill(histQ_.begin(), histQ_.end(), 0.0);
    histPos_ = 0; histCount_ = 0;
    for (auto& r : dryRing_) std::fill(r.begin(), r.end(), 0.0);
    for (auto& r : neutralRing_) std::fill(r.begin(), r.end(), 0.0);
    inPos_ = 0; outPos_ = 0; neutralPos_ = 0;
    std::fill(lastNzRing_.begin(), lastNzRing_.end(), INT64_MIN / 4);
    std::fill(cmdRing_.begin(), cmdRing_.end(), 0.0);
    lastNz_ = INT64_MIN / 4; settled_ = false;
    routeGain_ = unityRouteOn_ ? 1.0 : 0.0; routeFull_ = 0;
    voicing_.reset();
    guard_.reset();
    aligner_.reset();
    alignQuiet_ = aligner_.active() ? 0 : INT64_MAX / 4;
    mixSm_ = 1.0; mixInit_ = false;
    jump_ = false;
    active_ = int(effectiveQuality());
    fadingFrom_ = -1;
    bypassMix_ = bypassTarget_ ? 1.0 : 0.0;
}

void GlideProcessor::setQuality(Quality q) {
    if (q == selected_) return;
    selected_ = q;
    if (int(effectiveQuality()) != active_) switchTo(effectiveQuality());
}

void GlideProcessor::setOffline(bool offline) {
    if (offline == offline_) return;
    offline_ = offline;
    if (int(effectiveQuality()) != active_) switchTo(effectiveQuality());
}

// Warm the newly selected engine on retained input + control history, then
// crossfade.  Never compares an unwarmed path with a steady one.
void GlideProcessor::switchTo(Quality q) {
    const int idx = int(q);
    if (!eng_[idx]) return;
    SpectralEngine& e = *eng_[idx];
    e.reset();
    for (auto& r : padRing_[idx]) std::fill(r.begin(), r.end(), 0.0);
    padPos_[idx] = 0;
    const int64_t avail = std::min<int64_t>(histCount_, histLen_);
    int64_t pos = histPos_ - avail;
    int64_t left = avail;
    while (left > 0) {
        const int n = int(std::min<int64_t>(left, maxBlock_));
        const double* ip[kMaxCh];
        double* op[kMaxCh];
        for (int c = 0; c < channels_; ++c) {
            for (int i = 0; i < n; ++i) bufIn_[c][i] = histIn_[c][size_t((pos + i) % histLen_)];
            ip[c] = bufIn_[c].data(); op[c] = bufAlt_[c].data();
        }
        for (int i = 0; i < n; ++i) { pScratch_[i] = histP_[size_t((pos + i) % histLen_)]; qScratch_[i] = histQ_[size_t((pos + i) % histLen_)]; }
        runEngine(idx, ip, op, channels_, n, pScratch_.data(), qScratch_.data());
        pos += n; left -= n;
    }
    if (histCount_ == 0) { active_ = idx; fadingFrom_ = -1; return; }
    fadingFrom_ = active_;
    active_ = idx;
    fadeLen_ = std::max(1, int(0.020 * F_));
    fadePos_ = 0;
}

void GlideProcessor::runEngine(int idx, const double* const* in, double* const* out, int nch, int n,
                               const double* p, const double* q) {
    eng_[idx]->process(in, out, nch, n, p, q);
    const int pad = pad_[idx];
    if (pad == 0) return;
    const int len = pad + 1;
    for (int c = 0; c < nch && c < channels_; ++c) {
        auto& ring = padRing_[idx][c];
        int64_t pos = padPos_[idx];
        for (int i = 0; i < n; ++i) {
            ring[size_t(pos % len)] = out[c][i];
            out[c][i] = ring[size_t((pos + 1) % len)];
            ++pos;
        }
    }
    padPos_[idx] += n;
}

// The active engine (and, during a quality crossfade, the outgoing one).
void GlideProcessor::runCore(const double* const* in, double* const* out, int n, const double* p, const double* q) {
    double* fp[kMaxCh];
    for (int c = 0; c < channels_; ++c) fp[c] = bufFade_[c].data();
    runEngine(active_, in, out, channels_, n, p, q);
    if (fadingFrom_ >= 0) {
        runEngine(fadingFrom_, in, fp, channels_, n, p, q);
        for (int i = 0; i < n; ++i) {
            const double g = std::min(1.0, double(fadePos_ + i) / fadeLen_);
            const double a = std::sin(0.5 * std::numbers::pi * g), b = std::cos(0.5 * std::numbers::pi * g);
            for (int c = 0; c < channels_; ++c) out[c][i] = a * out[c][i] + b * fp[c][i];
        }
        fadePos_ += n;
        if (fadePos_ >= fadeLen_) fadingFrom_ = -1;
    }
}

#ifdef GLIDE_FAULT_INJECTION
void GlideProcessor::inject(FaultInject stage, double* const* buf, int nch, int n) {
    if (inj_ != stage) return;
    for (int i = 0; i < n; ++i) {
        const int64_t o = outPos_ + i;
        if (o < injAt_ || o >= injAt_ + injLen_) continue;
        double v = 0.99 * std::sin(2.0 * std::numbers::pi * 15000.0 * double(o) / F_);
        if (stage == FaultInject::CoreNaN) v = std::numeric_limits<double>::quiet_NaN();
        if (stage == FaultInject::CoreInf) v = std::numeric_limits<double>::infinity();
        for (int c = 0; c < nch; ++c) buf[c][i] = (stage == FaultInject::CoreNaN || stage == FaultInject::CoreInf) ? v : buf[c][i] + v;
    }
}
#endif

void GlideProcessor::processChunk(const double* const* in, double* const* out, int nch, int n,
                                  const double* p, const double* q, const double* mix, bool record) {
    // 0. the guard captures its own copy of the raw input before anything else runs
    guard_.capture(in, nch, n);

    // 1. sanitised input; history for warm switching; aligned-dry ring
    for (int c = 0; c < channels_; ++c)
        for (int i = 0; i < n; ++i) {
            const double v = c < nch && in[c] ? in[c][i] : 0.0;
            bufIn_[c][i] = std::isfinite(v) ? v : 0.0;
        }
    // 1b. confirmed input repair (wet path only; the guard's dry copy above stays original)
    if (channels_ >= 2 && aligner_.active()) {
        aligner_.process(bufIn_[0].data(), bufIn_[1].data(), n);
        alignQuiet_ = 0;
    } else if (alignQuiet_ < INT64_MAX / 4) alignQuiet_ += n;
    // the guard's unity oracle is the original input: compare only once repaired samples have left the pipeline
    const bool oracleValid = alignQuiet_ > int64_t(latency_ + maxBlock_);
    if (record) {
        for (int i = 0; i < n; ++i) {
            const size_t s = size_t((histPos_ + i) % histLen_);
            for (int c = 0; c < channels_; ++c) histIn_[c][s] = bufIn_[c][i];
            histP_[s] = p[i]; histQ_[s] = q[i];
        }
        histPos_ += n; histCount_ += n;
    }
    for (int c = 0; c < channels_; ++c)
        for (int i = 0; i < n; ++i) dryRing_[c][size_t((inPos_ + i) % dryLen_)] = bufIn_[c][i];

    // 2. pitch core, split where the engine is settled to identity on a zero run
    const double* ip[kMaxCh];
    double* op[kMaxCh];
    int segStart = 0;
    auto runSeg = [&](int a, int b) {
        if (b <= a) return;
        for (int c = 0; c < channels_; ++c) { ip[c] = bufIn_[c].data() + a; op[c] = bufOut_[c].data() + a; }
        runCore(ip, op, b - a, p + a, q + a);
    };
    for (int i = 0; i < n; ++i) {
        const int64_t idx = inPos_ + i;
        double pi = std::isfinite(p[i]) ? p[i] : 0.0;
        if (pi != 0.0) { lastNz_ = idx; settled_ = false; }
        lastNzRing_[size_t(idx % cmdLen_)] = lastNz_;
        cmdRing_[size_t(idx % cmdLen_)] = pi;
        if (unityRouteOn_ && !settled_ && idx - lastNz_ >= wReset_) {
            runSeg(segStart, i);
            segStart = i;
            for (auto& e : eng_) if (e) e->settleUnity();
            settled_ = true;
            ++diag_.engineSettles;
        }
    }
    runSeg(segStart, n);
#ifdef GLIDE_FAULT_INJECTION
    { double* cp[kMaxCh]; for (int c = 0; c < channels_; ++c) cp[c] = bufOut_[c].data();
      inject(FaultInject::CoreTone, cp, channels_, n); inject(FaultInject::CoreNaN, cp, channels_, n); inject(FaultInject::CoreInf, cp, channels_, n);
      if (inj_ == FaultInject::EngineState && outPos_ <= injAt_ && injAt_ < outPos_ + n) for (auto& e : eng_) if (e) e->debugCorruptState(); }
#endif

    // 3. settled-unity route on the core timeline (core sample i is input index j = idx - Lc)
    const double rstep = 1.0 / ramp_;
    for (int i = 0; i < n; ++i) {
        const int64_t j = inPos_ + i - coreLatency_;
        bool target = unityRouteOn_;
        if (target && j + wAhead_ >= 0) target = lastNzRing_[size_t((j + wAhead_) % cmdLen_)] < j - wOut_;
        if (target) routeGain_ = std::min(1.0, routeGain_ + rstep);
        else routeGain_ = std::max(0.0, routeGain_ - rstep);
        routeFull_ = routeGain_ == 1.0 ? routeFull_ + 1 : 0;
        if (routeGain_ == 1.0) ++diag_.routeSamples;
        for (int c = 0; c < channels_; ++c) {
            const double d = j >= 0 ? dryRing_[c][size_t(j % dryLen_)] : 0.0;
            double& y = bufOut_[c][i];
            y = routeGain_ == 1.0 ? d : (routeGain_ == 0.0 ? y : y + (d - y) * routeGain_);
        }
        uBuf_[i] = j >= 0 ? std::min(1.0, std::abs(cmdRing_[size_t(j % cmdLen_)]) / 12.0) : 0.0;
        // the guard compares against its unity oracle only where everything upstream is settled
        unityBuf_[i] = (oracleValid && routeGain_ == 1.0 && routeFull_ > voiceLatency_ + 64) ? 1 : 0;
    }

    // 4. voicing (or a pure Lv delay for the neutral development core)
    double* cp[kMaxCh];
    for (int c = 0; c < channels_; ++c) cp[c] = bufOut_[c].data();
    const bool voicingSettledBefore = voicing_.settledZero();
    if (neutral_) {
        const int len = voiceLatency_ + 1;
        for (int c = 0; c < channels_; ++c) {
            int64_t pos = neutralPos_;
            for (int i = 0; i < n; ++i, ++pos) {
                neutralRing_[c][size_t(pos % len)] = bufOut_[c][i];
                bufOut_[c][i] = neutralRing_[c][size_t((pos + 1) % len)];
            }
        }
        neutralPos_ += n;
    } else {
        voicing_.process(cp, channels_, n, uBuf_.data(), bpm_, jump_);
    }
    jump_ = false;
#ifdef GLIDE_FAULT_INJECTION
    inject(FaultInject::PostVoicingTone, cp, channels_, n);
#endif
    // the oracle samples are shifted by the voicing latency: require the route to have been
    // on for that long (routeFull_ above) and every u-driven stage to be exactly neutral
    if (!neutral_ && !(voicingSettledBefore && voicing_.settledZero())) std::fill(unityBuf_.begin(), unityBuf_.begin() + n, uint8_t(0));

    // 5. MIX with aligned dry, then IN/OUT
    for (int i = 0; i < n; ++i) {
        const double mt = mix ? std::clamp(std::isfinite(mix[i]) ? mix[i] : 1.0, 0.0, 1.0) : 1.0;
        if (!mixInit_) { mixSm_ = mt; mixInit_ = true; }   // a session starts at its stored MIX
        mixSm_ += mixA_ * (mt - mixSm_);
        if (std::abs(mixSm_ - mt) < 1e-9) mixSm_ = mt;
        const double target = bypassTarget_ ? 1.0 : 0.0;
        if (bypassMix_ < target) bypassMix_ = std::min(target, bypassMix_ + bypassStep_);
        else if (bypassMix_ > target) bypassMix_ = std::max(target, bypassMix_ - bypassStep_);
        mixBuf_[i] = mixSm_; bypBuf_[i] = bypassMix_;
        for (int c = 0; c < channels_; ++c) {
            const double d = guard_.dry(c, i);   // aligned dry (Lc + Lv); identical to dryRing_ content
            const double w = bufOut_[c][i];
            double y = mixSm_ == 1.0 ? w : (mixSm_ == 0.0 ? d : (1.0 - mixSm_) * d + mixSm_ * w);
            y = bypassMix_ == 0.0 ? y : (bypassMix_ == 1.0 ? d : y + (d - y) * bypassMix_);
            bufOut_[c][i] = y;
        }
    }
#ifdef GLIDE_FAULT_INJECTION
    inject(FaultInject::FinalTone, cp, channels_, n);
#endif

    // 6. validate the staged block before it is committed to the host buffers
    guard_.validate(cp, channels_, n, unityBuf_.data(), mixBuf_.data(), bypBuf_.data(), neutral_ ? false : taps_.sat);
    if (guard_.takeReinitRequest()) {
        // discard every piece of possibly contaminated state; the guard outputs dry meanwhile
        for (auto& e : eng_) if (e) e->reset();
        for (int k = 0; k < 2; ++k) { for (auto& r : padRing_[k]) std::fill(r.begin(), r.end(), 0.0); padPos_[k] = 0; }
        fadingFrom_ = -1;
        voicing_.reset();
        settled_ = false;
        ++diag_.guardReinits;
    }
    for (int c = 0; c < nch; ++c)
        for (int i = 0; i < n; ++i) out[c][i] = c < channels_ ? bufOut_[c][i] : 0.0;
    inPos_ += n;
    outPos_ += n;
}

template <typename T>
void GlideProcessor::process(const T* const* in, T* const* out, int nch, int numSamples,
                             const double* pitchSt, const double* timbre, const double* mix) {
    int done = 0;
    const int cc = std::min(nch, int(kMaxCh));
    while (done < numSamples) {
        const int n = std::min(maxBlock_, numSamples - done);
        double* ib[kMaxCh]; double* ob[kMaxCh];
        for (int c = 0; c < cc; ++c) {
            ib[c] = convIn_[c].data(); ob[c] = convOut_[c].data();
            for (int i = 0; i < n; ++i) ib[c][i] = (in && in[c]) ? double(in[c][done + i]) : 0.0;
        }
        const double* p = pitchSt ? pitchSt + done : zeros_.data();
        const double* q = timbre ? timbre + done : zeros_.data();
        const double* m = mix ? mix + done : nullptr;
        processChunk(ib, ob, cc, n, p, q, m, true);
        for (int c = 0; c < cc; ++c)
            if (out && out[c]) for (int i = 0; i < n; ++i) out[c][done + i] = T(ob[c][i]);
        done += n;
    }
}

template void GlideProcessor::process<float>(const float* const*, float* const*, int, int, const double*, const double*, const double*);
template void GlideProcessor::process<double>(const double* const*, double* const*, int, int, const double*, const double*, const double*);

} // namespace glide

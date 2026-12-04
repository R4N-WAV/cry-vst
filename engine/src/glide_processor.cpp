#include "glide/glide_processor.h"
#include <algorithm>
#include <cmath>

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
    for (int i = 0; i < 2; ++i) {
        if (!eng_[i]) eng_[i] = std::make_unique<SpectralEngine>();
        const EngineConfig cfg = hasOverride_[i] ? override_[i] : profileConfig(Quality(i), sampleRate);
        eng_[i]->prepare(sampleRate, channels_, cfg);
        L[i] = eng_[i]->latencySamples();
    }
    latency_ = std::max(L[0], L[1]);
    for (int i = 0; i < 2; ++i) {
        pad_[i] = latency_ - L[i];
        padRing_[i].assign(channels_, std::vector<double>(size_t(pad_[i]) + 1, 0.0));
    }
    histLen_ = 2 * latency_ + 2 * maxBlock_;
    histIn_.assign(channels_, std::vector<double>(histLen_, 0.0));
    histP_.assign(histLen_, 0.0);
    histQ_.assign(histLen_, 0.0);
    dryLen_ = latency_ + 1;
    dryRing_.assign(channels_, std::vector<double>(dryLen_, 0.0));
    bufIn_.assign(channels_, std::vector<double>(maxBlock_));
    bufOut_.assign(channels_, std::vector<double>(maxBlock_));
    bufAlt_.assign(channels_, std::vector<double>(maxBlock_));
    bufFade_.assign(channels_, std::vector<double>(maxBlock_));
    convIn_.assign(kMaxCh, std::vector<double>(maxBlock_));
    convOut_.assign(kMaxCh, std::vector<double>(maxBlock_));
    zeros_.assign(maxBlock_, 0.0);
    pScratch_.assign(maxBlock_, 0.0);
    qScratch_.assign(maxBlock_, 0.0);
    bypassStep_ = 1.0 / std::max(1.0, 0.010 * F_);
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
    dryPos_ = 0;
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

void GlideProcessor::processChunk(const double* const* in, double* const* out, int nch, int n,
                                  const double* p, const double* q, bool record) {
    // retain history (input + absolute commands) for warm switching
    if (record) {
        for (int i = 0; i < n; ++i) {
            const size_t s = size_t((histPos_ + i) % histLen_);
            for (int c = 0; c < channels_; ++c) histIn_[c][s] = c < nch ? in[c][i] : 0.0;
            histP_[s] = p[i]; histQ_[s] = q[i];
        }
        histPos_ += n; histCount_ += n;
    }
    // delayed dry for bypass (latency preserved in bypass) -> bufAlt_
    for (int c = 0; c < channels_; ++c) {
        int64_t pos = dryPos_;
        for (int i = 0; i < n; ++i) {
            dryRing_[c][size_t(pos % dryLen_)] = c < nch ? in[c][i] : 0.0;
            bufAlt_[c][i] = dryRing_[c][size_t((pos + 1) % dryLen_)];
            ++pos;
        }
    }
    dryPos_ += n;

    const double* ip[kMaxCh];
    double* op[kMaxCh];
    double* fp[kMaxCh];
    for (int c = 0; c < channels_; ++c) {
        for (int i = 0; i < n; ++i) bufIn_[c][i] = c < nch ? in[c][i] : 0.0;
        ip[c] = bufIn_[c].data(); op[c] = bufOut_[c].data(); fp[c] = bufFade_[c].data();
    }
    runEngine(active_, ip, op, channels_, n, p, q);
    if (fadingFrom_ >= 0) {
        // the outgoing engine keeps running only for the short crossfade
        runEngine(fadingFrom_, ip, fp, channels_, n, p, q);
        for (int i = 0; i < n; ++i) {
            const double g = std::min(1.0, double(fadePos_ + i) / fadeLen_);
            const double a = std::sin(0.5 * 3.141592653589793 * g), b = std::cos(0.5 * 3.141592653589793 * g);
            for (int c = 0; c < channels_; ++c) bufOut_[c][i] = a * bufOut_[c][i] + b * bufFade_[c][i];
        }
        fadePos_ += n;
        if (fadePos_ >= fadeLen_) fadingFrom_ = -1;
    }
    for (int i = 0; i < n; ++i) {
        const double target = bypassTarget_ ? 1.0 : 0.0;
        if (bypassMix_ < target) bypassMix_ = std::min(target, bypassMix_ + bypassStep_);
        else if (bypassMix_ > target) bypassMix_ = std::max(target, bypassMix_ - bypassStep_);
        for (int c = 0; c < nch; ++c) {
            const double wet = c < channels_ ? bufOut_[c][i] : 0.0;
            const double dry = c < channels_ ? bufAlt_[c][i] : 0.0;
            out[c][i] = bypassMix_ == 0.0 ? wet : (bypassMix_ == 1.0 ? dry : wet + (dry - wet) * bypassMix_);
        }
    }
}

template <typename T>
void GlideProcessor::process(const T* const* in, T* const* out, int nch, int numSamples,
                             const double* pitchSt, const double* timbre) {
    int done = 0;
    while (done < numSamples) {
        const int n = std::min(maxBlock_, numSamples - done);
        double* ib[16]; double* ob[16];
        const int cc = std::min(nch, int(kMaxCh));
        for (int c = 0; c < cc; ++c) {
            ib[c] = convIn_[c].data(); ob[c] = convOut_[c].data();
            for (int i = 0; i < n; ++i) ib[c][i] = double(in[c][done + i]);
        }
        const double* p = pitchSt ? pitchSt + done : zeros_.data();
        const double* q = timbre ? timbre + done : zeros_.data();
        processChunk(ib, ob, cc, n, p, q, true);
        for (int c = 0; c < cc; ++c)
            for (int i = 0; i < n; ++i) out[c][done + i] = T(ob[c][i]);
        done += n;
    }
}

template void GlideProcessor::process<float>(const float* const*, float* const*, int, int, const double*, const double*);
template void GlideProcessor::process<double>(const double* const*, double* const*, int, int, const double*, const double*);

} // namespace glide

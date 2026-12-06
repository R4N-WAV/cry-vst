#include "glide/voicing.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace glide {

namespace {
constexpr double kPi = std::numbers::pi_v<double>;
double besselI0(double x) {
    double s = 1.0, t = 1.0;
    for (int k = 1; k < 64; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; if (t < 1e-17 * s) break; }
    return s;
}
double smoothstep(double e0, double e1, double x) {
    const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
double dbToAmp(double db) { return std::pow(10.0, db / 20.0); }
} // namespace

// ---------------------------------------------------------------------------
// Saturator: 4x linear-phase oversampled difference branch.
// Up-sampler and down-sampler share one Kaiser-windowed sinc prototype (97 taps at
// 4F, cut-off 0.5 F, beta 8).  Each has a base-rate delay of 12 samples, so the
// residual arrives 24 base samples late; the direct path is delayed by 24.
// ---------------------------------------------------------------------------
namespace { constexpr int kHalfDelay = Saturator::kDelay / 2; constexpr int kSatTaps = 2 * kHalfDelay * Saturator::kOS + 1; }

void Saturator::prepare(int channels, double k) {
    channels_ = channels; k_ = k;
    h_.assign(kSatTaps, 0.0);
    const int c = kSatTaps / 2;
    const double fc = 0.5 / kOS;   // cycles per 4x sample: base Nyquist
    const double beta = 8.0, i0b = besselI0(beta);
    double sum = 0.0;
    for (int i = 0; i < kSatTaps; ++i) {
        const double t = i - c;
        const double sinc = t == 0 ? 2.0 * fc : std::sin(2.0 * kPi * fc * t) / (kPi * t);
        const double r = t / c;
        const double w = besselI0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0b;
        h_[i] = sinc * w; sum += h_[i];
    }
    for (auto& v : h_) v /= sum;   // unit DC gain at the 4x rate
    upHist_.assign(channels, std::vector<double>(2 * (kSatTaps / kOS + 2), 0.0));   // mirrored
    dnHist_.assign(channels, std::vector<double>(2 * kSatTaps, 0.0));
    direct_.assign(channels, std::vector<double>(kDelay + 1, 0.0));
    upPos_.assign(channels, 0); dnPos_.assign(channels, 0); dPos_.assign(channels, 0);
}

void Saturator::reset() {
    for (auto& v : upHist_) std::fill(v.begin(), v.end(), 0.0);
    for (auto& v : dnHist_) std::fill(v.begin(), v.end(), 0.0);
    for (auto& v : direct_) std::fill(v.begin(), v.end(), 0.0);
    std::fill(upPos_.begin(), upPos_.end(), 0); std::fill(dnPos_.begin(), dnPos_.end(), 0); std::fill(dPos_.begin(), dPos_.end(), 0);
}

void Saturator::process(int ch, const double* in, double* out, const double* alpha, int n, const double* kPer) {
    // Histories are stored twice (mirror) so every FIR reads one contiguous span: no modulo per tap.
    auto& uh = upHist_[ch]; auto& dh = dnHist_[ch]; auto& dl = direct_[ch];
    const int UH = int(uh.size()) / 2, DH = int(dh.size()) / 2, DL = int(dl.size());
    int up = upPos_[ch], dp = dnPos_[ch], pp = dPos_[ch];
    const double* h = h_.data();
    for (int i = 0; i < n; ++i) {
        const double x = in[i];
        const double kk = kPer ? kPer[i] : k_, invK = 1.0 / kk;
        up = up + 1 == UH ? 0 : up + 1;
        uh[size_t(up)] = x; uh[size_t(up + UH)] = x;
        const double* xr = &uh[size_t(up + UH)];   // xr[-j] = x[m - j]
        for (int p = 0; p < kOS; ++p) {
            double v = 0.0;
            for (int j = 0, t = p; t < kSatTaps; ++j, t += kOS) v += h[t] * xr[-j];
            v *= kOS;
            const double r = std::tanh(kk * v) * invK - v;   // nonlinear difference h(v) - v
            dp = dp + 1 == DH ? 0 : dp + 1;
            dh[size_t(dp)] = r; dh[size_t(dp + DH)] = r;
        }
        const double* rr = &dh[size_t(dp + DH)];
        double res = 0.0;
        for (int t = 0; t < kSatTaps; ++t) res += h[t] * rr[-t];
        pp = pp + 1 == DL ? 0 : pp + 1;
        dl[size_t(pp)] = x;
        const double dx = dl[size_t(pp + 1 == DL ? 0 : pp + 1)];
        out[i] = dx + alpha[i] * res;
    }
    upPos_[ch] = up; dnPos_[ch] = dp; dPos_[ch] = pp;
}

// ---------------------------------------------------------------------------
void Voicing::prepare(double sampleRate, int channels, int maxBlock, const VoicingConfig& cfg) {
    cfg_ = cfg; F_ = sampleRate; channels_ = std::max(1, channels); maxBlock_ = std::max(1, maxBlock);
    sat_.prepare(channels_, cfg_.satK);
    alpha_.assign(maxBlock_, 0.0); uDel_.assign(maxBlock_, 0.0); tmp_.assign(maxBlock_, 0.0); satKBuf_.assign(maxBlock_, cfg_.satK);
    satAtkA_ = 1.0 - std::exp(-1.0 / (cfg_.satAtkSec * F_)); satRelA_ = 1.0 - std::exp(-1.0 / (cfg_.satRelSec * F_));
    uRing_.assign(Saturator::kDelay + 1, 0.0); uPos_ = 0;
    // tone: RBJ band-pass with 0 dB peak gain (b0 = alpha, b1 = 0, b2 = -alpha), normalized by a0
    {
        const double w = 2.0 * kPi * cfg_.eqBellHz / F_, al = std::sin(w) / (2.0 * cfg_.eqBellQ), a0 = 1.0 + al;
        bellB0_ = al / a0; bellB2_ = -al / a0; bellA1_ = -2.0 * std::cos(w) / a0; bellA2_ = (1.0 - al) / a0;
    }
    bz1_.assign(channels_, 0.0); bz2_.assign(channels_, 0.0);
    shelfA_ = std::exp(-2.0 * kPi * cfg_.eqShelfHz / F_);
    sx1_.assign(channels_, 0.0); sy1_.assign(channels_, 0.0);
    detAtk_ = 1.0 - std::exp(-1.0 / (cfg_.eqDetectAttack * F_));
    detRel_ = 1.0 - std::exp(-1.0 / (cfg_.eqDetectRelease * F_));
    dHp1x_.assign(channels_, 0.0); dHp1y_.assign(channels_, 0.0);
    ctlA_ = 1.0 - std::exp(-1.0 / (cfg_.controlSmoothSec * F_));
    // tape
    lineLen_ = int(std::ceil(15.0 * F_ / cfg_.echoMinBpm)) + 8;
    line_.assign(channels_, std::vector<double>(size_t(lineLen_), 0.0));
    tapeLp_.assign(channels_, 0.0);
    tapeA_ = std::exp(-2.0 * kPi * cfg_.echoCutHz / F_);
    // width
    wHpA_ = std::exp(-2.0 * kPi * cfg_.widthHpHz / F_);
    wSx1_.assign(2, 0.0); wSy1_.assign(2, 0.0); wMx1_.assign(2, 0.0); wMy1_.assign(2, 0.0);
    detA_ = 1.0 - std::exp(-1.0 / (cfg_.widthDetectSec * F_));
    deltaA_ = 1.0 - std::exp(-1.0 / (cfg_.widthSmoothSec * F_));
    reset();
}

void Voicing::reset() {
    sat_.reset();
    satLevel_ = 0.0;
    std::fill(uRing_.begin(), uRing_.end(), 0.0); uPos_ = 0;
    std::fill(bz1_.begin(), bz1_.end(), 0.0); std::fill(bz2_.begin(), bz2_.end(), 0.0);
    std::fill(sx1_.begin(), sx1_.end(), 0.0); std::fill(sy1_.begin(), sy1_.end(), 0.0);
    std::fill(dHp1x_.begin(), dHp1x_.end(), 0.0); std::fill(dHp1y_.begin(), dHp1y_.end(), 0.0);
    pHi_ = pAll_ = 0.0; eqC_ = 0.5; gBell_ = gShelf_ = 0.0; kbDb_ = ksDb_ = 0.0; kb_ = ks_ = 0.0; ctlTick_ = 0;
    for (auto& l : line_) std::fill(l.begin(), l.end(), 0.0);
    std::fill(tapeLp_.begin(), tapeLp_.end(), 0.0);
    wpos_ = 0; delaySamples_ = 0.0; lastBpm_ = 0.0; retGain_ = 0.0; echoLive_ = false; zeroRun_ = 0;
    std::fill(wSx1_.begin(), wSx1_.end(), 0.0); std::fill(wSy1_.begin(), wSy1_.end(), 0.0);
    std::fill(wMx1_.begin(), wMx1_.end(), 0.0); std::fill(wMy1_.begin(), wMy1_.end(), 0.0);
    pS_ = pM_ = 0.0; delta_ = 0.0; wGuard_ = 0.0; wTick_ = 0;
    probe_ = VoicingProbe{};
}

int Voicing::tailSamples() const noexcept {
    // ten round trips at the slowest supported tempo after the return reaches zero is
    // not needed (the return is muted at zero); report the delay plus ten repeats at the
    // current tempo for hosts that stop processing on silence.
    const double d = delaySamples_ > 0 ? delaySamples_ : 15.0 * F_ / 120.0;
    return Saturator::kDelay + int(std::ceil(10.0 * d));
}

void Voicing::processEcho(double* const* ch, int nch, int n, const double* u, double bpm, bool jump) {
    if (jump) {   // seek: no old repeats at the new position
        for (auto& l : line_) std::fill(l.begin(), l.end(), 0.0);
        std::fill(tapeLp_.begin(), tapeLp_.end(), 0.0);
        echoLive_ = false;
    }
    const bool tempoOk = std::isfinite(bpm) && bpm >= cfg_.echoMinBpm && bpm <= cfg_.echoMaxBpm;
    if (tempoOk) lastBpm_ = bpm;
    const bool haveTempo = lastBpm_ > 0.0;
    const double dTarget = haveTempo ? 15.0 * F_ / lastBpm_ : 0.0;
    if (delaySamples_ <= 0.0) delaySamples_ = dTarget;
    const double ad = dbToAmp(cfg_.echoReturnDb);
    const double g = cfg_.echoFeedback;
    const double dA = 1.0 - std::exp(-1.0 / (0.050 * F_));   // tempo change: 50 ms glide of the tape tap
    double maxRet = 0.0;
    for (int i = 0; i < n; ++i) {
        const double target = haveTempo ? ad * u[i] : 0.0;   // no audible free-running fallback
        retGain_ += ctlA_ * (target - retGain_);
        if (std::abs(retGain_ - target) < 1e-9) retGain_ = target;   // return below -180 dB
        if (u[i] > 0.0 && haveTempo) echoLive_ = true;
        if (!echoLive_) { ++wpos_; continue; }
        delaySamples_ += dA * (dTarget - delaySamples_);
        const double rd = std::clamp(delaySamples_, 1.0, double(lineLen_ - 4));
        const double rp = double(wpos_) - rd;
        const double fl = std::floor(rp);
        const double fr = rp - fl;
        const int64_t i0 = int64_t(fl);
        for (int c = 0; c < nch && c < channels_; ++c) {
            auto& L = line_[c];
            const double a = L[size_t(((i0 % lineLen_) + lineLen_) % lineLen_)];
            const double b = L[size_t((((i0 + 1) % lineLen_) + lineLen_) % lineLen_)];
            const double z = a + (b - a) * fr;                    // convex interpolation
            tapeLp_[c] = tapeA_ * tapeLp_[c] + (1.0 - tapeA_) * z;  // tape high cut, positive weights
            const double tz = tapeLp_[c];
            L[size_t(wpos_ % lineLen_)] = ch[c][i] + g * tz;      // send is the validated wet tone
            ch[c][i] += retGain_ * tz;
        }
        maxRet = std::max(maxRet, retGain_);
        ++wpos_;
        // settled zero: return reached zero -> clear the line so a later bend cannot resurrect it
        if (u[i] == 0.0 && retGain_ == 0.0) {
            for (auto& l : line_) std::fill(l.begin(), l.end(), 0.0);
            std::fill(tapeLp_.begin(), tapeLp_.end(), 0.0);
            echoLive_ = false;
        }
    }
    probe_.echoReturn = maxRet;
    probe_.echoActive = echoLive_;
}

void Voicing::process(double* const* ch, int nch, int n, const double* uIn, double bpm, bool transportJump) {
    nch = std::min(nch, channels_);
    // u delayed by the saturator latency: every stage after it sees the u of its own sample
    double* ud = uDel_.data();
    for (int i = 0; i < n; ++i) {
        uPos_ = (uPos_ + 1) % int(uRing_.size());
        uRing_[size_t(uPos_)] = std::clamp(std::isfinite(uIn[i]) ? uIn[i] : 0.0, 0.0, 1.0);
        ud[i] = uRing_[size_t((uPos_ + 1) % int(uRing_.size()))];
    }
    // 1. saturation (always: faint floor at zero, never switched off by the control law)
    for (int i = 0; i < n; ++i) alpha_[i] = taps_.sat ? satAlpha(ud[i]) : 0.0;
    const double* kPer = nullptr;
    if (cfg_.satLevelNorm) {   // linked peak level of the saturator input, one law constant for all channels
        for (int i = 0; i < n; ++i) {
            double e = 0.0;
            for (int c = 0; c < nch; ++c) e = std::max(e, std::abs(ch[c][i]));
            satLevel_ += (e > satLevel_ ? satAtkA_ : satRelA_) * (e - satLevel_);
            satKBuf_[i] = cfg_.satG / std::max(satLevel_, cfg_.satFloor);
        }
        kPer = satKBuf_.data();
    }
    for (int c = 0; c < nch; ++c) sat_.process(c, ch[c], ch[c], alpha_.data(), n, kPer);
    probe_.u = ud[n > 0 ? n - 1 : 0];
    probe_.satAlpha = alpha_[n > 0 ? n - 1 : 0];

    // 2. tone: x + (A_bell - 1) BP(x) + (A_shelf - 1) HP1(x)
    {
        const double hiA = shelfA_;
        for (int i = 0; i < n; ++i) {
            // linked brightness detector on the pre-EQ signal (both channels)
            double ph = 0.0, pa = 0.0;
            for (int c = 0; c < nch; ++c) {
                const double x = ch[c][i];
                const double hp = hiA * (dHp1y_[c] + x - dHp1x_[c]);
                dHp1x_[c] = x; dHp1y_[c] = hp;
                ph += hp * hp; pa += x * x;
            }
            if (pa > 1e-12) {   // freeze in near silence
                pHi_ += (ph > pHi_ ? detAtk_ : detRel_) * (ph - pHi_);
                pAll_ += (pa > pAll_ ? detAtk_ : detRel_) * (pa - pAll_);
                if ((++ctlTick_ & 31) == 0) {   // control rate: every 32 samples
                    const double frac = pHi_ / (pAll_ + 1e-20);
                    eqC_ = std::clamp((10.0 * std::log10(frac + 1e-12) + 35.0) / 20.0, 0.0, 1.0);
                }
            }
            const double u = taps_.eq ? ud[i] : 0.0;
            const double tBell = cfg_.eqBellMaxDb * u;
            const double tShelf = cfg_.eqShelfMaxDb * u * (0.5 + 0.5 * eqC_);
            gBell_ += ctlA_ * (tBell - gBell_); if (std::abs(gBell_ - tBell) < 1e-7) gBell_ = tBell;   // 1e-7 dB
            gShelf_ += ctlA_ * (tShelf - gShelf_); if (std::abs(gShelf_ - tShelf) < 1e-7) gShelf_ = tShelf;
            if (gBell_ != kbDb_) { kbDb_ = gBell_; kb_ = gBell_ == 0.0 ? 0.0 : dbToAmp(gBell_) - 1.0; }
            if (gShelf_ != ksDb_) { ksDb_ = gShelf_; ks_ = gShelf_ == 0.0 ? 0.0 : dbToAmp(gShelf_) - 1.0; }
            const double kb = kb_, ks = ks_;
            for (int c = 0; c < nch; ++c) {
                const double x = ch[c][i];
                // band-pass (transposed direct form II), runs always so state is current
                const double bp = bellB0_ * x + bz1_[c];
                bz1_[c] = -bellA1_ * bp + bz2_[c];
                bz2_[c] = bellB2_ * x - bellA2_ * bp;
                const double hp = hiA * (sy1_[c] + x - sx1_[c]);
                sx1_[c] = x; sy1_[c] = hp;
                if (kb != 0.0 || ks != 0.0) ch[c][i] = x + kb * bp + ks * hp;
            }
        }
        probe_.eqBellDb = gBell_; probe_.eqShelfDb = gShelf_;
    }

    // 3. tape return
    if (taps_.echo) processEcho(ch, nch, n, ud, bpm, transportJump);
    else {
        std::fill(tmp_.begin(), tmp_.begin() + n, 0.0);
        processEcho(ch, nch, n, tmp_.data(), bpm, transportJump);
    }

    // 4. width (stereo only)
    if (nch == 2) {
        double* L = ch[0]; double* R = ch[1];
        const double maxGain = dbToAmp(cfg_.widthMaxDb) - 1.0;
        for (int i = 0; i < n; ++i) {
            const double m = 0.5 * (L[i] + R[i]), s = 0.5 * (L[i] - R[i]);
            const double sh = wHpA_ * (wSy1_[0] + s - wSx1_[0]); wSx1_[0] = s; wSy1_[0] = sh;
            const double mh = wHpA_ * (wMy1_[0] + m - wMx1_[0]); wMx1_[0] = m; wMy1_[0] = mh;
            pS_ += detA_ * (sh * sh - pS_);
            pM_ += detA_ * (mh * mh - pM_);
            if ((wTick_++ & 31) == 0) {   // control rate: every 32 samples
                const double q = 10.0 * std::log10((pS_ + 1e-15) / (pM_ + 1e-15));
                wGuard_ = (pS_ + pM_ < 1e-10) ? 0.0 : 1.0 - smoothstep(cfg_.widthGuardLoDb, cfg_.widthGuardHiDb, q);
                probe_.widthQdb = q;
            }
            const double target = taps_.width ? ud[i] * maxGain * wGuard_ : 0.0;
            delta_ += deltaA_ * (target - delta_);
            if (std::abs(delta_ - target) < 1e-8) delta_ = target;   // < -160 dB of side gain
            if (delta_ != 0.0) { const double a = delta_ * sh; L[i] += a; R[i] -= a; }
        }
        probe_.widthDelta = delta_;
    }
}

} // namespace glide

#include "glide/spectral_engine.h"
#include "glide/pitch_math.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <tuple>

namespace glide {

namespace {
int64_t floorDiv(int64_t a, int64_t b) { int64_t q = a / b; if ((a % b != 0) && ((a < 0) != (b < 0))) --q; return q; }
int nextPow2(int v) { int p = 1; while (p < v) p <<= 1; return p; }
constexpr int kKnotCap = 16;
}

void SpectralEngine::prepare(double sampleRate, int maxChannels, const EngineConfig& cfg) {
    cfg_ = cfg;
    F_ = sampleRate;
    N_ = cfg.fftSize;
    H_ = cfg.hop;
    if (N_ < 64 || (N_ & (N_ - 1)) != 0) throw std::invalid_argument("fftSize must be a power of two >= 64");
    if (H_ < 1 || N_ % H_ != 0 || H_ > N_ / 2) throw std::invalid_argument("hop must divide fftSize and be <= N/2");
    half_ = N_ / 2;
    A_ = (half_ + H_ - 1) / H_;
    channels_ = std::max(1, maxChannels);
    numChannelsActive_ = channels_;
    fft_.prepare(N_);
    win_.resize(N_);
    for (int j = 0; j < N_; ++j) win_[j] = std::sin(std::numbers::pi_v<double> * j / N_);  // periodic sqrt-Hann

    // Overlap normalisation: sum over frames of w_a*w_s at an absolute sample.
    double mn = 1e300, mx = -1e300;
    for (int off = 0; off < H_; ++off) {
        double s = 0.0;
        for (int j = off; j < N_; j += H_) s += win_[j] * win_[j];
        mn = std::min(mn, s); mx = std::max(mx, s);
    }
    if (mx - mn > 1e-9 * mx) throw std::runtime_error("window/hop do not form a partition of unity");
    norm_ = 0.5 * (mn + mx);

    // Latency: smallest L such that output index S-1-L is final after S input
    // samples for every S (derived from the scheduling, verified by tests).
    {
        int best = 0;
        const int64_t base = int64_t(N_) * 64;
        for (int64_t S = base; S < base + H_; ++S) {
            const int64_t mA = floorDiv(S - half_, H_);  // last analysed frame
            const int64_t mS = mA - A_;                  // last synthesized frame
            int L = 0;
            for (;; ++L) {
                const int64_t n = S - 1 - L;
                if (floorDiv(n + half_, H_) <= mS) break;
            }
            best = std::max(best, L);
        }
        latency_ = best;
    }

    R_ = nextPow2(4 * N_ + 4 * H_ + latency_);
    Rmask_ = R_ - 1;
    P_ = nextPow2(2 * N_);
    Pmask_ = P_ - 1;
    inRing_.assign(channels_, std::vector<double>(R_, 0.0));
    accRing_.assign(channels_, std::vector<double>(R_, 0.0));
    rRing_.assign(R_, 1.0);
    qRing_.assign(R_, 0.0);
    phiRing_.assign(R_, 0.0);
    recRing_.assign(R_, 1);
    wetRing_.assign(R_, 0);

    aFast_ = 1.0 - std::exp(-1.0 / (0.001 * F_));
    aSlow_ = 1.0 - std::exp(-1.0 / (0.030 * F_));
    onsets_.assign(64, 0);
    settleSamples_ = std::max<int64_t>(1, int64_t(std::llround(cfg_.recoverySettleSec * F_)));
    recoveryEps_ = std::exp2(cfg_.recoveryCents / 1200.0) - 1.0;

    const double nyq = 0.5 * F_;
    const int numBands = int(std::ceil(std::log2(nyq / cfg_.bandLowHz) * cfg_.bandsPerOctave)) + 2;
    const int maxTracks = cfg_.maxPeaks * 2 + numBands + 8;
    tracks_.assign(maxTracks, Track{});
    for (auto& t : tracks_) { t.knots.assign(kKnotCap, Knot{}); t.dRing.assign(P_, 0.0); }
    bandTrack_.assign(numBands, -1);

    frames_.assign(A_ + 2, Frame{});
    for (auto& f : frames_) {
        f.spec.assign(channels_, std::vector<cd>(half_ + 1));
        f.regions.reserve(cfg_.maxPeaks + numBands + 4);
        f.pkX.reserve(cfg_.maxPeaks); f.pkW.reserve(cfg_.maxPeaks);
    }
    prevSpec_.assign(channels_, std::vector<cd>(half_ + 1));
    work_.assign(N_, cd());
    grain_.assign(N_, cd());
    power_.assign(half_ + 1, 0.0);
    peaks_.reserve(half_);
    owner_.assign(half_ + 1, -1);
    pairs_.reserve(size_t(cfg_.maxPeaks) * maxTracks);

    // envelope grid
    envGridX_.clear();
    const double x0 = std::log2(cfg_.bandLowHz / 440.0), x1 = std::log2(nyq / 440.0);
    for (double x = x0; x <= x1 + 1e-9; x += 1.0 / cfg_.timbreKnotsPerOctave) envGridX_.push_back(x);
    const size_t K = envGridX_.size();
    for (auto& f : frames_) f.envH.assign(K, 0.0);
    mat_.assign(K * K, 0.0);
    rhs_.assign(K, 0.0);
    // owners per frame are stored via regions' k-range + frame owner copy
    for (auto& f : frames_) f.pkX.clear();
    frameOwners_.assign(A_ + 2, std::vector<int>(half_ + 1, -1));
    lastEnv_.assign(K, 0.0);

    // Shared synthesis tables (all built here; process() never allocates).
    nBases_ = 0; Mmax_ = 0;
    if (cfg_.sharedSynthesis) {
        if (cfg_.sharedBasis != SharedBasis::Chebyshev) buildHermiteBasis(bases_[nBases_++]);
        if (cfg_.sharedBasis != SharedBasis::HopHermite) buildChebyshevBasis(bases_[nBases_++], std::clamp(cfg_.chebOrder, 1, 64));
        for (int b = 0; b < nBases_; ++b) Mmax_ = std::max(Mmax_, bases_[b].M);
        Z_.assign(channels_, std::vector<std::vector<cd>>(Mmax_, std::vector<cd>(N_)));
        fftf_.prepare(N_);
        fRe_.assign(N_, 0.f); fIm_.assign(N_, 0.f);
        outAcc_.assign(channels_, std::vector<double>(N_, 0.0));
        rhoN_.assign(Mmax_, cd());
        const size_t maxRegions = size_t(cfg_.maxPeaks + numBands + 4);
        regS_.assign(maxRegions, 0); regAmp_.assign(maxRegions, 0.0); regDc0_.assign(maxRegions, 0.0);
        regMode_.assign(maxRegions, 0); fbOrder_.reserve(maxRegions);
        for (int b = 0; b < 2; ++b) {
            plan_[b].coef.assign(maxRegions * size_t(Mmax_), cd());
            plan_[b].err.assign(maxRegions, 0.0); plan_[b].m.assign(maxRegions, 0); plan_[b].mode.assign(maxRegions, 0);
        }
    }
    phas_.assign(N_, cd(1.0, 0.0));
    wgt_.assign(half_ + 1, 0.0);
    reset();
}

void SpectralEngine::reset() {
    for (auto& r : inRing_) std::fill(r.begin(), r.end(), 0.0);
    for (auto& r : accRing_) std::fill(r.begin(), r.end(), 0.0);
    std::fill(rRing_.begin(), rRing_.end(), 1.0);
    std::fill(qRing_.begin(), qRing_.end(), 0.0);
    std::fill(phiRing_.begin(), phiRing_.end(), 0.0);
    std::fill(recRing_.begin(), recRing_.end(), uint8_t(1));
    std::fill(wetRing_.begin(), wetRing_.end(), uint8_t(0));
    inCount_ = 0;
    firstFrame_ = floorDiv(-half_, H_) + 1;
    nextAnalysis_ = firstFrame_;
    nextSynthesis_ = firstFrame_;
    phi_ = 0.0;
    unityRun_ = settleSamples_;
    eFast_ = eSlow_ = 0.0; lastOnset_ = INT64_MIN; onsetHead_ = onsetCount_ = 0;
    for (auto& t : tracks_) {
        t.inUse = t.alive = t.isBand = false; t.bandIndex = -1; t.knotCount = 0; t.knotHead = 0;
        t.d = 0.0; t.gainLog = 0.0; t.theta = 0.0; t.prevDelta = 0.0; t.thetaFrame = INT64_MIN;
        t.lastOwnedFrame = INT64_MIN; t.lastNonzero = INT64_MIN;
        t.lastMatchFrame = t.prevMatchFrame = INT64_MIN; t.fPrev = 0.0;
    }
    std::fill(bandTrack_.begin(), bandTrack_.end(), -1);
    for (auto& f : frames_) { f.silent = true; f.regions.clear(); }
    havePrev_ = false;
    haveEnv_ = false;
    stats_ = EngineStats{};
}

void SpectralEngine::ingest(const double* const* in, int nch, int i, double pSt, double q) {
    const int64_t n = inCount_;
    const int64_t s = n & Rmask_;
    for (int c = 0; c < channels_; ++c) {
        double v = (c < nch && in[c]) ? in[c][i] : 0.0;
        if (!std::isfinite(v)) v = 0.0;   // invalid input never reaches the analysis
        inRing_[c][s] = v;
    }
    {
        // pre-emphasised (first difference) energy: broadband attacks stand out
        // over sustained low notes whose raw power ripples at 2f
        double e = 0.0;
        for (int c = 0; c < channels_; ++c) { const double dlt = inRing_[c][s] - inRing_[c][(n - 1) & Rmask_]; e += dlt * dlt; }
        eFast_ += aFast_ * (e - eFast_);
        const double prevSlow = eSlow_;
        eSlow_ += aSlow_ * (e - eSlow_);
        static const double kLn10 = std::log(10.0);
        if (cfg_.transientReanchor != 0 && eFast_ > std::exp(kLn10 * cfg_.onsetFloorDbFS / 10.0) &&
            eFast_ > prevSlow * std::exp(kLn10 * cfg_.onsetRiseDb / 10.0) &&
            (lastOnset_ == INT64_MIN || n - lastOnset_ > int64_t(cfg_.onsetRefractorySec * F_))) {
            lastOnset_ = n;
            ++stats_.onsets;
            onsets_[(onsetHead_ + onsetCount_) % onsets_.size()] = n;
            if (onsetCount_ < onsets_.size()) ++onsetCount_; else onsetHead_ = (onsetHead_ + 1) % onsets_.size();
        }
    }
    if (!std::isfinite(pSt)) pSt = 0.0;
    pSt = std::clamp(pSt, -kPitchRangeSt, kPitchRangeSt);
    const double r = std::exp2(pSt / 12.0);
    if (!std::isfinite(q)) q = 0.0;
    rRing_[s] = r;
    qRing_[s] = std::clamp(q, 0.0, 1.0);
    unityRun_ = (r == 1.0) ? unityRun_ + 1 : 0;
    const bool rec = cfg_.phaseRecovery && unityRun_ >= settleSamples_;
    if (rec) phi_ = 0.0;
    phiRing_[s] = phi_;
    recRing_[s] = rec ? 1 : 0;
    phi_ += (r - 1.0) / F_;
}

void SpectralEngine::process(const double* const* in, double* const* out, int numChannels, int numSamples,
                             const double* pitchSt, const double* timbre) {
    numChannelsActive_ = std::min(numChannels, channels_);
    for (int i = 0; i < numSamples; ++i) {
        ingest(in, numChannels, i, pitchSt ? pitchSt[i] : 0.0, timbre ? timbre[i] : 0.0);
        ++inCount_;
        while (nextAnalysis_ * H_ + half_ <= inCount_) {
            analyze(nextAnalysis_);
            ++nextAnalysis_;
            while (nextSynthesis_ <= nextAnalysis_ - 1 - A_) {
                synthesize(nextSynthesis_);
                ++nextSynthesis_;
            }
        }
        const int64_t o = inCount_ - 1 - latency_;
        for (int c = 0; c < numChannels; ++c) {
            if (!out[c]) continue;
            if (c >= channels_ || o < 0) { out[c][i] = 0.0; continue; }
            const int64_t s = o & Rmask_;
            out[c][i] = wetRing_[s] ? accRing_[c][s] / norm_ : inRing_[c][s];
        }
        if (o >= 0) {
            const int64_t s = o & Rmask_;
            for (int c = 0; c < channels_; ++c) accRing_[c][s] = 0.0;
            wetRing_[s] = 0;
        }
    }
}

int SpectralEngine::bandIndexForHz(double hz) const {
    if (hz <= cfg_.bandLowHz) return 0;
    const int b = int(std::floor(std::log2(hz / cfg_.bandLowHz) * cfg_.bandsPerOctave));
    return std::clamp(b, 0, int(bandTrack_.size()) - 1);
}

int SpectralEngine::allocTrack() {
    for (size_t i = 0; i < tracks_.size(); ++i)
        if (!tracks_[i].inUse) return int(i);
    return -1;
}

void SpectralEngine::pushKnot(Track& t, int64_t n, double f) {
    const int idx = (t.knotHead + t.knotCount) % kKnotCap;
    t.knots[idx] = Knot{n, f};
    if (t.knotCount < kKnotCap) ++t.knotCount;
    else t.knotHead = (t.knotHead + 1) % kKnotCap;
}

double SpectralEngine::trackFreqAt(Track& t, int64_t n) const {
    if (t.knotCount == 0) return t.fLast;
    // knots are in increasing n
    const Knot* prev = nullptr;
    for (int i = 0; i < t.knotCount; ++i) {
        const Knot& k = t.knots[(t.knotHead + i) % kKnotCap];
        if (k.n <= n) prev = &k;
        else {
            if (!prev) return k.f;
            const double a = double(n - prev->n) / double(k.n - prev->n);
            return prev->f + (k.f - prev->f) * a;
        }
    }
    return prev->f;
}

double SpectralEngine::hiTaper(double hz) const {
    const double nyq = 0.5 * F_;
    const double s = cfg_.hiTaperStart * nyq, e = cfg_.hiTaperEnd * nyq;
    if (hz <= s) return 1.0;
    if (hz >= e) return 0.0;
    const double x = (hz - s) / (e - s);
    return 0.5 * (1.0 + std::cos(std::numbers::pi_v<double> * x));
}
double SpectralEngine::loTaper(double hz) const {
    if (hz <= 0.0) return 0.0;
    if (hz >= cfg_.loTaperHz) return 1.0;
    const double x = hz / cfg_.loTaperHz;
    return 0.5 * (1.0 - std::cos(std::numbers::pi_v<double> * x));
}

void SpectralEngine::initNewborn(Track& t, int64_t m, int64_t start, int bin, double f) {
    t.genNext = start;
    t.lastNonzero = INT64_MIN;
    t.gainLog = 0.0;
    t.prevDelta = 0.0; t.thetaFrame = INT64_MIN;
    t.lastMatchFrame = m; t.prevMatchFrame = INT64_MIN; t.fPrev = f;
    const bool rec = recRing_[start & Rmask_] != 0;
    double d = 0.0;
    bool inherited = false;
    if (cfg_.newbornInherit && havePrev_ && bin >= 0) {
        const size_t ps = size_t((((m - 1) % int64_t(frames_.size())) + int64_t(frames_.size())) % int64_t(frames_.size()));
        const int pred = frames_[ps].index == m - 1 ? frameOwners_[ps][bin] : -1;
        if (pred >= 0 && tracks_[pred].inUse && tracks_[pred].genNext > start && &tracks_[pred] != &t) {
            const Track& p = tracks_[pred];
            d = p.dRing[start & Pmask_];
            t.gainLog = p.gainLog;
            t.theta = p.theta;
            if (cfg_.kernel == Kernel::FrameConstant) { t.thetaFrame = p.thetaFrame; t.prevDelta = p.prevDelta; }
            inherited = true;
        }
    }
    if (!inherited) {
        d = (cfg_.newbornCoherentPhase && !rec) ? std::remainder(kTau * f * phiRing_[start & Rmask_], kTau) : 0.0;
        t.theta = d;
    }
    t.d = d;
    t.anchorAt = INT64_MIN;
    if (cfg_.transientReanchor == 2) {
        // newborn whose grain contains an input onset: zero phase at the onset
        for (size_t i = 0; i < onsetCount_; ++i) {
            const int64_t o = onsets_[(onsetHead_ + i) % onsets_.size()];
            if (o >= start && o < start + N_) { t.anchorAt = o; break; }
        }
    }
}

void SpectralEngine::analyze(int64_t m) {
    Frame& fr = frames_[size_t(((m % int64_t(frames_.size())) + int64_t(frames_.size())) % int64_t(frames_.size()))];
    std::vector<int>& own = frameOwners_[size_t(((m % int64_t(frames_.size())) + int64_t(frames_.size())) % int64_t(frames_.size()))];
    fr.index = m;
    fr.regions.clear();
    fr.pkX.clear(); fr.pkW.clear();
    const int64_t c = m * H_;
    const int64_t start = c - half_;
    const double binHz = F_ / N_;

    std::fill(power_.begin(), power_.end(), 0.0);
    // Identical channels (a mono source on a stereo track) are analysed and
    // synthesized once, which also keeps their outputs bit-identical.
    fr.dualMono = channels_ > 1 && cfg_.sharedSynthesis;
    for (int ch = 1; ch < channels_ && fr.dualMono; ++ch)
        for (int j = 0; j < N_; ++j) { const int64_t q = (start + j) & Rmask_; if (inRing_[ch][q] != inRing_[0][q]) { fr.dualMono = false; break; } }
    const int nAna = fr.dualMono ? 1 : channels_;
    // two real channels per complex transform: y = a + i b,
    // A[k] = (Y[k] + conj(Y[N-k]))/2, B[k] = (Y[k] - conj(Y[N-k]))/(2i)
    for (int ch = 0; ch < nAna; ch += 2) {
        const bool two = ch + 1 < nAna;
        const auto& ra = inRing_[ch];
        if (two) {
            const auto& rb = inRing_[ch + 1];
            for (int j = 0; j < N_; ++j) { const int64_t q = (start + j) & Rmask_; work_[j] = cd(ra[q] * win_[j], rb[q] * win_[j]); }
        } else {
            for (int j = 0; j < N_; ++j) work_[j] = cd(ra[(start + j) & Rmask_] * win_[j], 0.0);
        }
        fft_.forward(work_.data());
        ++stats_.forwardFFTs;
        for (int k = 0; k <= half_; ++k) {
            if (two) {
                const cd y = work_[k], yc = std::conj(work_[(N_ - k) & (N_ - 1)]);
                const cd A = 0.5 * (y + yc);
                const cd D = 0.5 * (y - yc);
                const cd B(D.imag(), -D.real());   // D / i
                fr.spec[ch][k] = A; fr.spec[ch + 1][k] = B;
                power_[k] += std::norm(A) + std::norm(B);
            } else {
                fr.spec[ch][k] = work_[k];
                power_[k] += std::norm(work_[k]);
            }
        }
    }
    if (fr.dualMono) {
        for (int ch = 1; ch < channels_; ++ch) fr.spec[ch] = fr.spec[0];
        for (int k = 0; k <= half_; ++k) power_[k] *= channels_;
    }
    ++stats_.framesAnalyzed;

    const double pref = (N_ / std::numbers::pi_v<double>) * (N_ / std::numbers::pi_v<double>);
    auto toDb = [&](double p) { return 10.0 * std::log10(std::max(p, 1e-300) / pref); };
    double pmax = 0.0;
    for (int k = 1; k < half_; ++k) pmax = std::max(pmax, power_[k]);
    fr.silent = toDb(pmax) < cfg_.silenceDbFS;

    std::fill(own.begin(), own.end(), -1);

    if (cfg_.debugSingleRegionHz > 0.0) {
        // Oracle fixture: one persistent region owned by a known-frequency track.
        int tid = bandTrack_[0];
        if (tid < 0) {
            tid = allocTrack();
            Track& t = tracks_[tid];
            t.inUse = t.alive = t.isBand = true; t.bandIndex = 0; t.fLast = cfg_.debugSingleRegionHz;
            t.knotCount = 0; t.knotHead = 0; pushKnot(t, start, t.fLast);
            t.genNext = start; t.d = 0.0; t.lastNonzero = INT64_MIN; t.thetaFrame = INT64_MIN;
            bandTrack_[0] = tid;
        }
        fr.silent = false;
        for (int k = 0; k <= half_; ++k) own[k] = tid;
        fr.regions.push_back(Region{tid, 0, half_, cfg_.debugSingleRegionHz, 0.0, 0.0, 0.0});
        tracks_[tid].lastOwnedFrame = m;
        for (int ch = 0; ch < channels_; ++ch) prevSpec_[ch] = fr.spec[ch];
        havePrev_ = true;
        return;
    }

    if (fr.silent) {
        for (auto& t : tracks_) {
            if (t.inUse && t.alive && !t.isBand && ++t.dormant > cfg_.dormantFrames) t.alive = false;
        }
        for (int ch = 0; ch < channels_; ++ch) prevSpec_[ch] = fr.spec[ch];
        havePrev_ = true;
        return;
    }

    // ---- peak picking on channel power sum --------------------------------
    peaks_.clear();
    const double relFloor = pmax * std::pow(10.0, cfg_.peakRelDb / 10.0);
    const double absFloor = pref * std::pow(10.0, cfg_.peakAbsDbFS / 10.0);
    const double floorP = std::max(relFloor, absFloor);
    for (int k = 1; k < half_; ++k) {
        const double p = power_[k];
        if (p > power_[k - 1] && p >= power_[k + 1] && p > floorP) {
            const double A = std::log(std::max(power_[k - 1], 1e-300));
            const double B = std::log(p);
            const double C = std::log(std::max(power_[k + 1], 1e-300));
            const double den = A - 2.0 * B + C;
            double delta = 0.0;
            if (den < -1e-12) delta = std::clamp(0.5 * (A - C) / den, -0.5, 0.5);
            const double lp = B - 0.25 * (A - C) * delta;
            Peak pk;
            pk.k = k; pk.bin = k + delta; pk.hz = pk.bin * binHz;
            pk.db = toDb(std::exp(lp)); pk.mag = std::exp(0.5 * lp); pk.track = -1;
            peaks_.push_back(pk);
        }
    }
    if (int(peaks_.size()) > cfg_.maxPeaks) {
        std::nth_element(peaks_.begin(), peaks_.begin() + cfg_.maxPeaks, peaks_.end(),
                         [](const Peak& a, const Peak& b) { return a.db > b.db; });
        peaks_.resize(cfg_.maxPeaks);
    }
    std::sort(peaks_.begin(), peaks_.end(), [](const Peak& a, const Peak& b) { return a.k < b.k; });
    stats_.peaksTotal += peaks_.size();

    // ---- instantaneous frequency (phase vocoder on the channel resultant) --
    for (auto& pk : peaks_) {
        if (!havePrev_) continue;
        cd R(0.0, 0.0);
        double pprev = 0.0;
        for (int ch = 0; ch < channels_; ++ch) {
            R += fr.spec[ch][pk.k] * std::conj(prevSpec_[ch][pk.k]);
            pprev += std::norm(prevSpec_[ch][pk.k]);
        }
        const double rel = std::abs(R) / std::sqrt(std::max(power_[pk.k] * pprev, 1e-300));
        if (rel < 0.5) continue;  // unreliable resultant (e.g. anti-correlated channels changing)
        const double expected = kTau * pk.k * H_ / N_;
        const double dev = std::remainder(std::arg(R) - expected, kTau);
        const double fpv = (F_ / kTau) * (kTau * pk.k / N_ + dev / H_);
        if (std::abs(fpv - pk.hz) <= binHz) pk.hz = fpv;
    }

    // ---- tracking: gated nearest neighbour, globally sorted costs ---------
    pairs_.clear();
    for (size_t pi = 0; pi < peaks_.size(); ++pi) {
        const Peak& pk = peaks_[pi];
        for (size_t ti = 0; ti < tracks_.size(); ++ti) {
            const Track& t = tracks_[ti];
            if (!t.inUse || !t.alive || t.isBand) continue;
            double fpred = t.fLast;
            if (cfg_.slopePrediction && t.prevMatchFrame != INT64_MIN && t.lastMatchFrame == m - 1 && t.prevMatchFrame == m - 2 && t.fPrev > 0.0)
                fpred = t.fLast * std::clamp(t.fLast / t.fPrev, 0.8, 1.25);
            const double c1 = 1200.0 * std::log2(pk.hz / t.fLast), c2 = 1200.0 * std::log2(pk.hz / fpred);
            const double cents = std::abs(c2) < std::abs(c1) ? c2 : c1;
            const double gate = std::max(cfg_.trackGateCents, 1200.0 * std::log2(1.0 + 1.5 * binHz / t.fLast));
            if (std::abs(cents) > gate) continue;
            const double cost = std::abs(cents) / cfg_.trackSfCents + std::abs(pk.db - t.dbLast) / cfg_.trackSaDb;
            pairs_.emplace_back(cost, int(pi), int(ti));
        }
    }
    std::sort(pairs_.begin(), pairs_.end());
    std::vector<uint8_t>& tUsed = tUsedScratch_;
    tUsed.assign(tracks_.size(), 0);
    for (auto& [cost, pi, ti] : pairs_) {
        if (peaks_[pi].track >= 0 || tUsed[ti]) continue;
        peaks_[pi].track = ti; tUsed[ti] = 1;
    }
    for (size_t ti = 0; ti < tracks_.size(); ++ti) {
        Track& t = tracks_[ti];
        if (!t.inUse || t.isBand || !t.alive) continue;
        if (tUsed[ti]) t.dormant = 0;
        else if (++t.dormant > cfg_.dormantFrames) t.alive = false;
    }
    for (auto& pk : peaks_) {
        if (pk.track >= 0) {
            Track& t = tracks_[pk.track];
            t.fPrev = t.fLast; t.prevMatchFrame = t.lastMatchFrame; t.lastMatchFrame = m;
            t.fLast = pk.hz; t.dbLast = pk.db;
            pushKnot(t, c, pk.hz);
            continue;
        }
        const int tid = allocTrack();
        if (tid < 0) continue;  // bins fall to the band map
        Track& t = tracks_[tid];
        t.inUse = t.alive = true; t.isBand = false; t.bandIndex = -1;
        t.fLast = pk.hz; t.dbLast = pk.db; t.dormant = 0;
        t.knotCount = 0; t.knotHead = 0; pushKnot(t, c, pk.hz);
        initNewborn(t, m, start, pk.k, pk.hz);
        pk.track = tid;
        ++stats_.birthsTotal;
    }

    // ---- region partition --------------------------------------------------
    int prevHi = 0;
    for (size_t i = 0; i < peaks_.size(); ++i) {
        const Peak& pk = peaks_[i];
        if (pk.track < 0) continue;
        int lo = prevHi + 1, hi = half_ - 1;
        // boundary to the next owned peak at the energy minimum between them
        for (size_t j = i + 1; j < peaks_.size(); ++j) {
            if (peaks_[j].track < 0) continue;
            int bmin = pk.k + 1;
            for (int k = pk.k + 1; k < peaks_[j].k; ++k) if (power_[k] < power_[bmin]) bmin = k;
            hi = std::min(bmin, peaks_[j].k - 1);
            break;
        }
        prevHi = hi;
        const int hw = std::max(cfg_.regionMinHalfBins,
                                int(std::ceil(pk.hz * (std::exp2(cfg_.regionMaxSemitones / 12.0) - 1.0) / binHz)));
        lo = std::max(lo, pk.k - hw);
        hi = std::min(hi, pk.k + hw);
        for (int k = lo; k <= hi; ++k) own[k] = pk.track;
        Region rg{pk.track, lo, hi, pk.hz, 0.0, 0.0, 0.0};
        fr.regions.push_back(rg);
        tracks_[pk.track].lastOwnedFrame = m;
    }
    // residual bins -> persistent coarse bands
    for (int k = 1; k < half_; ++k) {
        if (own[k] >= 0) continue;
        const int b = bandIndexForHz(k * binHz);
        int tid = bandTrack_[b];
        if (tid < 0) {
            tid = allocTrack();
            if (tid < 0) continue;
            Track& t = tracks_[tid];
            const double fc = cfg_.bandLowHz * std::exp2((b + 0.5) / cfg_.bandsPerOctave);
            t.inUse = t.alive = t.isBand = true; t.bandIndex = b; t.fLast = fc; t.dbLast = -200.0;
            t.knotCount = 0; t.knotHead = 0; pushKnot(t, start, fc);
            initNewborn(t, m, start, k, fc);
            bandTrack_[b] = tid;
        }
        own[k] = tid;
        if (fr.regions.empty() || fr.regions.back().track != tid || !tracks_[tid].isBand)
            fr.regions.push_back(Region{tid, k, k, tracks_[tid].fLast, 0.0, 0.0, 0.0});
        else fr.regions.back().k1 = k;
        tracks_[tid].lastOwnedFrame = m;
    }
    // DC and Nyquist follow the adjacent region: leakage there belongs to the
    // neighbouring component (they enter the analytic grain once, not doubled).
    if (own[1] >= 0) { own[0] = own[1]; fr.regions.push_back(Region{own[0], 0, 0, tracks_[own[0]].fLast, 0.0, 0.0, 0.0}); }
    if (own[half_ - 1] >= 0) { own[half_] = own[half_ - 1]; fr.regions.push_back(Region{own[half_], half_, half_, tracks_[own[half_]].fLast, 0.0, 0.0, 0.0}); }
    // Merge band regions of the same track (a band may be split by peak regions).
    {
        auto& rs = fr.regions;
        std::sort(rs.begin(), rs.end(), [](const Region& a, const Region& b) { return a.track < b.track || (a.track == b.track && a.k0 < b.k0); });
        size_t w = 0;
        for (size_t i = 0; i < rs.size(); ++i) {
            if (w > 0 && rs[w - 1].track == rs[i].track) { rs[w - 1].k0 = std::min(rs[w - 1].k0, rs[i].k0); rs[w - 1].k1 = std::max(rs[w - 1].k1, rs[i].k1); }
            else rs[w++] = rs[i];
        }
        rs.resize(w);
    }

    fitEnvelope(fr, peaks_);

    for (int ch = 0; ch < channels_; ++ch) prevSpec_[ch] = fr.spec[ch];
    havePrev_ = true;
    int act = 0;
    for (auto& t : tracks_) act += t.inUse ? 1 : 0;
    stats_.activeTracks = act;
}

// Weighted, regularised fit of a broad log-amplitude envelope (§5).
void SpectralEngine::fitEnvelope(Frame& fr, const std::vector<Peak>& peaks) {
    const size_t K = envGridX_.size();
    if (peaks.empty()) { fr.envH = lastEnv_; return; }
    double maxDb = -1e9;
    for (auto& p : peaks) maxDb = std::max(maxDb, p.db);
    double wsum = 0.0;
    fr.pkX.clear(); fr.pkW.clear();
    for (auto& p : peaks) {
        const double w = std::clamp((p.db - (maxDb - 60.0)) / 60.0, 0.0, 1.0);
        fr.pkX.push_back(std::log2(p.hz / 440.0));
        fr.pkW.push_back(w);
        wsum += w;
    }
    if (wsum <= 0.0) { fr.envH = lastEnv_; return; }
    for (auto& w : fr.pkW) w /= wsum;

    std::fill(mat_.begin(), mat_.end(), 0.0);
    std::fill(rhs_.begin(), rhs_.end(), 0.0);
    const double x0 = envGridX_.front();
    const double dx = 1.0 / cfg_.timbreKnotsPerOctave;
    double meanA = 0.0;
    for (size_t i = 0; i < peaks.size(); ++i) {
        const double x = std::clamp(fr.pkX[i], x0, envGridX_.back());
        const double a = std::log(std::max(peaks[i].mag, 1e-30));
        meanA += fr.pkW[i] * a;
        double pos = (x - x0) / dx;
        size_t j = std::min(size_t(pos), K - 2);
        const double t = pos - double(j);
        const double w = fr.pkW[i];
        mat_[j * K + j] += w * (1 - t) * (1 - t);
        mat_[j * K + j + 1] += w * (1 - t) * t;
        mat_[(j + 1) * K + j] += w * (1 - t) * t;
        mat_[(j + 1) * K + j + 1] += w * t * t;
        rhs_[j] += w * (1 - t) * a;
        rhs_[j + 1] += w * t * a;
    }
    const double lam = cfg_.timbreLambda;
    for (size_t j = 1; j + 1 < K; ++j) {
        const size_t idx[3] = {j - 1, j, j + 1};
        const double coef[3] = {1.0, -2.0, 1.0};
        for (int a = 0; a < 3; ++a)
            for (int b = 0; b < 3; ++b) mat_[idx[a] * K + idx[b]] += lam * coef[a] * coef[b];
    }
    const double eps = cfg_.timbreEps;
    for (size_t j = 0; j < K; ++j) {
        mat_[j * K + j] += eps;
        rhs_[j] += eps * (haveEnv_ ? lastEnv_[j] : meanA);
    }
    // Cholesky solve (small SPD system).
    for (size_t j = 0; j < K; ++j) {
        double s = mat_[j * K + j];
        for (size_t k = 0; k < j; ++k) s -= mat_[j * K + k] * mat_[j * K + k];
        const double d = std::sqrt(std::max(s, 1e-300));
        mat_[j * K + j] = d;
        for (size_t i = j + 1; i < K; ++i) {
            double v = mat_[i * K + j];
            for (size_t k = 0; k < j; ++k) v -= mat_[i * K + k] * mat_[j * K + k];
            mat_[i * K + j] = v / d;
        }
    }
    for (size_t i = 0; i < K; ++i) {
        double v = rhs_[i];
        for (size_t k = 0; k < i; ++k) v -= mat_[i * K + k] * rhs_[k];
        rhs_[i] = v / mat_[i * K + i];
    }
    for (size_t ii = K; ii-- > 0;) {
        double v = rhs_[ii];
        for (size_t k = ii + 1; k < K; ++k) v -= mat_[k * K + ii] * rhs_[k];
        rhs_[ii] = v / mat_[ii * K + ii];
    }
    fr.envH = rhs_;
    lastEnv_ = rhs_;
    haveEnv_ = true;
}

double SpectralEngine::envAt(const Frame& fr, double hz) const {
    const size_t K = envGridX_.size();
    const double x0 = envGridX_.front();
    const double dx = 1.0 / cfg_.timbreKnotsPerOctave;
    const double x = std::clamp(std::log2(std::max(hz, 1e-3) / 440.0), x0, envGridX_.back());
    const double pos = (x - x0) / dx;
    const size_t j = std::min(size_t(pos), K - 2);
    const double t = pos - double(j);
    return fr.envH[j] * (1 - t) + fr.envH[j + 1] * t;
}

double SpectralEngine::confidenceAt(const Frame& fr, double hz) const {
    if (hz <= 0.0) return 0.0;
    const double x = std::log2(hz / 440.0);
    double W = 0.0;
    for (size_t i = 0; i < fr.pkX.size(); ++i) W += fr.pkW[i] * std::max(0.0, 1.0 - std::abs(x - fr.pkX[i]) / cfg_.timbreKernelOct);
    return W;
}

void SpectralEngine::generatePhase(Track& t, int /*tid*/, int64_t upTo) {
    const double invF = 1.0 / F_;
    // next onset at or after genNext
    int64_t nextOnset = INT64_MAX;
    size_t oi = 0;
    auto seekOnset = [&](int64_t from) {
        nextOnset = INT64_MAX;
        for (; oi < onsetCount_; ++oi) {
            const int64_t o = onsets_[(onsetHead_ + oi) % onsets_.size()];
            if (o >= from) { nextOnset = o; return; }
        }
    };
    if (cfg_.transientReanchor == 1) seekOnset(t.genNext);
    else if (cfg_.transientReanchor == 2 && t.anchorAt >= t.genNext) nextOnset = t.anchorAt;
    // trackFreqAt(t, n) evaluated per knot segment: f(n) = f0 + slope*(n - n0)
    // (same interpolation as trackFreqAt, rounding aside), and the loop is
    // split at knots and onsets so its body has no searches or divisions.
    int nextKnot = 0;   // first knot with k.n > n
    auto knotAt = [&](int i) -> const Knot& { return t.knots[(t.knotHead + i) % kKnotCap]; };
    const double kInc = kTau * invF;
    const bool band = t.isBand;
    int64_t n = t.genNext;
    while (n < upTo) {
        if (n == nextOnset) { t.d = 0.0; if (cfg_.transientReanchor == 1) { ++oi; seekOnset(n + 1); } else { nextOnset = INT64_MAX; t.anchorAt = INT64_MIN; } }
        // frequency segment containing n
        double f0, slope = 0.0; int64_t n0 = n, segEnd = upTo;
        if (t.knotCount == 0) f0 = t.fLast;
        else {
            while (nextKnot < t.knotCount && knotAt(nextKnot).n <= n) ++nextKnot;
            if (nextKnot == 0) { f0 = knotAt(0).f; segEnd = std::min(segEnd, knotAt(0).n); }
            else if (nextKnot == t.knotCount) f0 = knotAt(nextKnot - 1).f;
            else {
                const Knot& p = knotAt(nextKnot - 1); const Knot& k = knotAt(nextKnot);
                f0 = p.f; n0 = p.n; slope = (k.f - p.f) / double(k.n - p.n);
                segEnd = std::min(segEnd, k.n);
            }
        }
        if (nextOnset > n && nextOnset < segEnd) segEnd = nextOnset;
        double d = t.d;
        int64_t lastNz = t.lastNonzero;
        for (; n < segEnd; ++n) {
            const int64_t s = n & Rmask_;
            if (d != 0.0) lastNz = n;
            t.dRing[n & Pmask_] = d;
            const double r = rRing_[s];
            if (r != 1.0) {
                d += kInc * (r - 1.0) * (f0 + slope * double(n - n0));
                if (std::abs(d) > 1e4) d = std::remainder(d, kTau);
            } else if (recRing_[s] && d != 0.0) {
                double w = std::remainder(d, kTau);
                const double st = kInc * std::max((f0 + slope * double(n - n0)) * recoveryEps_, band ? 2.0 : 0.0);
                if (std::abs(w) <= st) w = 0.0;
                else w -= (w > 0 ? st : -st);
                d = w;
            }
        }
        t.d = d; t.lastNonzero = lastNz;
    }
    if (t.genNext < upTo) t.genNext = upTo;
}

std::vector<int64_t> SpectralEngine::recentOnsets() const {
    std::vector<int64_t> v;
    for (size_t i = 0; i < onsetCount_; ++i) v.push_back(onsets_[(onsetHead_ + i) % onsets_.size()]);
    return v;
}

void SpectralEngine::freeRetiredTracks(int64_t m) {
    for (auto& t : tracks_) {
        if (t.inUse && !t.isBand && !t.alive && t.lastOwnedFrame <= m) {
            t.inUse = false;
        }
    }
}

void SpectralEngine::synthesize(int64_t m) {
    const size_t slot = size_t(((m % int64_t(frames_.size())) + int64_t(frames_.size())) % int64_t(frames_.size()));
    Frame& fr = frames_[slot];
    const std::vector<int>& own = frameOwners_[slot];
    const int64_t c = m * H_;
    const int64_t start = c - half_;
    const int64_t end = c + half_;
    const double binHz = F_ / N_;
    ++stats_.framesSynthesized;

    // Generate each track's phase once per absolute sample, up to this grain's end.
    for (size_t ti = 0; ti < tracks_.size(); ++ti) {
        Track& t = tracks_[ti];
        if (!t.inUse) continue;
        generatePhase(t, int(ti), end);
    }

    double rMin = 1e300, rMax = -1e300;
    bool allUnity = true;
    for (int64_t n = start; n < end; ++n) {
        const double r = rRing_[n & Rmask_];
        rMin = std::min(rMin, r); rMax = std::max(rMax, r);
        if (r != 1.0) allUnity = false;
    }
    const double rc = rRing_[c & Rmask_];
    const double q = qRing_[c & Rmask_];
    const bool frameConst = cfg_.kernel == Kernel::FrameConstant;
    const double gLn = cfg_.timbreMaxDb * std::log(10.0) / 20.0;
    const double maxStep = cfg_.timbreSlewDbPerSec * H_ / F_ * std::log(10.0) / 20.0;

    bool identity = fr.silent;
    if (!fr.silent) {
        identity = allUnity;
        for (auto& rg : fr.regions) {
            Track& t = tracks_[rg.track];
            const double f = trackFreqAt(t, c);
            rg.hz = f;
            // timbre gain target (§5)
            double target = 0.0;
            if (q > 0.0 && rc != 1.0) {
                const double cs = confidenceAt(fr, f) / cfg_.timbreWref;
                const double cdst = confidenceAt(fr, rc * f) / cfg_.timbreWref;
                const double conf = std::min({1.0, cs, cdst});
                const double dB = std::clamp(envAt(fr, rc * f) - envAt(fr, f), -gLn, gLn);
                target = q * conf * dB;
            }
            if (t.gainLog != target) {
                const double dlt = std::clamp(target - t.gainLog, -maxStep, maxStep);
                t.gainLog = (std::abs(target - (t.gainLog + dlt)) < 1e-12) ? target : t.gainLog + dlt;
            }
            rg.gainLog = t.gainLog;
            if (frameConst) {
                const double delta = (rc - 1.0) * f;
                if (t.thetaFrame != INT64_MIN)
                    t.theta += kTau * 0.5 * (t.prevDelta + delta) * double(m - t.thetaFrame) * H_ / F_;
                if (recRing_[c & Rmask_] && delta == 0.0 && t.theta != 0.0) {
                    double th = std::remainder(t.theta, kTau);
                    const double st = kTau * f * recoveryEps_ * H_ / F_;
                    th = std::abs(th) <= st ? 0.0 : th - (th > 0 ? st : -st);
                    t.theta = th;
                }
                if (std::abs(t.theta) > 1e4) t.theta = std::remainder(t.theta, kTau);
                t.thetaFrame = m; t.prevDelta = delta;
                rg.theta = t.theta; rg.delta = delta;
                if (t.theta != 0.0 || delta != 0.0) identity = false;
            } else {
                if (t.lastNonzero >= start) identity = false;
            }
            if (rg.gainLog != 0.0) identity = false;
        }
    }

    const int nch = channels_;
    if (identity) {
        ++stats_.identityFrames;
        for (int ch = 0; ch < nch; ++ch) {
            auto& acc = accRing_[ch];
            const auto& in = inRing_[ch];
            for (int i = 0; i < N_; ++i) {
                const int64_t n = start + i;
                if (n < 0) continue;
                const int64_t s = n & Rmask_;
                acc[s] += in[s] * win_[i] * win_[i];
            }
        }
        freeRetiredTracks(m);
        return;
    }

    for (int64_t n = std::max<int64_t>(start, 0); n < end; ++n) wetRing_[n & Rmask_] = 1;
    const double invN = 1.0 / N_;
    if (nBases_ > 0 && !frameConst) {
        synthesizeShared(m, fr, own, allUnity, rMin, rMax);
        freeRetiredTracks(m);
        return;
    }

    for (int ch = 0; ch < nch; ++ch) {
        auto& acc = accRing_[ch];
        const auto& X = fr.spec[ch];
        // Identity group: DC, Nyquist and every region whose translation is
        // exactly zero over the grain with unit gain.
        std::fill(grain_.begin(), grain_.end(), cd());
        if (own[0] < 0) grain_[0] = X[0];
        if (own[half_] < 0) grain_[half_] = X[half_];
        for (auto& rg : fr.regions) {
            const Track& t = tracks_[rg.track];
            const bool regIdentity = allUnity && rg.gainLog == 0.0 &&
                (frameConst ? (rg.theta == 0.0 && rg.delta == 0.0) : (t.lastNonzero < start));
            if (!regIdentity) continue;
            for (int k = rg.k0; k <= rg.k1; ++k) if (own[k] == rg.track) grain_[k] = (k == 0 || k == half_ ? 1.0 : 2.0) * X[k];
        }
        {
            fft_.inverse(grain_.data());
            ++stats_.inverseFFTs;
            for (int i = 0; i < N_; ++i) {
                const int64_t n = start + i;
                if (n < 0) continue;
                acc[n & Rmask_] += grain_[i].real() * invN * win_[i];
            }
        }
        for (auto& rg : fr.regions) {
            const Track& t = tracks_[rg.track];
            const bool regIdentity = allUnity && rg.gainLog == 0.0 &&
                (frameConst ? (rg.theta == 0.0 && rg.delta == 0.0) : (t.lastNonzero < start));
            if (regIdentity) continue;
            ++stats_.regionsSynthesized;
            const double f = rg.hz;
            const double dMax = frameConst ? rg.delta : (rMax - 1.0) * f;
            const double dMin = frameConst ? rg.delta : (rMin - 1.0) * f;
            const double gain = std::exp(rg.gainLog);
            std::fill(grain_.begin(), grain_.end(), cd());
            bool any = false;
            for (int k = rg.k0; k <= rg.k1; ++k) {
                if (own[k] != rg.track) continue;
                const double hz = k * binHz;
                double wgt = gain;
                if (dMax > 0.0) { const double th = hiTaper(hz); wgt *= th > 1e-9 ? std::min(1.0, hiTaper(hz + dMax) / th) : 0.0; }
                if (dMin < 0.0) { const double tl = loTaper(hz); wgt *= tl > 1e-9 ? std::min(1.0, loTaper(hz + dMin) / tl) : 0.0; }
                if (wgt == 0.0) continue;
                grain_[k] = (k == 0 || k == half_ ? 1.0 : 2.0) * wgt * X[k];
                any = true;
            }
            if (!any) continue;
            fft_.inverse(grain_.data());
            ++stats_.inverseFFTs;
            if (frameConst) {
                const double w0 = kTau * rg.delta / F_;
                for (int i = 0; i < N_; ++i) {
                    const int64_t n = start + i;
                    if (n < 0) continue;
                    const double ph = rg.theta + w0 * double(n - c);
                    const double re = grain_[i].real() * std::cos(ph) - grain_[i].imag() * std::sin(ph);
                    acc[n & Rmask_] += re * invN * win_[i];
                }
            } else {
                // v1.1.0: the phasor is taken from the phase history of every
                // sample of the grain (v1.0.0 read a ring that was only
                // refreshed while the track owned a region, so a track that
                // regained a region could be synthesized with stale phases).
                for (int i = 0; i < N_; ++i) {
                    const int64_t n = start + i;
                    if (n < 0) continue;
                    const double dn = t.dRing[n & Pmask_];
                    const cd p = dn == 0.0 ? cd(1.0, 0.0) : cd(std::cos(dn), std::sin(dn));
                    const double re = grain_[i].real() * p.real() - grain_[i].imag() * p.imag();
                    acc[n & Rmask_] += re * invN * win_[i];
                }
            }
        }
    }
    freeRetiredTracks(m);
}

void SpectralEngine::buildHermiteBasis(Basis& B) {
    // Cubic Hermite spline with nodes on the hop grid of the grain (local
    // i = kH, k = 0..N/H).  Track frequencies are linear between knots placed
    // at analysis centres, i.e. on this grid, so for a smooth command the
    // phase residual is smooth inside every segment and C1 at the nodes,
    // which a C1 cubic spline represents.  Basis 2k = value at node k,
    // 2k+1 = slope (per sample) at node k; each is nonzero on two segments.
    const int K = N_ / H_;
    B.kind = SharedBasis::HopHermite;
    B.M = 2 * (K + 1);
    B.Tw.assign(B.M, std::vector<double>(N_, 0.0));
    B.supLo.assign(B.M, 0); B.supHi.assign(B.M, 0);
    auto basisAt = [&](int i, double* out) {
        std::fill(out, out + B.M, 0.0);
        const int k = std::min(i / H_, K - 1);
        const double t = double(i - k * H_) / H_;
        const double t2 = t * t, t3 = t2 * t;
        out[2 * k] = 2 * t3 - 3 * t2 + 1;
        out[2 * k + 1] = H_ * (t3 - 2 * t2 + t);
        out[2 * k + 2] = -2 * t3 + 3 * t2;
        out[2 * k + 3] = H_ * (t3 - t2);
    };
    std::vector<double> v(B.M);
    for (int i = 0; i < N_; ++i) {
        basisAt(i, v.data());
        for (int m = 0; m < B.M; ++m) B.Tw[m][i] = v[m] * win_[i] / N_;
    }
    for (int k = 0; k <= K; ++k) for (int q = 0; q < 2; ++q) {
        B.supLo[2 * k + q] = std::max(0, (k - 1) * H_);
        B.supHi[2 * k + q] = std::min(N_, (k + 1) * H_);
    }
    B.checkIdx.clear();
    for (int k = 0; k < K; ++k) for (int q = 1; q < 4; ++q) B.checkIdx.push_back(k * H_ + q * H_ / 4);
    B.checkT.assign(B.checkIdx.size() * size_t(B.M), 0.0);
    for (size_t q = 0; q < B.checkIdx.size(); ++q) basisAt(B.checkIdx[q], &B.checkT[q * size_t(B.M)]);
}

void SpectralEngine::buildChebyshevBasis(Basis& B, int M) {
    // Chebyshev series over the grain, interpolated at (rounded) Chebyshev
    // nodes; graceful where the command itself has a kink inside the grain.
    B.kind = SharedBasis::Chebyshev;
    B.M = M;
    const double hN = double(half_);
    auto xOf = [&](int i) { return (double(i) - hN) / hN; };
    auto cheb = [](double x, int Mm, double* T) {
        T[0] = 1.0; if (Mm > 1) T[1] = x;
        for (int m = 2; m < Mm; ++m) T[m] = 2.0 * x * T[m - 1] - T[m - 2];
    };
    B.nodeIdx.resize(M);
    for (int k = 0; k < M; ++k) {
        const double x = std::cos(std::numbers::pi_v<double> * (k + 0.5) / M);
        B.nodeIdx[k] = std::clamp(int(std::lround(hN + x * hN)), 0, N_ - 1);
    }
    std::sort(B.nodeIdx.begin(), B.nodeIdx.end());
    for (int k = 1; k < M; ++k) if (B.nodeIdx[k] <= B.nodeIdx[k - 1]) throw std::runtime_error("chebOrder too large for fftSize");
    // inverse of V[k][m] = T_m(x(node_k)) by Gauss-Jordan with partial pivoting
    std::vector<double> V(size_t(M) * M), I(size_t(M) * M, 0.0);
    for (int k = 0; k < M; ++k) { cheb(xOf(B.nodeIdx[k]), M, &V[size_t(k) * M]); I[size_t(k) * M + k] = 1.0; }
    for (int col = 0; col < M; ++col) {
        int piv = col;
        for (int r = col + 1; r < M; ++r) if (std::abs(V[size_t(r) * M + col]) > std::abs(V[size_t(piv) * M + col])) piv = r;
        for (int j = 0; j < M; ++j) { std::swap(V[size_t(col) * M + j], V[size_t(piv) * M + j]); std::swap(I[size_t(col) * M + j], I[size_t(piv) * M + j]); }
        const double d = V[size_t(col) * M + col];
        for (int j = 0; j < M; ++j) { V[size_t(col) * M + j] /= d; I[size_t(col) * M + j] /= d; }
        for (int r = 0; r < M; ++r) {
            if (r == col) continue;
            const double f = V[size_t(r) * M + col];
            if (f == 0.0) continue;
            for (int j = 0; j < M; ++j) { V[size_t(r) * M + j] -= f * V[size_t(col) * M + j]; I[size_t(r) * M + j] -= f * I[size_t(col) * M + j]; }
        }
    }
    B.nodeInv = I;
    B.checkIdx.clear();
    B.checkIdx.push_back(B.nodeIdx.front() / 2);
    for (int k = 1; k < M; ++k) B.checkIdx.push_back((B.nodeIdx[k - 1] + B.nodeIdx[k]) / 2);
    B.checkIdx.push_back((B.nodeIdx.back() + N_ - 1) / 2);
    B.checkT.assign(B.checkIdx.size() * size_t(M), 0.0);
    for (size_t q = 0; q < B.checkIdx.size(); ++q) cheb(xOf(B.checkIdx[q]), M, &B.checkT[q * size_t(M)]);
    B.Tw.assign(M, std::vector<double>(N_));
    std::vector<double> T(M);
    for (int i = 0; i < N_; ++i) {
        cheb(xOf(i), M, T.data());
        for (int m = 0; m < M; ++m) B.Tw[m][i] = T[m] * win_[i] / N_;
    }
    B.supLo.assign(M, 0); B.supHi.assign(M, N_);
}

// Shared synthesis (v1.1.0).  For a region j with translation phase d_j and
// analytic grain g_j = IFFT(G_j), the exact contribution is
//     Re(g_j(i) e^{i d_j(i)}) w(i) / N.
// Choose the integer bin s_j nearest the instantaneous translation at the grain
// centre.  Then e^{i d_j(i)} = e^{2 pi i s_j i/N} rho_j(i), and
// g_j(i) e^{2 pi i s_j i/N} = IFFT(G_j circularly shifted by s_j)(i) exactly.
// rho_j is smooth (fractional-bin remainder and bend curvature); with
// rho_j ~ sum_m c_jm T_m(x_i), the sum over regions becomes
//     sum_m T_m(x_i) IFFT( sum_j c_jm shift(G_j, s_j) )(i),
// i.e. one inverse transform per Chebyshev term instead of one per region.
// Because T_m and w are real only Re(IFFT(Z_m)) is needed, so two terms share
// one complex transform via Hermitian symmetrisation.
void SpectralEngine::synthesizeShared(int64_t m, Frame& fr, const std::vector<int>& own, bool allUnity,
                                      double rMin, double rMax) {
    (void)m;
    const int64_t c = fr.index * H_;
    const int64_t start = c - half_;
    const double binHz = F_ / N_;
    const int nch = fr.dualMono ? 1 : channels_;   // dual mono: channel 0 is computed and copied
    const int64_t mask = N_ - 1;
    const size_t nReg = fr.regions.size();
    auto addTo = [&](int ch, int64_t s, double v) {
        if (fr.dualMono) { for (int c2 = 0; c2 < channels_; ++c2) accRing_[c2][s] += v; }
        else accRing_[ch][s] += v;
    };
    const double invN = 1.0 / N_;

    auto regionWeight = [&](double dMax, double dMin, double gain, int k) {
        const double hz = k * binHz;
        double wgt = gain;
        if (dMax > 0.0) { const double th = hiTaper(hz); wgt *= th > 1e-9 ? std::min(1.0, hiTaper(hz + dMax) / th) : 0.0; }
        if (dMin < 0.0) { const double tl = loTaper(hz); wgt *= tl > 1e-9 ? std::min(1.0, loTaper(hz + dMin) / tl) : 0.0; }
        return wgt;
    };
    // Region amplitudes: the series error of a region is judged against the
    // whole grain (all channels), so a weak region may carry a larger relative
    // phase error than a strong one for the same absolute error.
    double eTot = 0.0;
    for (size_t r = 0; r < nReg; ++r) {
        const Region& rg = fr.regions[r];
        double e = 0.0;
        for (int ch = 0; ch < nch; ++ch)
            for (int k = rg.k0; k <= rg.k1; ++k) if (own[k] == rg.track) e += std::norm(fr.spec[ch][k]);
        regAmp_[r] = std::sqrt(e);
        eTot += e;
    }
    const double ampTot = std::sqrt(eTot);

    // ---- per-region plan (shared by all channels) ---------------------------
    // Integer translation and centre phase per region (basis independent).
    for (size_t r = 0; r < nReg; ++r) {
        const Region& rg = fr.regions[r];
        const Track& t = tracks_[rg.track];
        const bool regIdentity = allUnity && rg.gainLog == 0.0 && t.lastNonzero < start;
        if (regIdentity) { regMode_[r] = 0; continue; }
        regMode_[r] = 1;
        ++stats_.regionsSynthesized;
        const double dc0 = t.dRing[c & Pmask_];
        const double w0 = std::remainder(t.dRing[(c + 1) & Pmask_] - dc0, kTau);
        regS_[r] = int(std::lround(w0 * N_ / kTau));
        regDc0_[r] = dc0;
    }
    // Fit every region in one basis; returns the grain's amplitude-weighted
    // error of the regions that miss the tolerance (0 = all within).
    auto fitBasis = [&](int b) {
        const Basis& B = bases_[b];
        Plan& P = plan_[b];
        double missing = 0.0;
        for (size_t r = 0; r < nReg; ++r) {
            if (regMode_[r] == 0) continue;
            const Track& t = tracks_[fr.regions[r].track];
            const int s = regS_[r];
            const double dc0 = regDc0_[r];
            auto dAt = [&](int i) { return t.dRing[(start + i) & Pmask_]; };
            auto rhoAt = [&](int i) {
                const double dd = std::remainder(dAt(i) - dc0, kTau);
                const int64_t si = (int64_t(s) * int64_t(i)) & mask;
                const double ph = dd - kTau * double(si) / N_;
                return cd(std::cos(ph), std::sin(ph));
            };
            cd* cf = &P.coef[r * size_t(Mmax_)];
            int mj = B.M;
            const double relTol = cfg_.sharedTol * ampTot / std::max(regAmp_[r], 1e-300);
            if (B.kind == SharedBasis::HopHermite) {
                // node values and slopes of rho = e^{i psi}, psi' = d' - 2 pi s / N
                const double ws = kTau * s / N_;
                auto inc = [&](int i) { return std::remainder(dAt(i + 1) - dAt(i), kTau); };
                const int K = N_ / H_;
                for (int k = 0; k <= K; ++k) {
                    const int i = k * H_;
                    cd v; double slope;
                    if (k == K) {
                        const double dl = inc(N_ - 2);
                        const double ph = std::remainder(dAt(N_ - 1) - dc0, kTau) + dl;   // e^{-i ws N} = 1
                        v = cd(std::cos(ph), std::sin(ph));
                        slope = dl - ws;
                    } else {
                        v = rhoAt(i);
                        slope = (k == 0 ? inc(0) : 0.5 * (inc(i) + inc(i - 1))) - ws;
                    }
                    cf[2 * k] = v;
                    cf[2 * k + 1] = cd(-slope * v.imag(), slope * v.real());   // i * slope * v
                }
            } else {
                for (int k = 0; k < B.M; ++k) rhoN_[k] = rhoAt(B.nodeIdx[k]);
                for (int a = 0; a < B.M; ++a) {
                    cd v(0.0, 0.0);
                    const double* row = &B.nodeInv[size_t(a) * B.M];
                    for (int k = 0; k < B.M; ++k) v += row[k] * rhoN_[k];
                    cf[a] = v;
                }
                // drop trailing terms whose total magnitude is below the tolerance
                double tail = 0.0;
                while (mj > 1 && tail + std::abs(cf[mj - 1]) <= 0.5 * relTol) { tail += std::abs(cf[mj - 1]); --mj; }
            }
            // verify between the nodes, weighted by the synthesis window
            // (a Chebyshev series whose last three terms are negligible has
            // converged; the check is skipped for it)
            double err = 0.0;
            bool converged = false;
            if (B.kind == SharedBasis::Chebyshev && B.M >= 3)
                converged = std::abs(cf[B.M - 1]) + std::abs(cf[B.M - 2]) + std::abs(cf[B.M - 3]) < 0.01 * relTol;
            for (size_t q = 0; q < B.checkIdx.size() && !converged; ++q) {
                const int i = B.checkIdx[q];
                cd v(0.0, 0.0);
                const double* T = &B.checkT[q * size_t(B.M)];
                for (int a = 0; a < mj; ++a) v += T[a] * cf[a];
                err = std::max(err, std::abs(v - rhoAt(i)) * win_[i]);
            }
            if (err > relTol) { mj = B.M; P.mode[r] = 2; missing += err * regAmp_[r]; }
            else P.mode[r] = 1;
            P.err[r] = err * regAmp_[r];
            P.m[r] = mj;
        }
        return missing;
    };
    // Auto: the hop-grid spline first.  Only when the regions it misses
    // together exceed the grain's error budget (sharedTol of the grain's
    // amplitude; e.g. a command kink inside the grain) is the Chebyshev series
    // also fitted, and the basis with the smaller missing error is kept.
    int sel = 0;
    {
        double e0 = fitBasis(0);
        if (e0 > cfg_.autoBudget * cfg_.sharedTol * ampTot && nBases_ > 1) {
            const double e1 = fitBasis(1);
            if (e1 < e0) sel = 1;
        }
    }
    const Basis& Bs = bases_[sel];
    Plan& Ps = plan_[sel];
    if (Bs.kind == SharedBasis::HopHermite) ++stats_.grainsHermite; else ++stats_.grainsChebyshev;
    for (size_t r = 0; r < nReg; ++r) if (regMode_[r] != 0) regMode_[r] = Ps.mode[r];
    // absorb the centre phase into the coefficients (rho is relative to d(c))
    for (size_t r = 0; r < nReg; ++r) {
        if (regMode_[r] == 0) continue;
        if (regMode_[r] == 2) Ps.m[r] = Bs.M;
        const cd rot(std::cos(regDc0_[r]), std::sin(regDc0_[r]));
        cd* cf = &Ps.coef[r * size_t(Mmax_)];
        for (int a = 0; a < Ps.m[r]; ++a) cf[a] *= rot;
    }
    // Bound the work: at most maxFallback regions per grain take the exact
    // path, those with the largest absolute fit error; the others keep their
    // best fit in the shared path (counted as demoted).
    int Mused = 1;
    {
        int nFb = 0;
        for (size_t r = 0; r < nReg; ++r) if (regMode_[r] == 2) ++nFb;
        if (nFb > cfg_.maxFallback) {
            fbOrder_.clear();
            for (size_t r = 0; r < nReg; ++r) if (regMode_[r] == 2) fbOrder_.push_back(int(r));
            const int keep = std::max(0, cfg_.maxFallback);
            std::nth_element(fbOrder_.begin(), fbOrder_.begin() + keep, fbOrder_.end(),
                             [&](int a2, int b2) { return Ps.err[a2] > Ps.err[b2] || (Ps.err[a2] == Ps.err[b2] && a2 < b2); });
            for (size_t i = size_t(keep); i < fbOrder_.size(); ++i) { regMode_[fbOrder_[i]] = 1; ++stats_.regionsDemoted; }
        }
        for (size_t r = 0; r < nReg; ++r) {
            if (regMode_[r] == 1) { Mused = std::max(Mused, Ps.m[r]); ++stats_.regionsShared; }
            else if (regMode_[r] == 2) ++stats_.regionsFallback;
        }
    }
    stats_.chebTermsUsed += uint64_t(Mused);


    // per-bin weights (taper x timbre gain), shared by every channel
    for (size_t r = 0; r < nReg; ++r) {
        if (regMode_[r] == 0) continue;
        const Region& rg = fr.regions[r];
        const double f = rg.hz;
        const double dMax = (rMax - 1.0) * f, dMin = (rMin - 1.0) * f;
        const double gain = std::exp(rg.gainLog);
        for (int k = rg.k0; k <= rg.k1; ++k)
            if (own[k] == rg.track) wgt_[k] = (k == 0 || k == half_ ? 1.0 : 2.0) * regionWeight(dMax, dMin, gain, k);
    }

    // ---- accumulate the shared spectra ---------------------------------------
    for (int ch = 0; ch < nch; ++ch) {
        const auto& X = fr.spec[ch];
        auto& Zc = Z_[ch];
        for (int a = 0; a < Mused; ++a) std::fill(Zc[a].begin(), Zc[a].end(), cd());
        // identity group (unshifted, coefficient 1 on T_0)
        if (own[0] < 0) Zc[0][0] += X[0];
        if (own[half_] < 0) Zc[0][half_] += X[half_];
        for (size_t r = 0; r < nReg; ++r) {
            const Region& rg = fr.regions[r];
            if (regMode_[r] == 0) {
                for (int k = rg.k0; k <= rg.k1; ++k) if (own[k] == rg.track) Zc[0][k] += (k == 0 || k == half_ ? 1.0 : 2.0) * X[k];
                continue;
            }
            if (regMode_[r] != 1) continue;
            const int s = regS_[r], mj = Ps.m[r];
            const cd* cf = &Ps.coef[r * size_t(Mmax_)];
            for (int k = rg.k0; k <= rg.k1; ++k) {
                if (own[k] != rg.track) continue;
                const double wgt = wgt_[k];
                if (wgt == 0.0) continue;
                const cd G = wgt * X[k];
                const int64_t dst = (int64_t(k) + s) & mask;
                for (int a = 0; a < mj; ++a) Zc[a][dst] += cf[a] * G;
            }
        }
    }

    // ---- inverse transforms, two real outputs per complex transform -----------
    for (int ch = 0; ch < nch; ++ch) std::fill(outAcc_[ch].begin(), outAcc_[ch].end(), 0.0);
    const int items = nch * Mused;
    for (int it = 0; it < items; it += 2) {
        const int chA = it / Mused, mA = it % Mused;
        const bool pair = it + 1 < items;
        const int chB = pair ? (it + 1) / Mused : 0, mB = pair ? (it + 1) % Mused : 0;
        const auto& ZA = Z_[chA][mA];
        if (pair) {
            const auto& ZB = Z_[chB][mB];
            for (int k = 0; k < N_; ++k) {
                const int nk = int((N_ - k) & mask);
                const cd hA = 0.5 * (ZA[k] + std::conj(ZA[nk]));
                const cd hB = 0.5 * (ZB[k] + std::conj(ZB[nk]));
                fRe_[k] = float(hA.real() - hB.imag());
                fIm_[k] = float(hA.imag() + hB.real());
            }
        } else {
            for (int k = 0; k < N_; ++k) {
                const int nk = int((N_ - k) & mask);
                const cd hA = 0.5 * (ZA[k] + std::conj(ZA[nk]));
                fRe_[k] = float(hA.real()); fIm_[k] = float(hA.imag());
            }
        }
        fftf_.inverse(fRe_.data(), fIm_.data());
        ++stats_.inverseFFTs;
        const double* TA = Bs.Tw[mA].data();
        const double* TB = pair ? Bs.Tw[mB].data() : nullptr;
        {
            double* o = outAcc_[chA].data();
            for (int i = Bs.supLo[mA], hi = Bs.supHi[mA]; i < hi; ++i) o[i] += TA[i] * double(fRe_[i]);
        }
        if (pair) {
            double* o = outAcc_[chB].data();
            for (int i = Bs.supLo[mB], hi = Bs.supHi[mB]; i < hi; ++i) o[i] += TB[i] * double(fIm_[i]);
        }
    }
    {
        const int i0 = start < 0 ? int(-start) : 0;
        for (int ch = 0; ch < nch; ++ch) {
            const double* o = outAcc_[ch].data();
            for (int i = i0; i < N_; ++i) addTo(ch, (start + i) & Rmask_, o[i]);
        }
    }

    // ---- exact fallback for regions the series cannot represent --------------
    for (size_t r = 0; r < nReg; ++r) {
        if (regMode_[r] != 2) continue;
        const Region& rg = fr.regions[r];
        const Track& t = tracks_[rg.track];
        // e^{i d(i)} by recurrence: p(i+1) = p(i) e^{i inc(i)}, where the
        // per-sample increment changes slowly, so e^{i inc} is itself advanced
        // by a second-order rotation; exact sin/cos every 64 samples and
        // whenever the increment jumps (|error| ~ 1e-12).
        {
            cd p(1.0, 0.0), q(1.0, 0.0);
            double incPrev = 0.0;
            for (int i = 0; i < N_; ++i) {
                const double d = t.dRing[(start + i) & Pmask_];
                if ((i & 63) == 0) p = d == 0.0 ? cd(1.0, 0.0) : cd(std::cos(d), std::sin(d));
                phas_[i] = p;
                if (i + 1 == N_) break;
                const double inc = std::remainder(t.dRing[(start + i + 1) & Pmask_] - d, kTau);
                const double dl = inc - incPrev;
                if (i == 0 || std::abs(dl) > 1e-4) q = cd(std::cos(inc), std::sin(inc));
                else q *= cd(1.0 - 0.5 * dl * dl, dl - dl * dl * dl / 6.0);
                incPrev = inc;
                p *= q;
            }
        }
        for (int ch = 0; ch < nch; ++ch) {
            const auto& X = fr.spec[ch];
            std::fill(grain_.begin(), grain_.end(), cd());
            bool any = false;
            for (int k = rg.k0; k <= rg.k1; ++k) {
                if (own[k] != rg.track) continue;
                const double wgt = wgt_[k];
                if (wgt == 0.0) continue;
                grain_[k] = wgt * X[k];
                any = true;
            }
            if (!any) break;
            for (int k = 0; k < N_; ++k) { fRe_[k] = float(grain_[k].real()); fIm_[k] = float(grain_[k].imag()); }
            fftf_.inverse(fRe_.data(), fIm_.data());
            ++stats_.inverseFFTs;
            for (int i = 0; i < N_; ++i) {
                const int64_t n = start + i;
                if (n < 0) continue;
                const double re = double(fRe_[i]) * phas_[i].real() - double(fIm_[i]) * phas_[i].imag();
                addTo(ch, n & Rmask_, re * invN * win_[i]);
            }
        }
    }
}

} // namespace glide

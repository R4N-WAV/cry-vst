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
    for (auto& t : tracks_) { t.knots.assign(kKnotCap, Knot{}); t.phasor.assign(P_, cd(1.0, 0.0)); t.dRing.assign(P_, 0.0); }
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
    for (int ch = 0; ch < channels_; ++ch) {
        const auto& ring = inRing_[ch];
        for (int j = 0; j < N_; ++j) work_[j] = cd(ring[(start + j) & Rmask_] * win_[j], 0.0);
        fft_.forward(work_.data());
        for (int k = 0; k <= half_; ++k) {
            fr.spec[ch][k] = work_[k];
            power_[k] += std::norm(work_[k]);
        }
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

void SpectralEngine::generatePhase(Track& t, int /*tid*/, int64_t upTo, bool needPhasor) {
    const double invF = 1.0 / F_;
    const int64_t phasorFrom = upTo - N_;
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
    for (int64_t n = t.genNext; n < upTo; ++n) {
        const int64_t s = n & Rmask_;
        if (n == nextOnset) { t.d = 0.0; if (cfg_.transientReanchor == 1) { ++oi; seekOnset(n + 1); } else { nextOnset = INT64_MAX; t.anchorAt = INT64_MIN; } }
        if (t.d != 0.0) t.lastNonzero = n;
        t.dRing[n & Pmask_] = t.d;
        if (needPhasor && n >= phasorFrom) t.phasor[n & Pmask_] = (t.d == 0.0) ? cd(1.0, 0.0) : cd(std::cos(t.d), std::sin(t.d));
        const double r = rRing_[s];
        if (recRing_[s] && r == 1.0) {
            if (t.d != 0.0) {
                double d = std::remainder(t.d, kTau);
                const double st = kTau * std::max(trackFreqAt(t, n) * recoveryEps_, t.isBand ? 2.0 : 0.0) * invF;
                if (std::abs(d) <= st) d = 0.0;
                else d -= (d > 0 ? st : -st);
                t.d = d;
            }
        } else if (r != 1.0) {
            const double f = trackFreqAt(t, n);
            t.d += kTau * (r - 1.0) * f * invF;
            if (std::abs(t.d) > 1e4) t.d = std::remainder(t.d, kTau);
        }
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
        generatePhase(t, int(ti), end, t.lastOwnedFrame >= m);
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
                for (int i = 0; i < N_; ++i) {
                    const int64_t n = start + i;
                    if (n < 0) continue;
                    const cd& p = t.phasor[n & Pmask_];
                    const double re = grain_[i].real() * p.real() - grain_[i].imag() * p.imag();
                    acc[n & Rmask_] += re * invN * win_[i];
                }
            }
        }
    }
    freeRetiredTracks(m);
}

} // namespace glide

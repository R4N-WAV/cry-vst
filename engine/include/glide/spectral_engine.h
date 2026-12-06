// Glide - phase-coherent peak-region frequency translation engine (§4, §5).
//
// One continuous pitch ratio r[n] (indexed by *input* sample) is applied to
// the whole input.  The spectrum of each frame is partitioned into regions,
// each owned by a tracked component j with estimated frequency f_j.  Each
// region's analytic grain is multiplied by exp(i d_j[n]) where
//
//     d_j[n+1] = d_j[n] + (2π/F)(r[n]-1) f_j[n]                (SampleVarying)
//
// generated once per absolute sample and shared by every grain containing
// that sample.  The FrameConstant kernel instead translates each region by
// Δ=(r_m-1) f_j with r_m sampled at the frame centre (Laroche-Dolson style
// comparator, same front end).
//
// Everything runs on a 64-bit absolute input-sample timeline.  Output sample
// t corresponds to input sample t - latencySamples().
#pragma once
#include "glide/fft.h"
#include <complex>
#include <cstdint>
#include <span>
#include <vector>

namespace glide {

enum class Kernel : uint8_t { SampleVarying = 0, FrameConstant = 1 };

struct EngineConfig {
    int fftSize = 2048;
    int hop = 256;
    Kernel kernel = Kernel::SampleVarying;

    // Peak picking / tracking (§4.2)
    int maxPeaks = 96;
    double peakRelDb = -75.0;        // relative to strongest peak in frame
    double peakAbsDbFS = -110.0;     // absolute floor for a full-scale sine
    double silenceDbFS = -140.0;     // frame treated as silence (identity) below this
    double trackSfCents = 50.0;      // cost scale S_f
    double trackSaDb = 12.0;         // cost scale S_A
    double trackGateCents = 80.0;    // gating (widened to >= 1.5 bins)
    int dormantFrames = 2;           // keep IDs across weak frames

    // Region partition
    double regionMaxSemitones = 1.0; // clip of region half-width around the peak
    int regionMinHalfBins = 3;
    double bandsPerOctave = 6.0;     // residual energy: coarse fixed bands with persistent IDs
    double bandLowHz = 20.0;

    // Spectrum-edge alias protection (§4.3)
    double hiTaperStart = 0.92;      // fraction of Nyquist where destination taper starts
    double hiTaperEnd = 0.995;
    double loTaperHz = 20.0;         // destinations below this fade out

    // Return-to-zero phase recovery (§4.4, policy ii)
    bool phaseRecovery = true;
    double recoverySettleSec = 0.15; // r must be exactly 1 for this long
    double recoveryCents = 5.0;      // max detune used while unwinding phase

    // Newborn phase: inherit the translation phase of the track that owned the
    // newborn's bins in the previous frame (handover); with no predecessor,
    // 2π f Φ (shared "excess time" accumulator) or 0.
    bool newbornInherit = true;
    bool newbornCoherentPhase = true;
    bool slopePrediction = true;     // track matching predicts log-frequency slope

    // Transient re-anchoring: at a detected input onset every translation
    // phase is set to zero so the attack's waveform is preserved in place.
    int transientReanchor = 0;       // 0 off, 1 all tracks, 2 tracks born around the onset only
    double onsetRiseDb = 9.0;        // fast/slow energy ratio
    double onsetFloorDbFS = -50.0;
    double onsetRefractorySec = 0.06;

    // Timbre law (§5)
    double timbreMaxDb = 15.0;       // g (v1.6.0: 15 with a soft knee; v1.5.0: 9; v1.1.0: 6)
    double timbreKnotsPerOctave = 24.0;   // v1.5.0: 24 (estimator 1); v1.1.0: 6
    double timbreLambda = 0.01;      // curvature penalty after weight normalization (swept: 1, 0.1, 0.01)
    double timbreEps = 1e-3;         // temporal regularization
    double timbreWref = 0.15;        // confidence reference density
    double timbreKernelOct = 0.5;    // half-width of the triangular confidence kernel
    double timbreSlewDbPerSec = 200.0;
    // v1.5.0 experiment (switchable): 0 = v1.1.0 regularised fit with density confidence;
    // 1 = upper envelope through the reliable spectral peaks, linear in log-amplitude over
    //     log-frequency on a fine grid (timbreKnotsPerOctave), flat outside the measured peak span,
    //     confidence 1 inside that span fading to 0 over timbreEdgeOct outside it, smoothed in
    //     time with timbreSmoothSec.  The law itself is unchanged: G = exp(clamp(e(r f) - e(f))).
    int timbreEstimator = 1;           // v1.5.0 default; 0 reproduces v1.1.0
    double timbreEdgeOct = 0.33;
    double timbreSmoothSec = 0.7;
    double timbrePeakRangeDb = 60.0;   // peaks used: within this range of the frame's strongest (v1.5.0: 30)
    double timbreProminenceDb = 20.0;  // v1.6.0: a peak must stand this far above its flanking spectral minima (0: off, v1.5.0)
    double timbreKneeDb = 3.0;         // v1.6.0: soft knee half-width at the correction cap (0: hard clamp, v1.5.0)
    double timbrePruneDb = 0.0;        // >0: drop peaks this far below the line through their neighbours
    // v1.5.0 experiment: remove the excitation's broad spectral tilt (weighted straight-line fit of
    // ln-amplitude over log2 frequency through the frame's reliable peaks) from the envelope, so the Hold
    // correction moves only body curvature and never the source slope (which travels with the pitch).
    bool timbreDetrend = true;         // v1.5.0 default; false reproduces v1.1.0

    // Synthesis (v1.1.0).  Shared: every region's phase residual after an
    // integer-bin spectral translation, rho_j(i) = exp(i(d_j(i) - 2*pi*s_j*i/N)),
    // is represented by a Chebyshev series, and all regions share one inverse
    // transform per series term and channel (paired two per complex
    // transform).  A grain whose pitch moves fast is split into Q = 2, 4 or 8
    // equal pieces, each with its own integer translation and a shorter series
    // (the residual chirp phase of a piece falls as 1/Q^2); Q is the smallest
    // whose predicted residual chirp, pi*D/(4Q^2) for a drift of D bins over
    // the grain at the highest significant region, is at most pieceTheta.
    // A region whose fit, checked between the nodes and weighted by the
    // synthesis window, misses sharedTol (relative to the grain's total
    // amplitude) is synthesized by the exact per-region path, at most
    // maxFallback regions per grain.
    // sharedSynthesis = false: the exact per-region path for every region.
    bool sharedSynthesis = true;
    int chebOrder = 24;               // terms of a one-piece grain
    int pieceOrder = 8;               // minimum terms per piece of a split grain: max(pieceOrder, chebOrder/Q)
    int maxPieces = 8;                // 1, 2, 4 or 8
    double pieceTheta = 2.0;          // rad
    int forcePieces = 0;              // experiments: fixed Q (0 = by the rule above)
    double stepSplitBins = 0.1;       // a command step moving the top region by more than this splits the grain there
    double sharedTol = 3e-4;
    int maxFallback = 6;              // exact-path regions per grain (bounds the worst case)

    // Test fixture only: a single region covering bins 1..N/2-1 owned by a
    // track with this known frequency (reproduces the §7 probe). 0 = off.
    double debugSingleRegionHz = 0.0;
};

struct EngineStats {
    uint64_t framesAnalyzed = 0, framesSynthesized = 0, identityFrames = 0;
    uint64_t regionsSynthesized = 0, peaksTotal = 0, birthsTotal = 0, onsets = 0;
    uint64_t regionsShared = 0, regionsFallback = 0, regionsDemoted = 0, inverseFFTs = 0, forwardFFTs = 0, chebTermsUsed = 0, onsetGrains = 0, splitGrains = 0;
    uint64_t grainsByPieces[4] = {0, 0, 0, 0};   // grains synthesized with Q = 1, 2, 4, 8
    int activeTracks = 0;
};

class SpectralEngine {
public:
    using cd = std::complex<double>;

    void prepare(double sampleRate, int maxChannels, const EngineConfig& cfg);
    void reset();
    int latencySamples() const noexcept { return latency_; }
    const EngineConfig& config() const noexcept { return cfg_; }
    const EngineStats& stats() const noexcept { return stats_; }

    // in/out: channel pointers (in-place allowed).  pitchSt and timbre are
    // per-sample command values aligned with the *input* samples.
    void process(const double* const* in, double* const* out, int numChannels, int numSamples,
                 const double* pitchSt, const double* timbre);

    // v1.5.0: the command has been exactly zero for long enough that the caller's output
    // no longer uses this engine (settled-unity route). Put every track's translation
    // phase and timbre gain at identity so grains synthesized from the next input sample
    // on are exact identity frames; analysis history is kept (primed by real input).
    void settleUnity();
#ifdef GLIDE_FAULT_INJECTION
    void debugCorruptState();   // diagnostic builds only: poison the phase state
#endif
    // Track-phase oracle access for tests: frequency estimate history etc.
    int64_t samplesIn() const noexcept { return inCount_; }

private:
    struct Peak { double bin; double hz; double db; double mag; int k; int track; };
    struct Region { int track; int k0, k1; double hz; double gainLog; double theta; double delta; };
    struct Knot { int64_t n; double f; };
    struct Track {
        bool inUse = false, alive = false, isBand = false;
        int bandIndex = -1;
        double fLast = 0.0, dbLast = -200.0;
        int dormant = 0;
        int64_t lastOwnedFrame = INT64_MIN;
        // frequency knots (ring)
        std::vector<Knot> knots; int knotHead = 0, knotCount = 0;
        // phase timeline
        double d = 0.0;
        int64_t genNext = 0;
        int64_t lastNonzero = INT64_MIN;
        std::vector<double> dRing;   // d history (for handover inheritance)
        int64_t anchorAt = INT64_MIN;
        double fPrev = 0.0; int64_t lastMatchFrame = INT64_MIN, prevMatchFrame = INT64_MIN;
        // timbre gain state
        double gainLog = 0.0;
        // frame-constant comparator state
        double theta = 0.0, prevDelta = 0.0; int64_t thetaFrame = INT64_MIN;
    };
    struct Frame {
        int64_t index = 0;
        bool silent = true;
        bool dualMono = false;               // all channels bit-identical over the grain
        std::vector<std::vector<cd>> spec;   // per channel, N/2+1 bins
        std::vector<Region> regions;
        std::vector<double> envH;            // envelope knot values (ln amplitude)
        std::vector<double> pkX, pkW;        // peaks for confidence
        double spanLo = 1.0, spanHi = 0.0;   // estimator 1: log2(f/440) span of the reliable peaks
    };

    void ingest(const double* const* in, int ch, int i, double pSt, double q);
    void analyze(int64_t m);
    void synthesize(int64_t m);
    void generatePhase(Track& t, int tid, int64_t upTo);
    double trackFreqAt(Track& t, int64_t n) const;
    void initNewborn(Track& t, int64_t m, int64_t start, int bin, double f);
    void pushKnot(Track& t, int64_t n, double f);
    int allocTrack();
    int bandIndexForHz(double hz) const;
    void fitEnvelope(Frame& fr, const std::vector<Peak>& peaks);
    void peakEnvelope(Frame& fr, const std::vector<Peak>& peaks);
    void detrendEnvelope(Frame& fr, const std::vector<Peak>& peaks);
    double slope_ = 0.0;
    double envAt(const Frame& fr, double hz) const;
    double confidenceAt(const Frame& fr, double hz) const;
    void freeRetiredTracks(int64_t synthesizedFrame);
    double hiTaper(double hz) const;
    double loTaper(double hz) const;

    EngineConfig cfg_{};
    double F_ = 48000.0;
    int N_ = 2048, H_ = 256, A_ = 4, half_ = 1024;
    int channels_ = 2, numChannelsActive_ = 2;
    int latency_ = 0;
    double norm_ = 1.0;
    FFT fft_;
    std::vector<double> win_;

    // rings
    int R_ = 0; int64_t Rmask_ = 0;
    std::vector<std::vector<double>> inRing_, accRing_;
    std::vector<double> rRing_, qRing_, phiRing_;
    std::vector<uint8_t> recRing_, wetRing_;
    std::vector<float> recGain_;
    int P_ = 0; int64_t Pmask_ = 0;

    int64_t inCount_ = 0;
    int64_t nextAnalysis_ = 0;   // next frame index to analyse
    int64_t nextSynthesis_ = 0;  // next frame index to synthesize
    int64_t firstFrame_ = 0;

    double phi_ = 0.0;
    double eFast_ = 0.0, eSlow_ = 0.0, aFast_ = 0.0, aSlow_ = 0.0;
    int64_t lastOnset_ = INT64_MIN;
    std::vector<int64_t> onsets_;   // ring of detected onset samples
    size_t onsetHead_ = 0, onsetCount_ = 0;
public:
    // detected onset sample indices (tests / diagnostics), oldest first
    std::vector<int64_t> recentOnsets() const;
private:
    int64_t unityRun_ = 0;
    int64_t settleSamples_ = 0;
    double recoveryEps_ = 0.0;

    std::vector<Track> tracks_;
    std::vector<int> bandTrack_;
    std::vector<Frame> frames_;             // ring of pending frames (A+2)
    std::vector<std::vector<cd>> prevSpec_; // previous analysis spectra
    bool havePrev_ = false;

    // scratch
    std::vector<cd> work_, grain_;
    std::vector<double> power_;
    std::vector<Peak> peaks_, envPeaks_;
    std::vector<int> owner_;
    std::vector<std::tuple<double, int, int>> pairs_;
    struct TrackCand { int ti; double fpred, gate, lo, hi; };
    std::vector<TrackCand> cand_;
    std::vector<double> envGridX_;
    std::vector<double> mat_, rhs_;
    std::vector<std::vector<int>> frameOwners_;
    std::vector<double> lastEnv_;
    bool haveEnv_ = false;
    std::vector<uint8_t> tUsedScratch_;

    // shared synthesis
    // A piecewise Chebyshev basis: pieces [pLo[q], pHi[q]) covering [lo, N),
    // piece q with pM[q] terms; function pOff[q] + j is T_j on piece q (times
    // window / N) and zero elsewhere.
    static constexpr int kMaxPieces = 16;
    struct Basis {
        int Q = 1, M = 0, lo = 0;
        std::vector<int> pLo, pHi, pM, pOff, cOff;   // cOff: first check point of the piece
        std::vector<std::vector<double>> Tw;   // M x N
        std::vector<int> supLo, supHi;         // support of each function
        std::vector<int> nodeIdx, checkIdx;    // sum pM ; sum (pM + 1)
        std::vector<double> checkT, nodeInv;   // per piece (pM+1) x pM ; pM x pM, offsets cOff*?, see build
        std::vector<size_t> tOff, iOff;        // offsets of a piece's checkT / nodeInv blocks
    };
    struct Plan { std::vector<cd> coef; std::vector<double> err; std::vector<int> m; std::vector<uint8_t> mode; };
    static constexpr int kLevels = 4;        // Q = 1, 2, 4, 8
    // bounds: nPieces + 1 increasing sample indices; each piece gets min(order, sqrt(half length)) terms
    void buildPiecewiseBasis(Basis& B, const int* bounds, int nPieces, int order);
    void buildEvenBasis(Basis& B, int Q, int order, int lo);
    int piecesOrder(int Q) const;
    void synthesizeShared(int64_t m, Frame& fr, const std::vector<int>& own, bool allUnity, double rMin, double rMax);
    Basis bases_[kLevels];                   // static: Q equal pieces of the grain
    Basis gBasis_;                           // per grain: onset from rest or a split at a command step
    Plan plan_;
    int nLevels_ = 0, Mmax_ = 0, MqMax_ = 0;
    std::vector<double> gjV_;                // Gauss-Jordan scratch
    std::vector<int> itemM_, musedQ_;
    std::vector<std::vector<std::vector<cd>>> Z_;  // [channel][m][N]; all zero between grains
    std::vector<std::vector<int>> zLo_, zHi_;
    std::vector<int> gK_; std::vector<double> gRe_, gIm_;   // owned weighted bins of one region      // [channel][m]: bins written this grain (lo > hi: none)
    FFTf fftf_;
    std::vector<float> fRe_, fIm_, oRe_, oIm_;   // synthesis transform input (packed) and output
    std::vector<std::vector<double>> outAcc_;   // per channel, one grain
    std::vector<cd> rhoN_, phas_;
    std::vector<double> wgt_, regAmp_, regDc0_;
    std::vector<int> regS_, fbOrder_;      // regS_, regDc0_, plan_.m: [region * kMaxPieces + piece]
    std::vector<uint8_t> regMode_;           // 0 identity, 1 shared, 2 exact fallback

    EngineStats stats_{};
};

} // namespace glide

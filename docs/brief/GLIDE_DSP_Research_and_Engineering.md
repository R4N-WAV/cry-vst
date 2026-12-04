# Glide | Research and engineering specification for an instrument pitch-bend VST3

## 1. The performance the processor must preserve

A violinist holds one bow stroke and slides a finger along the string. The pitch travels, vibrato already in the recording continues, the bow stays in contact, the note takes the same time, and a new attack never appears just because the bend crosses a semitone. This is the owner's reference for Natural timbre. Render upward and downward slides. Include the return to zero, often the moment a processor gives itself away.

Place the insert **after the instrument VST**. Process its audio. One continuous pitch interval applies to everything at the input. A held +3 remains +3 across new notes, release tails and silences until the automation changes. No MIDI target inference, note retrigger, automatic return, extra vibrato, intonation correction, layer isolation or breath/attack separation. The producer chooses the source and the placement relative to reverb. Mono and stereo are first-class. Isolated violin, flute and 808 lead the tuning. Guitar, chords and release overlaps test graceful behavior.

Default timbre is Sampled: raising pitch can brighten the source as a pitched-up sample would, while the musical timeline stays fixed. Natural aims for the same instrument continuing a physical gesture. A continuous control between the endpoints is a proposed UI decision. Natural is an inference from a recording: a sustained note samples only some resonances, and the pickup, microphone, patch, bow pressure and register can change the real result. Do not promise to reconstruct an unobserved performance. Keep the instrument selector experimental. Add one only if the owner hears a repeatable benefit and wants it.

DAW is the default source of pitch. DRAW is an internal tempo-aware curve editor. The owner's ears determine release readiness. This document proposes an engine to build and attempt to falsify. Only the narrowly specified numerical probes in §7 were executed in preparing the brief. The name Glide is provisional.

## 2. What research changes in this design

| Finding or engineering alternative | Consequence for the prototype |
|---|---|
| Laroche and Dolson move frequency-domain regions associated with peaks. Preserving neighboring-bin structure matters when resynthesizing a pitched component. [1] | Give each spectral region a common frequency translation. Compare against a frame-based peak-region shifter on precisely the same automation. A generic pitch-shifter call would prevent this experiment. |
| Driedger and Müller compare overlap-add, waveform-similarity overlap-add (WSOLA), and phase-vocoder methods. The method that maintains a periodic waveform can smear or repeat an onset on different material. [2] | Include a time-domain comparison on low 808s. Inspect the first cycles and listen for two attacks. Selection by a stationary sine alone would favor the wrong design. |
| Röbel and Rodet examine true-envelope estimation and applying it to pitch shifting. Sparse harmonics and the envelope estimator matter to the resulting color. [3] | Compare a published envelope method to the weighted, regularized peak fit below. Estimate broad timbre only where measurements support it. |
| Woodhouse analyzes the violin bridge hill as an interaction of bridge and body response. A bowed violin has spectral structure tied to the instrument. [4] | A played slide moves the harmonics through a partly stationary response. Moving every resonance in lockstep is a useful Sampled endpoint. Natural should test a different amplitude law. The violin result does not establish the same law for flute or bass. |
| A varying read position alone changes which portion of the performance is heard. | With source coordinate s(t), desired resampling gives ds/dt=r(t). Holding r=2 for one second consumes two seconds of source. Restoring duration requires independent reconstruction or time-scale modification. A single moving delay tap cannot sustain arbitrary held intervals on a finite buffer. |
| VST3 delivers normalized automation points with sample offsets, and processes audio in host-supplied blocks. Offline mode changes the scheduling contract. [5–8] | Carry audio, pitch and transport information through the same internal timeline. Build export quality with bounded lookahead, so it can also be auditioned from a normal insert. |

### Comparison designs

**Time-domain reference.** Build a reference with bandlimited resampling and WSOLA. For a constant ratio r, stretch duration by r and resample with source-step r to recover original duration. For a variable ratio define the intermediate coordinate v(t)=integral r(t)dt; the stretch stage maps source time t to intermediate time v, then the resampler reads at v(t). Interpolate a monotone coordinate map; using an independently smoothed ratio in either stage creates drift. For WSOLA select the source displacement around the nominal analysis center that maximizes normalized, windowed overlap correlation to the previous synthesis tail. Share the offset across channels. Test search radius vs low-note period, silence protection, and repeated transients. Report whether the 808 actually benefits. This is a comparator, not a required second shipping engine.

**Spectral reference.** Implement a fixed-hop, phase-coherent peak-region shifter following [1], with per-frame pitch sampled at frame center. Interpolate the destination of each peak; preserve relative phase within its region; sum complex contributions where destinations overlap. Establish the unity reconstruction and fixed-ratio results before giving the proposed sample-varying translation credit. Reuse the same framing/FFT front end for fair comparisons. Track what is from [1] separately from modifications.

**Primary research hypothesis.** On a fast bend, a shared, sample-varying translation phase within each tracked spectral region will follow the commanded pitch more faithfully than a frame-constant shift, while preserving within-region detail on sustained instruments. A confidence-limited broad-envelope correction may bring a held violin closer to a real slide. These are project-specific design choices to evaluate. No priority or world-first claim. If a simpler comparator wins repeatedly on instruments, keep the stronger result and document why.

## 3. Automation mathematics and time convention

Use integer source sample n, sample rate F in Hz, pitch p in semitones and normalized host value u. Initial fixed range ±24 semitones, subject to owner review before releasing stable parameter IDs:

    p = 48u - 24                 u = (p + 24)/48
    r = exp2(p/12)               f_out = r f_in
    cents_error = 1200 log2(f_measured/f_target)

At u=0.5 the result is exactly unity. At p=+7, u=0.6458333333 and r≈1.498307. A linear semitone ramp is exponential in frequency. For a slope v semitones/s, b=(ln 2)v/12. The cycles accumulated over duration T on a constant input f during this segment are f r_start expm1(bT)/b, with limit f r_start T at b=0. Use this as a continuous-time oracle. Separately test against the actual discrete recurrence used for rendering. Never reset oscillator phase when the slope changes.

| Pitch | Host position | Ratio |
|---:|---:|---:|
| −24 st | 0% | 0.25 |
| −12 st | 25% | 0.5 |
| −3 st | 43.75% | 0.840896 |
| 0 st | 50% | 1 |
| +3 st | 56.25% | 1.189207 |
| +7 st | 64.58333% | 1.498307 |
| +12 st | 75% | 2 |
| +24 st | 100% | 4 |

Parameter points refer to the input performance timeline. A sample's audible result exits the processor with the declared latency L. Preserve the audio/command pairing across internal buffering; avoid advancing the bend an extra L because the DAW already compensates delays. Test a tone with a reference click on a separate, unprocessed track.

For continuous VST3 queues, treat the previous endpoint as offset −1 of the next block. Reconstruct straight segments to the supplied points. If the first point is at 0 it takes effect there. After the last point hold its value. An empty queue retains previous state. A step is encoded by adjacent old/new points where supplied; a sparse endpoint alone cannot reveal a curve the host omitted. Coalesce duplicate offsets deterministically (last wins), reject invalid IDs/nonfinite data, clamp normalized input. Process zero-sample flushes without advancing time. No extra glide smoother on the host trajectory. Use continuity of audio reconstruction to handle hard steps. Measure ringing and actual response delay independently of command timing.

DRAW stores sorted beat-position/semitone points, a loop length, and per-segment hold, linear or curved interpolation. For a simple bend from a to b define x=clamp((beat-a.beat)/(b.beat-a.beat),0,1). A first curved segment can use g=(1-k)x+k(3x²−2x³), k in [0,1], and p=a.pitch+(b.pitch−a.pitch)g. This preserves endpoints and monotonicity. Add explicit editing for a one-sided scoop by allowing an intermediate node. Snap is an editor gesture only. Implement exact numeric point entry, beat snap, optional semitone snap and reset to zero. Use quarter-note beat position, host tempo and valid transport flags. Anchor loops at project beat zero, wrap negative positions with positive modulo, evaluate the new point at exact cutoffs. A stopped/missing-position fallback must be visible and deterministic (e.g. hold the last value while stopped, use a documented local clock when position is unavailable). If only block-start tempo is supplied, use it within that block and reconcile at the next valid anchor. Switching modes chooses one curve; never add the retained DAW pitch to DRAW. Save the inactive source for switching back.

## 4. Proposed synthesis kernel

### 4.1 A phase increment that belongs to the gesture

For a locally narrowband component of the original instrument write its analytic signal as z_j[n]=a_j[n] exp(i phi_j[n]); its estimated instantaneous frequency is f_j[n]. Multiplication by exp(i d_j[n]) adds phase. Requiring the output frequency to be r[n] f_j[n] gives the proposed update

    d_j[n+1] = d_j[n] + (2π/F) (r[n]−1) f_j[n].

The original waveform already carries f_j. Integrating the full target frequency on top would double-count it. Evaluate r on the output's corresponding performance sample even when different analysis frames overlap there. Each track uses one continuous phase history across frames. In a region containing frequencies f_j+e this kernel maps to r f_j+e; the ideal is r(f_j+e). Error is (1−r)e. This directly predicts trouble for wide regions, octave bends and unresolved harmonics. Measure residual detuning against region width; split well-supported regions or compare the time-domain path. Making every bin independent risks incoherent partials. This tradeoff is central to the work.

### 4.2 Analysis that can feed a running implementation

Start at 48 kHz with 2048-sample frames and H=256 hop. Sweep N=1024, 2048, 4096, 8192 and H=N/4, N/8. Scale durations for other rates. At 48 kHz an 8192 frame spans 171 ms; an 808 at 40 Hz has a 25 ms period. Longer windows can stabilize low-note estimates while blurring bow changes. Do not select Max by largest N. Use the listening suite to choose a fixed configuration first, then study multiple resolutions only if those tradeoffs are audible.

1. Center frames at mH, window with periodic square-root Hann. Use a common analysis grid and shared mask for both channels. Compute channel power sum rather than summing channels before peak detection; anti-phase stereo would disappear in a mono sum.
2. Find local magnitude maxima with bounded log-parabolic interpolation. For log magnitudes A,B,C, offset is 0.5(A−C)/(A−2B+C), clamped to ±0.5 bin; use zero when ill-conditioned. Reject near-silence peaks relative to frame energy and an absolute floor. Use the strongest coherent channel for tracking phase with hysteresis, or derive phase progression from sum_c X_c[m,k] conj(X_c[m−1,k]); ignore an unreliable resultant.
3. Estimate frequency at bin k from the expected hop advance plus the wrapped phase error: f=(F/2π)(2πk/N + wrap(phi_m−phi_prev−2πkH/N)/H). Use the same bin across frames and the same frame phase convention. At startup use interpolated peak position. Compare estimators on chirps and portamento already present in the input.
4. Connect peaks across frames using predicted frequency, magnitude and bounded acceleration. Start with gated nearest-neighbor matching in cents, sorted by cost with explicit one-to-one assignments; test crossed tracks and missing fundamentals. A possible cost is |1200 log2(f/f_pred)|/S_f + |A_dB−A_pred|/S_A. Sweep S_f=25,50,100 cents and S_A=6,12 dB; widen gating for measured input glissandi. These are experiment settings. Limit active tracks, retain IDs across one weak frame, retire after a bounded fade. Place the same phase accumulator behind each continuing ID. No new phase lock on every frame.
5. Partition positive-frequency bins by energy minima between adjacent peaks. Compare hard ownership with short raised-cosine overlaps, normalized so masks sum to one at every bin. Give all remaining energy a defined path, including single broad bands where estimates are unreliable. For a first baseline assign the nearest valid peak; where no reliable peaks exist, use a coarse fixed-band map with persistent IDs. Keep DC real and provide explicit Nyquist handling. This processes the whole input without exposing component-separation controls.
6. Obtain each masked analytic grain via inverse FFT (double interior positive bins, retain DC and Nyquist once, zero negative bins). Shift its phase at each absolute sample using §4.1; retain the original interchannel complex relationship. Apply the bounded gain in §5. Sum real grain outputs with synthesis window; divide by the sum of analysis×synthesis windows at that absolute sample. With r=1, d=0, unit gain and partition of unity this reconstructs the input even when masks change. A prior bend can leave a nonzero d: see §4.4.

### 4.3 Scheduling, phase ownership and alias rejection

The offline reference may prepare a table of track phase indexed by absolute sample. In the shipping kernel, maintain a bounded timeline of track frequency and ownership. Finalize each interval between adjacent frame centers after obtaining the next estimate. Linearly interpolate f_j across that interval. Generate each phase value once and reuse it for all grains containing that sample. Synchronize retirement and frame overlap; release an ID only after its last pending output sample. For a newborn use the best matching continuing neighbor's translation phase at the handover if reliable; otherwise fade it in through overlap and compare alternatives. Newly matched peaks must not inherit stale phase from a recycled slot.

For centered windows, an output sample depends on several future frame centers, each requiring right context. Derive L from the latest source index actually accessed for that output, **including** future track association, filter delay and output staging. A conservative starting budget is N + extra tracking hops + any filter group delay. Prove and measure it with an impulse and with arbitrary host blocks. Preallocate rings for this bound. Startup zero-padding, flush with zeros for pending output, and trimming of declared latency must reproduce requested duration, including very short clips. Avoid dividing by tiny overlap sums.

Analytic-band translation can fold energy across either zero or Nyquist. For region bins with source center f_k and translation Δ=(r−1)f_j, the nominal destination is f_k+Δ. Taper or omit contributions approaching either boundary using a smooth transition measured against actual leakage and bend speed. Broad regions spanning a boundary need mask subdivision or an oversampled synthesis experiment; muting only a peak center cannot protect an entire band. Use the maximum and minimum shift over each grain when constructing conservative bounds; excessive taper can darken fast glides, so measure both lost wanted energy and aliases. Generated harmonics above Nyquist cannot be retained at the output rate. Doubling the internal rate alone does not restore high-frequency source information. Compare 1× and 2× with measured stopband and round-trip delay of the anti-imaging/decimation filters.

### 4.4 Unity and reversals

Long static zero at startup must be delayed dry to numerical precision. Returning to zero is harder: an oscillator that matched frequency during a slide can finish with a different phase to the original. Switching immediately to dry can click or cancel a bass cycle. Compare two implementable policies: (i) continue wet phase at the first zero crossing, enter aligned dry during a sufficiently quiet or decorrelated transition; (ii) on sustained zero use a bounded phase recovery spread over multiple cycles, measuring the associated detuning. For the latter, choose the shortest wrapped correction and limit its derivative: a phase correction e over T seconds changes mean frequency by e/(2πT). For bass that can be audible. Never force this correction on a brief crossing or introduce a fixed dead band around zero. Distinguish exact dry from startup, unity after settling, live bypass, and zero during a moving curve in the test report. Prefer continuity if an immediate null after a bend is physically incompatible with phase continuity. Preserve latency in bypass and exercise host bypass independently.

## 5. Timbre law for a continuous slide

Let B(f,t) be a broad estimate of the source's log-amplitude envelope in natural log units. A shifted harmonic measured at f moves to rf. Sampled keeps its measured amplitude. To retain some stationary body coloration, test

    log G = q c(f,t) clamp(B(rf,t) − B(f,t), −g, g)
    output amplitude = input amplitude × exp(log G).

Here q in [0,1] is the user timbre amount, default 0. c is confidence from local spectral support; g initially corresponds to ±6 dB, also sweep 3 and 9 dB. At q=0 or r=1 the correction vanishes. For a bright resonance above the starting harmonic, B(rf)>B(f) should boost the arriving harmonic. Verify the sign with a synthetic fixed-resonance instrument. Apply one common gain per shared region to preserve stereo. Interpolate gain over time with bounded slope and inspect pumping during fast reversals.

Build the first envelope estimator as weighted regularized fitting. At log-frequency samples x_i=log2(f_i/440) and log peak magnitudes a_i, fit log-amplitude values h_j on a grid (initially 3 and 6 knots/octave). Minimize sum_i w_i(linearInterp(h,x_i)−a_i)^2 + λ sum_j(h_{j−1}−2h_j+h_{j+1})² + ε sum_j(h_j−h_prev,j)². Solve a small banded positive-definite system, with positive ε and sensible initial broad level. Compare λ after normalizing weights to sum to one. Derive confidence from peak density near both source and destination; one possible confidence is min(1,W_src/W_ref,W_dst/W_ref), where W is the sum of normalized peak weights under a triangular half-octave kernel. Sweep bandwidth and W_ref and plot actual confidence. Below the first reliable peak or beyond supported high frequencies let confidence tend to zero. A pure sine or a sparse 808 does not carry enough measurements to justify an elaborate envelope. Compare to [3] and the simple q=0 control. The envelope contains excitation as well as resonances; even an accurate fit cannot identify their physical origin from one note.

A meaningful violin experiment uses three recordings with similar bow speed, microphone position and playing level: held A, performed A→C slide on one string, held C. Measure the performed pitch trajectory relative to held A, then feed that trajectory to the effect. Keep the real slide as the listening reference. A second real take shows natural variation. Use a synthesizer with a known fixed body filter as a separate exact test. A flute bend need not resemble changing fingering to a new register. For 808s, preserve the original patch's own pitch envelope and listening weight in the sub; the command is a multiplicative interval on top of that motion.

## 6. Real-time, export and audition

| Host situation | DSP behavior |
|---|---|
| Playback, Online selected | Highest accepted configuration that meets the measured playback budget. Uses the same pitch and timbre definitions as Max. |
| Playback, Max selected | Run exactly the export kernel and settings on the incoming stream, with the same finite lookahead and arithmetic policy. Label it Max audition. If CPU misses deadlines, show an overload status; keep selection explicit. |
| Host declares offline processing | Force the best owner-approved export configuration regardless of playback selection. Never choose it by measuring how quickly the host calls process. |
| Host declares prefetch | Apply the user's playback selection as required by VST3's prefetch quality semantics. |
| Host performs real-time printing/export without signaling offline | The plug-in sees playback. Provide a persistent Max audition selection so the user can explicitly force full quality. Confirm behavior per host and export mode. |

Fixed common reported latency equal to the largest supported active profile simplifies switching and phase-aligned comparisons. Pad the shorter path. If a large delay would make editing onerous, measure first and consider reconfiguration while stopped with the SDK latency-change handshake. A change of playback quality at a safe boundary may pre-roll the new engine with retained input AND control history before switching, or visibly apply on stop/restart. Never compare an unwarmed path with a steady one. CPU permitting, apply a short aligned fade when switching. Avoid doubling compute on the audio thread during an already overloaded session.

If Max cannot run continuously on the target machine, implement an honest fallback for **audition**: capture a user-selected phrase during playback into a bounded preallocated buffer, including raw audio, absolute commands, samplerate, sufficient lead-in and tail, transport and state. On a worker run both profiles over that same capture. Publish immutable, latency-trimmed, aligned audition buffers and let the producer toggle them in playback. Indicate captured range, pending/ready and invalidate on edits. Treat upstream changes as unknowable until recaptured; label captured auditions and require refresh. Never substitute stale captured audio for live processing or for export. For a reliable comparison with a randomized VST instrument, capture/freeze the source once. This fallback adds implementation work only if needed to satisfy the A/B requirement on the target PC.

The ordinary insert receives sequential host blocks; kOffline permits slower processing but does not supply arbitrary future clips. Design Max around bounded context. Whole-file, bidirectional experiments can be laboratory references; promoting one to production would require an explicit capture or source-access workflow and a new parity test.

## 7. Reference numbers and executed experiment

At 40 Hz a 50 ms linear-in-semitones bend from 0 to +12 accumulates 2.88539008 output cycles under the continuous law. Holding the midpoint ratio for the whole bend gives 2.82842712, a difference of about 20.5° by the end. This is a phase comparison, not a claimed perceptual threshold. For the discrete implementation, sum its instantaneous frequency increments.

A small idealized probe ran at F=48 kHz, N=1024, H=256, in NumPy float64. Input was a bin-centered 375 Hz cosine, with **known exact** frequency, one region and no estimator. The curve rose 0→12 st in samples 12000–14400, held through 24000, then returned to 0 by 30000. Window w[j]=sin(πj/N). Each grain was converted to its analytic form by FFT, multiplied by the accumulated translation, reconstructed with weighted overlap-add, and compared against an analytic phase oracle fed the identical discrete command.

| Interior segment | Peak absolute error | RMS error, dB relative to unit amplitude |
|---|---:|---:|
| Initial zero | 6.66e−16 | −316.38 |
| Rising bend | 0.00037323 | −75.11 |
| Octave hold | 0.00036398 | −74.90 |
| Falling bend | 0.00037330 | −74.98 |

This verifies the sign of the modulation, overlap normalization and sample indexing in this narrow case. Error during pitch shifts includes the finite-grain analytic approximation. The probe says nothing yet about track identity, harmonic balance, latency compensation, stereo, host behavior, or a player's perception. Reproduce the fixture before optimizing. Executed reference code follows.

```python
import numpy as np
F=48000
N=1024
H=256
j=np.arange(N)
w=np.sin(np.pi*j/N)
n=np.arange(F)
p=np.interp(n,[0,12000,14400,24000,30000],[0,0,12,12,0])
r=2**(p/12)
f=F*8/N
x=np.cos(2*np.pi*f*n/F)
def accum(increments):
    return np.r_[0,np.cumsum(increments[:-1])]
delta=2*np.pi*f/F*accum(r-1)
truth=np.cos(2*np.pi*f*n/F+delta)
y=np.zeros(F)
den=np.zeros(F)
for c in range(0,F,H):
    t=c+j-N//2
    ok=(t>=0)&(t<F)
    a=np.zeros(N)
    a[ok]=x[t[ok]]*w[ok]
    z=np.fft.fft(a)
    z[1:N//2]*=2
    z[N//2+1:]=0
    band=np.fft.ifft(z)
    y[t[ok]]+=w[ok]*(band[ok]*np.exp(1j*delta[t[ok]])).real
    den[t[ok]]+=w[ok]**2
y/=den
for name,sel in [('unity',slice(2048,10000)),('up',slice(12000,14400)),('hold',slice(15000,23000)),('down',slice(24000,30000))]:
    err=y[sel]-truth[sel]
    print(name,'peak',max(abs(err)),'rms_dBFS',10*np.log10(max(np.mean(err**2),1e-32)))
```

## 8. C++ implementation and efficiency

Keep a standalone engine with prepare(sampleRate,maxBlock,channels,quality), reset(), process(input,control,output), latencySamples() and a deterministic drain contract. Use spans or equivalent sized views; keep plugin SDK types at the adapter boundary. Host blocks of 1 or 1024 samples must feed the same internal hops. Track audio and control at least in rings indexed by a 64-bit timeline. Detect discontinuities from valid host timeline data. Reset or pre-roll for seeks and loop jumps; match behavior when starting in the middle with and without history. Do not assume a host provides audio from before a seek. State version 1 should persist parameter IDs, source mode, both curves/settings, playback quality and editor state that affects sound. Validate versions, point counts, order and finite values before publication.

Core phase reference for normalized double-precision calculations, radians per sample:

```cpp
#include <cmath>
#include <numbers>

struct BendPhase {
    double radians = 0.0;

    // Read radians for sample n before advancing to n+1.
    void advance(double sourceHz, double pitchRatio, double inverseRate) noexcept {
        constexpr double tau = 2.0 * std::numbers::pi_v<double>;
        radians = std::remainder(radians + tau * inverseRate *
                                 sourceHz * (pitchRatio - 1.0), tau);
    }
};
```

For a host ramp use one exp2 call for starting ratio and another for the constant per-sample multiplier. Multiply within the segment and re-anchor at exact endpoints. For DRAW evaluate the chosen curve at sample resolution or approximate it with error-bounded segments, with an explicit maximum pitch error in cents. For large pitch swings compare approximations to the double reference. Use doubles for timeline and phase calculations where applicable and integers for exact sample indices. Maintain a scalar reference when introducing vector kernels.

**Complexity is a design constraint.** Inverting one full-size FFT per peak per frame per channel costs roughly O(P N log N) per hop; dense sessions may make the direct reference unsuitable for playback. Profile separately at P=1,8,32,64. Instrument the time spent finding peaks, assigning tracks, inverse transforms, modulation and overlap writes. A candidate optimization is to evaluate narrow masked lobes by direct complex oscillator sums for their occupied bins, with a measured crossover to an FFT for wide lobes. Another is a subband filter bank with local-rate analytic envelopes and full-rate modulator phase. Verify residual sidebands, alias rejection and group delay before adopting either. A cheaper frame-center phasor shared across a whole changing bend would remove the very mechanism under test. Profile alternatives against a scalar identical-output or declared-error target. Fixed FFT plans, reusable aligned scratch, contiguous channel/track arrays and denormal control belong in prepare or a scoped processor setup. Avoid allocation, mutexes, logging, file I/O and thread creation in the callback. Keep UI snapshots immutable until the audio thread releases them; reclaim old buffers off the audio thread.

At 48 kHz, 64 samples gives 1.333 ms per callback, 512 gives 10.667 ms. Record p50/p95/p99/max processing time and deadline misses on a stated CPU, including near-silence, dense spectra and mode changes. The user's i5-11600K is the target when available. Measure release builds at the selected host buffer size. Offline can spend more CPU; multiple elaborate stages are justified only when the owner hears an improvement. Reference and optimized paths should agree across block partitions within a stated arithmetic tolerance. No third-party pitch-shifting, time-stretch or instrument-model engine in the product. Standard FFT/numerical primitives and VST3 framework integration are proposed dependencies; record versions and licenses. Originality resides in the problem formulation, control/synthesis decisions, implementation and evidence.

## 9. Host-facing precision and compatibility

Assign permanent IDs to Pitch, Timbre, Mode and Bypass. Make Pitch continuous with zero step count, units st, correctly rounded signed display (avoid −0.00), plain↔normalized conversion and string conversion. Accept signed decimals and an optional st suffix; if supporting cents parse an explicit suffix and test locale handling. Provide numeric entry and fine/coarse pointer gestures inside the plugin. Parameter gesture edits from the UI go through beginEdit/performEdit/endEdit. Host playback must not feed back as a newly written gesture. Display the commanded pitch as an interval; actual input/output note detection is unnecessary.

FL Studio: move Pitch, create automation for last tweaked parameter, insert a point for +7, hold it, return to zero and reload. Record what the automation point editor, hint bar and plugin actually display. If the host shows normalized values, include a compact host-percentage readout alongside the exact interval in the plugin. Test last-tweaked copy/paste with default automation clip min/max and mapping. Cubase: activate Pitch automation, record/edit/read it, inspect the selected event value and units, test numeric entry, save/reopen and export. Verify the host UI on the tested versions. The references establish SDK behavior and general editing workflows, not that every automation curve in every host displays the plugin's unit text. [5,9,10]

If using a wrapper, inspect the adapter's actual data path. A GUI listener or a once-per-block atomic scalar cannot transmit two changes within one host block. Supply a test with interior points at offsets 7 and 31 and capture the control stream at the kernel. If the framework drops offsets, use a suitable native VST3 processor adapter. Test float32, float64 if advertised, mono/stereo, in-place I/O, invalid input, two concurrent instances, deactivated buses, zero-sample flushes, silence flags, host bypass, reopening the editor, state loads under playback, and validator behavior. Derive max finite output tail from storage and drain behavior, and verify bounced clip endings.

## 10. Verification and owner listening protocol

| Fixture | Gesture and setup | What determines success |
|---|---|---|
| Known cosine/chirp | Exact input frequency, ±2, ±7, ±12, ±24 st; linear, reversal and held commands | Against an analytic oracle measure pitch, phase error, out-of-band images, settling and the position of the bend. Check the estimator independently. |
| Resonant synthetic string | Drive a bank of harmonics through known stationary resonances; synthesize the same source with an internal pitch bend as reference | Natural should follow reference band energies more closely at supported harmonics without audible pumping. Vary harmonic density. |
| Bowed violin | Slow ±3 over 400 ms, then a fast scoop, abrupt stop, held zero and reversal; dry, with existing vibrato | Owner hears a single sliding bow stroke. Listen for granular buzz, two simultaneous pitches, wavering stereo or a second articulation. |
| Flute | ±2, +7, then return during a soft held tone | Listen for a continuous player, steady air texture and absence of metallic modulation. Include some normal recorded breath, with no source separation requirement. |
| 808 | 40 Hz fundamental, 50 ms octave rise, 80 ms fall, sustained sub and a second attack while automation holds | Command lands on time and original pitch envelope survives. Inspect cycles for unintended extra pulses and LF amplitude holes. |
| Polyphonic/stereo guard | Guitar double-stop, detuned stereo patch, hard pan, duplicate mono and anti-phase L/R | Same command on all voices; preserve pans, mono relationship and release continuity. Record limitations outside core use. |
| Host parity | Frozen source, same timeline/state/rate in Online, Max audition, forced offline | Max audition and export agree after latency alignment; Online can differ audibly. Export must ignore Online selection when offline is signaled. |
| Editing and state | Seek into an active slide, loop over its end, restart transport, change buffer partitions and sample rate | No stale notes or unexpected pitch return. Exact same supplied control history yields the same command samples. |

**Proposed diagnostic gates.** No NaN/Inf or output bursts on silence; unity-from-reset delayed null at or below −120 dBFS RMS in float32 on padded fixtures. Command endpoints within 0.01 cent of intended values. For isolated, resolved tones aim for <2 cents median stable-plateau error after settling. Show actual window length, guard interval and low-note estimator bias. Measure dynamic bends against analytic phase and use repeated low tones with varied starting phase. Report delay separately from pitch error; do not align each event post hoc to hide lag. Compare alias energy using controlled tones with known expected components and inspect edge cases above 0.45F. For identical input/channel state, dual mono should remain dual mono within float tolerance. For matched Max settings, same deterministic kernel, frozen input and identical history aim for null within −110 dBFS RMS after declared fixed alignment. Host dithering, normalization, random oscillator starts and export resampling must be disabled or independently quantified. These thresholds are starting engineering gates, not evidence of realism.

**Practical data collection.** Record or obtain redistributable dry sources at native rate with permission. Keep unmodified originals and a manifest of source, license/consent, instrument or patch, playing technique, sample rate, channel layout, gain, exact segment and SHA-256. Record pitch-control trajectories as small timestamped tables paired with audio. For an instrument VST that supports native pitch bend, freeze its sustained unbent note and separately render its own pitch bend with the same patch, fixed seed, note, velocity and pitch range. This is particularly valuable for an 808 and yields a cheap in-patch reference. For violin use the performed-slide reference above whenever available. Label synthesized fixtures honestly if a real player is unavailable. Separate tuning examples from later listening examples so the sound is not optimized for a single recording.

**The listening decision.** Prepare short aligned files at the same audition gain, with randomized A/B labels and a separate reference. Preserve unnormalized renders for diagnostics. Include Sampled and Natural intents in separate comparisons. First hear an exposed bend, then the same bend in a short arrangement. Ask the owner “Does it sound like the player slid? Where do you first hear the processor?” Preserve the exact time, source and words. Unblind afterward and change one identified mechanism at a time. If the owner says it sounds synthetic, the release stays open even if every numerical gate passes. A benchmark or developer preference cannot grant listening approval.

## Sources and reading map

1. J. Laroche and M. Dolson, *New phase-vocoder techniques for pitch-shifting, harmonizing and other exotic effects*, WASPAA 1999. Read the treatment of peaks, regions of influence and frequency translation. [Paper](https://labrosa.ee.columbia.edu/~dpwe/papers/LaroD99-pvoc.pdf)
2. J. Driedger and M. Müller, *A Review of Time-Scale Modification of Music Signals*, Applied Sciences, 2016. Method comparison and artifact mechanisms. [Paper](https://doi.org/10.3390/app6020057)
3. A. Röbel and X. Rodet, *Efficient spectral envelope estimation and its application to pitch shifting and envelope preservation*, DAFx-05. [Proceedings and paper](https://dafx.de/paper-archive/details/EDSTSaO17Gd_0LV03iwDfw)
4. J. Woodhouse, *On the “Bridge Hill” of the Violin*. Acoustic rationale for testing stationary body coloration. [Paper](https://euphonics.org/wp-content/uploads/2022/03/BridgeHill.pdf)
5. Steinberg, *Parameters and Automation*. Parameter units, gestures, controller communication and processor queues. [Developer portal](https://steinbergmedia.github.io/vst3_dev_portal/pages/Technical%2BDocumentation/Parameters%2BAutomation/Index.html)
6. Steinberg, *ProcessModes* and *RestartFlags*. [VST3 interfaces](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/namespaceSteinberg_1_1Vst.html)
7. Steinberg, *ProcessData* fields and audio block contract. [SDK reference](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/structSteinberg_1_1Vst_1_1ProcessData.html)
8. Steinberg, *Processing FAQ*. Bypass compensation, mode changes, buffer and thread constraints. [Developer portal](https://steinbergmedia.github.io/vst3_dev_portal/pages/FAQ/Processing.html)
9. Image-Line, *FL Studio Getting Started Manual*, automation clips and last-tweaked VST parameter workflow. Confirm exact current UI on FL Studio 25. [Manual](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/boxinstaller/WebContent/FLStudio20_GettingStartedManual.pdf)
10. Steinberg, *Cubase Operation Manual*, editing automation events. Verify Cubase 14 VST3 value presentation on a running host. [Manual](https://www.steinberg.help/api/khub/documents/IY00JfqsA0zBO_1Y~D~PHw/content)

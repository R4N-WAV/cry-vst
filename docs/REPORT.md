# Glide: engineering report (prototype 0.1.0)

**Status: a working prototype. The sound is not accepted.** Only the owner's listening can accept it. Every fixture so far is synthetic, and no DAW (FL Studio 25, Cubase 14) has been tested; see `HOST_CHECKS.md`. Treat "it sounds synthetic" as an open engineering issue until the owner says otherwise.

## What was built

| Part | Where |
|---|---|
| Pitch engine, project-owned C++ (proposed sample-varying kernel and frame-constant reference) | `engine/` |
| Render harness (CLI), offline WSOLA comparator | `harness/glide_render.cpp`, `harness/wsola_reference.cpp` |
| Engine tests (159 checks, incl. §7 reproduction) | `tests/test_main.cpp` |
| Synthetic fixtures with exact references | `tools/fixtures.py` → `fixtures/` |
| Comparison runner, metrics, summary | `tools/compare.py`, `tools/glide_metrics.py`, `tools/summarize.py` |
| VST3 plug-in (processor, controller, VSTGUI editor) | `plugin/source/` |
| In-process host harness on the built bundle; Linux editor smoke test | `plugin/tests/` |
| Listening pack builder; pack; answer key | `tools/make_listening_pack.py`, `listening/` |
| Windows cross-build toolchain; CI (MSVC on Windows, Linux) | `cmake/`, `.github/workflows/build.yml` |

No third-party pitch or time engine is in the signal path. The FFT is the project's own radix-2. The Steinberg VST3 SDK v3.8.1_build_84 (MIT) provides only plug-in, hosting and GUI infrastructure.

## Signal path as shipped (and departures from the brief)

- **Kernel (§4.1).** d_j[n+1] = d_j[n] + 2π(r[n]−1)f_j[n]/F. It is generated once per absolute sample per track (a phasor ring) and shared by every grain that covers that sample. r comes from the sample-accurate command at the output's performance sample.
- **Analysis (§4.2).**
  - Periodic sqrt-Hann window with constant overlap normalisation.
  - Peaks found on the channel *power sum*, with log-parabolic interpolation clamped to ±0.5 bin.
  - Phase-vocoder frequency estimate from the cross-channel resultant.
  - Gated, globally sorted one-to-one track matching, with slope prediction and one dormant frame.
  - Partition by energy minima with hard ownership; regions wider than 1 semitone are split, because of the (1−r)e error in §4.1.
  - Leftover bins go to persistent 1/6-octave band tracks.
- **Departure: DC and Nyquist** are attached to the adjacent region rather than left untranslated. Without this the §7 probe measured −48 dB instead of −75 dB. With it, the brief's numbers reproduce exactly: −75.11 / −74.90 / −74.98 dB.
- **Profiles (departure from the starting 2048/256).** Chosen by measurement, not by largest N:
  - Online: 2048/512.
  - Max: 4096/512, doubled above about 67 kHz.
  - The 808 held-pitch error against its reference was up to 25 cents at N=2048 and at most 1.2 cents at N=4096.
- **Latency.** Derived from the scheduling as L = 3N/2 − 1, i.e. 6143 samples for Max. Both profiles report the Max latency, with Online padded (§6), so switching keeps alignment. This was proven with impulses and random block partitions.
- **Edges (§4.3).** Smooth destination tapers near 0 Hz and Nyquist, measured against the source bin. 2× oversampled synthesis was **not** implemented or compared (open).
- **Newborn tracks (§4.3).**
  - A newborn inherits d from the track that owned its bin in the previous frame; with no owner it starts coherent at 2πfΦ.
  - This cut extra 808 onset frames from 24 to 3.
  - Onset-triggered re-anchoring was implemented and measured. It made the 808 LF hole worse (−12 dB), so it ships **off**.
- **Return to zero (§4.4).**
  - Policy (ii): after r has been exactly 1 for 150 ms, d unwinds by the shortest wrapped path at ≤5 cents (band tracks at least 2 Hz).
  - Frames that are entirely identity output exact delayed dry, so startup and settled unity null exactly.
  - Brief crossings of zero get no correction and there is no dead band.
- **Timbre (§5).**
  - Implemented as specified: regularised banded fit, 6 knots/octave, λ = 0.01, ε = 1e‑3, ±6 dB clamp, triangular half-octave confidence, W_ref 0.15.
  - The sign was verified on the fixed-resonance fixture.
  - **Natural only partly reaches its target** (3.90 → 3.32 dB harmonic distance on the exact resonant-string test). The cause is resonances narrower than the harmonic spacing, which one note's envelope cannot resolve. It is labelled *experimental*, and Sampled is the default.
- **Real time, export, audition (§6).**
  - Online, Max audition and offline export are implemented.
  - kOffline forces Max regardless of the selection; prefetch keeps the user's selection.
  - A quality switch warms the new engine from retained history and crossfades over 20 ms. Bypass is delayed dry with a 10 ms crossfade.
  - An overload status appears when a block uses more than 90% of its budget.
  - The captured-phrase audition fallback was **not** implemented, because Max ran faster than real time here (next table). Whether it is needed depends on the owner's PC.
- **Host path (§3, §9).**
  - Native VST3 processor; IParamValueQueue points go straight into a sample-accurate lane.
  - Pitch is continuous over ±24 st, normalised u = (p+24)/48, displayed `+7.00 st` and never `-0.00`. It parses `st`, `c`/`cents` and comma decimals.
  - Stable IDs: Pitch 0, Timbre 1, Mode 2, Bypass 3, Quality 4.
  - DAW and DRAW feed one command curve and are never summed. DRAW is a beat-synced curve with hold/linear/curved segments, loop length, snapping and numeric entry. It holds while stopped and uses a documented local clock if the host gives no position.

## CPU (single core, this container, one render at a time, includes identity frames)

| fixture | Online (2048/512) | Max (4096/512) |
|---|---|---|
| violin_up3 (mono) | 0.30× real time | 0.50× |
| flute_up (mono) | 0.31× | 0.63× |
| bass808_up (mono) | 0.08× | 0.17× |
| stereo_guard (dense stereo pad) | 0.41× | 0.89× |

Max on dense stereo material is close to one core here. Desktop CPUs are typically faster, but this still has to be measured on the owner's PC. The FFT (54% of the time) and per-region synthesis (35%) dominate, and further optimisation should wait for listening results, as the brief says.

## Which algorithm won each measured comparison

The full per-fixture tables are in `RESULTS_TABLES.md`. Candidates, all at offline quality:
- **sv**: the proposed sample-varying kernel.
- **fc**: the frame-constant phase-coherent reference, same analysis.
- **wsola**: a time-domain comparator.

- **Proposed vs frame-constant: the proposed kernel wins on every fixture for band-energy distance**, e.g. violin_up3 1.87 vs 2.92 dB, flute_up 2.61 vs 4.30 dB, the 808 sub/LF hole −3.7 vs −4.3 dB, and 808_down onset frames 3 vs 16. Held pitch is a tie, both within about 1 cent.
- **Spectral vs WSOLA on pitch: the spectral kernels win.** Their held-pitch error is 0.0–1.2 cents on every fixture except the input that already has its own portamento (chirp_input: 5.9 cents, WSOLA 11.5). WSOLA's is 1.2–20 cents (bass808_up 20 cents; violin 1.2–3.9 cents; pure sine 16 cents against ground truth).
- **Spectral vs WSOLA on band-energy distance: WSOLA usually wins, mostly by small margins.** Examples: violin_up3 1.77 vs 1.87 dB, flute_up 2.46 vs 2.61 dB, guitar 0.36 vs 0.60 dB. Outright row wins across everything: wsola 18, sv 7, fc 5. Most of WSOLA's wins are band distance; most of sv's are pitch and 808 LF behaviour.
- **808 (the difficult bass case): mixed.**
  - bass808_up: sv is far better on the LF hole (−3.7 vs −14.0 dB) and on held pitch.
  - bass808_down: WSOLA has a shallower hole (−5.4 vs −7.2 dB) and fewer extra onsets (1 vs 3).
- **Online vs Max:** close on violin and flute. Much worse on the 808: held-pitch error against the reference is 15–25 cents at Online vs ≤1.2 at Max. Live 808 monitoring at Online is audibly off-pitch on sustained sub notes; use Max audition for 808 work.
- **Natural vs Sampled:** see the timbre table in `RESULTS_TABLES.md`. Natural moves toward its ideal on the resonant string, but on the violins both settings are about equally far (2.3–2.5 dB) from the natural ideal.

What the numbers do **not** settle (needs listening):
- Whether WSOLA's slightly better band match is audible next to its pitch errors and 808 holes. WSOLA here is an offline laboratory comparator, not a streaming implementation.
- Whether Max's 808 attack still pre-echoes or smears. Pre-echo before re-triggers is a known open issue; listen to items 07/08 at 1.4 s.
- Whether any candidate "sounds like the player slid". That is the only acceptance criterion.

## Verification run (observed)

| Check | Linux (this container) | Windows x64 (GitHub runner, MSVC 19.52) |
|---|---|---|
| Engine tests `glide_tests` | 159 passed, 0 failed | 159 passed, 0 failed |
| Steinberg SDK validator | 47 passed, 0 failed | 47 passed, 0 failed |
| In-process host harness `glide_hosttest` | all passed | all passed |
| Editor smoke test (Xvfb, open/close ×2, handlers released) | passed | n/a |
| Windows bundle cross-built with mingw-w64 (exports `GetPluginFactory`/`InitDll`/`ExitDll`, system DLLs only) | built, **not run** (wine failed in this container) | n/a |

What the host harness covers:
- interior offsets 7/31 reach the engine at their samples;
- 1024-sample vs random 1–1024 partitions are bit-identical;
- Max audition equals offline export bit-exactly, and Online is never used for export;
- state round trip, display and parsing; garbage state rejected;
- mono with bypass equals delayed dry;
- **DAW vs DRAW on the same trajectory agree to 1.8e‑12**;
- DRAW follows a seek in the next block and holds while stopped;
- mode switches at interior offsets match a DAW step bit-exactly.

## Open issues

1. Owner listening has not happened. The pack is in `listening/`.
2. There is no real recorded violin slide, flute or 808 in-patch reference from an actual VST. Every fixture is synthetic.
3. The FL Studio 25 and Cubase 14 checks are pending (`HOST_CHECKS.md`).
4. 808 at Online is off-pitch on sustained sub notes, and 808 attacks pre-echo around re-triggers.
5. Natural timbre is experimental, with only a partial measured benefit.
6. 2× oversampled synthesis and the captured-phrase audition fallback are not implemented.
7. Latency is 128 ms. Fine for mixing; heavy for live tracking through the plug-in.
8. The editor has only been opened on Linux/X11 (screenshots in `docs/screenshots/`). On Windows it is built and validated but has not been opened.
9. The listening pack has exposed bends only; the brief's second step, the same bend inside a short arrangement (§10), is not prepared.

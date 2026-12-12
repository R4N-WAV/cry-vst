---
title: Cry — Baseline engineering brief
subtitle: R4N · automation-driven pitch shifter (engine "Glide") · repo cry-vst · audited commit 08a6bbb (claude/hopeful-planck-5msaoa) · source version 1.6.0 · PDF r1 · 2026-12-11
status: PARTIAL — no FL Studio run, no listening verdict; two diverging branch lineages
footer: Cry_Baseline_1.6.0_08a6bbb · R4N plugin baseline audit
---

## Producer summary (one page)

**What it is.** Cry is a Windows VST3 pitch shifter in a small rendered "hardware" panel:
- **PITCH**: ±12 semitones, continuous, sample-accurate host automation.
- **FORMANT**: FOLLOW / HOLD.
- **MIX**: trim screw.
- **IN/OUT**.

It is meant to be *driven by automation*: the musician draws a pitch lane in the DAW (bends, scoops, slides), and Cry follows it.

**The pitch-shifting core is project code.** The engine (`engine/src/spectral_engine.cpp`, 1584 lines) is a *phase-coherent peak-region frequency-translation* shifter:
- STFT 2048 / hop 256.
- Up to 96 tracked spectral peaks, each owning a region.
- Each region is phase-rotated sample by sample along the pitch ratio r[n].
- A timbre law moves or holds the spectral envelope.
- Synthesis is shared.

It belongs to the published family of Laroche–Dolson peak-locked phase-vocoder shifting, which the code cites as its comparator, with substantial project-specific extensions. No third-party DSP library is linked. It uses the Steinberg VST3 SDK 3.8.1 + VSTGUI directly, **not JUCE**.

**Verified on this build (Linux, same source).**
- Engine suites: 165 + 50 + 62 checks pass.
- Steinberg validator: 47/47.
- The editor opens through the SDK hosting classes (screenshots below).
- The pitch trajectory follows an automation curve within **≤3 cents** for a 0 → +7 st ramp, a hold and a step to −5 st (both Online and Max quality).
- Latency is **6167 samples (128 ms @ 48 kHz)** and the tail is 66 191 samples (project report).

**Main findings.**

| Area | Finding | Severity | Recommendation |
|---|---|---|---|
| Repo state | **Two lineages.** `hopeful-planck` holds the v1.6.0 engine; the default branch `admiring-wright` holds v1.0.0 plus a listening test (d62fbb0) that is not in v1.6.0. The launcher manifest's latest is **1.1.0 beta**; v1.6.0 is a GitHub pre-release with **no R4N manifest**. | **High** (what's installed is ambiguous) | Pick the line of record. Merge the listening material. Publish a manifest for the version in use. |
| Engine | Strong, heavily tested custom engine. The project's own v1.6.0 report records an **unresolved quality defect**: the `maxPeaks = 96` cap makes dense harmonic combs inharmonic (22 dB error on a synthetic comb). | Medium | **Tune**: test 128–160 peaks against CPU once the CPU work below is done. |
| Real-time | At 64-sample buffers, dense material **misses the callback deadline every frame** (933 misses / 10 s): each hop's synthesis lands in one callback. The fix needs work spread over the hop (an architectural change). | **High** for low-latency use | Replace this stage (spread synthesis over the hop). Until then, recommend buffers of 512+. |
| Engine | **Undocumented "private voicing"** after the shifter: odd-order saturation, a **tape echo at 1/16 of host tempo** (−36 dB), and a width stage set to 0. | Medium (honesty / predictability) | Decide: document, expose or remove. |

<div class="pagebreak"></div>

## 1. Identity and version ledger

| Item | Value | Source |
|---|---|---|
| Public name / descriptor | Cry — "advanced pitch shifter" (VST3 sub-category Fx\|Pitch Shift) | `README.md`; `glide_entry.cpp:7-12` |
| Internal names | CMake project **Glide**; engine namespace `glide`; repo `cry-vst`; launcher ID `r4n.cry` | `CMakeLists.txt:5`, manifest |
| Repo / branch / commit | R4N-WAV/cry-vst · `claude/hopeful-planck-5msaoa` · **08a6bbb** (2026-12-07). 54 commits, 2026-12-04 → 12-07. | git |
| Lineages | Common base 86d4217 (v1.0 installer). **A:** `admiring-wright` (repo default) = v1.0.0 + d62fbb0 "listening test". **B:** `beautiful-cannon` → `confident-ritchie` → `hopeful-planck` = v1.1 → v1.5 → v1.6. `clever-knuth` = v1.1 + release tooling. | `git merge-base`, branch heads |
| Dirty | Clean (`git archive`) | – |
| Format / OS | VST3, Windows x64 (MSVC CI + mingw cross-build); Linux build for tests only | `build.yml`, `plugin/mingw` |
| Tested here | Linux x86_64, GCC, VST3 SDK v3.8.1_build_84 + VSTGUI; validator; glide_uishot (SDK host classes); glide_render (engine). **No DAW.** | this audit |
| Source-declared version | **1.6.0** (`VERSION` file → `cry_version.h`) | `VERSION` |
| Built binary here | 1.6.0 (`GLIDE_VERSION_STR`) | build |
| Published | v1.6.0 **pre-release**, installer only, sha256 7aa3b29c…, built from e277d1f (docs-only difference to 08a6bbb). v1.1.0 pre-release has the latest **launcher manifest** (`r4n.cry` 1.1.0, beta, 28f5947). v1.0.0 release from d62fbb0 (lineage A). | GitHub releases; `docs/v1.6.0/HOST_CHECKS.md` |
| Installed / FL version | **Unknown**. All FL checks in HOST_CHECKS.md are marked PENDING. | – |
| Engine revision | Tracked with the product version (v1.1.0 shared synthesis, v1.5.0 settled-unity path, v1.6.0 CPU work and voicing rebalance) | git, `docs/v1.*` |
| UI design number | **v5.3** (mockup renders "Cry UI mockup v5.3", c3d85a3) and 4 themes. Tracked. | git |
| Baseline screenshot ID | CRY-B1-follow / -hold (audit reference) | – |
| PDF revision | r1 | – |

**Discrepancy.** The README title says 1.5.0, while VERSION and the binary say 1.6.0.

## 2. What the musician does

**Example.**
1. Insert Cry on a vocal or instrument track in FL Studio.
2. Right-click PITCH → *Create automation clip*.
3. Draw a bend, e.g. hold 0 st, ramp to +7 st over a beat, then step to −5 st.
4. Choose FORMANT = HOLD to keep the body or FOLLOW for the "transposed" character.
5. Optionally trim MIX.
6. Render. Offline export always uses the *Max* engine path (`setOffline`). FL compensates the 128 ms latency.

| Control (VST3 param ID) | Range | Default | Exercised |
|---|---|---|---|
| PITCH (0) | −12…+12 st, continuous; cent-exact entry | 0.00 | yes (curve) |
| FORMANT (1) | FOLLOW (Sampled timbre) / HOLD (Natural) | FOLLOW | engine tests |
| IN/OUT (3, host bypass) | latency kept | IN | validator, harness |
| MIX (5, added in v1.5.0) | 0–100 % dry/wet | 100 % | engine tests |
| read-only: current pitch (100), status bits (101) | – | – | – |

Engine features *not exposed* in Cry: DRAW mode (curve locked to song position), the Online/Max quality switch, WSOLA comparator, Timbre slider. There are no presets and no MIDI.

## 3. What it was built on

| Layer | What | Evidence |
|---|---|---|
| Language | C++17/20 | `CMakeLists.txt` |
| Plugin SDK | **Steinberg VST3 SDK v3.8.1_build_84** (MIT since 2025) + **VSTGUI** editor. No JUCE. | `plugin/CMakeLists.txt:1-28`, `build.yml:8` |
| Engine | `engine/` (glide): own FFT, spectral engine, input alignment, output guard, voicing, DRAW curve | `engine/src/*` |
| UI art | Blender (Cycles) scene `ui/src/scene.py` → packed bitmaps; 4 themes | `README.md`, `ui/` |
| Installer | NSIS 3 (`installer/cry.nsi`) | – |

```
git clone --recursive --branch v3.8.1_build_84 https://github.com/steinbergmedia/vst3sdk deps/vst3sdk
cmake -S src/cry-vst -B build/cry-vst -G Ninja -DCMAKE_BUILD_TYPE=Release -DGLIDE_BUILD_PLUGIN=ON \
      -DGLIDE_WITH_EDITOR=ON -DGLIDE_VST3_SDK=deps/vst3sdk && cmake --build build/cry-vst   # ok
glide_tests       # 165 checks passed, 0 failed
cry_tests_v150    # 50 passed;   cry_tests_v160  # 62 passed
validator Cry.vst3                     # 47 tests passed, 0 failed (1 info: Bypass string "Off" round-trip)
glide_uishot Cry.vst3 4  (xvfb, CRY_SHOT_*)  # 2 screenshots
tools/cry_measure.py → glide_render --curve … --quality {online,max}
```

## 4. Signal path and ownership

```dot
digraph G { rankdir=TB; nodesep=0.3; ranksep=0.28; node [shape=box, style="rounded,filled", fillcolor="#e8eefb", fontname="DejaVu Sans", fontsize=11]; edge [fontname="DejaVu Sans", fontsize=9];
in [label="Host input (VST3 process, double/float)", fillcolor="#e8e8e8"];
auto [label="Parameter queues (sample-accurate) → pitch r[n] per input sample; FORMANT; MIX; bypass", fillcolor="#f7efe0"];
align [label="input_align: stereo input repair (default Preserve)"];
gp [label="GlideProcessor: Online or Max engine (offline export forces Max); warm-up + crossfade on switch; settled-unity dry route at exactly 0 st"];
pk [label="Spectral engine: STFT 2048 / hop 256; peak picking and tracking (≤ 96 peaks); region partition"];
tr [label="Per-region translation: d_j[n+1] = d_j[n] + 2π/F (r[n]−1) f_j; handover phase for newborn peaks; onset re-anchoring"];
tl [label="Timbre law: G = exp(e(r·f) − e(f)); FOLLOW vs HOLD (body envelope through peaks, tilt removed)"];
syn [label="Shared synthesis: Chebyshev phase series, one IFFT per term, piecewise split for fast bends; exact per-region fallback"];
guard [label="output_guard: finiteness/level check of every block; all outputs written"];
voi [label="Private voicing (no controls): odd saturation 4× OS · tape return 1/16 note @ host tempo · width (0 in 1.6.0)", fillcolor="#f7dcdc"];
mix [label="MIX dry/wet (dry delayed by latency 6167) · IN/OUT", fillcolor="#f7efe0"];
out [label="Host output", fillcolor="#e8e8e8"];
in -> align -> gp -> pk -> tr -> tl -> syn -> guard -> voi -> mix -> out; auto -> gp [color="#a33"]; auto -> tr [color="#a33", label=" r[n]"]; auto -> mix [color="#a33"]; in -> mix [style=dashed, label=" dry"];
}
```
<p class="foot">Figure 1 — Traced from <code>plugin/source/glide_vst_processor.cpp</code> (process, getLatencySamples L94, setupProcessing L59), <code>engine/src/glide_processor.cpp</code> (processChunk L205-347, switchTo L127-154) and <code>engine/include/glide/spectral_engine.h</code> (design comments L1-123). Red edges are control.</p>

| Stage | Role | File / symbol | Implementation | Provenance | Confidence |
|---|---|---|---|---|---|
| VST3 wrapper | params, state v2 (v1 migration), bus, bypass | `glide_vst_processor.cpp`, `glide_vst_controller.cpp`, `glide_state.cpp` | Steinberg SDK classes | Framework primitive | High |
| Automation → r[n] | pitch trajectory | `automation.cpp`, `pitch_math.h` | native sample-accurate queue, semitones → ratio per sample | Custom | High; verified ≤3 cents |
| Input repair | stereo phase repair | `input_align.cpp` | project algorithm (default Preserve = off) | Project-specific | Medium |
| FFT | transforms | `fft.cpp` | own radix FFT (SSE2 stage pairs, fused bit reversal) | Custom (textbook) | High |
| **Pitch core** | shift | `spectral_engine.cpp` | Peak-region phase-coherent translation. The concept is from Laroche & Dolson (1999) peak-locked vocoders (cited as the "FrameConstant" comparator). The per-sample phase law, handover, onset re-anchoring and shared Chebyshev synthesis are project extensions. | **Project-specific algorithm on a published method** | High (code + comments) |
| Formant / timbre | FOLLOW / HOLD | `spectral_engine.cpp` timbre law | Envelope through reliable peaks, tilt removed (v1.5.0) | Project-specific | High (code); listening pending |
| Output guard | safety | `output_guard.cpp` | per-block validation, fallback | Custom | High |
| Voicing | colour | `voicing.cpp` | tanh odd law (level-normalised), tempo-synced tape echo, width | Custom; **undisclosed to users** | High |
| Comparator (harness only) | reference | `harness/wsola_reference.cpp` | WSOLA, not shipped | Custom, test-only | High |

**Latency and offline.**
- Both qualities report 6167 samples (Online is padded to match).
- `processMode == kOffline` selects Max quality.
- At exactly 0 st a "settled-unity" path passes the input bit-exact (verified in the v1.6.0 report).

## 5. Actual UI

<figure><img src="../out/Cry/shots/cry_follow_p7.png" style="max-width:90%"><figcaption>Figure 2 — Editor opened by <b>glide_uishot</b>, which loads Cry.vst3 through the VST3 SDK hosting classes into a bare X11 window. It is not a DAW. Linux build of 08a6bbb, VSTGUI, xvfb, 100 % scale (580×200). State: PITCH +7 st, FORMANT FOLLOW, IN (LED lit), default theme. Audit ID CRY-B1-follow.</figcaption></figure>

<figure><img src="../out/Cry/shots/cry_hold_m5_out.png" style="max-width:90%"><figcaption>Figure 3 — Same harness: PITCH −5 st, FORMANT HOLD requested, OUT (LED dark). The lever looks the same as in Figure 2 at this size. The harness requests HOLD through <code>CRY_SHOT_FORMANT=1</code>, but the image cannot confirm the lever moved. Audit ID CRY-B1-hold.</figcaption></figure>

**Not shown here:** the right-click host menu, cent-exact entry, Windows display scaling 100–200 %, and the 4 themes. Project captures exist in `docs/v1.6.0/ui/` (scale100…200.png) but are not re-verified here.

**Capture steps (FL Studio).** Install v1.6.0. Insert Cry on a vocal and capture it at FL plugin scaling 100 % and 150 %. Capture the PITCH right-click menu and the automation clip with a drawn bend.

## 6. Engineering status

| Topic | Status | Evidence |
|---|---|---|
| State | Versioned binary state v2 (v1 migrates; MIX defaults to 1). Validates ranges and finiteness. | `glide_state.h/.cpp` |
| Identity | Processor FUID `2A29481B-14F54E1B-961C794C-9C51CAC0`; controller `F36A1251-…`; name "Cry"; vendor R4N | `glide_ids.h:11-12` |
| Latency / tail | 6167 / 66 191 samples at 44.1/48 kHz | README; v1.6.0 REPORT §7 |
| Real-time | 512-sample blocks: p99 up to 53 % of the deadline, 0 misses. **64 samples: up to 933 misses / 10 s on dense material.** | project bench `docs/v1.6.0/bench_ab_*.tsv` (not re-run here) |
| Offline | Max quality forced | `glide_vst_processor.cpp:59` |
| Tests | 277 engine checks pass; validator 47/47 (here). CI also runs soak, exposure, hosttest, mingw cross-build. | `out/Cry/*.log` |
| Throughput (here) | glide_render, 5 s mono tone: Online 0.14 s, Max 0.23 s wall (this container) | `out/Cry/cry_measure.json` |
| Validator note | Bypass param (id 3): `getParamValueByString("Off")` fails for its own string (info level) | `out/Cry/validator.log` |

<figure><img src="../out/Cry/cry_pitch.png"><figcaption>Figure 4 — Pitch trajectory of the output (autocorrelation f0, 10 ms hop) against the automation curve. Engine harness <code>glide_render</code>, 48 kHz, 220 Hz six-harmonic tone. Max error: 1.6 cents steady at 0, 1.5 during the ramp, 0.7 at +7, 3.0 after the step to −5.</figcaption></figure>

**Rename must preserve.**
- Processor and controller FUIDs. They identify the plugin in every FL project.
- Parameter IDs 0, 1, 3, 5, 100, 101.
- State versions 1 and 2.
- `Cry.vst3` install path handling in NSIS (in-place replace).
- Launcher ID `r4n.cry`.

The CMake project name "Glide" is internal and can stay.

## 7. Decision page

| Track | Finding | Severity | Next action |
|---|---|---|---|
| **Naming** | Product "Cry", engine and project "Glide", repo "cry-vst". The version line is split across branches and releases. | High (process) | Choose the branch of record. Publish a 1.6.0 manifest or roll back the launcher. |
| **UI** | Finished v5.3 rendered panel, 4 themes; harness capture OK. | Info | Keep; complete the FL scaling checks (HOST_CHECKS §B). |
| **Engine — pitch core** | Accurate trajectory following (verified). Known comb defect from the peak cap. | Medium | **Tune** (peak cap) after the CPU work. |
| **Engine — scheduling** | Deadline misses at small buffers: a reproducible limitation (project bench). | High | **Replace the specific stage**: spread per-hop synthesis across callbacks. The narrower alternative (raise the minimum buffer, document it) is already possible today. Acceptance: 0 misses / 10 s at 64 samples on the violin-sweep fixture, with first-bend tests unchanged. |
| **Engine — voicing** | Hidden tempo-synced echo and saturation. | Medium | Owner decision. |

**FL Studio listening test (≈15 min).**
1. Vocal phrase with an automation clip: 0 → +7 st over one beat, hold, step to −5. Compare FOLLOW vs HOLD.
2. Same at MIX 50 %: is there phasing against the dry signal?
3. Set FL's buffer to 64 samples, then 512. Listen for crackles.
4. Bypass at 0 st: is it identical?
5. Render offline and compare with real-time playback.
6. On a sustained dense pad (many partials) at +5 st: does it sound inharmonic or metallic (the peak-cap defect)?
7. Listen to the tail: is the tape echo at 1/16 audible?

**Pending owner decisions.**
1. Branch and release of record (1.6.0 vs 1.1.0 vs 1.0.0).
2. Keep, expose or remove the private voicing.
3. Accept the 128 ms latency.
4. Priority of the 64-sample real-time fix vs the peak-cap quality fix.
5. Sign-off on the v1.6.0 owner audition list (`listening/v1.6.0/`).

## 8. Evidence index

| Claim | Evidence (08a6bbb) | Kind |
|---|---|---|
| Pitch core is a project peak-region translator | `engine/include/glide/spectral_engine.h:1-123`; `engine/src/spectral_engine.cpp` | Verified (code) |
| No JUCE; VST3 SDK 3.8.1 + VSTGUI | `plugin/CMakeLists.txt`, `build.yml:8` | Verified |
| Tests and validator pass | `work/out/Cry/{glide_tests,cry_tests_v150,cry_tests_v160,validator}.log` | Verified (Linux) |
| Trajectory ≤3 cents | `work/out/Cry/cry_measure.json`, `tools/cry_measure.py` | Verified (engine harness, not the VST3 path) |
| Latency 6167 / tail 66 191 | README; `docs/v1.6.0/REPORT.md` §7 | Project-reported; consistent with the code |
| 64-sample deadline misses | `docs/v1.6.0/REPORT.md` §7, `bench_ab_*.tsv` | Project-reported, not re-run |
| maxPeaks defect | `docs/v1.6.0/REPORT.md` §5; `spectral_engine.h:34` | Project-reported + code |
| Private voicing | `engine/include/glide/voicing.h:1-35`; REPORT §6 | Verified (code) |
| Lineage split / manifests | `git merge-base`; GitHub releases; `work/releases/cry-vst-manifest.json` | Verified |
| FL behaviour, listening | `docs/v1.6.0/HOST_CHECKS.md` (all PENDING) | Unknown |

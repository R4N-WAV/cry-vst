# Cry v1.6.0: release report (candidate, awaiting owner listening and FL host checks)

Everything here was measured in the Linux build container (GCC 13.3, Xeon 2.3 GHz, 4 cores) with the
SDK hosting harnesses. **Nothing was observed in FL Studio or on the owner's PC.** The shipping Windows
binary is built by CI (MSVC); its hash is not known here. Three groups are kept apart below:
**verified** (measured on the candidate), **host-limited** (works in our harness, depends on FL), and
**listening** (needs the owner's ears).

## Identity

| Item | Value |
|---|---|
| Baseline | v1.5.0 = `5016c0be7efad72ee48e055144ff8257b7ebe9e0`; Linux Cry.so sha256 `f2473d2d6e784ba7676f2b21422516a8ac655caf49797b3183e86dab01a729f1` |
| Candidate code | branch `claude/hopeful-planck-5msaoa`, commit `4499d0514a5a65db38eff42cfb3720fe73f24a12` (plus docs/listening commit after it) |
| Linux test bundle | `build-plugin/VST3/Release/Cry.vst3` (here `/home/user/bp160/VST3/Release/Cry.vst3`), Cry.so sha256 `1ce16e278de00e60db2e643c5f9b9cf59a3b114b3a437b5023c6a2126feace0d` |
| Windows installable | CI job `windows-msvc` → `Cry.vst3` and `Cry-v1.6.0-Windows-x64-Setup.exe`; install path `C:\Program Files\Common Files\VST3\Cry.vst3` (record sha256 in HOST_CHECKS §0) |
| Versions | `VERSION` = 1.6.0 is the single source: factory class versions, controller, moduleinfo.json and installer all read 1.6.0 (hosttest identity checks) |
| IDs | class IDs, controller ID, parameter IDs 0/1/3/5/100/101 unchanged; Pitch still continuous (stepCount 0, default 0.5) |

## Test commands and results (all on the candidate)

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && ninja -C build
build/glide_tests            # 165 passed, 0 failed
build/cry_tests_v150         # 50 passed, 0 failed  (v1.5.0 contract; width/echo tests parameterised)
build/cry_tests_v160         # 62 passed, 0 failed  (semitones, phase, input repair)
cmake -S . -B build-plugin -G Ninja -DCMAKE_BUILD_TYPE=Release -DGLIDE_BUILD_PLUGIN=ON -DGLIDE_VST3_SDK=<sdk>
build-plugin/bin/Release/validator build-plugin/VST3/Release/Cry.vst3        # 47 passed, 0 failed
build-plugin/bin/Release/glide_hosttest build-plugin/VST3/Release/Cry.vst3   # ALL PASSED (65 checks)
xvfb-run -a build-plugin/bin/Release/cry_uitest build-plugin/VST3/Release/Cry.vst3                 # ALL PASSED (41)
xvfb-run -a build-plugin/bin/Release/cry_uitest build-plugin/VST3/Release/Cry.vst3 --no-host-menu  # ALL PASSED
tools/bench_matrix.sh build/cry_bench 3 > bench.tsv
```

The validator prints one pre-existing *Info* (not a failure): the In/Out string "Off" does not parse back.

## 1 · Baseline (frozen)

`docs/v1.6.0/bench_v150.tsv` and the A/B tables below. FL project, FL renders and FL dialogs could not be
captured here (HOST_CHECKS §B).

## 2 · Semitones from mouse to render — **verified** (FL surface: host-limited)

- One canonical conversion `plugin/source/cry_pitch_text.h`: n = (p + 12)/24. Typed `-2`, `−2` (U+2212),
  `–2`, `-2 st`, `-200 c` → wire **5/12 exactly**; display `-2.00 st`; never `-0.00`.
- All **2,401** cent values round-trip text → wire → text with zero mismatches; rejects junk, two
  separators, non-finite, exponent, out-of-range (with the hint "Pitch range is -12.00 to +12.00 st").
- Real binary (hosttest): ParameterInfo units `st`, plain ↔ normalized, 220 Hz at typed −2 st renders
  **195.998 Hz** (measured 195.9979).
- Right-click on PITCH: the host's own menu (FL's automation commands untouched) gains
  "Type pitch in semitones…", "Copy X st as clip value %" and "… 0-1". Hosts without a menu get the same
  items locally. Return on the focused knob also opens entry. uitest: Type → `-2` Return = 1 begin /
  1 perform / 1 end at 5/12; copy changes nothing. A transient readout under the knob shows the value
  (and the lane % after typing).
- Fixed a v1.5.0 bug: the text field's tag −100 reached the host as `beginEdit(4294967196)`.
- Host-limited: FL's own clip/point dialogs stay host-owned (no interception). Fallback: the copied lane
  value (e.g. −2 st = 41.666667 %) is typed into FL's point. Needs FL confirmation (HOST_CHECKS §S).

## 3 · Phase — **verified**

- Unity at Pitch 0, both qualities, shipping voicing on: impulse lands exactly at the reported latency
  (**6,167 samples = 128.48 ms**), amplitude 1, nothing else; 20 Hz–20 kHz sweep nulls **exactly (0.0)**
  at MIX 0 / 50 / 100 %. Side-only (R = −L) and hard-left sources pass untouched.
- Through the shifter (+7 / −5 st, pitch-only): identical channels stay identical (0.0), inverted pairs
  stay inverted (≤ 8e-9), L-only leaves R at −310 dB, a −6 dB pan stays −6.021 dB; voicing is
  channel-symmetric (0.0).
- Characteristic (documented, not a Cry offset): an interchannel delay τ becomes τ/r (12 → 8 samples at
  +7 st, 12 → 16 at −5 st) because each partial keeps its interchannel phase and therefore its mono-fold
  loss (−0.61 → −0.49 dB at +7 st, −0.60 dB at −5 st).
- **Input repair** (optional, default **Preserve**; 1.5.0 states load as Preserve; state v3): IN/OUT
  right-click → "Check stereo input alignment…" → proposal → "Apply input repair: R 0.146 ms (7 samples)
  late, R polarity inverted" / "Reset input to Preserve". Estimator per Data Pack §3 (GCC-PHAT on 2/3 of a
  0.9 s capture, coherence > 0.9, broadband, runner-up < 0.7, ≥ 4 consistent windows, held-out ≥ 12 dB),
  off the audio thread. Abstains on: identical channels, periodic tone, hard pan, unrelated L/R, a
  fractional 3.5-sample offset (only +5.7 dB), noisy channels. Applied: integer lag + polarity on the wet
  input only, no added latency, 20 ms complementary fades; MIX 0 and bypass stay the original exactly;
  bit-identical recall after reload.

## 4 · Hold / Follow — **verified on fixtures**, listening pending

Wiring was correct; the defect was the envelope estimator: v1.5.0 kept peaks within 30 dB of the frame's
strongest, which drops the upper formants of rolled-off sources, so Hold ≈ Follow. v1.6.0: 60 dB range
with a 20 dB valley-depth prominence test, correction cap 15 dB with a 3 dB soft knee.

| Fixture | v1.5.0 | v1.6.0 |
|---|---|---|
| Sung /a/ 120 Hz: fraction of the true envelope change Hold restores | 0.13–0.22 | 0.56–0.76 |
| Sung /a/ 220 Hz | 0.07–0.20 | 0.64–0.81 |
| Resonant string | 0.61 | 0.88 |
| Dual-template comb (`tools/formant_fixture.py`): Hold error vs stationary template | – | 1.0–1.4 dB (target < 2) |
| Hold−Follow contrast vs expected 5–7 dB | – | 4.4–6.1 dB |

A4 violin fixtures carry ~1 dB of envelope information: slope 0–0.13, no false correction. Follow unchanged.

## 5 · Pitch quality — **defect identified, not changed**

The demonstrated bottleneck is the `maxPeaks = 96` cap: dense harmonic combs drop partials into band
regions (inharmonic output; 22 dB error on a dense synthetic comb, 0.02 dB with 256 peaks). Raising it
costs +53 % CPU at 160 peaks and changes realistic fixtures by ≤ 0.15 dB, so it was **not** shipped in a
release whose CPU target is also open. No second shifter was added.

## 6 · Private voicing — **verified** (measured at +7 st, isolated contribution re pitched signal)

| Stage | v1.5.0 | v1.6.0 |
|---|---|---|
| Width | +0.12 dB side gain (+0.04 dB S/M measured) | **0** (exactly neutral) |
| Tape return (1/16 at host tempo, feedback 0.5 unchanged) | −48 dB return, −53.7 dB contribution | −30 dB return, **−35.8 dB** |
| Saturation | fixed k, a0 0.012 (also at Pitch 0), ≈ −52 dB | level-normalised odd law, 0.10·u, off at Pitch 0, −36…−38 dB |

Saturation: 15 kHz tone → alias at 3 kHz −130.7 dBFS; 808 band changes −0.2 dB (20–100 Hz) and
−0.17…−0.32 dB elsewhere (slight compression, no treble lift). Stems: `listening/v1.6.0/stems_test_only/`.

## 7 · CPU — **partly met**

Arithmetic-equivalent changes only (4 reference renders bit-identical before/after): tracking window
prefilter before `log2`, Z-spectrum touched-range packing/clearing, term-major accumulation, FFT bit
reversal fused with the first two stages and SSE2 stage pairs. Instructions (violin sweep, Hold, 3 s):
7.95 G → 6.15 G (−23 %). Wall clock, % of the callback deadline at 48 kHz, Max engine, median of two
3-run matrices per build run back to back (`bench_ab_*.tsv`):

| Case | Block | v1.5.0 p50 | v1.6.0 p50 | Δ p50 | v1.5.0 p99 | v1.6.0 p99 | Δ p99 | misses/10 s v1.5.0 → v1.6.0 |
|---|---|---|---|---|---|---|---|---|
| violin sweep / Follow | 512 | 31.1 | 26.5 | −15 % | 47.1 | 38.8 | −18 % | 0 → 0 |
| violin sweep / Follow | 64 | 2.0 | 2.2 | +12 % | 310.6 | 253.9 | −18 % | 933 → 933 |
| violin sweep / Hold | 512 | 31.9 | 25.5 | −20 % | 49.2 | 42.1 | −14 % | 0 → 0 |
| violin sweep / Hold | 64 | 2.0 | 2.2 | +7 % | 299.4 | 238.2 | −20 % | 933 → 933 |
| violin first bend / Follow | 512 | 12.2 | 10.9 | −10 % | 18.0 | 17.6 | −2 % | 0 → 0 |
| violin first bend / Follow | 64 | 1.9 | 2.0 | +8 % | 99.2 | 75.6 | −24 % | 65 → 9 |
| 808 hold / Hold | 512 | 6.9 | 5.8 | −16 % | 20.4 | 12.9 | −37 % | 0 → 0 |
| 808 hold / Hold | 64 | 1.9 | 1.9 | +3 % | 85.1 | 56.5 | −34 % | 47 → 10 |
| flute scoop / Follow | 512 | 32.2 | 26.5 | −18 % | 64.8 | 53.2 | −18 % | 0 → 0 |
| flute scoop / Follow | 64 | 2.0 | 2.1 | +5 % | 411.1 | 311.2 | −24 % | 792 → 786 |
| violin at Pitch 0 (unity) | 512 | 9.1 | 6.0 | −34 % | 17.0 | 7.8 | −54 % | 0 → 0 |
| violin at Pitch 0 (unity) | 64 | 4.2 | 2.0 | −53 % | 70.8 | 37.5 | −47 % | 10 → 1 |

**Target (≥ 30 % median, ≥ 20 % p99 on active shifting): not met for the median** (−10…−20 % active;
−34 % at unity); p99 −14…−37 % at 512, −18…−34 % at 64. **At 64 samples dense material still misses
the deadline every frame** (933/10 s): each 512-sample hop's whole synthesis lands in one callback. Fixing
that needs the frame work spread over the hop (an architectural change with its own listening and
first-bend tests) — not attempted in this release; no new misses were introduced. Latency/tail per quality:
Online and Max both report 6,167 samples (Online padded); tail 66,191 samples. Windows/MSVC and FL
Performance Monitor numbers are pending (HOST_CHECKS §P).

## 8 · Border — **cause found and fixed in our harness**; FL capture pending

The crops' gray (63,72,77) / dark (19,25,29) bands are **not** in the artwork (its outermost pixels are
dark blue, e.g. (42,58,99)) and not the frame backing (28,52,120). Two Cry defects explain a host-painted
rim on scaled displays: the editor did not implement `IPlugViewContentScaleSupport`, and the panel art was
the CFrame background bitmap, which VSTGUI draws **outside** the frame's zoom transform at natural size.
Diagnostic (uitest, `ui/scale150_unscaled_view.png`): a 150 % client with an unscaled view leaves 3,120 of
4,680 edge pixels unpainted. Fix: content scale support (zoom, whole-pixel size via getSize, resizeView,
physical→logical hit mapping) and the art drawn by a child view. At 100/125/150/200 % (`ui/scale*.png`)
**0 unpainted edge pixels**, knob/MIX hit tests and the Pitch menu follow; 100 % is pixel-identical to
v1.5.0. Whether FL's own chrome draws the outer gray band can only be seen in FL (HOST_CHECKS §B).

## 9 · Owner audition list (`listening/v1.6.0/`)

Blinded A/B (v1.5.0 vs v1.6.0), aligned by the measured latency, one fixed gain per file (active RMS equal
to 0.00 dB, common trim under −1 dBFS), identities shuffled, one A/A catch item, answer key separate:

1. 01 violin scoop, Hold — "Which sounds more like the player slid to this note?"
2. 02 violin +3, Hold — "Which preserves the body/vowel?"
3. 03 violin +3, Follow — slide realism (Follow: body moves in both)
4. 04 flute, Follow — "Which has the clearer tape repeat without losing the next attack?"
5. 05 808 up, Hold — fuller without distortion or sub loss
6. 06 stereo pad, Hold — "Where did the stereo image move?"
7. 07 guitar double-stop, Hold — real bend of both strings
8. 08 catch item (A/A)

Also play the untrimmed native output in FL for integration, and `stems_test_only/` (pitch-only, each
voicing stage alone). ABX (12 trials, ≥ 10 correct, p ≈ .0193) is optional and supports detectability only.
**Owner listening: PENDING.** All sources are synthetic fixtures.

## Status ledger

| Request | Status |
|---|---|
| Version 1.6.0 everywhere, IDs/automation/feel/cent/faceplate/MIX kept | verified (harness) |
| Exact semitone entry, readout, clip fallback | verified; FL surface host-limited |
| Phase/null/latency | verified |
| Input repair (default Preserve) | verified; FL audition pending |
| Hold/Follow | verified on fixtures; listening pending |
| Pitch quality improvement | unresolved (defect identified, not shipped) |
| Voicing rebalance | verified measurements; listening pending |
| CPU ≥30 % median / ≥20 % p99 | median not met; p99 partly met; 64-sample misses unresolved |
| Black rim | fixed in harness; FL capture pending |
| Owner sign-off | pending |

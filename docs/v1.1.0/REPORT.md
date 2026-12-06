# Cry v1.1.0: engineering report

**Status in one line.**
- Harness checks pass on Linux and on Windows CI.
- The CPU target from the engineering pack is **not met on the machines tested here**: p99 is up to 51% where the target is ≤ 20%.
- Host tests (FL Studio 25, Cubase 14) are **not run**.
- Owner listening is **pending**.

Treat this as a release candidate with one failing gate, not as an accepted release.

## 1. First knob movement, before and after

All on the Linux build VM: Intel Xeon @ 2.30 GHz, 48 kHz / 512 samples, exposed violin, Pitch at 0 st for 2 s, then +0.01 st (one cent) held.

| Build | Callbacks over the deadline after the 1-cent move | p50 | p99 | Max | Inverse FFTs per hop |
|---|---|---|---|---|---|
| v1.0.0 | **559 of the 563 remaining** (every hop) | 123% | 184% | 202% | ≈ 274 (one per region per channel) |
| v1.1.0 | **0** | 9% | 13% | 20% | ≈ 4 |

**Measured cause.** At exactly 0 st the engine passes dry audio through. Any non-zero pitch, even one cent, makes it resynthesise every spectral region (peak) of every hop. In v1.0.0 each region had its own masked inverse FFT, so the cost depends on how many partials the sound has, not on how far it is bent.
- violin and flute: about 270 IFFTs per 512-sample hop;
- the 808, which has few partials: about 90.

That is why FL showed 102–132% "as soon as Pitch moves slightly".

**The change that removed it.** v1.1.0 synthesises all regions of a grain together, through a few shared inverse transforms ("shared synthesis", §3). Typical figures:
- about 4 IFFTs per hop for a small static bend;
- 20–36 for large or moving ones, against about 270 before.

On violin the mean callback goes from about 13.6 ms of CPU (127%) to 0.9–2.5 ms (8–24%).

## 2. Results against the engineering pack's thresholds

Proposed target (pack §2): one stereo Cry at 48 kHz / 512 on the target machine, both formant states, with:
- **p99 ≤ 20%** and **p99.9 ≤ 40%** of the callback deadline (10.67 ms);
- **zero callbacks over the deadline**;
- zero new dropouts in a 10-minute sweep.

| Build | Hardware | Audio settings | Source | Mode | Editor | Cry monitor % | p99 | p99.9 / max | Overruns | Listening |
|---|---|---|---|---|---|---|---|---|---|---|
| v1.0.0 (86d4217) | Linux VM, Xeon 2.3 GHz, 4 vCPU | offline harness, 48 kHz, B = 512 | synthetic violin/flute/stereo | FOLLOW & HOLD, 5 gestures | n/a | not measured (owner's FL: 102–132%, one reading 116%) | 126–198% | 135–556% | 379–745 of 750 | – |
| v1.0.0 | same | same | synthetic 808 | same | n/a | – | 61–85% | 73–120% | 0–1 | – |
| **v1.1.0** (c3b1764) | same VM | same | violin/flute | FOLLOW & HOLD, 5 gestures | n/a | not measured | **13–52%** ✗ | 15–107% ✗ (1 run) | **1 in 20 runs** ✗ (not reproducible) | pending |
| **v1.1.0** | same | same | 808 | same | n/a | – | **6–18%** ✓ | 9–79% (1 run over 40%) | 0 ✓ | pending |
| **v1.1.0** | same | same | stereo guard (decorrelated L/R) | same | n/a | – | 10–42% | 13–118% (1 run) | **2 in 10 runs** (not reproducible) | – |
| **v1.1.0** (MSVC, ff311f4) | GitHub Windows runner | offline harness, 48 kHz, B = 512 | violin | FOLLOW, 5 gestures | n/a | – | 22–62% ✗ | 23–82% | **0** ✓ | – |
| v1.1.0 | **i5-11600K, SSL 2 MKII, FL 25** | ASIO 512 | owner's instruments | – | – | **not run** | – | – | – | pending |

- Percentages are per-callback wall time ÷ 10.67 ms, over 750 callbacks (8 s) per run.
- "1 run" and "not reproducible": the three over-deadline outliers were each re-run three times (violin sweep FOLLOW, stereo scoop FOLLOW, 808 scoop HOLD). They gave 0 overruns, with max 35–57%. The VM shares its host, so a single long callback can be scheduler noise. It is still reported.
- The full table, 4 fixtures × 5 gestures × 2 formant states with v1.0.0, v1.1.0 and the null against the exact reference, is in [`matrix_vm.csv`](matrix_vm.csv).

**Gate status.**

| Gate (pack target) | Result here | Verdict |
|---|---|---|
| p99 ≤ 20% | 13–52% on violin/flute; 6–18% on 808 | **FAIL on this VM and on the CI runner** |
| p99.9 ≤ 40% | up to 63% (plus non-repeatable outliers) | **FAIL on this VM** |
| Zero callbacks over the deadline | 0 on CI; 3 of 40 VM runs, none reproducible | not demonstrated on the target machine |
| No dead zone | +0.01 st is applied and is not quantised away: in the `first` gesture (0 st, then +1 cent) shared output matches the exact path at −75 dB RMS on every fixture | pass (harness) |
| No deferred bends | the bend is applied on the same sample timeline as the exact path, with no extra delay. Onset-from-rest output matches the exact path to 1e-15 before the onset sample | pass (harness) |
| Latency unchanged | 6143 samples, also when bypassed | pass (harness) |
| No larger buffer required | nothing in v1.1.0 depends on the buffer size | pass (design); host check pending |
| Faithful reference | the exact per-region path stays in the engine. Shared output vs exact: −68…−93 dB RMS, peak −55…−68 dB, on every case | pass (harness); audibility pending listening |

The i5-11600K has a far higher per-core clock and IPC than a 2.3 GHz cloud Xeon, so its numbers should be lower. This has **not been measured** and is not claimed. `HOST_CHECKS.md` §2 is the procedure for measuring it.

## 3. What changed in the engine

Commits: c4c4fdc, then b4b7661.

1. **Stale-phasor bug fixed (affects sound).** v1.0.0's per-region path used a stale phase rotator. On held bends and sweeps it is −43…−57 dB away from the corrected algorithm (violin, flute, 808). The corrected per-region path is the "exact" reference.
2. **Shared synthesis.** Each region needs its spectrum shifted by a bend-dependent amount. v1.1.0 fits each region's residual phase over the grain with a short Chebyshev series, then sums all regions into a few spectra and inverse-transforms those once. Two real outputs share one complex FFT.
3. **Fast bends and steps.**
   - A grain that bends strongly is split into 2, 4 or 8 pieces, each with its own shift. The split is chosen from the bend's slope in bins, so the fit stays within tolerance.
   - A sudden step becomes a piece boundary.
   - A grain that starts from rest is synthesised exactly up to the first moving sample.
   - Regions that still do not fit go through the exact path, capped at 6 per grain so the worst case stays bounded.
4. **Return to 0 st (affects sound).** Returning to dry now fades the phase correction in over one window and approaches zero exponentially. Before, it started abruptly, which disturbed every partial at once. On scoops and toggles this, together with the phasor fix, makes v1.0.0 and v1.1.0 differ strongly (null up to +1 dB). That is a deliberate change, not an error, and the listening set lets the owner judge it.
5. Nothing is silently cheaper. There is one live path, the same path is used for export, and the per-region path remains as the reference.

Tests: `glide_tests` 164 checks, including:
- shared vs exact;
- onset causality;
- the transform-count bound;
- an average of ≤ ¼ of the exact path's transforms.

## 4. Faceplate

Commit 47bd323. Crops are in `docs/v1.1.0/faceplate/` and `docs/v1.1.0/editor/` (`editor_before_after_1x.png`, `_2x.png`).

- **Off LED: cause.** The background bitmap was rendered with the LED lit, so its blue glow was baked into the panel. The IN/OUT sprite drawn on top in the OFF state removes the glow inside its rectangle only, which leaves a darker rectangle.
- **Off LED: repair.** v1.1.0 removes the baked glow from the panel, using a measured lit/dark render pair, and tapers the sprite's edges into it.
- **Off LED: measured result.** Glow left around the OFF sprite, compared with a render where the LED is dark:
  - v1.0.0: +3.0…+4.4%
  - v1.1.0: +0.07…+0.26%
  
  Source: `faceplate/measurements.txt`, all four themes.
- **FORMANT lever.** One pivot and one straight lever. HOLD is solved to be the mirror image of FOLLOW about the pivot in the camera's projection, so it points left as clearly as FOLLOW points right. Lighting is re-rendered, not mirrored.

The host-side checks (100% and 150% scaling, 50 toggles) are pending: `HOST_CHECKS.md` §3.

## 5. Version, identity, installer

Commit c3b1764.
- **Version:** `VERSION` (1.1.0) is the only source. It feeds CMake, then `cry_version.h`, then the factory and class versions, the Windows version resource and `moduleinfo.json`. NSIS (`!define /file`) and CI read the same file.
- **Identity unchanged:** class IDs `2A29481B…` (processor) and `F36A1251…` (controller), parameter IDs 0/1/3/100/101, ranges, defaults, labels, state format, latency, and `C:\Program Files\Common Files\VST3\Cry.vst3`. `glide_hosttest` checks the literal v1.0.0 class IDs and the version.
- **Installer:** `Cry-v1.1.0-Windows-x64-Setup.exe`.
  - It unpacks to `Cry.vst3.new`, moves the old bundle aside, then swaps.
  - If the old bundle is locked (a DAW is open), it asks for Retry/Cancel. Cancel leaves the old Cry working.
  - Same uninstall key, so Apps & features shows one entry at 1.1.0.
  - Clean install, upgrade over v1.0.0 and reinstall are **not yet run on Windows**: `HOST_CHECKS.md` §1.

| Package | sha256 | Status |
|---|---|---|
| **CI artifact `Cry-v1.1.0-Windows-x64`** (MSVC, run 47585834077, commit ff311f4) → `Cry-v1.1.0-Windows-x64-Setup.exe`, 19,643,349 bytes | `afb55b4530f6cf4285349f299770a28e83f347e98c27df5b125db49d5b727d6f` | Release candidate. This exact binary passed the validator (47/47), the host harness and the engine tests on Windows |
| Local mingw-w64 cross-build, 20,347,268 bytes | `be873ad94e9312c47b674cefe718bf5798563463683acd0746f0d3a269292bb9` | Same sources. Built and inspected but never executed (no Windows here). Use the CI one |

## 6. Listening set

- Location: `listening/v1.1.0/pack/`, with the answer key separate in `listening/v1.1.0/answer_key/`.
- Contents: violin, flute and 808 (synthetic). For each item, v1.0.0 / v1.1.0 / exact reference are blind A/B/C, plus an open dry file.
- Format: level-matched to −20 LUFS, latency removed.
- Seed: 4103178889.
- See `listening/v1.1.0/README.md`.

## 7. Passed harness ≠ passed host test ≠ owner approval

| Kind | What | State |
|---|---|---|
| Harness (Linux, this VM) | `glide_tests` 164/164; validator 47/47; `glide_hosttest` all passed, including identity and moduleinfo 1.1.0; editor smoke test; deadline matrix (40 runs) | **passed**, except the CPU gate above |
| Harness (Windows CI, MSVC) | engine tests, validator 47/47, `glide_hosttest` "ALL PASSED", bench (0 overruns, p99 22–62%), installer built | **passed**, except the CPU gate |
| Host test | FL Studio 25: performance row, automation, upgrade, faceplate. Cubase 14 | **not run** |
| Owner approval | listening set; CPU in FL on the i5-11600K | **pending** |

## 8. Commands

Engine and harness:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && ninja -C build && ./build/glide_tests
```

Matrix: it needs `work/v110/cry_bench` from this tree and `work/baseline/cry_bench_v100src`, which is the v1.0.0 engine (`git worktree add ../v100src 86d4217`) built with this harness.

```bash
tools/v110_matrix.sh > work/v110/matrix.csv
```

One case:

```bash
./build/cry_bench --in fixtures/violin_up3/source.wav --seconds 8 --scenario sweep --formant follow
```

The same case on the exact reference:

```bash
CRY_CHEB=0 ./build/cry_bench --in fixtures/violin_up3/source.wav --seconds 8 --scenario sweep --formant follow
```

Plug-in, validator and host harness: see the README. Faceplate evidence:

```bash
python3 ui/src/faceplate_compare.py BEFORE AFTER docs/v1.1.0/faceplate RENDERS
```

Commits: c4c4fdc, b4b7661 (engine), 47bd323 (faceplate), c3b1764 (version and installer), followed by the docs commits.

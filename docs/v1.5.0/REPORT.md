# Cry v1.5.0: engineering report

**Status: blocked internal candidate.** Everything below passed in the build container and Windows/Linux CI.
It is *not* release-ready:
- the root cause of the reported high tone is not demonstrated;
- no FL Studio run has been made, wall-clock or otherwise;
- the owner has not listened yet.

Do not install it for production work until HOST_CHECKS.md §H and §U pass on the owner's PC.

## 1. The sustained high tone at Pitch 0 / HOLD

**Reported:** FL Studio, loop of strings, Pitch 0, HOLD; after about 5–6 min a pop, then a loud sustained tone
estimated at 14–16 kHz; disabling the FL slot restored audio. Not recorded.

**What was tested on the shipped v1.1.0 bundle (null sink, never auditioned):**

| Run | Exposure | Result |
|---|---|---|
| Exact 0 (normalised 0.5), HOLD, 48 kHz, 512 blocks, PPQ loop every 16 beats | 420 s = 20,160,000 samples (past 2^24 = 16,777,216 at 349.5 s) | output == input delayed by 6143, bit-exact, whole run |
| Pitch at a float rounding residue that displays "0.00 st" (normalised 0.5 + 2^-25, ≈ +7e-7 st) | 420 s | no tone, no non-finite; error vs dry grows slowly with time (−52 → −29 dB) as expected of a real 7e-7 st shift |
| A −3 st bend at 10 s back to 0 | 420 s, fixed and seeded random blocks | exact dry again after the return; no tone |
| Host-call exposure matrix (`cry_exposure`) | 12 cases | **3 fail**: when the host passes fewer input channels than output channels, an input bus with 0 channels, or no input bus, v1.1.0 never writes those output samples. A full-scale 15 kHz tone pre-filled in the host's output buffer came straight out (95,999–191,998 samples per 2 s case). |

**Float-clock prediction:** checked and not supported for Cry's own code. Source inspection finds no float sample
counter, time stamp or ring index in the engine or the plug-in. The only float data are the shared-synthesis FFT
buffers and a bounded fade gain. Runs crossing 2^24 samples at 48 kHz showed no divergence. The host's or driver's
own clocks were not examined.

**Also found (UI):** in v1.1.0 the knob's value is a 32-bit float. Dragging back to "0.00 st" can leave the pitch
a few 1e-7 st away from 0, so the engine keeps resynthesising. Double-click gave exact 0. v1.5.0 sends exact
cents as doubles.

**Earliest verified defect:** the unwritten outputs above. A host buffer that keeps old content and is never
overwritten by Cry would sound until the slot is disabled, which matches the report. **This is a candidate mechanism.
It has not been shown to be what happened in the owner's FL session.**

Open hypotheses, in order:
1. FL called Cry with a narrower or missing input (mono source, Smart Disable wake-up, routing change).
2. A host or driver buffer fault that Cry did not cause.
3. A state transition not modelled here (Smart Disable together with PDC, a sample-rate change while running).

**Containment in v1.5.0** (independent of the cause):
- **Every output sample is written on every call.** Missing or narrower inputs are processed as silence. The v1.5.0 bundle passes all 12 exposure cases.
- **Settled-unity route.** Once the command has been exactly 0 long enough, latency-aligned dry replaces the pitch core's output, with explicit ramps. The engine keeps running on the real input, and its phase state is settled to identity, so neither stale synthesis nor feedback can reach the output at unity. A +0.01 st command still engages on time: the output departs from dry at the grain edge before the first non-zero sample, both directions.
- **Output guard.** The guard keeps its own copy of the input and computes the known unity transfer independently. Every staged block is checked before it is committed to the host buffer:
  - non-finite values;
  - a bound tied to the recent input level;
  - exact equality with the independent unity transfer where settled.

  On a fault the block is replaced by aligned dry, blended from the last safe sample. Contaminated state is discarded and recovery runs, with a latch after 3 faults in 10 s. The guard keeps counters and a flight recorder, and its finite checks are compiled without fast-math.

Fault injection (diagnostic build, `cry_tests_v150`): a finite full-level 15 kHz tone or NaN/Inf injected into the core
at unity, a tone after the last wet stage and after MIX at unity, NaN/Inf in the core at −3/+5 st, and poisoned engine
phase state at −12 st. Every case left the output finite and below full scale, with the 15 kHz component at the input's
level (−93 dBFS). Faults were contained in the block that held the first faulty sample. On valid material there were
zero false trips: loud (+12 dB), a bright 15 kHz tone, held ±12, sweeps, steps and ±1 cent through zero, in both
formant modes, with random block sizes.

**Limitation:** at a non-zero pitch, a finite in-range tone cannot be told apart from music, so the guard only bounds it.
The reported case (Pitch 0) is covered by the unity route plus the unity oracle.

Candidate soaks (null sink, no hardware):
- 60 min at 48 kHz, exact 0, HOLD: 172.8 M samples, about 10 crossings of 2^24;
- 30 min at 44.1 kHz, float-residue pitch, random blocks;
- 30 min at 96 kHz, bend and return.

All finished with 0 non-finite samples, no HF excess and maximum |output − dry| 0.0003 at exact 0 (the faint base
transfer). Final numbers for the exact candidate are in §7.

## 2. Pitch engine: what changed and what it measured

| Change | Evidence | Kept |
|---|---|---|
| HOLD body correction without the source tilt. The envelope now runs through the reliable peaks on a 24/oct grid, with tilt removed, span-based confidence and a ±9 dB cap. | Known-body oracle (`tools/hold_oracle.py`). −12 st, median / p95 \|error\|: v1.1.0 8.29 / 12.16 dB, v1.5.0 **4.41 / 8.49 dB**. +12 st: 0.93 / 3.00 → **0.32 / 1.86 dB**. FOLLOW is unchanged: 0.09 / 0.82 dB against its own target. | yes |
| Same, on the owner's dry strings at −12 st, identical input | HOLD minus FOLLOW in 1–2.5 kHz: v1.1.0 **+4.04 dB**, v1.5.0 −0.71 dB. Measured on the listening renders: share −22.97 → −28.01 dB, and −21.05 → −25.52 dB on the held-out passage. This is the brightness the pack measured as +4.52 dB against SoundShifter. Stereo S/M per band stays within about 0.2 dB of v1.1.0 in most bands and tracks the dry source's octave-higher bands. | yes |
| Hann-weighted fractional-bin kernel (pack Appendix E) | Reproduced exactly (16 taps −51.87 dB). Cry's existing kernel (integer shift + Chebyshev residual) reaches −124 dB with 8 terms on the same grain, at the float floor with 16 (`tools/kernel_experiment.py`). | **rejected**: the existing kernel is stronger |
| Peak-envelope estimator alone (no tilt removal, wide range) | Best oracle numbers (−12 st 1.44 dB). On real strings: −16 dB on the octave-down sub and 2–5 dB frame modulation (pumping). | rejected |

FOLLOW output is bit-identical to v1.1.0's engine wherever the unity route is not engaged.

Not changed this round, with reasons: bow and transient residual treatment (pack Candidate C) and moving-pitch
grain refinements. The Hold defect was the measured problem on the owner's material. Both are the next experiments.

## 3. Latency, CPU

- Latency: 6167 samples at 44.1/48 kHz, which is 6143 plus 24 for internal processing. It is the same in bypass and at MIX 0 %, and the host's delay compensation handles it.
- Callback cost, Linux VM (Xeon 2.3 GHz, shared), 48 kHz / 512, 10 s per case, `cry_bench`. Full table in the engineering record.
  - The v1.5.0 product's p99 is within run-to-run noise of v1.1.0.
  - Examples, v1.1.0 → v1.5.0: violin FOLLOW first bend 18.1 → 16.8 %; violin HOLD sweep 49.8 → 36.9 %; 808 HOLD sweep 16.1 → 17.2 %.
  - The pack's p99 ≤ 20 % gate is **not met on this VM** for active bends on violin and flute (about 37–80 %), as with v1.1.0.
  - Isolated over-deadline callbacks appear in both versions; they are VM scheduler noise, but they are still reported.
  - **The owner's i5-11600K has not been measured.**

## 4. Controls

- Right-click on PITCH, FORMANT, IN/OUT and MIX asks the host for that parameter's own menu (`IComponentHandler3::createContextMenu`) before any drag or toggle starts. Where a host returns no menu, Cry shows a local "Type value… / Reset to default".
- Verified with real X11 input against a recording host (`cry_uitest`). The right parameter ID was requested and the popup appeared at the click point for all four controls, including the edge of MIX's larger hit area. No edit started. The bare panel requests nothing.
- **FL Studio's own menu has not been tested.**
- PITCH:
  - a slow 1-pixel drag moves exactly ±1 cent, and steps through 0 with no sign residue;
  - every value sent is an exact cent;
  - a fast drag accelerates (120 px → 390 cents);
  - Shift = 10 cents/px; Alt = exactly 1 cent/px (Ctrl could not be exercised under Xvfb);
  - wheel 10 cents (Ctrl 1 cent); arrow keys 1 cent; Home 0; endpoints exact.
- Through the bundle, +0.01 st on a 1 kHz sine measured **+1.0000 cent** (1000.5778 Hz) and −0.01 st measured **−1.0000 cent**.
- Text input parses `+0.01`, `-3.27`, `+6 ct`, `-327c` and ±12. It rejects `nan`, `inf` and unknown units.
- Parameters: Pitch, Formant and In/Out keep their IDs (0, 1, 3) and indices; Mix is appended (ID 5, default 100 %). Old states load with Mix 100 %.

## 5. Faceplate

The changes are rendered in the same Blender scene, camera, lights and materials (`ui/src/scene.py`, `pack_v150.py`):

- **MIX trim.** It sits below FORMANT, with MIX above and −/+ either side, after the 1176 reference's proportions. It has a dark countersunk recess and a gunmetal head with a machined slot. The head turns −65° (dry, left) to +65° (wet, right) over 53 frames per theme. The hit target is 28 px; the visible head is 13 px.
- **FOLLOW pose.** HOLD is unchanged. FOLLOW is the physical mirror of the HOLD throw: its projected tip is +22.2 px against HOLD's −15.3 px (145 %, gate ≥ 80 %).
- Captures are in `docs/v1.5.0/faceplate/`. High-DPI: the bitmaps are 2x renders; no Windows-scaled capture was possible here.

## 6. What was not run

FL Studio, including:
- the incident wall-clock run;
- the right-click menus;
- automation and type-in;
- upgrade and install;
- performance.

Also not run: Cubase 14; Waves SoundShifter on the identical input (outstanding: the historical files are used only as anchors); Windows display scaling; owner listening.

## 7. Candidate identity and verification

| Item | Value |
|---|---|
| Candidate commit | `cfede1847c0dcff8c89c1d7330b3680a77bf9d92` (branch `claude/confident-ritchie-ducnc6`; this report is a later docs-only commit) |
| CI run | Actions run 47639517972: Windows x64 (MSVC) and Linux both green |
| Installer | `Cry-v1.5.0-Windows-x64-Setup.exe`, 20,270,856 bytes, sha256 `8a45e2b89e3d1878f4cfd9052729f58c596971f0855ca6fbecc7abbed878ed04` (CI artifact "Cry-v1.5.0-Windows-x64-Setup") |
| Windows CI (MSVC) | glide_tests 165/165, cry_tests_v150 49/49, SDK validator 47/47, glide_hosttest all passed (identity 1.5.0, class IDs unchanged, v1 state → MIX 100 %, ±1 cent measured ±1.0000), cry_exposure 12/12, bench 0 over-deadline (violin, p99 22–47 %) |
| Linux CI | the same plus the editor smoke test and cry_uitest (real X11 input) |
| Final null-sink soaks (Linux bundle from the same engine sources) | 60 min @ 48 kHz exact 0 HOLD: 172.8 M samples, max \|out − dry\| 0.0003, 0 non-finite, 0 HF excess. 30 min @ 44.1 kHz float-residue pitch, random blocks: 79.4 M samples, 0 non-finite, 0 HF excess. 30 min @ 96 kHz bend-and-return: 172.8 M samples, 0 non-finite, 0 HF excess, output back to the unity transfer after the return. |
| Not yet | FL Studio wall-clock incident run (HOST_CHECKS §H), install/upgrade (§U), native menus (§C), owner listening |

Commands:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && ninja -C build && ./build/glide_tests && ./build/cry_tests_v150
```

```bash
./build-plugin/bin/Release/cry_exposure build-plugin/VST3/Release/Cry.vst3
```

```bash
./build-plugin/bin/Release/cry_soak build-plugin/VST3/Release/Cry.vst3 --in "Strings Dry.wav" --seconds 3600 --formant hold --loop-beats 16 --tol 0.01
```

```bash
xvfb-run -a -s "-screen 0 900x900x24" ./build-plugin/bin/Release/cry_uitest build-plugin/VST3/Release/Cry.vst3
```

```bash
python3 tools/hold_oracle.py ./build/glide_render
```

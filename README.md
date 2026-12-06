# Cry: VST3 pitch shifter (1.1.0)

Cry is a small piece of hardware in a VST3: **PITCH** (±12 semitones, continuous), **FORMANT** (FOLLOW: formants move with the pitch, the sampled timbre; HOLD: formants held, the natural timbre) and **IN/OUT**. It always runs the engine at its highest quality, so what you hear is what the export renders.

The panel is rendered in Blender (Cycles) from `ui/src/scene.py`; the plug-in draws those renders.

![Cry](docs/screenshots/cry_editor.png)

**Status (1.1.0).** It builds and passes the Steinberg validator, the in-process host harness and the engine tests on Windows (CI) and Linux.
- **CPU.** Bending is about 5× cheaper than in 1.0.0: one-cent-bend callbacks are 0 over the deadline, where 1.0.0 missed every one. The engineering target (p99 ≤ 20% of the 48 kHz/512 deadline) is **not yet met** on the test machines (p99 13–52%).
- **Host and listening.** FL Studio / Cubase checks and the owner's listening are **pending**.

Details are in `docs/v1.1.0/REPORT.md`. The checklist is `docs/v1.1.0/HOST_CHECKS.md`.

### What's new in 1.1.0

- **Much lower CPU while bending:** all spectral regions are synthesised through a few shared transforms instead of one transform each. Pitch, formant and latency behaviour are unchanged.
- **Phase fix:** a stale-phasor error in the 1.0.0 synthesis is fixed, and the return to 0 st is smoother.
- **IN/OUT off:** no more dark rectangle around the button.
- **FORMANT lever:** one pivot, a straight lever, clearly left (HOLD) or right (FOLLOW).
- **Installer:** 1.1.0 installs over 1.0.0 in place, keeping the same `Cry.vst3`, plug-in identity and projects. If a DAW has Cry open, it asks you to close it rather than half-replacing it.

## Download (Windows 64-bit)

**`Cry-v1.1.0-Windows-x64-Setup.exe`**: from the CI run's artifact **Cry-v1.1.0-Windows-x64** (job *Windows x64*), or from the release once it is published. It comes with a `.sha256` file. The installer puts `Cry.vst3` into `C:\Program Files\Common Files\VST3`, replacing 1.0.0 in place. Rescan plug-ins in your DAW. Uninstall it from *Apps & features*.

## Controls

- **PITCH**: drag up/down (Shift or Ctrl: fine), mouse wheel (1 st, fine 0.1 st), double-click: 0 st. Host automation is sample-accurate.
- **FORMANT**: click the toggle. Lever left = HOLD, right = FOLLOW (default).
- **IN/OUT**: click the button. LED lit = IN. OUT keeps the reported latency, so the track stays in time.

## Build it yourself

```bash
git clone --recursive --depth 1 --branch v3.8.1_build_84 https://github.com/steinbergmedia/vst3sdk.git C:/dev/vst3sdk
```

```bash
cmake -S . -B build -A x64 -DGLIDE_BUILD_PLUGIN=ON -DGLIDE_VST3_SDK=C:/dev/vst3sdk
```

```bash
cmake --build build --config Release --target Cry glide_tests glide_hosttest validator
```

The bundle is `build/VST3/Release/Cry.vst3`; `installer/cry.nsi` (NSIS 3) packs it. To re-render the panel: `ui/src/scene.py --assets` per theme, then `ui/src/pack_assets.py`.

---

# The engine (Glide)

Cry is built on the Glide engine below. The rest of this file documents that engine. Its DAW/DRAW modes and quality switch are not exposed in Cry.


## Using it

- **DAW mode (default)** follows the **Pitch** parameter: −24…+24 st, default 0.00 st. Automate it in the host. Numeric entry accepts `7`, `+3.5 st`, `-250c`, `+3,5`. The editor also shows the host lane's normalised position ("Host lane %") for hosts whose lanes show percent.
- **DRAW mode** follows a curve locked to the song position: click to add points, drag to move them (Shift: no snap), double-click or Delete to remove, right-click to cycle Hold/Linear/Curved. It also has loop length, grid, semitone snap and numeric beat/pitch fields. It holds its value while the transport is stopped.
- **Timbre:** *Sampled* (default; the body moves with the note, giving the brighter transposed character) through *Natural* (experimental; aims to keep the instrument's body fixed).
- **Playback quality:** *Online* (lighter) or *Max audition* (the export algorithm, live). **Host offline export always uses Max**, whatever is selected. For hosts that export in real time, select Max audition yourself.
- **Latency:** 6143 samples (128 ms) at 44.1/48 kHz, the same for both qualities. Bypass keeps the same delay.

## Build and test on Linux

Engine, harness and tests need no SDK:

```bash
cmake -S . -B build -G Ninja && ninja -C build && ./build/glide_tests
```

Plug-in, validator, host harness and editor smoke test (SDK at `/path/to/vst3sdk`; Linux GUI dev packages are listed in `.github/workflows/build.yml`):

```bash
cmake -S . -B build-plugin -G Ninja -DCMAKE_BUILD_TYPE=Release -DGLIDE_BUILD_PLUGIN=ON -DGLIDE_VST3_SDK=/path/to/vst3sdk
```

```bash
ninja -C build-plugin Glide glide_hosttest glide_uishot
```

```bash
./build-plugin/bin/Release/glide_hosttest build-plugin/VST3/Release/Glide.vst3
```

```bash
xvfb-run -a ./build-plugin/bin/Release/glide_uishot build-plugin/VST3/Release/Glide.vst3 1 draw
```

Windows cross-build from Linux with mingw-w64. It is not run here, and the MSVC CI build above is the reference:

```bash
cmake -S . -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release -DGLIDE_BUILD_PLUGIN=ON -DGLIDE_VST3_SDK=/path/to/vst3sdk && ninja -C build-win Glide
```

## Observed results

| Check | Linux | Windows x64 (CI runner, MSVC 19.52) |
|---|---|---|
| `glide_tests` (engine, incl. reproduction of the brief's §7: −75.11/−74.90/−74.98 dB) | 159 passed, 0 failed | 159 passed, 0 failed |
| Steinberg SDK validator | 47 passed, 0 failed | 47 passed, 0 failed |
| `glide_hosttest` (in-process harness on the built bundle; **not a DAW test**) | all passed | all passed |
| `glide_uishot` (editor opened/closed twice under Xvfb) | passed | n/a |

## Render harness and comparisons

```bash
python3 tools/fixtures.py
```

```bash
./build/glide_render --in fixtures/violin_up3/source.wav --curve fixtures/violin_up3/curve.csv --out out.wav --quality max
```

```bash
python3 tools/compare.py --tag mytest
```

```bash
python3 tools/summarize.py work/results/<commit>_mytest/results.json
```

`glide_render --help` lists the options: `--const`, `--timbre`, `--engine spectral|wsola`, `--kernel sv|fc`, `--block random`, `--host-automation`, `--offline` and more. Outputs are latency-trimmed to the input length.

## Documents

- `docs/REPORT.md`: design as shipped, departures from the brief, **which algorithm won each comparison**, CPU and open issues.
- `docs/RESULTS_TABLES.md`: the full measured tables.
- `docs/HOST_CHECKS.md`: the pending FL Studio 25 / Cubase 14 script.
- `listening/README.md`: the blind listening pack (`listening/pack/`). The answer key is kept separately in `listening/answer_key/`.
- `docs/brief/`: the original brief and master prompt.

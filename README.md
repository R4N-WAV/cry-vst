# Cry: advanced pitch shifter, VST3 (1.5.0)

Cry is an advanced pitch shifter in a small piece of hardware: **PITCH** (±12 semitones, continuous), **FORMANT** (FOLLOW: formants move with the pitch; HOLD: the instrument's body stays where it is), **MIX** (dry/wet trim screw) and **IN/OUT**. It always runs at its highest quality, so what you hear is what the export renders.

The panel is rendered in Blender (Cycles) from `ui/src/scene.py`; the plug-in draws those renders.

![Cry](docs/v1.5.0/faceplate/editor_v150_follow_1x.png)

**Status (1.5.0): internal candidate, not released.** Builds, engine tests, the Steinberg validator and the in-process harnesses pass on Windows (CI) and Linux. FL Studio checks (including the high-tone regression run) and the owner's listening are **pending**. See `docs/v1.5.0/REPORT.md` and `docs/v1.5.0/HOST_CHECKS.md`.

### What's new in 1.5.0

- **Safety:** Cry now writes every output sample on every call and validates each block before handing it to the host; at exactly 0 st it passes the input through a fixed, verified path.
- **HOLD sounds closer to the held body:** the formant correction no longer brightens the 1–2.5 kHz range on octave-down material.
- **MIX** trim screw under FORMANT: turn left for dry, right for wet (default 100 %). Old projects open at 100 %.
- **Right-click any control** for your DAW's own parameter menu (automation, type-in, reset).
- **PITCH moves in single cents:** slow drags step 0.01 st, fast drags cover the range; Shift = coarse, Ctrl/Alt = exact 1 cent/pixel; wheel 10 cents (Shift 1 st, Ctrl/Alt 1 cent); after a click, arrow keys 1 cent.
- **FORMANT lever** now points clearly toward FOLLOW.
- Latency is 6167 samples at 44.1/48 kHz (hosts compensate automatically).

## Download (Windows 64-bit)

**`Cry-v1.5.0-Windows-x64-Setup.exe`** from the CI run's artifact (job *Windows x64*), with a `.sha256` file. It installs `Cry.vst3` into `C:\Program Files\Common Files\VST3`, replacing an older Cry in place. Rescan plug-ins in your DAW.

## Controls

- **PITCH**: drag up/down, mouse wheel, double-click or Home: 0 st, right-click: host menu. Host automation is sample-accurate.
- **FORMANT**: click the toggle. Lever left = HOLD, right = FOLLOW (default).
- **MIX**: drag the screw up/down or use the wheel; double-click: 100 %.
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

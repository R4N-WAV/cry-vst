# Glide: VST3 pitch-bend insert (prototype 0.1.0)

Glide goes after a violin, flute or 808 instrument. It moves the whole input by one continuous interval that you automate (DAW mode) or draw (DRAW mode), and preserves duration, vibrato, the patch's own pitch envelope and stereo. An automated value stays held across new notes until you change it, including the return to 0.

**Prototype status.** The plug-in builds and passes the Steinberg validator on Windows and Linux. **The sound has not been accepted**: only the owner's listening can do that. All fixtures are synthetic. FL Studio 25 and Cubase 14 checks are **pending** (`docs/HOST_CHECKS.md`).

![editor](docs/screenshots/editor_draw.png)

## Get the Windows x64 plug-in

1. **CI build (MSVC, validator-checked on Windows):**
   - Open the repository's *Actions* tab, choose the latest `build` run on branch `claude/admiring-wright-hiuker`, and download the artifact **Glide-vst3-windows-x64**.
   - It contains `build/VST3/Release/Glide.vst3` plus `engine_tests.log`, `validator.log` and `hosttest.log` from that Windows run.
2. **Or build it yourself on Windows** (Visual Studio 2022 or newer, CMake ≥ 3.22, git):

   ```bash
   git clone --recursive --depth 1 --branch v3.8.1_build_84 https://github.com/steinbergmedia/vst3sdk.git C:/dev/vst3sdk
   ```

   ```bash
   cmake -S . -B build -A x64 -DGLIDE_BUILD_PLUGIN=ON -DGLIDE_VST3_SDK=C:/dev/vst3sdk
   ```

   ```bash
   cmake --build build --config Release --target Glide glide_tests glide_hosttest validator
   ```

   The SDK validator runs automatically after `Glide` links. The bundle is `build/VST3/Release/Glide.vst3`.

**Install:** copy the whole `Glide.vst3` folder to `C:\Program Files\Common Files\VST3\`, then rescan plug-ins in the DAW. It appears as *Glide* (category Fx|Pitch Shift, vendor "Glide (prototype)").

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

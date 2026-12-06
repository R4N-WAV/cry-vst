# Cry v1.0.0: frozen baseline

Everything v1.1.0 is compared with. Each line names where it comes from:
- **[release]**: the published GitHub release asset;
- **[source]**: inspection of the v1.0.0 commit;
- **[harness]**: a run of this repository's harness on the Linux build VM;
- **[owner]**: the owner's screenshots.

## Identity

| Item | v1.0.0 | v1.1.0 | Source |
|---|---|---|---|
| Release commit | `86d4217a630c2d30135af759c5d694da86a5cc49` (tag `v1.0.0`) | branch `claude/beautiful-cannon-lugmeg` | release |
| Installer file | `Cry-1.0.0-Windows-Setup.exe`, 19,620,999 bytes, sha256 `7cc2f2abb18c75126456b6aa18140aab4946f5fd8611c0c3e5e5e340bb8d0ef5` | `Cry-v1.1.0-Windows-x64-Setup.exe` | release |
| Plug-in binary in the installer | `Cry.vst3/Contents/x86_64-win/Cry.vst3`, sha256 `0a6f5278406c3db767d294e9dde406d241bfb3573d935395946c7366a709c4fd` | see `docs/v1.1.0/REPORT.md` | release |
| Install path | `C:\Program Files\Common Files\VST3\Cry.vst3` (`$COMMONFILES64\VST3`) | unchanged | source |
| Uninstall key | `HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\Cry`, DisplayName `Cry (VST3)` | unchanged; DisplayVersion `1.1.0` | source |
| Uninstaller | `C:\Program Files\Cry\Uninstall Cry.exe` | unchanged | source |
| Processor class | `2A29481B14F54E1B961C794C9C51CAC0`, name `Cry`, vendor `R4N-WAV`, class version `1.0.0`, subcategories `Fx|Pitch Shift` | same CID, name and vendor; class version `1.1.0` | release (`moduleinfo.json`) |
| Controller class | `F36A12516D5A4C5FBBE6CCB20D0E2FC5`, `CryController` | same | release |
| moduleinfo top-level `Version` | `0.1.0` (the CMake project version was never set) | `1.1.0` | release |
| Latency | 6143 samples at 44.1/48 kHz; the same when bypassed | unchanged | source, harness |

## Parameters (from `plugin/source/glide_ids.h`, `glide_vst_controller.cpp`)

| ID | Name | Kind | Range / values | Default |
|---|---|---|---|---|
| 0 | Pitch | continuous, automatable | −12…+12 st, `p = 24u − 12` | 0 st (u = 0.5) |
| 1 | Formant | list, automatable | 0 = Follow, 1 = Hold | Follow |
| 3 | In/Out | bypass, automatable | 1 = OUT | IN |
| 100 | Applied pitch | read-only, hidden | as Pitch | – |
| 101 | Status | read-only, hidden | bit field | 0 |

v1.1.0 changes no parameter, default, label, state format, latency or routing. The diff from `86d4217` under `plugin/source` touches only the version header. The engine changes are in `engine/`.

## Engine routing in Cry

- Cry exposes no Online/Max or DAW/DRAW switch.
- Automation and the knob both drive the DAW source, and the engine always runs at Max quality, both live and in offline export.
- In v1.1.0 that one path is the shared synthesis described in the report.
- The per-region exact path stays in the engine as the offline reference (`sharedSynthesis = false`, `CRY_CHEB=0` in the bench). It is v1.0.0's algorithm with the stale-phasor bug fixed.

## Frozen renders [harness]

- `work/baseline/` holds renders of every fixture × gesture × formant through the v1.0.0 engine.
  - `cry_bench_v100` is the v1.0.0 commit's engine.
  - `cry_bench_v100src` is the same engine built with the v1.1.0 bench, which adds the scoop gesture. Its output is bit-identical to `cry_bench_v100` on every shared case.
- `work/` is not committed (about 1 GB of WAVs). `work/v110/matrix.sh` regenerates the renders.

## Owner observations [owner]

- **FL Studio Plugin Performance row:**
  ```
  Cry (Splice INSTRUMENT)  Effect  116%  Time 49307  Peak 63461  Total 47.1s
  ```
  The owner reports 102–132% as soon as Pitch moves. Buffer, rate and CPU are not shown in the screenshot. The owner's stated setup is an i5-11600K, SSL 2 MKII ASIO, FL Studio 25, and typically 512 samples.
- **Off LED:** a dark rectangle around the IN/OUT sprite.
- **FORMANT lever:** one state is pictured. The owner observed that the lever looks straight in one state and bent in the other.

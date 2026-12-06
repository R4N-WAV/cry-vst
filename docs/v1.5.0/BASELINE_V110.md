# Cry v1.5.0: frozen v1.1.0 baseline

Sources: **[release]** the published GitHub release asset, **[source]** the `v1.1.0` tag, **[harness]** runs in the
Linux build container. Nothing here was observed in FL Studio.

## Identity

| Item | v1.1.0 (shipped) | v1.5.0 candidate | Source |
|---|---|---|---|
| Commit | tag `v1.1.0` = `28f59474a04136ac6f2380e125c8ee636c71ce90` (branch `claude/beautiful-cannon-lugmeg`) | this branch, based on that tag | release, source |
| Local checkout at session start | `86d4217` (= v1.0.0, not the shipped release); work restarted from the tag | – | source |
| Installer | `Cry-v1.1.0-Windows-x64-Setup.exe`, 19,643,446 bytes, sha256 `6f18f2efdaef629c76f86be04e9a8b73eabf3ee3c1b08a0d69b360ce5b1e83e1` (matches the release's published digest) | `Cry-v1.5.0-Windows-x64-Setup.exe` (CI) | release |
| Plug-in binary in that installer | `Cry.vst3/Contents/x86_64-win/Cry.vst3`, sha256 `e89f294a2adef79e64254fa4256813d193d4a8520210f7af31bb916ec7d2cf0c` | see REPORT.md | release (7-Zip extraction) |
| moduleinfo | Version 1.1.0; classes `2A29481B14F54E1B961C794C9C51CAC0` "Cry" (Fx, Pitch Shift) and `F36A12516D5A4C5FBBE6CCB20D0E2FC5` "CryController" | same CIDs and names, 1.5.0 | release |
| Install path | `C:\Program Files\Common Files\VST3\Cry.vst3`; uninstall key `HKLM\...\Uninstall\Cry` | unchanged | source |
| Compile flags | engine: MSVC `/W4 /fp:precise`, GCC/Clang `-fno-fast-math` | same; output guard also `-fno-finite-math-only` | source |

## Parameters

| ID | Name | Kind | Normalised meaning | Default | v1.5.0 |
|---|---|---|---|---|---|
| 0 | Pitch | continuous, stepCount 0 | p = 24u − 12 st | 0.5 (0 st) | unchanged |
| 1 | Formant | list (2) | 0 Follow, 1 Hold | 0 | unchanged |
| 3 | In/Out | kIsBypass, 1 step | 1 = OUT | 0 | unchanged |
| 5 | – | – | – | – | **new: Mix**, continuous 0..1 (linear dry/wet), default 1; old states load at 1 |
| 100, 101 | Applied pitch, Status | read-only, hidden | | | unchanged |

Parameter indices 0–2 (Pitch, Formant, In/Out) are unchanged; Mix is appended as index 3. Component state:
v1 (`CRYS`, 1.0.0/1.1.0) is read by v1.5.0 with Mix = 100 %; v1.5.0 writes v2 (v1 + one double). A v2 state is
not readable by v1.1.0 (downgrade not supported).

## Routing and timing (v1.1.0)

- Cry always runs the Max engine (4096/512) live and offline; the Online engine is prepared and idle. DAW
  source only (no DRAW/quality selector exposed). Bypass = latency-aligned dry with a 10 ms crossfade.
- Latency 6143 samples at 44.1/48 kHz (also when bypassed); tail = latency.
- Exact 0 st: identity frames emit the delayed input exactly.
- A host call with fewer input channels than output channels, or with no input bus, leaves the
  remaining output samples **unwritten** (see REPORT.md §1) – v1.5.0 writes every output sample.

## Not determinable from here

Which bundle FL actually scanned on the owner's PC, the installed version shown by FL, the owner's buffer size,
sample rate and Smart Disable setting at the time of the incident, and a saved FL session exercising the
old controls. These are steps H0/U1 of HOST_CHECKS.md.

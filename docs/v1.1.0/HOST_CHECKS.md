# Cry v1.1.0: host and install checks (PENDING: none run yet)

No Windows machine, FL Studio 25 or Cubase 14 was available to the build environment. None of the checks below has been run. The things that have passed are listed in `REPORT.md`:
- the Steinberg validator;
- the in-process host harness;
- the deadline bench on a Linux VM;
- the Windows CI build.

None of those is a host test.

Fill in each result with the date, the host build and what you actually saw.

## 0. Record the setup once

| Field | Value |
|---|---|
| CPU, power plan | |
| Windows build | |
| Audio interface, driver, ASIO buffer, sample rate | |
| FL Studio build | |
| Cry installer sha256, as printed by `certutil -hashfile Cry-v1.1.0-Windows-x64-Setup.exe SHA256` | |
| Instrument and patch feeding Cry | |

## 1. Install as an upgrade (do these in order)

| # | Step | Expected | Result |
|---|---|---|---|
| U1 | With v1.0.0 installed, save a small FL project. It should have Cry on an insert with: Pitch automation (a clip with a bend to +3 st and back), FORMANT on **HOLD**, IN/OUT on OUT for one bar (automated), and a non-default theme. Close FL. | Project saved | |
| U2 | Run `Cry-v1.1.0-Windows-x64-Setup.exe` | It offers the same VST3 folder and finishes without errors | |
| U3 | Look in `C:\Program Files\Common Files\VST3` | Exactly one `Cry.vst3`. No `Cry.vst3.new` or `Cry.vst3.old` remains | |
| U4 | Apps & features | One "Cry (VST3)" entry, version 1.1.0 | |
| U5 | Start FL, rescan plug-ins, open the plug-in database | One Cry entry by R4N-WAV, not two. Write down any stale entry | |
| U6 | Open the U1 project | Cry loads in place. Pitch, FORMANT HOLD, IN/OUT and theme are restored, and the automation still drives it | |
| U7 | Run the installer again (reinstall of 1.1.0) | Same result as U3–U6 | |
| U8 | Start FL with the project open, then run the installer | The installer reports that `Cry.vst3` is in use (Retry/Cancel). Cancel leaves the old Cry working. Retry after closing FL completes | |
| U9 | Uninstall, then install 1.1.0 on its own (clean install) | Bundle present; the project loads | |

## 2. Performance (FL Studio 25, 48 kHz, 512 samples)

The measurement is FL's Plugin Performance row for Cry: % = share of the buffer period spent in Cry.

| # | Step | Expected (target from the engineering pack) | Result |
|---|---|---|---|
| P1 | Empty project. One instrument (violin, flute or 808) on a sustained note with Cry on its insert. Editor closed. Pitch at 0. | Low % (identity path) | |
| P2 | Move Pitch by the smallest step (mouse wheel with Shift, 0.1 st) and hold the note | Around or below 20%. v1.0.0 showed 102–132% | |
| P3 | Sustained bends: automate a ±3 st sweep and fast scoops for 10 minutes, with FORMANT FOLLOW and then HOLD | Around 20% or below. Note the visible peak value. No underruns and no crackles | |
| P4 | Repeat P3 with the editor open | Same as P3 | |
| P5 | Repeat P2 and P3 at 256 and 128 samples | Record % and underruns. This finds the smallest usable buffer | |
| P6 | Export the P3 project to WAV (offline) | Same sound as playback, no gaps | |

## 3. Faceplate (all four themes: hold C, L, S or U while switching IN/OUT back on)

| # | Step | Expected | Result |
|---|---|---|---|
| G1 | Turn IN/OUT off and look at the area around the button at 100% and 150% Windows scaling | No dark rectangle; the blue panel is continuous up to the button's own rim | |
| G2 | Toggle IN/OUT 50 times | No residue and no rectangle | |
| G3 | FORMANT: HOLD, then FOLLOW | One fixed pivot. A straight lever that points clearly left for HOLD and right for FOLLOW | |

## Cubase 14 (if available)

Repeat U5–U6, P2–P3, P6 and G1–G3 there. The bypass check: Cry's IN/OUT is the VST3 bypass parameter, and Cubase's bypass button should follow it.

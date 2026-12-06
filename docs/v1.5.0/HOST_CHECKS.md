# Cry v1.5.0: host, install and safety checks (PENDING: none run in a DAW yet)

The build container has no Windows, FL Studio, Waves SoundShifter or audio interface. Everything below must be
run on the owner's PC (i5-11600K, SSL 2 MKII, FL Studio). Fill in date, host build and what you saw.

**Safety first.** Steps marked ⚠ must run with monitoring physically disconnected (headphones unplugged,
interface outputs muted at the hardware) and the master recorded to a file. Inspect the file (peak, spectrum)
before anyone listens. Never try to provoke the old high tone on headphones.

## 0. Setup record

| Field | Value |
|---|---|
| CPU, power plan, Windows build | |
| Interface, ASIO driver version, buffer, sample rate | |
| FL Studio version/build; Smart Disable on/off (Tools ▸ Macros / mixer slot menu) | |
| Installer sha256 (`certutil -hashfile Cry-v1.5.0-Windows-x64-Setup.exe SHA256`) — must match REPORT.md | |
| Loaded bundle: FL Plugin Database ▸ Cry ▸ path and version shown | |

## H. Incident regression (the sustained high tone at Pitch 0 / HOLD)

| # | Step | Expected | Result |
|---|---|---|---|
| H0 | Before upgrading: with v1.1.0, open the session where the tone happened. Note buffer size, rate, loop length, Smart Disable, how Pitch was set to 0 (double-click vs dragged back), and whether the mixer track feeding Cry is mono or stereo. Do **not** play it on monitors. | Settings recorded | |
| H1 ⚠ | v1.5.0: same session, Pitch 0 (double-click), HOLD, loop the strings for **60 min** at 48 kHz, master rendered to file via a recorder plug-in or Edison on the master. Editor closed. | No tone; output = input with a faint (≤ −60 dB residual) tone colour; no dropouts | |
| H2 ⚠ | Same with the editor open for 30 min | Same | |
| H3 ⚠ | Same after a real bend that returns to 0 | Same | |
| H4 ⚠ | Smart Disable on, stop/start transport and loop wrap 50×, disable/enable the slot 20× | No tone, no stale audio on re-enable | |
| H5 ⚠ | 44.1 kHz and 96 kHz: 30 min each | Same | |
| H6 | Mono instrument track (mono input) into Cry | Output on both channels follows the input; nothing else | |

## U. Install / upgrade

| # | Step | Expected | Result |
|---|---|---|---|
| U1 | With v1.1.0 installed, save a project with Cry: Pitch automation clip (bend to −3.27 st and back), FORMANT HOLD, IN/OUT automated off for one bar, non-default theme. Close FL. | Saved | |
| U2 | Run the v1.5.0 installer | Same VST3 folder, finishes | |
| U3 | `C:\Program Files\Common Files\VST3` | Exactly one `Cry.vst3`; no `.new`/`.old` | |
| U4 | Apps & features | One "Cry (VST3)", version 1.5.0 | |
| U5 | Rescan in FL | One Cry entry by R4N-WAV | |
| U6 | Open U1 | Pitch automation, HOLD, IN/OUT automation and theme restored; **MIX at 100 %**; the sound differs slightly from v1.1.0 (new engine voicing) — expected | |
| U7 | Reinstall 1.5.0; clean install after uninstall | Same as U3–U6 | |

## C. Controls (on Cry's faceplate, not via FL's Last Tweaked menu)

For each control: right-click **on the control itself**, record the menu FL shows, then exercise each entry.

| # | Control (parameter ID) | Right-click shows FL's menu for this parameter? | Type in value | Create automation clip → moves the right parameter audibly | Reset → default | Cancel/dismiss leaves value & undo unchanged | Result |
|---|---|---|---|---|---|---|---|
| C1 | PITCH knob (0) at −3.27 st | | enter `-3.27` (or FL's unit) → reopen editor shows −3.27 st | | 0.00 st | | |
| C2 | FORMANT switch (1) | | | | Follow | | |
| C3 | IN/OUT button (3) | | | | IN | | |
| C4 | MIX trim (5), also at the edge of its hit area | | `50` → 50 % | | 100 % | | |
| C5 | Bare panel / logo / chassis screws | no parameter menu | | | | | |

Knob motion (no modifier): a slow 1-pixel move changes the display by ±0.01 st; repeated 1-px moves step
+0.01, 0.00, −0.01 (sign crossing); a fast drag covers the range; Shift = 10 cents/px; Ctrl or Alt = exactly
1 cent/px; wheel 10 cents (Shift 1 st, Ctrl/Alt 1 cent); after clicking the knob, ↑/↓ 1 cent, PgUp/PgDn 1 st,
Home 0. Verify that Ctrl-drag works in FL (it could not be verified in the Linux harness).
One-cent check: 1 kHz sine, Pitch +0.01 → tuner/analyser reads +1 cent (1000.58 Hz); −0.01 → 999.42 Hz.
Save/reload the project after C1–C4. Repeat C1 and C4 at Windows scaling 100/125/150/200 % and on a second display.

## G. Faceplate

| # | Step | Expected | Result |
|---|---|---|---|
| G1 | FORMANT HOLD / FOLLOW, by mouse, automation and project reload | Lever clearly left (HOLD) / clearly right toward the FOLLOW label; DSP mode matches | |
| G2 | MIX trim at 0/25/50/75/100 % (automation clip) | Only the screw head turns, −65° (dry, turned left) … +65° (wet, right); text stays on the plate | |

## P. Performance (48 kHz / 512, FL Plugin Performance row and an ASIO underrun count)

| # | Step | Target (engineering pack) | Result |
|---|---|---|---|
| P1 | Pitch 0, editor closed | low | |
| P2 | First bend: +0.01 st from 0 | p99 ≤ 20 % of the buffer | |
| P3 | 10 min ±3 st sweeps and scoops, FOLLOW then HOLD, editor closed then open | p99 ≤ 20 %, p99.9 ≤ 40 %, zero underruns | |
| P4 | Offline export of P3 | matches playback | |

## Cubase 14 (if available)

Repeat U5–U6, C1–C5 (Cubase's own parameter menu), P2–P3 and H1 (shortened).

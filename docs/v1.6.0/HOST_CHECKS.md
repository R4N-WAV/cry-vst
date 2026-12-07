# Cry v1.6.0: checks that need FL Studio on Windows (all PENDING)

None of these were possible in the Linux build container. Record results in this file.

## §0 Install identity
- Published: https://github.com/R4N-WAV/cry-vst/releases/tag/v1.6.0 (pre-release, built by CI from e277d1f);
  installer `Cry-v1.6.0-Windows-x64-Setup.exe` sha256 `7aa3b29c48eb3811abb2d3ecb8c87972465ac8b3a7730859168159dc7cc61083`.
- [ ] Downloaded installer matches that sha256 and is installed; record sha256 of
  `C:\Program Files\Common Files\VST3\Cry.vst3\Contents\x86_64-win\Cry.vst3`: ________
- [ ] FL plugin database rescanned; the plugin info shows 1.6.0; one Cry only (no duplicate 1.5.0 entry).
- [ ] An existing 1.5.0 project opens with the same sound, automation and Pitch values.

## §S Semitones in FL
- [ ] Right-click PITCH: FL's own items (Create automation clip, Link to controller, …) are still there, plus
  "Type pitch in semitones…" and the two copy items.
- [ ] Type `-2` → knob and readout show −2.00 st; FL automation records exactly one gesture.
- [ ] FL's "Edit event"/clip point dialog: is the value entered as 0–1 or %? Enter the copied value
  (−2 st = 41.666667 %) and check the render at a 220 Hz tone reads 196.0 Hz.

## §B Border at Windows display scaling 100 / 125 / 150 / 200 %
- [ ] Capture the plugin window at each scale; any gray (63,72,77) or dark (19,25,29) band inside the window?
- [ ] If a band remains it is FL's wrapper chrome (Cry now paints its whole scaled rect): capture FL's
  plugin-window settings for the report.
- [ ] Knob, MIX screw and right-click land on the right control at each scale.

## §P Performance
- [ ] FL Performance Monitor, same project as the 1.5.0 "36 %" observation, 1.5.0 vs 1.6.0, buffer size noted.
- [ ] Underruns at 64 / 128 / 256 / 512 samples on the violin sweep (64 is expected to still be heavy, see REPORT §7).

## §I Input repair
- [ ] IN/OUT right-click → "Check stereo input alignment…" on a stereo-miked source; proposal text recorded.
- [ ] Apply, save project, reload: the repair is still applied; Reset returns to Preserve.

## §L Listening
- [ ] `listening/v1.6.0/pack/RATINGS.csv` completed before opening the answer key.

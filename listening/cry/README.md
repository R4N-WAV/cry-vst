# Cry listening test: automated finger slides

Each folder is one held note that Cry turns into a slide. Its PITCH knob is automated with the curve in `pitch_curve.csv`, as you would draw it on a DAW lane. Every Cry file was rendered through the **real Cry.vst3 binary** (`plugin/tests/cry_render.cpp`: offline/export mode, automation points every 16 samples, latency trimmed).

**The sources are SYNTHETIC.** The violin is the additive bowed-string model from `tools/fixtures.py`: 60 harmonics through fixed body resonances, natural vibrato, bow noise. It is not a recording. The sine is a plain 440 Hz sine.

## Files in every folder

| file | what it is |
|---|---|
| `00_dry.wav` | the held note, unprocessed: what goes into Cry |
| `01_cry_formant_follow.wav` | Cry, FORMANT on FOLLOW (default): the body/formants move with the pitch |
| `02_cry_formant_hold.wav` | Cry, FORMANT on HOLD: the body/formants stay put, as on a real violin |
| `03_reference_played_slide.wav` | the synthesiser itself **playing** the slide: the harmonics glide while the violin body stays fixed. This is what a violinist sliding a finger sounds like *in this model*, the target. For the sine it is the mathematically exact glide. |
| `pitch_curve.csv` | the automation lane (seconds, semitones) |
| `pitch_plot.png` | measured pitch of all four files against the lane |

All files are 48 kHz, 24-bit mono, sample-aligned, at the same loudness (−20 LUFS), and peak at most −1 dBFS. Play them at one fixed level, preferably on headphones.

## Items

| folder | what happens |
|---|---|
| 01_violin_slide_up_whole_step | A4 held; at 1.6 s the finger slides up to B4 (180 ms) and back at 3.8 s |
| 02_violin_shift_up_a_fourth | A4 → D5, a slow audible shift (320 ms), back at 4.0 s |
| 03_violin_slide_down_minor_third | A4 → F#4 (220 ms), back at 3.6 s |
| 04_violin_melody_with_slides | one bowed A4 becomes A–B–C–E–D–C–A, joined by 120–300 ms slides |
| 05_sine_slow_octave_glide | 440 Hz; 2-second glide up an octave, hold, 1.5 s back down |
| 06_sine_fast_slides | +7 in 80 ms, −5 in 120 ms, 0 in 60 ms, +12 in 200 ms |
| 07_sine_automated_vibrato | vibrato drawn on the PITCH lane (±0.5 st, 5.5 Hz), then a slide up a major third |

Every slide follows the S-shape of a finger shift: slow off the note, fastest in the middle, easing onto the target. A straight-line ramp sounds mechanical.

## What to listen for

- **Does it sound like the player slid, or like a pitch effect?** Compare 01 and 02 with 03.
- **FOLLOW vs HOLD.** On a big shift (item 02), FOLLOW gets brighter and "smaller" going up, the transposed-sample sound. HOLD keeps the violin's body where it was, which is closer to a real slide.
- **Where the slide starts and lands.** Is there a smear, a flam, a level dip or a "phasey" moment?
- **Vibrato.** The held note's own vibrato continues through the slide. A player often relaxes vibrato while shifting; Cry cannot remove vibrato that is in the recording.
- **The sine** is the strictest test: any warble, roughness or zipper noise is exposed.

## Measured (`pitch_check.json`, `tools/check_cry_listening.py`)

- **Violin:** Cry's pitch is within ~1 cent of the played-slide reference: median 0.1–0.3 cents while held, about 0.5–1 cent while sliding. HOLD and FOLLOW are identical in pitch.
- **Sine:** measured exactly from the phase. Cry is within 0.02 cents (median) of the exact glide, during slides and during the drawn vibrato. Energy outside the sine stays about 57 dB below it, the same as the exact reference, except in the last 50 ms of item 07, where Cry's output ends.

These numbers say the pitch follows the lane. They do not say it sounds right: that is your call.

## Make your own

```bash
python3 tools/make_cry_listening.py
```

```bash
python3 tools/check_cry_listening.py
```

To try your own recording in a DAW: put Cry on a held note, draw a PITCH automation curve with a curved (S-shaped) segment of about 100–300 ms between two values, and compare FORMANT FOLLOW and HOLD.

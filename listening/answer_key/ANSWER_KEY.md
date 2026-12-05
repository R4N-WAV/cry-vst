# Glide listening pack - ANSWER KEY

Do not open until your ratings are written down.

Shuffle seed 1427289905, built from commit c0a4492. All files normalised to -20 LUFS (BS.1770), then each item lowered as a block if needed to stay at or below -1 dBFS peak.

## 01_violin_up3 - Violin A4: slow +3 st bend, hold, return to 0

| file | variant | what it is |
|---|---|---|
| A | `frame_const` | Frame-constant spectral reference (same analysis, per-frame translation) |
| B | `glide_online` | Glide, proposed engine, Online profile (= live playback) |
| C | `wsola` | Time-domain comparator: WSOLA + windowed-sinc resampling (offline only) |
| D | `glide_max` | Glide, proposed sample-varying engine, Max profile (= offline export) |
| E | `ideal_sampled` | SYNTHETIC IDEAL (hidden reference): fixture re-synthesised with the exact bend, body moves with the notes |

## 02_violin_down3 - Violin A4: slow -3 st bend, hold, return to 0

| file | variant | what it is |
|---|---|---|
| A | `ideal_sampled` | SYNTHETIC IDEAL (hidden reference): fixture re-synthesised with the exact bend, body moves with the notes |
| B | `glide_online` | Glide, proposed engine, Online profile (= live playback) |
| C | `wsola` | Time-domain comparator: WSOLA + windowed-sinc resampling (offline only) |
| D | `frame_const` | Frame-constant spectral reference (same analysis, per-frame translation) |
| E | `glide_max` | Glide, proposed sample-varying engine, Max profile (= offline export) |

## 03_violin_newnote - Violin: +2 st held across a re-bowed new note (A4 -> C5), return to 0

| file | variant | what it is |
|---|---|---|
| A | `ideal_sampled` | SYNTHETIC IDEAL (hidden reference): fixture re-synthesised with the exact bend, body moves with the notes |
| B | `wsola` | Time-domain comparator: WSOLA + windowed-sinc resampling (offline only) |
| C | `frame_const` | Frame-constant spectral reference (same analysis, per-frame translation) |
| D | `glide_max` | Glide, proposed sample-varying engine, Max profile (= offline export) |
| E | `glide_online` | Glide, proposed engine, Online profile (= live playback) |

## 04_violin_scoop - Violin: fast +2 scoop, abrupt stop, fast -2/+2 reversal, return to 0

| file | variant | what it is |
|---|---|---|
| A | `glide_max` | Glide, proposed sample-varying engine, Max profile (= offline export) |
| B | `glide_online` | Glide, proposed engine, Online profile (= live playback) |
| C | `ideal_sampled` | SYNTHETIC IDEAL (hidden reference): fixture re-synthesised with the exact bend, body moves with the notes |
| D | `wsola` | Time-domain comparator: WSOLA + windowed-sinc resampling (offline only) |
| E | `frame_const` | Frame-constant spectral reference (same analysis, per-frame translation) |

## 05_flute_up - Flute D5: +2, then +7, return to 0

| file | variant | what it is |
|---|---|---|
| A | `ideal_natural` | SYNTHETIC IDEAL (hidden reference): fixture re-synthesised with the exact bend, fixed body |
| B | `frame_const` | Frame-constant spectral reference (same analysis, per-frame translation) |
| C | `wsola` | Time-domain comparator: WSOLA + windowed-sinc resampling (offline only) |
| D | `glide_max` | Glide, proposed sample-varying engine, Max profile (= offline export) |
| E | `glide_online` | Glide, proposed engine, Online profile (= live playback) |

## 06_flute_down - Flute D5: -2, then -7, return to 0

| file | variant | what it is |
|---|---|---|
| A | `wsola` | Time-domain comparator: WSOLA + windowed-sinc resampling (offline only) |
| B | `glide_online` | Glide, proposed engine, Online profile (= live playback) |
| C | `ideal_natural` | SYNTHETIC IDEAL (hidden reference): fixture re-synthesised with the exact bend, fixed body |
| D | `glide_max` | Glide, proposed sample-varying engine, Max profile (= offline export) |
| E | `frame_const` | Frame-constant spectral reference (same analysis, per-frame translation) |

## 07_bass808_up - 808 at 41 Hz: fast octave rise, re-trigger while held, fall to 0

| file | variant | what it is |
|---|---|---|
| A | `wsola` | Time-domain comparator: WSOLA + windowed-sinc resampling (offline only) |
| B | `frame_const` | Frame-constant spectral reference (same analysis, per-frame translation) |
| C | `glide_max` | Glide, proposed sample-varying engine, Max profile (= offline export) |
| D | `glide_online` | Glide, proposed engine, Online profile (= live playback) |
| E | `inpatch_bend` | IN-PATCH REFERENCE (hidden): the synthetic 808 patch bending its own oscillator before its drive |

## 08_bass808_down - 808 at 41 Hz: -5 st, re-trigger while held, return to 0

| file | variant | what it is |
|---|---|---|
| A | `glide_max` | Glide, proposed sample-varying engine, Max profile (= offline export) |
| B | `inpatch_bend` | IN-PATCH REFERENCE (hidden): the synthetic 808 patch bending its own oscillator before its drive |
| C | `wsola` | Time-domain comparator: WSOLA + windowed-sinc resampling (offline only) |
| D | `glide_online` | Glide, proposed engine, Online profile (= live playback) |
| E | `frame_const` | Frame-constant spectral reference (same analysis, per-frame translation) |

## 09_timbre_violin_up3 - Violin +3: Timbre Sampled vs Natural

| file | variant | what it is |
|---|---|---|
| A | `glide_max_natural` | Glide Max, Timbre = Natural (experimental) |
| B | `ideal_natural` | SYNTHETIC IDEAL (hidden reference): fixture re-synthesised with the exact bend, fixed body |
| C | `ideal_sampled` | SYNTHETIC IDEAL (hidden reference): fixture re-synthesised with the exact bend, body moves with the notes |
| D | `glide_max_sampled` | Glide Max, Timbre = Sampled (default) |

## 10_timbre_flute_up - Flute +2/+7: Timbre Sampled vs Natural

| file | variant | what it is |
|---|---|---|
| A | `glide_max_natural` | Glide Max, Timbre = Natural (experimental) |
| B | `glide_max_sampled` | Glide Max, Timbre = Sampled (default) |
| C | `ideal_natural` | SYNTHETIC IDEAL (hidden reference): fixture re-synthesised with the exact bend, fixed body |


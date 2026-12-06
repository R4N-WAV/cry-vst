# Cry v1.1.0 listening set

**Every source here is SYNTHETIC.** The violin, flute and 808 are the procedural fixtures in `fixtures/` (built by `tools/fixtures.py`). No performed recording was available. A real instrument, and a performed slide as a reference, are both **missing**. Repeat the comparison with your own instruments using the FL checklist in `docs/v1.1.0/HOST_CHECKS.md`.

## How to listen

1. Open `pack/`. Do **not** open `answer_key/` until your ratings are written down.
2. Each folder holds four files:
   - `00_DRY_not_blind.wav` is the input with Cry at 0 st. It is bit-exact dry and labelled openly.
   - `A.wav`, `B.wav` and `C.wav` are, in an order shuffled separately for each item:
     - **v1.0.0**, the released engine;
     - **v1.1.0**, this release, which is what Cry plays live and exports;
     - the **exact reference**, the per-region offline path. This is v1.0.0's algorithm with its stale-phasor bug fixed.
3. The format:
   - 48 kHz, 24-bit mono (the left channel);
   - the plug-in latency is removed, so every file is sample-aligned with the dry file;
   - each file has one constant gain to −20 LUFS integrated, and nothing peaks above −1 dBFS.
4. Play everything at one fixed monitor level. Fill in `pack/RATINGS.csv` with three answers per file:
   - Does it sound like the same instrument making the bend?
   - Where does an artifact start (in seconds)?
   - Is it usable in a mix?

## Items

| Folder | Source | Gesture | FORMANT |
|---|---|---|---|
| 01_violin_scoop | violin A4 with vibrato | 0 → +3 st in 100 ms, hold 400 ms, back in 100 ms, rest 400 ms; repeats each second | FOLLOW |
| 02_violin_sweep | violin A4 | continuous triangle −3…+3 st at 3 st/s | FOLLOW |
| 03_violin_scoop_HOLD | violin A4 | as 01 | HOLD |
| 04_flute_scoop | flute D5 with breath | as 01 | FOLLOW |
| 05_flute_toggle | flute D5 | abrupt steps: 0 st for 1 s, +3 st for 1 s, repeating | FOLLOW |
| 06_808_scoop | 41 Hz 808 | as 01 | FOLLOW |
| 07_808_toggle | 41 Hz 808 | as 05 | FOLLOW |

## What the numbers predict (not a substitute for listening)

Measured on the raw, unnormalised renders (`docs/v1.1.0/REPORT.md`):
- **v1.1.0 vs exact:** −68…−93 dB RMS, a residual well below the material.
- **v1.0.0 vs exact:** −43…−57 dB on held bends and sweeps, which is the stale-phasor error. On scoops and toggles the difference is much larger, up to +1 dB. That figure includes v1.1.0's deliberate change to the return to 0 st, so it is not an error measure for v1.0.0.

Whether any of these differences is audible, and which version sounds more like the instrument, is the owner's call.

## Rebuild

`work/v110/matrix.sh` renders every case. Then make the dry references:

```bash
for fx in violin_up3 flute_up bass808_up; do ./work/v110/cry_bench --in fixtures/$fx/source.wav --seconds 8 --scenario zero --out work/v110/m/${fx}_dry.wav; done
```

Then build the pack:

```bash
python3 tools/make_v110_listening.py --seed 4103178889
```

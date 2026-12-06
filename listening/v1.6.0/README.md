# Cry v1.6.0 owner audition (blinded)

**Status: owner listening PENDING.** The files here are synthetic fixtures rendered offline with the
engine harness (`glide_render`), not FL renders of the released plugin.

## How to listen
1. Do **not** open `answer_key/` until `pack/RATINGS.csv` is filled in.
2. For each folder in `pack/` play `00_DRY_not_blind.wav` (the source, for reference), then `A.wav` and `B.wav`
   (one is v1.5.0, the other v1.6.0, order shuffled per item). Both have one fixed gain so their loud passages
   measure the same (0.00 dB); never adjust the level between A and B.
3. Answer the question in `RATINGS.csv`: preference A / B / same, and the time (s) at which you first hear the processor.
4. Item 08 is a catch item: A and B are the same render. Saying "same" there confirms the comparison is fair.
5. Optional ABX on any item where you prefer one: 12 trials, 10 or more correct (p ≈ .019) shows the difference is
   audible; it does not show which is better.
6. Also play the native (untrimmed) output in your FL project; the pack checks preference, FL checks integration.

`stems_test_only/` (openly labelled, v1.6.0 only): violin scoop full, pitch-only, and each voicing stage on its own,
for checking what the private voicing adds.

Regenerate: `python3 tools/audition_pack.py <v1.5.0 glide_render> <v1.6.0 glide_render> listening/v1.6.0`

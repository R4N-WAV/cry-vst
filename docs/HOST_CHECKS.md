# In-host checks: PENDING

No FL Studio 25 or Cubase 14 installation was available. **None of the checks below has been run in a DAW.** Everything reported as passing elsewhere comes from the Steinberg SDK validator, the in-process host harness (`glide_hosttest`) and CI on a Windows runner. Those are not host tests.

Fill in each result field with the host version, the date and what you actually saw.

## Common setup

- Install `Glide.vst3` as described in the README, then rescan plug-ins.
- Insert Glide on the channel of a violin, flute or 808 instrument VST. Use a 48 kHz project.
- Expected latency: **6143 samples (128 ms) at 44.1/48 kHz** and 12287 at 88.2/96 kHz. It is the same in Online and Max, and the host should compensate it.

## FL Studio 25

| # | Step | Expected | Result |
|---|---|---|---|
| F1 | Load Glide on a mixer insert after the instrument; open the editor | Editor 820×560; DAW mode; Pitch shows `0.00 st`; Timbre `Sampled` | pending |
| F2 | Move Pitch in the editor; Tools → Last tweaked → Create automation clip | Clip controls Pitch | pending |
| F3 | In the clip, add a point at +7 st, hold it over two new notes, return to 0; play | Bend lands on time; value holds across the new notes; returns to dry | pending |
| F4 | Record what the clip's point editor, the hint bar and Glide's "Host lane %" readout display for +7 | Write down the exact strings (FL may show normalised %, Glide shows `+7.00 st` and `64.58 %`) | pending |
| F5 | Copy/paste the last-tweaked link with the default clip min/max | Same mapping, no offset | pending |
| F6 | Type `-250c`, `+3,5` and `7 st` in Glide's pitch entry | −2.50 / +3.50 / +7.00 st | pending |
| F7 | Save, close and reopen the project | Pitch, Timbre, Mode, Quality, Bypass and the DRAW curve restored | pending |
| F8 | DRAW mode: draw a 4-beat curve; play, loop, seek into a slide, stop | Follows the song position; holds while stopped; no stale pitch after seeking | pending |
| F9 | Export WAV (offline render) with Playback = Online | Status shows OFFLINE EXPORT: Max forced; render matches Max audition | pending |
| F10 | Plugin delay compensation: record the reported latency and check alignment against a dry duplicate track | Aligned | pending |
| F11 | Host bypass (mixer slot) and Glide's own Bypass | Delayed dry, no click, latency kept | pending |

## Cubase 14

| # | Step | Expected | Result |
|---|---|---|---|
| C1 | Insert Glide after the instrument; open the editor | As F1 | pending |
| C2 | Enable Write automation for Pitch; perform a bend; switch to Read | Exact replay; interior points arrive sample-accurately | pending |
| C3 | Select an automation event: inspect the value and units shown by Cubase | Write down the exact display (expected: `+3.00 st` style text) | pending |
| C4 | Edit the event value numerically in Cubase | Accepts semitones; Glide shows the same value | pending |
| C5 | Save, reopen and play | State and automation restored | pending |
| C6 | Export Audio Mixdown (offline), with Real-Time Export off and then on | Off: Max forced. On: Glide sees playback, so select **Max audition** for full quality | pending |
| C7 | DRAW mode with cycle on: loop over the curve end; start playback mid-slide | Correct pitch at the restart point | pending |
| C8 | Bypass from the insert slot; reopen the editor during playback | No crash; latency kept | pending |

## Also record

- CPU meter with Max audition on a dense stereo source. The overload status shows `CPU OVERLOAD!` if blocks miss 90% of their budget.
- Any click at a quality switch (20 ms crossfade) or a bypass toggle (10 ms crossfade).

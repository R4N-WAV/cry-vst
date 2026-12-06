"""Pack the v1.5.0 panel renders into the plug-in's bitmaps.

    python3 ui/src/pack_v150.py RENDER_ROOT      (RENDER_ROOT/<theme>/bgpatch.png, switch_*.png, mix_###.png)

v1.5.0 changed one region of the backplate (MIX trim recess and engraving, FOLLOW lever shadow), the FORMANT
FOLLOW pose and added the MIX trim. Instead of re-rendering every bitmap, the changed parts are rendered in
the same Blender scene (same camera, lights, materials, seed) and composited into the v1.1.0 bitmaps:

  bg_<theme>.png      v1.1.0 background (read from the v1.1.0 tag) + the re-rendered PATCH_RECT, feathered
  switch_<theme>.png  FOLLOW | HOLD, both re-rendered, blended into the new background
  mix_<theme>.png     53 trim frames (0..100 %, -65..+65 deg) on a 10-column grid
  knob_*, inout_*     unchanged v1.1.0 bitmaps (their regions of the backplate did not change)

The script is idempotent: the v1.1.0 inputs always come from git, never from the working tree.
"""
import io
import json
import os
import subprocess
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
RES = os.path.join(ROOT, "plugin", "resource")
L = json.load(open(os.path.join(HERE, "layout.json")))
THEMES = ["cobalt", "cerulean", "steel", "ultramarine"]
SPRITES = {"switch": (408, 80, 468, 136), "mix": (424, 152, 452, 180)}
PATCH_RECT = (396, 56, 496, 196)
MIX_FRAMES = L["mix"]["frames"]
COLS = 10
S = 2
FEATHER = 8
BASE_TAG = "v1.1.0"


def from_git(path):
    data = subprocess.run(["git", "-C", ROOT, "show", "%s:%s" % (BASE_TAG, path)], check=True, capture_output=True).stdout
    return np.asarray(Image.open(io.BytesIO(data)).convert("RGB")).astype(np.float32)


def load(p):
    return np.asarray(Image.open(p).convert("RGB")).astype(np.float32)


def feather_mask(h, w, f=FEATHER):
    y = np.minimum(np.arange(h), np.arange(h)[::-1])[:, None]
    x = np.minimum(np.arange(w), np.arange(w)[::-1])[None, :]
    return np.clip(np.minimum(x, y) / f, 0.0, 1.0)[..., None]


def blend(sprite, bg, rect, f=FEATHER):
    x0, y0, x1, y1 = [v * S for v in rect]
    crop = bg[y0:y1, x0:x1]
    assert sprite.shape == crop.shape, (sprite.shape, crop.shape)
    m = feather_mask(*sprite.shape[:2], f=f)
    return sprite * m + crop * (1 - m)


def save(a, name):
    Image.fromarray(np.clip(a + 0.5, 0, 255).astype(np.uint8)).save(os.path.join(RES, name), optimize=True)


def main():
    src = sys.argv[1]
    for t in THEMES:
        d = os.path.join(src, t)
        bg = from_git("plugin/resource/bg_%s.png" % t)
        x0, y0, x1, y1 = [v * S for v in PATCH_RECT]
        bg[y0:y1, x0:x1] = blend(load(os.path.join(d, "bgpatch.png")), bg, PATCH_RECT, f=16)
        save(bg, "bg_%s.png" % t)
        sw = [blend(load(os.path.join(d, "switch_%s.png" % s)), bg, SPRITES["switch"]) for s in ("follow", "hold")]
        save(np.concatenate(sw, axis=1), "switch_%s.png" % t)
        frames = [blend(load(os.path.join(d, "mix_%03d.png" % i)), bg, SPRITES["mix"], f=4) for i in range(MIX_FRAMES)]
        fh, fw = frames[0].shape[:2]
        rows = (MIX_FRAMES + COLS - 1) // COLS
        grid = np.zeros((rows * fh, COLS * fw, 3), np.float32)
        for i, f in enumerate(frames):
            grid[(i // COLS) * fh:(i // COLS + 1) * fh, (i % COLS) * fw:(i % COLS + 1) * fw] = f
        save(grid, "mix_%s.png" % t)
        print(t, "packed")


if __name__ == "__main__":
    main()

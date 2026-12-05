"""Before/after evidence for the v1.1.0 faceplate repair.

    python3 ui/src/faceplate_compare.py BEFORE_DIR AFTER_DIR OUT_DIR [RENDER_ROOT]

BEFORE_DIR / AFTER_DIR hold {bg,inout,switch}_<theme>.png (plug-in resources). The panel is composed as
the editor draws it: the background, then each control's current sprite at its rectangle. Writes, per
theme, a montage (rows before/after; columns LED off, LED on, FOLLOW, HOLD) at 2x and 4x (nearest
neighbour), and prints the IN/OUT sprite's edge step: mean linear-light luminance 1..4 px inside the
sprite rectangle over 1..4 px outside it, per edge, on bare panel only. A dark rectangle shows as an
inside/outside ratio below 1.

With RENDER_ROOT (RENDER_ROOT/<theme>/glow_out.png: the same scene region rendered with the LED dark) the
LED-off composite is also compared with that render, which is the panel as it should look: mean linear
green-channel excess of the composite in a band 0..24 px outside the sprite rectangle and in the
sprite's own feather band, after dividing out the small gain difference between the two Blender versions
(measured far from the LED). v1.0.0 shows the baked glow outside the sprite; a correct panel shows ~0.
Writes diff_<theme>.png (composite minus render, green channel, +-4 % of full scale mapped to black/white).
"""
import os
import sys

import numpy as np
from PIL import Image, ImageDraw

S = 2
INOUT = (28, 108, 126, 168)
SWITCH = (408, 80, 468, 136)
THEMES = ["cobalt", "cerulean", "steel", "ultramarine"]
VIEW_IO = (0, 84, 160, 196)       # logical crop around the LED / button
VIEW_SW = (392, 64, 484, 152)     # logical crop around the switch


def load(p):
    return np.asarray(Image.open(p).convert("RGB")).astype(np.float64)


def lin(a):
    a = a / 255.0
    return np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)


def compose(d, t, led_on, hold):
    bg = load(os.path.join(d, "bg_%s.png" % t)).copy()
    io = load(os.path.join(d, "inout_%s.png" % t))
    sw = load(os.path.join(d, "switch_%s.png" % t))
    for rect, sheet, idx in ((INOUT, io, 0 if led_on else 1), (SWITCH, sw, 1 if hold else 0)):
        x0, y0, x1, y1 = [v * S for v in rect]
        w = x1 - x0
        bg[y0:y1, x0:x1] = sheet[:, idx * w:(idx + 1) * w]
    return bg


def edge_steps(img):
    L = lin(img) @ np.array([0.2126, 0.7152, 0.0722])
    x0, y0, x1, y1 = [v * S for v in INOUT]
    out = {}
    # middle third of each edge, away from corners
    mx0, mx1 = x0 + (x1 - x0) // 3, x1 - (x1 - x0) // 3
    my0, my1 = y0 + (y1 - y0) // 3, y1 - (y1 - y0) // 3
    out["left"] = L[my0:my1, x0 + 1:x0 + 5].mean() / L[my0:my1, x0 - 5:x0 - 1].mean()
    out["top"] = L[y0 + 1:y0 + 5, mx0:mx1].mean() / L[y0 - 5:y0 - 1, mx0:mx1].mean()
    out["bottom"] = L[y1 - 5:y1 - 1, mx0:mx1].mean() / L[y1 + 1:y1 + 5, mx0:mx1].mean()
    out["right"] = L[my0:my1, x1 - 5:x1 - 1].mean() / L[my0:my1, x1 + 1:x1 + 5].mean()
    return out


def crop(img, v):
    x0, y0, x1, y1 = [c * S for c in v]
    return img[y0:y1, x0:x1]


GLOW_RECT = (0, 60, 180, 200)


def truth_check(before, after, rroot, outd):
    print("\nLED off vs the LED-dark render of the same region (green channel, linear, mean excess)")
    print("%-12s %-7s %12s %12s" % ("theme", "build", "outside", "feather"))
    gx0, gy0, gx1, gy1 = [v * S for v in GLOW_RECT]
    x0, y0, x1, y1 = [v * S for v in INOUT]
    for t in THEMES:
        ref = lin(load(os.path.join(rroot, t, "glow_out.png")))[..., 1]
        h, w = ref.shape
        yy, xx = np.mgrid[0:h, 0:w]
        X, Y = xx + gx0, yy + gy0
        dout = np.maximum.reduce([x0 - X, X - (x1 - 1), y0 - Y, Y - (y1 - 1)])   # >0 outside the rect
        band_out = (dout > 0) & (dout <= 24) & (Y < gy1)
        din = np.minimum.reduce([X - x0, (x1 - 1) - X, Y - y0, (y1 - 1) - Y])
        band_in = (din >= 0) & (din < 8)
        tiles = []
        for tag, d in (("v1.0.0", before), ("v1.1.0", after)):
            img = lin(compose(d, t, False, False)[gy0:gy1, gx0:gx1])[..., 1]
            # the two renderer versions differ by a small constant gain: measure it where the LED has no
            # effect (logical x 150..178, y 80..160) and divide it out
            far = (X >= 300) & (X < 356) & (Y >= 160) & (Y < 320)
            img = img / (img[far].mean() / ref[far].mean())
            diff = img - ref
            print("%-12s %-7s %+11.2f%% %+11.2f%%" % (t, tag, 100 * diff[band_out].mean() / ref[band_out].mean(),
                                                     100 * diff[band_in].mean() / ref[band_in].mean()))
            tiles.append(np.clip(128 + 128 * (diff / np.maximum(ref, 1e-6)) / 0.04, 0, 255))
        m = np.concatenate([np.pad(x, ((0, 0), (0, 8)), constant_values=0) for x in tiles], axis=1)
        Image.fromarray(m.astype(np.uint8)).save(os.path.join(outd, "diff_%s.png" % t))


def main():
    before, after, outd = sys.argv[1:4]
    os.makedirs(outd, exist_ok=True)
    print("IN/OUT sprite edge step (inside / outside luminance; 1.000 = seamless)")
    print("%-12s %-7s %-6s %6s %6s %6s %6s" % ("theme", "build", "LED", "left", "top", "bottom", "right"))
    for t in THEMES:
        rows = []
        for tag, d in (("v1.0.0", before), ("v1.1.0", after)):
            tiles = []
            for led_on in (False, True):
                img = compose(d, t, led_on, False)
                e = edge_steps(img)
                print("%-12s %-7s %-6s %6.3f %6.3f %6.3f %6.3f" % (t, tag, "on" if led_on else "off", e["left"], e["top"], e["bottom"], e["right"]))
                tiles.append(crop(img, VIEW_IO))
            for hold in (False, True):
                tiles.append(crop(compose(d, t, False, hold), VIEW_SW))
            h = max(x.shape[0] for x in tiles)
            row = np.concatenate([np.pad(x, ((0, h - x.shape[0]), (0, 8), (0, 0)), constant_values=20) for x in tiles], axis=1)
            rows.append(row)
        m = np.concatenate([np.pad(r, ((0, 8), (0, 0), (0, 0)), constant_values=20) for r in rows], axis=0)
        im = Image.fromarray(np.clip(m + 0.5, 0, 255).astype(np.uint8))
        cap = Image.new("RGB", (im.width, 22), (20, 20, 20))
        ImageDraw.Draw(cap).text((6, 5), "%s   rows: v1.0.0 / v1.1.0   columns: LED off | LED on | FORMANT follow | FORMANT hold" % t, fill=(230, 230, 230))
        full = Image.new("RGB", (im.width, im.height + 22)); full.paste(cap, (0, 0)); full.paste(im, (0, 22))
        full.save(os.path.join(outd, "faceplate_%s_2x.png" % t))
        full.resize((full.width * 2, full.height * 2), Image.NEAREST).save(os.path.join(outd, "faceplate_%s_4x.png" % t))
    if len(sys.argv) > 4:
        truth_check(before, after, sys.argv[4], outd)


main()

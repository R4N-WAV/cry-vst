#!/usr/bin/env python3
"""Generate the Cry logo and the panel's printed (silkscreen) layer.

    python3 ui/src/make_print.py

Outputs (ui/out/):
  logo_cry.png          the logo alone, white on transparent, worn
  logo_cry_preview.png  the logo on black (for review)
  print_mask.png        full-panel silkscreen mask (L, 255 = ink), PX px per logical px
  print_bump.png        ink-thickness height map for the same layer
  panel_wear.png        paint wear/scratch map for the faceplate

The letterforms are original: heavy, wide, low glyphs with blade cuts, a spike tail on the c,
a hooked descender on the y and one thin slit through the word. Wear imitates an old silkscreen:
faded patches, ink flaking off in chips, chipped edges and the odd crack, not a grunge texture.
"""
import json
import math
import os

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "out")
PX = 4  # texture pixels per logical pixel
L = json.load(open(os.path.join(HERE, "layout.json")))
FONT = "/usr/share/fonts/opentype/inter/InterDisplay-Bold.otf"

# ------------------------------------------------------------------ glyphs
# Unit em: x-height 1.0, baseline y = 0, y up.
T = 0.27   # stroke


def glyph_c():
    w = 1.36
    return w, [[(0.24, 1), (w, 1), (w - 0.13, 1 - T), (T + 0.1, 1 - T), (T, 1 - T - 0.1), (T, T),
                (w - 0.06, T), (w + 0.04, 0), (0.1, 0), (0, 0.1), (0, 0.76)]]


def glyph_r():
    w = 1.12
    return w, [[(0, 0), (0, 1), (w - 0.22, 1), (w, 0.78), (w, 0.6), (w - T, 0.6),
                (w - T, 1 - T), (T, 1 - T), (T, 0.12), (T - 0.07, 0)]]


def glyph_y():
    w = 1.34
    return w, [[(0, 1), (T, 1), (T, 0.57), (w - T, 0.57), (w - T, 1), (w, 1), (w, -0.15), (w - 0.22, -0.38),
                (0.12, -0.38), (0.02, -0.38 + T), (w - T - 0.07, -0.38 + T), (w - T, -0.2), (w - T, 0.3),
                (0.21, 0.3), (0, 0.51)]]


GAP = 0.16


def logo_polys():
    ink, x0 = [], 0.0
    for w, polys in (glyph_c(), glyph_r(), glyph_y()):
        ink += [[(x + x0, y) for x, y in poly] for poly in polys]
        x0 += w + GAP
    total = x0 - GAP
    cuts = [[(-0.7, 0.648), (total + 0.2, 0.648), (total + 0.2, 0.632), (-0.7, 0.632)]]   # slit
    return ink, cuts


def draw_logo(height_px, wear=True, seed=7):
    """(L image, origin) of the word at x-height height_px; origin = pixel of em point (0, 1)."""
    ink, cuts = logo_polys()
    xs = [x for poly in ink for x, _ in poly]
    ys = [y for poly in ink for _, y in poly]
    pad = 0.08
    x_min, x_max, y_min, y_max = min(xs) - pad, max(xs) + pad, min(ys) - pad, max(ys) + pad
    W, H = int((x_max - x_min) * height_px), int((y_max - y_min) * height_px)
    ss = 4
    img = Image.new("L", (W * ss, H * ss), 0)
    d = ImageDraw.Draw(img)

    def tr(p):
        return ((p[0] - x_min) * height_px * ss, (y_max - p[1]) * height_px * ss)

    for poly in ink:
        d.polygon([tr(p) for p in poly], fill=255)
    for poly in cuts:
        d.polygon([tr(p) for p in poly], fill=0)
    img = img.resize((W, H), Image.LANCZOS)
    a = np.asarray(img).astype(np.float32) / 255.0
    if wear:
        a = print_wear(a, seed=seed, scale=height_px / 40.0, amount=0.07)
    origin = (int(round(-x_min * height_px)), int(round((y_max - 1) * height_px)))
    return Image.fromarray(np.clip(a * 255, 0, 255).astype(np.uint8)), origin


# ------------------------------------------------------------------ noise
def value_noise(shape, cell, rng):
    h, w = shape
    gh, gw = int(h / cell) + 3, int(w / cell) + 3
    g = rng.random((gh, gw)).astype(np.float32)
    img = Image.fromarray((g * 255).astype(np.uint8)).resize((int(gw * cell), int(gh * cell)), Image.BICUBIC)
    return np.asarray(img, dtype=np.float32)[:h, :w] / 255.0


def fbm(shape, cell, rng, octaves=4):
    acc, amp, tot = 0.0, 1.0, 0.0
    for o in range(octaves):
        acc = acc + amp * value_noise(shape, max(1.0, cell / 2 ** o), rng)
        tot += amp
        amp *= 0.5
    return acc / tot


def norm01(x):
    lo, hi = np.percentile(x, 1), np.percentile(x, 99)
    return np.clip((x - lo) / (hi - lo + 1e-9), 0, 1)


def print_wear(a, seed=1, scale=1.0, amount=1.0):
    """Old silkscreen: ink faded in patches, flaked off in sharp-edged chips, chipped along edges,
    with a few hairline cracks. `scale` ~ texture px per logical px; `amount` 0..1."""
    rng = np.random.default_rng(seed)
    h, w = a.shape
    # where the print has been handled most (broad zones)
    zone = norm01(fbm(a.shape, 60 * scale, rng, 3))
    # 1. fading: ink thinned in broad patches (still visible, just weaker)
    fade = 1.0 - amount * 0.38 * np.clip((zone - 0.45) * 2.2, 0, 1) - 0.08 * norm01(fbm(a.shape, 9 * scale, rng, 2))
    # 2. flakes: sharp-edged chips of missing ink, more of them in the worn zones
    flake_n = norm01(fbm(a.shape, 4.0 * scale, rng, 3))
    thr = 1.0 - amount * (0.02 + 0.30 * np.clip((zone - 0.5) * 2.0, 0, 1))
    flakes = (flake_n < thr).astype(np.float32)
    # 3. chipped edges: near glyph edges, bite small pieces out
    blur = np.asarray(Image.fromarray((a * 255).astype(np.uint8)).filter(
        ImageFilter.GaussianBlur(1.2 * scale)), np.float32) / 255.0
    edge = (blur > 0.15) & (blur < 0.85)
    chip_n = norm01(value_noise(a.shape, 1.6 * scale, rng))
    chips = np.where(edge & (chip_n > 1 - 0.18 * amount), 0.0, 1.0)
    # 4. a few hairline cracks
    cr = Image.new("L", (w, h), 255)
    d = ImageDraw.Draw(cr)
    for _ in range(int(3 + 4 * amount * (w * h) / (900 * 250))):
        x, y = rng.uniform(0, w), rng.uniform(0, h)
        pts = [(x, y)]
        ang = rng.uniform(0, math.pi)
        for _ in range(int(rng.integers(4, 10))):
            ang += rng.normal(0, 0.6)
            step = rng.uniform(2, 6) * scale
            x, y = x + step * math.cos(ang), y + step * math.sin(ang)
            pts.append((x, y))
        d.line(pts, fill=0, width=max(1, int(0.5 * scale)))
    out = a * fade * flakes * chips * (np.asarray(cr, np.float32) / 255.0)
    return np.clip(out, 0, 1)


# ------------------------------------------------------------------ panel print
def text(d, xy, s, size, anchor="mm"):
    f = ImageFont.truetype(FONT, int(size * PX))
    d.text((xy[0] * PX, xy[1] * PX), s, font=f, fill=255, anchor=anchor)


def make_print():
    P = L["panel"]
    W, H = P["w"] * PX, P["h"] * PX
    img = Image.new("L", (W, H), 0)
    d = ImageDraw.Draw(img)
    k = L["pitch"]
    cx, cy = k["cx"] * PX, k["cy"] * PX
    n = 2 * k["range_st"] // k["tick_step_st"]
    for i in range(n + 1):
        v = -k["range_st"] + i * k["tick_step_st"]
        ang = math.radians(v / k["range_st"] * k["sweep_deg"] / 2)
        labelled = v % 6 == 0
        even = v % 2 == 0
        r0 = k["tick_r0"] * PX
        r1 = (k["tick_r1"] - (0 if even else 3) + (4 if labelled and abs(v) == 6 else 0)) * PX
        p0 = (cx + r0 * math.sin(ang), cy - r0 * math.cos(ang))
        p1 = (cx + r1 * math.sin(ang), cy - r1 * math.cos(ang))
        d.line([p0, p1], fill=255, width=int((2.3 if even else 1.8) * PX))
        if labelled:
            lab = "0" if v == 0 else ("%+d" % v).replace("-", "−")
            rl = k["label_r"] + (5 if abs(v) == 6 else 0)
            text(d, (k["cx"] + rl * math.sin(ang), k["cy"] - rl * math.cos(ang)), lab, 12.5)
    text(d, tuple(k["label_xy"]), k["label"], 15)
    text(d, tuple(k["sublabel_xy"]), k["sublabel"], 8.5)
    b = L["button_inout"]
    text(d, tuple(b["label_xy"]), b["label"], 12.5)
    sw = L["switch"]
    text(d, tuple(sw["title_xy"]), sw["title"], 15)
    text(d, tuple(sw["left_xy"]), sw["left"], 12.5)
    text(d, tuple(sw["right_xy"]), sw["right"], 12.5)
    mx = L["mix"]   # v1.5.0 trim screw: MIX above, minus left, plus right (proportions after the reference)
    text(d, tuple(mx["label_xy"]), mx["label"], mx["label_size"])
    text(d, tuple(mx["minus_xy"]), "\u2212", mx["mark_size"])
    text(d, tuple(mx["plus_xy"]), "+", mx["mark_size"])
    a = np.asarray(img).astype(np.float32) / 255.0
    a = print_wear(a, seed=8, scale=PX, amount=0.18)
    lg = L["logo"]
    logo, org = draw_logo(lg["h"] * PX, wear=True, seed=11)
    layer = Image.new("L", img.size, 0)
    layer.paste(logo, (lg["x"] * PX - org[0], lg["y"] * PX - org[1]))
    a = np.maximum(a, np.asarray(layer, np.float32) / 255.0)
    mask = Image.fromarray(np.clip(a * 255, 0, 255).astype(np.uint8))
    mask.save(os.path.join(OUT, "print_mask.png"))
    mask.filter(ImageFilter.GaussianBlur(PX * 0.3)).save(os.path.join(OUT, "print_bump.png"))


def make_wear(seed=5):
    """Two maps for the faceplate (L images):
    panel_wear.png   hairline scratches, screwdriver scuffs round the screws, rare edge chips;
    panel_stain.png  faint water-stain squiggles and smudges (dried drops, wiped dust)."""
    P = L["panel"]
    S = 6
    W, H = P["w"] * S, P["h"] * S
    rng = np.random.default_rng(seed)
    sc = Image.new("L", (W, H), 0)
    d = ImageDraw.Draw(sc)
    for _ in range(110):
        x, y = rng.uniform(0, W), rng.uniform(0, H)
        ang = rng.uniform(0, math.pi)
        ln = rng.uniform(2, 18) * S
        d.line([(x, y), (x + ln * math.cos(ang), y + ln * math.sin(ang))], fill=int(rng.uniform(40, 150)), width=1)
    r = L["screw_r"]
    for (sx, sy) in L["screws"]:
        for _ in range(9):
            a0 = rng.uniform(0, 2 * math.pi)
            r0 = rng.uniform(r + 1, r + 5) * S
            x, y = sx * S + r0 * math.cos(a0), sy * S + r0 * math.sin(a0)
            t = a0 + math.pi / 2 + rng.normal(0, 0.3)
            ln = rng.uniform(1.5, 5) * S
            d.line([(x, y), (x + ln * math.cos(t), y + ln * math.sin(t))], fill=170, width=2)
    m = np.asarray(sc, np.float32) / 255.0 * 0.8
    yy, xx = np.mgrid[0:H, 0:W]
    de = np.minimum(np.minimum(xx, W - 1 - xx), np.minimum(yy, H - 1 - yy)) / S
    m += ((de < 1.0) & (norm01(fbm((H, W), 2 * S, rng, 2)) > 0.85)).astype(np.float32) * 0.5
    Image.fromarray(np.clip(m * 255, 0, 255).astype(np.uint8)).save(os.path.join(OUT, "panel_wear.png"))
    # stains: iso-lines of a warped noise field give thin wandering rings like dried water marks,
    # gated so only a few patches have them; plus a couple of soft smudges
    n = fbm((H, W), 22 * S, rng, 4)
    warp = fbm((H, W), 9 * S, rng, 3)
    f = n * 3.0 + warp * 1.0
    lines = np.clip(1.0 - np.abs((f % 1.0) - 0.5) * 40.0, 0, 1)
    gate = np.clip((norm01(fbm((H, W), 70 * S, rng, 2)) - 0.62) * 4, 0, 1)
    smudge = np.clip((norm01(fbm((H, W), 30 * S, rng, 3)) - 0.8) * 3, 0, 1) * 0.12
    st = np.clip(lines * gate * 0.8 + smudge, 0, 1)
    Image.fromarray((st * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(0.6 * S / 4)).save(
        os.path.join(OUT, "panel_stain.png"))


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    logo, _ = draw_logo(240, wear=True, seed=11)
    Image.merge("RGBA", [Image.new("L", logo.size, 255)] * 3 + [logo]).save(os.path.join(OUT, "logo_cry.png"))
    bg = Image.new("RGB", logo.size, (0, 0, 0))
    bg.paste((255, 255, 255), (0, 0), logo)
    bg.save(os.path.join(OUT, "logo_cry_preview.png"))
    make_print()
    make_wear()
    print("wrote", os.path.abspath(OUT))

#!/usr/bin/env python3
"""Generate the Cry logo and the panel's printed layer (white silkscreen).

    python3 ui/src/make_print.py

Outputs (ui/out/):
  logo_cry.png          the logo alone, white on transparent, distressed
  logo_cry_preview.png  the logo on black (for review)
  print_mask.png        full-panel silkscreen mask (L, 255 = paint), PX px per logical px
  print_bump.png        paint-thickness height map for the same layer

The letterforms are original: wide, low, angular glyphs with 45-degree chamfers,
a stencil gap and one horizontal cut running through all three letters, then
eroded with a procedural grunge mask.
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
FONT_BOLD = "/usr/share/fonts/opentype/inter/InterDisplay-Bold.otf"
FONT_XBOLD = "/usr/share/fonts/opentype/inter/InterDisplay-ExtraBold.otf"

# ------------------------------------------------------------------ glyphs
# Unit em: x-height 1.0, baseline y = 0, y up. Thin, wide, low letterforms with blade
# terminals (angled cuts), a spike tail on the c and a hooked descender on the y.
T = 0.17   # stroke


def glyph_c():
    w = 1.32
    outer = [(0.2, 1), (w, 1), (w - 0.1, 1 - T), (T + 0.09, 1 - T), (T, 1 - T - 0.09), (T, T + 0.06),
             (T + 0.06, T), (w - 0.06, T), (w + 0.04, 0), (-0.46, 0), (-0.02, 0.11), (0, 0.13), (0, 0.8)]
    return w, [outer]


def glyph_r():
    w = 1.08
    outer = [(0, 0), (0, 1), (w - 0.17, 1), (w, 0.83), (w, 0.58), (w - T, 0.64), (w - T, 0.76),
             (w - T - 0.07, 1 - T), (T, 1 - T), (T, 0.12), (T - 0.05, 0)]
    return w, [outer]


def glyph_y():
    w = 1.3
    outer = [(0, 1), (T, 1), (T, 0.53), (T + 0.06, 0.47), (w - T, 0.47), (w - T, 1), (w, 1), (w, -0.17),
             (w - 0.19, -0.36), (-0.2, -0.36), (0.02, -0.36 + T), (w - T - 0.07, -0.36 + T), (w - T, -0.12),
             (w - T, 0.3), (0.19, 0.3), (0, 0.49)]
    return w, [outer]


LOGO_GAP = 0.15


def logo_polys():
    """All ink polygons in em units, plus the cut polygons (ink removed)."""
    ink, x0 = [], 0.0
    for w, polys in (glyph_c(), glyph_r(), glyph_y()):
        ink += [[(x + x0, y) for x, y in poly] for poly in polys]
        x0 += w + LOGO_GAP
    total = x0 - LOGO_GAP
    cuts = [
        # one long hairline slit across the word, and a second shorter one lower down
        [(-0.6, 0.655), (total + 0.2, 0.655), (total + 0.2, 0.63), (-0.6, 0.63)],
        [(0.4, 0.215), (2.2, 0.215), (2.2, 0.2), (0.4, 0.2)],
        # notch in the c stem and a slash through the y's right stem
        [(-0.01, 0.43), (T + 0.01, 0.47), (T + 0.01, 0.43), (-0.01, 0.39)],
    ]
    xy = 1.32 + 1.08 + 2 * LOGO_GAP
    cuts.append([(xy + 1.3 - T - 0.02, 0.1), (xy + 1.32, 0.16), (xy + 1.32, 0.13), (xy + 1.3 - T - 0.02, 0.07)])
    return ink, cuts, total


def draw_logo(height_px, distress=True, seed=7):
    """L image (255 = ink) of the word at x-height height_px, and the pixel of em point (0, 1)."""
    ink, cuts, total = logo_polys()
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
    if distress:
        a = scratchy(a, seed=seed, scale=height_px / 56.0)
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


def grunge(shape, seed=1, strength=1.0, scale=1.0):
    """Wear mask in [0,1]: mostly solid ink with chipped-out flecks, pits and a few hairline scratches."""
    rng = np.random.default_rng(seed)
    h, w = shape
    m = np.ones(shape, np.float32)
    # chips: thresholded fine noise, gated by a coarse field so wear clusters in patches
    patch = fbm(shape, 80 * scale, rng)
    chips = fbm(shape, 6 * scale, rng, octaves=3)
    thr = 0.30 + 0.25 * np.clip((patch - 0.45) * 3, 0, 1) * strength
    m *= np.clip((chips - (1 - thr)) * -12 + 1, 0, 1)
    # pits and speckle
    pits = value_noise(shape, 2.0 * scale, rng)
    m *= np.where(pits > 1 - 0.04 * strength, 0.0, 1.0)
    speck = rng.random(shape)
    m *= np.where(speck > 1 - 0.02 * strength, 0.0, 1.0)
    # slight ink-density variation
    m *= 0.9 + 0.1 * fbm(shape, 30 * scale, rng)
    sc = Image.new("L", (w, h), 255)
    d = ImageDraw.Draw(sc)
    for _ in range(int(6 * strength)):
        x, y = rng.uniform(0, w), rng.uniform(0, h)
        ang = rng.normal(-0.15, 0.3)
        ln = rng.uniform(0.04, 0.18) * w
        d.line([(x, y), (x + ln * math.cos(ang), y + ln * math.sin(ang))], fill=0, width=max(1, int(0.8 * scale)))
    m *= np.asarray(sc, np.float32) / 255.0
    return np.clip(m, 0, 1)


def scratchy(a, seed=7, scale=1.0):
    """Distressed-print look: rough eroded edges, dense fine speckle, short horizontal scratches."""
    rng = np.random.default_rng(seed)
    h, w = a.shape
    # rough edges: blur, then threshold against noise
    blur = np.asarray(Image.fromarray((a * 255).astype(np.uint8)).filter(
        ImageFilter.GaussianBlur(0.9 * scale)), np.float32) / 255.0
    n = fbm(a.shape, 2.5 * scale, rng, octaves=3)
    edge = np.clip((blur - 0.5 + (n - 0.5) * 0.7) * 24 + 0.5, 0, 1)
    out = np.minimum(a, edge)
    # speckle at two sizes, denser in patches
    patch = fbm(a.shape, 40 * scale, rng)
    dens = 0.015 + 0.10 * np.clip((patch - 0.5) * 3, 0, 1)
    out *= (value_noise(a.shape, 1.2 * scale, rng) > dens).astype(np.float32)
    out *= (value_noise(a.shape, 0.6 * scale, rng) > dens * 0.7).astype(np.float32)
    # short horizontal scratches
    sc = Image.new("L", (w, h), 255)
    d = ImageDraw.Draw(sc)
    for _ in range(int(45 * (w * h) / (1500 * 500))):
        x, y = rng.uniform(-50, w), rng.uniform(0, h)
        ln = rng.uniform(6, 60) * scale
        dy = rng.normal(0, 0.03) * ln
        d.line([(x, y), (x + ln, y + dy)], fill=0, width=max(1, int(rng.uniform(0.4, 1.0) * scale)))
    out *= np.asarray(sc, np.float32) / 255.0
    return np.clip(out, 0, 1)


# ------------------------------------------------------------------ panel print
def text(d, xy, s, size, font=FONT_BOLD, anchor="mm", spacing=0.0):
    f = ImageFont.truetype(font, int(size * PX))
    if spacing:
        # manual letter spacing
        widths = [f.getlength(ch) for ch in s]
        tw = sum(widths) + spacing * PX * (len(s) - 1)
        x = xy[0] * PX - (tw / 2 if anchor[0] == "m" else 0)
        for ch, wd in zip(s, widths):
            d.text((x, xy[1] * PX), ch, font=f, fill=255, anchor="l" + anchor[1])
            x += wd + spacing * PX
    else:
        d.text((xy[0] * PX, xy[1] * PX), s, font=f, fill=255, anchor=anchor)


def make_print():
    P = L["panel"]
    W, H = P["w"] * PX, P["h"] * PX
    img = Image.new("L", (W, H), 0)
    d = ImageDraw.Draw(img)
    # logo
    lg = L["logo"]
    logo, org = draw_logo(lg["h"] * PX, distress=True, seed=11)
    logo_layer = Image.new("L", img.size, 0)
    logo_layer.paste(logo, (lg["x"] * PX - org[0], lg["y"] * PX - org[1]))
    s = L["subtitle"]
    text(d, (s["x"], s["y"]), s["text"], 10.5, anchor="lm", spacing=2.2)
    # pitch scale
    k = L["pitch"]
    cx, cy = k["cx"] * PX, k["cy"] * PX
    n = 2 * k["range_st"]
    for i in range(n + 1):
        ang = math.radians(-k["sweep_deg"] / 2 + k["sweep_deg"] * i / n)
        major = (i - k["range_st"]) % 6 == 0
        r0 = (k["tick_r0"] - (4 if major else 0)) * PX
        r1 = (k["tick_r1"] + (3 if major else 0)) * PX
        wdt = (3.2 if major else 2.0) * PX
        p0 = (cx + r0 * math.sin(ang), cy - r0 * math.cos(ang))
        p1 = (cx + r1 * math.sin(ang), cy - r1 * math.cos(ang))
        d.line([p0, p1], fill=255, width=int(wdt))
        if major:
            v = i - k["range_st"]
            lab = "0" if v == 0 else ("%+d" % v)
            rl = k["label_r"]
            text(d, (k["cx"] + rl * math.sin(ang), k["cy"] - rl * math.cos(ang)), lab, 17)
    text(d, (k["cx"], k["cy"] + 132), k["label"], 21, spacing=3.0)
    text(d, (k["cx"], k["cy"] + 152), "SEMITONES", 9.5, spacing=2.0)
    # in/out
    b = L["button_inout"]
    text(d, ((b["cx"] + L["led_inout"]["cx"]) / 2, b["cy"] + 50), b["label"], 15, spacing=1.2)
    # switch
    sw = L["switch"]
    text(d, (sw["cx"], sw["cy"] - 74), sw["title"], 17, spacing=2.4)
    text(d, (sw["cx"] - 70, sw["cy"]), sw["left"], 15, spacing=1.2)
    text(d, (sw["cx"] + 72, sw["cy"]), sw["right"], 15, spacing=1.2)
    a = np.asarray(img).astype(np.float32) / 255.0
    # printing is imperfect: slight wear everywhere, heavier wear on the logo region
    wear = grunge(a.shape, seed=3, strength=0.12, scale=PX / 2)
    a = np.maximum(a * wear, np.asarray(logo_layer, np.float32) / 255.0)
    mask = Image.fromarray(np.clip(a * 255, 0, 255).astype(np.uint8))
    mask.save(os.path.join(OUT, "print_mask.png"))
    bump = mask.filter(ImageFilter.GaussianBlur(PX * 0.35))
    bump.save(os.path.join(OUT, "print_bump.png"))
    return mask


def make_wear(seed=5):
    """Paint-wear map for the panel (L, 0..255): soft lighter blotches where the paint is thin,
    plus fine hairline scratches and scuffs. Used by the Blender material for colour and roughness."""
    P = L["panel"]
    S = 2  # px per logical px is enough for this layer
    W, H = P["w"] * S, P["h"] * S
    rng = np.random.default_rng(seed)
    blot = fbm((H, W), 70 * S, rng, octaves=5)
    m = np.clip((blot - 0.52) * 3.0, 0, 1) ** 1.5 * 0.55
    fine = fbm((H, W), 8 * S, rng, octaves=3)
    m += np.clip((fine - 0.62) * 4, 0, 1) * 0.25
    sc = Image.new("L", (W, H), 0)
    d = ImageDraw.Draw(sc)
    for _ in range(260):
        x, y = rng.uniform(0, W), rng.uniform(0, H)
        ang = rng.uniform(0, math.pi) if rng.random() < 0.5 else rng.normal(0, 0.25)
        ln = rng.uniform(4, 60) * S
        d.line([(x, y), (x + ln * math.cos(ang), y + ln * math.sin(ang))], fill=int(rng.uniform(60, 200)), width=1)
    # scuffs near the screws and edges (handling wear)
    for (sx, sy) in L["screws"]:
        for _ in range(12):
            a0 = rng.uniform(0, 2 * math.pi)
            r0 = rng.uniform(13, 20) * S
            x, y = sx * S + r0 * math.cos(a0), sy * S + r0 * math.sin(a0)
            d.line([(x, y), (x + rng.normal(0, 6) * S, y + rng.normal(0, 6) * S)], fill=150, width=1)
    m += np.asarray(sc.filter(ImageFilter.GaussianBlur(0.4)), np.float32) / 255.0 * 0.7
    Image.fromarray(np.clip(m * 255, 0, 255).astype(np.uint8)).save(os.path.join(OUT, "panel_wear.png"))


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    logo, _ = draw_logo(300)
    logo_rgba = Image.merge("RGBA", [Image.new("L", logo.size, 255)] * 3 + [logo])
    logo_rgba.save(os.path.join(OUT, "logo_cry.png"))
    bg = Image.new("RGB", logo.size, (0, 0, 0))
    bg.paste((255, 255, 255), (0, 0), logo)
    bg.save(os.path.join(OUT, "logo_cry_preview.png"))
    make_print()
    make_wear()
    print("wrote", os.path.abspath(OUT))

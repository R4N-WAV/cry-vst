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
# Unit em: height 1.0. Polygons (outer) and holes, y up.
T = 0.25   # stroke
CH = 0.2   # chamfer


def glyph_C():
    w = 1.55
    outer = [(w, 1), (CH, 1), (0, 1 - CH), (0, CH), (CH, 0), (w, 0), (w, T), (T + 0.08, T), (T, T + 0.08),
             (T, 1 - T - 0.08), (T + 0.08, 1 - T), (w, 1 - T)]
    return w, [outer], []


def glyph_R():
    w = 1.6
    outer = [(0, 0), (0, 1), (w - CH, 1), (w, 1 - CH), (w, 0.6), (w - 0.16, 0.47), (w, 0.34), (w, 0),
             (w - T, 0), (w - T, 0.27), (w - T - 0.1, 0.36), (T, 0.36), (T, 0)]
    hole = [(T, 0.58), (T, 1 - T), (w - T - 0.08, 1 - T), (w - T, 1 - T - 0.08), (w - T, 0.66), (w - T - 0.08, 0.58)]
    return w, [outer], [hole]


def glyph_Y():
    w = 1.6
    c = w / 2
    outer = [(0, 1), (0.3, 1), (c, 0.6), (w - 0.3, 1), (w, 1), (c + T / 2 + 0.02, 0.42), (c + T / 2, 0),
             (c - T / 2, 0), (c - T / 2 - 0.02, 0.42)]
    return w, [outer], []


def draw_logo(height_px, gap=0.16, distress=True, seed=7):
    """Returns an L image (255 = ink) of the word CRY at the given cap height."""
    glyphs = [glyph_C(), glyph_R(), glyph_Y()]
    total_w = sum(g[0] for g in glyphs) + gap * (len(glyphs) - 1)
    pad = 0.12
    W = int((total_w + 2 * pad + 0.5) * height_px)
    H = int((1 + 2 * pad) * height_px)
    ss = 4  # supersample
    img = Image.new("L", (W * ss, H * ss), 0)
    d = ImageDraw.Draw(img)

    def tr(p, x0):
        return ((pad + x0 + p[0]) * height_px * ss, (pad + 1 - p[1]) * height_px * ss)

    x0 = 0.0
    tail = None
    for i, (w, outers, holes) in enumerate(glyphs):
        for poly in outers:
            d.polygon([tr(p, x0) for p in poly], fill=255)
        for poly in holes:
            d.polygon([tr(p, x0) for p in poly], fill=0)
        if i == 0:
            # blade tail: the C's lower bar runs back under the left edge as a tapered spike
            tail = [tr(p, x0) for p in [(0.12, 0), (-0.42, 0), (-0.34, 0.07), (0.12, 0.07)]]
        x0 += w + gap
    d.polygon(tail, fill=255)
    # stencil cuts: one horizontal cut through every letter, plus a short notch in the C stem
    cut_y = 0.47
    d.rectangle([tr((-0.5, cut_y + 0.022), 0), tr((total_w + 0.5, cut_y - 0.022), 0)], fill=0)
    d.polygon([tr(p, 0) for p in [(0, 0.74), (T, 0.74), (T, 0.70), (0, 0.66)]], fill=0)
    # small forward slash cut in the R leg and the Y stem (speed marks)
    xr = glyphs[0][0] + gap
    d.polygon([tr(p, xr) for p in [(1.33, 0.14), (1.62, 0.14), (1.62, 0.11), (1.36, 0.11)]], fill=0)
    xy = xr + glyphs[1][0] + gap
    d.polygon([tr(p, xy) for p in [(0.65, 0.18), (0.95, 0.24), (0.95, 0.21), (0.65, 0.15)]], fill=0)
    img = img.resize((W, H), Image.LANCZOS)
    a = np.asarray(img).astype(np.float32) / 255.0
    if distress:
        a *= grunge(a.shape, seed=seed, strength=1.0, scale=height_px / 56.0)
    return Image.fromarray(np.clip(a * 255, 0, 255).astype(np.uint8))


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
    logo = draw_logo(lg["h"] * PX, distress=False)
    pad_px = int(0.12 * lg["h"] * PX)
    img.paste(logo, (lg["x"] * PX - pad_px - int(0.42 * lg["h"] * PX) + int(0.42 * lg["h"] * PX), lg["y"] * PX - pad_px), logo)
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
    logo_wear = grunge(a.shape, seed=11, strength=1.0, scale=PX * 0.7)
    yy, xx = np.mgrid[0:H, 0:W]
    in_logo = (xx < (lg["x"] + 300) * PX) & (yy < (lg["y"] + lg["h"] + 6) * PX)
    a = a * np.where(in_logo, logo_wear, wear)
    mask = Image.fromarray(np.clip(a * 255, 0, 255).astype(np.uint8))
    mask.save(os.path.join(OUT, "print_mask.png"))
    bump = mask.filter(ImageFilter.GaussianBlur(PX * 0.35))
    bump.save(os.path.join(OUT, "print_bump.png"))
    return mask


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    logo = draw_logo(300)
    logo_rgba = Image.merge("RGBA", [Image.new("L", logo.size, 255)] * 3 + [logo])
    logo_rgba.save(os.path.join(OUT, "logo_cry.png"))
    bg = Image.new("RGB", logo.size, (0, 0, 0))
    bg.paste((255, 255, 255), (0, 0), logo)
    bg.save(os.path.join(OUT, "logo_cry_preview.png"))
    make_print()
    print("wrote", os.path.abspath(OUT))

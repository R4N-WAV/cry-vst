"""Installer artwork from the Cobalt renders (run from the repository root):
    python3 installer/make_art.py
Writes installer/welcome.bmp (164x314, MUI2 welcome/finish sidebar), installer/header.bmp (150x57)
and installer/cry.ico (the knob)."""
import os

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
RES = os.path.join(HERE, "..", "plugin", "resource")
OUT = os.path.join(HERE, "..", "ui", "out")
bg = Image.open(os.path.join(RES, "bg_cobalt.png")).convert("RGB")      # 1160 x 400
knobs = Image.open(os.path.join(RES, "knob_cobalt.png")).convert("RGB")
logo = Image.open(os.path.join(OUT, "logo_cry.png")).convert("RGBA")
KW, KH = 224, 220                                                          # one knob frame (2x)


def plate(w, h, seed=3):
    """Synthesised powder-coated plate matching the render: its mean colour, its fine grain, a soft
    variation and the panel's top-left key light (tiling a crop shows seams)."""
    patch = np.asarray(bg.crop((680, 300, 860, 390))).astype(np.float32)
    mean = patch.reshape(-1, 3).mean(0)
    hp = patch - np.asarray(Image.fromarray(patch.astype(np.uint8)).filter(ImageFilter.GaussianBlur(3))).astype(np.float32)
    sigma = hp.std()
    rng = np.random.default_rng(seed)
    g = rng.normal(0, 1, (h, w)).astype(np.float32)
    g = np.asarray(Image.fromarray(np.clip(g * 40 + 128, 0, 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(0.6))).astype(np.float32) - 128
    g *= sigma / max(1e-6, g.std())
    low = rng.normal(0, 1, (h // 40 + 2, w // 40 + 2)).astype(np.float32)
    low = np.asarray(Image.fromarray(np.clip(low * 30 + 128, 0, 255).astype(np.uint8)).resize((w, h), Image.BICUBIC)).astype(np.float32) - 128
    yy, xx = np.mgrid[0:h, 0:w]
    light = 1.1 - 0.2 * (xx / w * 0.4 + yy / h * 0.6)
    a = (mean[None, None, :] * (1 + low[..., None] * 0.0008) + g[..., None]) * light[..., None]
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))


def knob(frame=60):
    i = frame
    return knobs.crop(((i % 10) * KW, (i // 10) * KH, (i % 10 + 1) * KW, (i // 10 + 1) * KH))


def soft_circle(size, r_in, r_out):
    yy, xx = np.mgrid[0:size[1], 0:size[0]]
    d = np.hypot(xx - size[0] / 2, yy - size[1] / 2)
    return Image.fromarray((np.clip((r_out - d) / (r_out - r_in), 0, 1) * 255).astype(np.uint8))


def paste_logo(img, width, xy):
    lg = logo.resize((width, int(logo.height * width / logo.width)), Image.LANCZOS)
    img.paste(lg, xy, lg)


# welcome / finish sidebar (MUI2 stretches 164x314)
W, H = 164 * 2, 314 * 2
side = plate(W, H)
paste_logo(side, 220, (54, 60))
k = knob(60)
side.paste(k, ((W - KW) // 2, 300), soft_circle((KW, KH), 92, 108))
side.resize((164, 314), Image.LANCZOS).save(os.path.join(HERE, "welcome.bmp"))

# page header
hdr = plate(300, 114)
paste_logo(hdr, 150, (130, 36))
hdr.resize((150, 57), Image.LANCZOS).save(os.path.join(HERE, "header.bmp"))

# icon: the knob on transparency
k = knob(48)
c = k.crop((KW // 2 - 82, KH // 2 - 86, KW // 2 + 82, KH // 2 + 78))
mask = soft_circle(c.size, 70, 75)
ic = Image.new("RGBA", c.size, (0, 0, 0, 0))
ic.paste(c, (0, 0), mask)
ic.resize((256, 256), Image.LANCZOS).save(os.path.join(HERE, "cry.ico"), sizes=[(16, 16), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
print("installer art written")

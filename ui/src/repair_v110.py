"""v1.1.0 faceplate repair: off LED and FORMANT switch, applied to the shipped v1.0.0 bitmaps.

    python3 ui/src/repair_v110.py RENDER_ROOT [--before DIR]

RENDER_ROOT/<theme>/ holds the renders of `scene.py --assets ... --only switch` and `--only glow`:
glow_in.png / glow_out.png (GLOW_RECT with the LED lit / dark) and switch_follow.png / switch_hold.png.

Why: v1.0.0 rendered bg.png with the LED lit, so the LED's green glow was baked into the panel around
the IN/OUT sprite. The OUT sprite (no glow) was feathered into that glowing panel and showed as a dark
rectangle. scene.py now renders the background with the LED dark (a full re-render gives a correct set
directly); this script repairs the shipped bitmaps without re-rendering the whole panel:

  g     = glow ratio, measured per colour channel in linear light from the glow_in / glow_out pair
          (normalised convolution over the bare panel, so the LED and button footprints are bridged)
  bg    = bg_v100 / (1 + g)                     the panel with the LED dark
  OUT   = the OUT render, re-feathered into the corrected panel
  IN    = the IN render with its glow multiplied by a taper T that reaches 0 at the sprite edge
          (factor (1 + g T) / (1 + g)), re-feathered into the corrected panel, so the lit state has no
          edge either
  switch: both states re-rendered (same camera, lights and pivot; HOLD's throw solved so its lever
          projects to the mirror image of FOLLOW's), feathered into the panel as pack_assets.py does

Writes plugin/resource/{bg,inout,switch}_<theme>.png. Knob sprites are untouched: the glow is below
one 8-bit step long before the knob rectangle (checked and printed).
"""
import os
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
RES = os.path.join(ROOT, "plugin", "resource")
THEMES = ["cobalt", "cerulean", "steel", "ultramarine"]
S = 2
FEATHER = 8
INOUT = (28, 108, 126, 168)
SWITCH = (408, 80, 468, 136)
KNOB = (212, 36, 324, 146)
GLOW_RECT = (0, 60, 180, 200)
LED = (56, 140, 4)
BUTTON = (98, 140, 11)
SCREW = (22, 100, 15)      # the top-left panel screw: its rim reflects the LED


def load(p):
    return np.asarray(Image.open(p).convert("RGB")).astype(np.float64)


def save(a, path):
    Image.fromarray(np.clip(a + 0.5, 0, 255).astype(np.uint8)).save(path, optimize=True)


def to_lin(a):
    a = a / 255.0
    return np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)


def to_srgb(a):
    a = np.clip(a, 0.0, 1.0)
    return 255.0 * np.where(a <= 0.0031308, a * 12.92, 1.055 * a ** (1 / 2.4) - 0.055)


def feather_mask(h, w):
    y = np.minimum(np.arange(h), np.arange(h)[::-1])[:, None]
    x = np.minimum(np.arange(w), np.arange(w)[::-1])[None, :]
    return np.clip(np.minimum(x, y) / FEATHER, 0.0, 1.0)[..., None]


def blur(a, sigma):
    r = int(3 * sigma)
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2)
    k /= k.sum()
    pad = [(r, r), (r, r)] + [(0, 0)] * (a.ndim - 2)
    p = np.pad(a, pad, mode="edge")
    p = np.apply_along_axis(lambda v: np.convolve(v, k, "valid"), 0, p)
    return np.apply_along_axis(lambda v: np.convolve(v, k, "valid"), 1, p)


def px(rect):
    return [v * S for v in rect]


def footprint(h, w, x0, y0, soft=4.0):
    """1 on the bare panel, 0 on the LED and button (logical circles grown by a margin), soft edge."""
    yy, xx = np.mgrid[0:h, 0:w]
    m = np.ones((h, w))
    for cx, cy, r, grow in ((LED[0], LED[1], LED[2], 5.0), (BUTTON[0], BUTTON[1], BUTTON[2], 8.0)):
        d = np.hypot(xx + x0 + 0.5 - cx * S, yy + y0 + 0.5 - cy * S) - (r + grow) * S
        m = np.minimum(m, np.clip(d / (soft * S), 0.0, 1.0))
    return m


def glow_ratio(d):
    """g (H x W x 3, linear light) over GLOW_RECT: glow_in / glow_out - 1 on the bare panel.

    The two renders are noisy (64 samples, denoised), so the per-pixel ratio is reduced to a polar
    profile around the LED: the median of each (radius, angle) sector over bare-panel pixels, smoothed
    across neighbouring sectors and interpolated back. Sectors keep the button's shadow (it shades the
    panel to the LED's right); the median removes render noise, which would otherwise be imprinted on
    the panel. Values below 0.1 % are set to zero (well under one 8-bit step).
    """
    gi, go = to_lin(load(os.path.join(d, "glow_in.png"))), to_lin(load(os.path.join(d, "glow_out.png")))
    gx0, gy0, _, _ = px(GLOW_RECT)
    h, w = gi.shape[:2]
    yy, xx = np.mgrid[0:h, 0:w]
    dscrew = np.hypot(xx + gx0 + 0.5 - SCREW[0] * S, yy + gy0 + 0.5 - SCREW[1] * S) - (SCREW[2] + 2) * S
    M = (footprint(h, w, gx0, gy0, soft=1.0) >= 1.0) & (dscrew > 0)
    raw = gi / np.maximum(go, 1e-9) - 1.0
    dx, dy = xx + gx0 + 0.5 - LED[0] * S, yy + gy0 + 0.5 - LED[1] * S
    rho, th = np.hypot(dx, dy), np.arctan2(dy, dx)
    RS, NT = 3.0, 48
    ri = np.clip((rho / RS).astype(int), 0, None)
    ti = ((th + np.pi) / (2 * np.pi) * NT).astype(int) % NT
    NR = int(ri.max()) + 1
    prof = np.full((NR, NT, 3), np.nan)
    for c in range(3):
        v = raw[..., c]
        for r_ in range(NR):
            sel_r = M & (ri == r_)
            if not sel_r.any():
                continue
            for t_ in np.unique(ti[sel_r]):
                sel = sel_r & (ti == t_)
                if sel.sum() >= 4:
                    prof[r_, t_, c] = np.median(v[sel])
    # fill empty sectors from the ring's neighbours (circular in angle), then from the next ring out
    for c in range(3):
        for r_ in range(NR):
            row = prof[r_, :, c]
            ok = ~np.isnan(row)
            if ok.any() and not ok.all():
                idx = np.arange(NT)
                row[~ok] = np.interp(idx[~ok], np.concatenate([idx[ok] - NT, idx[ok], idx[ok] + NT]),
                                     np.tile(row[ok], 3))
        for r_ in range(NR - 2, -1, -1):
            row = prof[r_, :, c]
            if np.isnan(row).all():
                prof[r_, :, c] = prof[r_ + 1, :, c]
    prof = np.nan_to_num(prof)
    # smooth: 3 sectors in angle (circular), 3 rings in radius
    k = np.array([0.25, 0.5, 0.25])
    for c in range(3):
        p_ = prof[..., c]
        p_ = sum(k[i] * np.roll(p_, i - 1, axis=1) for i in range(3))
        q_ = np.pad(p_, ((1, 1), (0, 0)), mode="edge")
        prof[..., c] = k[0] * q_[:-2] + k[1] * q_[1:-1] + k[2] * q_[2:]
    # bilinear lookup
    fr, ft = rho / RS - 0.5, (th + np.pi) / (2 * np.pi) * NT - 0.5
    r0 = np.clip(np.floor(fr).astype(int), 0, NR - 1); r1 = np.clip(r0 + 1, 0, NR - 1)
    t0 = np.floor(ft).astype(int) % NT; t1 = (t0 + 1) % NT
    ar, at = np.clip(fr - np.floor(fr), 0, 1)[..., None], (ft - np.floor(ft))[..., None]
    g = ((1 - ar) * ((1 - at) * prof[r0, t0] + at * prof[r0, t1]) + ar * ((1 - at) * prof[r1, t0] + at * prof[r1, t1]))
    # the screw: its own lightly smoothed per-pixel ratio (a specular rim, not diffuse panel)
    Ms = (dscrew <= 0).astype(float)[..., None]
    gs = blur(gi * Ms, 1.5) / np.maximum(blur(go * Ms, 1.5), 1e-9) - 1.0
    wS = np.clip(-dscrew / (2.0 * S), 0.0, 1.0)[..., None]
    g = g * (1 - wS) + np.nan_to_num(gs) * wS
    return np.maximum(g - 0.001, 0.0)


def taper(h, w, width):
    y = np.minimum(np.arange(h), np.arange(h)[::-1])[:, None]
    x = np.minimum(np.arange(w), np.arange(w)[::-1])[None, :]
    t = np.clip((np.minimum(x, y) - FEATHER) / float(width), 0.0, 1.0)
    return (t * t * (3 - 2 * t))[..., None]


def repair(theme, rdir, before_dir=None):
    bg_old = load(os.path.join(RES, "bg_%s.png" % theme))
    io_old = load(os.path.join(RES, "inout_%s.png" % theme))
    if before_dir:
        os.makedirs(before_dir, exist_ok=True)
        for k in ("bg", "inout", "switch"):
            src = os.path.join(RES, "%s_%s.png" % (k, theme))
            Image.open(src).save(os.path.join(before_dir, "%s_%s.png" % (k, theme)))
    g = glow_ratio(rdir)
    gx0, gy0, gx1, gy1 = px(GLOW_RECT)
    # the measurement window must reach glow-free panel at its edges
    edge = max(g[0].max(), g[:, -1].max())
    # fade the correction to exactly zero over the last 24 px of the window's top and right edges
    # (its left and bottom edges are the panel's own edges)
    hh, ww = g.shape[:2]
    yy, xx = np.mgrid[0:hh, 0:ww]
    dist = np.minimum(yy, ww - 1 - xx)
    g *= np.clip(dist / 24.0, 0.0, 1.0)[..., None]
    bg_lin = to_lin(bg_old)
    bg_new_lin = bg_lin.copy()
    bg_new_lin[gy0:gy1, gx0:gx1] = bg_lin[gy0:gy1, gx0:gx1] / (1.0 + g)
    bg_new = to_srgb(bg_new_lin)
    # keep every pixel the correction does not reach bit-identical
    untouched = np.ones(bg_old.shape[:2], bool)
    untouched[gy0:gy1, gx0:gx1] = ~(g.max(axis=2) > 0)
    bg_new[untouched] = bg_old[untouched]

    # IN / OUT: unblend the v1.0.0 sprites (packed = render*m + bg_old*(1-m)) and re-feather
    x0, y0, x1, y1 = px(INOUT)
    h, w = y1 - y0, x1 - x0
    m = feather_mask(h, w)
    cb_old, cb_new = bg_old[y0:y1, x0:x1], bg_new[y0:y1, x0:x1]
    on_p, off_p = io_old[:, :w], io_old[:, w:]
    safe = np.maximum(m, 1e-6)
    on_raw = np.where(m > 0, (on_p - (1 - m) * cb_old) / safe, cb_old)
    off_raw = np.where(m > 0, (off_p - (1 - m) * cb_old) / safe, cb_old)
    gi = g[y0 - gy0:y1 - gy0, x0 - gx0:x1 - gx0]
    T = taper(h, w, 28)
    F = footprint(h, w, x0, y0)[..., None]          # leave the LED and button themselves alone
    fac = 1.0 + F * ((1.0 + gi * T) / (1.0 + gi) - 1.0)
    on_t = to_srgb(to_lin(on_raw) * fac)
    on_new = on_t * m + cb_new * (1 - m)
    off_new = off_raw * m + cb_new * (1 - m)

    # FORMANT switch: new renders, feathered into the panel
    sx0, sy0, sx1, sy1 = px(SWITCH)
    cs = bg_new[sy0:sy1, sx0:sx1]
    ms = feather_mask(sy1 - sy0, sx1 - sx0)
    sw = [load(os.path.join(rdir, "switch_%s.png" % s)) * ms + cs * (1 - ms) for s in ("follow", "hold")]

    # report: glow left at the knob sprite and change outside the glow window
    kx0 = KNOB[0] * S
    knob_g = g[:, max(0, kx0 - gx0):].max() if kx0 < gx1 else 0.0
    save(bg_new, os.path.join(RES, "bg_%s.png" % theme))
    save(np.concatenate([on_new, off_new], axis=1), os.path.join(RES, "inout_%s.png" % theme))
    save(np.concatenate(sw, axis=1), os.path.join(RES, "switch_%s.png" % theme))
    print("%-12s glow at sprite edge %.3f, at window edge %.4f, at knob %.4f; bg pixels changed %d"
          % (theme, float(gi[h // 2, 0].mean()), float(edge), float(knob_g),
             int((np.abs(np.round(bg_new) - bg_old).max(axis=2) > 0).sum())))


def main():
    rroot = sys.argv[1]
    before = sys.argv[sys.argv.index("--before") + 1] if "--before" in sys.argv else None
    for t in THEMES:
        repair(t, os.path.join(rroot, t), before)


main()

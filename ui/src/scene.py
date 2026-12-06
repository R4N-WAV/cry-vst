"""Blender 4.2 scene for the Cry panel. Run headless with the bpy module (pip install "bpy==4.2.*",
Python 3.11; it includes OpenImageDenoise) or with Blender 4.2 itself:

    python3.11 ui/src/scene.py -- --out ui/out/mockup.png [--scale 2] [--samples 128]
        [--pitch 0] [--formant follow|hold] [--inout in|out] [--palette cobalt]
        [--border x0,y0,x1,y1] [--blend file.blend] [--exposure 0]

Geometry is modelled in logical pixels (1 px = 1 mm in scene units), i.e. a 4x scale model of hardware
where 1 px is about 0.25 mm. Logical (x, y) with origin at the panel's top-left maps to
X = x - W/2, Y = H/2 - y; the faceplate is z = 0. The camera stays parallel to the faceplate (no keystone,
so the layout maps exactly) but sits a little below centre with a lens shift, so raised parts show a
sliver of their lower side, as in the reference.

Colour: one palette per backplate. Every black, white, grey and metal on the unit is derived from the
plate's hue (palette()), so the blacks are the same family of blue-black, the whites the same cool white.
"""
import colorsys
import json
import math
import os
import sys

import bpy  # noqa: E402  (bpy must load before bmesh when used as a module)
import bmesh
from mathutils import Vector

HERE = os.path.dirname(os.path.abspath(__file__))
OUTDIR = os.path.normpath(os.path.join(HERE, "..", "out"))
L = json.load(open(os.path.join(HERE, "layout.json")))
MM = 0.001
PW, PH = L["panel"]["w"], L["panel"]["h"]
U = PW * MM            # panel width in metres; lights and camera scale with it
TILT_DEG = 10.0        # how far below centre the camera looks from


def args():
    a = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    o = {"out": os.path.join(OUTDIR, "mockup.png"), "scale": 2.0, "samples": 128, "pitch": 0.0,
         "formant": "follow", "inout": "in", "palette": L["palette"], "border": "", "blend": "",
         "exposure": -1.3, "assets": "", "only": "", "mix": 1.0}
    i = 0
    while i < len(a):
        k = a[i][2:]
        o[k] = type(o[k])(a[i + 1])
        i += 2
    return o


def P(x, y, z=0.0):
    return Vector(((x - PW / 2) * MM, (PH / 2 - y) * MM, z * MM))


def lin1(c):
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def palette(name):
    """Linear RGBA colours for every part, all derived from the plate hue."""
    h, s, l = L["plates"][name]
    h /= 360.0

    def c(light, sat, hue_shift=0.0):
        r, g, b = colorsys.hls_to_rgb((h + hue_shift) % 1.0, light, sat)
        return (lin1(r), lin1(g), lin1(b), 1.0)

    return {
        "plate": c(l, s),
        "plate_worn": c(min(0.8, l + 0.2), s * 0.7),
        "ink": c(0.84, 0.14),          # cool off-white silkscreen
        "pointer": c(0.72, 0.07),      # light grey pointer paint
        "cap": c(0.075, 0.13),         # blue-black, textured
        "skirt": c(0.2, 0.16),         # slate
        "screw": c(0.075, 0.09),       # black oxide
        "cup": c(0.055, 0.10),         # button cup
        "button": c(0.045, 0.08),      # button cap
        "metal": c(0.84, 0.05),        # nickel/chrome tinted to the plate
        "side": c(0.12, 0.25),
        "dust": c(0.70, 0.05),
    }


# ---------------------------------------------------------------- node helpers
class NT:
    def __init__(self, name):
        self.m = bpy.data.materials.new(name)
        self.m.use_nodes = True
        self.t = self.m.node_tree
        for n in list(self.t.nodes):
            self.t.nodes.remove(n)
        self.out = self.n("ShaderNodeOutputMaterial")
        self.b = self.n("ShaderNodeBsdfPrincipled")
        self.l(self.b.outputs[0], self.out.inputs[0])
        self.tc = self.n("ShaderNodeTexCoord")

    def n(self, kind, **inputs):
        node = self.t.nodes.new(kind)
        for k, v in inputs.items():
            node.inputs[k].default_value = v
        return node

    def l(self, a, b):
        self.t.links.new(a, b)

    def _in(self, sock, v):
        if isinstance(v, (int, float, tuple)):
            sock.default_value = v
        else:
            self.l(v, sock)

    def noise(self, scale, detail=2.0, rough=0.5, coord="Object"):
        nz = self.n("ShaderNodeTexNoise", Scale=scale, Detail=detail, Roughness=rough)
        self.l(self.tc.outputs[coord], nz.inputs["Vector"])
        return nz.outputs["Fac"]

    def math(self, op, a, b=None):
        m = self.n("ShaderNodeMath")
        m.operation = op
        self._in(m.inputs[0], a)
        if b is not None:
            self._in(m.inputs[1], b)
        return m.outputs[0]

    def maprange(self, v, a, b, c, d):
        m = self.n("ShaderNodeMapRange")
        m.inputs["From Min"].default_value = a
        m.inputs["From Max"].default_value = b
        m.inputs["To Min"].default_value = c
        m.inputs["To Max"].default_value = d
        self.l(v, m.inputs["Value"])
        return m.outputs[0]

    def mix(self, fac, a, b, blend="MIX"):
        m = self.n("ShaderNodeMix")
        m.data_type = "RGBA"
        m.blend_type = blend
        self._in(m.inputs["Factor"], fac)
        self._in(m.inputs[6], a)
        self._in(m.inputs[7], b)
        return m.outputs[2]

    def mixf(self, fac, a, b):
        m = self.n("ShaderNodeMix")
        self._in(m.inputs["Factor"], fac)
        self._in(m.inputs["A"], a)
        self._in(m.inputs["B"], b)
        return m.outputs[0]

    def gray(self, v):
        c = self.n("ShaderNodeCombineColor")
        for i in range(3):
            self.l(v, c.inputs[i])
        return c.outputs[0]

    def bump(self, h, strength, dist, normal=None):
        bp = self.n("ShaderNodeBump", Distance=dist)
        self._in(bp.inputs["Strength"], strength)
        self.l(h, bp.inputs["Height"])
        if normal is not None:
            self.l(normal, bp.inputs["Normal"])
        return bp.outputs[0]

    def image(self, fname, coord="Generated"):
        im = self.n("ShaderNodeTexImage")
        im.image = bpy.data.images.load(os.path.join(OUTDIR, fname), check_existing=True)
        im.image.colorspace_settings.name = "Non-Color"
        im.interpolation = "Cubic"
        im.extension = "EXTEND"
        self.l(self.tc.outputs[coord], im.inputs[0])
        return im.outputs["Color"]

    def sep(self, coord="Object"):
        s = self.n("ShaderNodeSeparateXYZ")
        self.l(self.tc.outputs[coord], s.inputs[0])
        return s

    def set(self, **kw):
        for k, v in kw.items():
            self._in(self.b.inputs[k], v)


# ---------------------------------------------------------------- materials
def dust(nt, base_col, dust_col, density=1.0):
    """Sparse light dust specks. Returns a colour socket."""
    v = nt.n("ShaderNodeTexVoronoi", Scale=900.0)
    nt.l(nt.tc.outputs["Object"], v.inputs["Vector"])
    bw = nt.n("ShaderNodeRGBToBW")
    nt.l(v.outputs["Color"], bw.inputs[0])
    speck = nt.maprange(bw.outputs[0], 0.988 - 0.008 * density, 1.0, 0.0, 0.5)
    return nt.mix(speck, base_col, dust_col)


def grainy(nt, col, scale, amount, lift=0.0):
    """Fine grain (paint/powder texture): +-amount brightness at the given noise scale, plus `lift`:
    an additive lighter grain so the texture also reads on near-black parts."""
    g = nt.noise(scale, 2.0, 0.6)
    out = nt.mix(1.0, col, nt.gray(nt.maprange(g, 0.3, 0.7, 1.0 - amount, 1.0 + amount)), "MULTIPLY")
    if lift:
        hi = nt.maprange(g, 0.52, 0.8, 0.0, 1.0)
        out = nt.mix(hi, out, nt.mix(1.0, out, (lift, lift, lift, 1.0), "ADD"))
    return out, g


def mat_panel(pal):
    nt = NT("panel_paint")
    col = pal["plate"]
    # very low-amplitude tone variation (paint thickness), no clouds
    col = nt.mix(1.0, col, nt.gray(nt.maprange(nt.noise(40.0, 2.0), 0.35, 0.65, 0.97, 1.03)), "MULTIPLY")
    # silkscreen print, laid down on the paint BEFORE ageing: it gets the same grain, stains, grime,
    # dust and wear as the plate. Slightly translucent ink, uneven thickness.
    ink = nt.image("print_mask.png")
    ink_cov = nt.maprange(nt.noise(180.0, 3.0), 0.3, 0.7, 0.8, 0.95)
    ink_col = nt.mix(0.1, pal["ink"], pal["plate"])
    col = nt.mix(nt.math("MULTIPLY", ink, ink_cov), col, ink_col)
    # fine powder-coat grain
    col, grain = grainy(nt, col, 700.0, 0.16)
    # faint water stains and smudges (slightly darker)
    stain = nt.image("panel_stain.png")
    col = nt.mix(1.0, col, nt.gray(nt.maprange(stain, 0, 1, 1.0, 0.72)), "MULTIPLY")
    # grime towards the edges (distance to the nearest edge in panel heights)
    g = nt.sep("Generated")
    ex = nt.math("MULTIPLY", nt.math("MINIMUM", g.outputs[0], nt.math("SUBTRACT", 1.0, g.outputs[0])), PW / PH)
    ey = nt.math("MINIMUM", g.outputs[1], nt.math("SUBTRACT", 1.0, g.outputs[1]))
    grime = nt.maprange(nt.math("MINIMUM", ex, ey), 0.0, 0.08, 0.62, 1.0)
    col = nt.mix(1.0, col, nt.gray(grime), "MULTIPLY")
    # scratches show the lighter primer
    wear = nt.image("panel_wear.png")
    col = nt.mix(nt.maprange(wear, 0, 1, 0, 0.8), col, pal["plate_worn"])
    col = dust(nt, col, pal["dust"], 1.0)
    rough = nt.maprange(grain, 0.3, 0.7, 0.36, 0.46)
    rough = nt.mixf(stain, rough, 0.55)
    rough = nt.mixf(wear, rough, 0.25)
    rough = nt.mixf(ink, rough, 0.46)
    # as seen in reflections on chrome/nickel parts the paint reads less saturated (keeps metal from turning blue)
    lp = nt.n("ShaderNodeLightPath")
    bw = nt.n("ShaderNodeRGBToBW")
    nt.l(col, bw.inputs[0])
    col = nt.mix(nt.math("MULTIPLY", lp.outputs["Is Glossy Ray"], 0.7), col, nt.gray(bw.outputs[0]))
    nt.set(**{"Base Color": col, "Roughness": rough, "Coat Weight": 0.35, "Coat Roughness": 0.14})
    n1 = nt.bump(nt.noise(900.0, 3.0), 0.05, 0.0002)
    n2 = nt.bump(nt.image("print_bump.png"), 0.45, 0.00005, n1)
    n3 = nt.bump(nt.math("MULTIPLY", wear, -1.0), 0.25, 0.00004, n2)
    nt.set(Normal=n3, **{"Coat Normal": n1})
    return nt.m


def weather(nt, col, rough, pal, metal=False, amount=1.0):
    """Shared wear layer for every hardware part, so they sit in the same scene as the faceplate:
    dust settled in crevices (ambient occlusion), worn bright edges (pointiness), greasy smudges,
    micro-scratches. Returns (colour, roughness, normal) sockets."""
    # dust in crevices and corners
    ao = nt.n("ShaderNodeAmbientOcclusion", Distance=0.0015)
    ao.samples = 8
    crev = nt.maprange(ao.outputs["AO"], 0.3, 0.85, 0.4 * amount, 0.0)
    col = nt.mix(crev, col, tuple(v * 0.55 for v in pal["dust"][:3]) + (1.0,))
    rough = nt.mixf(crev, rough, 0.85)
    # worn edges: convex edges show brighter base material
    geo = nt.n("ShaderNodeNewGeometry")
    edge = nt.maprange(geo.outputs["Pointiness"], 0.53, 0.62, 0.0, 1.0)
    edge = nt.math("MULTIPLY", edge, nt.maprange(nt.noise(300.0, 3.0), 0.4, 0.6, 0.0, 1.0 * amount))
    worn = tuple(min(1.0, v * 3.0 + (0.05 if metal else 0.02)) for v in pal["metal" if metal else "dust"][:3]) + (1.0,)
    col = nt.mix(nt.math("MULTIPLY", edge, 0.55), col, worn)
    rough = nt.mixf(edge, rough, 0.3)
    # smudges (fingerprints / grease film): patches of higher roughness and a faint dull haze
    sm = nt.maprange(nt.noise(45.0, 6.0, 0.6), 0.56, 0.72, 0.0, 1.0 * amount)
    rough = nt.mixf(sm, rough, nt.math("ADD", rough, 0.22) if not isinstance(rough, float) else rough + 0.22)
    col = nt.mix(nt.math("MULTIPLY", sm, 0.04), col, pal["dust"])
    # micro-scratches: two families of thin stretched-noise lines
    lines = None
    for rot, sc in ((0.4, 140.0), (2.1, 180.0)):
        mp = nt.n("ShaderNodeMapping")
        mp.inputs["Rotation"].default_value = (0.0, 0.0, rot)
        mp.inputs["Scale"].default_value = (1.0, 45.0, 1.0)
        nt.l(nt.tc.outputs["Object"], mp.inputs["Vector"])
        nz = nt.n("ShaderNodeTexNoise", Scale=sc, Detail=1.0)
        nt.l(mp.outputs[0], nz.inputs["Vector"])
        band = nt.maprange(nt.math("ABSOLUTE", nt.math("SUBTRACT", nz.outputs["Fac"], 0.5)), 0.0, 0.012, 1.0, 0.0)
        gate = nt.maprange(nt.noise(25.0, 2.0), 0.5, 0.65, 0.0, 1.0 * amount)
        band = nt.math("MULTIPLY", band, gate)
        lines = band if lines is None else nt.math("MAXIMUM", lines, band)
    col = nt.mix(nt.math("MULTIPLY", lines, 0.3), col, worn)
    rough = nt.mixf(lines, rough, 0.18 if metal else 0.25)
    n = nt.bump(nt.math("MULTIPLY", lines, -1.0), 0.3, 0.00003)
    n = nt.bump(nt.noise(500.0, 3.0), 0.05, 0.0001, n)
    return col, rough, n


def mat_oxide(name, col, pal, rough=0.3):
    """Black-oxide steel screw head: real metal, satin-oily sheen, concentric lathe marks on the dome,
    bright steel where the driver scraped the recess edges, a few nicks."""
    nt = NT(name)
    # lathe rings around the screw axis (object origin = screw centre)
    w = nt.n("ShaderNodeTexWave", Scale=420.0, Distortion=0.6, Detail=2.0)
    w.wave_type = "RINGS"
    nt.l(nt.tc.outputs["Object"], w.inputs["Vector"])
    rings = w.outputs["Fac"]
    blotch = nt.noise(90.0, 4.0)
    r = nt.maprange(blotch, 0.3, 0.7, rough - 0.1, rough + 0.12)
    r = nt.math("ADD", r, nt.maprange(rings, 0, 1, -0.04, 0.04))
    c = nt.mix(nt.maprange(blotch, 0.4, 0.7, 0.0, 0.5), col, tuple(v * 1.8 for v in col[:3]) + (1.0,))
    c = dust(nt, c, pal["dust"], 0.6)
    c, r, n = weather(nt, c, r, pal, metal=True, amount=0.3)
    n = nt.bump(rings, 0.08, 0.00002, n)
    # the cross recess is a dark, dirty pocket (oil + grime), not a mirror
    # depth below the dome surface: dome z(r) = -0.9 + 4*sqrt(1 - (r/R)^2) mm
    R = L["screw_r"] * MM
    q = nt.math("DIVIDE", radius_of(nt), R)
    zd = nt.math("ADD", -0.9 * MM, nt.math("MULTIPLY", 4.0 * MM,
                 nt.math("SQRT", nt.math("MAXIMUM", 0.0, nt.math("SUBTRACT", 1.0, nt.math("MULTIPLY", q, q))))))
    depth = nt.math("SUBTRACT", zd, nt.sep("Object").outputs[2])
    pocket = nt.maprange(depth, 0.15 * MM, 0.6 * MM, 0.0, 1.0)
    c = nt.mix(pocket, c, (0.012, 0.012, 0.013, 1.0))
    r = nt.mixf(pocket, r, 0.7)
    nt.set(**{"Base Color": c, "Metallic": 1.0, "Roughness": r, "Anisotropic": 0.2, "Normal": n})
    return nt.m


def mat_plastic(name, col, pal, rough=0.35, coat=0.2, amount=1.0):
    nt = NT(name)
    c = dust(nt, col, pal["dust"], 1.0)
    r = nt.maprange(nt.noise(120.0, 3.0), 0.3, 0.7, rough - 0.05, rough + 0.08)
    c, r, n = weather(nt, c, r, pal, amount=amount)
    nt.set(**{"Base Color": c, "Roughness": r, "Coat Weight": coat, "Coat Roughness": 0.25, "Normal": n})
    return nt.m


def stripe(nt, width, r_from, r_to=1e9, z_min=None, z_max=None):
    """1 on the pointer stripe along knob-local +Y, paint slightly chipped."""
    s = nt.sep("Object")
    m = nt.math("LESS_THAN", nt.math("ABSOLUTE", s.outputs[0]), width / 2 * MM)
    m = nt.math("MULTIPLY", m, nt.math("GREATER_THAN", s.outputs[1], r_from * MM))
    m = nt.math("MULTIPLY", m, nt.math("LESS_THAN", s.outputs[1], r_to * MM))
    if z_min is not None:
        m = nt.math("MULTIPLY", m, nt.math("GREATER_THAN", s.outputs[2], z_min * MM))
    if z_max is not None:
        m = nt.math("MULTIPLY", m, nt.math("LESS_THAN", s.outputs[2], z_max * MM))
    return nt.math("MULTIPLY", m, nt.math("LESS_THAN", nt.noise(1500.0, 2.0), 0.74))


def radius_of(nt):
    s = nt.sep("Object")
    xy = nt.n("ShaderNodeCombineXYZ")
    nt.l(s.outputs[0], xy.inputs[0])
    nt.l(s.outputs[1], xy.inputs[1])
    r = nt.n("ShaderNodeVectorMath")
    r.operation = "LENGTH"
    nt.l(xy.outputs[0], r.inputs[0])
    return r.outputs["Value"]


def mat_cap(pal, rc):
    """Flocked/sand-textured cap: coarse grain, gritty darker rim, light pointer bar."""
    nt = NT("knob_cap")
    rim = nt.maprange(radius_of(nt), (rc - 1.6) * MM, (rc - 0.3) * MM, 0.0, 1.0)
    col, grain = grainy(nt, pal["cap"], 1600.0, 0.6, 0.07)
    col = nt.mix(nt.math("MULTIPLY", rim, 0.7), col, tuple(v * 1.6 + 0.01 for v in pal["skirt"][:3]) + (1.0,))
    col = dust(nt, col, pal["dust"], 1.0)
    pm = stripe(nt, 4.2, 3.0, rc - 0.2)
    col = nt.mix(pm, col, pal["pointer"])
    r = nt.mixf(pm, 0.86, 0.5)
    col, r, n = weather(nt, col, r, pal, amount=0.6)
    n = nt.bump(grain, nt.maprange(rim, 0, 1, 0.9, 1.0), 0.0003, n)
    nt.set(**{"Base Color": col, "Roughness": r, "Sheen Weight": 0.45, "Sheen Roughness": 0.45, "Normal": n})
    return nt.m


def mat_skirt(pal, rc):
    nt = NT("knob_skirt")
    col, grain = grainy(nt, pal["skirt"], 900.0, 0.12)
    col = dust(nt, col, pal["dust"], 0.8)
    # brighter marker on the ledge, continuing the pointer
    pm = stripe(nt, 5.6, rc + 0.4, 1e9, z_min=8.8)
    col = nt.mix(pm, col, tuple(min(1.0, v * 1.3) for v in pal["pointer"][:3]) + (1.0,))
    r = nt.mixf(pm, 0.3, 0.45)
    col, r, n = weather(nt, col, r, pal, amount=1.0)
    nt.set(**{"Base Color": col, "Roughness": r, "Coat Weight": 0.45, "Coat Roughness": 0.2, "Normal": n})
    return nt.m


def mat_metal(pal):
    """Nickel-plated toggle hardware: satin, slightly tarnished, scuffed."""
    nt = NT("metal")
    nickel = (0.74, 0.72, 0.68, 1.0)   # neutral, slightly warm nickel
    tarn = nt.maprange(nt.noise(60.0, 4.0), 0.45, 0.7, 0.0, 0.3)
    col = nt.mix(tarn, nickel, (0.48, 0.45, 0.40, 1.0))
    r = nt.maprange(nt.noise(200.0), 0.3, 0.7, 0.15, 0.24)
    col, r, n = weather(nt, col, r, pal, metal=True, amount=0.6)
    nt.set(**{"Base Color": col, "Metallic": 1.0, "Roughness": r, "Anisotropic": 0.35, "Normal": n})
    return nt.m


def mat_trim_head(pal):
    """Dark gunmetal trim head (after the reference: dark head, light slot), same wear layer as the hardware."""
    nt = NT("trim_head")
    col = (0.11, 0.115, 0.13, 1.0)
    w = nt.n("ShaderNodeTexWave", Scale=520.0, Distortion=0.5, Detail=2.0)
    w.wave_type = "RINGS"
    nt.l(nt.tc.outputs["Object"], w.inputs["Vector"])
    r = nt.math("ADD", nt.maprange(nt.noise(120.0, 3.0), 0.3, 0.7, 0.24, 0.34), nt.maprange(w.outputs["Fac"], 0, 1, -0.03, 0.03))
    c, r, n = weather(nt, col, r, pal, metal=True, amount=0.35)
    n = nt.bump(w.outputs["Fac"], 0.06, 0.00002, n)
    nt.set(**{"Base Color": c, "Metallic": 1.0, "Roughness": r, "Anisotropic": 0.25, "Normal": n})
    return nt.m


def mat_trim_slot(pal):
    nt = NT("trim_slot")
    r = nt.maprange(nt.noise(300.0, 2.0), 0.3, 0.7, 0.3, 0.42)
    nt.set(**{"Base Color": (0.78, 0.77, 0.74, 1.0), "Metallic": 1.0, "Roughness": r})
    return nt.m


def mat_led(on):
    nt = NT("led_on" if on else "led_off")
    nt.set(**{"Base Color": (0.08, 0.5, 0.1, 1.0) if on else (0.015, 0.05, 0.02, 1.0), "Roughness": 0.05,
              "Transmission Weight": 0.5, "Coat Weight": 1.0})
    if on:
        nt.set(**{"Emission Color": (0.25, 1.0, 0.3, 1.0), "Emission Strength": 2.5})
    return nt.m


# ---------------------------------------------------------------- geometry helpers
def mesh_obj(name, bm, mat=None, smooth=True):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(ob)
    if mat:
        ob.data.materials.append(mat)
    for p in me.polygons:
        p.use_smooth = smooth
    return ob


def lathe(name, profile, mat, segs=128, loc=None):
    """Revolve a (r, z) profile (mm) around Z. r = 0 points collapse to the axis."""
    bm = bmesh.new()
    axis = {}
    rings = []
    for k in range(segs):
        a = 2 * math.pi * k / segs
        ring = []
        for i, (r, z) in enumerate(profile):
            if r == 0:
                if i not in axis:
                    axis[i] = bm.verts.new((0, 0, z * MM))
                ring.append(axis[i])
            else:
                ring.append(bm.verts.new((r * MM * math.cos(a), r * MM * math.sin(a), z * MM)))
        rings.append(ring)
    for k in range(segs):
        r0, r1 = rings[k], rings[(k + 1) % segs]
        for i in range(len(profile) - 1):
            vs = []
            for v in (r0[i], r1[i], r1[i + 1], r0[i + 1]):
                if v not in vs:
                    vs.append(v)
            if len(vs) >= 3:
                bm.faces.new(vs)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    ob = mesh_obj(name, bm, mat)
    if loc is not None:
        ob.location = loc
    return ob


def prism(name, pts2d, z0, z1, mat=None):
    bm = bmesh.new()
    face = bm.faces.new([bm.verts.new((x * MM, y * MM, z0 * MM)) for x, y in pts2d])
    r = bmesh.ops.extrude_face_region(bm, geom=[face])
    for v in [v for v in r["geom"] if isinstance(v, bmesh.types.BMVert)]:
        v.co.z = z1 * MM
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return mesh_obj(name, bm, mat, smooth=False)


def add_bevel(ob, width_mm, segs=4, angle=30):
    md = ob.modifiers.new("bevel", "BEVEL")
    md.width = width_mm * MM
    md.segments = segs
    md.limit_method = "ANGLE"
    md.angle_limit = math.radians(angle)
    for p in ob.data.polygons:
        p.use_smooth = True
    ob.data.set_sharp_from_angle(angle=math.radians(angle))
    ob.modifiers.new("wn", "WEIGHTED_NORMAL").keep_sharp = True
    return md


def rounded_rect(w, h, r, n=12):
    pts = []
    for cx, cy, a0 in [(w / 2 - r, h / 2 - r, 0), (-w / 2 + r, h / 2 - r, 90), (-w / 2 + r, -h / 2 + r, 180),
                       (w / 2 - r, -h / 2 + r, 270)]:
        for i in range(n + 1):
            a = math.radians(a0 + 90 * i / n)
            pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return pts


def boolean(ob, cutter):
    cutter.hide_render = True
    cutter.hide_viewport = True
    md = ob.modifiers.new("bool_" + cutter.name, "BOOLEAN")
    md.object = cutter
    md.operation = "DIFFERENCE"
    md.solver = "EXACT"


def quarter(r_corner, cx, cz, n=8, a0=0.0, a1=90.0):
    return [(cx + r_corner * math.cos(math.radians(a0 + (a1 - a0) * i / n)),
             cz + r_corner * math.sin(math.radians(a0 + (a1 - a0) * i / n))) for i in range(n + 1)]


# ---------------------------------------------------------------- parts
def build_panel(pal):
    ob = prism("panel", rounded_rect(PW, PH, L["panel"]["corner"]), -8, 0, mat_panel(pal))
    r = L["screw_r"]
    for (x, y) in L["screws"]:
        c = lathe("sink", [(0, -3), (r + 0.8, -3), (r + 0.8, -1.0), (r + 2.4, 0.4), (0, 0.4)], None, 96, P(x, y))
        boolean(ob, c)
    if "mix" in L:
        build_trim_recess(ob)
    md = ob.modifiers.new("bevel", "BEVEL")
    md.width = 1.2 * MM
    md.segments = 4
    md.limit_method = "ANGLE"
    md.angle_limit = math.radians(40)
    md.harden_normals = True
    side = NT("panel_side")
    side.set(**{"Base Color": pal["side"], "Metallic": 0.5, "Roughness": 0.45})
    ob.data.materials.append(side.m)
    for p in ob.data.polygons:
        p.use_smooth = False
        if p.normal.z < 0.9:
            p.material_index = 1
    return ob


def build_screw(x, y, rot, pal):
    m = bpy.data.materials.get("screw") or mat_oxide("screw", (0.085, 0.09, 0.105, 1.0), pal, 0.26)
    R = L["screw_r"]
    prof = [(0, -2.2), (R, -2.2)] + [(R * math.cos(a), -0.9 + 4.0 * math.sin(a))
                                    for a in [i / 16 * math.pi / 2 for i in range(16)]] + [(0, 3.1)]
    ob = lathe("screw", prof, m, 96, P(x, y))
    for i, ang in enumerate((0.0, math.pi / 2)):
        c = prism("slot%d" % i, [(-9.5, -1.4), (-7.0, -2.2), (7.0, -2.2), (9.5, -1.4), (9.5, 1.4), (7.0, 2.2),
                                 (-7.0, 2.2), (-9.5, 1.4)], 0.2, 10, None)
        c.location = P(x, y)
        c.rotation_euler.z = ang + rot
        boolean(ob, c)
    boolean(ob, lathe("pcone", [(0, -0.3), (3.4, 3.4), (3.4, 10), (0, 10)], None, 32, P(x, y)))
    bev = ob.modifiers.new("bev", "BEVEL")
    bev.width = 0.3 * MM
    bev.segments = 2
    bev.limit_method = "ANGLE"
    bev.angle_limit = math.radians(35)
    return ob


def build_trim_recess(ob):
    """Countersink and dark recess for the MIX trim in the faceplate (boolean on the panel)."""
    t = L["mix"]
    rr = t["recess_r"]
    c = lathe("trim_sink", [(0, -3.0), (rr, -3.0), (rr, -0.6), (rr + 1.0, 0.4), (0, 0.4)], None, 96, P(t["cx"], t["cy"]))
    boolean(ob, c)


def build_trim(pal):
    """MIX trim: slotted metal head inset in a dark annular recess. Returns the rotating head object; the
    slot cutter is parented to it so the slot turns with the head (geometry, lighting and occlusion stay
    physical). The recess and the engraving are fixed parts of the backplate."""
    t = L["mix"]
    loc = P(t["cx"], t["cy"])
    rr, rh = t["recess_r"], t["head_r"]
    well = mat_plastic("trim_well", tuple(v * 0.55 for v in pal["cup"][:3]) + (1.0,), pal, 0.55, 0.0, amount=0.4)
    lathe("trim_well", [(0, -2.9), (rr + 0.05, -2.9), (rr + 0.05, -0.6)], well, 96, loc)
    head_m = mat_trim_head(pal)
    prof = [(0, -2.6), (rh, -2.6), (rh, -0.95)] + quarter(0.5, rh - 0.5, -0.95, 6)[1:] + [(rh * 0.6, -0.32), (0, -0.28)]
    head = lathe("trim_head", prof, head_m, 128, loc)
    slot = prism("trim_slot", [(-rh - 1.5, -0.75), (rh + 1.5, -0.75), (rh + 1.5, 0.75), (-rh - 1.5, 0.75)], -1.55, 5.0,
                 mat_trim_slot(pal))
    slot.rotation_euler.z = math.pi / 2   # slot along local Y: vertical at 50 %
    slot.parent = head
    boolean(head, slot)
    head.modifiers["bool_" + slot.name].material_mode = "TRANSFER"   # slot walls/floor: bright machined steel
    bev = head.modifiers.new("bev", "BEVEL")
    bev.width = 0.18 * MM
    bev.segments = 2
    bev.limit_method = "ANGLE"
    bev.angle_limit = math.radians(35)
    head.rotation_euler.z = trim_angle(1.0)
    return head


def trim_angle(mix):
    """Head rotation for a MIX value (0..1): -65 deg dry (turned left) .. +65 deg clockwise wet. Seen from the
    camera (looking down -Z) clockwise is a negative rotation about +Z."""
    t = L["mix"]
    return -math.radians(-t["travel_deg"] + 2 * t["travel_deg"] * mix)


def faceted_r(theta, r, n=9, soft=0.25, groove=1.1, gw=0.06):
    """Radius of an n-facet skirt (circumradius r): flat-ish facets separated by narrow V grooves."""
    seg = 2 * math.pi / n
    t = (theta % seg) - seg / 2
    poly = r * math.cos(seg / 2) / math.cos(t)
    base = poly * (1 - soft) + r * math.cos(seg / 2) * 1.03 * soft
    d = seg / 2 - abs(t)          # angular distance to the facet border
    if d < gw:
        base -= groove * (1 - d / gw)
    return base


def build_knob(pitch_st, pal):
    k = L["pitch"]
    root = bpy.data.objects.new("knob", None)
    bpy.context.collection.objects.link(root)
    root.location = P(k["cx"], k["cy"])
    Rb, Rc = k["skirt_r"], k["cap_r"]
    Rt = Rb - 2.0
    # (z, radius, roundness 0 = faceted .. 1 = round, groove depth factor)
    rows = [(0.0, Rb - 0.8, 0.0, 0.6), (0.7, Rb, 0.0, 1.0), (8.2, Rt, 0.0, 1.0), (9.3, Rt - 0.5, 0.15, 0.9),
            (9.9, Rt - 1.3, 0.4, 0.7), (10.15, Rt - 2.4, 0.7, 0.4), (10.2, Rc + 1.4, 1.0, 0.0),
            (10.0, Rc + 0.7, 1.0, 0.0), (8.9, Rc + 0.6, 1.0, 0.0)]
    segs = 9 * 40
    bm = bmesh.new()
    rings = []
    for z, rr, roundness, gf in rows:
        ring = []
        for sgi in range(segs):
            th = 2 * math.pi * sgi / segs
            fr = faceted_r(th, rr, groove=1.8 * gf) * (1 - roundness) + (rr - (rr - faceted_r(th, rr, soft=1.0, groove=1.8 * gf))) * roundness
            ring.append(bm.verts.new((fr * MM * math.cos(th), fr * MM * math.sin(th), z * MM)))
        rings.append(ring)
    for zi in range(len(rows) - 1):
        for sgi in range(segs):
            bm.faces.new((rings[zi][sgi], rings[zi][(sgi + 1) % segs], rings[zi + 1][(sgi + 1) % segs],
                          rings[zi + 1][sgi]))
    bm.faces.new(list(reversed(rings[0])))
    bm.faces.new(rings[-1])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    skirt = mesh_obj("knob_skirt", bm, mat_skirt(pal, Rc))
    sub = skirt.modifiers.new("sub", "SUBSURF")
    sub.levels = 1
    sub.render_levels = 1
    # cap: sits down in the skirt's gap; flat top, small, crisp rounded edge
    prof = [(0, 8.9), (Rc, 8.9), (Rc, 18.2)] + quarter(0.8, Rc - 0.8, 18.2, 6)[1:] + [(Rc * 0.5, 19.02), (0, 19.0)]
    capo = lathe("knob_cap", prof, mat_cap(pal, Rc), 192)
    for o in (skirt, capo):
        o.parent = root
    # real parts are not perfect: the cap sits a hair off-centre and slightly rotated
    capo.location = (0.1 * MM, -0.07 * MM, 0)
    capo.rotation_euler.z = math.radians(0.7)
    skirt.rotation_euler.z = math.radians(-1.0)
    root.rotation_euler.z = -math.radians(pitch_st / k["range_st"] * k["sweep_deg"] / 2)
    return root


def build_inout(on, pal):
    b = L["button_inout"]
    r = b["r"]
    loc = P(b["cx"], b["cy"])
    cup_m = mat_plastic("cup", pal["cup"], pal, 0.4, 0.25)
    ring = [(r + 0.6, 0.8), (r + 0.6, 3.2)] + [(r + 2.8 - 2.2 * math.cos(a), 3.2 + 2.0 * math.sin(a))
                                               for a in [math.pi * i / 12 for i in range(1, 12)]] + \
        [(r + 5.0, 3.2), (r + 5.2, 1.2), (r + 5.4, 0.0), (r + 5.4, -0.5)]
    lathe("btn_cup", ring, cup_m, 128, loc)
    lathe("btn_well", [(0, 0.8), (r + 0.8, 0.8)], cup_m, 64, loc)
    cap_m = mat_plastic("btn_cap", pal["button"], pal, 0.26, 0.5)
    top = 2.6 if on else 8.0   # IN: pushed down inside the cup; OUT: proud of it
    prof = [(0, 1.0), (r, 1.0), (r, top - 1.8)] + quarter(1.8, r - 1.8, top - 1.8, 6)[1:] + \
        [(r * 0.5, top + 0.25), (0, top + 0.3)]
    lathe("btn_cap", prof, cap_m, 128, loc)
    led = L["led_inout"]
    lathe("led_bezel", [(led["r"] - 0.2, 0.5), (led["r"] + 1.4, 1.4), (led["r"] + 2.3, 0.7), (led["r"] + 2.5, -0.3)],
          mat_plastic("led_bezel", pal["cup"], pal, 0.4, 0.2), 64, P(led["cx"], led["cy"]))
    prof = [(0, 0.0), (led["r"], 0.0)] + [(led["r"] * math.cos(a), 2.8 * math.sin(a))
                                          for a in [i / 8 * math.pi / 2 for i in range(1, 8)]] + [(0, 2.8)]
    lathe("led", prof, mat_led(on), 64, P(led["cx"], led["cy"], 0.3))
    if on:
        pl = bpy.data.lights.new("led_glow", "POINT")
        pl.energy = 0.08
        pl.color = (0.25, 1.0, 0.3)
        pl.shadow_soft_size = 0.002
        lp = bpy.data.objects.new("led_glow", pl)
        bpy.context.collection.objects.link(lp)
        lp.location = P(led["cx"], led["cy"], 6)


def build_switch(hold, pal):
    s = L["switch"]
    ch = mat_metal(pal)
    loc = P(s["cx"], s["cy"])
    K = 1.3   # overall hardware size
    wash = lathe("sw_washer", [(4.2, 0.0), (11.0, 0.0), (11.3, 0.5), (11.0, 0.9), (4.2, 0.9)], ch, 96, loc)
    nut = prism("sw_nut", [(8.6 * math.cos(math.pi / 6 + i * math.pi / 3), 8.6 * math.sin(math.pi / 6 + i * math.pi / 3))
                           for i in range(6)], 0.9, 4.1, ch)
    nut.location = loc
    nut.rotation_euler.z = math.radians(7)
    add_bevel(nut, 0.6, 2, 30)
    thr = [(4.0, 4.0)]
    for i in range(10):
        thr += [(4.3, 4.0 + i * 0.6 + 0.3), (4.75, 4.0 + i * 0.6 + 0.6)]
    thr += [(4.3, 10.4), (3.6, 11.0), (2.6, 11.0), (2.6, 8.0)]
    bush = lathe("sw_bush", thr, ch, 64, loc)
    for o in (wash, nut, bush):
        o.scale = (K, K, K)
    piv = bpy.data.objects.new("sw_pivot", None)
    bpy.context.collection.objects.link(piv)
    piv.location = P(s["cx"], s["cy"], 9.0 * K)
    piv.scale = (K, K, K)
    L0, r0, r1 = 17.0, 3.3, 2.7
    prof = [(0, 0.0), (r0, 0.0)] + [(r0 + (r1 - r0) * (i / 10) ** 0.8, L0 * i / 10) for i in range(1, 11)] + \
        quarter(r1, 0.0, L0, 8)[1:-1] + [(0, L0 + r1)]
    bat = lathe("sw_bat", prof, ch, 64)
    bat.parent = piv
    # HOLD = lever to the left, FOLLOW = lever to the right. The switch sits right of the camera axis, so equal
    # physical throws (+-24 deg) project unequally: the HOLD lever leans back toward the lens and reads as a
    # short, bent stub. FOLLOW keeps +24 deg; HOLD is solved so that its tip and shaft midpoint project to the
    # mirror image of FOLLOW's about the pivot (same pivot, length, camera and lights; only the throw differs).
    piv.rotation_euler = switch_euler(hold, piv.location, K * MM * (L0 + r1))


def _cam_proj(p):
    """Image-plane coordinates (up to a common scale) of a world point for the camera of build_lights_camera."""
    cam_z = 1.42 * U
    dy = cam_z * math.tan(math.radians(TILT_DEG))
    return (p[0] / (cam_z - p[2]), (p[1] + dy) / (cam_z - p[2]))


def _lever_dir(rx, ry):
    # Blender XYZ Euler applied to the lever axis (0, 0, 1)
    return Vector((math.cos(rx) * math.sin(ry), -math.sin(rx), math.cos(rx) * math.cos(ry)))


def switch_euler(hold, pivot, length, follow_deg=24.0):
    """v1.5.0: HOLD is the approved v1.1.0 pose (solved below exactly as before, from the old 24 deg FOLLOW).
    FOLLOW is reposed as the physical mirror of that HOLD throw about the panel's vertical plane through the
    pivot: same lever, pivot, collar, camera and lights, thrown the same angle to the right. In this camera the
    shaft then projects clearly to the right toward the FOLLOW label (tip +22.2 px vs HOLD -15.3 px, logical)."""
    hx, hy, _ = _hold_euler(pivot, length, follow_deg)
    return (hx, hy, 0.0) if hold else (hx, -hy, 0.0)


def _hold_euler(pivot, length, follow_deg=24.0):
    c = _cam_proj(pivot)

    def offs(rx, ry):
        d = _lever_dir(rx, ry)
        out = []
        for f in (1.0, 0.5):
            q = _cam_proj(pivot + d * (length * f))
            out += [q[0] - c[0], q[1] - c[1]]
        return out

    tgt = offs(0.0, math.radians(follow_deg))
    tgt = [-tgt[0], tgt[1], -tgt[2], tgt[3]]   # mirror about the pivot's vertical
    x = [0.0, -math.radians(follow_deg)]
    for _ in range(40):                       # Gauss-Newton on (rx, ry), tip + midpoint
        r = [a - b for a, b in zip(offs(*x), tgt)]
        J = []
        for k in range(2):
            h = [0.0, 0.0]; h[k] = 1e-6
            rp = offs(x[0] + h[0], x[1] + h[1])
            J.append([(a - b) / 1e-6 for a, b in zip(rp, offs(*x))])
        a11 = sum(v * v for v in J[0]); a22 = sum(v * v for v in J[1]); a12 = sum(u * v for u, v in zip(*J))
        b1 = sum(u * v for u, v in zip(J[0], r)); b2 = sum(u * v for u, v in zip(J[1], r))
        det = a11 * a22 - a12 * a12
        x[0] -= (a22 * b1 - a12 * b2) / det
        x[1] -= (a11 * b2 - a12 * b1) / det
    return (x[0], x[1], 0.0)


def build_lights_camera(scale):
    sc = bpy.context.scene
    cam_d = bpy.data.cameras.new("cam")
    cam_d.type = "PERSP"
    cam_d.sensor_fit = "HORIZONTAL"
    cam_d.sensor_width = 36.0
    cam_z = 1.42 * U
    cam_d.lens = 36.0 * cam_z / U
    dy = cam_z * math.tan(math.radians(TILT_DEG))
    cam_d.shift_y = dy / U
    cam_d.clip_start = 0.05
    cam_d.clip_end = 10
    cam = bpy.data.objects.new("cam", cam_d)
    sc.collection.objects.link(cam)
    cam.location = (0, -dy, cam_z)
    sc.camera = cam
    sc.render.resolution_x = int(PW * scale)
    sc.render.resolution_y = int(PH * scale)

    def area(name, size, size_y, energy, loc, aim, color=(1, 1, 1)):
        ld = bpy.data.lights.new(name, "AREA")
        ld.shape = "RECTANGLE"
        ld.size = size
        ld.size_y = size_y
        ld.energy = energy
        ld.color = color
        o = bpy.data.objects.new(name, ld)
        sc.collection.objects.link(o)
        o.location = loc
        o.rotation_euler = (Vector(aim) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()

    k = (U / 0.88) ** 2
    # key: soft box up and to the left; shadows fall to the lower right as in the reference
    area("key", 0.8 * U, 0.57 * U, 26.0 * k, (-0.62 * U, 0.57 * U, 0.85 * U), (0.06 * U, -0.02 * U, 0))
    # broad, dim fill from the camera side
    area("fill", 1.8 * U, 1.1 * U, 9.0 * k, (0.23 * U, -0.34 * U, 1.6 * U), (0, 0, 0), (0.95, 0.97, 1.0))
    # thin overhead strip: soft reflected highlight band on the glossy parts
    area("strip", 2.0 * U, 0.07 * U, 3.5 * k, (0.0, 0.36 * U, 1.0 * U), (0.0, 0.06 * U, 0))
    w = bpy.data.worlds.new("w")
    w.use_nodes = True
    bg = w.node_tree.nodes["Background"]
    bg.inputs[0].default_value = (0.05, 0.05, 0.055, 1)
    bg.inputs[1].default_value = 0.6
    sc.world = w


def setup_render(samples, out, exposure):
    sc = bpy.context.scene
    sc.render.engine = "CYCLES"
    sc.cycles.device = "CPU"
    sc.cycles.samples = samples
    sc.cycles.use_adaptive_sampling = True
    sc.cycles.use_denoising = True
    sc.cycles.denoiser = "OPENIMAGEDENOISE"
    sc.cycles.max_bounces = 8
    sc.view_settings.view_transform = "Standard"
    sc.view_settings.look = "None"
    sc.view_settings.exposure = exposure
    sc.render.image_settings.file_format = "PNG"
    sc.render.image_settings.color_mode = "RGBA"
    sc.render.filepath = out


def new_objects(fn, *a):
    before = set(bpy.data.objects)
    out = fn(*a)
    return out, [o for o in bpy.data.objects if o not in before]


def show(objs, on):
    for o in objs:
        if o.name.startswith(("slot", "pcone", "sw_cut")):
            continue
        o.hide_render = not on


# Sprite regions in logical px: (x0, y0, x1, y1). Each sprite is an opaque crop of the full scene with the
# control in one state; the plug-in draws it over the background with a feathered edge.
SPRITES = {"knob": (212, 36, 324, 146), "inout": (28, 108, 126, 168), "switch": (408, 80, 468, 136),
           "mix": (424, 152, 452, 180)}
MIX_FRAMES = L["mix"]["frames"]
GLOW_RECT = (0, 60, 180, 200)
# v1.5.0: the backplate region that changed (MIX recess and engraving, and the FOLLOW lever's shadow). It is
# rendered in the bg state and composited into the v1.1.0 background with a feathered edge (pack_v150.py).
PATCH_RECT = (396, 56, 496, 196)   # LED at (56, 140); the glow is below 8-bit resolution well inside this
KNOB_FRAMES = 97   # pitch -12 .. +12 st in 0.25 st steps


def render_assets(o):
    """Background and every control state for one palette, in one Blender session."""
    d = os.path.abspath(o["assets"])
    os.makedirs(d, exist_ok=True)
    pal = palette(o["palette"])
    build_panel(pal)
    for i, (x, y) in enumerate(L["screws"]):
        build_screw(x, y, [0.35, 1.1, 0.7, 0.15, 1.35][i % 5], pal)
    knob = build_knob(0.0, pal)
    _, io_in = new_objects(build_inout, True, pal)
    _, io_out = new_objects(build_inout, False, pal)
    _, sw_follow = new_objects(build_switch, False, pal)
    _, sw_hold = new_objects(build_switch, True, pal)
    trim = build_trim(pal)
    build_lights_camera(o["scale"])
    sc = bpy.context.scene
    setup_render(o["samples"], "", o["exposure"])
    sc.render.use_persistent_data = True
    k = L["pitch"]

    def border(r):
        sc.render.use_border = r is not None
        sc.render.use_crop_to_border = r is not None
        if r:
            x0, y0, x1, y1 = r
            sc.render.border_min_x, sc.render.border_max_x = x0 / PW, x1 / PW
            sc.render.border_min_y, sc.render.border_max_y = 1 - y1 / PH, 1 - y0 / PH

    def shot(name):
        sc.render.filepath = os.path.join(d, name)
        bpy.ops.render.render(write_still=True)
        print("rendered", name, flush=True)

    only = o["only"].split(",") if o["only"] else ["bg", "inout", "switch", "knob", "mix"]
    # The background is rendered with the LED off: the IN sprite carries the LED glow (pack_assets.py tapers it
    # to nothing at the sprite edge). v1.0.0 rendered bg.png with the LED lit, so the glow was baked into the
    # panel around the sprite and the OUT sprite showed as a dark rectangle.
    show(io_in, False); show(sw_hold, False)
    if "bg" in only:
        border(None); shot("bg.png")
    if "patch" in only:
        border(PATCH_RECT); shot("bgpatch.png")
    show(io_out, False); show(io_in, True)
    if "glow" in only:   # LED glow on the bare panel around the IN/OUT sprite: ratio of these two shots
        border(GLOW_RECT); shot("glow_in.png")
        show(io_in, False); show(io_out, True); shot("glow_out.png"); show(io_out, False); show(io_in, True)
    if "inout" in only:
        border(SPRITES["inout"]); shot("inout_in.png")
        show(io_in, False); show(io_out, True); shot("inout_out.png"); show(io_out, False); show(io_in, True)
    if "switch" in only:
        border(SPRITES["switch"]); shot("switch_follow.png")
        show(sw_follow, False); show(sw_hold, True); shot("switch_hold.png"); show(sw_hold, False); show(sw_follow, True)
    if "knob" in only:
        border(SPRITES["knob"])
        for i in range(KNOB_FRAMES):
            st = -k["range_st"] + 2 * k["range_st"] * i / (KNOB_FRAMES - 1)
            knob.rotation_euler.z = -math.radians(st / k["range_st"] * k["sweep_deg"] / 2)
            shot("knob_%03d.png" % i)
        knob.rotation_euler.z = 0.0
    if "mix" in only:
        border(SPRITES["mix"])
        for i in range(MIX_FRAMES):
            trim.rotation_euler.z = trim_angle(i / (MIX_FRAMES - 1))
            shot("mix_%03d.png" % i)
        trim.rotation_euler.z = trim_angle(1.0)


def main():
    o = args()
    bpy.ops.wm.read_factory_settings(use_empty=True)
    if o["assets"]:
        render_assets(o)
        return
    pal = palette(o["palette"])
    build_panel(pal)
    for i, (x, y) in enumerate(L["screws"]):
        build_screw(x, y, [0.35, 1.1, 0.7, 0.15, 1.35][i % 5], pal)
    build_knob(o["pitch"], pal)
    build_inout(o["inout"] == "in", pal)
    build_switch(o["formant"] == "hold", pal)
    trim = build_trim(pal)
    trim.rotation_euler.z = trim_angle(o["mix"])
    build_lights_camera(o["scale"])
    setup_render(o["samples"], o["out"], o["exposure"])
    if o["border"]:
        x0, y0, x1, y1 = [float(v) for v in o["border"].split(",")]
        sc = bpy.context.scene
        sc.render.use_border = True
        sc.render.use_crop_to_border = True
        sc.render.border_min_x, sc.render.border_max_x = x0 / PW, x1 / PW
        sc.render.border_min_y, sc.render.border_max_y = 1 - y1 / PH, 1 - y0 / PH
    if o["blend"]:
        bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(o["blend"]))
    bpy.ops.render.render(write_still=True)
    print("rendered", o["out"])


main()

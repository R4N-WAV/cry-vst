"""Blender 4.2 scene for the Cry panel. Run headless with the bpy module (pip install "bpy==4.2.*",
Python 3.11; it includes OpenImageDenoise) or with Blender 4.2 itself:

    python3.11 ui/src/scene.py -- --out ui/out/mockup.png [--scale 2] [--samples 128]
        [--pitch 0] [--formant follow|hold] [--inout in|out] [--color violet] [--cap black]
        [--border x0,y0,x1,y1] [--blend file.blend] [--exposure 0]

Geometry is modelled in logical pixels (1 px = 1 mm in scene units), i.e. a 4x scale model of hardware
where 1 px is about 0.25 mm; texture scales are set for the real size.
Logical (x, y) with origin at the panel's top-left maps to X = x - W/2, Y = H/2 - y. The faceplate is z = 0.
A long-lens perspective camera looks straight down at the centre, so tall parts show a little of their
sides towards the edges, like the reference.
"""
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
CAM_Z = 1.25  # metres; the panel is 0.88 m wide in scene units


def args():
    a = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    o = {"out": os.path.join(OUTDIR, "mockup.png"), "scale": 2.0, "samples": 128, "pitch": 0.0,
         "formant": "follow", "inout": "in", "color": "violet", "cap": "black", "border": "", "blend": "",
         "exposure": 0.0}
    i = 0
    while i < len(a):
        k = a[i][2:]
        o[k] = type(o[k])(a[i + 1])
        i += 2
    return o


def P(x, y, z=0.0):
    return Vector(((x - PW / 2) * MM, (PH / 2 - y) * MM, z * MM))


def lin(rgb):
    def f(c):
        c = c / 255.0
        return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4
    return [f(c) for c in rgb]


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
        bp = self.n("ShaderNodeBump", Strength=strength, Distance=dist)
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


def dust(nt, base_col, amount=1.0):
    """Sparse light dust specks on dark parts. Returns a colour socket."""
    v = nt.n("ShaderNodeTexVoronoi", Scale=900.0)
    nt.l(nt.tc.outputs["Object"], v.inputs["Vector"])
    bw = nt.n("ShaderNodeRGBToBW")
    nt.l(v.outputs["Color"], bw.inputs[0])
    speck = nt.maprange(bw.outputs[0], 0.985 - 0.01 * amount, 1.0, 0.0, 0.35)
    return nt.mix(speck, base_col, (0.5, 0.5, 0.5, 1.0))


# ---------------------------------------------------------------- materials
def mat_panel(color_name):
    nt = NT("panel_paint")
    base = lin(L["colors"][color_name])
    # uneven paint thickness: gentle mottling
    mott = nt.noise(14.0, 6.0, 0.55)
    col = nt.mix(nt.maprange(mott, 0.3, 0.7, 0, 1), tuple(c * 0.82 for c in base) + (1.0,),
                 tuple(min(1.0, c * 1.12) for c in base) + (1.0,))
    # grime towards the edges (distance to the nearest edge, in panel heights)
    g = nt.sep("Generated")
    ex = nt.math("MULTIPLY", nt.math("MINIMUM", g.outputs[0], nt.math("SUBTRACT", 1.0, g.outputs[0])), PW / PH)
    ey = nt.math("MINIMUM", g.outputs[1], nt.math("SUBTRACT", 1.0, g.outputs[1]))
    e = nt.math("MINIMUM", ex, ey)
    grime = nt.maprange(e, 0.0, 0.09, 0.6, 1.0)
    grime = nt.math("MULTIPLY", grime, nt.maprange(nt.noise(60.0, 3.0), 0.3, 0.7, 0.9, 1.0))
    col = nt.mix(1.0, col, nt.gray(grime), "MULTIPLY")
    # wear: thin paint shows lighter, scratches catch the light
    wear = nt.image("panel_wear.png")
    col = nt.mix(nt.maprange(wear, 0, 1, 0, 0.75), col, tuple(min(1.0, c * 1.7 + 0.03) for c in base) + (1.0,))
    # silkscreen ink
    ink = nt.image("print_mask.png")
    col = nt.mix(ink, col, (0.80, 0.80, 0.78, 1.0))
    nt.set(**{"Base Color": col})
    rough = nt.maprange(nt.noise(25.0), 0.3, 0.7, 0.32, 0.48)
    rough = nt.mixf(wear, rough, 0.2)
    rough = nt.mixf(ink, rough, 0.55)
    coat_r = nt.maprange(nt.noise(8.0, 4.0), 0.35, 0.65, 0.06, 0.22)
    nt.set(Roughness=rough, **{"Coat Weight": 0.6, "Coat Roughness": coat_r})
    # orange peel, raised ink, scratch grooves
    n1 = nt.bump(nt.noise(700.0, 3.0), 0.08, 0.0002)
    n2 = nt.bump(nt.image("print_bump.png"), 0.5, 0.00006, n1)
    n3 = nt.bump(nt.math("MULTIPLY", wear, -1.0), 0.25, 0.00004, n2)
    nt.set(Normal=n3, **{"Coat Normal": n1})
    return nt.m


def mat_black_gloss(name, rough=0.22, coat=0.8, dust_amt=1.0):
    nt = NT(name)
    col = dust(nt, (0.010, 0.010, 0.011, 1.0), dust_amt)
    nt.set(**{"Base Color": col, "Roughness": rough, "Coat Weight": coat, "Coat Roughness": 0.1})
    nt.set(Normal=nt.bump(nt.noise(300.0, 4.0), 0.05, 0.0001))
    return nt.m


CAPS = {"black": (22, 22, 23), "cream": (226, 222, 206), "red": (196, 40, 36), "orange": (232, 108, 28)}


def pointer_mask(nt, r_from, width, z_min=None):
    """1 on the pointer stripe (knob-local +Y), with chipped paint."""
    s = nt.sep("Object")
    m = nt.math("LESS_THAN", nt.math("ABSOLUTE", s.outputs[0]), width / 2 * MM)
    m = nt.math("MULTIPLY", m, nt.math("GREATER_THAN", s.outputs[1], r_from * MM))
    if z_min is not None:
        m = nt.math("MULTIPLY", m, nt.math("GREATER_THAN", s.outputs[2], z_min * MM))
    return nt.math("MULTIPLY", m, nt.math("LESS_THAN", nt.noise(450.0, 2.0), 0.66))


def mat_cap(cap):
    nt = NT("knob_cap")
    base = lin(CAPS[cap])
    light = sum(CAPS[cap]) / 3 > 150
    # sand-textured paint: fine grain in colour and normal
    grain = nt.noise(2200.0, 2.0, 0.6)
    col = nt.mix(nt.maprange(grain, 0.3, 0.7, 0, 1), tuple(c * 0.75 for c in base) + (1.0,),
                 tuple(min(1.0, c * 1.25 + 0.006) for c in base) + (1.0,))
    if not light:
        col = dust(nt, col, 1.0)
    pm = pointer_mask(nt, 5.0, 5.2)
    col = nt.mix(pm, col, (0.02, 0.02, 0.02, 1.0) if light else (0.62, 0.62, 0.6, 1.0))
    nt.set(**{"Base Color": col, "Roughness": nt.mixf(pm, 0.78, 0.45), "Sheen Weight": 0.25,
              "Sheen Roughness": 0.4})
    nt.set(Normal=nt.bump(grain, 0.45, 0.00008))
    return nt.m


def mat_skirt():
    nt = NT("knob_skirt")
    col = dust(nt, (0.030, 0.034, 0.040, 1.0), 1.0)
    pm = pointer_mask(nt, 25.0, 5.6, z_min=11.0)
    col = nt.mix(pm, col, (0.62, 0.62, 0.6, 1.0))
    nt.set(**{"Base Color": col, "Roughness": nt.mixf(pm, 0.3, 0.45), "Coat Weight": 0.5, "Coat Roughness": 0.15})
    nt.set(Normal=nt.bump(nt.noise(350.0, 3.0), 0.04, 0.0001))
    return nt.m


def mat_chrome():
    nt = NT("chrome")
    nt.set(**{"Base Color": (0.9, 0.9, 0.92, 1.0), "Metallic": 1.0,
              "Roughness": nt.maprange(nt.noise(200.0), 0.3, 0.7, 0.08, 0.16)})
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
def build_panel(color_name):
    ob = prism("panel", rounded_rect(PW, PH, L["panel"]["corner"]), -8, 0, mat_panel(color_name))
    # countersink dimples for the screws
    r = L["screw_r"]
    for (x, y) in L["screws"]:
        c = lathe("sink", [(0, -3), (r + 0.8, -3), (r + 0.8, -1.0), (r + 2.6, 0.4), (0, 0.4)], None, 96, P(x, y))
        boolean(ob, c)
    md = ob.modifiers.new("bevel", "BEVEL")
    md.width = 1.4 * MM
    md.segments = 4
    md.limit_method = "ANGLE"
    md.angle_limit = math.radians(40)
    md.harden_normals = True
    # the sides (seen at the frame edges through the perspective camera) are bare, dark, worn metal
    side = NT("panel_side")
    side.set(**{"Base Color": (0.03, 0.025, 0.035, 1.0), "Metallic": 0.6, "Roughness": 0.45})
    ob.data.materials.append(side.m)
    for p in ob.data.polygons:
        p.use_smooth = False
        if p.normal.z < 0.9:
            p.material_index = 1
    return ob


def build_screw(x, y, rot):
    m = bpy.data.materials.get("screw") or mat_black_gloss("screw", 0.25, 0.9, 0.6)
    R = L["screw_r"]
    prof = [(0, -2.2), (R, -2.2)] + [(R * math.cos(a), -0.9 + 4.0 * math.sin(a))
                                    for a in [i / 16 * math.pi / 2 for i in range(16)]] + [(0, 3.1)]
    ob = lathe("screw", prof, m, 96, P(x, y))
    for i, ang in enumerate((0.0, math.pi / 2)):
        c = prism("slot%d" % i, [(-9.5, -1.4), (-7.0, -2.2), (7.0, -2.2), (9.5, -1.4), (9.5, 1.4), (7.0, 2.2),
                                 (-7.0, 2.2), (-9.5, 1.4)], 0.6, 10, None)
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


def build_knob(pitch_st, cap):
    k = L["pitch"]
    root = bpy.data.objects.new("knob", None)
    bpy.context.collection.objects.link(root)
    root.location = P(k["cx"], k["cy"])
    Rb, Rt, Rc = k["skirt_r"], k["skirt_r"] - 4.5, k["cap_r"]
    # skirt: tapered, 12 broad shallow scallops, top edge rounded into a lip under the cap
    per = 16
    segs = 12 * per
    zs = [0.0, 0.8, 9.0, 11.6, 12.9, 13.4]
    bm = bmesh.new()
    rings = []
    for zi, z in enumerate(zs):
        ring = []
        for s in range(segs):
            a = 2 * math.pi * s / segs
            sc = 1.7 * math.sin(math.pi * (s % per) / per) ** 0.8
            if zi == 0:
                r = Rb - 0.9 - sc * 0.6
            elif zi == 4:
                r = Rt - 1.3 - sc * 0.3
            elif zi == 5:
                r = Rc + 1.4
            else:
                r = Rb + (Rt - Rb) * min(1.0, z / 12.0) - sc
            ring.append(bm.verts.new((r * MM * math.cos(a), r * MM * math.sin(a), z * MM)))
        rings.append(ring)
    for zi in range(len(zs) - 1):
        for s in range(segs):
            bm.faces.new((rings[zi][s], rings[zi][(s + 1) % segs], rings[zi + 1][(s + 1) % segs], rings[zi + 1][s]))
    bm.faces.new(list(reversed(rings[0])))
    bm.faces.new(rings[-1])
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    skirt = mesh_obj("knob_skirt", bm, mat_skirt())
    sub = skirt.modifiers.new("sub", "SUBSURF")
    sub.levels = 1
    sub.render_levels = 2
    # cap: cylinder with a soft rounded top edge and a very slight dome
    prof = [(0, 13.0), (Rc, 13.0), (Rc, 21.0)] + quarter(2.6, Rc - 2.6, 21.0, 8)[1:] + [(Rc * 0.5, 23.75), (0, 23.85)]
    capo = lathe("knob_cap", prof, mat_cap(cap), 160)
    for o in (skirt, capo):
        o.parent = root
    # the cap sits a hair off-centre and a fraction of a degree off the skirt: real parts are not perfect
    capo.location = (0.12 * MM, -0.08 * MM, 0)
    capo.rotation_euler.z = math.radians(0.8)
    root.rotation_euler.z = -math.radians(pitch_st / k["range_st"] * k["sweep_deg"] / 2)
    return root


def build_inout(on):
    b = L["button_inout"]
    r = b["r"]
    loc = P(b["cx"], b["cy"])
    cup_m = mat_black_gloss("cup", 0.3, 0.7, 0.8)
    # cup: raised collar around a deep well
    lathe("btn_cup", [(r + 0.9, 1.0), (r + 0.9, 7.2), (r + 2.4, 8.6), (r + 5.4, 8.1), (r + 7.0, 3.0),
                      (r + 7.4, 0.0), (r + 7.4, -0.5)], cup_m, 128, loc)
    lathe("btn_well", [(0, 1.0), (r + 1.0, 1.0)], cup_m, 64, loc)
    cap_m = mat_black_gloss("btn_cap", 0.18, 1.0, 0.5)
    top = 3.6 if on else 14.0   # IN: pushed down inside the cup; OUT: proud of it
    prof = [(0, 1.2), (r, 1.2), (r, top - 2.2)] + quarter(2.2, r - 2.2, top - 2.2, 6)[1:] + \
        [(r * 0.5, top + 0.35), (0, top + 0.4)]
    lathe("btn_cap", prof, cap_m, 128, loc)
    led = L["led_inout"]
    lloc = P(led["cx"], led["cy"])
    lathe("led_bezel", [(led["r"] - 0.2, 0.5), (led["r"] + 1.6, 1.6), (led["r"] + 2.6, 0.8), (led["r"] + 2.8, -0.3)],
          mat_black_gloss("led_bezel", 0.3, 0.6), 64, lloc)
    prof = [(0, 0.0), (led["r"], 0.0)] + [(led["r"] * math.cos(a), 3.4 * math.sin(a))
                                          for a in [i / 8 * math.pi / 2 for i in range(1, 8)]] + [(0, 3.4)]
    lathe("led", prof, mat_led(on), 64, P(led["cx"], led["cy"], 0.3))
    if on:
        pl = bpy.data.lights.new("led_glow", "POINT")
        pl.energy = 0.15
        pl.color = (0.25, 1.0, 0.3)
        pl.shadow_soft_size = 0.003
        lp = bpy.data.objects.new("led_glow", pl)
        bpy.context.collection.objects.link(lp)
        lp.location = P(led["cx"], led["cy"], 7)


def build_switch(hold):
    s = L["switch"]
    ch = mat_chrome()
    loc = P(s["cx"], s["cy"])
    # flat washer, hex nut, threaded bushing
    lathe("sw_washer", [(4.8, 0.0), (13.5, 0.0), (13.8, 0.5), (13.5, 1.0), (4.8, 1.0)], ch, 96, loc)
    nut = prism("sw_nut", [(10.5 * math.cos(math.pi / 6 + i * math.pi / 3), 10.5 * math.sin(math.pi / 6 + i * math.pi / 3))
                           for i in range(6)], 1.0, 4.6, ch)
    nut.location = loc
    nut.rotation_euler.z = math.radians(7)
    add_bevel(nut, 0.7, 2, 30)
    thr = [(4.6, 4.5)]
    for i in range(12):
        thr += [(5.0, 4.5 + i * 0.6 + 0.3), (5.5, 4.5 + i * 0.6 + 0.6)]
    thr += [(5.0, 12.0), (4.2, 12.6), (3.0, 12.6), (3.0, 9.0)]
    lathe("sw_bush", thr, ch, 64, loc)
    # bat lever: pivot inside the bushing; tapered body ending in a rounded tip of the same radius
    piv = bpy.data.objects.new("sw_pivot", None)
    bpy.context.collection.objects.link(piv)
    piv.location = P(s["cx"], s["cy"], 10.0)
    L0, r0, r1 = 30.0, 3.1, 2.2
    prof = [(0, 0.0), (r0, 0.0)] + [(r0 + (r1 - r0) * (i / 10) ** 0.8, L0 * i / 10) for i in range(1, 11)] + \
        quarter(r1, 0.0, L0, 8)[1:-1] + [(0, L0 + r1)]
    bat = lathe("sw_bat", prof, ch, 64)
    bat.parent = piv
    # HOLD = lever towards the top of the panel, FOLLOW = towards the bottom
    piv.rotation_euler.x = math.radians(-38 if hold else 38)


def build_lights_camera(scale):
    sc = bpy.context.scene
    cam_d = bpy.data.cameras.new("cam")
    cam_d.type = "PERSP"
    cam_d.sensor_fit = "HORIZONTAL"
    cam_d.sensor_width = 36.0
    cam_d.lens = 36.0 * CAM_Z / (PW * MM)
    cam_d.clip_start = 0.1
    cam_d.clip_end = 10
    cam = bpy.data.objects.new("cam", cam_d)
    sc.collection.objects.link(cam)
    cam.location = (0, 0, CAM_Z)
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

    # key: soft box up and to the left; shadows fall to the lower right as in the reference
    area("key", 0.7, 0.5, 26.0, (-0.55, 0.5, 0.75), (0.05, -0.02, 0))
    # broad, dim fill from the camera side so shadow sides stay readable
    area("fill", 1.6, 1.0, 9.0, (0.2, -0.3, 1.4), (0, 0, 0), (0.95, 0.97, 1.0))
    # thin overhead strip: a soft reflected highlight band on glossy paint and black parts
    area("strip", 1.8, 0.06, 6.0, (0.0, 0.32, 0.9), (0.0, 0.05, 0))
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


def main():
    o = args()
    bpy.ops.wm.read_factory_settings(use_empty=True)
    build_panel(o["color"])
    for i, (x, y) in enumerate(L["screws"]):
        build_screw(x, y, [0.35, 1.1, 0.7, 0.15, 1.35][i % 5])
    build_knob(o["pitch"], o["cap"])
    build_inout(o["inout"] == "in")
    build_switch(o["formant"] == "hold")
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

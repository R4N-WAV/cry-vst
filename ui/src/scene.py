"""Blender 4.2 scene for the Cry panel. Run headless with the bpy module (pip install "bpy==4.2.*",
Python 3.11; it includes OpenImageDenoise) or with Blender 4.2 itself:

    python3.11 ui/src/scene.py -- --out ui/out/mockup.png [--scale 2] [--samples 96]
            [--pitch 0] [--character keep|shift] [--inout in|out] [--only full|knob|bg] [--blend file.blend]

Units: 1 logical pixel = 1 mm. Logical (x, y) with origin at the panel's top-left maps to
Blender X = x - W/2, Y = H/2 - y (in mm, scaled by 0.001 to metres). The panel's face is z = 0.
The orthographic camera looks straight down, so the render lines up pixel-exactly with layout.json.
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
EXPOSURE = -1.45
PW, PH = L["panel"]["w"], L["panel"]["h"]


def args():
    a = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    o = {"out": os.path.join(OUTDIR, "mockup.png"), "scale": 2.0, "samples": 96, "pitch": 0.0,
         "character": "shift", "inout": "in", "only": "full", "blend": None, "cap": "cream",
         "border": ""}
    i = 0
    while i < len(a):
        k = a[i][2:]
        v = a[i + 1]
        o[k] = type(o[k])(v) if o[k] is not None and not isinstance(o[k], str) else v
        i += 2
    return o


def P(x, y, z=0.0):
    return Vector(((x - PW / 2) * MM, (PH / 2 - y) * MM, z * MM))


# ---------------------------------------------------------------- materials
def new_mat(name):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
    nt.links.new(bsdf.outputs[0], out.inputs[0])
    return m, nt, bsdf


def srgb_to_lin(c):
    c = c / 255.0
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def mat_panel():
    m, nt, b = new_mat("panel_paint")
    N, Ln = nt.nodes, nt.links
    tc = N.new("ShaderNodeTexCoord")
    obj = tc.outputs["Object"]
    # print mask image, mapped by generated coords (panel bbox == print bbox)
    img = N.new("ShaderNodeTexImage")
    img.image = bpy.data.images.load(os.path.join(OUTDIR, "print_mask.png"))
    img.image.colorspace_settings.name = "Non-Color"
    img.interpolation = "Cubic"
    Ln.new(tc.outputs["Generated"], img.inputs[0])
    bumpimg = N.new("ShaderNodeTexImage")
    bumpimg.image = bpy.data.images.load(os.path.join(OUTDIR, "print_bump.png"))
    bumpimg.image.colorspace_settings.name = "Non-Color"
    bumpimg.interpolation = "Cubic"
    Ln.new(tc.outputs["Generated"], bumpimg.inputs[0])

    base = [srgb_to_lin(c) for c in L["panel"]["color_srgb"]]
    # mottled paint: low-frequency value/hue drift
    mott = N.new("ShaderNodeTexNoise")
    mott.inputs["Scale"].default_value = 9.0
    mott.inputs["Detail"].default_value = 6.0
    mott.inputs["Roughness"].default_value = 0.6
    Ln.new(obj, mott.inputs["Vector"])
    ramp = N.new("ShaderNodeValToRGB")
    ramp.color_ramp.elements[0].position = 0.3
    ramp.color_ramp.elements[0].color = (base[0] * 0.82, base[1] * 0.80, base[2] * 0.85, 1)
    ramp.color_ramp.elements[1].position = 0.75
    ramp.color_ramp.elements[1].color = (base[0] * 1.08, base[1] * 1.1, base[2] * 1.06, 1)
    Ln.new(mott.outputs["Fac"], ramp.inputs[0])
    # fine speckle (powder coat flecks): light and dark dots
    spk = N.new("ShaderNodeTexVoronoi")
    spk.inputs["Scale"].default_value = 700.0
    Ln.new(obj, spk.inputs["Vector"])
    bw = N.new("ShaderNodeRGBToBW")
    Ln.new(spk.outputs["Color"], bw.inputs[0])
    spr = N.new("ShaderNodeValToRGB")
    spr.color_ramp.interpolation = "CONSTANT"
    spr.color_ramp.elements[0].position = 0.0
    spr.color_ramp.elements[0].color = (0.62, 0.62, 0.62, 1)
    spr.color_ramp.elements[1].position = 0.07
    spr.color_ramp.elements[1].color = (1, 1, 1, 1)
    e = spr.color_ramp.elements.new(0.93)
    e.color = (1.35, 1.3, 1.35, 1)
    Ln.new(bw.outputs[0], spr.inputs[0])
    mulspk = N.new("ShaderNodeMix")
    mulspk.data_type = "RGBA"
    mulspk.blend_type = "MULTIPLY"
    mulspk.inputs["Factor"].default_value = 1.0
    Ln.new(ramp.outputs[0], mulspk.inputs[6])
    Ln.new(spr.outputs[0], mulspk.inputs[7])
    wimg = N.new("ShaderNodeTexImage")
    wimg.image = bpy.data.images.load(os.path.join(OUTDIR, "panel_wear.png"))
    wimg.image.colorspace_settings.name = "Non-Color"
    Ln.new(tc.outputs["Generated"], wimg.inputs[0])
    worn = N.new("ShaderNodeMix")
    worn.data_type = "RGBA"
    Ln.new(wimg.outputs["Color"], worn.inputs["Factor"])
    Ln.new(mulspk.outputs[2], worn.inputs[6])
    worn.inputs[7].default_value = (min(1, base[0] * 1.9), min(1, base[1] * 2.3), min(1, base[2] * 1.45), 1)
    # ink
    mixc = N.new("ShaderNodeMix")
    mixc.data_type = "RGBA"
    Ln.new(img.outputs["Color"], mixc.inputs["Factor"])
    Ln.new(worn.outputs[2], mixc.inputs[6])
    mixc.inputs[7].default_value = (0.80, 0.79, 0.76, 1)
    Ln.new(mixc.outputs[2], b.inputs["Base Color"])
    # roughness: paint satin with drift, ink a bit glossier
    rn = N.new("ShaderNodeTexNoise")
    rn.inputs["Scale"].default_value = 30.0
    Ln.new(obj, rn.inputs["Vector"])
    rr = N.new("ShaderNodeMapRange")
    rr.inputs["To Min"].default_value = 0.42
    rr.inputs["To Max"].default_value = 0.62
    Ln.new(rn.outputs["Fac"], rr.inputs["Value"])
    mixr = N.new("ShaderNodeMix")
    Ln.new(img.outputs["Color"], mixr.inputs["Factor"])
    Ln.new(rr.outputs["Result"], mixr.inputs["A"])
    mixr.inputs["B"].default_value = 0.38
    Ln.new(mixr.outputs["Result"], b.inputs["Roughness"])
    b.inputs["Coat Weight"].default_value = 0.15
    b.inputs["Coat Roughness"].default_value = 0.35
    # bump: orange-peel texture + raised ink
    peel = N.new("ShaderNodeTexNoise")
    peel.inputs["Scale"].default_value = 900.0
    peel.inputs["Detail"].default_value = 3.0
    Ln.new(obj, peel.inputs["Vector"])
    b1 = N.new("ShaderNodeBump")
    b1.inputs["Strength"].default_value = 0.22
    b1.inputs["Distance"].default_value = 0.0002
    Ln.new(peel.outputs["Fac"], b1.inputs["Height"])
    b2 = N.new("ShaderNodeBump")
    b2.inputs["Strength"].default_value = 0.6
    b2.inputs["Distance"].default_value = 0.00008
    Ln.new(bumpimg.outputs["Color"], b2.inputs["Height"])
    Ln.new(b1.outputs[0], b2.inputs["Normal"])
    Ln.new(b2.outputs[0], b.inputs["Normal"])
    return m


def mat_simple(name, color, rough, metal=0.0, coat=0.0, aniso=0.0):
    m, nt, b = new_mat(name)
    b.inputs["Base Color"].default_value = (*color, 1)
    b.inputs["Roughness"].default_value = rough
    b.inputs["Metallic"].default_value = metal
    b.inputs["Coat Weight"].default_value = coat
    if aniso:
        b.inputs["Anisotropic"].default_value = aniso
    return m, nt, b


def add_micro_bump(nt, b, scale=400.0, strength=0.08):
    N, Ln = nt.nodes, nt.links
    tc = N.new("ShaderNodeTexCoord")
    nz = N.new("ShaderNodeTexNoise")
    nz.inputs["Scale"].default_value = scale
    Ln.new(tc.outputs["Object"], nz.inputs["Vector"])
    bp = N.new("ShaderNodeBump")
    bp.inputs["Strength"].default_value = strength
    bp.inputs["Distance"].default_value = 0.0001
    Ln.new(nz.outputs["Fac"], bp.inputs["Height"])
    Ln.new(bp.outputs[0], b.inputs["Normal"])


def mat_brushed_cap():
    """Dark anodised cap with concentric machining rings."""
    m, nt, b = mat_simple("knob_cap", (0.018, 0.018, 0.02), 0.32, metal=0.85)
    N, Ln = nt.nodes, nt.links
    tc = N.new("ShaderNodeTexCoord")
    sep = N.new("ShaderNodeSeparateXYZ")
    Ln.new(tc.outputs["Object"], sep.inputs[0])
    # radius = length(xy)
    vec = N.new("ShaderNodeCombineXYZ")
    Ln.new(sep.outputs[0], vec.inputs[0])
    Ln.new(sep.outputs[1], vec.inputs[1])
    ln = N.new("ShaderNodeVectorMath")
    ln.operation = "LENGTH"
    Ln.new(vec.outputs[0], ln.inputs[0])
    wave = N.new("ShaderNodeTexNoise")
    wave.inputs["Scale"].default_value = 3.0
    wave.inputs["Detail"].default_value = 0.0
    # 1D noise along radius → rings
    mulr = N.new("ShaderNodeMath")
    mulr.operation = "MULTIPLY"
    mulr.inputs[1].default_value = 9000.0
    Ln.new(ln.outputs["Value"], mulr.inputs[0])
    cmb = N.new("ShaderNodeCombineXYZ")
    Ln.new(mulr.outputs[0], cmb.inputs[0])
    Ln.new(cmb.outputs[0], wave.inputs["Vector"])
    bp = N.new("ShaderNodeBump")
    bp.inputs["Strength"].default_value = 0.25
    bp.inputs["Distance"].default_value = 0.00005
    Ln.new(wave.outputs["Fac"], bp.inputs["Height"])
    Ln.new(bp.outputs[0], b.inputs["Normal"])
    rr = N.new("ShaderNodeMapRange")
    rr.inputs["To Min"].default_value = 0.26
    rr.inputs["To Max"].default_value = 0.40
    Ln.new(wave.outputs["Fac"], rr.inputs["Value"])
    Ln.new(rr.outputs[0], b.inputs["Roughness"])
    b.inputs["Anisotropic"].default_value = 0.7
    # tangent around Z so highlights run in rings
    tg = N.new("ShaderNodeTangent")
    tg.direction_type = "RADIAL"
    tg.axis = "Z"
    Ln.new(tg.outputs[0], b.inputs["Tangent"])
    return m


def mat_led(on):
    m, nt, b = new_mat("led_on" if on else "led_off")
    b.inputs["Base Color"].default_value = (0.05, 0.6, 0.08, 1) if on else (0.02, 0.08, 0.02, 1)
    b.inputs["Roughness"].default_value = 0.08
    b.inputs["Transmission Weight"].default_value = 0.6
    b.inputs["Coat Weight"].default_value = 1.0
    if on:
        b.inputs["Emission Color"].default_value = (0.15, 1.0, 0.18, 1)
        b.inputs["Emission Strength"].default_value = 6.0
    return m


# ---------------------------------------------------------------- geometry helpers
def mesh_obj(name, bm, mat=None, smooth=True):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(ob)
    if mat:
        ob.data.materials.append(mat)
    if smooth:
        for p in me.polygons:
            p.use_smooth = True
    return ob


def prism(name, pts2d, z0, z1, mat=None):
    """Extrude a 2D outline (mm, local) from z0 to z1 (mm)."""
    bm = bmesh.new()
    bot = [bm.verts.new((x * MM, y * MM, z0 * MM)) for x, y in pts2d]
    face = bm.faces.new(bot)
    r = bmesh.ops.extrude_face_region(bm, geom=[face])
    top = [v for v in r["geom"] if isinstance(v, bmesh.types.BMVert)]
    for v in top:
        v.co.z = z1 * MM
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return mesh_obj(name, bm, mat, smooth=False)


def add_bevel(ob, width_mm, segs=4, angle=30):
    md = ob.modifiers.new("bevel", "BEVEL")
    md.width = width_mm * MM
    md.segments = segs
    md.limit_method = "ANGLE"
    md.angle_limit = math.radians(angle)
    md.harden_normals = False
    for p in ob.data.polygons:
        p.use_smooth = True
    ob.data.set_sharp_from_angle(angle=math.radians(angle))
    ob.modifiers.new("wn", "WEIGHTED_NORMAL").keep_sharp = True
    return md


def circle(r, n, phase=0.0):
    return [(r * math.cos(phase + 2 * math.pi * i / n), r * math.sin(phase + 2 * math.pi * i / n)) for i in range(n)]


def cyl(name, r, z0, z1, mat, n=96, bevel=0.0, segs=3):
    ob = prism(name, circle(r, n), z0, z1, mat)
    if bevel:
        add_bevel(ob, bevel, segs)
    for p in ob.data.polygons:
        p.use_smooth = True
    return ob


def rounded_rect(w, h, r, n=12):
    pts = []
    for cx, cy, a0 in [(w / 2 - r, h / 2 - r, 0), (-w / 2 + r, h / 2 - r, 90), (-w / 2 + r, -h / 2 + r, 180),
                       (w / 2 - r, -h / 2 + r, 270)]:
        for i in range(n + 1):
            a = math.radians(a0 + 90 * i / n)
            pts.append((cx + r * math.cos(a), cy + r * math.sin(a)))
    return pts


# ---------------------------------------------------------------- parts
def build_panel():
    ob = prism("panel", rounded_rect(PW, PH, L["panel"]["corner"]), -6, 0, mat_panel())
    add_bevel(ob, 2.0, 5, 40)
    for p in ob.data.polygons:
        p.use_smooth = True
    # backing (rack shelf) behind the panel so the rounded corners show a dark surround
    back = prism("backing", rounded_rect(PW + 80, PH + 80, 2), -12, -8,
                 mat_simple("backing", (0.012, 0.012, 0.014), 0.7)[0])
    return ob


def build_screw(x, y, seed):
    m = bpy.data.materials.get("screw")
    if m is None:
        m, nt, bs = mat_simple("screw", (0.012, 0.012, 0.013), 0.3, metal=0.3, coat=0.7)
        add_micro_bump(nt, bs, 900, 0.05)
    R = 12.5
    bm = bmesh.new()
    bmesh.ops.create_uvsphere(bm, u_segments=64, v_segments=32, radius=R * MM)
    for v in list(bm.verts):
        if v.co.z < -1e-6:
            v.co.z = 0.0
    bmesh.ops.scale(bm, vec=(1, 1, 0.42), verts=bm.verts)
    ob = mesh_obj("screw", bm, m)
    ob.location = P(x, y, 0.0)
    # Phillips recess: two wide slots with tapered ends
    for i, ang in enumerate((0.0, math.pi / 2)):
        c = prism("slot", [(-8.5, -1.9), (-6.5, -2.4), (6.5, -2.4), (8.5, -1.9), (8.5, 1.9), (6.5, 2.4), (-6.5, 2.4),
                           (-8.5, 1.9)], -1, 8, None)
        c.location = P(x, y, 1.0)
        c.rotation_euler.z = ang + seed
        c.hide_render = True
        md = ob.modifiers.new("cut%d" % i, "BOOLEAN")
        md.object = c
        md.operation = "DIFFERENCE"
        md.solver = "EXACT"
    # conical centre of the recess
    bev = ob.modifiers.new("bev", "BEVEL")
    bev.width = 0.35 * MM
    bev.segments = 2
    bev.limit_method = "ANGLE"
    return ob


CAPS = {"cream": (226, 222, 208), "black": (24, 24, 26), "orange": (232, 108, 28), "red": (200, 36, 36),
        "green": (38, 128, 58), "yellow": (238, 192, 30), "teal": (30, 150, 150), "silver": (175, 176, 180)}


def mat_cap(name):
    rgb = CAPS[name]
    base = [srgb_to_lin(c) for c in rgb]
    m, nt, b = mat_simple("knob_cap", tuple(base), 0.5, coat=0.15)
    N, Ln = nt.nodes, nt.links
    tc = N.new("ShaderNodeTexCoord")
    # painted, grainy cap: fine noise in colour and bump
    nz = N.new("ShaderNodeTexNoise")
    nz.inputs["Scale"].default_value = 1500.0
    nz.inputs["Detail"].default_value = 2.0
    Ln.new(tc.outputs["Object"], nz.inputs["Vector"])
    bp = N.new("ShaderNodeBump")
    bp.inputs["Strength"].default_value = 0.35
    bp.inputs["Distance"].default_value = 0.00006
    Ln.new(nz.outputs["Fac"], bp.inputs["Height"])
    Ln.new(bp.outputs[0], b.inputs["Normal"])
    mott = N.new("ShaderNodeTexNoise")
    mott.inputs["Scale"].default_value = 60.0
    Ln.new(tc.outputs["Object"], mott.inputs["Vector"])
    ramp = N.new("ShaderNodeValToRGB")
    ramp.color_ramp.elements[0].color = (base[0] * 0.85, base[1] * 0.85, base[2] * 0.85, 1)
    ramp.color_ramp.elements[1].color = (base[0] * 1.08, base[1] * 1.08, base[2] * 1.08, 1)
    Ln.new(mott.outputs["Fac"], ramp.inputs[0])
    Ln.new(ramp.outputs[0], b.inputs["Base Color"])
    light = sum(rgb) / 3 > 150
    return m, light


def build_knob(pitch_st, cap_name="cream"):
    k = L["pitch"]
    root = bpy.data.objects.new("knob", None)
    bpy.context.collection.objects.link(root)
    root.location = P(k["cx"], k["cy"])
    skirt_m, nt, bs = mat_simple("knob_skirt", (0.028, 0.031, 0.036), 0.36, coat=0.35)
    add_micro_bump(nt, bs, 700, 0.06)
    # fluted skirt: 90 rounded flutes
    R, n = k["skirt_r"], 64
    pts = []
    for i in range(n * 8):
        a = 2 * math.pi * i / (n * 8)
        r = R - 2.4 * (0.5 - 0.5 * math.cos(2 * math.pi * i / 8)) ** 0.6
        pts.append((r * math.cos(a), r * math.sin(a)))
    skirt = prism("knob_skirt", pts, 0, 13, skirt_m)
    for p in skirt.data.polygons:
        p.use_smooth = True
    skirt.data.set_sharp_from_angle(angle=math.radians(50))
    # sloped top of the skirt (cone frustum) up to the cap
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=180, radius1=(R - 0.6) * MM, radius2=(k["cap_r"] + 2) * MM,
                          depth=6 * MM)
    bmesh.ops.translate(bm, vec=(0, 0, 16 * MM), verts=bm.verts)
    top = mesh_obj("knob_skirt_top", bm, skirt_m)
    add_bevel(top, 0.8, 3, 30)
    cm, light = mat_cap(cap_name)
    cap = cyl("knob_cap", k["cap_r"], 18.0, 31, cm, 180, 4.5, 8)
    ptr_col = (0.02, 0.02, 0.02) if light else (0.80, 0.80, 0.78)
    ptr_m = mat_simple("pointer", ptr_col, 0.35, metal=0.0 if light else 0.4)[0]
    # pointer on the cap: from near the centre to the edge, a little proud of the surface
    ptr = prism("pointer", [(-2.0, 10), (2.0, 10), (2.3, k["cap_r"] - 3.2), (-2.3, k["cap_r"] - 3.2)], 30.2, 31.15, ptr_m)
    add_bevel(ptr, 0.3, 2, 40)
    # and continuing across the sloped skirt top (white on the dark skirt)
    white = mat_simple("pointer_w", (0.82, 0.82, 0.8), 0.4)[0]
    sl = prism("pointer_skirt", [(-2.3, k["cap_r"] + 1.5), (2.3, k["cap_r"] + 1.5), (2.5, R - 1.2), (-2.5, R - 1.2)],
               0, 1.0, white)
    sl.location.z = 0
    # tilt the strip to follow the frustum
    h0, h1 = 19.0, 13.2
    for v in sl.data.vertices:
        rr = v.co.y / MM
        t = (rr - (k["cap_r"] + 1.5)) / ((R - 1.2) - (k["cap_r"] + 1.5))
        v.co.z += (h0 + (h1 - h0) * t) * MM
    for o in (skirt, top, cap, ptr, sl):
        o.parent = root
    root.rotation_euler.z = -math.radians(pitch_st / k["range_st"] * k["sweep_deg"] / 2)
    return root


def build_inout(on):
    b = L["button_inout"]
    chrome = bpy.data.materials.get("chrome") or mat_simple("chrome", (0.85, 0.85, 0.86), 0.12, metal=1.0)[0]
    dark = mat_simple("bezel_dark", (0.03, 0.032, 0.036), 0.3, metal=0.6, coat=0.4)[0]
    bez = cyl("btn_bezel", b["r"] + 5, 0, 3.0, dark, 128, 1.2, 4)
    bez.location = P(b["cx"], b["cy"])
    hole = cyl("btn_well", b["r"] + 1.2, 2.0, 3.2, mat_simple("well", (0.005, 0.005, 0.005), 0.8)[0], 96)
    hole.location = P(b["cx"], b["cy"])
    rub = mat_simple("btn_cap", (0.012, 0.012, 0.013), 0.28, coat=0.5)[0]
    add_micro_bump(rub.node_tree, rub.node_tree.nodes["Principled BSDF"], 1200, 0.05)
    top = 9.0 if on else 12.0
    cap = cyl("btn_cap", b["r"], 2.5, top, rub, 128, 5.0, 8)
    cap.location = P(b["cx"], b["cy"])
    led = L["led_inout"]
    lb = cyl("led_bezel", led["r"] + 3.2, 0, 2.2, dark, 64, 0.8, 3)
    lb.location = P(led["cx"], led["cy"])
    bm = bmesh.new()
    bmesh.ops.create_uvsphere(bm, u_segments=48, v_segments=24, radius=led["r"] * MM)
    for v in list(bm.verts):
        if v.co.z < 0:
            v.co.z = 0
    bmesh.ops.scale(bm, vec=(1, 1, 0.7), verts=bm.verts)
    lo = mesh_obj("led", bm, mat_led(on))
    lo.location = P(led["cx"], led["cy"], 1.5)
    if on:
        pl = bpy.data.lights.new("led_glow", "POINT")
        pl.energy = 0.08
        pl.color = (0.2, 1.0, 0.25)
        pl.shadow_soft_size = 0.004
        lp = bpy.data.objects.new("led_glow", pl)
        bpy.context.collection.objects.link(lp)
        lp.location = P(led["cx"], led["cy"], 9)


def build_switch(keep):
    s = L["switch"]
    chrome = bpy.data.materials.get("chrome") or mat_simple("chrome", (0.85, 0.85, 0.86), 0.12, metal=1.0)[0]
    washer = cyl("sw_washer", 13.0, 0.0, 1.3, chrome, 96, 0.4, 2)
    washer.location = P(s["cx"], s["cy"])
    nut = prism("sw_nut", circle(9.5, 6, math.pi / 6), 2.5, 6.0, chrome)
    add_bevel(nut, 0.6, 2, 30)
    nut.location = P(s["cx"], s["cy"])
    bush = cyl("sw_bush", 5.8, 5.5, 9.0, chrome, 64, 0.5, 2)
    bush.location = P(s["cx"], s["cy"])
    # bat handle: tapered cylinder + ball tip, pivot inside the bushing
    piv = bpy.data.objects.new("sw_pivot", None)
    bpy.context.collection.objects.link(piv)
    piv.location = P(s["cx"], s["cy"], 7.0)
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=48, radius1=4.4 * MM, radius2=2.9 * MM, depth=36 * MM)
    bmesh.ops.translate(bm, vec=(0, 0, 18 * MM), verts=bm.verts)
    bat = mesh_obj("sw_bat", bm, chrome)
    bm = bmesh.new()
    bmesh.ops.create_uvsphere(bm, u_segments=48, v_segments=24, radius=4.6 * MM)
    bmesh.ops.translate(bm, vec=(0, 0, 36 * MM), verts=bm.verts)
    tip = mesh_obj("sw_tip", bm, chrome)
    for o in (bat, tip):
        o.parent = piv
    piv.rotation_euler.y = math.radians(-66 if keep else 66)


def build_lights_camera(scale, transparent_corners=False):
    sc = bpy.context.scene
    cam_d = bpy.data.cameras.new("cam")
    cam_d.type = "ORTHO"
    cam_d.ortho_scale = PW * MM
    cam_d.clip_start = 0.01
    cam_d.clip_end = 5
    cam = bpy.data.objects.new("cam", cam_d)
    sc.collection.objects.link(cam)
    cam.location = (0, 0, 1.0)
    sc.camera = cam
    sc.render.resolution_x = int(PW * scale)
    sc.render.resolution_y = int(PH * scale)
    # key: large soft box above the top edge, so shadows fall downwards like the reference
    key = bpy.data.lights.new("key", "AREA")
    key.shape = "RECTANGLE"
    key.size = 1.2
    key.size_y = 0.16
    key.energy = 34
    ko = bpy.data.objects.new("key", key)
    sc.collection.objects.link(ko)
    ko.location = (0.0, 0.75, 0.55)
    ko.rotation_euler = (math.radians(-52), 0, 0)
    # fill from the lower left
    fill = bpy.data.lights.new("fill", "AREA")
    fill.size = 1.0
    fill.energy = 1.2
    fo = bpy.data.objects.new("fill", fill)
    sc.collection.objects.link(fo)
    fo.location = (-0.5, -0.35, 0.6)
    fo.rotation_euler = (math.radians(30), math.radians(-35), 0)
    # narrow top strip for crisp highlights on chrome and the knob bevel
    strip = bpy.data.lights.new("strip", "AREA")
    strip.shape = "RECTANGLE"
    strip.size = 1.4
    strip.size_y = 0.04
    strip.energy = 5
    so = bpy.data.objects.new("strip", strip)
    sc.collection.objects.link(so)
    so.location = (0.0, 0.25, 0.7)
    so.rotation_euler = (math.radians(-18), 0, 0)
    w = bpy.data.worlds.new("w")
    w.use_nodes = True
    w.node_tree.nodes["Background"].inputs[0].default_value = (0.03, 0.03, 0.035, 1)
    w.node_tree.nodes["Background"].inputs[1].default_value = 0.08
    sc.world = w


def setup_render(samples, out):
    sc = bpy.context.scene
    sc.render.engine = "CYCLES"
    sc.cycles.device = "CPU"
    sc.cycles.samples = samples
    sc.cycles.use_adaptive_sampling = True
    sc.cycles.use_denoising = True
    try:
        sc.cycles.denoiser = "OPENIMAGEDENOISE"
    except Exception:
        pass
    sc.cycles.max_bounces = 8
    sc.render.film_transparent = False
    sc.view_settings.view_transform = "Standard"
    sc.view_settings.look = "None"
    sc.view_settings.exposure = EXPOSURE
    sc.render.image_settings.file_format = "PNG"
    sc.render.image_settings.color_mode = "RGBA"
    sc.render.filepath = out


def main():
    o = args()
    bpy.ops.wm.read_factory_settings(use_empty=True)
    build_panel()
    for i, (x, y) in enumerate(L["screws"]):
        build_screw(x, y, 0.37 * i + 0.2)
    build_knob(o["pitch"], o["cap"])
    build_inout(o["inout"] == "in")
    build_switch(o["character"] == "keep")
    build_lights_camera(o["scale"])
    setup_render(o["samples"], o["out"])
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

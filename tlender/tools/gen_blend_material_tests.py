# Generates the .blend files of Tlender's material import tests (tests/test_blend_materials.c), one folder per Blender
# version, each with a JSON reference dumped by the Blender that wrote it.
#
#   blender -b --factory-startup --python tools/gen_blend_material_tests.py -- [<out_root>] [--render]
#
# Writes <out_root>/v<MAJOR><MINOR 2 digits>/materials.blend + materials.json (default out_root:
# tests/data/blend_materials). The textures are <out_root>/textures/*.png ("//../textures/..." in the files); one of
# them is also packed into the .blend, and one image points to a folder that doesn't exist (the file is found by name in
# ../textures).
#
# The scene is a camera looking down at a grid of planes, one material per plane. Most materials end in an Emission
# shader, so the render is the value of the node tree (no lighting noise): images, mapping, node groups (nested, with
# reroutes, constants and conversions at their sockets), Normal Map (tangent, object, world), displacement rendered as
# bump, curves, Vector Rotate, UV Map, Attribute, Color Attribute, Ambient Occlusion, muted nodes... The last plane is a
# Principled BSDF with textures and a normal map lit by a sun (direct light only).
#
# With --render, the JSON also gets Cycles' render of the scene (linear RGB of every pixel), which the test compares with
# Tlender's CPU render of the imported file.
import json
import math
import os
import sys

import bpy

V = bpy.app.version
TEX = 64  # texture size
MARGIN = 3  # pixels left out at the edges of each plane in the render reference
BLOCKS = 8  # blocks per side of each plane in the render reference


def args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    pos = [a for a in argv if not a.startswith("--")]
    root = pos[0] if pos else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "data",
                                           "blend_materials")
    return os.path.abspath(root), "--render" in argv


def r4(x):
    return round(float(x), 4)


# ---------------------------------------------------------------------------
# Textures
# ---------------------------------------------------------------------------

def save_png(path, name, fn):
    img = bpy.data.images.new(name, TEX, TEX, alpha=True)
    px = []
    for y in range(TEX):
        for x in range(TEX):
            px.extend(fn(x, y))
    img.pixels.foreach_set(px)
    img.filepath_raw = path
    img.file_format = "PNG"
    img.save()
    bpy.data.images.remove(img)


def make_textures(root):
    d = os.path.join(root, "textures")
    os.makedirs(d, exist_ok=True)

    def color(x, y):  # gradients and an 8-pixel checker in blue, alpha falling to the right
        u, v = (x + 0.5) / TEX, (y + 0.5) / TEX
        chk = 1.0 if ((x // 8) + (y // 8)) % 2 else 0.25
        return [u, v, chk, 1.0 - 0.5 * u]

    def height(x, y):  # tangent-space normal map of h = 0.1 sin(2 pi u) cos(2 pi v) (bumps along U and V)
        u, v = (x + 0.5) / TEX, (y + 0.5) / TEX
        dx = 0.1 * 2 * math.pi * math.cos(2 * math.pi * u) * math.cos(2 * math.pi * v)
        dy = -0.1 * 2 * math.pi * math.sin(2 * math.pi * u) * math.sin(2 * math.pi * v)
        n = (-dx, -dy, 1.0)
        l = math.sqrt(sum(c * c for c in n))
        return [0.5 + 0.5 * n[0] / l, 0.5 + 0.5 * n[1] / l, 0.5 + 0.5 * n[2] / l, 1.0]

    def rough(x, y):  # a soft ramp for roughness / metallic
        u = (x + 0.5) / TEX
        return [0.2 + 0.6 * u, 0.5, 0.8 - 0.6 * u, 1.0]

    save_png(os.path.join(d, "color.png"), "color", color)
    save_png(os.path.join(d, "normal.png"), "normal", height)
    save_png(os.path.join(d, "rough.png"), "rough", rough)
    save_png(os.path.join(d, "packed.png"), "packed", lambda x, y: [1.0 - (x + 0.5) / TEX, 0.3, (y + 0.5) / TEX, 1.0])
    save_png(os.path.join(d, "found.png"), "found", lambda x, y: [0.9, (x + 0.5) / TEX, 0.1, 1.0])
    return d


# ---------------------------------------------------------------------------
# Scene
# ---------------------------------------------------------------------------

def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def node(nt, idname, loc, **props):
    n = nt.nodes.new(idname)
    n.location = loc
    for k, v in props.items():
        setattr(n, k, v)
    return n


def material(name):
    m = bpy.data.materials.new(name)
    if not m.node_tree:
        m.use_nodes = True  # 5.x: always
    for owner in (m, getattr(m, "cycles", None)):
        if owner is not None and hasattr(owner, "displacement_method"):
            owner.displacement_method = "BUMP"
    nt = m.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    out = node(nt, "ShaderNodeOutputMaterial", (600, 0))
    return m, nt, out


def emit(nt, out, socket):
    """socket -> Emission (strength 1) -> output."""
    e = node(nt, "ShaderNodeEmission", (400, 0))
    nt.links.new(socket, e.inputs["Color"])
    nt.links.new(e.outputs["Emission"], out.inputs["Surface"])
    return e


def emit_normal(nt, out, socket):
    """A normal shown as a color: n * 0.5 + 0.5."""
    vm = node(nt, "ShaderNodeVectorMath", (200, 0), operation="MULTIPLY_ADD")
    vm.inputs[1].default_value = (0.5, 0.5, 0.5)
    vm.inputs[2].default_value = (0.5, 0.5, 0.5)
    nt.links.new(socket, vm.inputs[0])
    return emit(nt, out, vm.outputs["Vector"])


def image(name, path, colorspace="sRGB", alpha_mode="STRAIGHT"):
    im = bpy.data.images.load(path, check_existing=False)
    im.name = name
    im.colorspace_settings.name = colorspace
    im.alpha_mode = alpha_mode
    return im


def tex_node(nt, im, loc, **props):
    t = node(nt, "ShaderNodeTexImage", loc, **props)
    t.image = im
    return t


def group_interface(g, name, in_out, socket_type, default=None):
    s = g.interface.new_socket(name, in_out=in_out, socket_type=socket_type)
    if default is not None and hasattr(s, "default_value"):
        s.default_value = default
    return s


def build_groups(img_color):
    # Inner group: Invert with a factor (from its input), through a reroute
    inner = bpy.data.node_groups.new("InvertFac", "ShaderNodeTree")
    group_interface(inner, "Color", "INPUT", "NodeSocketColor", (0.5, 0.5, 0.5, 1))
    group_interface(inner, "Fac", "INPUT", "NodeSocketFloat", 1.0)
    group_interface(inner, "Color", "OUTPUT", "NodeSocketColor")
    gi = node(inner, "NodeGroupInput", (-400, 0))
    go = node(inner, "NodeGroupOutput", (300, 0))
    inv = node(inner, "ShaderNodeInvert", (0, 0))
    rr = node(inner, "NodeReroute", (-150, -50))
    inner.links.new(gi.outputs[0], inv.inputs["Color"])
    inner.links.new(gi.outputs[1], rr.inputs[0])
    inner.links.new(rr.outputs[0], inv.inputs["Fac"])
    inner.links.new(inv.outputs["Color"], go.inputs[0])

    # Outer group: an image through the UV and a Mapping scaled by a group input, mixed with a tint (unlinked on the
    # material: the group node's value) and with a second image whose Vector comes from a group input left unlinked
    # (a hidden value: the image's own UV), the inner group with a constant factor, a float output fed by a color
    # (Blender converts it at the socket)
    outer = bpy.data.node_groups.new("TintedImage", "ShaderNodeTree")
    group_interface(outer, "Tint", "INPUT", "NodeSocketColor", (1, 1, 1, 1))
    group_interface(outer, "Scale", "INPUT", "NodeSocketFloat", 1.0)
    group_interface(outer, "Vector", "INPUT", "NodeSocketVector", (0, 0, 0))
    group_interface(outer, "Color", "OUTPUT", "NodeSocketColor")
    group_interface(outer, "Gray", "OUTPUT", "NodeSocketFloat")
    gi = node(outer, "NodeGroupInput", (-800, 0))
    go = node(outer, "NodeGroupOutput", (600, 0))
    tc = node(outer, "ShaderNodeTexCoord", (-800, 300))
    mp = node(outer, "ShaderNodeMapping", (-500, 100))
    cxyz = node(outer, "ShaderNodeCombineXYZ", (-650, -100))
    outer.links.new(gi.outputs["Scale"], cxyz.inputs["X"])
    outer.links.new(gi.outputs["Scale"], cxyz.inputs["Y"])
    cxyz.inputs["Z"].default_value = 1.0
    outer.links.new(cxyz.outputs["Vector"], mp.inputs["Scale"])
    outer.links.new(tc.outputs["UV"], mp.inputs["Vector"])
    tx = tex_node(outer, img_color, (-300, 100))
    outer.links.new(mp.outputs["Vector"], tx.inputs["Vector"])
    tx2 = tex_node(outer, img_color, (-300, -200), extension="MIRROR")
    outer.links.new(gi.outputs["Vector"], tx2.inputs["Vector"])
    mix = node(outer, "ShaderNodeMix", (0, 100), data_type="RGBA", blend_type="MULTIPLY")
    mix.inputs["Factor"].default_value = 1.0
    outer.links.new(tx.outputs["Color"], mix.inputs["A"])
    outer.links.new(gi.outputs["Tint"], mix.inputs["B"])
    mix2 = node(outer, "ShaderNodeMix", (150, 100), data_type="RGBA")
    mix2.inputs["Factor"].default_value = 0.4
    outer.links.new(mix.outputs["Result"], mix2.inputs["A"])
    outer.links.new(tx2.outputs["Color"], mix2.inputs["B"])
    ig = node(outer, "ShaderNodeGroup", (300, 100))
    ig.node_tree = inner
    ig.inputs["Fac"].default_value = 0.25
    outer.links.new(mix2.outputs["Result"], ig.inputs["Color"])
    outer.links.new(ig.outputs["Color"], go.inputs["Color"])
    outer.links.new(tx.outputs["Color"], go.inputs["Gray"])
    return outer, inner


def add_plane(name, mat, col, row, rot_z=0.0):
    # a turned plane is smaller so its corners stay out of the neighbors' squares (coplanar: they would fight)
    bpy.ops.mesh.primitive_plane_add(size=0.75 if rot_z else 1.0, location=(col * 1.1, -row * 1.1, 0.0), rotation=(0, 0, rot_z))
    ob = bpy.context.active_object
    ob.name = name
    ob.data.name = name
    ob.data.materials.append(mat)
    return ob


def build_scene(tex_dir):
    reset()
    sc = bpy.context.scene
    sc.render.engine = "CYCLES"
    sc.render.resolution_x = 288
    sc.render.resolution_y = 144
    sc.render.resolution_percentage = 100
    sc.render.film_transparent = False
    sc.cycles.samples = 64
    sc.cycles.use_adaptive_sampling = False
    sc.cycles.use_denoising = False
    sc.cycles.max_bounces = 0
    sc.cycles.pixel_filter_type = "BOX"
    sc.cycles.filter_width = 1.0
    sc.cycles.seed = 1
    sc.view_settings.view_transform = "Standard"
    sc.view_settings.look = "None"
    sc.view_settings.exposure = 0.0
    sc.view_settings.gamma = 1.0
    wo = bpy.data.worlds.new("World")
    sc.world = wo
    if not wo.node_tree:
        wo.use_nodes = True
    bg = wo.node_tree.nodes.get("Background")
    bg.inputs["Color"].default_value = (0, 0, 0, 1)
    bg.inputs["Strength"].default_value = 0.0
    wo.color = (0, 0, 0)

    rel = lambda f: "//../textures/" + f
    img_color = image("color.png", os.path.join(tex_dir, "color.png"))
    img_color.filepath = rel("color.png")
    img_color_data = image("color_data.png", os.path.join(tex_dir, "color.png"), "Non-Color")
    img_color_packed = image("color_packed.png", os.path.join(tex_dir, "color.png"), alpha_mode="CHANNEL_PACKED")
    img_color_none = image("color_none.png", os.path.join(tex_dir, "color.png"), alpha_mode="NONE")
    img_color_premul = image("color_premul.png", os.path.join(tex_dir, "color.png"), alpha_mode="PREMUL")
    for im in (img_color_data, img_color_packed, img_color_none, img_color_premul):
        im.filepath = rel("color.png")
    img_normal = image("normal.png", os.path.join(tex_dir, "normal.png"), "Non-Color")
    img_normal.filepath = rel("normal.png")
    img_rough = image("rough.png", os.path.join(tex_dir, "rough.png"), "Non-Color")
    img_rough.filepath = rel("rough.png")
    img_packed = image("packed.png", os.path.join(tex_dir, "packed.png"))
    img_packed.pack()
    img_packed.filepath = "//packed_in_file.png"  # what the file says; the bytes are inside
    img_found = image("found.png", os.path.join(tex_dir, "found.png"))
    img_found.filepath = "//no_such_folder/found.png"  # missing there: found by name in ../textures
    outer, inner = build_groups(img_color)

    planes = []
    uv_turned = set()  # planes whose UVs are turned 90 degrees

    def P(name, rot_z=0.0):
        m, nt, out = material(name)
        planes.append((name, m, rot_z))
        return m, nt, out

    # Row 0 ---------------------------------------------------------------------------------------------------------
    m, nt, out = P("ImageRelative")
    emit(nt, out, tex_node(nt, img_color, (0, 0)).outputs["Color"])

    m, nt, out = P("ImagePacked")
    emit(nt, out, tex_node(nt, img_packed, (0, 0)).outputs["Color"])

    m, nt, out = P("ImageAlphaMapping")
    tc = node(nt, "ShaderNodeTexCoord", (-600, 0))
    mp = node(nt, "ShaderNodeMapping", (-400, 0))
    mp.inputs["Location"].default_value = (0.2, -0.1, 0.0)
    mp.inputs["Rotation"].default_value = (0.0, 0.0, math.radians(30))
    mp.inputs["Scale"].default_value = (1.5, 1.5, 1.0)
    nt.links.new(tc.outputs["UV"], mp.inputs["Vector"])
    tx = tex_node(nt, img_color, (-150, 0), extension="EXTEND", interpolation="Closest")
    nt.links.new(mp.outputs["Vector"], tx.inputs["Vector"])
    cc = node(nt, "ShaderNodeCombineColor", (150, -100))
    nt.links.new(tx.outputs["Alpha"], cc.inputs["Red"])
    sp = node(nt, "ShaderNodeSeparateColor", (0, 100))
    nt.links.new(tx.outputs["Color"], sp.inputs["Color"])
    nt.links.new(sp.outputs["Blue"], cc.inputs["Green"])
    nt.links.new(sp.outputs["Red"], cc.inputs["Blue"])
    emit(nt, out, cc.outputs["Color"])

    m, nt, out = P("Groups")
    g = node(nt, "ShaderNodeGroup", (0, 0))
    g.node_tree = outer
    g.inputs["Tint"].default_value = (1.0, 0.6, 0.3, 1.0)
    val = node(nt, "ShaderNodeValue", (-300, 0))
    val.outputs[0].default_value = 1.5
    nt.links.new(val.outputs[0], g.inputs["Scale"])
    mix = node(nt, "ShaderNodeMix", (200, 0), data_type="RGBA")
    mix.inputs["Factor"].default_value = 0.3
    nt.links.new(g.outputs["Color"], mix.inputs["A"])
    nt.links.new(g.outputs["Gray"], mix.inputs["B"])  # a float: gray
    emit(nt, out, mix.outputs["Result"])

    m, nt, out = P("MutedAndReroute")
    tx = tex_node(nt, img_color, (-400, 0))
    inv = node(nt, "ShaderNodeInvert", (-200, 0))
    inv.mute = True
    nt.links.new(tx.outputs["Color"], inv.inputs["Color"])
    rr = node(nt, "NodeReroute", (0, 0))
    nt.links.new(inv.outputs["Color"], rr.inputs[0])
    hsv = node(nt, "ShaderNodeHueSaturation", (100, 0))
    hsv.inputs["Hue"].default_value = 0.7
    nt.links.new(rr.outputs[0], hsv.inputs["Color"])
    emit(nt, out, hsv.outputs["Color"])

    m, nt, out = P("ImageFoundByName")
    emit(nt, out, tex_node(nt, img_found, (0, 0)).outputs["Color"])

    # Alpha: Cycles keeps the file's color in data images, Channel Packed and Premultiplied ones (associated only in
    # Straight color images), gives alpha 1 with None and divides Premultiplied color by alpha when Alpha is used
    m, nt, out = P("ImageNonColorAlpha")
    emit(nt, out, tex_node(nt, img_color_data, (0, 0)).outputs["Color"])

    m, nt, out = P("ImageAlphaModes")
    tp = tex_node(nt, img_color_packed, (-400, 200))
    tn = tex_node(nt, img_color_none, (-400, 0))
    tm = tex_node(nt, img_color_premul, (-400, -200))
    sp_p = node(nt, "ShaderNodeSeparateColor", (-150, 200))
    sp_n = node(nt, "ShaderNodeSeparateColor", (-150, 0))
    sp_m = node(nt, "ShaderNodeSeparateColor", (-150, -200))
    nt.links.new(tp.outputs["Color"], sp_p.inputs["Color"])
    nt.links.new(tn.outputs["Color"], sp_n.inputs["Color"])
    nt.links.new(tm.outputs["Color"], sp_m.inputs["Color"])
    mul = node(nt, "ShaderNodeMath", (0, 0), operation="MULTIPLY")
    nt.links.new(sp_n.outputs["Green"], mul.inputs[0])
    nt.links.new(tn.outputs["Alpha"], mul.inputs[1])
    mul2 = node(nt, "ShaderNodeMath", (0, -200), operation="MULTIPLY")  # Alpha used: the color is divided by it
    nt.links.new(sp_m.outputs["Blue"], mul2.inputs[0])
    nt.links.new(tm.outputs["Alpha"], mul2.inputs[1])
    cc = node(nt, "ShaderNodeCombineColor", (150, 0))
    nt.links.new(sp_p.outputs["Red"], cc.inputs["Red"])
    nt.links.new(mul.outputs["Value"], cc.inputs["Green"])
    nt.links.new(mul2.outputs["Value"], cc.inputs["Blue"])
    emit(nt, out, cc.outputs["Color"])

    # Row 1: normals ----------------------------------------------------------------------------------------------------
    # The spaces differ only when the UVs, the object and the world are not aligned: the object-space plane has its
    # UVs turned (uv_turn), the world-space one is turned in the world
    for space, rot, uv_turn in (("TANGENT", 0.0, False), ("TANGENT", math.radians(35), True), ("OBJECT", math.radians(35), True),
                                ("WORLD", math.radians(35), False)):
        name = "NormalMap%s%s" % (space.capitalize(), "Rot" if rot else "")
        m, nt, out = P(name, rot)
        if uv_turn:
            uv_turned.add(name)
        tx = tex_node(nt, img_normal, (-400, 0))
        nm = node(nt, "ShaderNodeNormalMap", (-150, 0), space=space)
        nm.inputs["Strength"].default_value = 0.8 if space == "TANGENT" else 1.0
        nt.links.new(tx.outputs["Color"], nm.inputs["Color"])
        emit_normal(nt, out, nm.outputs["Normal"])
    if hasattr(bpy.types.ShaderNodeNormalMap.bl_rna.properties, "get") and \
            bpy.types.ShaderNodeNormalMap.bl_rna.properties.get("convention"):  # Blender 5.1+
        m, nt, out = P("NormalMapDirectX")
        tx = tex_node(nt, img_normal, (-400, 0))
        nm = node(nt, "ShaderNodeNormalMap", (-150, 0), convention="DIRECTX")
        nt.links.new(tx.outputs["Color"], nm.inputs["Color"])
        emit_normal(nt, out, nm.outputs["Normal"])

    m, nt, out = P("DisplacementBump")
    tc = node(nt, "ShaderNodeTexCoord", (-800, -300))
    wv = node(nt, "ShaderNodeTexWave", (-600, -300), wave_type="BANDS", bands_direction="X")
    wv.inputs["Scale"].default_value = 1.0
    nt.links.new(tc.outputs["Object"], wv.inputs["Vector"])
    dp = node(nt, "ShaderNodeDisplacement", (-300, -300))
    dp.inputs["Scale"].default_value = 0.08
    nt.links.new(wv.outputs["Fac"], dp.inputs["Height"])
    nt.links.new(dp.outputs["Displacement"], out.inputs["Displacement"])
    geo = node(nt, "ShaderNodeNewGeometry", (-200, 0))
    emit_normal(nt, out, geo.outputs["Normal"])

    m, nt, out = P("NormalDot")
    nn = node(nt, "ShaderNodeNormal", (-300, 0))
    nn.outputs["Normal"].default_value = (0.3, 0.0, 0.954)
    geo = node(nt, "ShaderNodeNewGeometry", (-500, 0))
    nt.links.new(geo.outputs["Normal"], nn.inputs["Normal"])
    vr = node(nt, "ShaderNodeVectorRotate", (-300, -200), rotation_type="AXIS_ANGLE")
    vr.inputs["Angle"].default_value = math.radians(40)
    vr.inputs["Axis"].default_value = (0.2, 0.3, 1.0)
    vr.inputs["Center"].default_value = (0.5, 0.5, 0.0)
    uvm = node(nt, "ShaderNodeUVMap", (-500, -200))
    nt.links.new(uvm.outputs["UV"], vr.inputs["Vector"])
    cc = node(nt, "ShaderNodeCombineXYZ", (0, 0))
    nt.links.new(nn.outputs["Dot"], cc.inputs["X"])
    sx = node(nt, "ShaderNodeSeparateXYZ", (-100, -200))
    nt.links.new(vr.outputs["Vector"], sx.inputs["Vector"])
    nt.links.new(sx.outputs["X"], cc.inputs["Y"])
    nt.links.new(sx.outputs["Y"], cc.inputs["Z"])
    emit(nt, out, cc.outputs["Vector"])

    # Row 2: converters, attributes -------------------------------------------------------------------------------------
    m, nt, out = P("Curves")
    tc = node(nt, "ShaderNodeTexCoord", (-600, 0))
    cv = node(nt, "ShaderNodeRGBCurve", (-300, 0))
    c = cv.mapping
    c.curves[3].points.new(0.3, 0.6)          # combined
    c.curves[0].points.new(0.5, 0.2)          # red
    c.curves[1].points[1].location = (1.0, 0.5)
    p = c.curves[2].points.new(0.6, 0.9)
    p.handle_type = "VECTOR"
    c.update()
    nt.links.new(tc.outputs["UV"], cv.inputs["Color"])
    vc = node(nt, "ShaderNodeVectorCurve", (-300, -300))
    vc.mapping.curves[0].points.new(0.0, 0.5)
    vc.mapping.extend = "EXTRAPOLATED"
    vc.mapping.update()
    nt.links.new(tc.outputs["UV"], vc.inputs["Vector"])
    mix = node(nt, "ShaderNodeMix", (0, 0), data_type="RGBA")
    mix.inputs["Factor"].default_value = 0.5
    nt.links.new(cv.outputs["Color"], mix.inputs["A"])
    nt.links.new(vc.outputs["Vector"], mix.inputs["B"])
    emit(nt, out, mix.outputs["Result"])

    m, nt, out = P("Attributes")
    at = node(nt, "ShaderNodeAttribute", (-400, 100), attribute_name="UVMap")
    ca = node(nt, "ShaderNodeVertexColor", (-400, -100))
    ao = node(nt, "ShaderNodeAmbientOcclusion", (-400, -300))
    ao.inputs["Color"].default_value = (0.2, 0.7, 0.4, 1.0)
    add = node(nt, "ShaderNodeMix", (-100, 0), data_type="RGBA", blend_type="ADD")
    add.inputs["Factor"].default_value = 1.0
    nt.links.new(at.outputs["Vector"], add.inputs["A"])
    nt.links.new(ca.outputs["Color"], add.inputs["B"])
    mul = node(nt, "ShaderNodeMix", (100, 0), data_type="RGBA", blend_type="MULTIPLY")
    mul.inputs["Factor"].default_value = 1.0
    nt.links.new(add.outputs["Result"], mul.inputs["A"])
    nt.links.new(ao.outputs["Color"], mul.inputs["B"])
    emit(nt, out, mul.outputs["Result"])

    m, nt, out = P("FloatCurveAndRamp")
    tc = node(nt, "ShaderNodeTexCoord", (-700, 0))
    sx = node(nt, "ShaderNodeSeparateXYZ", (-500, 0))
    nt.links.new(tc.outputs["UV"], sx.inputs["Vector"])
    ramp = node(nt, "ShaderNodeValToRGB", (-300, 0))
    ramp.color_ramp.elements[0].color = (0.1, 0.2, 0.9, 1)
    ramp.color_ramp.elements[1].color = (1.0, 0.8, 0.1, 1)
    ramp.color_ramp.interpolation = "CARDINAL"
    ramp.color_ramp.elements.new(0.3).color = (0.9, 0.1, 0.2, 1)
    ramp.color_ramp.elements.new(0.7).color = (0.2, 0.9, 0.3, 1)
    nt.links.new(sx.outputs["X"], ramp.inputs["Fac"])
    last = ramp.outputs["Color"]
    try:
        fc = node(nt, "ShaderNodeFloatCurve", (-300, -250))
        fc.mapping.curves[0].points.new(0.5, 0.9)
        fc.mapping.update()
        nt.links.new(sx.outputs["Y"], fc.inputs["Value"])
        mix = node(nt, "ShaderNodeMix", (0, 0), data_type="RGBA", blend_type="MULTIPLY")
        mix.inputs["Factor"].default_value = 1.0
        nt.links.new(ramp.outputs["Color"], mix.inputs["A"])
        nt.links.new(fc.outputs["Value"], mix.inputs["B"])
        last = mix.outputs["Result"]
    except RuntimeError:
        pass  # no Float Curve in this version's shader nodes
    bs = node(nt, "ShaderNodeValToRGB", (-300, -500))  # B-Spline on V, multiplied in
    bs.color_ramp.interpolation = "B_SPLINE"
    bs.color_ramp.elements[0].color = (0.3, 0.3, 0.3, 1)
    bs.color_ramp.elements.new(0.5).color = (1.0, 0.6, 1.0, 1)
    nt.links.new(sx.outputs["Y"], bs.inputs["Fac"])
    mul = node(nt, "ShaderNodeMix", (150, 0), data_type="RGBA", blend_type="MULTIPLY")
    mul.inputs["Factor"].default_value = 1.0
    nt.links.new(last, mul.inputs["A"])
    nt.links.new(bs.outputs["Color"], mul.inputs["B"])
    emit(nt, out, mul.outputs["Result"])

    m, nt, out = P("BumpVector")
    tc = node(nt, "ShaderNodeTexCoord", (-700, 0))
    sx = node(nt, "ShaderNodeSeparateXYZ", (-500, 0))
    nt.links.new(tc.outputs["UV"], sx.inputs["Vector"])
    mth = node(nt, "ShaderNodeMath", (-300, 0), operation="SINE")
    mth2 = node(nt, "ShaderNodeMath", (-450, -150), operation="MULTIPLY")
    mth2.inputs[1].default_value = 6.0
    nt.links.new(sx.outputs["X"], mth2.inputs[0])
    nt.links.new(mth2.outputs[0], mth.inputs[0])
    bp = node(nt, "ShaderNodeBump", (-100, 0))
    bp.inputs["Distance"].default_value = 0.05
    nt.links.new(mth.outputs[0], bp.inputs["Height"])
    bv = node(nt, "ShaderNodeBevel", (50, 100))
    nt.links.new(bp.outputs["Normal"], bv.inputs["Normal"])
    emit_normal(nt, out, bv.outputs["Normal"])

    # Last: a lit Principled BSDF with textures, a normal map and displacement nodes (ambientCG / Poly Haven style)
    m, nt, out = P("PrincipledPBR")
    tc = node(nt, "ShaderNodeTexCoord", (-1000, 0))
    mp = node(nt, "ShaderNodeMapping", (-800, 0))
    nt.links.new(tc.outputs["UV"], mp.inputs["Vector"])
    base = tex_node(nt, img_color, (-500, 300))
    rough = tex_node(nt, img_rough, (-500, 0))
    nrm = tex_node(nt, img_normal, (-500, -300))
    for t in (base, rough, nrm):
        nt.links.new(mp.outputs["Vector"], t.inputs["Vector"])
    nm = node(nt, "ShaderNodeNormalMap", (-200, -300))
    nt.links.new(nrm.outputs["Color"], nm.inputs["Color"])
    sp = node(nt, "ShaderNodeSeparateColor", (-250, 0))
    nt.links.new(rough.outputs["Color"], sp.inputs["Color"])
    bsdf = node(nt, "ShaderNodeBsdfPrincipled", (100, 0))
    nt.links.new(base.outputs["Color"], bsdf.inputs["Base Color"])
    nt.links.new(sp.outputs["Red"], bsdf.inputs["Roughness"])
    nt.links.new(sp.outputs["Blue"], bsdf.inputs["Metallic"])
    nt.links.new(nm.outputs["Normal"], bsdf.inputs["Normal"])
    nt.links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])

    for i, (name, mat, rot) in enumerate(planes):
        ob = add_plane(name, mat, i % 6, i // 6, rot)
        if name in uv_turned:
            for d in ob.data.uv_layers.active.data:
                u, v = d.uv
                d.uv = (1.0 - v, u)

    # Camera above the grid, a sun for the lit plane
    cols, rows = 6, (len(planes) + 5) // 6
    sc.render.resolution_y = 48 * rows  # 288 px for 6 columns: 48 px per row
    cx, cy = (cols - 1) * 1.1 * 0.5, -(rows - 1) * 1.1 * 0.5
    bpy.ops.object.camera_add(location=(cx, cy, 10.0), rotation=(0, 0, 0))
    cam = bpy.context.active_object
    cam.data.lens = 50.0
    cam.data.sensor_fit = "AUTO"
    sc.camera = cam
    bpy.ops.object.light_add(type="SUN", location=(0, 0, 5), rotation=(math.radians(35), math.radians(20), 0))
    sun = bpy.context.active_object
    sun.data.energy = 3.0
    sun.data.angle = 0.0
    return planes


# ---------------------------------------------------------------------------
# Reference
# ---------------------------------------------------------------------------

def socket_value(s):
    if not hasattr(s, "default_value"):
        return None
    v = s.default_value
    if isinstance(v, str):
        return None
    try:
        return [r4(x) for x in v]
    except TypeError:
        return r4(v) if isinstance(v, (int, float)) else None


def dump_tree(nt):
    nodes = []
    for n in nt.nodes:
        d = {"name": n.name, "idname": n.bl_idname, "mute": n.mute}
        if n.bl_idname == "ShaderNodeGroup":
            d["group"] = n.node_tree.name if n.node_tree else None
        if n.bl_idname == "ShaderNodeTexImage" and n.image:
            d["image"] = n.image.name
        if n.bl_idname == "ShaderNodeOutputMaterial":
            d["active"] = n.is_active_output
        nodes.append(d)
    links = [{"from": l.from_node.name, "from_socket": l.from_socket.identifier, "to": l.to_node.name,
              "to_socket": l.to_socket.identifier} for l in nt.links if l.is_valid and not l.is_muted]
    return {"nodes": nodes, "links": links}


SKIP = ("NodeReroute", "NodeFrame", "NodeGroupInput", "NodeGroupOutput", "ShaderNodeGroup")


def flat_count(nt, top=True):
    """Nodes the importer makes of a tree: groups expanded, reroutes / frames / group sockets / muted nodes left out,
    one Material Output (the active one)."""
    n = 0
    for nd in nt.nodes:
        if nd.bl_idname == "ShaderNodeGroup" and nd.node_tree and not nd.mute:
            n += flat_count(nd.node_tree, False)
        elif nd.bl_idname in SKIP or nd.mute:
            continue
        elif nd.bl_idname == "ShaderNodeOutputMaterial":
            n += 1 if top and nd.is_active_output else 0
        else:
            n += 1
    return n


def dump(path, render):
    j = {"version": V[0] * 100 + V[1], "materials": [], "groups": {}, "images": {}}
    for name in [p.name for p in bpy.data.objects if p.type == "MESH"]:
        m = bpy.data.objects[name].active_material
        d = {"name": m.name, "object": name, "tree": dump_tree(m.node_tree), "flat_nodes": flat_count(m.node_tree)}
        j["materials"].append(d)
    for g in bpy.data.node_groups:
        j["groups"][g.name] = dump_tree(g)
    for im in bpy.data.images:
        if im.source != "FILE":
            continue
        j["images"][im.name] = {"filepath": im.filepath, "packed": im.packed_file is not None,
                                "colorspace": im.colorspace_settings.name}
    if render:
        sc = bpy.context.scene
        exr = os.path.join(os.path.dirname(path), "_render.exr")
        sc.render.image_settings.file_format = "OPEN_EXR"
        sc.render.image_settings.color_depth = "32"
        sc.render.filepath = exr
        bpy.ops.render.render(write_still=True)
        im = bpy.data.images.load(exr)
        w, h = im.size
        px = list(im.pixels)
        # Per plane: its pixel rectangle (top-left origin) shrunk by MARGIN, cut in BLOCKS x BLOCKS blocks, the mean
        # linear RGB of each (rows from the top)
        from bpy_extras.object_utils import world_to_camera_view
        from mathutils import Vector
        for d in j["materials"]:
            ob = bpy.data.objects[d["object"]]
            xs, ys = [], []
            for vert in ob.data.vertices:
                p = world_to_camera_view(sc, sc.camera, ob.matrix_world @ vert.co)
                xs.append(p.x * w)
                ys.append((1.0 - p.y) * h)
            if ob.rotation_euler.z != 0.0:  # rotated: the square inside the rotated one
                cxm, cym = sum(xs) / 4, sum(ys) / 4
                half = (max(xs) - min(xs)) * 0.5 / (abs(math.cos(ob.rotation_euler.z)) + abs(math.sin(ob.rotation_euler.z)))
                xs, ys = [cxm - half, cxm + half], [cym - half, cym + half]
            x0, x1 = int(math.ceil(min(xs))) + MARGIN, int(math.floor(max(xs))) - MARGIN
            y0, y1 = int(math.ceil(min(ys))) + MARGIN, int(math.floor(max(ys))) - MARGIN
            blocks = []
            for by in range(BLOCKS):
                for bx in range(BLOCKS):
                    bx0, bx1 = x0 + (x1 - x0) * bx // BLOCKS, x0 + (x1 - x0) * (bx + 1) // BLOCKS
                    by0, by1 = y0 + (y1 - y0) * by // BLOCKS, y0 + (y1 - y0) * (by + 1) // BLOCKS
                    s = [0.0, 0.0, 0.0]
                    for y in range(by0, by1):
                        for x in range(bx0, bx1):
                            k = ((h - 1 - y) * w + x) * 4
                            for c in range(3):
                                s[c] += px[k + c]
                    n = max(1, (bx1 - bx0) * (by1 - by0))
                    blocks.append([r4(v / n) for v in s])
            d["render"] = {"rect": [x0, y0, x1, y1], "blocks": blocks}
        j["render"] = {"width": w, "height": h, "samples": sc.cycles.samples, "blocks": BLOCKS}
        bpy.data.images.remove(im)
        os.remove(exr)
    with open(path, "w") as f:
        json.dump(j, f, indent=1)


def main():
    root, render = args()
    tex_dir = make_textures(root)
    out = os.path.join(root, "v%d%02d" % (V[0], V[1]))
    os.makedirs(out, exist_ok=True)
    build_scene(tex_dir)
    blend = os.path.join(out, "materials.blend")
    bpy.context.preferences.filepaths.save_version = 0  # no .blend1
    bpy.ops.wm.save_as_mainfile(filepath=blend, compress=True, relative_remap=False)
    dump(os.path.join(out, "materials.json"), render)


if __name__ == "__main__":
    main()

# Reference for `tlender_tests world` (tests/test_world.c): worlds made of nodes rendered by Cycles. Writes
# tests/data/world/env.hdr (a synthetic HDRI: hue by azimuth, brightness by elevation, a small bright "sun" and a dim
# band, saved by Blender as Radiance RLE) and, per case, the mean RGB of each BLOCK x BLOCK pixel block:
#   view_*: the Environment Texture seen straight by a 40 degree camera in several directions (the projection);
#   mirror_*: the same with the Mirror Ball projection;
#   lit_*: a diffuse plane (albedo 0.8) lit only by the world, seen by an orthographic camera (importance sampling);
#   proc_*: a procedural world (Gradient on Generated -> Mapping, Mix by Light Path's Is Camera Ray), seen and lighting.
# Usage:
#   blender -b --factory-startup --python tools/cycles_world.py -- tests/data/world [samples]
import math, os, sys, tempfile, bpy

args = sys.argv[sys.argv.index("--") + 1:]
out_dir = args[0]
samples = int(args[1]) if len(args) > 1 else 512
os.makedirs(out_dir, exist_ok=True)
W = H = 32
BLOCK = 4

# --- The HDRI ---------------------------------------------------------------------------------------------------
EW, EH = 256, 128
img = bpy.data.images.new("env", EW, EH, float_buffer=True)
px = [0.0] * (EW * EH * 4)
for y in range(EH):
    v = (y + 0.5) / EH  # row 0 at the bottom (Blender's)
    for x in range(EW):
        u = (x + 0.5) / EW
        r = 0.5 + 0.5 * math.cos(2 * math.pi * u)
        g = 0.5 + 0.5 * math.cos(2 * math.pi * (u - 1.0 / 3.0))
        b = 0.5 + 0.5 * math.cos(2 * math.pi * (u - 2.0 / 3.0))
        k = 0.2 + 1.3 * v * v
        c = [r * k, g * k, b * k]
        if 0.70 < v < 0.74:  # a dim band
            c = [c[0] * 0.3, c[1] * 0.3, c[2] * 0.3]
        if abs(u - 0.3) < 0.012 and abs(v - 0.8) < 0.024:  # the sun
            c = [60.0, 55.0, 40.0]
        i = (y * EW + x) * 4
        px[i:i + 4] = [c[0], c[1], c[2], 1.0]
env_path = os.path.abspath(os.path.join(out_dir, "env.hdr"))


def rgbe(r, g, b):
    m = max(r, g, b)
    if m < 1e-32:
        return (0, 0, 0, 0)
    f, e = math.frexp(m)
    s = f * 256.0 / m
    return (int(r * s), int(g * s), int(b * s), e + 128)


def rle(chan):  # Radiance's run-length channel encoding
    out, i, n = bytearray(), 0, len(chan)
    while i < n:
        j = i
        while j < n and j - i < 127 and chan[j] == chan[i]:
            j += 1
        if j - i >= 3:
            out += bytes((128 + j - i, chan[i]))
            i = j
            continue
        j = i
        while j < n and j - i < 128 and not (j + 2 < n and chan[j] == chan[j + 1] == chan[j + 2]):
            j += 1
        out += bytes((j - i,)) + bytes(chan[i:j])
        i = j
    return out


# Saved by this script (Radiance, run-length scanlines, top row first): the exact values (Blender's own HDR save puts
# a display transform on them)
with open(env_path, "wb") as f:
    f.write(b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y %d +X %d\n" % (EH, EW))
    for y in range(EH - 1, -1, -1):
        row = [rgbe(*px[(y * EW + x) * 4:(y * EW + x) * 4 + 3]) for x in range(EW)]
        f.write(bytes((2, 2, EW >> 8, EW & 255)))
        for c in range(4):
            f.write(rle([p[c] for p in row]))
env = bpy.data.images.load(env_path, check_existing=False)

# --- Scene --------------------------------------------------------------------------------------------------------
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
scene = bpy.context.scene
scene.render.engine = "CYCLES"
scene.cycles.device = "CPU"
scene.cycles.samples = samples
scene.cycles.use_adaptive_sampling = False
scene.cycles.use_denoising = False
scene.cycles.pixel_filter_type = "BOX"
scene.cycles.filter_width = 1.0
scene.cycles.max_bounces = 4
scene.cycles.sample_clamp_indirect = 0.0
scene.render.resolution_x = W
scene.render.resolution_y = H
scene.render.resolution_percentage = 100
scene.view_settings.view_transform = "Standard"
scene.view_settings.look = "None"
scene.render.image_settings.file_format = "OPEN_EXR"
scene.render.image_settings.color_depth = "32"

world = bpy.data.worlds.new("World")
world.use_nodes = True
scene.world = world

cam_data = bpy.data.cameras.new("Cam")
cam = bpy.data.objects.new("Cam", cam_data)
scene.collection.objects.link(cam)
scene.camera = cam

bpy.ops.mesh.primitive_plane_add(size=2.0, location=(0, 0, 0))
plane = bpy.context.active_object
pm = bpy.data.materials.new("Diffuse")
pm.use_nodes = True
bsdf = pm.node_tree.nodes["Principled BSDF"]
bsdf.inputs["Base Color"].default_value = (0.8, 0.8, 0.8, 1.0)
bsdf.inputs["Roughness"].default_value = 1.0
bsdf.inputs["Specular IOR Level"].default_value = 0.0
plane.data.materials.append(pm)


def world_env(projection):
    nt = world.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    tex = nt.nodes.new("ShaderNodeTexEnvironment")
    tex.image = env
    tex.projection = projection
    bg = nt.nodes.new("ShaderNodeBackground")
    out = nt.nodes.new("ShaderNodeOutputWorld")
    nt.links.new(tex.outputs["Color"], bg.inputs["Color"])
    nt.links.new(bg.outputs[0], out.inputs["Surface"])


def world_procedural():
    nt = world.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    coord = nt.nodes.new("ShaderNodeTexCoord")
    mapping = nt.nodes.new("ShaderNodeMapping")
    mapping.inputs["Rotation"].default_value = (0.0, -math.pi / 2, 0.0)  # the gradient along +Z
    grad = nt.nodes.new("ShaderNodeTexGradient")
    ramp = nt.nodes.new("ShaderNodeValToRGB")
    ramp.color_ramp.elements[0].color = (0.05, 0.1, 0.3, 1.0)
    ramp.color_ramp.elements[1].color = (2.0, 1.6, 1.0, 1.0)
    path = nt.nodes.new("ShaderNodeLightPath")
    mix = nt.nodes.new("ShaderNodeMix")
    mix.data_type = "RGBA"
    mix.inputs["B"].default_value = (0.9, 0.1, 0.1, 1.0)
    bg = nt.nodes.new("ShaderNodeBackground")
    bg.inputs["Strength"].default_value = 1.5
    out = nt.nodes.new("ShaderNodeOutputWorld")
    nt.links.new(coord.outputs["Generated"], mapping.inputs["Vector"])
    nt.links.new(mapping.outputs["Vector"], grad.inputs["Vector"])
    nt.links.new(grad.outputs["Fac"], ramp.inputs["Fac"])
    nt.links.new(ramp.outputs["Color"], mix.inputs["A"])
    nt.links.new(path.outputs["Is Camera Ray"], mix.inputs["Factor"])
    nt.links.new(mix.outputs["Result"], bg.inputs["Color"])
    nt.links.new(bg.outputs[0], out.inputs["Surface"])


def look(direction, up=(0, 0, 1)):
    d = direction
    cam_data.type = "PERSP"
    cam_data.lens = 50.0
    cam_data.sensor_fit = "AUTO"
    cam_data.sensor_width = 36.0
    cam.location = (0.0, 0.0, 0.0)
    m = cam.rotation_euler.to_matrix()
    import mathutils
    q = mathutils.Vector(d).to_track_quat("-Z", "Y")
    cam.rotation_mode = "QUATERNION"
    cam.rotation_quaternion = q


def ortho_down(normal):
    cam_data.type = "ORTHO"
    cam_data.ortho_scale = 1.0
    import mathutils
    n = mathutils.Vector(normal)
    cam.location = n * 3.0
    cam.rotation_mode = "QUATERNION"
    cam.rotation_quaternion = (-n).to_track_quat("-Z", "Y")
    plane.rotation_mode = "QUATERNION"
    plane.rotation_quaternion = mathutils.Vector((0, 0, 1)).rotation_difference(n)


def render(name, lines, cases):
    bpy.context.view_layer.update()
    m = cam.matrix_world
    pos, right, up, fwd = m.translation, m.col[0].xyz.normalized(), m.col[1].xyz.normalized(), -m.col[2].xyz.normalized()
    ortho = cam_data.type == "ORTHO"
    half = cam_data.ortho_scale * 0.5 if ortho else 0.5 * cam_data.sensor_width / cam_data.lens
    tmp = os.path.join(tempfile.gettempdir(), "tlender_cycles_world_%s.exr" % name)
    scene.render.filepath = tmp
    bpy.ops.render.render(write_still=True)
    im = bpy.data.images.load(tmp, check_existing=False)
    p = list(im.pixels)
    blocks = []
    for by in range(H // BLOCK):
        for bx in range(W // BLOCK):
            s = [0.0, 0.0, 0.0]
            for y in range(by * BLOCK, by * BLOCK + BLOCK):
                for x in range(bx * BLOCK, bx * BLOCK + BLOCK):
                    i = ((H - 1 - y) * W + x) * 4  # top row first
                    for c in range(3):
                        s[c] += p[i + c]
            blocks.append(" ".join("%.6f" % (v / (BLOCK * BLOCK)) for v in s))
    bpy.data.images.remove(im)
    os.remove(tmp)
    cases.append(name)
    lines.append("case %s" % name)
    lines.append("cam " + " ".join("%.7f" % v for v in (*pos, *fwd, *up, *right)) + " %d %.7f" % (ortho, half))
    lines.extend(blocks)


VIEWS = [("px", (1, 0, 0)), ("nx", (-1, 0, 0)), ("py", (0, 1, 0)), ("ny", (0, -1, 0)), ("up", (0.2, 0.1, 1)),
         ("down", (0.1, 0.2, -1)), ("sun", (math.cos(2 * math.pi * 0.2) * math.cos(0.3 * math.pi), -math.sin(2 * math.pi * 0.2) * math.cos(0.3 * math.pi), math.sin(0.3 * math.pi)))]

lines, cases = [], []
plane.hide_render = True
world_env("EQUIRECTANGULAR")
for name, d in VIEWS:
    look(d)
    render("view_" + name, lines, cases)
world_env("MIRROR_BALL")
for name, d in VIEWS[:3]:
    look(d)
    render("mirror_" + name, lines, cases)
plane.hide_render = False
world_env("EQUIRECTANGULAR")
for name, n in [("up", (0, 0, 1)), ("px", (1, 0, 0)), ("ny", (0, -1, 0))]:
    ortho_down(n)
    render("lit_" + name, lines, cases)
world_procedural()
ortho_down((0, 0, 1))
render("proc_lit", lines, cases)
plane.hide_render = True
look((0.3, 0.2, 0.5))
render("proc_view", lines, cases)

with open(os.path.join(out_dir, "cycles_world.txt"), "w") as f:
    f.write("%d %d %d %d %d\n" % (len(cases), W, H, BLOCK, samples))
    f.write("\n".join(lines) + "\n")
print("wrote", len(cases), "cases")

# The procedural world in a .blend (tests/test_world.c imports it): saved by this Blender, named after its version
v = bpy.app.version
bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(os.path.join(out_dir, "world_v%d%02d.blend" % (v[0], v[1]))),
                            compress=False)

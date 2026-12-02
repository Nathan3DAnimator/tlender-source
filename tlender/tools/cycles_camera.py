# Reference for `tlender_tests camera` (tests/test_camera.c): the camera in Cycles 5.1 (lens, sensor fit, shift,
# orthographic scale, clipping, the panoramas, depth of field) and the sharpness of the render (the pixel filters, a
# textured plane through the denoiser).
#   blender -b --factory-startup --python tools/cycles_camera.py -- tests/data/camera [samples] [png folder]
# Writes <folder>/cycles_camera.json (the settings of every configuration and the image's luminance, rows from the top)
# and <folder>/checker.png (the image texture of the "tex" group).
#
# Scenes (all through a camera at the origin looking along +Y, a black world unless said):
#   edge: an emissive white half plane at y = 5 whose edge passes through the image's center tilted 5 degrees
#         (orthographic camera, scale 2): the slanted edge of the sharpness measure.
#   tex:  a diffuse plane with checker.png (Closest) lit by a sun, through the denoiser.
#   cam:  a room of six emissive checker walls (+-15 m) and three emissive checker cards at 2, 5 and 12 m.
import json, math, os, sys, tempfile, bpy

args = sys.argv[sys.argv.index("--") + 1:]
out_dir = args[0]
samples = int(args[1]) if len(args) > 1 else 512
png_dir = args[2] if len(args) > 2 else ""
W, H = 96, 64
os.makedirs(out_dir, exist_ok=True)

scene = bpy.context.scene


def clear():
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    for m in list(bpy.data.meshes):
        bpy.data.meshes.remove(m)
    for m in list(bpy.data.materials):
        bpy.data.materials.remove(m)


def emissive_checker(name, c1, c2, scale):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    em = nt.nodes.new("ShaderNodeEmission")
    em.inputs["Strength"].default_value = 1.0
    ck = nt.nodes.new("ShaderNodeTexChecker")
    ck.inputs["Color1"].default_value = (*c1, 1.0)
    ck.inputs["Color2"].default_value = (*c2, 1.0)
    ck.inputs["Scale"].default_value = scale
    nt.links.new(ck.outputs["Color"], em.inputs["Color"])
    nt.links.new(em.outputs[0], out.inputs["Surface"])
    return m


def quad(name, verts, mat):
    me = bpy.data.meshes.new(name)
    me.from_pydata(verts, [], [(0, 1, 2, 3)])
    me.uv_layers.new(name="UVMap")
    uv = me.uv_layers[0].data
    for i, c in enumerate([(0, 0), (1, 0), (1, 1), (0, 1)]):
        uv[i].uv = c
    me.materials.append(mat)
    ob = bpy.data.objects.new(name, me)
    scene.collection.objects.link(ob)
    return ob


def card(name, cx, y, cz, half, mat):
    # facing -Y (toward the camera), counter-clockwise seen from it
    return quad(name, [(cx - half, y, cz - half), (cx + half, y, cz - half), (cx + half, y, cz + half), (cx - half, y, cz + half)], mat)


def world_black():
    world = bpy.data.worlds.new("World")
    world.use_nodes = True
    world.node_tree.nodes["Background"].inputs["Color"].default_value = (0, 0, 0, 1)
    scene.world = world


def make_camera():
    cd = bpy.data.cameras.new("Cam")
    co = bpy.data.objects.new("Cam", cd)
    co.location = (0, 0, 0)
    co.rotation_euler = (math.radians(90), 0, 0)
    scene.collection.objects.link(co)
    scene.camera = co
    return co, cd


def setup_render(filt="BLACKMAN_HARRIS", width=1.5, denoise=False, spp=None):
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = spp if spp else samples
    scene.cycles.use_adaptive_sampling = False
    scene.cycles.use_denoising = denoise
    scene.cycles.denoiser = "OPENIMAGEDENOISE"
    scene.cycles.seed = 0
    scene.cycles.pixel_filter_type = filt
    scene.cycles.filter_width = width
    scene.render.resolution_x = W
    scene.render.resolution_y = H
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "OPEN_EXR"
    scene.render.image_settings.color_depth = "32"
    scene.view_settings.view_transform = "Standard"
    scene.view_settings.look = "None"
    scene.view_settings.exposure = 0.0


tmp = os.path.join(tempfile.gettempdir(), "tl_cycles_camera.exr")


def render_lum(name):
    scene.render.filepath = tmp
    bpy.ops.render.render(write_still=True)
    img = bpy.data.images.load(tmp)
    px = list(img.pixels)
    lum = []
    for y in range(H - 1, -1, -1):  # rows from the top
        for x in range(W):
            i = (y * W + x) * 4
            lum.append(round(0.2126 * px[i] + 0.7152 * px[i + 1] + 0.0722 * px[i + 2], 4))
    if png_dir:
        os.makedirs(png_dir, exist_ok=True)
        img.save_render(os.path.join(png_dir, "cycles_" + name + ".png"))
    bpy.data.images.remove(img)
    return lum


result = {"w": W, "h": H, "samples": samples, "configs": []}

# --- edge: the slanted edge ---------------------------------------------------------------------------------------
clear()
world_black()
a = math.radians(5.0)
e = (math.sin(a), 0.0, math.cos(a))   # along the edge (in the XZ plane)
n = (math.cos(a), 0.0, -math.sin(a))  # into the lit half
pts = []
for (t, s) in [(-10, 0), (-10, 10), (10, 10), (10, 0)]:
    pts.append((e[0] * t + n[0] * s, 5.0, e[2] * t + n[2] * s))
quad("Edge", [pts[0], pts[3], pts[2], pts[1]], emissive_checker("White", (1, 1, 1), (1, 1, 1), 1.0))
co, cd = make_camera()
cd.type = "ORTHO"
cd.ortho_scale = 2.0
for name, filt, width in [("edge_box", "BOX", 1.0), ("edge_bh", "BLACKMAN_HARRIS", 1.5), ("edge_gauss", "GAUSSIAN", 1.5),
                          ("edge_bh3", "BLACKMAN_HARRIS", 3.0)]:
    setup_render(filt, width, spp=256)
    result["configs"].append({"name": name, "group": "edge", "filter": filt, "filter_width": width,
                              "lum": render_lum(name)})

# --- tex: an image texture through the denoiser ------------------------------------------------------------------
clear()
world_black()
ck = bpy.data.images.new("checker", 32, 32, alpha=False)
pix = []
for y in range(32):
    for x in range(32):
        v = 0.85 if ((x // 4) + (y // 4)) % 2 == 0 else 0.08
        pix += [v, v, v, 1.0]
ck.pixels = pix
ck_path = os.path.abspath(os.path.join(out_dir, "checker.png"))
ck.filepath_raw = ck_path
ck.file_format = "PNG"
ck.save()
m = bpy.data.materials.new("Tex")
m.use_nodes = True
nt = m.node_tree
bsdf = nt.nodes["Principled BSDF"]
tex = nt.nodes.new("ShaderNodeTexImage")
tex.image = bpy.data.images.load(ck_path)
tex.interpolation = "Closest"
nt.links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
bsdf.inputs["Roughness"].default_value = 1.0
quad("Plane", [(-1.5, 4, -1), (1.5, 4, -1), (1.5, 4, 1), (-1.5, 4, 1)], m)
sun = bpy.data.lights.new("Sun", "SUN")
sun.energy = 3.0
so = bpy.data.objects.new("Sun", sun)
so.rotation_euler = (math.radians(80), 0, math.radians(20))
scene.collection.objects.link(so)
co, cd = make_camera()
cd.lens = 50.0
for name, dn, prefilter in [("tex_raw", False, "NONE"), ("tex_oidn", True, "ACCURATE"), ("tex_oidn_fast", True, "FAST")]:
    setup_render("BLACKMAN_HARRIS", 1.5, denoise=dn, spp=16)
    scene.cycles.denoising_prefilter = prefilter
    scene.cycles.denoising_input_passes = "RGB_ALBEDO_NORMAL"
    result["configs"].append({"name": name, "group": "tex", "filter": "BLACKMAN_HARRIS", "filter_width": 1.5,
                              "denoise": dn, "prefilter": prefilter, "lum": render_lum(name)})

# --- cam: lenses, sensors, panoramas, depth of field ---------------------------------------------------------------
clear()
world_black()
WALLS = [  # center, normal axis, color
    ((0, 15, 0), (0.9, 0.3, 0.2)), ((0, -15, 0), (0.2, 0.8, 0.3)), ((15, 0, 0), (0.25, 0.35, 0.9)),
    ((-15, 0, 0), (0.85, 0.8, 0.2)), ((0, 0, 15), (0.8, 0.3, 0.8)), ((0, 0, -15), (0.3, 0.8, 0.85)),
]
for i, (c, col) in enumerate(WALLS):
    mat = emissive_checker("Wall%d" % i, col, tuple(x * 0.2 for x in col), 6.0)
    s = 15.0
    if c[1] != 0:
        y = c[1]
        v = [(-s, y, -s), (s, y, -s), (s, y, s), (-s, y, s)]
    elif c[0] != 0:
        x = c[0]
        v = [(x, -s, -s), (x, s, -s), (x, s, s), (x, -s, s)]
    else:
        z = c[2]
        v = [(-s, -s, z), (s, -s, z), (s, s, z), (-s, s, z)]
    quad("Wall%d" % i, v, mat)
card("Near", -0.7, 2.0, 0.2, 0.5, emissive_checker("Near", (1.0, 0.9, 0.2), (0.1, 0.05, 0.0), 5.0))
card("Mid", 0.0, 5.0, 0.0, 1.0, emissive_checker("Mid", (0.9, 0.9, 0.9), (0.05, 0.05, 0.05), 8.0))
card("Far", 2.0, 12.0, -1.0, 2.0, emissive_checker("Far", (0.2, 0.9, 1.0), (0.0, 0.05, 0.1), 8.0))
target = bpy.data.objects.new("Focus", None)
target.location = (1.0, 12.0, 0.5)
scene.collection.objects.link(target)
co, cd = make_camera()

BASE = dict(type="PERSP", lens=50.0, sensor_width=36.0, sensor_height=24.0, sensor_fit="AUTO", shift_x=0.0, shift_y=0.0,
            ortho_scale=6.0, clip_start=0.1, clip_end=1000.0, panorama_type="EQUIRECTANGULAR", fisheye_fov=math.pi,
            fisheye_lens=10.5, latitude_min=-math.pi / 2, latitude_max=math.pi / 2, longitude_min=-math.pi,
            longitude_max=math.pi, use_dof=False, focus_distance=10.0, focus_object="", aperture_fstop=2.8,
            aperture_blades=0, aperture_rotation=0.0, aperture_ratio=1.0)
CONFIGS = [
    ("persp_shift", dict(lens=35.0, shift_x=0.2, shift_y=-0.1)),
    ("sensor_vertical", dict(sensor_fit="VERTICAL")),
    ("sensor_apsc", dict(lens=18.0, sensor_width=23.6, sensor_height=15.6, sensor_fit="HORIZONTAL")),
    ("ortho", dict(type="ORTHO", ortho_scale=6.0, shift_x=0.1, shift_y=0.05)),
    ("clip", dict(clip_start=3.0, clip_end=10.0)),
    ("equirect", dict(type="PANO")),
    ("equirect_range", dict(type="PANO", latitude_min=math.radians(-45), latitude_max=math.radians(60),
                            longitude_min=math.radians(-90), longitude_max=math.radians(120))),
    ("fisheye_equidistant", dict(type="PANO", panorama_type="FISHEYE_EQUIDISTANT", fisheye_fov=math.radians(180))),
    ("fisheye_equisolid", dict(type="PANO", panorama_type="FISHEYE_EQUISOLID", fisheye_lens=10.5,
                               fisheye_fov=math.radians(180))),
    ("mirrorball", dict(type="PANO", panorama_type="MIRRORBALL")),
    ("dof_circle", dict(use_dof=True, aperture_fstop=1.4, focus_distance=5.0)),
    ("dof_blades", dict(use_dof=True, aperture_fstop=1.0, focus_distance=5.0, aperture_blades=6,
                        aperture_rotation=math.radians(30))),
    ("dof_anamorphic", dict(use_dof=True, aperture_fstop=1.4, focus_object="Focus", aperture_ratio=2.0)),
    ("dof_ortho", dict(type="ORTHO", ortho_scale=6.0, use_dof=True, aperture_fstop=4.0, focus_distance=5.0)),
    ("dof_equirect", dict(type="PANO", use_dof=True, aperture_fstop=1.0, focus_distance=5.0)),
]
for name, over in CONFIGS:
    p = dict(BASE)
    p.update(over)
    cd.type = p["type"]
    cd.lens = p["lens"]
    cd.sensor_width = p["sensor_width"]
    cd.sensor_height = p["sensor_height"]
    cd.sensor_fit = p["sensor_fit"]
    cd.shift_x = p["shift_x"]
    cd.shift_y = p["shift_y"]
    cd.ortho_scale = p["ortho_scale"]
    cd.clip_start = p["clip_start"]
    cd.clip_end = p["clip_end"]
    cd.panorama_type = p["panorama_type"]
    cd.fisheye_fov = p["fisheye_fov"]
    cd.fisheye_lens = p["fisheye_lens"]
    cd.latitude_min = p["latitude_min"]
    cd.latitude_max = p["latitude_max"]
    cd.longitude_min = p["longitude_min"]
    cd.longitude_max = p["longitude_max"]
    dof = cd.dof
    dof.use_dof = p["use_dof"]
    dof.focus_distance = p["focus_distance"]
    dof.focus_object = bpy.data.objects[p["focus_object"]] if p["focus_object"] else None
    dof.aperture_fstop = p["aperture_fstop"]
    dof.aperture_blades = p["aperture_blades"]
    dof.aperture_rotation = p["aperture_rotation"]
    dof.aperture_ratio = p["aperture_ratio"]
    setup_render("BLACKMAN_HARRIS", 1.5, spp=samples if p["use_dof"] else 64)
    entry = {"name": name, "group": "cam", "filter": "BLACKMAN_HARRIS", "filter_width": 1.5, "cam": p}
    entry["lum"] = render_lum(name)
    result["configs"].append(entry)

path = os.path.join(out_dir, "cycles_camera.json")
with open(path, "w") as f:
    json.dump(result, f)
print("wrote", path)

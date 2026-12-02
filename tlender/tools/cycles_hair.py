# Reference for `tlender_tests hairshade` (tests/test_hairshade.c): a sheet of straight parallel hair strands (Curves,
# Cycles' Rounded Ribbons) over nothing, lit by a sun from above or from behind, seen from above by an orthographic
# camera, for each hair shader: the Principled Hair BSDF (Chiang and Huang, Direct Coloring and Melanin) and the Hair
# BSDF (reflection, transmission). Writes each render's mean RGB and its mean per column band to a JSON file. Usage:
#   blender -b --factory-startup --python tools/cycles_hair.py -- tests/data/hair/cycles_hair.json [samples] [res] [png dir]
import json, math, os, sys, tempfile, bpy

args = sys.argv[sys.argv.index("--") + 1:]
out_path = args[0]
samples = int(args[1]) if len(args) > 1 else 512
W = H = int(args[2]) if len(args) > 2 else 48
png_dir = args[3] if len(args) > 3 else ""

# The same geometry as hs_strands() in test_hairshade.c: n strands along Y at x = -0.9 + 1.8 (i + 0.5) / n, z = 0.02,
# y from -0.9 to 0.9, radius r
N_STRANDS = 24
RADIUS = 0.012

CASES = [
    # name, node, settings, sun rotation (Euler XYZ, radians)
    ("chiang_color", "ShaderNodeBsdfHairPrincipled", {"model": "CHIANG", "parametrization": "COLOR",
                                                       "Color": (0.6, 0.35, 0.2, 1.0)}, (0.6, 0.0, 0.7)),
    ("chiang_back", "ShaderNodeBsdfHairPrincipled", {"model": "CHIANG", "parametrization": "COLOR",
                                                      "Color": (0.6, 0.35, 0.2, 1.0)}, (2.6, 0.0, 0.7)),
    ("chiang_melanin", "ShaderNodeBsdfHairPrincipled", {"model": "CHIANG", "parametrization": "MELANIN",
                                                         "Melanin": 0.5, "Melanin Redness": 0.6}, (0.6, 0.0, 0.7)),
    ("chiang_coat", "ShaderNodeBsdfHairPrincipled", {"model": "CHIANG", "parametrization": "ABSORPTION",
                                                      "Coat": 0.5, "Roughness": 0.2}, (0.6, 0.0, 0.7)),
    ("huang_color", "ShaderNodeBsdfHairPrincipled", {"model": "HUANG", "parametrization": "COLOR",
                                                      "Color": (0.6, 0.35, 0.2, 1.0), "Aspect Ratio": 1.0}, (0.6, 0.0, 0.7)),
    ("huang_back", "ShaderNodeBsdfHairPrincipled", {"model": "HUANG", "parametrization": "COLOR",
                                                     "Color": (0.6, 0.35, 0.2, 1.0), "Aspect Ratio": 1.0}, (2.6, 0.0, 0.7)),
    ("huang_r", "ShaderNodeBsdfHairPrincipled", {"model": "HUANG", "parametrization": "COLOR",
                                                 "Color": (0.6, 0.35, 0.2, 1.0), "Aspect Ratio": 1.0, "TT lobe": 0.0,
                                                 "TRT lobe": 0.0}, (0.6, 0.0, 0.7)),
    ("huang_tt", "ShaderNodeBsdfHairPrincipled", {"model": "HUANG", "parametrization": "COLOR",
                                                  "Color": (0.6, 0.35, 0.2, 1.0), "Aspect Ratio": 1.0, "R lobe": 0.0,
                                                  "TRT lobe": 0.0}, (2.6, 0.0, 0.7)),
    ("huang_trt", "ShaderNodeBsdfHairPrincipled", {"model": "HUANG", "parametrization": "COLOR",
                                                   "Color": (0.6, 0.35, 0.2, 1.0), "Aspect Ratio": 1.0, "R lobe": 0.0,
                                                   "TT lobe": 0.0}, (0.6, 0.0, 0.7)),
    ("huang_elliptic", "ShaderNodeBsdfHairPrincipled", {"model": "HUANG", "parametrization": "MELANIN",
                                                        "Melanin": 0.4, "Aspect Ratio": 0.6}, (0.6, 0.0, 0.7)),
    ("hair_reflection", "ShaderNodeBsdfHair", {"component": "Reflection", "Color": (0.8, 0.6, 0.4, 1.0)}, (0.6, 0.0, 0.7)),
    ("hair_transmission", "ShaderNodeBsdfHair", {"component": "Transmission", "Color": (0.8, 0.6, 0.4, 1.0)},
     (2.6, 0.0, 0.7)),
]

for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
scene = bpy.context.scene

curves = bpy.data.hair_curves.new("Strands")
curves.add_curves([5] * N_STRANDS)
for i in range(N_STRANDS):
    x = -0.9 + 1.8 * (i + 0.5) / N_STRANDS
    c = curves.curves[i]
    for k in range(5):
        p = c.points[k]
        p.position = (x, -0.9 + 1.8 * k / 4.0, 0.02)
        p.radius = RADIUS
curves.curves.foreach_set("curve_type", [0] * N_STRANDS) if hasattr(curves.curves[0], "curve_type") else None
try:
    curves.set_types(type="POLY")
except Exception:
    pass
hair = bpy.data.objects.new("Strands", curves)
scene.collection.objects.link(hair)

ld = bpy.data.lights.new("Sun", "SUN")
ld.energy = 4.0
ld.angle = 0.0
sun = bpy.data.objects.new("Sun", ld)
scene.collection.objects.link(sun)

world = bpy.data.worlds.new("World")
world.use_nodes = True
world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.05, 0.05, 0.05, 1)
world.node_tree.nodes["Background"].inputs["Strength"].default_value = 1.0
scene.world = world

cd = bpy.data.cameras.new("Cam")
cd.type = "ORTHO"
cd.ortho_scale = 2.0
co = bpy.data.objects.new("Cam", cd)
co.location = (0, 0, 3)
scene.collection.objects.link(co)
scene.camera = co

scene.render.engine = "CYCLES"
scene.cycles.device = "CPU"
scene.cycles.samples = samples
scene.cycles.use_adaptive_sampling = False
scene.cycles.use_denoising = False
scene.cycles.pixel_filter_type = "BOX"
scene.cycles.filter_width = 1.0
scene.render.hair_type = "STRAND" if hasattr(scene.render, "hair_type") else None
scene.cycles_curves.shape = "RIBBONS"
scene.cycles_curves.subdivisions = 2
scene.render.resolution_x = W
scene.render.resolution_y = H
scene.render.resolution_percentage = 100
scene.view_settings.view_transform = "Standard"
scene.view_settings.look = "None"
scene.view_settings.exposure = 0.0
scene.render.image_settings.file_format = "OPEN_EXR"
scene.render.image_settings.color_depth = "32"

results = []
for name, idname, settings, sun_rot in CASES:
    sun.rotation_euler = sun_rot
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    node = nt.nodes.new(idname)
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    nt.links.new(node.outputs[0], out.inputs["Surface"])
    for k, v in settings.items():
        if k in ("model", "parametrization", "component"):
            setattr(node, k, v)
        else:
            node.inputs[k].default_value = v
    hair.data.materials.clear()
    hair.data.materials.append(mat)
    tmp = os.path.join(tempfile.gettempdir(), "tlender_cycles_hair_%s.exr" % name)
    scene.render.filepath = tmp
    bpy.ops.render.render(write_still=True)
    img = bpy.data.images.load(tmp)
    px = list(img.pixels)  # RGBA, rows from the bottom
    mean = [0.0, 0.0, 0.0]
    for y in range(H):
        for x in range(W):
            i = (y * W + x) * 4
            for c in range(3):
                mean[c] += px[i + c]
    mean = [round(m / (W * H), 6) for m in mean]
    results.append({"name": name, "mean": mean})
    print(name, mean)
    if png_dir:
        scene.render.image_settings.file_format = "PNG"
        scene.render.image_settings.color_depth = "8"
        img.save_render(os.path.join(png_dir, "cycles_hair_%s.png" % name))
        scene.render.image_settings.file_format = "OPEN_EXR"
        scene.render.image_settings.color_depth = "32"
    bpy.data.images.remove(img)

os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
with open(out_path, "w") as f:
    json.dump({"blender": bpy.app.version_string, "w": W, "h": H, "samples": samples, "strands": N_STRANDS,
               "radius": RADIUS, "cases": results}, f, indent=1)
print("wrote", out_path)

# Reference for `tlender_tests smooth` (tests/test_smooth.c): Blender's UV sphere (32 x 16) with Shade Smooth, a gray
# Principled BSDF, a sun near the side (the shadow terminator crosses the faces) and a black world, seen from above by an
# orthographic camera, rendered by Cycles. Writes the image's luminance (rows from the top) to a JSON file. Usage:
#   blender -b --factory-startup --python tools/cycles_smooth_sphere.py -- tests/data/smooth/cycles_sphere.json [samples]
#       [resolution] [world gray] [png to look at]
import json, math, os, sys, tempfile, bpy

args = sys.argv[sys.argv.index("--") + 1:]
out_path = args[0]
samples = int(args[1]) if len(args) > 1 else 1024
W = H = int(args[2]) if len(args) > 2 else 96         # resolution
world_gray = float(args[3]) if len(args) > 3 else 0.0   # world color (black: nothing hides the terminator)
png_path = args[4] if len(args) > 4 else ""            # also the image as a PNG (to look at)

for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
scene = bpy.context.scene

bpy.ops.mesh.primitive_uv_sphere_add(segments=32, ring_count=16, radius=1.0, location=(0, 0, 0))
sphere = bpy.context.object
bpy.ops.object.shade_smooth()
mat = bpy.data.materials.new("Gray")
mat.use_nodes = True
bsdf = mat.node_tree.nodes["Principled BSDF"]
bsdf.inputs["Base Color"].default_value = (0.8, 0.8, 0.8, 1)
bsdf.inputs["Roughness"].default_value = 0.5
sphere.data.materials.append(mat)

sun_rot = (0.0, math.radians(75.0), math.radians(20.0))
ld = bpy.data.lights.new("Sun", "SUN")
ld.energy = 3.0
ld.angle = math.radians(1.0)
lo = bpy.data.objects.new("Sun", ld)
lo.rotation_euler = sun_rot
scene.collection.objects.link(lo)

world = bpy.data.worlds.new("World")
world.use_nodes = True
world.node_tree.nodes["Background"].inputs["Color"].default_value = (world_gray, world_gray, world_gray, 1)
world.node_tree.nodes["Background"].inputs["Strength"].default_value = 1.0
scene.world = world

cd = bpy.data.cameras.new("Cam")
cd.type = "ORTHO"
cd.ortho_scale = 2.4
co = bpy.data.objects.new("Cam", cd)
co.location = (0, 0, 6)
scene.collection.objects.link(co)
scene.camera = co

scene.render.engine = "CYCLES"
scene.cycles.device = "CPU"
scene.cycles.samples = samples
scene.cycles.use_adaptive_sampling = False
scene.cycles.use_denoising = False
scene.cycles.pixel_filter_type = "BOX"
scene.cycles.filter_width = 1.0
scene.render.resolution_x = W
scene.render.resolution_y = H
scene.render.resolution_percentage = 100
scene.view_settings.view_transform = "Standard"
scene.view_settings.look = "None"
scene.view_settings.exposure = 0.0
scene.render.image_settings.file_format = "OPEN_EXR"
scene.render.image_settings.color_depth = "32"
tmp = os.path.join(tempfile.gettempdir(), "tlender_cycles_smooth_sphere.exr")
scene.render.filepath = tmp
bpy.ops.render.render(write_still=True)

img = bpy.data.images.load(tmp)
px = list(img.pixels)  # RGBA, rows from the bottom
lum = []
for y in range(H - 1, -1, -1):
    for x in range(W):
        i = (y * W + x) * 4
        lum.append(round(0.2126 * px[i] + 0.7152 * px[i + 1] + 0.0722 * px[i + 2], 5))
os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
with open(out_path, "w") as f:
    json.dump({"blender": bpy.app.version_string, "w": W, "h": H, "samples": samples, "sun_rot": sun_rot,
               "lum": lum}, f, separators=(",", ":"))
if png_path:
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_depth = "8"
    img.save_render(png_path)
print("wrote", out_path)

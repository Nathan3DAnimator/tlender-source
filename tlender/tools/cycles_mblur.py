# Reference for `tlender_tests mblur` (tests/test_motion.c): motion blur in Cycles. A black world, a perspective camera
# at (0, -6, 0) looking along +Y (50 mm, 96 x 64), and two emissive squares facing it: one (0.5 m) moving along X at
# 1 m per frame (x = frame - 2, at z = 0.7), one (1 m) spinning about Y half a turn every 2 frames (at z = -0.6), both with
# linear keys. Frame 2 is rendered in a few shutter settings; the image's luminance (rows from the top) goes to a JSON.
#   blender -b --factory-startup --python tools/cycles_mblur.py -- tests/data/mblur/cycles_mblur.json [samples] [png prefix]
import json, math, os, sys, tempfile, bpy

args = sys.argv[sys.argv.index("--") + 1:]
out_path = args[0]
samples = int(args[1]) if len(args) > 1 else 1024
png_prefix = args[2] if len(args) > 2 else ""
W, H = 96, 64

for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
scene = bpy.context.scene


def emissive(name):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    em = nt.nodes.new("ShaderNodeEmission")
    em.inputs["Strength"].default_value = 1.0
    nt.links.new(em.outputs[0], out.inputs["Surface"])
    return m


def linear_keys(ob):
    ad = ob.animation_data
    action = ad.action
    curves = action.fcurves if hasattr(action, "fcurves") and len(action.fcurves) else None
    if curves is None:  # 4.4+: layered actions
        curves = [c for l in action.layers for s in l.strips for b in s.channelbags for c in b.fcurves]
    for c in curves:
        for k in c.keyframe_points:
            k.interpolation = "LINEAR"


bpy.ops.mesh.primitive_plane_add(size=2.0, location=(-1.0, 0, 0.7), rotation=(math.radians(90), 0, 0))
mover = bpy.context.object
mover.scale = (0.25, 0.25, 1.0)
mover.data.materials.append(emissive("Mover"))
mover.keyframe_insert("location", index=0, frame=1)
mover.location.x = 1.0
mover.keyframe_insert("location", index=0, frame=3)
linear_keys(mover)

bpy.ops.mesh.primitive_plane_add(size=2.0, location=(0, 0, -0.6), rotation=(math.radians(90), 0, 0))
spinner = bpy.context.object
spinner.scale = (0.5, 0.5, 1.0)
spinner.data.materials.append(emissive("Spinner"))
spinner.keyframe_insert("rotation_euler", index=1, frame=1)
spinner.rotation_euler[1] = math.pi
spinner.keyframe_insert("rotation_euler", index=1, frame=3)
linear_keys(spinner)

world = bpy.data.worlds.new("World")
world.use_nodes = True
world.node_tree.nodes["Background"].inputs["Color"].default_value = (0, 0, 0, 1)
scene.world = world

cd = bpy.data.cameras.new("Cam")
cd.lens = 50.0
co = bpy.data.objects.new("Cam", cd)
co.location = (0, -6, 0)
co.rotation_euler = (math.radians(90), 0, 0)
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
scene.render.image_settings.file_format = "OPEN_EXR"
scene.render.image_settings.color_depth = "32"
scene.view_settings.view_transform = "Standard"
scene.frame_set(2)

CONFIGS = [
    # name, motion blur, shutter, position, rolling (None or duration), curve preset or None
    ("still", False, 0.5, "CENTER", None, None),
    ("center", True, 0.5, "CENTER", None, None),
    ("start_rolling_linear", True, 1.0, "START", 0.3, "LINE"),
]

result = {"w": W, "h": H, "samples": samples, "configs": []}
tmp = os.path.join(tempfile.gettempdir(), "tl_cycles_mblur.exr")
for name, on, shutter, pos, rolling, preset in CONFIGS:
    scene.render.use_motion_blur = on
    scene.render.motion_blur_shutter = shutter
    scene.render.motion_blur_position = pos
    scene.cycles.rolling_shutter_type = "TOP" if rolling is not None else "NONE"
    if rolling is not None:
        scene.cycles.rolling_shutter_duration = rolling
    cm = scene.render.motion_blur_shutter_curve
    if preset:
        bpy.ops.render.shutter_curve_preset(shape=preset)
    else:
        bpy.ops.render.shutter_curve_preset(shape="MAX")
    scene.render.filepath = tmp
    bpy.ops.render.render(write_still=True)
    img = bpy.data.images.load(tmp)
    px = list(img.pixels)
    lum = []
    for y in range(H - 1, -1, -1):  # rows from the top
        for x in range(W):
            i = (y * W + x) * 4
            lum.append(round(0.2126 * px[i] + 0.7152 * px[i + 1] + 0.0722 * px[i + 2], 5))
    curve = [round(cm.evaluate(cm.curves[0], i / 16.0), 5) for i in range(17)]
    result["configs"].append({"name": name, "lum": lum, "curve": curve})
    if png_prefix:
        img.save_render(png_prefix + name + ".png")
    bpy.data.images.remove(img)

os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
with open(out_path, "w") as f:
    json.dump(result, f)
print("wrote", out_path)

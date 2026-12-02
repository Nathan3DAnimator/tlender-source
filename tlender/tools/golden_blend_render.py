# M6e (golden files Blender <-> Tlender): renders a .blend with Cycles in this Blender and writes the picture, or compares
# two pictures already rendered. Run inside Blender 5.3:
#
#   blender -b --factory-startup --python tools/golden_blend_render.py -- render <file.blend> <out.png> [samples] [width]
#   blender -b --factory-startup --python tools/golden_blend_render.py -- compare <a.png> <b.png>
#
# render: the file's scene through its camera (one is added, looking at everything, when it has none), Cycles on the
# CPU with a fixed seed, no denoiser, the file's view transform; the frame is the scene's current one.
# compare: prints "GOLDEN_DIFF mean=<mean absolute difference of the RGB in 0..1> max=<largest> p99=<99th percentile>".
import os
import sys

import bpy
from mathutils import Vector

args = sys.argv[sys.argv.index("--") + 1:]


def ensure_camera(sc):
    if sc.camera:
        return
    pts = [o.matrix_world @ Vector(c) for o in sc.objects if o.type == "MESH" for c in o.bound_box]
    if not pts:
        pts = [Vector((0, 0, 0))]
    lo = Vector((min(p.x for p in pts), min(p.y for p in pts), min(p.z for p in pts)))
    hi = Vector((max(p.x for p in pts), max(p.y for p in pts), max(p.z for p in pts)))
    mid, size = (lo + hi) * 0.5, max((hi - lo).length, 0.1)
    cam = bpy.data.objects.new("GoldenCam", bpy.data.cameras.new("GoldenCam"))
    sc.collection.objects.link(cam)
    d = Vector((1.0, -1.2, 0.8)).normalized()
    cam.location = mid + d * size * 1.6
    cam.rotation_euler = (-d).to_track_quat("-Z", "Y").to_euler()
    sc.camera = cam


if args[0] == "render":
    path, out = args[1], args[2]
    samples = int(args[3]) if len(args) > 3 else 64
    width = int(args[4]) if len(args) > 4 else 320
    bpy.ops.wm.open_mainfile(filepath=path)
    sc = bpy.context.scene
    ensure_camera(sc)
    sc.render.engine = "CYCLES"
    sc.cycles.device = "CPU"
    sc.cycles.samples = samples
    sc.cycles.use_denoising = False
    sc.cycles.seed = 0
    sc.cycles.use_adaptive_sampling = False
    r = sc.render
    aspect = r.resolution_y / max(r.resolution_x, 1)
    r.resolution_x, r.resolution_y, r.resolution_percentage = width, max(int(width * aspect), 1), 100
    r.image_settings.file_format = "PNG"
    r.image_settings.color_mode = "RGB"
    r.filepath = out
    bpy.ops.render.render(write_still=True)
    print("GOLDEN_RENDER", out)
elif args[0] == "compare":
    a = bpy.data.images.load(args[1])
    b = bpy.data.images.load(args[2])
    if tuple(a.size) != tuple(b.size):
        print("GOLDEN_DIFF size", tuple(a.size), tuple(b.size))
        sys.exit(0)
    pa, pb = list(a.pixels), list(b.pixels)
    d = sorted(abs(pa[i + k] - pb[i + k]) for i in range(0, len(pa), 4) for k in range(3))
    mean = sum(d) / max(len(d), 1)
    print("GOLDEN_DIFF mean=%.5f max=%.5f p99=%.5f" % (mean, d[-1] if d else 0.0, d[int(len(d) * 0.99)] if d else 0.0))

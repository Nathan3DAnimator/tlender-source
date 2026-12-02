# The Blender side of `tlender_tests bench-bake`: the same high poly (a UV sphere of ~5 M triangles with the same bump)
# and low poly (a UV sphere 224 x 112, smooth), baked by Cycles (Selected to Active, the cage extruded by the same
# distance) to a 4K image: Normal and AO (64 samples). Prints the seconds of each bake.
#
#   blender -b --factory-startup --python tools/bench_bake_blender.py -- [size] [mtris] [cpu|gpu]
import math
import sys
import time

import bpy
import numpy as np

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
size = int(argv[0]) if len(argv) > 0 else 4096
mtris = float(argv[1]) if len(argv) > 1 else 5.0
device = argv[2] if len(argv) > 2 else "cpu"

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.render.engine = "CYCLES"
if device == "gpu":
    prefs = bpy.context.preferences.addons["cycles"].preferences
    for kind in ("OPTIX", "CUDA", "HIP", "ONEAPI", "METAL"):
        try:
            prefs.compute_device_type = kind
            prefs.get_devices()
            if any(d.type == kind for d in prefs.devices):
                for d in prefs.devices:
                    d.use = d.type == kind
                break
        except TypeError:
            pass
    scene.cycles.device = "GPU"
else:
    scene.cycles.device = "CPU"

t0 = time.perf_counter()
seg = int(math.sqrt(mtris * 1e6))
bpy.ops.mesh.primitive_uv_sphere_add(segments=seg, ring_count=seg // 2, radius=1.0)
high = bpy.context.active_object
high.name = "High"
me = high.data
co = np.empty(len(me.vertices) * 3, dtype=np.float32)
me.vertices.foreach_get("co", co)
co = co.reshape(-1, 3)
n = co / np.linalg.norm(co, axis=1, keepdims=True)
bump = 0.02 * np.sin(37 * n[:, 0]) * np.sin(41 * n[:, 1]) * np.sin(43 * n[:, 2]) + 0.01 * np.sin(97 * (n[:, 0] + n[:, 1]))
co = co + n * bump[:, None]
me.vertices.foreach_set("co", co.ravel())
me.update()
bpy.ops.object.shade_smooth()

bpy.ops.mesh.primitive_uv_sphere_add(segments=224, ring_count=112, radius=1.0)
low = bpy.context.active_object
low.name = "Low"
bpy.ops.object.shade_smooth()
mat = bpy.data.materials.new("Bake")
mat.use_nodes = True
img = bpy.data.images.new("bake", size, size, float_buffer=True)
tex = mat.node_tree.nodes.new("ShaderNodeTexImage")
tex.image = img
mat.node_tree.nodes.active = tex
low.data.materials.append(mat)
tris_high = sum(len(p.vertices) - 2 for p in high.data.polygons)
print(f"bench-bake (Blender {bpy.app.version_string}, {device}): high {tris_high} triângulos, {size} px, "
      f"{time.perf_counter() - t0:.2f} s para montar")

diag = math.sqrt(12.0)
bake = scene.render.bake
bake.use_selected_to_active = True
bake.cage_extrusion = 0.02 * diag
bake.max_ray_distance = 0.04 * diag
bake.margin = 16

def run(kind, samples):
    scene.cycles.samples = samples
    bpy.ops.object.select_all(action="DESELECT")
    high.select_set(True)
    low.select_set(True)
    bpy.context.view_layer.objects.active = low
    t = time.perf_counter()
    bpy.ops.object.bake(type=kind)
    print(f"  {kind:8s} {samples:4d} amostras: {time.perf_counter() - t:8.2f} s")

run("NORMAL", 1)
run("AO", 64)

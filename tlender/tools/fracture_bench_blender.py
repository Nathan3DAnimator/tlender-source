# The Cell Fracture add-on of Blender 4.0 on the same case as `tlender_tests bench-fracture 500 0.1`: a UV sphere of
# ~100 k triangles (radius 1) broken into 500 pieces from 500 random points inside it.
#   "C:\Program Files\Blender Foundation\Blender 4.0\blender.exe" -b --factory-startup --python tools/fracture_bench_blender.py -- 500 0.1
import math
import random
import sys
import time

import addon_utils
import bpy
from mathutils import Vector

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
pieces = int(argv[0]) if argv else 500
mtri = float(argv[1]) if len(argv) > 1 else 0.1

addon_utils.enable("object_fracture_cell", default_set=True)
bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete()
seg = int(math.sqrt(mtri * 1e6))
bpy.ops.mesh.primitive_uv_sphere_add(segments=seg, ring_count=seg // 2, radius=1.0)
sphere = bpy.context.active_object
tris = sum(len(p.vertices) - 2 for p in sphere.data.polygons)
# the points: a child mesh object with one vertex per point, inside the sphere
rnd = random.Random(1)
pts = []
while len(pts) < pieces:
    p = Vector((rnd.uniform(-1, 1), rnd.uniform(-1, 1), rnd.uniform(-1, 1)))
    if p.length < 0.999:
        pts.append(p)
me = bpy.data.meshes.new("pts")
me.from_pydata(pts, [], [])
child = bpy.data.objects.new("pts", me)
bpy.context.collection.objects.link(child)
child.parent = sphere
bpy.ops.object.select_all(action="DESELECT")
sphere.select_set(True)
bpy.context.view_layer.objects.active = sphere
t = time.perf_counter()
bpy.ops.object.add_fracture_cell_objects(source={"VERT_CHILD"}, source_limit=pieces, margin=0.001, use_recenter=True,
                                         use_remove_original=False, use_debug_redraw=False)
t = time.perf_counter() - t
made = [o for o in bpy.data.objects if o.name.startswith(sphere.name + "_cell")]
print(f"cell fracture: {tris} triângulos, {len(made)} peças em {t * 1000:.0f} ms")

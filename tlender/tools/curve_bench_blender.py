# Blender's side of tlender_tests bench-curve: the same cables (beveled Bezier splines, 8 points, resolution 12,
# bevel resolution 4, caps), a full evaluation and moving one point.
#
#   blender -b --factory-startup --python tools/curve_bench_blender.py -- 2000
import math
import sys
import time

import bpy

n = int(sys.argv[sys.argv.index("--") + 1]) if "--" in sys.argv else 2000
cu = bpy.data.curves.new("cables", 'CURVE')
cu.dimensions = '3D'
cu.bevel_depth = 0.02
cu.bevel_resolution = 4
cu.use_fill_caps = True
for s in range(n):
    sp = cu.splines.new('BEZIER')
    sp.resolution_u = 12
    sp.bezier_points.add(7)
    ox, oy = (s % 64) * 0.1, (s // 64) * 0.1
    for i, p in enumerate(sp.bezier_points):
        p.co = (ox + 0.03 * math.sin(i + s), oy + 0.02 * math.cos(i * 1.3), i * 0.25)
        p.handle_left_type = p.handle_right_type = 'AUTO'
        p.tilt = 0.1 * i
ob = bpy.data.objects.new("cables", cu)
bpy.context.scene.collection.objects.link(ob)
t0 = time.perf_counter()
bpy.context.view_layer.update()
me = ob.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
dg = bpy.context.evaluated_depsgraph_get()
me = ob.evaluated_get(dg).to_mesh()
print("vertices", len(me.vertices), "faces", len(me.polygons))
ob.evaluated_get(dg).to_mesh_clear()
print("full evaluation: %.1f ms" % ((time.perf_counter() - t0) * 1000))
best = 1e9
for r in range(10):
    cu.splines[r % n].bezier_points[4].co.x += 0.001
    t0 = time.perf_counter()
    bpy.context.view_layer.update()
    best = min(best, time.perf_counter() - t0)
print("move one point: %.1f ms" % (best * 1000))

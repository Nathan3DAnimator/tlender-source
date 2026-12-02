# Blender's side of `tlender_tests abc-bench`: imports the heavy cache Tlender wrote (tlender_bench.abc), plays it
# (frame_set evaluates the Mesh Sequence Cache) and exports it again with Blender's exporter.
#
#   blender -b --factory-startup --python tools/abc_bench_blender.py -- <tlender_bench.abc> <out.abc>
import os
import sys
import time

import bpy

argv = sys.argv[sys.argv.index("--") + 1:]
src, out = os.path.abspath(argv[0]), os.path.abspath(argv[1])
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
sc.render.fps = 24
t = time.perf_counter()
bpy.ops.wm.alembic_import(filepath=src)
dg = bpy.context.evaluated_depsgraph_get()
dg.update()
print("BLENDER importar: %.1f ms" % ((time.perf_counter() - t) * 1000))
ob = next(o for o in sc.objects if o.type == "MESH")
frames = list(range(sc.frame_start, sc.frame_end + 1))
for rep in range(2):
    times = []
    for f in frames:
        t = time.perf_counter()
        sc.frame_set(f)
        ob.evaluated_get(bpy.context.evaluated_depsgraph_get()).data.vertices[0].co  # the evaluated mesh
        times.append(time.perf_counter() - t)
    print("BLENDER reprodução: %.2f ms/quadro (pior %.2f ms)" % (sum(times) / len(times) * 1000, max(times) * 1000))
t = time.perf_counter()
bpy.ops.wm.alembic_export(filepath=out, start=frames[0], end=frames[-1])
print("BLENDER exportar: %.0f ms (%.1f ms/quadro)" % ((time.perf_counter() - t) * 1000,
                                                    (time.perf_counter() - t) * 1000 / len(frames)))

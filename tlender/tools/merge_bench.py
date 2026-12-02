# Blender's side of tlender_tests bench-merge: the same grid of side x side quads twice (the copy moved by 0.00003),
# Merge by Distance (mesh.remove_doubles, threshold 0.0001) on everything, timed.
#
#   blender -b --factory-startup --python tools/merge_bench.py -- [side]
import math
import sys
import time

import bmesh
import bpy

side = int(sys.argv[sys.argv.index("--") + 1]) if "--" in sys.argv and len(sys.argv) > sys.argv.index("--") + 1 else 708
me = bpy.data.meshes.new("bench")
verts, faces = [], []
for copy in range(2):
    base = len(verts)
    for j in range(side + 1):
        for i in range(side + 1):
            verts.append((i / side + copy * 0.00003, j / side, 0.05 * math.sin(i * 0.1 + j * 0.07)))
    for j in range(side):
        for i in range(side):
            a = base + j * (side + 1) + i
            faces.append((a, a + 1, a + side + 2, a + side + 1))
me.from_pydata(verts, [], faces)
ob = bpy.data.objects.new("bench", me)
bpy.context.scene.collection.objects.link(ob)
bpy.context.view_layer.objects.active = ob
ob.select_set(True)
bpy.ops.object.mode_set(mode="EDIT")
bpy.ops.mesh.select_all(action="SELECT")
t0 = time.perf_counter()
bpy.ops.mesh.remove_doubles(threshold=0.0001)
t1 = time.perf_counter()
bpy.ops.object.mode_set(mode="OBJECT")
print("merge_bench: Blender %s, %d vertices -> %d, remove_doubles %.1f ms" % (
    bpy.app.version_string, len(verts), len(me.vertices), (t1 - t0) * 1000.0))

# At Center of 4 vertices in the merged mesh (the cost of a small merge in a big mesh)
bpy.ops.object.mode_set(mode="EDIT")
bpy.ops.mesh.select_all(action="DESELECT")
bpy.ops.object.mode_set(mode="OBJECT")
for i in range(4):
    me.vertices[i].select = True
bpy.ops.object.mode_set(mode="EDIT")
t0 = time.perf_counter()
bpy.ops.mesh.merge(type="CENTER")
t1 = time.perf_counter()
bpy.ops.object.mode_set(mode="OBJECT")
print("merge_bench: merge At Center of 4 vertices %.1f ms (%d vertices)" % ((t1 - t0) * 1000.0, len(me.vertices)))

# Join of 8 grids side by side (each a quarter of the bench grid), then Merge by Distance for the seams
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o, do_unlink=True)
gs = side // 2
grids = []
for k in range(8):
    gm = bpy.data.meshes.new("g%d" % k)
    gv = [(i / gs, j / gs, 0.0) for j in range(gs + 1) for i in range(gs + 1)]
    gf = [(j * (gs + 1) + i, j * (gs + 1) + i + 1, (j + 1) * (gs + 1) + i + 1, (j + 1) * (gs + 1) + i) for j in range(gs) for i in range(gs)]
    gm.from_pydata(gv, [], gf)
    go = bpy.data.objects.new("g%d" % k, gm)
    go.location = (k, 0, 0)
    bpy.context.scene.collection.objects.link(go)
    go.select_set(True)
    grids.append(go)
bpy.context.view_layer.objects.active = grids[0]
t0 = time.perf_counter()
bpy.ops.object.join()
t1 = time.perf_counter()
bpy.ops.object.mode_set(mode="EDIT")
bpy.ops.mesh.select_all(action="SELECT")
t2 = time.perf_counter()
bpy.ops.mesh.remove_doubles(threshold=0.001)
t3 = time.perf_counter()
bpy.ops.object.mode_set(mode="OBJECT")
print("merge_bench: join 8 grids %.1f ms + remove_doubles %.1f ms = %.1f ms (%d vertices)" % (
    (t1 - t0) * 1000.0, (t3 - t2) * 1000.0, (t1 - t0 + t3 - t2) * 1000.0, len(grids[0].data.vertices)))

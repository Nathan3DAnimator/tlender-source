# Blender's side of `tlender_tests bench-sculpt 5 remesh` (what runs in the background, without a 3D view):
# entering Sculpt Mode on a grid of 5 M triangles and Voxel Remesh of a UV sphere of 1024 x 512 at 0.01 and 0.004.
#   blender -b --factory-startup --python tools/sculpt_bench_blender.py
import time

import bpy
import bmesh


def clear():
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete()


def grid(n):
    bpy.ops.mesh.primitive_grid_add(x_subdivisions=n, y_subdivisions=n, size=2.0)
    return bpy.context.active_object


clear()
o = grid(1581)
print("grade: %d vértices, %d faces" % (len(o.data.vertices), len(o.data.polygons)))
t0 = time.perf_counter()
bpy.ops.object.mode_set(mode="SCULPT")
t1 = time.perf_counter()
bpy.ops.object.mode_set(mode="OBJECT")
t2 = time.perf_counter()
print("entrar no Modo Sculpt: %.1f ms, sair: %.1f ms" % ((t1 - t0) * 1e3, (t2 - t1) * 1e3))

clear()
bpy.ops.mesh.primitive_uv_sphere_add(segments=1024, ring_count=512, radius=1.0)
sphere = bpy.context.active_object
for vs in (0.01, 0.004):
    bpy.ops.object.duplicate()
    d = bpy.context.active_object
    d.data.remesh_voxel_size = vs
    d.data.use_remesh_preserve_volume = True
    t0 = time.perf_counter()
    bpy.ops.object.voxel_remesh()
    t1 = time.perf_counter()
    print("voxel remesh %.3f de uma esfera de %d faces: %d faces em %.0f ms" % (vs, len(sphere.data.polygons), len(d.data.polygons),
                                                                               (t1 - t0) * 1e3))
    bpy.ops.object.delete()
    sphere.select_set(True)
    bpy.context.view_layer.objects.active = sphere

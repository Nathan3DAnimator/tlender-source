# Blender's import/export times for the files of "tlender_tests obj-bench | ply-bench | stl-bench" (best of 3).
#
#   blender -b --factory-startup --python tools/obj_bench.py -- <folder>
#
# For every .obj/.ply/.stl in the folder: the import with Blender's defaults, then the export of the imported object with
# the defaults of the same format (to <folder>/blender_out.<ext>).
import os
import sys
import time

import bpy


def clear():
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    for coll in (bpy.data.meshes, bpy.data.materials):
        for d in list(coll):
            coll.remove(d)


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    folder = os.path.abspath(argv[0])
    for name in sorted(os.listdir(folder)):
        ext = os.path.splitext(name)[1].lower()
        if ext not in (".obj", ".ply", ".stl") or name.startswith("blender_out"):
            continue
        path = os.path.join(folder, name)
        imp = {".obj": bpy.ops.wm.obj_import, ".ply": bpy.ops.wm.ply_import, ".stl": bpy.ops.wm.stl_import}[ext]
        exp = {".obj": bpy.ops.wm.obj_export, ".ply": bpy.ops.wm.ply_export, ".stl": bpy.ops.wm.stl_export}[ext]
        best_i = best_e = 1e9
        for _ in range(3):
            clear()
            t = time.perf_counter()
            imp(filepath=path)
            best_i = min(best_i, time.perf_counter() - t)
        out = os.path.join(folder, "blender_out" + ext)
        for _ in range(3):
            t = time.perf_counter()
            exp(filepath=out)
            best_e = min(best_e, time.perf_counter() - t)
        me = bpy.data.objects[0].data
        print("BENCH %s: importar %.0f ms, exportar %.0f ms (Blender %s, %d vértices, %d faces)" % (
            name, best_i * 1000, best_e * 1000, bpy.app.version_string, len(me.vertices), len(me.polygons)))
        clear()
        os.remove(out)
        if ext == ".obj" and os.path.exists(os.path.join(folder, "blender_out.mtl")):
            os.remove(os.path.join(folder, "blender_out.mtl"))


main()

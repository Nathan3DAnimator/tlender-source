# Times Blender's glTF importer and exporter on a file (the one `tlender_tests gltf-bench` writes, gltf_bench.glb):
#
#   blender -b --factory-startup --python tools/gltf_bench.py -- <file.glb>
#
# Import: the file into an empty scene (defaults). Export: that scene back to a .glb (defaults, animation sampled).
import os
import sys
import tempfile
import time

import bpy


def main():
    path = os.path.abspath(sys.argv[sys.argv.index("--") + 1])
    for run in range(3):
        bpy.ops.wm.read_factory_settings(use_empty=True)
        t0 = time.perf_counter()
        bpy.ops.import_scene.gltf(filepath=path)
        t1 = time.perf_counter()
        out = os.path.join(tempfile.gettempdir(), "tlender_gltf_bench_blender.glb")
        t2 = time.perf_counter()
        bpy.ops.export_scene.gltf(filepath=out)
        t3 = time.perf_counter()
        print("GLTF_BENCH %s: importar %.0f ms, exportar %.0f ms (%.1f MB)" %
              (bpy.app.version_string, (t1 - t0) * 1000, (t3 - t2) * 1000, os.path.getsize(out) / 1048576))
        os.remove(out)


main()

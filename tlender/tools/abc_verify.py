# Opens an Alembic file written by Tlender's exporter in Blender (File > Import > Alembic) and compares what Blender
# sees with what Tlender expected (the JSON `tlender_tests abc-export <folder>` writes next to each file): objects,
# types, parents, camera lenses, face counts, and at every frame of the JSON the world matrices and the evaluated
# vertices in world space (the Mesh Sequence Cache of deformed meshes included).
#
#   blender -b --factory-startup --python tools/abc_verify.py -- <file.abc> <expected.json>
#   powershell -File tools/abc_verify_all.ps1 -Folder <folder>     (every file in every installed Blender)
#
# Prints "ABC_VERIFY OK <checks>" or "ABC_VERIFY FAIL <failures>/<checks>" with one line per failure.
import json
import sys
import traceback

import bpy

failures = []
checks = [0]


def check(cond, msg):
    checks[0] += 1
    if not cond:
        failures.append(msg)


def main():
    argv = sys.argv[sys.argv.index("--") + 1:]
    abc, expected = argv[0], argv[1]
    with open(expected) as f:
        want = json.load(f)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    # Blender turns sample times into frames with the scene's rate
    fps = want.get("fps", 24)
    sc.render.fps = int(round(fps))
    sc.render.fps_base = sc.render.fps / fps
    bpy.ops.wm.alembic_import(filepath=abc)
    objs = want["objects"]
    check(len(sc.objects) == len(objs), "objetos: %d, esperados %d" % (len(sc.objects), len(objs)))
    for name, w in objs.items():
        ob = sc.objects.get(name)
        check(ob is not None, "objeto %s ausente" % name)
        if ob is None:
            continue
        check(ob.type == w["type"], "%s: tipo %s, esperado %s" % (name, ob.type, w["type"]))
        par = ob.parent.name if ob.parent else ""
        check(par == w["parent"], "%s: pai %r, esperado %r" % (name, par, w["parent"]))
        if ob.type == "CAMERA":
            lens = ob.data.lens * 36.0 / ob.data.sensor_width
            check(abs(lens - w["lens"]) < 1e-3, "%s: lente %g, esperada %g" % (name, lens, w["lens"]))
        if ob.type == "MESH" and "faces" in w:
            check(len(ob.data.polygons) == w["faces"], "%s: %d faces, esperadas %d" % (name, len(ob.data.polygons), w["faces"]))
    worst_m, worst_v = 0.0, 0.0
    for fd in want["frame_data"]:
        sc.frame_set(fd["frame"])
        dg = bpy.context.evaluated_depsgraph_get()
        for name, w in fd["objects"].items():
            ob = sc.objects.get(name)
            if ob is None:
                continue
            mw = [v for col in ob.matrix_world.transposed() for v in col]
            d = max(abs(a - b) for a, b in zip(mw, w["world"]))
            worst_m = max(worst_m, d)
            if d > 1e-4:
                failures.append("%s quadro %d: matriz %.3g" % (name, fd["frame"], d))
            if "verts" not in w or ob.type != "MESH":
                continue
            ev = ob.evaluated_get(dg)
            me = ev.to_mesh()
            mw = ob.matrix_world
            got = [c for v in me.vertices for c in (mw @ v.co)]
            ev.to_mesh_clear()
            ok = len(got) == len(w["verts"])
            check(ok, "%s quadro %d: %d vértices, esperados %d" % (name, fd["frame"], len(got) // 3, len(w["verts"]) // 3))
            if ok and got:
                dv = max(abs(a - b) for a, b in zip(got, w["verts"]))
                worst_v = max(worst_v, dv)
                if dv > 2e-4:
                    failures.append("%s quadro %d: vértices %.3g" % (name, fd["frame"], dv))
    checks[0] += 2
    return worst_m, worst_v


try:
    wm, wv = main()
    if failures:
        print("ABC_VERIFY FAIL %d/%d (matrizes %.2g, vértices %.2g)" % (len(failures), checks[0], wm, wv))
        for f in failures[:20]:
            print("  " + f)
    else:
        print("ABC_VERIFY OK %d (matrizes %.2g, vértices %.2g)" % (checks[0], wm, wv))
except Exception:
    traceback.print_exc()
    print("ABC_VERIFY FAIL exceção")

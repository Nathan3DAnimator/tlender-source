# Opens .blend files Tlender exported from tests/data/curve/curves_v501.blend (tlender_tests curve with
# TLENDER_CURVE_KEEP=1 leaves tlender_test_curves_<version>.blend in the current folder) and compares every curve
# object's evaluated mesh with the one of the original file, both evaluated by this Blender.
#
#   blender -b --factory-startup --python tools/curve_export_verify.py -- <original.blend> <exported.blend>...
#
# Prints one line per file and "FAIL" lines for what differs.
import sys

import bpy


def evaluated(path):
    bpy.ops.wm.open_mainfile(filepath=path, load_ui=False)
    dg = bpy.context.evaluated_depsgraph_get()
    out = {}
    for ob in bpy.data.objects:
        if ob.type != 'CURVE':
            continue
        oe = ob.evaluated_get(dg)
        me = oe.to_mesh()
        mw = ob.matrix_world
        out[ob.name] = ([tuple(mw @ v.co) for v in me.vertices], len(me.polygons), len(ob.data.splines),
                        [m.name if m else "" for m in ob.data.materials])
        oe.to_mesh_clear()
    return out


args = sys.argv[sys.argv.index("--") + 1:]
ref = evaluated(args[0])
failed = 0
for path in args[1:]:
    got = evaluated(path)
    bad = []
    for name, (verts, faces, splines, mats) in ref.items():
        if name not in got:
            bad.append("%s: missing" % name)
            continue
        v2, f2, s2, m2 = got[name]
        if len(v2) != len(verts) or f2 != faces or s2 != splines or m2 != mats:
            bad.append("%s: %d verts %d faces %d splines %s (original %d %d %d %s)" % (name, len(v2), f2, s2, m2, len(verts),
                                                                                       faces, splines, mats))
            continue
        worst = max((max(abs(a - b) for a, b in zip(p, q)) for p, q in zip(verts, v2)), default=0.0)
        if worst > 1e-5:
            bad.append("%s: vertices differ by %.3g" % (name, worst))
    print("%s %s: %d curves" % ("OK  " if not bad else "FAIL", path, len(got)))
    for b in bad:
        print("  FAIL", b)
    failed += bool(bad)
print("%d of %d files failed" % (failed, len(args) - 1))

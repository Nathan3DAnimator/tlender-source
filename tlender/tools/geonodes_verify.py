# Opens a .blend the Tlender exported (tlender_tests geonodes writes tlender_test_geonodes_export.blend) in Blender,
# evaluates the reference graphs' objects (gr01_... to gr10_...) and compares them with the reference numbers
# (tools/geonodes_ref.py): plan item M2e, the trip Tlender -> .blend -> Blender.
#
#   blender -b --factory-startup <exported.blend> --python tools/geonodes_verify.py -- tests/data/geonodes/geonodes_ref.txt
#
# Prints one line per graph and "geonodes_verify: N de 10".
import bpy
import sys

ref_path = sys.argv[sys.argv.index("--") + 1]
ref = {}
for line in open(ref_path):
    if line.startswith("#") or not line.strip():
        continue
    p = line.split()
    ref[p[0]] = [int(x) for x in p[1:4]] + [float(x) for x in p[4:]]

dg = bpy.context.evaluated_depsgraph_get()
dg.update()
ok_count = 0
for name, r in sorted(ref.items()):
    ob = bpy.data.objects.get(name)
    if ob is None:
        print("FALTA", name)
        continue
    m = ob.evaluated_get(dg).to_mesh()
    m.calc_loop_triangles()
    nv = len(m.vertices)
    co = [v.co.copy() for v in m.vertices]
    bmin = [min(c[k] for c in co) for k in range(3)] if nv else [0, 0, 0]
    bmax = [max(c[k] for c in co) for k in range(3)] if nv else [0, 0, 0]
    cen = [sum(c[k] for c in co) / nv for k in range(3)] if nv else [0, 0, 0]
    area = sum(p.area for p in m.polygons)
    vol = 0.0
    for t in m.loop_triangles:
        a, b, c = (m.vertices[t.vertices[k]].co for k in range(3))
        vol += a.dot(b.cross(c)) / 6.0
    attr = 0.0
    if "dist" in m.attributes:
        vals = [d.value for d in m.attributes["dist"].data]
        attr = sum(vals) / len(vals) if vals else 0.0
    got = [nv, len(m.edges), len(m.polygons)] + bmin + bmax + cen + [area, abs(vol), attr]
    boolean = name.startswith("gr05")
    good = boolean or got[0:3] == r[0:3]
    for k in range(3, 9):
        good = good and abs(got[k] - r[k]) < 1e-4
    for k in range(9, 12):
        good = good and (boolean or abs(got[k] - r[k]) < 1e-4)
    for k in (12, 13):
        good = good and abs(got[k] - r[k]) <= (1e-3 if boolean else 1e-4) * (1 + abs(r[k]))
    good = good and abs(got[14] - r[14]) < 1e-4
    ok_count += good
    print("%s %s: %d/%d/%d area %.5f volume %.5f (Blender's own: %d/%d/%d %.5f %.5f)" % (
        "OK    " if good else "ERRADO", name, got[0], got[1], got[2], got[12], got[13], r[0], r[1], r[2], r[12], r[13]))
    ob.evaluated_get(dg).to_mesh_clear()
print("geonodes_verify: %d de %d" % (ok_count, len(ref)))

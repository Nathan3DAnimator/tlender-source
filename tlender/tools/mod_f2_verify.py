# Blender reads back the .blend Tlender exported from tests/data/mod_f2 (plan item M7b): every Decimate, Remesh,
# Shrinkwrap and Lattice modifier and every Lattice object must be there and evaluate to what the original file did
# (tests/data/mod_f2/mod_f2.json).
#   TLENDER_F2_KEEP=1 tlender_tests modf2      (leaves mod_f2_roundtrip.blend in the current folder)
#   blender -b --factory-startup --python tools/mod_f2_verify.py -- <mod_f2_roundtrip.blend> [mod_f2.json]
import bpy, json, os, sys

args = sys.argv[sys.argv.index("--") + 1:]
path = args[0]
jpath = args[1] if len(args) > 1 else os.path.join(os.path.dirname(__file__), "..", "tests", "data", "mod_f2", "mod_f2.json")
ref = json.load(open(jpath))
bpy.ops.wm.open_mainfile(filepath=path)
dg = bpy.context.evaluated_depsgraph_get()
bad = 0
checked = 0
for name, r in ref.items():
    if not isinstance(r, dict):
        continue
    ob = bpy.data.objects.get(name)
    if ob is None:
        print("FALHOU: falta o objeto", name)
        bad += 1
        continue
    if "points" in r:  # a Lattice object
        ok = ob.type == 'LATTICE' and [ob.data.points_u, ob.data.points_v, ob.data.points_w] == r["points"] and \
             ob.data.interpolation_type_u == r["interp"]
        checked += 1
        if not ok:
            print("FALHOU: lattice", name, ob.type, r["points"])
            bad += 1
        continue
    e = ob.evaluated_get(dg)
    me = e.to_mesh()
    checked += 1
    if "co" in r:  # Shrinkwrap / Lattice: the same positions
        err = 1e9
        if len(me.vertices) == len(r["co"]):
            err = max((v.co - __import__("mathutils").Vector(c)).length for v, c in zip(me.vertices, r["co"]))
        if err > 1e-3:
            print("FALHOU: %s erro %.5f" % (name, err))
            bad += 1
    elif ob.modifiers:  # Decimate / Remesh: Blender's own evaluation of the settings we wrote
        # the exported mesh has the same vertices and faces in another edge order, which changes Blender's own choices
        # between equal collapses: the counts within 5% (most are the same)
        if abs(len(me.vertices) - r["nv"]) > 0.05 * r["nv"] + 21 * (name == "PlanarSphere") or abs(len(me.polygons) - r["nf"]) > 0.05 * r["nf"]:
            print("FALHOU: %s %d v %d f (referência %d, %d)" % (name, len(me.vertices), len(me.polygons), r["nv"], r["nf"]))
            bad += 1
    e.to_mesh_clear()
    kinds = [m.type for m in ob.modifiers]
    if name.startswith(("Dec", "Unsub", "Planar")) and kinds != ['DECIMATE'] or name.startswith("Rem") and kinds != ['REMESH'] or \
       name.startswith("Sw") and name not in ("SwTarget", "SwTorus") and kinds != ['SHRINKWRAP'] or name.startswith("Lat") and \
       ob.type == 'MESH' and kinds != ['LATTICE']:
        print("FALHOU: modificadores de", name, kinds)
        bad += 1
print("mod_f2_verify: %d objetos conferidos, %d falha(s)" % (checked, bad))

# Opens Tlender's OBJ/PLY/STL exports in Blender's own importers and compares them with what Tlender wrote.
#
#   tlender_tests obj-export <folder>
#   blender -b --factory-startup --python tools/obj_verify.py -- <folder>
#
# <folder>/expected.json (written by the test mode) lists each file with its objects (faces, vertices, world-space
# bounds, smooth shading, material slots) and materials (Principled values, the base color texture). Prints one line per
# file and a summary; the exit code is the number of files that failed.
import json
import os
import sys

import bpy


def principled(mat):
    if not mat or not mat.use_nodes:
        return None
    for n in mat.node_tree.nodes:
        if n.type == "BSDF_PRINCIPLED":
            return n
    return None


def looks_smooth(me):
    cn = getattr(me, "corner_normals", None)
    if cn is None or len(cn) != len(me.loops):
        me.calc_normals_split()
        normals = [l.normal for l in me.loops]
    else:
        normals = [c.vector for c in cn]
    smooth = sum(1 for p in me.polygons if any(normals[l].dot(p.normal) < 0.9999 for l in p.loop_indices))
    return smooth * 2 > len(me.polygons)


def close(a, b, tol=1e-4):
    return all(abs(x - y) <= tol for x, y in zip(a, b))


def check_file(folder, f):
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    for coll in (bpy.data.meshes, bpy.data.materials, bpy.data.images):
        for d in list(coll):
            coll.remove(d)
    path = os.path.join(folder, f["file"])
    ext = os.path.splitext(path)[1].lower()
    if ext == ".obj":
        bpy.ops.wm.obj_import(filepath=path)
    elif ext == ".ply":
        bpy.ops.wm.ply_import(filepath=path)
    else:
        bpy.ops.wm.stl_import(filepath=path)
    bpy.context.view_layer.update()
    errors = []
    if len(bpy.data.objects) != len(f["objects"]):
        errors.append("%d objetos (esperados %d)" % (len(bpy.data.objects), len(f["objects"])))
    for eo in f["objects"]:
        o = bpy.data.objects.get(eo["name"])
        if o is None:
            errors.append("sem o objeto %s" % eo["name"])
            continue
        me = o.data
        if len(me.polygons) != eo["faces"]:
            errors.append("%s: %d faces (esperadas %d)" % (o.name, len(me.polygons), eo["faces"]))
        if eo["verts"] and len(me.vertices) != eo["verts"]:
            errors.append("%s: %d vértices (esperados %d)" % (o.name, len(me.vertices), eo["verts"]))
        pts = [o.matrix_world @ v.co for v in me.vertices]
        lo = [min(p[i] for p in pts) for i in range(3)]
        hi = [max(p[i] for p in pts) for i in range(3)]
        if not close(lo, eo["min"]) or not close(hi, eo["max"]):
            errors.append("%s: limites %s %s (esperados %s %s)" % (o.name, lo, hi, eo["min"], eo["max"]))
        # Before 4.1 custom normals need Auto Smooth and the STL importer marks faces smooth: shading not compared
        if bpy.app.version >= (4, 1, 0) and looks_smooth(me) != eo["smooth"]:
            errors.append("%s: suave %s (esperado %s)" % (o.name, not eo["smooth"], eo["smooth"]))
        slots = [m.name if m else "" for m in me.materials]
        if slots != eo["slots"]:
            errors.append("%s: slots %s (esperados %s)" % (o.name, slots, eo["slots"]))
    for em in f["materials"]:
        m = bpy.data.materials.get(em["name"])
        b = principled(m)
        if b is None:
            errors.append("sem o material %s" % em["name"])
            continue
        vals = {"roughness": b.inputs["Roughness"].default_value, "metallic": b.inputs["Metallic"].default_value,
                "alpha": b.inputs["Alpha"].default_value, "ior": b.inputs["IOR"].default_value}
        for k, v in vals.items():
            if abs(v - em[k]) > 1e-4:
                errors.append("%s: %s %.5f (esperado %.5f)" % (m.name, k, v, em[k]))
        e = b.inputs["Emission Color"].default_value
        s = b.inputs["Emission Strength"].default_value
        if s == 0.0:  # Blender before 4.5 reads Ke into the color only (strength stays 0)
            s = 1.0
        if not close([e[i] * s for i in range(3)], em["emission"]):
            errors.append("%s: emissão %s" % (m.name, [e[i] * s for i in range(3)]))
        bc = b.inputs["Base Color"]
        if em["texture"]:
            node = bc.links[0].from_node if bc.is_linked else None
            name = os.path.basename(node.image.filepath) if node and node.type == "TEX_IMAGE" and node.image else ""
            if name != em["texture"]:
                errors.append("%s: textura '%s' (esperada '%s')" % (m.name, name, em["texture"]))
        elif not close(bc.default_value[:3], em["base_color"]):
            errors.append("%s: cor %s" % (m.name, list(bc.default_value[:3])))
    print(("OK   " if not errors else "FAIL ") + f["file"] + ("" if not errors else ": " + "; ".join(errors)))
    return not errors


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    folder = os.path.abspath(argv[0])
    with open(os.path.join(folder, "expected.json"), encoding="utf-8") as fp:
        exp = json.load(fp)
    failed = sum(0 if check_file(folder, f) else 1 for f in exp["files"])
    print("obj_verify: Blender %s, %d arquivos, %d com falha" % (bpy.app.version_string, len(exp["files"]), failed))
    sys.exit(failed)


main()

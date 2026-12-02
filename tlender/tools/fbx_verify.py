# Checks an FBX written by Tlender (tlender_tests fbx-export <folder>) in Blender: imports it with Blender's FBX
# importer and compares with the JSON Tlender wrote next to it: objects and types, meshes (counts, material slots),
# cameras, lights, bones (heads, rest matrices), and on each sample frame the world matrices, the bone poses and the
# skinned vertices (world space). Prints one "FBX_VERIFY OK|FAIL ..." line and the differences.
#
#   blender -b --factory-startup --python tools/fbx_verify.py -- <file.fbx> <file.json>
import json
import os
import sys

import bpy
from mathutils import Matrix


def patch_light_import():
    """Blender 5.1's importer stops on every light (lamp.cycles.cast_shadow is gone): the same without that line."""
    import importlib
    try:
        mod = importlib.import_module("io_scene_fbx.import_fbx")
    except ImportError:
        return
    probe = bpy.data.lights.new("probe", "POINT")
    ok = not hasattr(probe, "cycles") or hasattr(probe.cycles, "cast_shadow")
    bpy.data.lights.remove(probe)
    if ok:
        return
    orig = mod.blen_read_light

    def read_light(fbx_tmpl, fbx_obj, settings):
        try:
            return orig(fbx_tmpl, fbx_obj, settings)
        except AttributeError:
            name = mod.elem_name_ensure_class(fbx_obj, b'NodeAttribute')
            return [la for la in bpy.data.lights if la.name.startswith(name)][-1]
    mod.blen_read_light = read_light


def mat_diff(m, rows):
    return max(abs(m[r][c] - rows[r * 4 + c]) for r in range(3) for c in range(4))


def main():
    argv = sys.argv[sys.argv.index("--") + 1:]
    fbx, jpath = argv[0], argv[1]
    exp = json.load(open(jpath, encoding="utf-8"))
    bpy.ops.wm.read_factory_settings(use_empty=True)
    patch_light_import()
    bpy.ops.import_scene.fbx(filepath=os.path.abspath(fbx))
    sc = bpy.context.scene
    tol = 5e-4 if exp["strict"] else 3e-3
    issues = []
    types = {"MESH": "MESH", "CAMERA": "CAMERA", "LIGHT": "LIGHT", "ARMATURE": "ARMATURE", "EMPTY": "EMPTY"}
    nbones = 0
    for o in exp["objects"]:
        ob = bpy.data.objects.get(o["name"])
        if ob is None:
            issues.append("objeto %s ausente" % o["name"])
            continue
        if ob.type != types[o["type"]]:
            issues.append("%s: tipo %s (esperado %s)" % (ob.name, ob.type, o["type"]))
            continue
        if o["type"] == "MESH":
            me = ob.data
            if len(me.vertices) != o["verts"] or len(me.polygons) != o["faces"]:
                issues.append("%s: %d vértices / %d faces (esperado %d / %d)" % (ob.name, len(me.vertices),
                                                                             len(me.polygons), o["verts"], o["faces"]))
            slots = [s.material.name if s.material else "" for s in ob.material_slots]
            want = []
            for m in o["materials"]:  # the FBX lists each material once
                if m and m not in want:
                    want.append(m)
            if slots != want:
                issues.append("%s: materiais %s (esperado %s)" % (ob.name, slots, want))
            if o["skinned"] and not any(m.type == "ARMATURE" and m.object for m in ob.modifiers):
                issues.append("%s: sem modificador Armature" % ob.name)
        elif o["type"] == "CAMERA":
            lens36 = ob.data.lens * 36.0 / ob.data.sensor_width
            if abs(lens36 - o["lens36"]) > 1e-3:
                issues.append("%s: lente %.4f (esperado %.4f)" % (ob.name, lens36, o["lens36"]))
        elif o["type"] == "LIGHT":
            la = ob.data
            energy = la.energy * (2.0 ** getattr(la, "exposure", 0.0))
            if la.type != o["light"] or abs(energy - o["energy"]) > 1e-3 * max(1.0, o["energy"]) or \
                    max(abs(a - b) for a, b in zip(la.color, o["color"])) > 1e-5:
                issues.append("%s: luz %s %.4g W (esperado %s %.4g W)" % (ob.name, la.type, energy, o["light"], o["energy"]))
            if o["light"] == "SPOT" and (abs(la.spot_size - o["spot_size"]) > 1e-4 or
                                         abs(la.spot_blend - o["spot_blend"]) > 1e-4):
                issues.append("%s: cone %.4f / %.4f" % (ob.name, la.spot_size, la.spot_blend))
        elif o["type"] == "ARMATURE":
            bones = ob.data.bones
            for b in o["bones"]:
                nbones += 1
                bb = bones.get(b["name"])
                if bb is None:
                    issues.append("%s: osso %s ausente" % (ob.name, b["name"]))
                    continue
                par = bb.parent.name if bb.parent else ""
                if par != b["parent"]:
                    issues.append("%s: osso %s com pai %s (esperado %s)" % (ob.name, bb.name, par, b["parent"]))
                d = max(abs(x - y) for x, y in zip(bb.head_local, b["head"]))
                dm = mat_diff(bb.matrix_local, b["rest"])
                if d > 1e-4 or dm > 1e-4:
                    issues.append("%s: osso %s: cabeça %.2g, repouso %.2g" % (ob.name, bb.name, d, dm))
    worst_w = worst_p = worst_v = 0.0
    where_w = where_p = where_v = ""
    for smp in exp["samples"]:
        f = smp["frame"]
        sc.frame_set(f)
        dg = bpy.context.evaluated_depsgraph_get()
        for name, rows in smp["world"].items():
            ob = bpy.data.objects.get(name)
            if ob is None:
                continue
            d = mat_diff(ob.matrix_world, rows)
            if d > worst_w:
                worst_w, where_w = d, "%s q%d" % (name, f)
        for key, rows in smp["pose"].items():
            obn, bn = key.split(":", 1)
            ob = bpy.data.objects.get(obn)
            pb = ob.pose.bones.get(bn) if ob and ob.pose else None
            if pb is None:
                continue
            d = mat_diff(pb.matrix, rows)
            if d > worst_p:
                worst_p, where_p = d, "%s q%d" % (key, f)
        for name, vd in smp["verts"].items():
            o = next((x for x in exp["objects"] if x["name"] == name), None)
            if o is None or o.get("bbones"):
                continue  # B-Bones: FBX has plain bones
            ob = bpy.data.objects.get(name)
            if ob is None:
                continue
            ev = ob.evaluated_get(dg)
            me = ev.to_mesh()
            mw = ob.matrix_world
            co = vd["co"]
            step = vd["step"]
            for k in range(len(co) // 3):
                v = k * step
                if v >= len(me.vertices):
                    break
                p = mw @ me.vertices[v].co
                d = max(abs(p[i] - co[k * 3 + i]) for i in range(3))
                if d > worst_v:
                    worst_v, where_v = d, "%s v%d q%d" % (name, v, f)
            ev.to_mesh_clear()
    if worst_w > tol:
        issues.append("matrizes do mundo: %.3g em %s" % (worst_w, where_w))
    if worst_p > tol:
        issues.append("poses dos ossos: %.3g em %s" % (worst_p, where_p))
    if worst_v > max(tol, 1e-3):
        issues.append("vértices deformados: %.3g em %s" % (worst_v, where_v))
    summary = "objetos %d, ossos %d, mundo %.2g, poses %.2g, vértices %.2g" % (len(exp["objects"]), nbones, worst_w,
                                                                              worst_p, worst_v)
    print("FBX_VERIFY %s %s" % ("FAIL" if issues else "OK", summary))
    for i in issues[:25]:
        print("   - " + i)


main()

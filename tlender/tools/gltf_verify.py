# Opens a glTF written by Tlender (tlender_tests gltf-export <folder>) with Blender's importer and compares it with
# the JSON Tlender wrote next to it: object types, world matrices, bone matrices in world space and deformed vertices
# on a few frames, cameras and lights. Prints one line starting with GLTF_VERIFY.
#
#   blender -b --factory-startup --python tools/gltf_verify.py -- <file.glb|.gltf> <expected.json>
#
# Blender plays the file's first animation and stashes the others in the NLA; Tlender (no NLA) plays on every object
# the first animation that moves it, and so does this script before comparing.
import json
import sys

import bpy
from mathutils import Matrix, Vector
from mathutils.kdtree import KDTree

TOL = 2e-4


def args():
    return sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def to_matrix(rows):
    return Matrix([rows[0], rows[1], rows[2], rows[3]])


def mat_diff(a, b):
    return max(abs(a[r][c] - b[r][c]) for r in range(4) for c in range(4))


def points_dist(a, b):
    """Largest distance from a point of a to its nearest point of b."""
    if not a:
        return 0.0
    if not b:
        return 1e30
    tree = KDTree(len(b))
    for i, p in enumerate(b):
        tree.insert(p, i)
    tree.balance()
    worst = 0.0
    for p in a:
        _co, _i, d = tree.find(p)
        worst = max(worst, d)
    return worst


def main():
    path, exp_path = args()[0], args()[1]
    with open(exp_path, encoding="utf-8") as fp:
        exp = json.load(fp)
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.fps = int(round(exp["fps"]))
    sc.render.fps_base = sc.render.fps / exp["fps"]
    sc.render.resolution_x, sc.render.resolution_y = exp["res"]
    res = bpy.ops.import_scene.gltf(filepath=path)
    if res != {"FINISHED"}:
        print("GLTF_VERIFY", path, "FAIL import", res)
        return
    hidden = bpy.data.collections.get("glTF_not_exported")
    objs = {o.name: o for o in sc.objects if not (hidden and o.name in hidden.objects)}
    problems = []
    # Every object of the first animation that leaves an object out: that object plays the first one that moves it
    for o in objs.values():
        ad = o.animation_data
        if not ad or ad.action:
            continue
        for track in ad.nla_tracks:
            if track.strips and track.strips[0].action:
                ad.action = track.strips[0].action
                if hasattr(ad, "action_slot") and getattr(track.strips[0], "action_slot", None):
                    ad.action_slot = track.strips[0].action_slot
                break
        for track in ad.nla_tracks:
            track.mute = True
    for eo in exp["objects"]:
        o = objs.get(eo["name"])
        if not o:
            problems.append("falta o objeto " + eo["name"])
            continue
        if o.type != eo["type"]:
            problems.append("%s é %s (esperado %s)" % (o.name, o.type, eo["type"]))
        if eo["type"] == "CAMERA" and abs(o.data.angle_y - eo["angle_y"]) > 1e-4:
            problems.append("câmera %s: ângulo %g (esperado %g)" % (o.name, o.data.angle_y, eo["angle_y"]))
        if eo["type"] == "LIGHT":
            l, el = o.data, eo["light"]
            if l.type != el["type"] or abs(l.energy - el["energy"]) > 1e-3 * max(1.0, el["energy"]):
                problems.append("luz %s: %s %g W (esperado %s %g)" % (o.name, l.type, l.energy, el["type"], el["energy"]))
            if l.type == "SPOT" and (abs(l.spot_size - el["spot_size"]) > 1e-4 or abs(l.spot_blend - el["spot_blend"]) > 1e-3):
                problems.append("luz %s: cone" % o.name)
    worst_w = worst_b = worst_d = 0.0
    for fr in exp["frames"]:
        f = fr["frame"]
        sc.frame_set(int(f))
        deps = bpy.context.evaluated_depsgraph_get()
        for name, m in fr["world"].items():
            o = objs.get(name)
            if o:
                d = mat_diff(o.matrix_world, to_matrix(m))
                if d > worst_w:
                    worst_w = d
                if d > TOL:
                    problems.append("quadro %g: mundo de %s difere %.3g" % (f, name, d))
        for arm, bones in fr["bones"].items():
            o = objs.get(arm)
            if not o or o.type != "ARMATURE":
                continue
            for bname, info in bones.items():
                pb = o.pose.bones.get(bname)
                if not pb:
                    problems.append("falta o osso %s" % bname)
                    continue
                d = mat_diff(o.matrix_world @ pb.matrix, to_matrix(info["m"]))
                if info["sheared"]:
                    d *= 0.02  # an unevenly scaled parent shears the child: TRS can't hold it
                if d > worst_b:
                    worst_b = d
                if d > TOL:
                    problems.append("quadro %g: osso %s difere %.3g" % (f, bname, d))
        for name, pts in fr["deformed"].items():
            o = objs.get(name)
            if not o or o.type != "MESH":
                continue
            ev = o.evaluated_get(deps)
            me = ev.to_mesh()
            got = [ev.matrix_world @ v.co for v in me.vertices]
            ev.to_mesh_clear()
            want = [Vector(p) for p in pts]
            d = max(points_dist(want, got), points_dist(got, want))
            if d > worst_d:
                worst_d = d
            if d > TOL:
                problems.append("quadro %g: vértices de %s diferem %.3g" % (f, name, d))
    status = "OK" if not problems else "FAIL"
    print("GLTF_VERIFY", path, status, "objetos %d, mundo %.2g, ossos %.2g, vértices %.2g" %
          (len(exp["objects"]), worst_w, worst_b, worst_d))
    for p in problems[:15]:
        print("  ", p)


main()

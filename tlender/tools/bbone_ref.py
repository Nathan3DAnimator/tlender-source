# Reference values of Blender's Bendy Bones (B-Bones) for tlender_tests bbone (tests/test_bbone.c).
#
#   blender -b --factory-startup --python tools/bbone_ref.py -- tests/bbone_ref.inc
#
# Builds a few rigs (curves, rolls, ease, scale, custom handles, non-uniform scale, curved vertex mapping), then
# writes for every case: the bones with their B-Bone settings and pose, the joint matrices of every B-Bone in rest
# and pose (PoseBone.bbone_segment_matrix, bone space), the segment index / blend of sample points
# (PoseBone.bbone_segment_index) and a weighted mesh with its vertices deformed by the Armature modifier.
import math
import random
import sys

import bpy
from mathutils import Quaternion, Vector

FIELDS = ("curveinx", "curveinz", "curveoutx", "curveoutz", "rollin", "rollout", "easein", "easeout")
HTYPES = {"AUTO": 0, "ABSOLUTE": 1, "RELATIVE": 2, "TANGENT": 3}


def bone(name, head, tail, roll=0.0, parent=None, connected=False, segments=1, mapping="STRAIGHT", rest=None,
         pose=None, handles=(None, None), loc=(0, 0, 0), quat=(1, 0, 0, 0), scale=(1, 1, 1), endroll=False,
         scale_easing=False, deform=True):
    return dict(name=name, head=head, tail=tail, roll=roll, parent=parent, connected=connected, segments=segments,
                mapping=mapping, rest=rest or {}, pose=pose or {}, handles=handles, loc=loc, quat=quat,
                scale=scale, endroll=endroll, scale_easing=scale_easing, deform=deform)


def axis_quat(axis, deg):
    return tuple(Quaternion(Vector(axis).normalized(), math.radians(deg)))


CASES = [
    ("single", [
        bone("B", (0, 0, 0), (0.3, 0.2, 2.0), roll=0.4, segments=6,
             rest=dict(curveinx=0.3, curveinz=-0.2, curveoutx=-0.1, curveoutz=0.25, rollin=0.2, rollout=-0.3,
                       easein=1.2, easeout=0.8, scalein=(1.1, 1.3, 0.9), scaleout=(0.8, 0.7, 1.2)),
             pose=dict(curveinx=-0.2, curveinz=0.4, curveoutx=0.35, curveoutz=-0.15, rollin=0.5, rollout=0.9,
                       easein=0.4, easeout=-0.3, scalein=(1.2, 0.9, 1.1), scaleout=(0.9, 1.4, 0.8)),
             loc=(0.1, -0.2, 0.05), quat=axis_quat((1, 0.3, 0.2), 25), scale=(1.1, 1.1, 1.1)),
    ]),
    ("chain", [
        bone("root", (0, 0, 0), (0, 0, 1), roll=0.2, quat=axis_quat((0, 1, 0), 10)),
        bone("b1", (0, 0, 1), (0.2, 0.1, 2.2), roll=-0.3, parent="root", connected=True, segments=5,
             quat=axis_quat((1, 0, 0), 30)),
        bone("b2", (0.2, 0.1, 2.2), (0.1, 0.5, 3.1), roll=0.6, parent="b1", connected=True, segments=4,
             pose=dict(curveinx=0.1, rollout=0.4), quat=axis_quat((0, 0, 1), -40), scale=(1, 1.3, 1)),
        bone("b3", (0.1, 0.5, 3.1), (0.0, 0.4, 4.0), parent="b2", connected=True, segments=3,
             rest=dict(easein=1.5), quat=axis_quat((1, 1, 0), 35)),
        bone("tip", (0.0, 0.4, 4.0), (0.0, 0.4, 4.6), roll=1.0, parent="b3", connected=True,
             quat=axis_quat((0, 1, 1), 50)),
    ]),
    ("handles", [
        bone("hA", (-0.5, 0, -0.5), (-0.5, 0.2, 0.3), roll=0.3, segments=3, rest=dict(rollout=0.35),
             pose=dict(rollout=0.25), loc=(0.2, 0.1, -0.1), quat=axis_quat((1, 0, 1), 30), scale=(1.3, 0.8, 1.1)),
        bone("hB", (0.4, 0.3, 2.6), (0.9, 0.3, 3.2), roll=-0.2, loc=(0.1, 0.3, 0.2), quat=axis_quat((0, 1, 0), -25),
             scale=(0.7, 1.5, 1.2)),
        bone("main", (0, 0, 0), (0.2, 0.1, 2.5), roll=0.1, segments=8,
             rest=dict(curveinx=0.1), pose=dict(easein=0.5, curveoutz=0.2),
             handles=(("ABSOLUTE", "hA", (1, 1, 1), True), ("RELATIVE", "hB", (1, 0, 1), True)),
             endroll=True, scale_easing=True, quat=axis_quat((0, 0, 1), 15)),
        bone("tang", (1.5, 0, 0), (1.5, 0.3, 2.0), roll=-0.5, segments=7,
             pose=dict(scalein=(1.0, 1.5, 1.0), scaleout=(1.0, 0.6, 1.0), easeout=0.7),
             handles=(("TANGENT", "hA", (0, 1, 0), False), ("TANGENT", "hB", (0, 0, 0), True)),
             scale_easing=True, quat=axis_quat((1, 0, 0), -20)),
    ]),
    # B-Bone handles: an Absolute B-Bone handle gives no handle scale (Blender), the other types do
    ("handles2", [
        bone("hC", (0.3, 0, 2.8), (0.5, 0.2, 3.6), segments=4, pose=dict(rollout=-0.3), loc=(0.1, 0, 0.2),
             quat=axis_quat((1, 1, 0), 20), scale=(1.4, 0.7, 1.2)),
        bone("m2", (0, 0, 0), (0, 0.2, 2.5), segments=6, handles=(None, ("ABSOLUTE", "hC", (1, 1, 1), True)),
             pose=dict(curveinx=0.2), quat=axis_quat((0, 1, 0), 10)),
        bone("m3", (1, 0, 0), (1, 0, 2), segments=3, mapping="CURVED", rest=dict(curveinx=0.6, curveoutx=0.5),
             handles=(("RELATIVE", "m2", (1, 1, 0), True), ("TANGENT", "hC", (1, 1, 1), True)), endroll=True,
             pose=dict(easeout=0.4), loc=(0, 0.1, 0), scale=(1.2, 1.2, 1.2)),
    ]),
    ("scaled", [
        bone("S", (0, 0, 0), (0, 0.1, 1.8), roll=0.7, segments=5,
             rest=dict(curveinx=0.2, curveoutz=-0.3),
             pose=dict(curveinz=0.3, curveoutx=0.2, rollin=-0.4, scalein=(1.3, 1.0, 0.7)),
             quat=axis_quat((0.2, 1, 0.4), 40), scale=(1.6, 0.8, 1.2)),
    ]),
    ("curved", [
        bone("C", (0, 0, 0), (0, 0, 2.0), segments=10, mapping="CURVED",
             rest=dict(curveinx=0.9, curveoutx=0.9, curveinz=0.2, scalein=(1, 1.4, 1)),
             pose=dict(curveinx=-0.5, curveoutx=0.3), quat=axis_quat((0, 1, 0), 20)),
        bone("C2", (2, 0, 0), (2, 0, 2.0), segments=5, mapping="CURVED",
             rest=dict(curveinx=1.4, curveoutx=1.2, easein=1.6), pose=dict(rollin=0.6)),
    ]),
    ("ease0", [
        bone("E", (0, 0, 0), (0, 1, 1.5), roll=-0.2, segments=2,
             pose=dict(easein=-1.0, easeout=0.5, curveinx=0.0, curveoutz=0.3), quat=axis_quat((1, 0, 0), 15)),
        bone("E2", (1, 0, 0), (1, 0, 1.5), parent="E", segments=32, rest=dict(easein=0.0, easeout=0.0),
             pose=dict(curveinx=0.4), quat=axis_quat((0, 1, 0), -30)),
    ]),
]


def build(case_bones):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    arm = bpy.data.armatures.new("Arm")
    ob = bpy.data.objects.new("Arm", arm)
    bpy.context.scene.collection.objects.link(ob)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.mode_set(mode="EDIT")
    for b in case_bones:
        eb = arm.edit_bones.new(b["name"])
        eb.head, eb.tail, eb.roll = b["head"], b["tail"], b["roll"]
    for b in case_bones:
        eb = arm.edit_bones[b["name"]]
        if b["parent"]:
            eb.parent = arm.edit_bones[b["parent"]]
            eb.use_connect = b["connected"]
        eb.use_deform = b["deform"]
        eb.bbone_segments = b["segments"]
        eb.bbone_mapping_mode = b["mapping"]
        for f in FIELDS:
            if f in b["rest"]:
                setattr(eb, "bbone_" + f, b["rest"][f])
        if "scalein" in b["rest"]:
            eb.bbone_scalein = b["rest"]["scalein"]
        if "scaleout" in b["rest"]:
            eb.bbone_scaleout = b["rest"]["scaleout"]
        eb.use_endroll_as_inroll = b["endroll"]
        eb.use_scale_easing = b["scale_easing"]
        for side, h in zip(("start", "end"), b["handles"]):
            if not h:
                continue
            setattr(eb, "bbone_handle_type_" + side, h[0])
            setattr(eb, "bbone_custom_handle_" + side, arm.edit_bones[h[1]])
            setattr(eb, "bbone_handle_use_scale_" + side, [bool(x) for x in h[2]])
            setattr(eb, "bbone_handle_use_ease_" + side, h[3])
    bpy.ops.object.mode_set(mode="POSE")
    for b in case_bones:
        pb = ob.pose.bones[b["name"]]
        pb.rotation_mode = "QUATERNION"
        pb.location, pb.rotation_quaternion, pb.scale = b["loc"], b["quat"], b["scale"]
        for f in FIELDS:
            if f in b["pose"]:
                setattr(pb, "bbone_" + f, b["pose"][f])
        if "scalein" in b["pose"]:
            pb.bbone_scalein = b["pose"]["scalein"]
        if "scaleout" in b["pose"]:
            pb.bbone_scaleout = b["pose"]["scaleout"]
    bpy.ops.object.mode_set(mode="OBJECT")
    return ob


def mesh_for(ob, case_bones, rng):
    # Rings of vertices around every deform bone (rest pose), weighted between the bone and its parent.
    verts, weights = [], []
    names = [b["name"] for b in case_bones]
    for bi, b in enumerate(case_bones):
        if not b["deform"]:
            continue
        h, t = Vector(b["head"]), Vector(b["tail"])
        d = (t - h).normalized()
        u = d.orthogonal().normalized()
        v = d.cross(u)
        for k in range(14):
            f = (k + 0.5) / 14
            for j in range(5):
                a = 2 * math.pi * (j + rng.random() * 0.3) / 5
                r = 0.1 + 0.35 * rng.random()
                p = h.lerp(t, f) + u * (r * math.cos(a)) + v * (r * math.sin(a))
                p += Vector((rng.uniform(-0.05, 0.05), rng.uniform(-0.05, 0.05), rng.uniform(-0.05, 0.05)))
                w = [0.0] * len(names)
                w[bi] = 1.0
                if b["parent"] and f < 0.3:
                    w[names.index(b["parent"])] = 0.3 - f
                if k % 4 == 3:
                    w[bi] = 0.6
                verts.append(p)
                weights.append(w)
    me = bpy.data.meshes.new("M")
    me.from_pydata([tuple(p) for p in verts], [], [])
    mo = bpy.data.objects.new("M", me)
    bpy.context.scene.collection.objects.link(mo)
    groups = [mo.vertex_groups.new(name=n) for n in names]
    for i, w in enumerate(weights):
        for g, x in enumerate(w):
            if x > 0:
                groups[g].add([i], x, "REPLACE")
    mod = mo.modifiers.new("Armature", "ARMATURE")
    mod.object = ob
    bpy.context.view_layer.update()
    dg = bpy.context.evaluated_depsgraph_get()
    ev = mo.evaluated_get(dg).data
    return verts, weights, [tuple(v.co) for v in ev.vertices]


def fl(x):
    s = "%.9g" % x
    return (s if ("." in s or "e" in s) else s + ".0") + "f"


def mat(m):
    return ", ".join(fl(m[r][c]) for c in range(4) for r in range(4))


def main():
    out_path = sys.argv[sys.argv.index("--") + 1]
    rng = random.Random(7)
    lines = ["// Generated by tools/bbone_ref.py with Blender %s: do not edit." % bpy.app.version_string, ""]
    case_names = []
    for name, case_bones in CASES:
        ob = build(case_bones)
        bpy.context.view_layer.update()
        names = [b["name"] for b in case_bones]
        lines.append("static const BBRefBone bbref_%s_bones[] = {" % name)
        for b in case_bones:
            def vals(src, default_ease):
                v = [src.get(f, default_ease if f.startswith("ease") else 0.0) for f in FIELDS]
                v += list(src.get("scalein", (1, 1, 1))) + list(src.get("scaleout", (1, 1, 1)))
                return "{ " + ", ".join(fl(x) for x in v) + " }"
            hs = []
            for h in b["handles"]:
                if h:
                    hs.append((HTYPES[h[0]], '"%s"' % h[1], h[2][0] | h[2][1] << 1 | h[2][2] << 2, int(h[3])))
                else:
                    hs.append((0, '""', 0, 0))
            lines.append(
                '    { "%s", %d, %d, %d, { %s }, { %s }, %s, %d, %d, %s, %s, { %d, %d }, { %s, %s }, { %d, %d }, '
                "{ %d, %d }, %d, %d, { %s }, { %s }, { %s } },"
                % (b["name"], names.index(b["parent"]) if b["parent"] else -1, int(b["connected"]), int(b["deform"]),
                   ", ".join(fl(x) for x in b["head"]), ", ".join(fl(x) for x in b["tail"]), fl(b["roll"]),
                   b["segments"], 1 if b["mapping"] == "CURVED" else 0, vals(b["rest"], 1.0), vals(b["pose"], 0.0),
                   hs[0][0], hs[1][0], hs[0][1], hs[1][1], hs[0][2], hs[1][2], hs[0][3], hs[1][3], int(b["endroll"]),
                   int(b["scale_easing"]), ", ".join(fl(x) for x in b["loc"]),
                   ", ".join(fl(x) for x in b["quat"]), ", ".join(fl(x) for x in b["scale"])))
        lines.append("};")
        # Joint matrices: per B-Bone, segments + 1 rest then segments + 1 pose
        lines.append("static const float bbref_%s_mats[] = {" % name)
        for b in case_bones:
            if b["segments"] <= 1:
                continue
            pb = ob.pose.bones[b["name"]]
            for rest in (True, False):
                for i in range(b["segments"] + 1):
                    lines.append("    " + mat(pb.bbone_segment_matrix(i, rest=rest)) + ",")
        lines.append("    0 };")
        # Sample points around every B-Bone: x, y, z, bone, index, blend
        lines.append("static const float bbref_%s_points[] = {" % name)
        npts = 0
        for bi, b in enumerate(case_bones):
            if b["segments"] <= 1:
                continue
            pb = ob.pose.bones[b["name"]]
            h, t = Vector(b["head"]), Vector(b["tail"])
            lo = Vector((min(h.x, t.x), min(h.y, t.y), min(h.z, t.z))) - Vector((1.0, 1.0, 1.0))
            hi = Vector((max(h.x, t.x), max(h.y, t.y), max(h.z, t.z))) + Vector((1.0, 1.0, 1.0))
            for k in range(60):
                p = Vector((rng.uniform(lo.x, hi.x), rng.uniform(lo.y, hi.y), rng.uniform(lo.z, hi.z)))
                if k < 20:  # close to the bone
                    p = h.lerp(t, rng.uniform(-0.1, 1.1)) + Vector([rng.uniform(-0.4, 0.4) for _ in range(3)])
                index, blend = pb.bbone_segment_index(p)
                lines.append("    %s, %s, %s, %d, %d, %s," % (fl(p.x), fl(p.y), fl(p.z), bi, index, fl(blend)))
                npts += 1
        lines.append("    0 };")
        verts, weights, deformed = mesh_for(ob, case_bones, rng)
        lines.append("static const float bbref_%s_verts[] = { // co, deformed co, weight per bone" % name)
        for p, w, d in zip(verts, weights, deformed):
            lines.append("    %s, %s, %s, %s, %s, %s, %s," % (fl(p.x), fl(p.y), fl(p.z), fl(d[0]), fl(d[1]), fl(d[2]),
                                                          ", ".join(fl(x) for x in w)))
        lines.append("    0 };")
        lines.append("")
        case_names.append((name, len(case_bones), npts, len(verts)))
    lines.append("static const BBRefCase bbref_cases[] = {")
    for name, nb, npts, nv in case_names:
        lines.append('    { "%s", bbref_%s_bones, %d, bbref_%s_mats, bbref_%s_points, %d, bbref_%s_verts, %d },'
                     % (name, name, nb, name, name, npts, name, nv))
    lines.append("};")
    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print("bbone_ref: %d cases -> %s" % (len(case_names), out_path))


main()

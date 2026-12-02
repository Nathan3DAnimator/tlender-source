# IK poses of any rig as this Blender solves them, for `tlender_tests ik-compare <file.blend> <file.txt>`.
#   blender -b --factory-startup <file.blend> --python tools/ik_pose_ref.py -- <file.txt>
# Opens the file without saving it (Pose Position on, the action unassigned: drivers still run). For every armature with IK constraints, a few cases move every IK target (and the
# pole) by offsets relative to the chain's length; each case lists the channels of every bone ("set") and then the
# pose matrix of every bone in armature space ("pose", rows of pb.matrix) after Blender evaluated it.
import bpy, sys
from mathutils import Matrix, Vector

out = sys.argv[sys.argv.index("--") + 1]
lines = []


def nm(s):
    return s.replace("%", "%25").replace(" ", "%20")


def chain_of(pb, c):
    b = pb if c.use_tail else pb.parent
    n, res = 0, []
    while b and (c.chain_count == 0 or n < c.chain_count):
        res.append(b)
        b = b.parent
        n += 1
    return res


CASES = [None, (0, 0, 0.25), (0, -0.25, 0.15), (0.2, 0.1, 0), (0, 0.3, 0.3), "near", "far", "pole"]

for ob in bpy.data.objects:
    if ob.type != 'ARMATURE':
        continue
    iks = [(pb, c) for pb in ob.pose.bones for c in pb.constraints if c.type == 'IK' and c.target == ob and c.subtarget]
    if not iks:
        continue
    lines.append("arm %s" % nm(ob.name))
    ob.data.pose_position = "POSE"  # the file may be saved in Rest Position
    if ob.animation_data:  # the channels stay as set (the action would key them again)
        ob.animation_data.action = None
    base = {pb.name: pb.matrix_basis.copy() for pb in ob.pose.bones}
    for k, case in enumerate(CASES):
        for pb in ob.pose.bones:
            pb.matrix_basis = base[pb.name]
        bpy.context.view_layer.update()
        if case is not None:
            moves = []
            for pb, c in iks:
                ch = chain_of(pb, c)
                if not ch:
                    continue
                L = sum(b.length for b in ch)
                root = ob.pose.bones[ch[-1].name].head
                tb = ob.pose.bones[c.subtarget]
                if case == "pole":
                    if c.pole_target == ob and c.pole_subtarget:
                        moves.append((ob.pose.bones[c.pole_subtarget], Vector((0.4 * L, 0, 0))))
                    continue
                if case == "near":
                    off = (root - tb.head) * 0.4
                elif case == "far":
                    off = (tb.head - root).normalized() * 0.3 * L
                else:
                    off = Vector(case) * L
                moves.append((tb, off))
            for tb, off in moves:
                tb.matrix = Matrix.Translation(off) @ tb.matrix
                bpy.context.view_layer.update()
        lines.append("case %d" % k)
        for pb in ob.pose.bones:
            loc, q, s = pb.matrix_basis.decompose()
            lines.append("set %s %.7g %.7g %.7g %.7g %.7g %.7g %.7g %.7g %.7g %.7g" % (nm(pb.name), *loc, *q, *s))
        bpy.context.view_layer.update()
        ev = ob.evaluated_get(bpy.context.evaluated_depsgraph_get())
        for pb in ev.pose.bones:
            m = pb.matrix
            lines.append("pose %s %s" % (nm(pb.name), " ".join("%.7g" % m[r][c] for r in range(4) for c in range(4))))
    for pb in ob.pose.bones:
        pb.matrix_basis = base[pb.name]

with open(out, "w", encoding="utf-8", newline="\n") as fp:
    fp.write("\n".join(lines) + "\nend\n")
print("ik_pose_ref: %d lines -> %s" % (len(lines), out))

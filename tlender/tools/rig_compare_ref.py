# Poses, object matrices and deformed vertices of any rig file as this Blender evaluates them, for
# `tlender_tests blend-rig-compare <file.blend> <file.txt>`.
#   blender -b --factory-startup <file.blend> --python tools/rig_compare_ref.py -- <file.txt> [cases] [seed]
# Opens the file without saving it. The animation is taken off (actions unassigned, NLA tracks muted: drivers still
# run) and Pose Position is on. Case 0 is the file's own channels; the next cases move every visible, unlocked bone of
# every armature by deterministic random rotations (and locations / scales on some cases), and the shape keys by random
# values inside their slider ranges. Each case lists the channels it set ("set": loc, quaternion, scale of every bone;
# "sk": shape key values; "prop": float custom properties of bones), then the evaluated state: "pose" (rows of
# pb.matrix, armature space), "obj" (rows of matrix_world) and "mesh" + "v" (the vertices of every mesh with an
# Armature modifier or shape keys, with the modifiers after the last Armature one turned off; the ones before it, like
# a Mirror, stay).
import bpy, sys, random, math
from mathutils import Matrix, Quaternion, Vector, Euler

argv = sys.argv[sys.argv.index("--") + 1:]
# --mute <bone>:<constraint name> (several): those bone constraints off, to isolate a difference (the Tlender side
# takes the same list from TLENDER_RIG_MUTE="bone:name;bone:name")
mutes = [a.split(":", 1) for a in argv[argv.index("--mute") + 1:]] if "--mute" in argv else []
argv = argv[:argv.index("--mute")] if "--mute" in argv else argv
out = argv[0]
ncases = int(argv[1]) if len(argv) > 1 else 4
seed = int(argv[2]) if len(argv) > 2 else 1
lines = []


def nm(s):
    return s.replace("%", "%25").replace(" ", "%20")


def f(x):
    return "%.7g" % x


sc = bpy.context.scene
for ob in bpy.data.objects:
    ad = ob.animation_data
    if ad:
        ad.action = None
        for t in ad.nla_tracks:
            t.mute = True
    if ob.type == 'ARMATURE':
        ob.data.pose_position = "POSE"
    if ob.type == 'MESH' and ob.data.shape_keys and ob.data.shape_keys.animation_data:
        kad = ob.data.shape_keys.animation_data
        kad.action = None
        for t in kad.nla_tracks:
            t.mute = True

for ob in bpy.data.objects:
    if ob.type == 'ARMATURE':
        for bn, cn in mutes:
            pb = ob.pose.bones.get(bn)
            if pb and cn in pb.constraints:
                pb.constraints[cn].mute = True
# Only the modifiers up to the last Armature one (the rest is Tlender's own stack, compared elsewhere)
meshes = []
for ob in bpy.data.objects:
    if ob.type != 'MESH':
        continue
    mods = list(ob.modifiers)
    last = max([i for i, m in enumerate(mods) if m.type == 'ARMATURE'], default=-1)
    if last < 0 and not ob.data.shape_keys:
        continue
    for i, m in enumerate(mods):
        if i > last:
            m.show_viewport = False
    meshes.append(ob)

arms = [ob for ob in bpy.data.objects if ob.type == 'ARMATURE']
base = {ob.name: {pb.name: pb.matrix_basis.copy() for pb in ob.pose.bones} for ob in arms}
skbase = {ob.name: [kb.value for kb in ob.data.shape_keys.key_blocks] for ob in meshes if ob.data.shape_keys}


def visible_bone(ob, pb):
    b = pb.bone
    if b.hide:
        return False
    colls = list(b.collections) if hasattr(b, "collections") else []
    return not colls or any(c.is_visible for c in colls)


def is_below(pb, name):
    t = pb.id_data.pose.bones.get(name)
    while t is not None and t.parent is not None:
        t = t.parent
        if t == pb:
            return True
    return False


below = [c for ob in arms for pb in ob.pose.bones for c in pb.constraints
         if c.type not in ('IK', 'SPLINE_IK') and not c.mute and getattr(c, "target", None) == ob
         and getattr(c, "subtarget", "") and is_below(pb, c.subtarget)]

rng = random.Random(seed)
for case in range(ncases + 1):
    for ob in arms:
        for pb in ob.pose.bones:
            pb.matrix_basis = base[ob.name][pb.name]
    for ob in meshes:
        if ob.name in skbase:
            for kb, v in zip(ob.data.shape_keys.key_blocks, skbase[ob.name]):
                kb.value = v
    if case > 0:
        amp = 0.35 if case % 2 else 0.6
        for ob in arms:
            for pb in ob.pose.bones:
                if not visible_bone(ob, pb):
                    continue
                e = Euler([rng.uniform(-amp, amp) * (0 if pb.lock_rotation[k] else 1) for k in range(3)])
                q = pb.matrix_basis.to_quaternion() @ e.to_quaternion()
                loc = pb.matrix_basis.to_translation()
                if case % 3 == 2 and not pb.bone.use_connect:
                    L = pb.bone.length
                    loc = loc + Vector([rng.uniform(-0.15, 0.15) * L * (0 if pb.lock_location[k] else 1) for k in range(3)])
                s = pb.matrix_basis.to_scale()
                if case % 4 == 3:
                    s = Vector([s[k] * (1 if pb.lock_scale[k] else rng.uniform(0.8, 1.25)) for k in range(3)])
                pb.matrix_basis = Matrix.LocRotScale(loc, q, s)
        for ob in meshes:
            if ob.name in skbase:
                for kb in ob.data.shape_keys.key_blocks[1:]:
                    kb.value = rng.uniform(kb.slider_min, kb.slider_max)
    # A constraint whose target is a bone below its owner (a wire whose every bone has a Damped Track toward its own
    # child, the FNAF rigs of NovaBandit) reads that child as some earlier evaluation left it: after a move the wire
    # drifts a little more on every update, even from the FK pose, so a new pose has no answer of its own. Case 0 (the
    # file as saved, settled) keeps them; the next cases turn them off here only: the Tlender, with them on, must give
    # where they settle (each child where the FK of its owner puts it: a Damped Track toward it then changes nothing).
    if case == 1:  # (a driver may turn them on: "WirePhysics" of those rigs drives their "enabled"; it goes off too)
        for c in below:
            c.mute = True
        for ob in arms:
            for fc in (ob.animation_data.drivers if ob.animation_data else []):
                if any(fc.data_path == c.path_from_id("enabled") or fc.data_path == c.path_from_id("mute") for c in below):
                    fc.mute = True
    bpy.context.view_layer.update()
    # Twice: a cycle of constraints (two piston bones each with an IK toward the other, the FNAF rigs of NovaBandit)
    # reads its partner as the last evaluation left it; one update after moving every bone left one piston bone up to
    # 100 degrees off its partner, a second one settles it (what playback shows, frame after frame); the armatures are
    # tagged first, else the second update finds nothing to do (every object: the parts hung on the pistons too)
    for ob in bpy.data.objects:
        ob.update_tag(refresh={'OBJECT', 'DATA'})
    bpy.context.view_layer.update()
    # Those muted keep their place in the cycle: Blender may still cut a parent link there (a wire bone then reads its
    # parent as the last update left it, off its tail); with them off it settles, so updated until nothing moves
    for _ in range(30 if below and case > 0 else 0):
        dg = bpy.context.evaluated_depsgraph_get()
        before = [pb.matrix.copy() for ob in arms for pb in ob.evaluated_get(dg).pose.bones]
        for ob in bpy.data.objects:
            ob.update_tag(refresh={'OBJECT', 'DATA'})
        bpy.context.view_layer.update()
        dg = bpy.context.evaluated_depsgraph_get()
        after = [pb.matrix.copy() for ob in arms for pb in ob.evaluated_get(dg).pose.bones]
        if max((max(abs(x[r][c] - y[r][c]) for r in range(4) for c in range(4)) for x, y in zip(before, after)), default=0) < 1e-6:
            break
    lines.append("case %d" % case)
    for ob in arms:
        lines.append("arm %s" % nm(ob.name))
        for pb in ob.pose.bones:
            loc, q, s = pb.matrix_basis.decompose()
            lines.append("set %s %s" % (nm(pb.name), " ".join(f(x) for x in (*loc, *q, *s))))
    for ob in meshes:
        if ob.name in skbase:
            for kb in ob.data.shape_keys.key_blocks:
                lines.append("sk %s %s %s" % (nm(ob.name), nm(kb.name), f(kb.value)))
    dg = bpy.context.evaluated_depsgraph_get()
    for ob in arms:
        ev = ob.evaluated_get(dg)
        lines.append("arm %s" % nm(ob.name))
        for pb in ev.pose.bones:
            m = pb.matrix
            lines.append("pose %s %s" % (nm(pb.name), " ".join(f(m[r][c]) for r in range(4) for c in range(4))))
    for ob in bpy.context.view_layer.objects:  # the hidden ones may never have been evaluated (identity)
        if not ob.visible_get():
            continue
        m = ob.evaluated_get(dg).matrix_world
        lines.append("obj %s %s" % (nm(ob.name), " ".join(f(m[r][c]) for r in range(4) for c in range(4))))
    for ob in meshes:
        ev = ob.evaluated_get(dg)
        me = ev.to_mesh()
        lines.append("mesh %s %d" % (nm(ob.name), len(me.vertices)))
        for v in me.vertices:
            lines.append("v %s %s %s" % (f(v.co.x), f(v.co.y), f(v.co.z)))
        ev.to_mesh_clear()

with open(out, "w", encoding="utf-8", newline="\n") as fp:
    fp.write("\n".join(lines) + "\nend\n")
print("gravado:", out)

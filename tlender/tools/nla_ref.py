# Generates the .blend of Tlender's NLA tests (tlender_tests nla) and the reference Blender evaluates from it.
#
#   blender -b --factory-startup --python tools/nla_ref.py -- [<out_dir>]
#   blender -b <file.blend> --python tools/nla_ref.py -- --dump <ref.txt>
#
# Writes <out_dir>/nla.blend and <out_dir>/nla_ref.txt (default: tests/data/nla). The scene:
#   Rig    3 bones (quaternions), three strips mixed: Base (Replace, repeated twice), Wave (Combine, scaled 1.5, blend in
#          and out), Lean (Add, animated influence). The acceptance of plan item M4a: pose per bone against Blender.
#   Rig2   the other options: a Replace strip at a keyed influence over another, Multiply, Subtract, a reversed strip,
#          extend Nothing / Hold Forward, a muted strip, a muted track, and the active action on top.
#   Cube   an object in Euler XYZ with Replace, Add and Combine strips.
#   Solo   an object with two tracks, one of them solo.
#   Warp   Time Warp (plan item I13): a strip whose time comes from a curve (forward, back, forward again) and one
#          with a cyclic time curve.
# The reference: per frame, the channels of every pose bone (location, quaternion, scale) and object (location, Euler
# rotation, scale) as Blender's RNA gives them after frame_set, plus the strips as RNA sees them (for the importer).
import math
import os
import sys

import bpy

FRAMES = [1, 3, 5, 7, 9, 12, 16, 18, 21, 26, 30, 33, 38, 41, 47, 55]


def args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if "--dump" in argv:
        return None, argv[argv.index("--dump") + 1]
    here = os.path.dirname(os.path.abspath(__file__))
    out = os.path.abspath(argv[0] if argv else os.path.join(here, "..", "tests", "data", "nla"))
    return out, os.path.join(out, "nla_ref.txt")


def new_rig(name, x):
    arm = bpy.data.armatures.new(name)
    ob = bpy.data.objects.new(name, arm)
    bpy.context.scene.collection.objects.link(ob)
    ob.location = (x, 0, 0)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.mode_set(mode="EDIT")
    prev = None
    for i, bn in enumerate(("Root", "Mid", "Tip")):
        b = arm.edit_bones.new(bn)
        b.head = (0, 0, i * 1.0)
        b.tail = (0, 0.1 * i, i * 1.0 + 1.0)
        if prev:
            b.parent = prev
            b.use_connect = False
        prev = b
    bpy.ops.object.mode_set(mode="OBJECT")
    for pb in ob.pose.bones:
        pb.rotation_mode = "QUATERNION"
    return ob


def quat(ax, ay, az, ang):
    n = math.sqrt(ax * ax + ay * ay + az * az)
    s = math.sin(ang / 2) / n
    return (math.cos(ang / 2), ax * s, ay * s, az * s)


def make_action(ob, name, keys):
    """keys: list of (bone or None, path, frame, value tuple)."""
    ad = ob.animation_data_create()
    act = bpy.data.actions.new(name)
    ad.action = act
    for bone, path, frame, value in keys:
        target = ob.pose.bones[bone] if bone else ob
        setattr(target, path, value)
        target.keyframe_insert(path, frame=frame)
    ad.action = None
    # the rest pose back, so nothing of the keying stays in the properties
    if ob.pose:
        for pb in ob.pose.bones:
            pb.location = (0, 0, 0)
            pb.rotation_quaternion = (1, 0, 0, 0)
            pb.scale = (1, 1, 1)
    return act


def add_strip(ob, track_name, act, start, **opts):
    ad = ob.animation_data_create()
    tr = ad.nla_tracks.get(track_name) or ad.nla_tracks.new()
    tr.name = track_name
    st = tr.strips.new(act.name, int(start), act)
    if hasattr(st, "action_slot") and st.action_slot is None and len(act.slots):
        st.action_slot = act.slots[0]
    infl = opts.pop("influence_keys", None)
    warp = opts.pop("time_keys", None)
    cyclic = opts.pop("time_cyclic", False)
    for k, v in opts.items():
        setattr(st, k, v)
    if warp:
        st.use_animated_time = True
        st.use_animated_time_cyclic = cyclic
        fc = st.fcurves.find("strip_time")
        for f, v in warp:
            fc.keyframe_points.insert(f, v)
        for kp in fc.keyframe_points:
            kp.interpolation = "LINEAR"
    if infl:
        st.use_animated_influence = True
        fc = st.fcurves.find("influence")
        for f, v in infl:
            fc.keyframe_points.insert(f, v)
        for kp in fc.keyframe_points:
            kp.interpolation = "LINEAR"
    return st


def build():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.frame_start, sc.frame_end = 1, 60

    # --- Rig: three strips mixed --------------------------------------------------------------------------------
    rig = new_rig("Rig", 0)
    base = make_action(rig, "Base", [
        ("Root", "location", 1, (0, 0, 0)), ("Root", "location", 10, (0.5, 0.2, 0.1)), ("Root", "location", 20, (1.0, -0.3, 0.4)),
        ("Root", "rotation_quaternion", 1, quat(0, 0, 1, 0.0)), ("Root", "rotation_quaternion", 20, quat(0, 0, 1, 1.2)),
        ("Mid", "rotation_quaternion", 1, quat(1, 0, 0, -0.4)), ("Mid", "rotation_quaternion", 12, quat(1, 1, 0, 0.9)),
        ("Mid", "rotation_quaternion", 20, quat(1, 0, 0, 0.2)),
        ("Tip", "scale", 1, (1, 1, 1)), ("Tip", "scale", 20, (1.5, 0.8, 1.2)),
        ("Tip", "rotation_quaternion", 1, quat(0, 1, 0, 0.3)), ("Tip", "rotation_quaternion", 20, quat(0, 1, 1, -0.7)),
    ])
    wave = make_action(rig, "Wave", [
        ("Mid", "rotation_quaternion", 1, quat(0, 1, 0, 0.0)), ("Mid", "rotation_quaternion", 5, quat(0, 1, 0, 0.8)),
        ("Mid", "rotation_quaternion", 10, quat(0, 1, 0.3, -0.5)),
        ("Tip", "rotation_quaternion", 1, quat(1, 0, 0, 0.6)), ("Tip", "rotation_quaternion", 10, quat(1, 0, 1, -0.9)),
        ("Tip", "location", 1, (0, 0, 0)), ("Tip", "location", 10, (0.2, 0.4, -0.1)),
        ("Tip", "scale", 1, (1, 1, 1)), ("Tip", "scale", 10, (1.3, 1.3, 0.7)),
    ])
    lean = make_action(rig, "Lean", [
        ("Root", "location", 1, (0, 0, 0.3)), ("Root", "location", 30, (-0.4, 0.1, 0.0)),
        ("Root", "rotation_quaternion", 1, (0.0, 0.1, 0.0, 0.0)), ("Root", "rotation_quaternion", 30, (0.1, 0.0, 0.2, -0.1)),
        ("Mid", "scale", 1, (0.1, 0.0, 0.2)), ("Mid", "scale", 30, (0.0, 0.3, -0.1)),
    ])
    add_strip(rig, "Base", base, 1, repeat=2.0)
    add_strip(rig, "Wave", wave, 5, blend_type="COMBINE", scale=1.5, blend_in=3.0, blend_out=4.0)
    add_strip(rig, "Lean", lean, 10, blend_type="ADD", influence_keys=[(10, 0.2), (30, 0.9), (45, 0.5)])

    # --- Rig2: the other options --------------------------------------------------------------------------------
    rig2 = new_rig("Rig2", 3)
    a1 = make_action(rig2, "A1", [
        ("Root", "location", 1, (0, 0, 0)), ("Root", "location", 15, (0.6, 0.6, 0)),
        ("Root", "rotation_quaternion", 1, quat(0, 0, 1, 0.2)), ("Root", "rotation_quaternion", 15, quat(0, 1, 1, 1.0)),
        ("Mid", "rotation_quaternion", 1, quat(1, 0, 0, 0.5)), ("Mid", "rotation_quaternion", 15, quat(1, 0, 0, -0.5)),
        ("Mid", "scale", 1, (1, 1, 1)), ("Mid", "scale", 15, (2, 0.5, 1)),
        ("Tip", "location", 1, (0.1, 0, 0)), ("Tip", "location", 15, (0.3, 0.2, 0.5)),
    ])
    a2 = make_action(rig2, "A2", [
        ("Root", "rotation_quaternion", 1, quat(1, 0, 0, 0.7)), ("Root", "rotation_quaternion", 12, quat(1, 1, 0, -0.6)),
        ("Mid", "rotation_quaternion", 1, quat(0, 1, 0, 0.9)), ("Mid", "rotation_quaternion", 12, quat(0, 0, 1, 0.4)),
        ("Mid", "location", 1, (0, 0.2, 0)), ("Mid", "location", 12, (0.3, 0, 0.1)),
        ("Tip", "location", 1, (0, 0, 0.2)), ("Tip", "location", 12, (0.5, 0.1, 0)),
    ])
    a3 = make_action(rig2, "A3", [
        ("Mid", "scale", 1, (1.2, 0.9, 1.0)), ("Mid", "scale", 8, (0.7, 1.4, 1.1)),
        ("Tip", "location", 1, (0.5, 0.5, 0.5)), ("Tip", "location", 8, (2.0, 1.0, 0.5)),
        ("Root", "location", 1, (0.1, 0.0, 0.3)), ("Root", "location", 8, (0.0, 0.2, 0.1)),
    ])
    a4 = make_action(rig2, "A4", [
        ("Tip", "rotation_quaternion", 1, quat(0, 0, 1, 0.0)), ("Tip", "rotation_quaternion", 10, quat(0, 0, 1, 1.5)),
        ("Root", "scale", 1, (1, 1, 1)), ("Root", "scale", 10, (1.4, 1.4, 1.4)),
    ])
    top = make_action(rig2, "Top", [
        ("Tip", "scale", 1, (1, 1, 1)), ("Tip", "scale", 40, (0.5, 2.0, 1.0)),
    ])
    add_strip(rig2, "T0", a1, 1, extrapolation="HOLD")
    add_strip(rig2, "T0", a1, 30, use_reverse=True, extrapolation="NOTHING")
    add_strip(rig2, "T1", a2, 4, influence_keys=[(4, 0.0), (10, 0.75), (16, 0.4)], extrapolation="HOLD_FORWARD")
    add_strip(rig2, "T2", a3, 6, blend_type="MULTIPLY", influence=1.0, scale=2.0, extrapolation="NOTHING")
    add_strip(rig2, "T2", a3, 26, blend_type="SUBTRACT", repeat=1.5, blend_in=2.0, extrapolation="HOLD_FORWARD")
    add_strip(rig2, "T3", a4, 2, blend_type="COMBINE", mute=True)
    add_strip(rig2, "T4", a4, 8, blend_type="COMBINE", repeat=2.5)
    st = add_strip(rig2, "T5", a2, 20, blend_type="ADD")
    rig2.animation_data.nla_tracks["T5"].mute = True
    rig2.animation_data.action = top
    if hasattr(rig2.animation_data, "action_slot") and rig2.animation_data.action_slot is None and len(top.slots):
        rig2.animation_data.action_slot = top.slots[0]

    # --- Cube: an object in Euler ------------------------------------------------------------------------------
    me = bpy.data.meshes.new("Cube")
    me.from_pydata([(0, 0, 0), (1, 0, 0), (0, 1, 0)], [], [(0, 1, 2)])
    cube = bpy.data.objects.new("Cube", me)
    sc.collection.objects.link(cube)
    c1 = make_action(cube, "C1", [
        (None, "location", 1, (0, 0, 0)), (None, "location", 20, (2, 1, 0.5)),
        (None, "rotation_euler", 1, (0, 0, 0)), (None, "rotation_euler", 20, (0.5, 1.0, -0.8)),
        (None, "scale", 1, (1, 1, 1)), (None, "scale", 20, (2, 2, 0.5)),
    ])
    c2 = make_action(cube, "C2", [
        (None, "location", 1, (0, 0, 1)), (None, "location", 10, (0, 0.5, 0)),
        (None, "rotation_euler", 1, (0.2, 0, 0)), (None, "rotation_euler", 10, (0, 0.3, 0.3)),
    ])
    c3 = make_action(cube, "C3", [
        (None, "scale", 1, (1, 1, 1)), (None, "scale", 12, (1.5, 0.5, 2.0)),
        (None, "location", 1, (0.1, 0.1, 0.1)), (None, "location", 12, (-0.5, 0, 0.2)),
    ])
    add_strip(cube, "C1", c1, 1)
    add_strip(cube, "C2", c2, 6, blend_type="ADD", scale=2.0, blend_in=4.0, blend_out=4.0)
    add_strip(cube, "C3", c3, 12, blend_type="COMBINE", influence_keys=[(12, 1.0), (24, 0.3)], repeat=2.0)
    cube.location = (0, 0, 0)
    cube.rotation_euler = (0, 0, 0)
    cube.scale = (1, 1, 1)

    # --- Solo --------------------------------------------------------------------------------------------------
    solo = bpy.data.objects.new("Solo", None)
    sc.collection.objects.link(solo)
    s1 = make_action(solo, "S1", [(None, "location", 1, (0, 0, 0)), (None, "location", 20, (1, 2, 3))])
    s2 = make_action(solo, "S2", [(None, "location", 1, (5, 5, 5)), (None, "location", 20, (6, 7, 8)),
                                  (None, "scale", 1, (1, 1, 1)), (None, "scale", 20, (3, 3, 3))])
    add_strip(solo, "S1", s1, 1)
    add_strip(solo, "S2", s2, 1, blend_type="ADD")
    solo.animation_data.nla_tracks["S1"].is_solo = True
    solo.location = (0, 0, 0)
    solo.scale = (1, 1, 1)

    # --- Warp: Time Warp (the strip's time from a curve), plain and cyclic ---------------------------------------
    warp = bpy.data.objects.new("Warp", None)
    sc.collection.objects.link(warp)
    w1 = make_action(warp, "W1", [(None, "location", 1, (0, 0, 0)), (None, "location", 20, (4, 2, 1)),
                                  (None, "rotation_euler", 1, (0, 0, 0)), (None, "rotation_euler", 20, (1.0, 0.5, -0.5))])
    w2 = make_action(warp, "W2", [(None, "location", 1, (0, 0, 0)), (None, "location", 10, (0, 0, 2)),
                                  (None, "scale", 1, (1, 1, 1)), (None, "scale", 10, (2, 1, 0.5))])
    add_strip(warp, "W1", w1, 1, time_keys=[(1, 1), (10, 18), (20, 6), (40, 20)], repeat=2.0)
    add_strip(warp, "W2", w2, 3, blend_type="ADD", scale=3.0, time_keys=[(3, 1), (30, 46)], time_cyclic=True)
    warp.location = (0, 0, 0)
    warp.rotation_euler = (0, 0, 0)
    warp.scale = (1, 1, 1)


def dump(path):
    sc = bpy.context.scene
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("blender %s\n" % bpy.app.version_string)
        for ob in sc.objects:
            ad = ob.animation_data
            if not ad:
                continue
            f.write("adt %s %d %s\n" % (ob.name, len(ad.nla_tracks), ad.action.name if ad.action else "-"))
            for tr in ad.nla_tracks:
                f.write("track %s %d %d %d\n" % (tr.name, len(tr.strips), int(tr.mute), int(tr.is_solo)))
                for st in tr.strips:
                    f.write("strip %s %s %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %s %s %d %d %d\n" % (
                        st.name.replace(" ", "_"), st.action.name if st.action else "-", st.frame_start, st.frame_end,
                        st.action_frame_start, st.action_frame_end, st.scale, st.repeat, st.blend_in, st.blend_out,
                        st.influence, st.blend_type, st.extrapolation, int(st.mute), int(st.use_reverse),
                        int(st.use_animated_influence)))
                    if st.use_animated_time:
                        f.write("warp %s %d %d\n" % (st.name.replace(" ", "_"), int(st.use_animated_time_cyclic),
                                                    len(st.fcurves.find("strip_time").keyframe_points)))
        for fr in FRAMES:
            sc.frame_set(fr)
            f.write("frame %d\n" % fr)
            for ob in sc.objects:
                if not ob.animation_data:
                    continue
                l, r, s = ob.location, ob.rotation_euler, ob.scale
                f.write("obj %s %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n" % (ob.name, l.x, l.y, l.z, r.x, r.y, r.z, s.x, s.y, s.z))
                if ob.pose:
                    for pb in ob.pose.bones:
                        l, q, s = pb.location, pb.rotation_quaternion, pb.scale
                        f.write("bone %s %s %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n" % (
                            ob.name, pb.name, l.x, l.y, l.z, q.w, q.x, q.y, q.z, s.x, s.y, s.z))


out_dir, ref = args()
if out_dir:
    os.makedirs(out_dir, exist_ok=True)
    build()
    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(out_dir, "nla.blend"), compress=False)
dump(ref)
print("nla_ref: wrote", ref)

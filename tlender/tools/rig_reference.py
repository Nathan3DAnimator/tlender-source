# Reference values of Blender's bone constraints and driver variables for tests/test_rig.c. It builds the same
# armature as rig_ref_armature() in the test (four bones with a pose), adds one constraint at a time and prints the
# owner's evaluated matrix (armature space, or world space where noted) as C initializers, column-major like Tlender's
# mat4. Driver variables and simple expressions are printed the same way. Run with:
#   blender -b --factory-startup --python tools/rig_reference.py
import math

import bpy
from mathutils import Euler, Matrix

BONES = {  # name: head, tail, roll, parent
    "P": ((0.2, -0.3, 0.1), (0.4, 0.9, 0.3), 0.3, None),
    "Q": ((-0.5, 0.2, 0.0), (-0.5, 0.2, 1.2), 0.0, None),
    "O": ((1.0, 0.5, -0.2), (1.3, 0.6, 0.8), -0.4, None),
    "C": ((-0.5, 0.2, 1.2), (-0.2, 0.4, 1.9), 0.2, "Q"),
}
POSE = {  # name: loc, euler XYZ, scale
    "P": ((0.3, 0.1, -0.2), (0.4, -0.2, 0.7), (1.2, 0.9, 1.1)),
    "Q": ((-0.1, 0.25, 0.15), (-0.3, 0.5, 0.2), (1.0, 1.0, 1.0)),
    "O": ((0.1, -0.2, 0.3), (0.2, 0.1, -0.3), (1.1, 1.3, 0.8)),
    "C": ((0.05, 0.1, 0.0), (0.1, 0.2, 0.3), (1.0, 1.0, 1.0)),
}
ARM_XFORM = ((1.0, 2.0, 3.0), (0.3, 0.2, 0.1), (1.5, 1.5, 1.5))
EMPTY_XFORM = ((2.0, -1.0, 0.5), (0.2, -0.4, 0.6), (1.0, 2.0, 1.0))

out = []


def emit(name, m):
    vals = [m[r][c] for c in range(4) for r in range(4)]
    out.append('    { "%s", { %s } },' % (name, ", ".join("%.7g" % v for v in vals)))


def emit_value(name, v):
    out.append('    { "%s", %.9g },' % (name, v))


def setup(arm_xform=False):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    data = bpy.data.armatures.new("Arm")
    arm = bpy.data.objects.new("Arm", data)
    bpy.context.scene.collection.objects.link(arm)
    empty = bpy.data.objects.new("E", None)
    bpy.context.scene.collection.objects.link(empty)
    empty.location, empty.rotation_euler, empty.scale = EMPTY_XFORM
    if arm_xform:
        arm.location, arm.rotation_euler, arm.scale = ARM_XFORM
    bpy.context.view_layer.objects.active = arm
    bpy.ops.object.mode_set(mode='EDIT')
    for name, (h, t, roll, parent) in BONES.items():
        b = data.edit_bones.new(name)
        b.head, b.tail, b.roll = h, t, roll
    for name, (h, t, roll, parent) in BONES.items():
        if parent:
            data.edit_bones[name].parent = data.edit_bones[parent]
    bpy.ops.object.mode_set(mode='POSE')
    for name, (loc, rot, scale) in POSE.items():
        pb = arm.pose.bones[name]
        pb.rotation_mode = 'QUATERNION'
        pb.location = loc
        pb.rotation_quaternion = Euler(rot, 'XYZ').to_quaternion()
        pb.scale = scale
    return arm, empty


def update():
    bpy.context.view_layer.update()


def evaluated(arm, bone):
    dg = bpy.context.evaluated_depsgraph_get()
    return arm.evaluated_get(dg).pose.bones[bone].matrix.copy()


def con(arm, bone, kind, target=None, sub=""):
    c = arm.pose.bones[bone].constraints.new(kind)
    if target is not None:
        c.target = target
        if sub:
            c.subtarget = sub
    return c


# --- FK (no constraints) ---
arm, e = setup()
update()
for b in BONES:
    emit("fk_" + b, evaluated(arm, b))

# --- Child Of ---
arm, e = setup()
c = con(arm, "O", 'CHILD_OF', arm, "P")
c.set_inverse_pending = False
c.inverse_matrix = Matrix.Identity(4)
update()
emit("childof_all", evaluated(arm, "O"))

arm, e = setup()
c = con(arm, "O", 'CHILD_OF', arm, "P")
c.set_inverse_pending = False
c.inverse_matrix = Matrix.Identity(4)
c.use_rotation_x = c.use_rotation_y = c.use_rotation_z = False
c.use_scale_x = c.use_scale_y = c.use_scale_z = False
update()
emit("childof_loc", evaluated(arm, "O"))

# Set Inverse with the parent at rest, then the parent posed: the child follows from where it was.
arm, e = setup()
pp = arm.pose.bones["P"]
saved = (pp.location.copy(), pp.rotation_quaternion.copy(), pp.scale.copy())
pp.location, pp.rotation_quaternion, pp.scale = (0, 0, 0), (1, 0, 0, 0), (1, 1, 1)
c = con(arm, "O", 'CHILD_OF', arm, "P")
c.set_inverse_pending = True
update()
evaluated(arm, "O")
update()
pp.location, pp.rotation_quaternion, pp.scale = saved
update()
emit("childof_inverse", evaluated(arm, "O"))

arm, e = setup(arm_xform=True)
pp = arm.pose.bones["P"]
saved = (pp.location.copy(), pp.rotation_quaternion.copy(), pp.scale.copy())
pp.location, pp.rotation_quaternion, pp.scale = (0, 0, 0), (1, 0, 0, 0), (1, 1, 1)
c = con(arm, "O", 'CHILD_OF', arm, "P")
c.set_inverse_pending = True
update()
evaluated(arm, "O")
update()
pp.location, pp.rotation_quaternion, pp.scale = saved
update()
emit("childof_inverse_armxform", evaluated(arm, "O"))

# Child Of an object, with the armature object moved (world matrix of the bone).
arm, e = setup(arm_xform=True)
c = con(arm, "O", 'CHILD_OF', e)
c.set_inverse_pending = False
c.inverse_matrix = Matrix.Identity(4)
update()
emit("childof_object_world", arm.matrix_world @ evaluated(arm, "O"))

# --- Armature (two weighted parents) ---
arm, e = setup()
c = con(arm, "O", 'ARMATURE')
for sub, w in (("P", 0.3), ("Q", 0.7)):
    t = c.targets.new()
    t.target, t.subtarget, t.weight = arm, sub, w
update()
emit("armature_two", evaluated(arm, "O"))

arm, e = setup()
c = con(arm, "O", 'ARMATURE')
t = c.targets.new()
t.target, t.subtarget, t.weight = arm, "P", 0.4
update()
emit("armature_partial", evaluated(arm, "O"))

# --- Transformation ---
arm, e = setup()
c = con(arm, "O", 'TRANSFORM', arm, "P")
c.owner_space = c.target_space = 'LOCAL'
c.map_from, c.map_to = 'ROTATION', 'LOCATION'
c.from_min_x_rot, c.from_max_x_rot = math.radians(-90), math.radians(90)
c.to_min_z, c.to_max_z = 0.0, 2.0
c.map_to_z_from = 'X'
update()
emit("transform_rot_loc_local", evaluated(arm, "O"))

arm, e = setup()
c = con(arm, "O", 'TRANSFORM', arm, "P")
c.map_from, c.map_to = 'LOCATION', 'ROTATION'
c.from_min_x, c.from_max_x = 0.0, 1.0
c.to_min_z_rot, c.to_max_z_rot = 0.0, math.radians(90)
c.map_to_z_from = 'X'
update()
emit("transform_loc_rot_world", evaluated(arm, "O"))

arm, e = setup()
c = con(arm, "O", 'TRANSFORM', arm, "P")
c.owner_space = c.target_space = 'LOCAL'
c.map_from, c.map_to = 'SCALE', 'SCALE'
c.from_min_y_scale, c.from_max_y_scale = 0.5, 1.0
c.to_min_x_scale, c.to_max_x_scale = 1.0, 3.0
c.map_to_x_from = 'Y'
c.use_motion_extrapolate = True
update()
emit("transform_scale_extrap", evaluated(arm, "O"))

# --- Track To / Locked Track ---
arm, e = setup()
c = con(arm, "O", 'TRACK_TO', arm, "P")
c.head_tail = 0.5
update()
emit("trackto_default", evaluated(arm, "O"))

arm, e = setup()
c = con(arm, "O", 'TRACK_TO', arm, "P")
c.track_axis, c.up_axis = 'TRACK_Y', 'UP_Z'
update()
emit("trackto_y_upz", evaluated(arm, "O"))

arm, e = setup()
c = con(arm, "O", 'TRACK_TO', arm, "P")
c.track_axis, c.up_axis, c.use_target_z = 'TRACK_NEGATIVE_X', 'UP_Y', True
update()
emit("trackto_negx_targetz", evaluated(arm, "O"))

arm, e = setup()
c = con(arm, "O", 'LOCKED_TRACK', arm, "P")
update()
emit("lockedtrack_default", evaluated(arm, "O"))

arm, e = setup()
c = con(arm, "O", 'LOCKED_TRACK', arm, "P")
c.track_axis, c.lock_axis = 'TRACK_NEGATIVE_Z', 'LOCK_X'
update()
emit("lockedtrack_negz_lockx", evaluated(arm, "O"))

# --- Limit Distance ---
for mode, dist in (('LIMITDIST_INSIDE', 0.5), ('LIMITDIST_OUTSIDE', 3.0), ('LIMITDIST_ONSURFACE', 1.0)):
    arm, e = setup()
    c = con(arm, "O", 'LIMIT_DISTANCE', arm, "P")
    c.limit_mode, c.distance = mode, dist
    update()
    emit("limitdist_" + mode.split("_")[1].lower(), evaluated(arm, "O"))

# --- Maintain Volume ---
arm, e = setup()
c = con(arm, "O", 'MAINTAIN_VOLUME')
update()
emit("volume_world", evaluated(arm, "O"))
arm, e = setup()
c = con(arm, "O", 'MAINTAIN_VOLUME')
c.owner_space = 'LOCAL'
c.free_axis, c.mode, c.volume = 'SAMEVOL_X', 'UNIFORM', 1.5
update()
emit("volume_local_uniform", evaluated(arm, "O"))

# --- Action ---
def action_case(name, mix):
    arm, e = setup()
    pb = arm.pose.bones["O"]
    saved = (pb.location.copy(), pb.rotation_quaternion.copy(), pb.scale.copy())
    pb.location, pb.rotation_quaternion, pb.scale = (0, 0, 0), (1, 0, 0, 0), (1, 1, 1)
    for prop in ("location", "rotation_quaternion", "scale"):
        pb.keyframe_insert(prop, frame=1)
    pb.location = (0.0, 0.5, 0.2)
    pb.rotation_quaternion = Euler((0.0, 0.0, 0.6), 'XYZ').to_quaternion()
    pb.scale = (1.0, 1.5, 1.0)
    for prop in ("location", "rotation_quaternion", "scale"):
        pb.keyframe_insert(prop, frame=11)
    ad = arm.animation_data
    act, slot = ad.action, ad.action_slot
    for layer in act.layers:
        for strip in layer.strips:
            for bag in strip.channelbags:
                for fc in bag.fcurves:
                    for k in fc.keyframe_points:
                        k.interpolation = 'LINEAR'
    ad.action = None
    pb.location, pb.rotation_quaternion, pb.scale = saved
    c = con(arm, "O", 'ACTION', arm, "P")
    c.action = act
    c.action_slot = slot
    c.transform_channel = 'LOCATION_X'
    c.target_space = 'LOCAL'
    c.min, c.max = 0.0, 0.5
    c.frame_start, c.frame_end = 1, 11
    c.mix_mode = mix
    update()
    emit(name, evaluated(arm, "O"))


action_case("action_before_split", 'BEFORE_SPLIT')
action_case("action_after_full", 'AFTER_FULL')
action_case("action_before_full", 'BEFORE_FULL')

# --- Spaces on the older constraints ---
arm, e = setup()
c = con(arm, "O", 'COPY_ROTATION', arm, "P")
c.owner_space = c.target_space = 'LOCAL'
update()
emit("copyrot_local", evaluated(arm, "O"))

arm, e = setup()
c = con(arm, "C", 'COPY_LOCATION', arm, "P")
c.owner_space = c.target_space = 'LOCAL_WITH_PARENT'
update()
emit("copyloc_localparent", evaluated(arm, "C"))

arm, e = setup(arm_xform=True)
c = con(arm, "O", 'COPY_LOCATION', e)
c.use_y = False
update()
emit("copyloc_object_world", arm.matrix_world @ evaluated(arm, "O"))

arm, e = setup(arm_xform=True)
c = con(arm, "C", 'LIMIT_ROTATION')
c.owner_space = 'POSE'
c.use_limit_z, c.min_z, c.max_z = True, -0.1, 0.1
update()
emit("limitrot_pose", evaluated(arm, "C"))

out.append("// drivers")


# --- Driver variables (a SUM driver with one variable on an object property) ---
def driver_value(setup_var, arm_xform=True):
    arm, e = setup(arm_xform)
    arm["d"] = 0.0
    fc = arm.driver_add('["d"]')
    d = fc.driver
    d.type = 'SUM'
    v = d.variables.new()
    setup_var(v, arm, e)
    update()
    dg = bpy.context.evaluated_depsgraph_get()
    return arm.evaluated_get(dg)["d"]


def transforms(bone, ttype, space, rot_mode='AUTO'):
    def f(v, arm, e):
        v.type = 'TRANSFORMS'
        t = v.targets[0]
        t.id = arm
        t.bone_target = bone
        t.transform_type = ttype
        t.transform_space = space
        t.rotation_mode = rot_mode
    return f


for space in ('WORLD_SPACE', 'TRANSFORM_SPACE', 'LOCAL_SPACE'):
    emit_value("var_P_rotx_" + space.split("_")[0].lower(), driver_value(transforms("P", 'ROT_X', space)))
emit_value("var_C_locy_local", driver_value(transforms("C", 'LOC_Y', 'LOCAL_SPACE')))
emit_value("var_C_locy_world", driver_value(transforms("C", 'LOC_Y', 'WORLD_SPACE')))
emit_value("var_P_scaleavg_world", driver_value(transforms("P", 'SCALE_AVG', 'WORLD_SPACE')))
emit_value("var_P_rotw_world_quat", driver_value(transforms("P", 'ROT_W', 'WORLD_SPACE', 'QUATERNION')))
emit_value("var_C_twisty_local", driver_value(transforms("C", 'ROT_Y', 'LOCAL_SPACE', 'SWING_TWIST_Y')))


def rotdiff(v, arm, e):
    v.type = 'ROTATION_DIFF'
    for i, b in enumerate(("P", "Q")):
        v.targets[i].id = arm
        v.targets[i].bone_target = b


emit_value("var_rotdiff_PQ", driver_value(rotdiff))


def dist_obj(v, arm, e):
    v.type = 'LOC_DIFF'
    v.targets[0].id = arm
    v.targets[0].bone_target = "P"
    v.targets[1].id = e


emit_value("var_dist_P_E", driver_value(dist_obj))


def dist_local(v, arm, e):
    v.type = 'LOC_DIFF'
    for i, b in enumerate(("O", "C")):
        v.targets[i].id = arm
        v.targets[i].bone_target = b
        v.targets[i].transform_space = 'TRANSFORM_SPACE'


emit_value("var_dist_O_C_transform", driver_value(dist_local))

out.append("// expressions")
ns = dict(bpy.app.driver_namespace)
VARS = {"a": 1.5, "b": -0.25, "c": 3.0}
EXPRS = [
    "a + b * 2 ** 3", "-2 ** 2", "(a + b) * c", "a - b - c", "2 ** 3 ** 2", "a / b", "7 % 3", "-7 % 3", "7 // 2",
    "-7 // 2", "a if b > 0 else c", "a < c < 4", "1 < a < 1.2", "not b", "a and b", "0 and a", "b or c", "0 or c",
    "a == 1.5", "a != 1.5", "max(a, b, c)", "min(a, b)", "abs(b)", "sqrt(c)", "sin(a) + cos(b)", "atan2(a, c)",
    "degrees(pi / 3)", "radians(90)", "floor(-a)", "ceil(b)", "round(2.5)", "round(3.5)", "round(-a)", "pow(c, 0.5)",
    "exp(1)", "log(c)", "log(8, 2)", "fmod(-7, 3)", "clamp(a * 5, 0, 1)", "clamp(b)", "lerp(1, 3, 0.25)",
    "smoothstep(0, 2, a)", "tan(b) * 2", "asin(b) + acos(b)", "atan(c)", "trunc(-a)", "int(c / 2)", "-a ** 2 + +c",
    "True + True", "a >= 1.5 and c <= 3", "(a > 2) + (b < 0) * 2",
]
for expr in EXPRS:
    out.append('    { "%s", %.9g },' % (expr, float(eval(expr, ns, VARS))))

print("\n".join(out))

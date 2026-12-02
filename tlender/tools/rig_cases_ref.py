# Synthetic rig with what the user's Rigify, Auto-Rig Pro and hand-made rigs needed (tlender_tests blend-rigs):
#   blender -b --factory-startup --python tools/rig_cases_ref.py -- tests/data/rigs/cases.blend
# then tools/rig_compare_ref.py on it writes tests/data/rigs/cases.txt (the poses Blender evaluates):
#   blender -b --factory-startup tests/data/rigs/cases.blend --python tools/rig_compare_ref.py -- tests/data/rigs/cases.txt 4 5
# Inside: an IK/FK switch whose influence is a driver with a Generator (1 - x, Rigify), a connected bone with Copy
# Transforms (Blender keeps its head), bones in ZXY order with Copy / Limit Rotation (legacy and 4.2+ limits), Copy
# Scale (uniform, power, additive offset), Copy Transforms mixes and Remove Target Shear, Stretch To in every volume and
# axis mode with bulge limits, a constraint in Custom Space without its object (invalid in Blender), a mesh with
# Preserve Volume on scaled bones and B-Bones, a Mirror (merged seam) before the Armature, shape keys (relative key,
# vertex group, slider range, a driver from a bone) under a Mirror + Armature, and an object with Relative Parenting.
import bpy, sys, math, bmesh
from mathutils import Vector, Euler, Matrix

out = sys.argv[sys.argv.index("--") + 1]
bpy.ops.wm.read_factory_settings(use_empty=True)
arm = bpy.data.armatures.new("CasesRig")
rig = bpy.data.objects.new("CasesRig", arm)
bpy.context.scene.collection.objects.link(rig)
bpy.context.view_layer.objects.active = rig
bpy.ops.object.mode_set(mode='EDIT')
E = arm.edit_bones


def eb(name, head, tail, parent=None, connect=False, roll=0.0, deform=True, segments=1):
    b = E.new(name)
    b.head, b.tail, b.roll = head, tail, roll
    b.parent = E[parent] if parent else None
    b.use_connect = connect
    b.use_deform = deform
    b.bbone_segments = segments
    return b


eb("root", (0, 0, 0), (0, 0.5, 0), deform=False)
# IK/FK switch (Rigify): ORG copies fk, then ik with influence = 1 - IK_FK (Generator)
eb("props", (2, 0, 0), (2, 0.2, 0), "root", deform=False)
eb("fk", (0, 0, 1), (0, 0, 2), "root", deform=False)
eb("ik", (0.3, 0, 1), (0.6, 0, 2), "root", deform=False)
eb("org", (0, 0, 1), (0, 0, 2), "root", deform=False)
# connected bone with Copy Transforms: keeps its head on the parent's tail
eb("chain_a", (1, 0, 0), (1, 0, 1), "root")
eb("chain_b", (1, 0, 1), (1, 0.3, 2), "chain_a", connect=True)
eb("away", (3, 1, 1), (3, 1.5, 1.5), "root", deform=False)
# Euler orders
eb("heel_tgt", (-1, 0, 0), (-1, 0.3, 0), "root", deform=False)
eb("heel_roll", (-1, 0.5, 0), (-1, 0.7, 0), "root", deform=False)
eb("heel_limit", (-1, 1, 0), (-1, 1.2, 0), "heel_roll", deform=False)
# Copy Scale / Copy Transforms variants
eb("scale_src", (-2, 0, 0), (-2, 0.4, 0.1), "root", deform=False)
for i, n in enumerate(["sc_uniform", "sc_power", "sc_add", "ct_before", "ct_after_split", "ct_shear"]):
    eb(n, (-2 - 0.3 * i, 1, 0), (-2 - 0.3 * i, 1.3, 0.2), "root", deform=False)
# Stretch To variants
eb("str_tgt", (4, 0, 2), (4, 0.2, 2), "root", deform=False)
for i, n in enumerate(["str_xz", "str_x", "str_z", "str_none", "str_keepx", "str_keepz", "str_bulge"]):
    eb(n, (4 + 0.2 * i, 0, 0), (4 + 0.2 * i, 0, 0.8), "root", deform=False)
eb("custom_space", (5, 1, 0), (5, 1.3, 0), "root", deform=False)
# deform chain for the meshes: B-Bones and a scaled bone
eb("d0", (0, -2, 0), (0, -2, 1), "root", segments=4)
eb("d1", (0, -2, 1), (0, -2, 2), "d0", connect=True, segments=4)
eb("d2", (0, -2, 2), (0, -2, 3), "d1", connect=True)
eb("skull", (0, -4, 1), (0, -4, 1.5), "root")
eb("jaw", (0, -4, 1), (0, -4.4, 0.8), "skull")
eb("rel_parent", (2, -2, 0), (2, -2, 0.5), "root", deform=False)
arm.edit_bones["rel_parent"].use_relative_parent = True
bpy.ops.object.mode_set(mode='POSE')
P = rig.pose.bones
for p in P:
    p.rotation_mode = 'QUATERNION'
for n in ("heel_tgt", "heel_roll", "heel_limit"):
    P[n].rotation_mode = 'ZXY'
P["props"]["IK_FK"] = 0.3
P["props"].id_properties_ui("IK_FK").update(min=0.0, max=1.0)


def con(bone, type, target=None, **kw):
    c = P[bone].constraints.new(type)
    if target:
        c.target = rig
        c.subtarget = target
    for k, v in kw.items():
        setattr(c, k, v)
    return c


con("org", 'COPY_TRANSFORMS', "fk")
c = con("org", 'COPY_TRANSFORMS', "ik")
fc = c.driver_add("influence")
fc.driver.type = 'SUM'
v = fc.driver.variables.new()
v.type = 'SINGLE_PROP'
v.targets[0].id = rig
v.targets[0].data_path = 'pose.bones["props"]["IK_FK"]'
for m in list(fc.modifiers):
    fc.modifiers.remove(m)
g = fc.modifiers.new('GENERATOR')
g.coefficients = (1.0, -1.0)
con("chain_b", 'COPY_TRANSFORMS', "away")
con("heel_roll", 'COPY_ROTATION', "heel_tgt", use_x=True, use_y=False, use_z=False, owner_space='LOCAL', target_space='LOCAL')
con("heel_roll", 'LIMIT_ROTATION', use_limit_x=True, min_x=-math.radians(60), max_x=0.0, owner_space='LOCAL',
    use_legacy_behavior=True)
con("heel_limit", 'LIMIT_ROTATION', use_limit_x=True, use_limit_z=True, min_x=-0.4, max_x=0.5, min_z=2.5, max_z=3.5,
    owner_space='LOCAL', use_legacy_behavior=False)
con("sc_uniform", 'COPY_SCALE', "scale_src", use_make_uniform=True)
con("sc_power", 'COPY_SCALE', "scale_src", power=0.5, use_y=False)
con("sc_add", 'COPY_SCALE', "scale_src", use_offset=True, use_add=True)
con("ct_before", 'COPY_TRANSFORMS', "scale_src", mix_mode='BEFORE')
con("ct_after_split", 'COPY_TRANSFORMS', "scale_src", mix_mode='AFTER_SPLIT')
con("ct_shear", 'COPY_TRANSFORMS', "sc_uniform", remove_target_shear=True, mix_mode='BEFORE_FULL')
for n, vol, keep in (("str_xz", 'VOLUME_XZX', 'SWING_Y'), ("str_x", 'VOLUME_X', 'SWING_Y'), ("str_z", 'VOLUME_Z', 'SWING_Y'),
                     ("str_none", 'NO_VOLUME', 'SWING_Y'), ("str_keepx", 'VOLUME_XZX', 'PLANE_X'),
                     ("str_keepz", 'VOLUME_XZX', 'PLANE_Z'), ("str_bulge", 'VOLUME_XZX', 'SWING_Y')):
    c = con(n, 'STRETCH_TO', "str_tgt", volume=vol, keep_axis=keep)
    if n == "str_bulge":
        c.bulge = 1.6
        c.use_bulge_min = c.use_bulge_max = True
        c.bulge_min, c.bulge_max, c.bulge_smooth = 0.7, 1.4, 0.3
con("custom_space", 'COPY_LOCATION', "away", target_space='CUSTOM')  # no space object: invalid, does nothing
bpy.ops.object.mode_set(mode='OBJECT')
# a driver from a bone moves a shape key
P["jaw"].rotation_quaternion = (1, 0, 0, 0)


def add_mesh(name, verts, faces, groups, mods_before=(), pv=False):
    me = bpy.data.meshes.new(name)
    me.from_pydata(verts, [], faces)
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    ob.parent = rig
    for gname, fn in groups:
        vg = ob.vertex_groups.new(name=gname)
        for i, co in enumerate(verts):
            w = fn(Vector(co))
            if w > 0:
                vg.add([i], w, 'REPLACE')
    for kind, kw in mods_before:
        m = ob.modifiers.new(kind.lower(), kind)
        for k, v in kw.items():
            setattr(m, k, v)
    m = ob.modifiers.new("Armature", 'ARMATURE')
    m.object = rig
    m.use_deform_preserve_volume = pv
    return ob


def tube(x0, y0, z0, z1, rings, seg, radius, half=False):
    verts, faces = [], []
    n = seg // 2 + 1 if half else seg
    for r in range(rings + 1):
        z = z0 + (z1 - z0) * r / rings
        for k in range(n):
            a = (math.pi * k / (n - 1)) if half else (2 * math.pi * k / seg)
            verts.append((x0 + radius * math.sin(a) * (1 if not half else 1), y0 + radius * math.cos(a), z))
    for r in range(rings):
        for k in range(n - (1 if half else 0)):
            k2 = (k + 1) % n
            faces.append((r * n + k, r * n + k2, (r + 1) * n + k2, (r + 1) * n + k))
    return verts, faces


def wz(lo, hi):
    return lambda c: max(0.0, min(1.0, 1.0 - abs(c.z - (lo + hi) / 2) / ((hi - lo) / 2 + 0.3)))


# Preserve Volume on B-Bones and a scaled bone
v, f = tube(0, -2, 0, 3, 12, 12, 0.3)
add_mesh("PV_Tube", v, f, [("d0", wz(0, 1)), ("d1", wz(1, 2)), ("d2", wz(2, 3))], pv=True)
# Mirror (merge on the seam, mirrored groups) before an Armature with Preserve Volume
v, f = tube(0, -3, 0, 3, 8, 12, 0.4, half=True)
add_mesh("Mirror_Half", v, f, [("d0", wz(0, 1.2)), ("d1", wz(1, 2.2)), ("d2", wz(2, 3))],
         mods_before=[('MIRROR', dict(use_axis=(True, False, False), use_mirror_merge=True, merge_threshold=0.01,
                                      use_mirror_vertex_groups=True))], pv=True)
# Shape keys under Mirror + Armature: relative key, vertex group, slider range, a bone driver
v, f = tube(0, -4, 0.6, 1.4, 6, 12, 0.35, half=True)
face = add_mesh("Face", v, f, [("skull", lambda c: 1.0 if c.z > 1.0 else 0.4), ("jaw", lambda c: 0.0 if c.z > 1.0 else 0.6),
                               ("Smile", lambda c: max(0.0, 1.0 - abs(c.z - 0.9) * 3))],
                mods_before=[('MIRROR', dict(use_axis=(True, False, False), use_mirror_merge=True, merge_threshold=0.01))])
face.shape_key_add(name="Basis")
for name, d in (("Open", Vector((0, 0.05, -0.15))), ("Smile", Vector((0.08, 0, 0.05))), ("Wide", Vector((0.1, 0, 0)))):
    kb = face.shape_key_add(name=name, from_mix=False)
    for i, p in enumerate(kb.data):
        if p.co.z < 1.1:
            p.co += d * (1.2 - p.co.z)
kb = face.data.shape_keys.key_blocks
kb["Smile"].vertex_group = "Smile"
kb["Smile"].slider_min, kb["Smile"].slider_max = -0.5, 1.5
kb["Wide"].relative_key = kb["Smile"]
fc = kb["Open"].driver_add("value")
fc.driver.type = 'SCRIPTED'
fc.driver.expression = "rx * 2"
v = fc.driver.variables.new()
v.name, v.type = "rx", 'TRANSFORMS'
v.targets[0].id = rig
v.targets[0].bone_target = "jaw"
v.targets[0].transform_type = 'ROT_X'
v.targets[0].transform_space = 'LOCAL_SPACE'
# Relative Parenting: the object follows the bone's deformation
cube = bpy.data.objects.new("RelChild", bpy.data.meshes.new("RelChild"))
bm = bmesh.new()
bmesh.ops.create_cube(bm, size=0.2)
bm.to_mesh(cube.data)
bm.free()
bpy.context.scene.collection.objects.link(cube)
cube.parent = rig
cube.parent_type = 'BONE'
cube.parent_bone = "rel_parent"
cube.matrix_world = Matrix.Translation((2.2, -2, 0.3))
bpy.context.view_layer.update()
bpy.ops.wm.save_as_mainfile(filepath=out, compress=True, copy=True)
print("gravado:", out)

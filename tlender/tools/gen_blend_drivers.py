# Drivers of every kind a real rig uses, in one .blend per Blender version, with the values that Blender evaluates
# (tlender_tests blend-drivers compares the import against them; tools/blend_drivers_verify.py checks an export).
#
#   blender -b -y --factory-startup --python tools/gen_blend_drivers.py -- tests/data/blend_drivers/drivers_<NNN>
#
# writes <out>.blend and <out>.txt. -y: the Python expressions (hypot, use_self...) only run with autoexec.
# The .txt: "frame F", then for every driven value "val <kind> <object> <path> <index> <value>" (kind: OB the object,
# AR its armature data, KE its mesh's shape keys, NT its first material's node tree, CA / LA its camera / light data)
# and the pose matrix of every bone, "bone <name> <16 floats, row major>", and "obj <name> <16 floats>" (world).
import bpy, sys, math

out = sys.argv[sys.argv.index("--") + 1]
V = bpy.app.version
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
sc.frame_start, sc.frame_end = 1, 12
sc.render.fps = 24
col = sc.collection

# --- Armature -----------------------------------------------------------------------------------------------------
arm = bpy.data.armatures.new("DrvRigData")
rig = bpy.data.objects.new("DrvRig", arm)
col.objects.link(rig)
bpy.context.view_layer.objects.active = rig
bpy.ops.object.mode_set(mode='EDIT')
E = arm.edit_bones


def eb(name, head, tail, parent=None, segments=1):
    b = E.new(name)
    b.head, b.tail = head, tail
    b.parent = E[parent] if parent else None
    b.bbone_segments = segments
    return b


eb("root", (0, 0, 0), (0, 0.5, 0))
eb("ctrl", (0, 0, 1), (0, 0.3, 1.2), "root")
eb("props", (1, 0, 0), (1, 0.2, 0), "root")
eb("tgt", (2, 1, 1), (2, 1.3, 1), "root")
eb("eul_xyz", (0, 1, 0), (0, 1.5, 0.2), "root")
eb("eul_zxy", (0.5, 1, 0), (0.5, 1.4, 0.3), "root")
eb("eul_part", (1, 1, 0), (1, 1.5, 0), "root")
eb("hidden", (1.5, 1, 0), (1.5, 1.2, 0), "root")
eb("ik_a", (3, 0, 0), (3, 0.1, 1), "root")
eb("ik_b", (3, 0.1, 1), (3, 0, 2), "ik_a").use_connect = True
eb("ct", (4, 0, 0), (4, 0.3, 0), "root")
eb("ld", (4.5, 0, 0), (4.5, 0.3, 0), "root")
eb("st", (5, 0, 0), (5, 0, 0.8), "root")
eb("bb", (6, 0, 0), (6, 0, 2), "root", segments=4)
eb("drv_out", (7, 0, 0), (7, 0.3, 0), "root")
eb("fm", (7.5, 0, 0), (7.5, 0.3, 0), "root")
eb("wsrc_a", (8, 0, 0), (8, 0.3, 0), "root")
eb("wsrc_b", (8, 2, 0), (8, 2.3, 0), "root")
eb("warm", (8, 1, 0), (8, 1.3, 0))
bpy.ops.object.mode_set(mode='POSE')
P = rig.pose.bones
for n in ("eul_xyz", "eul_part", "hidden", "ct", "ld", "st", "drv_out", "fm"):
    P[n].rotation_mode = 'XYZ'
P["eul_zxy"].rotation_mode = 'ZXY'
P["props"]["switch"] = 0.0
P["props"]["mode"] = 0
P["props"]["flag"] = False
P["props"].id_properties_ui("switch").update(min=0.0, max=1.0)

ik = P["ik_b"].constraints.new('IK')
ik.name = "IK"
ik.target, ik.subtarget, ik.chain_count = rig, "tgt", 2
cl = P["ct"].constraints.new('COPY_LOCATION')
cl.name = "CopyLoc"
cl.target, cl.subtarget = rig, "ctrl"
ld = P["ld"].constraints.new('LIMIT_DISTANCE')
ld.name = "LimitDist"
ld.target, ld.subtarget, ld.distance = rig, "tgt", 1.0
st = P["st"].constraints.new('STRETCH_TO')
st.name = "StretchTo"
st.target, st.subtarget = rig, "tgt"
ac = P["warm"].constraints.new('ARMATURE')
ac.name = "Armature"
for n in ("wsrc_a", "wsrc_b"):
    t = ac.targets.new()
    t.target, t.subtarget, t.weight = rig, n, 0.5

# controls animated over the frames
ctrl, props = P["ctrl"], P["props"]
ctrl.rotation_mode = 'QUATERNION'
KEYS = [
    (1, (0, 0, 0), (1, 0, 0, 0), (1, 1, 1), 0.0, 0),
    (4, (0.3, -0.2, 0.5), (0.9, 0.3, 0.2, 0.1), (1.4, 0.7, 1.1), 0.35, 1),
    (7, (-0.4, 0.6, 0.1), (0.8, -0.2, 0.5, 0.3), (0.8, 1.3, 0.9), 0.8, 2),
    (10, (0.2, 0.1, -0.3), (0.7, 0.1, -0.4, 0.6), (1.2, 1.6, 0.6), 1.0, 3),
]
for f, loc, q, s, sw, mode in KEYS:
    ctrl.location, ctrl.rotation_quaternion, ctrl.scale = loc, q, s
    props["switch"], props["mode"] = sw, mode
    for p in ("location", "rotation_quaternion", "scale"):
        ctrl.keyframe_insert(p, frame=f, group="ctrl")
    props.keyframe_insert('["switch"]', frame=f, group="props")
    props.keyframe_insert('["mode"]', frame=f, group="props")
for f, y in ((1, 0.4), (10, -0.6)):  # eul_part: Y keyed, X driven
    P["eul_part"].rotation_euler[1] = y
    P["eul_part"].keyframe_insert("rotation_euler", index=1, frame=f)
bpy.ops.object.mode_set(mode='OBJECT')

DRIVEN = []  # (kind, object, owner ID, path, index)


def var(d, name, vtype='SINGLE_PROP', **kw):
    v = d.variables.new()
    v.name, v.type = name, vtype
    for k, (key, val) in enumerate(kw.items()):
        pass
    return v


def sp(d, name, idb, path, id_type='OBJECT'):
    v = d.variables.new()
    v.name, v.type = name, 'SINGLE_PROP'
    v.targets[0].id_type = id_type
    v.targets[0].id = idb
    v.targets[0].data_path = path
    return v


def tc(d, name, ob, bone, ttype, space='WORLD_SPACE', rmode='AUTO'):
    v = d.variables.new()
    v.name, v.type = name, 'TRANSFORMS'
    t = v.targets[0]
    t.id, t.bone_target, t.transform_type, t.transform_space = ob, bone, ttype, space
    t.rotation_mode = rmode
    return v


def drv(kind, ob, idb, path, index=-1, dtype='SCRIPTED', expr="var"):
    fc = idb.driver_add(path, index) if index >= 0 else idb.driver_add(path)
    if isinstance(fc, list):
        fc = fc[0]
    fc.driver.type = dtype
    if dtype == 'SCRIPTED':
        fc.driver.expression = expr
    DRIVEN.append((kind, ob.name, idb, path, max(index, 0)))
    return fc.driver, fc


SW = 'pose.bones["props"]["switch"]'
# Euler rotations of bones in Euler mode (Rigify's finger curls: (1-sy)*pi from a scale)
d, _ = drv("OB", rig, rig, 'pose.bones["eul_xyz"].rotation_euler', 0, expr="(1-sy)*pi")
sp(d, "sy", rig, 'pose.bones["ctrl"].scale.y')
d, _ = drv("OB", rig, rig, 'pose.bones["eul_xyz"].rotation_euler', 1, dtype='SUM')
tc(d, "r", rig, "ctrl", 'ROT_Y', 'TRANSFORM_SPACE')
d, _ = drv("OB", rig, rig, 'pose.bones["eul_xyz"].rotation_euler', 2, dtype='AVERAGE')
sp(d, "a", rig, SW)
sp(d, "b", rig, 'pose.bones["ctrl"].location.x')
d, _ = drv("OB", rig, rig, 'pose.bones["eul_zxy"].rotation_euler', 0, expr="var*2")
tc(d, "var", rig, "ctrl", 'LOC_Z', 'WORLD_SPACE')
d, _ = drv("OB", rig, rig, 'pose.bones["eul_zxy"].rotation_euler', 2, expr="var + 0.3")
tc(d, "var", rig, "ctrl", 'ROT_Z', 'LOCAL_SPACE', 'ZXY')
d, _ = drv("OB", rig, rig, 'pose.bones["eul_part"].rotation_euler', 0, expr="sin(frame/3)")
# visibility and constraint switches
if V >= (5, 0, 0):
    d, _ = drv("OB", rig, rig, 'pose.bones["hidden"].hide', expr="var > 0.5")
else:
    d, _ = drv("AR", rig, arm, 'bones["hidden"].hide', expr="var > 0.5")
sp(d, "var", rig, SW)
d, _ = drv("OB", rig, rig, 'pose.bones["ik_b"].constraints["IK"].mute', expr="var < 0.5")
sp(d, "var", rig, SW)
d, _ = drv("OB", rig, rig, 'pose.bones["ik_b"].constraints["IK"].influence', dtype='MAX')
sp(d, "a", rig, SW)
sp(d, "b", rig, 'pose.bones["ctrl"].scale[2]')
d, _ = drv("OB", rig, rig, 'pose.bones["ik_b"].constraints["IK"].use_stretch', expr="var < 0.95")
sp(d, "var", rig, SW)
d, _ = drv("OB", rig, rig, 'pose.bones["ct"].constraints["CopyLoc"].head_tail', dtype='SUM')
sp(d, "var", rig, SW)
d, _ = drv("OB", rig, rig, 'pose.bones["ct"].constraints["CopyLoc"].use_y', expr="var < 0.6")
sp(d, "var", rig, SW)
d, _ = drv("OB", rig, rig, 'pose.bones["ld"].constraints["LimitDist"].distance', expr="0.5 + var")
v = d.variables.new()
v.name, v.type = "var", 'LOC_DIFF'
v.targets[0].id, v.targets[0].bone_target = rig, "ctrl"
v.targets[1].id, v.targets[1].bone_target = rig, "tgt"
d, _ = drv("OB", rig, rig, 'pose.bones["st"].constraints["StretchTo"].rest_length', expr="1 + var*0.5")
sp(d, "var", rig, SW)
d, _ = drv("OB", rig, rig, 'pose.bones["st"].constraints["StretchTo"].bulge', expr="1 + var")
sp(d, "var", rig, SW)
d, _ = drv("OB", rig, rig, 'pose.bones["warm"].constraints["Armature"].targets[1].weight', expr="var")
sp(d, "var", rig, SW)
# the armature data: rest B-Bone ease (Rigify's rubber tweak) and a pose B-Bone value
d, _ = drv("AR", rig, arm, 'bones["bb"].bbone_easein', expr="var*2")
sp(d, "var", rig, SW)
d, _ = drv("AR", rig, arm, 'bones["bb"].bbone_easeout', dtype='SUM')
tc(d, "var", rig, "ctrl", 'SCALE_Y', 'TRANSFORM_SPACE')
d, _ = drv("OB", rig, rig, 'pose.bones["bb"].bbone_curveinx', expr="var * 0.3")
v = d.variables.new()
v.name, v.type = "var", 'ROTATION_DIFF'
v.targets[0].id, v.targets[0].bone_target = rig, "ctrl"
v.targets[1].id, v.targets[1].bone_target = rig, "tgt"
# Transform Channel rotation modes and spaces
d, _ = drv("OB", rig, rig, 'pose.bones["drv_out"].location', 0, dtype='SUM')
tc(d, "w", rig, "ctrl", 'ROT_W', 'LOCAL_SPACE', 'QUATERNION')
d, _ = drv("OB", rig, rig, 'pose.bones["drv_out"].location', 1, dtype='SUM')
tc(d, "t", rig, "ctrl", 'ROT_Y', 'LOCAL_SPACE', 'SWING_TWIST_Y')
d, _ = drv("OB", rig, rig, 'pose.bones["drv_out"].location', 2, dtype='SUM')
tc(d, "s", rig, "ctrl", 'SCALE_AVG', 'WORLD_SPACE')
d, _ = drv("OB", rig, rig, 'pose.bones["drv_out"].scale', 0, expr="1 + m * 0.1")
sp(d, "m", rig, 'pose.bones["props"]["mode"]')
d, _ = drv("OB", rig, rig, 'pose.bones["drv_out"].scale', 1, dtype='MIN')
sp(d, "a", rig, 'pose.bones["ctrl"].scale[0]')
sp(d, "b", rig, 'pose.bones["ctrl"].scale.z')
d, _ = drv("OB", rig, rig, 'pose.bones["drv_out"].rotation_euler', 0, dtype='SUM')
tc(d, "s", rig, "ctrl", 'ROT_X', 'LOCAL_SPACE', 'SWING_TWIST_Y')
d, _ = drv("OB", rig, rig, 'pose.bones["drv_out"].rotation_euler', 1, dtype='SUM')
tc(d, "t", rig, "ctrl", 'ROT_X', 'LOCAL_SPACE', 'SWING_TWIST_X')
d, _ = drv("OB", rig, rig, 'pose.bones["drv_out"].rotation_euler', 2, dtype='SUM')
tc(d, "e", rig, "ctrl", 'ROT_Z', 'WORLD_SPACE', 'ZXY')
# F-modifiers on the driver's curve
d, fc = drv("OB", rig, rig, 'pose.bones["fm"].location', 0, expr="var")
sp(d, "var", rig, SW)
g = fc.modifiers[0] if len(fc.modifiers) else fc.modifiers.new('GENERATOR')
g.poly_order, g.coefficients = 2, (0.1, 0.5, 0.2)
d, fc = drv("OB", rig, rig, 'pose.bones["fm"].location', 1, expr="var")
sp(d, "var", rig, SW)
while len(fc.modifiers):
    fc.modifiers.remove(fc.modifiers[0])
fg = fc.modifiers.new('FNGENERATOR')
fg.function_type, fg.amplitude, fg.phase_multiplier, fg.phase_offset, fg.value_offset = 'SIN', 0.5, 2.0, 0.3, 0.1
d, fc = drv("OB", rig, rig, 'pose.bones["fm"].location', 2, expr="var")
sp(d, "var", rig, SW)
while len(fc.modifiers):
    fc.modifiers.remove(fc.modifiers[0])
fc.keyframe_points.insert(0.0, 0.0)
fc.keyframe_points.insert(1.0, 2.0)
lim = fc.modifiers.new('LIMITS')
lim.use_max_y, lim.max_y = True, 1.5
d, fc = drv("OB", rig, rig, 'pose.bones["fm"].scale', 0, expr="var * 2")
sp(d, "var", rig, SW)
while len(fc.modifiers):
    fc.modifiers.remove(fc.modifiers[0])
fc.keyframe_points.insert(0.0, 1.0)
fc.keyframe_points.insert(2.0, 3.0)
for k in fc.keyframe_points:
    k.interpolation = 'LINEAR'
stp = fc.modifiers.new('STEPPED')
stp.frame_step = 0.25
d, fc = drv("OB", rig, rig, 'pose.bones["fm"].scale', 1, expr="var * 3")
sp(d, "var", rig, SW)
while len(fc.modifiers):
    fc.modifiers.remove(fc.modifiers[0])
fc.keyframe_points.insert(0.0, 1.0)
fc.keyframe_points.insert(1.0, 2.0)
for k in fc.keyframe_points:
    k.interpolation = 'LINEAR'
fc.modifiers.new('CYCLES')
d, fc = drv("OB", rig, rig, 'pose.bones["fm"].scale', 2, expr="var")
sp(d, "var", rig, SW)
g = fc.modifiers[0] if len(fc.modifiers) else fc.modifiers.new('GENERATOR')
g.mode, g.poly_order, g.coefficients = 'POLYNOMIAL_FACTORISED', 1, (0.5, 1.0)
g.use_additive = True
# a muted driver and an invalid one: Blender leaves the value as it is
d, fc = drv("OB", rig, rig, 'pose.bones["fm"].rotation_euler', 0, expr="var + 1")
sp(d, "var", rig, SW)
fc.mute = True
d, fc = drv("OB", rig, rig, 'pose.bones["fm"].rotation_euler', 1, expr="var + 1")
sp(d, "var", None, SW)

# --- An empty with the Python expressions, many variables, use_self and the context properties ------------------
emp = bpy.data.objects.new("DrvEmpty", None)
col.objects.link(emp)
emp["base"] = 0.25
emp["driven"] = 0.0
d, _ = drv("OB", emp, emp, "location", 0, dtype='SUM')
for i in range(12):
    sp(d, "v%d" % i, rig, ('pose.bones["ctrl"].location[%d]' % (i % 3)) if i % 2 else SW)
d, _ = drv("OB", emp, emp, "location", 1, expr="self['base'] * 2 + frame * 0.01")
d.use_self = True
d, _ = drv("OB", emp, emp, "location", 2,
           expr="hypot(a, b) + log10(1 + abs(a)) + copysign(0.5, b - 0.5) + floor(frame / 3) * 0.1 + %s * tau / 100"
           % ("cbrt(8)" if V >= (4, 2, 0) else "pow(8, 1 / 3)"))  # cbrt: Python 3.11 (Blender 4.2+)
sp(d, "a", rig, SW)
sp(d, "b", rig, 'pose.bones["ctrl"].scale[1]')
d, _ = drv("OB", emp, emp, "rotation_euler", 0, expr="ctx * 0.1")
v = d.variables.new()
v.name, v.type = "ctx", 'CONTEXT_PROP'
v.targets[0].context_property, v.targets[0].data_path = 'ACTIVE_SCENE', "frame_current"
d, _ = drv("OB", emp, emp, "rotation_euler", 1, expr="fps / 240 + sinh(sw) + atanh(sw * 0.5) + log2(2 + sw) + fmod(frame, 4) * 0.01")
v = d.variables.new()
v.name, v.type = "fps", 'CONTEXT_PROP'
v.targets[0].context_property, v.targets[0].data_path = 'ACTIVE_SCENE', "render.fps"
sp(d, "sw", rig, SW)
d, _ = drv("OB", emp, emp, "rotation_euler", 2, expr="float(int(frame / 2)) * 0.05 + (0.2 if bool(sw > 0.5) else 0) + round(sw, 1)")
sp(d, "sw", rig, SW)
d, _ = drv("OB", emp, emp, "scale", 0, expr="max(0.5, min(2.0, 1 + sw))")
sp(d, "sw", rig, SW)
d, _ = drv("OB", emp, emp, "scale", 1, expr="1 + sw * 0.5 if sw < 0.5 else 2 - sw")
sp(d, "sw", rig, SW)
d, _ = drv("OB", emp, emp, '["driven"]', expr="frame * 2")
d, _ = drv("OB", emp, emp, "hide_render", expr="sw > 0.5")
sp(d, "sw", rig, SW)

# --- Mesh: shape keys, modifier, material ---------------------------------------------------------------------------
bpy.ops.mesh.primitive_cube_add(size=1, location=(0, -3, 0))
mesh = bpy.context.active_object
mesh.name = "DrvMesh"
mesh.shape_key_add(name="Basis")
ka = mesh.shape_key_add(name="KeyA")
kb = mesh.shape_key_add(name="KeyB")
for i, v in enumerate(ka.data):
    v.co.z += 0.3
for i, v in enumerate(kb.data):
    v.co.x += 0.2
key = mesh.data.shape_keys
d, _ = drv("KE", mesh, key, 'key_blocks["KeyA"].value', expr="var")
sp(d, "var", rig, SW)
d, _ = drv("KE", mesh, key, 'key_blocks["KeyB"].slider_max', expr="1 + var")
sp(d, "var", rig, SW)
d, _ = drv("KE", mesh, key, 'key_blocks["KeyB"].slider_min', expr="-var")
sp(d, "var", rig, SW)
d, _ = drv("KE", mesh, key, 'key_blocks["KeyB"].value', expr="frame / 5")
sub = mesh.modifiers.new("Subdivision", 'SUBSURF')
d, _ = drv("OB", mesh, mesh, 'modifiers["Subdivision"].levels', expr="1 if sw > 0.5 else 0")
sp(d, "sw", rig, SW)
d, _ = drv("OB", mesh, mesh, 'modifiers["Subdivision"].show_render', expr="sw < 0.9")
sp(d, "sw", rig, SW)
mat = bpy.data.materials.new("DrvMat")
mat.use_nodes = True
mesh.data.materials.append(mat)
nt = mat.node_tree
bsdf = nt.nodes["Principled BSDF"]
rough = [i for i, s in enumerate(bsdf.inputs) if s.identifier == "Roughness"][0]
d, _ = drv("NT", mesh, nt, 'nodes["Principled BSDF"].inputs[%d].default_value' % rough, expr="var * 0.5 + 0.1")
sp(d, "var", rig, SW)
d, _ = drv("NT", mesh, nt, 'nodes["Principled BSDF"].inputs[0].default_value', 1, expr="var")
sp(d, "var", rig, SW)
# a variable reading the shape key and one reading the material (other IDs)
d, _ = drv("OB", emp, emp, "scale", 2, expr="1 + k + r")
sp(d, "k", key, 'key_blocks["KeyA"].value', 'KEY')
sp(d, "r", mat, 'node_tree.nodes["Principled BSDF"].inputs[%d].default_value' % rough, 'MATERIAL')

# --- Camera and light data ------------------------------------------------------------------------------------------
cam_data = bpy.data.cameras.new("DrvCamData")
cam = bpy.data.objects.new("DrvCam", cam_data)
col.objects.link(cam)
sc.camera = cam
d, _ = drv("CA", cam, cam_data, "lens", expr="35 + var * 20")
sp(d, "var", rig, SW)
d, _ = drv("CA", cam, cam_data, "dof.aperture_fstop", expr="2.8 + frame * 0.1")
lamp_data = bpy.data.lights.new("DrvLampData", 'POINT')
lamp = bpy.data.objects.new("DrvLamp", lamp_data)
col.objects.link(lamp)
d, _ = drv("LA", lamp, lamp_data, "energy", expr="100 * frame")
d, _ = drv("LA", lamp, lamp_data, "color", 0, expr="1 - var * 0.5")
sp(d, "var", rig, SW)
d, _ = drv("OB", lamp, lamp, "location", 0, expr="lens / 10")
sp(d, "lens", cam_data, "lens", 'CAMERA')

# --- Hair particles shown by a driver (Transform Channel), as the user's rigs do -------------------------------------
bpy.ops.mesh.primitive_plane_add(size=1, location=(0, -6, 0))
hm = bpy.context.active_object
hm.name = "DrvHair"
hm.modifiers.new("ParticleSystem", 'PARTICLE_SYSTEM')
ps = hm.particle_systems[0]
ps.settings.type = 'HAIR'
ps.settings.count = 20
ps.settings.hair_length = 0.2
d, _ = drv("OB", hm, hm, 'modifiers["ParticleSystem"].show_viewport', expr="var > 0")
tc(d, "var", rig, "ctrl", 'LOC_X', 'TRANSFORM_SPACE')
d, _ = drv("OB", hm, hm, 'modifiers["ParticleSystem"].show_render', expr="var > 0.1")
tc(d, "var", rig, "ctrl", 'LOC_Y', 'TRANSFORM_SPACE')

bpy.ops.wm.save_as_mainfile(filepath=out + ".blend", compress=False)

# --- Reference ------------------------------------------------------------------------------------------------------
lines = []
bad = []
for f in (1, 3, 4, 6, 7, 9, 10, 12):
    sc.frame_set(f)
    sc.frame_set(f)  # 4.0-5.0 evaluate the Key's drivers before the armature's action (one frame late): settled values
    lines.append("frame %d" % f)
    for kind, obname, idb, path, index in DRIVEN:
        try:
            v = idb.path_resolve(path)
        except Exception as e:
            bad.append(path)
            continue
        try:
            v = v[index]
        except TypeError:
            pass
        lines.append("val %s %s %s %d %.9g" % (kind, obname, path, index, float(v)))
    for pb in rig.pose.bones:
        m = pb.matrix
        lines.append("bone %s %s" % (pb.name, " ".join("%.9g" % m[r][c] for r in range(4) for c in range(4))))
    for ob in (emp, lamp):
        m = ob.matrix_world
        lines.append("obj %s %s" % (ob.name, " ".join("%.9g" % m[r][c] for r in range(4) for c in range(4))))
invalid = []
for idb in (rig, arm, emp, key, nt, cam_data, lamp_data, lamp, hm):
    for fc in idb.animation_data.drivers:
        if not fc.driver.is_valid:
            invalid.append(fc.data_path + "[%d]" % fc.array_index)
lines.append("end")
open(out + ".txt", "w", encoding="utf-8").write("\n".join(lines) + "\n")
print("GEN_DRIVERS", bpy.app.version_string, len(DRIVEN), "drivers; inválidos no Blender:", invalid, "sem valor:", bad)

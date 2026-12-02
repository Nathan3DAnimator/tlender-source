# Writes tests/data/vcol_mods/vcol_mods.blend and vcol_mods.json for tests/test_vpaint.c (`tlender_tests vpaint`):
# color attributes (a byte color on the corners, a float color on the points, the default one second), a cube with
# colors under Mirror + Subdivision, a Mask by vertex group, and a Surface Deform and a Mesh Deform bound in the rest pose
# whose target / cage an armature then deforms. The .json has what Blender evaluates (counts, mean colors, positions).
#   blender -b --factory-startup --python tools/gen_vcol_mods_test.py -- <out dir>
import bpy, bmesh, json, math, os, sys

out_dir = sys.argv[sys.argv.index("--") + 1] if "--" in sys.argv else os.path.join(os.path.dirname(__file__), "..", "tests", "data", "vcol_mods")
os.makedirs(out_dir, exist_ok=True)

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene


def grid(name, size, cuts, z=0.0):
    me = bpy.data.meshes.new(name)
    bm = bmesh.new()
    bmesh.ops.create_grid(bm, x_segments=cuts, y_segments=cuts, size=size * 0.5)
    for v in bm.verts:
        v.co.z += z
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    scene.collection.objects.link(ob)
    return ob


def cube(name, half):
    me = bpy.data.meshes.new(name)
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=half * 2.0)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    scene.collection.objects.link(ob)
    return ob


def bind(ob, mod, op):
    with bpy.context.temp_override(object=ob, active_object=ob, selected_objects=[ob]):
        op(modifier=mod.name)


# --- Color attributes ---
vc = grid("VCPlane", 2.0, 3)
pt = vc.data.color_attributes.new("Pt", 'FLOAT_COLOR', 'POINT')
col = vc.data.color_attributes.new("Col", 'BYTE_COLOR', 'CORNER')
for i, v in enumerate(vc.data.vertices):
    pt.data[i].color = (v.co.x * 0.5 + 0.5, v.co.y * 0.5 + 0.5, 0.25, 1.0)
for li, loop in enumerate(vc.data.loops):
    c = vc.data.vertices[loop.vertex_index].co
    col.data[li].color_srgb = ((c.x * 0.5 + 0.5), 0.5 + 0.1 * (li % 3), (c.y * 0.5 + 0.5), 1.0)
vc.data.color_attributes.default_color_name = "Col"
vc.data.color_attributes.active_color_name = "Col"

# --- Colors through Mirror + Subdivision ---
cm = cube("VCMirror", 0.5)
cc = cm.data.color_attributes.new("Col", 'BYTE_COLOR', 'CORNER')
for p in cm.data.polygons:
    rgb = [(abs(p.normal.x)), (abs(p.normal.y)), (abs(p.normal.z))]
    if p.normal.x + p.normal.y + p.normal.z < 0:
        rgb = [0.2 + 0.6 * x for x in rgb]
    for li in p.loop_indices:
        cc.data[li].color_srgb = (rgb[0], rgb[1], rgb[2], 1.0)
cm.location = (4, 0, 0)
mm = cm.modifiers.new("Mirror", 'MIRROR')
mm.use_axis = (True, False, False)
mm.mirror_object = None
cm.data.transform(__import__("mathutils").Matrix.Translation((0.6, 0, 0)))  # off the plane: a separate mirrored copy
sm = cm.modifiers.new("Subdivision", 'SUBSURF')
sm.levels = 1

# --- Mask ---
mk = grid("MaskObj", 2.0, 4)
mk.location = (0, 4, 0)
g = mk.vertex_groups.new(name="keep")
g.add([v.index for v in mk.data.vertices if v.co.x > 0.1], 1.0, 'REPLACE')
g.add([v.index for v in mk.data.vertices if -0.1 <= v.co.x <= 0.1], 0.3, 'REPLACE')
ma = mk.modifiers.new("Mask", 'MASK')
ma.vertex_group = "keep"
ma.threshold = 0.5
mk2 = grid("MaskInv", 2.0, 4)
mk2.location = (4, 4, 0)
g2 = mk2.vertex_groups.new(name="keep")
g2.add([v.index for v in mk2.data.vertices if v.co.x > 0.1], 1.0, 'REPLACE')
ma2 = mk2.modifiers.new("Mask", 'MASK')
ma2.vertex_group = "keep"
ma2.invert_vertex_group = True

# --- Rig deforming the Surface Deform target and the Mesh Deform cage ---
arm = bpy.data.armatures.new("Rig")
rig = bpy.data.objects.new("Rig", arm)
scene.collection.objects.link(rig)
bpy.context.view_layer.objects.active = rig
bpy.ops.object.mode_set(mode='EDIT')
b = arm.edit_bones.new("B")
b.head = (0, 0, 0)
b.tail = (0, 0, 1)
bpy.ops.object.mode_set(mode='OBJECT')

tgt = grid("SDTarget", 2.0, 10)
tgt.location = (0, -4, 0)
gb = tgt.vertex_groups.new(name="B")
for v in tgt.data.vertices:
    gb.add([v.index], min(max((v.co.x + 1.0) * 0.5, 0.0), 1.0), 'REPLACE')
am = tgt.modifiers.new("Armature", 'ARMATURE')
am.object = rig
src = grid("SDSource", 1.2, 6, z=0.2)
src.location = (0, -4, 0)
sd = src.modifiers.new("SurfaceDeform", 'SURFACE_DEFORM')
sd.target = tgt
bpy.context.view_layer.update()
bind(src, sd, bpy.ops.object.surfacedeform_bind)

cage = cube("Cage", 1.0)
cage.location = (-4, 0, 0)
gc = cage.vertex_groups.new(name="B")
gc.add([v.index for v in cage.data.vertices if v.co.z > 0], 1.0, 'REPLACE')
ac = cage.modifiers.new("Armature", 'ARMATURE')
ac.object = rig
sme = bpy.data.meshes.new("MDSource")
bm = bmesh.new()
bmesh.ops.create_uvsphere(bm, u_segments=12, v_segments=8, radius=0.6)
bm.to_mesh(sme)
bm.free()
msrc = bpy.data.objects.new("MDSource", sme)
scene.collection.objects.link(msrc)
msrc.location = (-4, 0, 0)
md = msrc.modifiers.new("MeshDeform", 'MESH_DEFORM')
md.object = cage
md.precision = 5
bpy.context.view_layer.update()
bind(msrc, md, bpy.ops.object.meshdeform_bind)

# the pose: the bone moves and turns (the rig object stays: the meshes are not moved, only deformed)
pb = rig.pose.bones["B"]
pb.location = (0.0, 0.25, 0.0)  # the bone's local Y (its length axis) = world Z
pb.rotation_mode = 'XYZ'
pb.rotation_euler = (0.0, 0.0, math.radians(10))
bpy.context.view_layer.update()

dg = bpy.context.evaluated_depsgraph_get()


def evaluated(ob):
    e = ob.evaluated_get(dg)
    return e.to_mesh()


ref = {"blender": bpy.app.version_string}
me = vc.data
ref["plane_pt"] = [list(d.color) for d in me.color_attributes["Pt"].data]
ref["plane_col"] = [list(d.color) for d in me.color_attributes["Col"].data]  # linear
ref["plane_default"] = me.color_attributes.default_color_name
em = evaluated(cm)
ca = em.color_attributes["Col"]
n = len(ca.data)
ref["mirror_counts"] = [len(em.vertices), len(em.polygons), len(em.loops)]
ref["mirror_mean"] = [sum(d.color[k] for d in ca.data) / n for k in range(4)]
for name in ("MaskObj", "MaskInv"):
    e = evaluated(bpy.data.objects[name])
    ref[name] = [len(e.vertices), len(e.polygons)]
for name in ("SDSource", "MDSource", "SDTarget", "Cage"):
    e = evaluated(bpy.data.objects[name])
    ref[name] = [list(v.co) for v in e.vertices]
    ref[name + "_rest"] = [list(v.co) for v in bpy.data.objects[name].data.vertices]

bpy.ops.wm.save_as_mainfile(filepath=os.path.join(out_dir, "vcol_mods.blend"), compress=False)
with open(os.path.join(out_dir, "vcol_mods.json"), "w") as f:
    json.dump(ref, f)
print("vcol_mods: written to", out_dir)

# Run inside Blender: blender -b --factory-startup --python gen_blend_link_solo_tests.py -- <out_dir>
# The files of the M6b test (tlender_tests blend-links-solo): a library with a material and an action on their own and
# a character whose rig is NOT the mesh's parent (only its Armature modifier points to it), and a scene that links the
# material into a local cube's slot, the action into a local cube's animation, and makes a library override of the
# character (moved and posed). What Blender sees goes to <out_dir>/cena_solo.txt (the test compares with it).
import math
import os
import sys

import bpy

out = sys.argv[sys.argv.index("--") + 1]
libs = os.path.join(out, "libs")
os.makedirs(libs, exist_ok=True)
lib_path = os.path.join(libs, "solo.blend")


def box(name, z0, z1, rings):
    verts, faces = [], []
    zs = [z0 + (z1 - z0) * i / (rings - 1) for i in range(rings)]
    for z in zs:
        verts += [(-0.2, -0.2, z), (0.2, -0.2, z), (0.2, 0.2, z), (-0.2, 0.2, z)]
    for r in range(rings - 1):
        a, b = r * 4, (r + 1) * 4
        for k in range(4):
            faces.append((a + k, a + (k + 1) % 4, b + (k + 1) % 4, b + k))
    faces.append((3, 2, 1, 0))
    t = (rings - 1) * 4
    faces.append((t, t + 1, t + 2, t + 3))
    m = bpy.data.meshes.new(name)
    m.from_pydata(verts, [], faces)
    return m, zs


# the library: a material, an action (both with a fake user, nobody uses them there) and the character
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
mat = bpy.data.materials.new("Metal")
mat.use_nodes = True
bsdf = [n for n in mat.node_tree.nodes if n.type == "BSDF_PRINCIPLED"][0]
bsdf.inputs["Base Color"].default_value = (0.9, 0.1, 0.1, 1.0)
bsdf.inputs["Metallic"].default_value = 1.0
bsdf.inputs["Roughness"].default_value = 0.25
mat.use_fake_user = True
holder = bpy.data.objects.new("Suporte", None)  # keys an object's location to make the action, then lets it go
sc.collection.objects.link(holder)
holder.location = (0, 0, 0)
holder.keyframe_insert("location", index=2, frame=1)
holder.location = (0, 0, 2)
holder.keyframe_insert("location", index=2, frame=21)
act = holder.animation_data.action
act.name = "Pulo"
act.use_fake_user = True
holder.animation_data.action = None
bpy.data.objects.remove(holder)
coll = bpy.data.collections.new("Boneco")
sc.collection.children.link(coll)
arm = bpy.data.armatures.new("RigBDados")
rig = bpy.data.objects.new("RigB", arm)
coll.objects.link(rig)
bpy.context.view_layer.objects.active = rig
bpy.ops.object.mode_set(mode="EDIT")
b1 = arm.edit_bones.new("Base")
b1.head, b1.tail = (0, 0, 0), (0, 0, 1)
b2 = arm.edit_bones.new("Topo")
b2.head, b2.tail = (0, 0, 1), (0, 0, 2)
b2.parent = b1
b2.use_connect = True
bpy.ops.object.mode_set(mode="OBJECT")
bm, zs = box("CorpoBMalha", 0.0, 2.0, 5)
corpo = bpy.data.objects.new("CorpoB", bm)
coll.objects.link(corpo)  # no parent: only the modifier knows the rig
mod = corpo.modifiers.new("Armature", "ARMATURE")
mod.object = rig
g1, g2 = corpo.vertex_groups.new(name="Base"), corpo.vertex_groups.new(name="Topo")
for i, z in enumerate(zs):
    ids = [i * 4 + k for k in range(4)]
    (g1 if z <= 1.0 else g2).add(ids, 1.0, "REPLACE")
bpy.ops.wm.save_as_mainfile(filepath=lib_path, relative_remap=True)

# the scene
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
sc.frame_start, sc.frame_end = 1, 30
with bpy.data.libraries.load(lib_path, link=True, relative=True) as (src, dst):
    dst.materials = ["Metal"]
    dst.actions = ["Pulo"]
    dst.collections = ["Boneco"]
lmat, lact, lcoll = dst.materials[0], dst.actions[0], dst.collections[0]
cm, _ = box("CaixaMalha", 0.0, 0.4, 2)
caixa = bpy.data.objects.new("Caixa", cm)
sc.collection.objects.link(caixa)
caixa.location = (-3, 0, 0)
caixa.data.materials.append(lmat)
sm, _ = box("SaltadorMalha", 0.0, 0.4, 2)
salt = bpy.data.objects.new("Saltador", sm)
sc.collection.objects.link(salt)
salt.location = (-1.5, 0, 0)
salt.animation_data_create()
salt.animation_data.action = lact
if hasattr(salt.animation_data, "action_suitable_slots") and lact.slots:  # 4.4+: the action's slot
    salt.animation_data.action_slot = lact.slots[0]
sc.collection.children.link(lcoll)
ov = lcoll.override_hierarchy_create(sc, bpy.context.view_layer, do_fully_editable=True)
if ov is None:
    ov = [c for c in sc.collection.children if c.name.startswith("Boneco") and c.override_library][0]
rig_ov = [o for o in ov.all_objects if o.type == "ARMATURE"][0]
rig_ov.location = (3, 0, 0)
pb = rig_ov.pose.bones["Topo"]
pb.rotation_mode = "QUATERNION"
a = math.radians(45.0)
pb.rotation_quaternion = (math.cos(a / 2), math.sin(a / 2), 0, 0)
sc.frame_set(21)
bpy.context.view_layer.update()
corpo_ov = [o for o in ov.all_objects if o.type == "MESH"][0]
ev = corpo_ov.evaluated_get(bpy.context.evaluated_depsgraph_get()).to_mesh()
top = corpo_ov.matrix_world @ ev.vertices[len(ev.vertices) - 2].co  # a vertex of the top ring (+x, +y)
mod_ob = corpo_ov.modifiers["Armature"].object
scene_path = os.path.join(out, "cena_solo.blend")
bpy.ops.wm.save_as_mainfile(filepath=scene_path, relative_remap=True)
with open(os.path.join(out, "cena_solo.txt"), "w") as f:
    f.write("blender %s\n" % bpy.app.version_string)
    f.write("material_linked %d\n" % (caixa.data.materials[0].library is not None))
    f.write("action_linked %d\n" % (salt.animation_data.action.library is not None))
    f.write("corpo_parent %s\n" % (corpo_ov.parent.name if corpo_ov.parent else "-"))
    f.write("modifier_rig_override %d\n" % (mod_ob == rig_ov))
    f.write("saltador_z_21 %.6f\n" % salt.matrix_world.translation.z)
    f.write("top %.6f %.6f %.6f\n" % tuple(top))
print("blend link solo:", lib_path, scene_path, tuple(round(c, 4) for c in top))

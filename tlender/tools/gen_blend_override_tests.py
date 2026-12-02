# Run inside Blender: blender -b --factory-startup --python gen_blend_override_tests.py -- <out_dir>
# The files of the linked objects test (tlender_tests blend-import, sugestão #82): a library with a vase on its own and a
# character (an armature of two bones and a box skinned to it) in a collection, and a scene that links the vase by itself
# and makes a library override of the character (Blender's Make Library Override), moved and posed there.
import math
import os
import sys

import bpy

out = sys.argv[sys.argv.index("--") + 1]
libs = os.path.join(out, "libs")
os.makedirs(libs, exist_ok=True)
char_path = os.path.join(libs, "personagem.blend")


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


# the library
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
vm, _ = box("VasoMalha", 0.0, 0.5, 2)
vaso = bpy.data.objects.new("Vaso", vm)
vaso.location = (0, 2, 0)
sc.collection.objects.link(vaso)
coll = bpy.data.collections.new("Personagem")
sc.collection.children.link(coll)
arm = bpy.data.armatures.new("RigDados")
rig = bpy.data.objects.new("Rig", arm)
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
bm, zs = box("CorpoMalha", 0.0, 2.0, 5)  # rings at z 0, 0.5, 1, 1.5, 2
corpo = bpy.data.objects.new("Corpo", bm)
coll.objects.link(corpo)
corpo.parent = rig
mod = corpo.modifiers.new("Armature", "ARMATURE")
mod.object = rig
g1, g2 = corpo.vertex_groups.new(name="Base"), corpo.vertex_groups.new(name="Topo")
for i, z in enumerate(zs):
    ids = [i * 4 + k for k in range(4)]
    if z <= 1.0:
        g1.add(ids, 1.0, "REPLACE")
    else:
        g2.add(ids, 1.0, "REPLACE")
bpy.ops.wm.save_as_mainfile(filepath=char_path, relative_remap=True)

# the scene: the vase linked by itself, the character overridden, moved to (3, 0, 0) and its "Topo" bent 45 degrees about X
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
with bpy.data.libraries.load(char_path, link=True, relative=True) as (src, dst):
    dst.objects = ["Vaso"]
    dst.collections = ["Personagem"]
sc.collection.objects.link(dst.objects[0])
pc = dst.collections[0]
sc.collection.children.link(pc)  # in the scene first: the override replaces it there
ov = pc.override_hierarchy_create(sc, bpy.context.view_layer, do_fully_editable=True)
if ov is None:  # some versions return nothing: the override collection is the one in the scene now
    ov = [c for c in sc.collection.children if c.name.startswith("Personagem") and c.override_library][0]
rig_ov = [o for o in ov.all_objects if o.type == "ARMATURE"][0]
rig_ov.location = (3, 0, 0)
pb = rig_ov.pose.bones["Topo"]
pb.rotation_mode = "QUATERNION"
a = math.radians(45.0)
pb.rotation_quaternion = (math.cos(a / 2), math.sin(a / 2), 0, 0)
bpy.context.view_layer.update()
corpo_ov = [o for o in ov.all_objects if o.type == "MESH"][0]
ev = corpo_ov.evaluated_get(bpy.context.evaluated_depsgraph_get()).to_mesh()
top = max((corpo_ov.matrix_world @ v.co for v in ev.vertices), key=lambda p: p.y)
print("override: top vertex", tuple(round(c, 4) for c in top))
scene_path = os.path.join(out, "cena_override.blend")
bpy.ops.wm.save_as_mainfile(filepath=scene_path, relative_remap=True)
print("blend overrides:", char_path, scene_path, "rig data linked:", rig_ov.data.library is not None,
      "mesh data linked:", corpo_ov.data.library is not None)

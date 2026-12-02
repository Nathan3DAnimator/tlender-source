# Run inside Blender: blender -b --factory-startup --python gen_blend_link_tests.py -- <out_dir>
# The files of the .blend links test (tlender_tests blend-links, relatório #84): a library with a collection, a scene that
# links it twice (Blender's Link: two empties instancing it) and a copy of the scene whose library path is broken (found
# by name under the "Pasta das bibliotecas").
import os
import sys

import bpy

out = sys.argv[sys.argv.index("--") + 1]
libs = os.path.join(out, "libs")
os.makedirs(libs, exist_ok=True)
lib_path = os.path.join(libs, "moveis.blend")

# the library: a collection "Cadeira" with a cube 0.5 m to the side of its origin, and a second one "Mesa"
bpy.ops.wm.read_factory_settings(use_empty=True)
for name, x in (("Cadeira", 0.5), ("Mesa", -0.5)):
    coll = bpy.data.collections.new(name)
    bpy.context.scene.collection.children.link(coll)
    mesh = bpy.data.meshes.new(name + "Malha")
    mesh.from_pydata([(-0.2, -0.2, 0), (0.2, -0.2, 0), (0.2, 0.2, 0), (-0.2, 0.2, 0), (-0.2, -0.2, 0.8), (0.2, -0.2, 0.8),
                      (0.2, 0.2, 0.8), (-0.2, 0.2, 0.8)], [],
                     [(0, 1, 2, 3), (4, 7, 6, 5), (0, 4, 5, 1), (1, 5, 6, 2), (2, 6, 7, 3), (3, 7, 4, 0)])
    ob = bpy.data.objects.new(name + "Objeto", mesh)
    ob.location = (x, 0, 0)
    coll.objects.link(ob)
bpy.ops.wm.save_as_mainfile(filepath=lib_path, relative_remap=True)

# the scene: "Cadeira" linked twice (at 5,0,0 and at 0,5,0 turned 90 degrees), and a cube of its own
bpy.ops.wm.read_factory_settings(use_empty=True)
with bpy.data.libraries.load(lib_path, link=True, relative=True) as (src, dst):
    dst.collections = ["Cadeira"]
cadeira = dst.collections[0]
for i, (loc, rz) in enumerate((((5, 0, 0), 0.0), ((0, 5, 0), 1.5707963))):
    e = bpy.data.objects.new("CadeiraLink.%d" % i, None)
    e.instance_type = "COLLECTION"
    e.instance_collection = cadeira
    e.location = loc
    e.rotation_euler = (0, 0, rz)
    bpy.context.scene.collection.objects.link(e)
mesh = bpy.data.meshes.new("Chao")
mesh.from_pydata([(-1, -1, 0), (1, -1, 0), (1, 1, 0), (-1, 1, 0)], [], [(0, 1, 2, 3)])
bpy.context.scene.collection.objects.link(bpy.data.objects.new("Chao", mesh))
scene_path = os.path.join(out, "cena.blend")
bpy.ops.wm.save_as_mainfile(filepath=scene_path, relative_remap=True)

# the same scene with the library moved: its stored path points nowhere
for lib in bpy.data.libraries:
    lib.filepath = "//biblioteca_que_mudou/moveis.blend"
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(out, "cena_quebrada.blend"), relative_remap=False)
print("blend links:", lib_path, scene_path)

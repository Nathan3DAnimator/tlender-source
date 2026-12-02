# Morph targets (glTF) and blend shapes (FBX, USD) for tlender_tests shapekeys.
#
#   blender -b --factory-startup --python tools/shapekey_gltf_ref.py -- gen tests/data/shapekeys/morph_vNNN
#       writes <out>.glb and <out>.fbx exported by Blender from a grid "Face" with keys Smile and Frown (Smile's value
#       keyed over frames 1-10), <out>.usda (UsdSkel blend shapes) and <out>.txt: the keys and the evaluated vertices of
#       Face at frames 1, 5 and 10. gen-usd writes only the .usda.
#   blender -b --factory-startup --python tools/shapekey_gltf_ref.py -- check <file.glb|file.fbx|file.usd*> <out.txt>
#       imports a file written by Tlender and writes the same dump (the exporters' test).
import math
import sys

import bpy


def clear():
    bpy.ops.wm.read_factory_settings(use_empty=True)


def build():
    me = bpy.data.meshes.new("Face")
    nx, ny = 5, 4
    verts = [((i - 2) * 0.5, j * 0.5, 0.05 * math.sin(i + j)) for j in range(ny) for i in range(nx)]
    faces = [(j * nx + i, j * nx + i + 1, (j + 1) * nx + i + 1, (j + 1) * nx + i) for j in range(ny - 1) for i in range(nx - 1)]
    me.from_pydata(verts, [], faces)
    me.update()
    ob = bpy.data.objects.new("Face", me)
    bpy.context.collection.objects.link(ob)
    ob.shape_key_add(name="Basis", from_mix=False)
    smile = ob.shape_key_add(name="Smile", from_mix=False)
    for i, p in enumerate(smile.data):
        p.co.z += 0.2 * (i % 5)
    frown = ob.shape_key_add(name="Frown", from_mix=False)
    for i, p in enumerate(frown.data):
        if i < 10:
            p.co.x += 0.1
        p.co.z -= 0.1
    frown.value = 0.4
    smile.value = 0.0
    smile.keyframe_insert("value", frame=1)
    smile.value = 1.0
    smile.keyframe_insert("value", frame=10)
    sc = bpy.context.scene
    sc.frame_start, sc.frame_end = 1, 10
    return ob


def dump(path):
    out = []
    ob = None
    for o in bpy.data.objects:
        if o.type == 'MESH' and o.data.shape_keys is not None:
            ob = o
            break
    if ob is None:
        out.append("object Face none")
    else:
        k = ob.data.shape_keys
        out.append("object Face %d 0 1 0 0" % len(k.key_blocks))
        for kb in k.key_blocks:
            out.append("name %s" % kb.name)
        sc = bpy.context.scene
        for frame in (1, 5, 10):
            sc.frame_set(frame)
            dg = bpy.context.evaluated_depsgraph_get()
            e = ob.evaluated_get(dg)
            mw = ob.matrix_world
            out.append("frame %d Face %d" % (frame, len(e.data.vertices)))
            out.append(" ".join("%.7g %.7g %.7g" % tuple(mw @ v.co) for v in e.data.vertices))
    with open(path, "w", newline="\n") as f:
        f.write("\n".join(out) + "\n")


argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
if argv and argv[0] == "gen":
    clear()
    build()
    dump(argv[1] + ".txt")
    bpy.ops.export_scene.gltf(filepath=argv[1] + ".glb", export_format='GLB', export_morph=True, export_animations=True)
    bpy.ops.export_scene.fbx(filepath=argv[1] + ".fbx", bake_anim=True, add_leaf_bones=False)
    bpy.ops.wm.usd_export(filepath=argv[1] + ".usda", export_animation=True, export_shapekeys=True)
    print("shapekey_gltf_ref:", argv[1])
elif argv and argv[0] == "gen-usd":
    clear()
    build()
    bpy.ops.wm.usd_export(filepath=argv[1] + ".usda", export_animation=True, export_shapekeys=True)
    print("shapekey_gltf_ref: usd", argv[1])
elif argv and argv[0] == "check":
    clear()
    if argv[1].lower().endswith(".fbx"):
        bpy.ops.import_scene.fbx(filepath=argv[1])
    elif argv[1].lower().endswith((".usd", ".usda", ".usdc", ".usdz")):
        bpy.ops.wm.usd_import(filepath=argv[1])
    else:
        bpy.ops.import_scene.gltf(filepath=argv[1])
    dump(argv[2])
    print("shapekey_gltf_ref: check", argv[1])

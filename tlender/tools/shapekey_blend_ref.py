# Reference .blend files with shape keys for tlender_tests shapekeys (the .blend importer and exporter).
#
#   blender -b --factory-startup --python tools/shapekey_blend_ref.py -- tests/data/shapekeys/vNNN
#
# Writes <out>.blend and <out>.txt: a grid "Face" with a vertex group and keys (Smile with a range and a group, Frown
# relative to Smile, Blink muted, Lock with lock_shape where Blender has it), Smile's value keyed (frames 1-10), Frown
# driven by the rotation of the bone of "Rig", the object's custom property "copy" driven by Smile's value; a second
# grid "Abs" with Absolute keys and the evaluation time keyed. The .txt has each key's settings and, at frames 1, 5
# and 10, the evaluated vertices (object space) of both objects. Also: --check <blend> <txt> reads a .blend written by
# Tlender and writes the same .txt (the exporter's test).
import math
import sys

import bpy

V = bpy.app.version


def grid(name, nx=5, ny=4):
    me = bpy.data.meshes.new(name)
    verts = [((i - 2) * 0.5, j * 0.5, 0.05 * math.sin(i + j)) for j in range(ny) for i in range(nx)]
    faces = [(j * nx + i, j * nx + i + 1, (j + 1) * nx + i + 1, (j + 1) * nx + i) for j in range(ny - 1) for i in range(nx - 1)]
    me.from_pydata(verts, [], faces)
    me.update()
    ob = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(ob)
    return ob


def key(ob, name, f, rel=None):
    kb = ob.shape_key_add(name=name, from_mix=False)
    base = (rel or ob.data.shape_keys.key_blocks[0]).data
    for i, p in enumerate(kb.data):
        d = f(i, base[i].co)
        p.co = (base[i].co[0] + d[0], base[i].co[1] + d[1], base[i].co[2] + d[2])
    return kb


def build():
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    face = grid("Face")
    g = face.vertex_groups.new(name="Mouth")
    for i in range(len(face.data.vertices)):
        if i % 5 >= 2:
            g.add([i], 0.25 * (i % 5), 'REPLACE')
    face.shape_key_add(name="Basis", from_mix=False)
    smile = key(face, "Smile", lambda i, c: (0.0, 0.0, 0.2 * (i % 5)))
    smile.vertex_group = "Mouth"
    smile.slider_min = -0.5
    smile.slider_max = 1.5
    frown = key(face, "Frown", lambda i, c: (0.1 if i < 10 else 0.0, 0.0, -0.1), rel=smile)
    frown.relative_key = smile
    blink = key(face, "Blink", lambda i, c: (0.0, 0.3, 0.0))
    blink.mute = True
    blink.value = 1.0
    lock = key(face, "Lock", lambda i, c: (0.0, 0.0, 0.5) if i == 7 else (0.0, 0.0, 0.0))
    lock.value = 0.3
    if hasattr(lock, "lock_shape"):
        lock.lock_shape = True
    face.active_shape_key_index = 2
    face.data.shape_keys.name = "FaceKey"
    smile.value = 0.0
    smile.keyframe_insert("value", frame=1)
    smile.value = 1.2
    smile.keyframe_insert("value", frame=10)
    # the rig: Frown = bone X rotation / 90 degrees (local space)
    arm = bpy.data.armatures.new("Rig")
    rig = bpy.data.objects.new("Rig", arm)
    bpy.context.collection.objects.link(rig)
    bpy.context.view_layer.objects.active = rig
    bpy.ops.object.mode_set(mode='EDIT')
    b = arm.edit_bones.new("Jaw")
    b.head = (0, 0, 0)
    b.tail = (0, 1, 0)
    bpy.ops.object.mode_set(mode='OBJECT')
    pb = rig.pose.bones["Jaw"]
    pb.rotation_mode = 'QUATERNION'
    pb.rotation_quaternion = (math.cos(math.radians(30) / 2), math.sin(math.radians(30) / 2), 0, 0)
    fc = frown.driver_add("value")
    d = fc.driver
    d.type = 'SCRIPTED'
    d.expression = "var / (pi / 2)"
    v = d.variables.new()
    v.name = "var"
    v.type = 'TRANSFORMS'
    v.targets[0].id = rig
    v.targets[0].bone_target = "Jaw"
    v.targets[0].transform_type = 'ROT_X'
    v.targets[0].rotation_mode = 'XYZ'
    v.targets[0].transform_space = 'LOCAL_SPACE'
    # a property driven by Smile's value
    face["copy"] = 0.0
    fc = face.driver_add('["copy"]')
    d = fc.driver
    d.type = 'SUM'
    v = d.variables.new()
    v.name = "s"
    v.type = 'SINGLE_PROP'
    v.targets[0].id_type = 'KEY'
    v.targets[0].id = face.data.shape_keys
    v.targets[0].data_path = 'key_blocks["Smile"].value'
    # Absolute keys
    ab = grid("Abs")
    ab.location = (4, 0, 0)
    ab.shape_key_add(name="Basis", from_mix=False)
    key(ab, "A", lambda i, c: (0.0, 0.0, 0.3))
    key(ab, "B", lambda i, c: (0.2 * (i % 3), 0.0, 0.0))
    ak = ab.data.shape_keys
    ak.use_relative = False
    for kb in ak.key_blocks:
        kb.interpolation = 'KEY_CARDINAL'
    ak.eval_time = 0.0
    ak.keyframe_insert("eval_time", frame=1)
    ak.eval_time = 20.0
    ak.keyframe_insert("eval_time", frame=10)
    bpy.context.scene.frame_start = 1
    bpy.context.scene.frame_end = 10


def dump(path_txt):
    out = []
    for name in ("Face", "Abs"):
        ob = bpy.data.objects.get(name)
        if ob is None or ob.data.shape_keys is None:
            out.append("object %s none" % name)
            continue
        k = ob.data.shape_keys
        out.append("object %s %d %d %d %d %g" % (name, len(k.key_blocks), ob.active_shape_key_index,
                                                 1 if k.use_relative else 0, 1 if ob.show_only_shape_key else 0,
                                                 k.eval_time))
        blocks = list(k.key_blocks)
        for kb in blocks:
            lock = 1 if getattr(kb, "lock_shape", False) else 0
            out.append("key %s|%s|%d|%g|%g|%g|%d|%d|%s" % (kb.name, kb.vertex_group, blocks.index(kb.relative_key),
                                                          kb.slider_min, kb.slider_max, kb.value, 1 if kb.mute else 0,
                                                          lock, kb.interpolation))
    sc = bpy.context.scene
    for frame in (1, 5, 10):
        sc.frame_set(frame)
        dg = bpy.context.evaluated_depsgraph_get()
        for name in ("Face", "Abs"):
            ob = bpy.data.objects.get(name)
            if ob is None:
                continue
            e = ob.evaluated_get(dg)
            out.append("frame %d %s %d" % (frame, name, len(e.data.vertices)))
            out.append(" ".join("%.7g %.7g %.7g" % tuple(v.co) for v in e.data.vertices))
        face = bpy.data.objects.get("Face")
        if face is not None and "copy" in face.keys():
            out.append("copy %d %.7g" % (frame, face.evaluated_get(dg)["copy"]))
    with open(path_txt, "w", newline="\n") as f:
        f.write("\n".join(out) + "\n")


argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
if argv and argv[0] == "--check":
    bpy.ops.wm.open_mainfile(filepath=argv[1])
    dump(argv[2])
else:
    base = argv[0] if argv else "shapekeys"
    build()
    dump(base + ".txt")
    bpy.context.preferences.filepaths.save_version = 0
    bpy.ops.wm.save_as_mainfile(filepath=base + ".blend", compress=True)
    print("shapekey_blend_ref:", base)

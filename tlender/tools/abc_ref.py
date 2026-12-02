# Alembic reference files for tests/test_io_abc.c: builds a few scenes in the running Blender, exports each with
# Blender's Alembic exporter and writes what Blender sees when it imports the file back (objects, parents, world
# matrices, evaluated vertices of every sampled frame, faces, UVs, material slots, cameras) as JSON.
#
#   blender -b --factory-startup --python tools/abc_ref.py -- tests/data/abc/v501
#
# Scenes: static (cube with UVs and two face sets, smooth sphere child, empty, camera), anim (animated hierarchy with
# non-uniform scale and an animated camera), character (a tube deformed by a 3-bone armature: a vertex cache) and topo
# (a grid under a Build modifier: the topology changes every frame).
import bpy, bmesh, json, math, os, sys

out_dir = os.path.abspath(sys.argv[sys.argv.index("--") + 1])
os.makedirs(out_dir, exist_ok=True)
VERSION = bpy.app.version


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.fps = 24
    return sc


def link(ob):
    bpy.context.scene.collection.objects.link(ob)
    return ob


def mesh_object(name, bm):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    return link(bpy.data.objects.new(name, me))


def material(name, color):
    m = bpy.data.materials.new(name)
    m.diffuse_color = color
    return m


def scene_static():
    sc = reset()
    bm = bmesh.new()
    bm.loops.layers.uv.new("UVMap")
    bmesh.ops.create_cube(bm, size=2.0, calc_uvs=True)
    cube = mesh_object("Cube", bm)
    cube.location = (1, 2, 3)
    cube.rotation_euler = (0.3, -0.2, 0.5)
    cube.data.materials.append(material("Red", (1, 0, 0, 1)))
    cube.data.materials.append(material("Blue", (0, 0, 1, 1)))
    for p in cube.data.polygons:
        p.material_index = 0 if p.index < 3 else 1
    bm = bmesh.new()
    bm.loops.layers.uv.new("UVMap")
    bmesh.ops.create_uvsphere(bm, u_segments=12, v_segments=8, radius=0.7, calc_uvs=True)
    sph = mesh_object("Sphere", bm)
    for p in sph.data.polygons:
        p.use_smooth = True
    sph.parent = cube
    sph.location = (0, 0, 2)
    sph.scale = (1, 1.5, 1)
    emp = link(bpy.data.objects.new("Empty", None))
    emp.location = (-2, 0, 1)
    cam = link(bpy.data.objects.new("Camera", bpy.data.cameras.new("Camera")))
    cam.data.lens = 35
    cam.data.sensor_width = 32
    cam.location = (7, -6, 5)
    cam.rotation_euler = (1.1, 0, 0.8)
    sc.camera = cam
    sc.frame_start = sc.frame_end = 1
    return 1, 1, [1]


def scene_anim():
    sc = reset()
    root = link(bpy.data.objects.new("Root", None))
    root.scale = (1, 2, 1)
    for f, rz in ((1, 0.0), (12, 1.2), (24, 2.0)):
        root.rotation_euler = (0, 0, rz)
        root.keyframe_insert("rotation_euler", frame=f)
    bm = bmesh.new()
    bm.loops.layers.uv.new("UVMap")
    bmesh.ops.create_cube(bm, size=1.0, calc_uvs=True)
    box = mesh_object("Box", bm)
    box.parent = root
    for f, x in ((1, 1.0), (10, 3.0), (24, -1.0)):
        box.location = (x, 0.5, 0.2 * x)
        box.keyframe_insert("location", frame=f)
    bm = bmesh.new()
    bm.loops.layers.uv.new("UVMap")
    bmesh.ops.create_cone(bm, cap_ends=True, segments=8, radius1=0.5, radius2=0.0, depth=1.0)
    cone = mesh_object("Cone", bm)
    cone.parent = box
    cone.location = (0, 0, 1)
    for f, s in ((1, 1.0), (24, 2.5)):
        cone.scale = (s, 1, 1)
        cone.keyframe_insert("scale", frame=f)
    cam = link(bpy.data.objects.new("Cam", bpy.data.cameras.new("Cam")))
    for f, y in ((1, -8.0), (24, -12.0)):
        cam.location = (0, y, 2)
        cam.rotation_euler = (1.4, 0, 0.1 * f / 24)
        cam.keyframe_insert("location", frame=f)
        cam.keyframe_insert("rotation_euler", frame=f)
    sc.camera = cam
    sc.frame_start, sc.frame_end = 1, 24
    return 1, 24, [1, 5, 10, 17, 24]


def scene_character():
    sc = reset()
    arm_data = bpy.data.armatures.new("Rig")
    arm = link(bpy.data.objects.new("Rig", arm_data))
    bpy.context.view_layer.objects.active = arm
    bpy.ops.object.mode_set(mode="EDIT")
    prev = None
    for i in range(3):
        b = arm_data.edit_bones.new("Bone%d" % i)
        b.head = (0, 0, i * 1.0)
        b.tail = (0, 0, (i + 1) * 1.0)
        if prev:
            b.parent = prev
            b.use_connect = True
        prev = b
    bpy.ops.object.mode_set(mode="OBJECT")
    bm = bmesh.new()
    bm.loops.layers.uv.new("UVMap")
    rings, segs = 13, 16
    for r in range(rings):
        for s in range(segs):
            a = 2 * math.pi * s / segs
            bm.verts.new((0.35 * math.cos(a), 0.35 * math.sin(a), 3.0 * r / (rings - 1)))
    bm.verts.ensure_lookup_table()
    for r in range(rings - 1):
        for s in range(segs):
            v = [bm.verts[r * segs + s], bm.verts[r * segs + (s + 1) % segs], bm.verts[(r + 1) * segs + (s + 1) % segs],
                 bm.verts[(r + 1) * segs + s]]
            bm.faces.new(v)
    body = mesh_object("Body", bm)
    for p in body.data.polygons:
        p.use_smooth = True
    body.select_set(True)
    arm.select_set(True)
    bpy.context.view_layer.objects.active = arm
    bpy.ops.object.parent_set(type="ARMATURE_AUTO")
    for f, ang in ((1, 0.0), (8, 0.6), (16, -0.4), (20, 0.2)):
        for i in range(1, 3):
            pb = arm.pose.bones["Bone%d" % i]
            pb.rotation_mode = "XYZ"
            pb.rotation_euler = (ang, 0.3 * ang, 0)
            pb.keyframe_insert("rotation_euler", frame=f)
    arm.location = (0.5, 0, 0)
    sc.frame_start, sc.frame_end = 1, 20
    return 1, 20, [1, 4, 8, 13, 20]


def scene_topo():
    sc = reset()
    bm = bmesh.new()
    bm.loops.layers.uv.new("UVMap")
    bmesh.ops.create_grid(bm, x_segments=6, y_segments=6, size=1.0, calc_uvs=True)
    grid = mesh_object("Grid", bm)
    mod = grid.modifiers.new("Build", "BUILD")
    mod.frame_start = 1
    mod.frame_duration = 8
    sc.frame_start, sc.frame_end = 1, 10
    return 1, 10, [1, 3, 6, 10]


def export(path, start, end):
    sc = bpy.context.scene
    sc.frame_set(start)
    kw = dict(filepath=path, start=start, end=end, face_sets=True, uvs=True, normals=True)
    bpy.ops.wm.alembic_export(**kw)


def dump(path, frames):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.fps = 24
    bpy.ops.wm.alembic_import(filepath=path)
    data = {"version": "%d.%d" % VERSION[:2], "frame_start": sc.frame_start, "frame_end": sc.frame_end, "frames": []}
    objs = {}
    for ob in sc.objects:
        d = {"type": ob.type, "parent": ob.parent.name if ob.parent else ""}
        if ob.type == "MESH":
            me = ob.data
            d["faces"] = [list(p.vertices) for p in me.polygons]
            d["materials"] = [s.material.name if s.material else "" for s in ob.material_slots]
            d["face_mat"] = [p.material_index for p in me.polygons]
            uvl = me.uv_layers.active
            d["uv"] = [list(l.uv) for l in uvl.data] if uvl else []
            d["smooth"] = sum(1 for p in me.polygons if p.use_smooth)
            d["modifiers"] = [m.type for m in ob.modifiers]
            if hasattr(me, "has_custom_normals"):
                d["custom_normals"] = me.has_custom_normals
        if ob.type == "CAMERA":
            d["lens"] = ob.data.lens
            d["sensor_width"] = ob.data.sensor_width
            d["sensor_height"] = ob.data.sensor_height
        objs[ob.name] = d
    data["objects"] = objs
    dg = bpy.context.evaluated_depsgraph_get()
    for f in frames:
        sc.frame_set(f)
        dg = bpy.context.evaluated_depsgraph_get()
        fr = {"frame": f, "objects": {}}
        for ob in sc.objects:
            e = {"world": [v for row in ob.matrix_world.transposed() for v in row]}
            if ob.type == "MESH":
                ev = ob.evaluated_get(dg)
                me = ev.to_mesh()
                e["verts"] = [v for vt in me.vertices for v in vt.co]
                e["face_count"] = len(me.polygons)
                e["loop_count"] = len(me.loops)
                ev.to_mesh_clear()
            if ob.type == "CAMERA":
                e["lens"] = ob.evaluated_get(dg).data.lens
            fr["objects"][ob.name] = e
        data["frames"].append(fr)
    return data


for name, build in (("static", scene_static), ("anim", scene_anim), ("character", scene_character), ("topo", scene_topo)):
    start, end, frames = build()
    abc = os.path.join(out_dir, name + ".abc")
    export(abc, start, end)
    data = dump(abc, frames)
    with open(os.path.join(out_dir, name + ".json"), "w") as f:
        json.dump(data, f, separators=(",", ":"))
    print("ABC_REF", name, "ok")

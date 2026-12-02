# Reference files of Tlender's FBX importer tests: scenes built here, exported by Blender's FBX exporter and imported
# back by Blender's FBX importer, whose result is dumped to a JSON next to each file. Tlender imports the same .fbx and
# must see the same objects, matrices, bones, poses, deformed vertices and materials.
#
#   blender -b --factory-startup --python tools/fbx_ref.py -- [<out_root>] [--big | --big-only]
#   blender -b --factory-startup --python tools/fbx_ref.py -- --dump <file.fbx> <file.json>
#
# Writes <out_root>/v<MAJOR><MINOR 2 digits>/ (default out_root: tests/data/fbx):
#   scene.fbx  meshes with materials (one textured, image relative to the file), smooth/flat, n-gons, an empty with a
#              child, cameras, every light type, object animation (location, rotation, scale), 24 fps
#   rig.fbx    an armature (roll, connected and loose bones, leaf bones added by the exporter), a skinned mesh,
#              an object parented to a bone, bone and armature animation
#   zup.fbx    scene.fbx with Z up / Y forward axes and the units in the file (UnitScaleFactor 100)
#   embed.fbx  a textured cube with the image embedded in the file
#   big.fbx    (--big) a 1M-triangle grid, to time the import
# The texture is <out_root>/textures/checker.png.
import json
import math
import os
import sys
import time

import bpy
from mathutils import Matrix, Vector

SAMPLE_FRAMES = [1, 5, 10, 17, 24]
V = bpy.app.version


def r6(x):
    return round(float(x), 6)


def vec(v):
    return [r6(x) for x in v]


def mat_rows(m):
    return [r6(m[r][c]) for r in range(len(m)) for c in range(len(m[0]))]


def action_fcurves(act, slot=None):
    if act is None:
        return []
    if hasattr(act, "layers") and len(act.layers):
        out = []
        for layer in act.layers:
            for strip in layer.strips:
                slots = [slot] if slot is not None else list(act.slots)
                for s in slots:
                    cb = strip.channelbag(s) if s is not None else None
                    if cb:
                        out.extend(cb.fcurves)
        return out
    return list(getattr(act, "fcurves", []))


def reset(empty=False):
    bpy.ops.wm.read_factory_settings(use_empty=empty)


def link(ob):
    bpy.context.scene.collection.objects.link(ob)
    return ob


# ---------------------------------------------------------------------------
# Dump (what Blender's importer made)
# ---------------------------------------------------------------------------

def dump_material(ma):
    from bpy_extras import node_shader_utils
    w = node_shader_utils.PrincipledBSDFWrapper(ma, is_readonly=True)
    d = {"name": ma.name, "base_color": vec(w.base_color), "metallic": r6(w.metallic), "roughness": r6(w.roughness),
         "specular": r6(w.specular), "alpha": r6(w.alpha), "emission_color": vec(w.emission_color),
         "emission_strength": r6(w.emission_strength), "normalmap_strength": r6(w.normalmap_strength), "textures": {}}
    for sock in ("base_color_texture", "metallic_texture", "roughness_texture", "alpha_texture",
                 "normalmap_texture", "emission_color_texture"):
        t = getattr(w, sock, None)
        if t is not None and t.image is not None:
            img = t.image
            d["textures"][sock] = {"path": bpy.path.abspath(img.filepath), "packed": img.packed_file is not None,
                                   "name": img.name, "extension": t.extension,
                                   "translation": vec(t.translation), "scale": vec(t.scale)}
    return d


def dump(path):
    sc = bpy.context.scene
    data = {"version": "%d.%d.%d" % V[:3], "fps": r6(sc.render.fps / sc.render.fps_base), "objects": [],
            "materials": [], "actions": []}
    frame0 = sc.frame_current
    for ob in sc.objects:
        o = {"name": ob.name, "type": ob.type, "parent": ob.parent.name if ob.parent else "",
             "parent_type": ob.parent_type, "parent_bone": ob.parent_bone,
             "location": vec(ob.location), "rotation_mode": ob.rotation_mode, "rotation_euler": vec(ob.rotation_euler),
             "scale": vec(ob.scale), "matrix_parent_inverse": mat_rows(ob.matrix_parent_inverse),
             "matrix_world": mat_rows(ob.matrix_world), "hide_viewport": ob.hide_viewport, "color": vec(ob.color),
             "materials": [s.material.name if s.material else "" for s in ob.material_slots],
             "modifiers": [{"type": m.type, "object": m.object.name if getattr(m, "object", None) else ""}
                           for m in ob.modifiers],
             "action": ob.animation_data.action.name if ob.animation_data and ob.animation_data.action else ""}
        if ob.type == "MESH":
            me = ob.data
            uv = me.uv_layers.active.data if me.uv_layers.active else None
            o["mesh"] = {"name": me.name, "verts": len(me.vertices), "faces": len(me.polygons), "loops": len(me.loops),
                         "coords": [vec(v.co) for v in me.vertices],
                         "faces_verts": [list(p.vertices) for p in me.polygons][:200],
                         "material_index": [p.material_index for p in me.polygons][:200],
                         "smooth": sum(1 for p in me.polygons if p.use_smooth),
                         "uv": [vec(uv[i].uv) for i in range(min(len(me.loops), 400))] if uv else [],
                         "uv_layers": len(me.uv_layers),
                         "vertex_groups": {}}
            for g in ob.vertex_groups:
                ws = []
                for v in me.vertices:
                    for e in v.groups:
                        if e.group == g.index and e.weight > 0.0:
                            ws.append([v.index, r6(e.weight)])
                o["mesh"]["vertex_groups"][g.name] = ws
        elif ob.type == "CAMERA":
            c = ob.data
            o["camera"] = {"lens": r6(c.lens), "sensor_width": r6(c.sensor_width), "sensor_height": r6(c.sensor_height),
                           "sensor_fit": c.sensor_fit, "type": c.type, "clip_start": r6(c.clip_start),
                           "clip_end": r6(c.clip_end), "angle": r6(c.angle)}
        elif ob.type == "LIGHT":
            la = ob.data
            o["light"] = {"type": la.type, "energy": r6(la.energy), "color": vec(la.color),
                          "shadow_soft_size": r6(la.shadow_soft_size),
                          "exposure": r6(getattr(la, "exposure", 0.0)),
                          "spot_size": r6(getattr(la, "spot_size", 0.0)), "spot_blend": r6(getattr(la, "spot_blend", 0.0))}
        elif ob.type == "ARMATURE":
            bones = []
            for b in ob.data.bones:
                bones.append({"name": b.name, "parent": b.parent.name if b.parent else "", "head": vec(b.head_local),
                              "tail": vec(b.tail_local), "connect": b.use_connect, "deform": b.use_deform,
                              "matrix_local": mat_rows(b.matrix_local)})
            pose = []
            for pb in ob.pose.bones:
                pose.append({"name": pb.name, "location": vec(pb.location), "rotation_mode": pb.rotation_mode,
                             "rotation_quaternion": vec(pb.rotation_quaternion), "scale": vec(pb.scale),
                             "matrix": mat_rows(pb.matrix)})
            o["armature"] = {"bones": bones, "pose": pose}
        data["objects"].append(o)
    # Evaluated state at the sample frames
    samples = {o["name"]: [] for o in data["objects"]}
    bone_samples = {}
    vert_samples = {}
    for f in SAMPLE_FRAMES:
        sc.frame_set(f)
        dg = bpy.context.evaluated_depsgraph_get()
        for ob in sc.objects:
            samples[ob.name].append(mat_rows(ob.matrix_world))
            if ob.type == "ARMATURE":
                bs = bone_samples.setdefault(ob.name, {})
                for pb in ob.pose.bones:
                    bs.setdefault(pb.name, []).append(mat_rows(pb.matrix))
            if ob.type == "MESH" and any(m.type == "ARMATURE" for m in ob.modifiers):
                ev = ob.evaluated_get(dg)
                me = ev.to_mesh()
                vert_samples.setdefault(ob.name, []).append([vec(v.co) for v in me.vertices])
                ev.to_mesh_clear()
    sc.frame_set(frame0)
    for o in data["objects"]:
        o["samples"] = samples[o["name"]]
        if o["name"] in bone_samples:
            o["bone_samples"] = bone_samples[o["name"]]
        if o["name"] in vert_samples:
            o["vert_samples"] = vert_samples[o["name"]]
    for ma in bpy.data.materials:
        data["materials"].append(dump_material(ma))
    for act in bpy.data.actions:
        fcs = []
        for fc in action_fcurves(act):
            fcs.append({"path": fc.data_path, "index": fc.array_index,
                        "keys": [[r6(k.co[0]), r6(k.co[1])] for k in fc.keyframe_points]})
        data["actions"].append({"name": act.name, "fcurves": fcs})
    with open(path, "w", encoding="utf-8") as fp:
        json.dump(data, fp, separators=(",", ":"))


def patch_light_import():
    """Blender 5.1's importer stops on every light (it sets lamp.cycles.cast_shadow, gone in 5.1): the same function
    without that line."""
    import importlib
    try:
        mod = importlib.import_module("io_scene_fbx.import_fbx")
    except ImportError:
        mod = importlib.import_module("bl_ext.blender_org.io_scene_fbx.import_fbx")
    probe = bpy.data.lights.new("probe", "POINT")
    ok = not hasattr(probe, "cycles") or hasattr(probe.cycles, "cast_shadow")
    bpy.data.lights.remove(probe)
    if ok:
        return
    orig = mod.blen_read_light

    def read_light(fbx_tmpl, fbx_obj, settings):
        try:
            return orig(fbx_tmpl, fbx_obj, settings)
        except AttributeError:
            # The light was made and filled before the failing line: the newest one with the element's name
            name = mod.elem_name_ensure_class(fbx_obj, b'NodeAttribute')
            cands = [la for la in bpy.data.lights if la.name.startswith(name)]
            return cands[-1]
    mod.blen_read_light = read_light


def import_and_dump(fbx, out_json):
    reset(empty=True)
    patch_light_import()
    t0 = time.perf_counter()
    bpy.ops.import_scene.fbx(filepath=fbx)
    t1 = time.perf_counter()
    dump(out_json)
    return t1 - t0


# ---------------------------------------------------------------------------
# Scenes
# ---------------------------------------------------------------------------

def make_texture(root):
    tex_dir = os.path.join(root, "textures")
    os.makedirs(tex_dir, exist_ok=True)
    path = os.path.join(tex_dir, "checker.png")
    if os.path.exists(path):
        return path
    img = bpy.data.images.new("checker_gen", 8, 8, alpha=False)
    px = []
    for y in range(8):
        for x in range(8):
            c = 0.9 if (x // 2 + y // 2) % 2 == 0 else 0.1
            px.extend([c, c * 0.5, 0.2, 1.0])
    img.pixels = px
    img.filepath_raw = path
    img.file_format = "PNG"
    img.save()
    bpy.data.images.remove(img)
    return path


def principled(name):
    mat = bpy.data.materials.new(name)
    if V < (5, 0, 0):
        mat.use_nodes = True
    return mat, mat.node_tree.nodes.get("Principled BSDF")


def textured_material(name, tex_path):
    mat, b = principled(name)
    nt = mat.node_tree
    img = nt.nodes.new("ShaderNodeTexImage")
    img.image = bpy.data.images.load(tex_path)
    nt.links.new(img.outputs["Color"], b.inputs["Base Color"])
    b.inputs["Roughness"].default_value = 0.6
    return mat


def key_obj(ob, frame, loc=None, rot=None, scale=None):
    if loc is not None:
        ob.location = loc
        ob.keyframe_insert("location", frame=frame)
    if rot is not None:
        ob.rotation_euler = [math.radians(a) for a in rot]
        ob.keyframe_insert("rotation_euler", frame=frame)
    if scale is not None:
        ob.scale = scale
        ob.keyframe_insert("scale", frame=frame)


def build_scene(tex_path):
    reset()
    sc = bpy.context.scene
    sc.render.fps = 24
    sc.frame_start, sc.frame_end = 1, 24
    for ob in list(sc.objects):
        bpy.data.objects.remove(ob)
    # Cube with two materials (one textured) and a rotated, scaled transform
    bpy.ops.mesh.primitive_cube_add(location=(1.0, 2.0, 0.5), rotation=(math.radians(10), math.radians(20), math.radians(30)))
    cube = bpy.context.object
    cube.name = "Cubo"
    cube.scale = (1.0, 1.5, 1.0)
    red, b = principled("Vermelho")
    b.inputs["Base Color"].default_value = (0.8, 0.1, 0.05, 1.0)
    b.inputs["Roughness"].default_value = 0.3
    b.inputs["Metallic"].default_value = 0.2
    cube.data.materials.append(red)
    cube.data.materials.append(textured_material("Textura", tex_path))
    for p in cube.data.polygons:
        p.material_index = 1 if p.index % 2 else 0
    key_obj(cube, 1, loc=(1.0, 2.0, 0.5), rot=(10, 20, 30))
    key_obj(cube, 12, loc=(2.0, 1.0, 1.5), rot=(40, -20, 90))
    key_obj(cube, 24, loc=(0.0, 0.0, 0.5), rot=(0, 0, 200))
    # Smooth sphere with an emissive material
    bpy.ops.mesh.primitive_uv_sphere_add(segments=12, ring_count=6, radius=0.7, location=(-2.0, 0.5, 1.0))
    sph = bpy.context.object
    sph.name = "Esfera"
    bpy.ops.object.shade_smooth()
    em, b = principled("Emissivo")
    b.inputs["Base Color"].default_value = (0.1, 0.6, 0.2, 1.0)
    b.inputs["Emission Color"].default_value = (1.0, 0.5, 0.1, 1.0)
    b.inputs["Emission Strength"].default_value = 2.0
    b.inputs["Alpha"].default_value = 0.5
    sph.data.materials.append(em)
    # An n-gon (a cylinder with a 8-sided cap) and a cone under an animated empty
    bpy.ops.mesh.primitive_cylinder_add(vertices=8, radius=0.4, depth=0.8, location=(0, -2, 0.4))
    bpy.context.object.name = "Cilindro"
    empty = link(bpy.data.objects.new("Vazio", None))
    empty.location = (0.5, -1.0, 2.0)
    empty.rotation_euler = (0.0, math.radians(30), math.radians(45))
    bpy.ops.mesh.primitive_cone_add(vertices=6, radius1=0.3, depth=0.6, location=(0.5, -1.0, 3.0))
    cone = bpy.context.object
    cone.name = "Filho"
    mw = cone.matrix_world.copy()
    cone.parent = empty
    cone.matrix_parent_inverse = empty.matrix_world.inverted()
    cone.matrix_world = mw
    key_obj(empty, 1, scale=(1, 1, 1))
    key_obj(empty, 24, scale=(1.5, 0.5, 2.0))
    # Cameras and lights
    cam = link(bpy.data.objects.new("Camera", bpy.data.cameras.new("Camera")))
    cam.data.lens = 35.0
    cam.location = (7.0, -6.0, 5.0)
    cam.rotation_euler = (math.radians(63), 0.0, math.radians(47))
    sc.camera = cam
    cam2 = link(bpy.data.objects.new("CameraLonga", bpy.data.cameras.new("CameraLonga")))
    cam2.data.lens = 85.0
    cam2.data.sensor_width = 24.0
    cam2.location = (0.0, -8.0, 1.0)
    cam2.rotation_euler = (math.radians(90), 0.0, 0.0)
    lights = [("Ponto", "POINT", (3, 1, 4), (0, 0, 0), 500.0), ("Sol", "SUN", (0, 0, 8), (30, 10, 0), 3.0),
              ("Holofote", "SPOT", (-3, -3, 4), (45, 0, -45), 800.0), ("Area", "AREA", (2, -3, 3), (60, 0, 30), 200.0)]
    for name, typ, loc, rot, energy in lights:
        la = bpy.data.lights.new(name, typ)
        la.energy = energy
        la.color = (1.0, 0.9, 0.7)
        if typ == "SPOT":
            la.spot_size = math.radians(60)
            la.spot_blend = 0.3
        ob = link(bpy.data.objects.new(name, la))
        ob.location = loc
        ob.rotation_euler = [math.radians(a) for a in rot]
    sc.frame_set(1)


def build_rig():
    reset()
    sc = bpy.context.scene
    sc.render.fps = 24
    sc.frame_start, sc.frame_end = 1, 24
    for ob in list(sc.objects):
        bpy.data.objects.remove(ob)
    arm = bpy.data.armatures.new("Armadura")
    rig = link(bpy.data.objects.new("Armadura", arm))
    rig.location = (0.5, 0.0, 0.0)
    rig.rotation_euler = (0.0, 0.0, math.radians(30))
    bpy.context.view_layer.objects.active = rig
    bpy.ops.object.mode_set(mode="EDIT")
    eb = arm.edit_bones
    spec = [("Root", (0, 0, 0), (0, 0, 1), None, False, 0.0),
            ("Spine", (0, 0, 1), (0, 0, 2), "Root", True, 0.3),
            ("Arm.L", (0.2, 0, 1.8), (1.2, 0, 1.8), "Spine", False, -0.5),
            ("Hand.L", (1.2, 0, 1.8), (1.6, 0.1, 1.9), "Arm.L", True, 0.2),
            ("Tail", (0, 0.2, 0.5), (0, 0.9, 0.3), "Root", False, 0.4)]
    for name, h, t, par, conn, roll in spec:
        b = eb.new(name)
        b.head, b.tail, b.roll = h, t, roll
        if par:
            b.parent = eb[par]
            b.use_connect = conn
    bpy.ops.object.mode_set(mode="OBJECT")
    # A body: tubes weighted to the two nearest deform bones (deterministic)
    verts, faces = [], []

    def tube(p0, p1, rings, seg, radius, up):
        start = len(verts)
        d = Vector(p1) - Vector(p0)
        n = d.normalized()
        u = Vector(up).cross(n).normalized()
        w = n.cross(u)
        for i in range(rings + 1):
            c = Vector(p0) + d * (i / rings)
            for j in range(seg):
                a = 2 * math.pi * j / seg
                verts.append(tuple(c + (u * math.cos(a) + w * math.sin(a)) * radius))
        for i in range(rings):
            for j in range(seg):
                a = start + i * seg + j
                b = start + i * seg + (j + 1) % seg
                faces.append((a, b, b + seg, a + seg))

    tube((0, 0, 0.1), (0, 0, 2.0), 8, 8, 0.25, (1, 0, 0))
    tube((0.25, 0, 1.8), (1.6, 0.1, 1.9), 8, 6, 0.1, (0, 0, 1))
    me = bpy.data.meshes.new("CorpoMesh")
    me.from_pydata(verts, [], faces)
    me.update()
    body = link(bpy.data.objects.new("Corpo", me))
    body.location = rig.location
    body.rotation_euler = rig.rotation_euler
    groups = {b.name: body.vertex_groups.new(name=b.name) for b in arm.bones}
    for vi, co in enumerate(verts):
        p = Vector(co)
        ds = []
        for b in arm.bones:
            h, t = b.head_local, b.tail_local
            seg = t - h
            tt = max(0.0, min(1.0, (p - h).dot(seg) / seg.length_squared))
            ds.append(((p - (h + seg * tt)).length, b.name))
        ds.sort()
        w0, w1 = 1.0 / (ds[0][0] + 0.05), 1.0 / (ds[1][0] + 0.05)
        groups[ds[0][1]].add([vi], w0 / (w0 + w1), "REPLACE")
        groups[ds[1][1]].add([vi], w1 / (w0 + w1), "REPLACE")
    mod = body.modifiers.new("Armadura", "ARMATURE")
    mod.object = rig
    body.parent = rig
    body.matrix_parent_inverse = rig.matrix_world.inverted()
    # A hat parented to the Spine bone
    bpy.ops.mesh.primitive_cube_add(size=0.3, location=(0, 0, 0))
    hat = bpy.context.object
    hat.name = "Chapeu"
    hat.parent = rig
    hat.parent_type = "BONE"
    hat.parent_bone = "Spine"
    hat.location = (0.0, 0.2, 0.0)
    # Bone animation (and the armature object moves too)
    pose = rig.pose.bones
    for pb in pose:
        pb.rotation_mode = "QUATERNION"
    frames = [(1, 0.0, 0.0), (10, 25.0, -40.0), (20, -15.0, 30.0)]
    for f, a, b in frames:
        pose["Spine"].rotation_quaternion = Matrix.Rotation(math.radians(a), 4, "X").to_quaternion()
        pose["Spine"].keyframe_insert("rotation_quaternion", frame=f)
        pose["Arm.L"].rotation_quaternion = Matrix.Rotation(math.radians(b), 4, "Z").to_quaternion()
        pose["Arm.L"].keyframe_insert("rotation_quaternion", frame=f)
        pose["Arm.L"].location = (0.0, 0.0, a / 200.0)
        pose["Arm.L"].keyframe_insert("location", frame=f)
        pose["Tail"].scale = (1.0, 1.0 + a / 50.0, 1.0)
        pose["Tail"].keyframe_insert("scale", frame=f)
    rig.keyframe_insert("location", frame=1)
    rig.location = (0.5, 1.0, 0.0)
    rig.keyframe_insert("location", frame=24)
    sc.frame_set(1)


def build_embed(tex_path):
    reset()
    sc = bpy.context.scene
    for ob in list(sc.objects):
        bpy.data.objects.remove(ob)
    bpy.ops.mesh.primitive_cube_add()
    cube = bpy.context.object
    cube.name = "CuboEmbutido"
    mat = textured_material("Embutido", tex_path)
    cube.data.materials.append(mat)


def build_big():
    reset()
    sc = bpy.context.scene
    for ob in list(sc.objects):
        bpy.data.objects.remove(ob)
    bpy.ops.mesh.primitive_grid_add(x_subdivisions=708, y_subdivisions=708, size=10)
    bpy.context.object.name = "Grade"


def export(path, **kw):
    bpy.ops.export_scene.fbx(filepath=path, **kw)


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if argv and argv[0] == "--dump":
        import_and_dump(os.path.abspath(argv[1]), os.path.abspath(argv[2]))
        return
    pos = [a for a in argv if not a.startswith("--")]
    root = os.path.abspath(pos[0] if pos else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests",
                                                           "data", "fbx"))
    out = os.path.join(root, "v%d%02d" % (V[0], V[1]))
    os.makedirs(out, exist_ok=True)
    tex = make_texture(root)
    big = "--big" in argv or "--big-only" in argv
    if "--big-only" not in argv:
        build_scene(tex)
        export(os.path.join(out, "scene.fbx"), path_mode="RELATIVE")
        build_scene(tex)
        export(os.path.join(out, "zup.fbx"), path_mode="RELATIVE", axis_forward="Y", axis_up="Z",
               apply_scale_options="FBX_SCALE_ALL")
        build_rig()
        export(os.path.join(out, "rig.fbx"))
        build_embed(tex)
        export(os.path.join(out, "embed.fbx"), path_mode="COPY", embed_textures=True)
        for name in ("scene", "zup", "rig", "embed"):
            fbx = os.path.join(out, name + ".fbx")
            secs = import_and_dump(fbx, os.path.join(out, name + ".json"))
            print("gerado:", fbx, os.path.getsize(fbx), "bytes, importado em %.3f s" % secs)
        # The embedded image was extracted by nobody: Blender packs it (nothing to clean)
    if big:
        build_big()
        fbx = os.path.join(out, "big.fbx")
        export(fbx)
        reset(empty=True)
        t0 = time.perf_counter()
        bpy.ops.import_scene.fbx(filepath=fbx)
        print("big.fbx: %d bytes, Blender importou em %.3f s" % (os.path.getsize(fbx), time.perf_counter() - t0))


main()

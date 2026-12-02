# F6 Pipeline, the Blender side (run by tools/f6_pipeline.py, always with --factory-startup):
#   blender -b --factory-startup --python tools/f6_blender.py -- scene <out_dir>
#       builds the test scene and writes scene.blend, scene.fbx/.usdc/.abc/.glb, tex/*.png and truth.json
#   blender -b --factory-startup --python tools/f6_blender.py -- dump <file> <out.json>
#       imports a file into an empty scene and writes what Blender sees (the same schema as tlender_tests f6-dump)
import json
import math
import os
import sys

import bpy
from mathutils import Matrix, Quaternion, Vector

FRAMES = [1, 7, 13, 19, 24]


def r6(x):
    return round(float(x), 6)


def vec(v):
    return [r6(x) for x in v]


def link(ob):
    bpy.context.scene.collection.objects.link(ob)
    return ob


def activate(ob):
    for o in bpy.context.scene.objects:
        o.select_set(False)
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob


# ---------------------------------------------------------------------------
# The test scene
# ---------------------------------------------------------------------------

def make_image(path, name, pixel):
    n = 32
    img = bpy.data.images.new(name, n, n, alpha=True)
    px = []
    for y in range(n):
        for x in range(n):
            px.extend(pixel(x, y))
    img.pixels = px
    img.filepath_raw = path
    img.file_format = "PNG"
    img.save()
    bpy.data.images.remove(img)
    out = bpy.data.images.load(path)
    out.name = name
    return out


def make_material(name, color, metallic, roughness, color_img=None, rough_img=None):
    ma = bpy.data.materials.new(name)
    ma.use_nodes = True
    nt = ma.node_tree
    bsdf = next(n for n in nt.nodes if n.type == "BSDF_PRINCIPLED")
    bsdf.inputs["Base Color"].default_value = (*color, 1.0)
    bsdf.inputs["Metallic"].default_value = metallic
    bsdf.inputs["Roughness"].default_value = roughness
    if color_img:
        t = nt.nodes.new("ShaderNodeTexImage")
        t.image = color_img
        nt.links.new(t.outputs["Color"], bsdf.inputs["Base Color"])
    if rough_img:
        t = nt.nodes.new("ShaderNodeTexImage")
        t.image = rough_img
        rough_img.colorspace_settings.name = "Non-Color"
        nt.links.new(t.outputs["Color"], bsdf.inputs["Roughness"])
    return ma


def mesh_object(name, verts, faces, uvs=None):
    me = bpy.data.meshes.new(name)
    me.from_pydata(verts, [], faces)
    me.update()
    if uvs:
        layer = me.uv_layers.new(name="UVMap")
        i = 0
        for f in uvs:
            for uv in f:
                layer.data[i].uv = uv
                i += 1
    return link(bpy.data.objects.new(name, me))


def cube(name, size):
    h = size / 2
    v = [(x, y, z) for z in (-h, h) for y in (-h, h) for x in (-h, h)]
    f = [(0, 2, 3, 1), (4, 5, 7, 6), (0, 1, 5, 4), (2, 6, 7, 3), (0, 4, 6, 2), (1, 3, 7, 5)]
    uv = [[(i / 6.0, 0.1), ((i + 1) / 6.0, 0.1), ((i + 1) / 6.0, 0.8), (i / 6.0, 0.8)] for i in range(6)]
    return mesh_object(name, v, f, uv)


def key(ob, path, frame, value):
    setattr(ob, path, value)
    ob.keyframe_insert(path, frame=frame)


def build(out):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.fps = 24
    sc.frame_start, sc.frame_end = 1, 24
    tex = os.path.join(out, "tex")
    os.makedirs(tex, exist_ok=True)
    cimg = make_image(os.path.join(tex, "f6_cor.png"), "f6_cor.png",
                      lambda x, y: (1.0, 0.3, 0.1, 1.0) if ((x // 8) + (y // 8)) % 2 else (0.1, 0.4, 0.9, 1.0))
    rimg = make_image(os.path.join(tex, "f6_rug.png"), "f6_rug.png",
                      lambda x, y: (x / 31.0, x / 31.0, x / 31.0, 1.0))
    ma = make_material("MatCor", (0.8, 0.8, 0.8), 0.0, 0.4, color_img=cimg)
    mb = make_material("MatRug", (0.6, 0.2, 0.1), 0.3, 0.5, rough_img=rimg)

    root = link(bpy.data.objects.new("Raiz", None))
    root.location = (0.5, 0.2, 0.1)
    root.rotation_euler = (0.0, 0.0, math.radians(20))

    # Armature: three bones, the last one bent and rolled
    ad = bpy.data.armatures.new("Rig")
    rig = link(bpy.data.objects.new("Rig", ad))
    rig.parent = root
    activate(rig)
    bpy.ops.object.mode_set(mode="EDIT")
    pts = [(0, 0, 0), (0, 0, 1), (0, 0.15, 2), (0.3, 0.1, 2.9)]
    prev = None
    for i, name in enumerate(("Base", "Meio", "Ponta")):
        b = ad.edit_bones.new(name)
        b.head, b.tail = pts[i], pts[i + 1]
        b.roll = 0.0 if i < 2 else 0.5
        if prev:
            b.parent = prev
            b.use_connect = True
        prev = b
    bpy.ops.object.mode_set(mode="OBJECT")
    poses = {1: ((0, 0, 0), 0.0, 0.0, 0.0), 12: ((0.2, 0, 0.1), 0.15, 0.6, -0.5), 24: ((0, 0, 0), -0.2, -0.4, 0.7)}
    for f, (loc, a0, a1, a2) in poses.items():
        for name, axis, ang in (("Base", (0, 0, 1), a0), ("Meio", (1, 0, 0), a1), ("Ponta", (0.6, 0, 0.8), a2)):
            pb = rig.pose.bones[name]
            pb.rotation_mode = "QUATERNION"
            pb.rotation_quaternion = Quaternion(axis, ang)
            pb.keyframe_insert("rotation_quaternion", frame=f)
        pb = rig.pose.bones["Base"]
        pb.location = loc
        pb.keyframe_insert("location", frame=f)

    # Skinned tube: UVs, two materials, blended weights, a shape key
    seg, rings = 12, 13
    verts, faces, uvs = [], [], []
    for r in range(rings):
        z = 2.9 * r / (rings - 1)
        rad = 0.35 - 0.1 * r / (rings - 1)
        for s in range(seg):
            a = 2 * math.pi * s / seg
            verts.append((rad * math.cos(a), rad * math.sin(a), z))
    for r in range(rings - 1):
        for s in range(seg):
            faces.append((r * seg + s, r * seg + (s + 1) % seg, (r + 1) * seg + (s + 1) % seg, (r + 1) * seg + s))
            u0, u1, v0, v1 = s / seg, (s + 1) / seg, r / (rings - 1), (r + 1) / (rings - 1)
            uvs.append([(u0, v0), (u1, v0), (u1, v1), (u0, v1)])
    body = mesh_object("Corpo", verts, faces, uvs)
    body.data.materials.append(ma)
    body.data.materials.append(mb)
    for i, p in enumerate(body.data.polygons):
        p.material_index = 0 if i < len(faces) // 2 else 1
        p.use_smooth = True
    groups = [body.vertex_groups.new(name=n) for n in ("Base", "Meio", "Ponta")]
    for i, v in enumerate(verts):
        z = v[2]
        w1 = min(max((z - 0.6) / 0.8, 0.0), 1.0)
        w2 = min(max((z - 1.6) / 0.8, 0.0), 1.0)
        ws = (1.0 - w1, w1 * (1.0 - w2), w1 * w2)
        for g, w in zip(groups, ws):
            if w > 0:
                g.add([i], w, "REPLACE")
    body.parent = rig
    mod = body.modifiers.new("Armature", "ARMATURE")
    mod.object = rig
    body.shape_key_add(name="Basis", from_mix=False)
    k = body.shape_key_add(name="Inchar", from_mix=False)
    for i, v in enumerate(verts):
        s = 1.0 + 0.6 * math.exp(-((v[2] - 1.3) ** 2) / 0.15)
        k.data[i].co = (v[0] * s, v[1] * s, v[2])
    for f, val in ((1, 0.0), (12, 1.0), (24, 0.25)):
        k.value = val
        k.keyframe_insert("value", frame=f)

    # A box on the last bone
    box = cube("Caixa", 0.3)
    box.data.materials.append(mb)
    box.parent = rig
    box.parent_type = "BONE"
    box.parent_bone = "Ponta"
    box.location = (0.1, 0.2, 0.0)
    box.rotation_euler = (0.2, 0.0, 0.4)

    # A face-like grid with two shape keys and no armature
    n = 5
    gv = [((x / (n - 1)) - 0.5 + 2.5, 0.0, (y / (n - 1)) - 0.5) for y in range(n) for x in range(n)]
    gf, gu = [], []
    for y in range(n - 1):
        for x in range(n - 1):
            idx = (y * n + x, y * n + x + 1, (y + 1) * n + x + 1, (y + 1) * n + x)
            gf.append(idx)
            gu.append([((i % n) / (n - 1), (i // n) / (n - 1)) for i in idx])
    face = mesh_object("Rosto", gv, gf, gu)
    face.data.materials.append(ma)
    face.shape_key_add(name="Basis", from_mix=False)
    ka = face.shape_key_add(name="Sorrir", from_mix=False)
    kb = face.shape_key_add(name="Piscar", from_mix=False)
    for i, v in enumerate(gv):
        ka.data[i].co = (v[0], v[1] - 0.3 * abs(v[0] - 2.5), v[2] + 0.2 * (v[0] - 2.5) ** 2)
        kb.data[i].co = (v[0], v[1], v[2] * (0.2 if v[2] > 0 else 1.0))
    for f, a, b in ((1, 0.0, 0.0), (7, 1.0, 0.0), (19, 0.3, 1.0), (24, 0.0, 0.0)):
        ka.value, kb.value = a, b
        ka.keyframe_insert("value", frame=f)
        kb.keyframe_insert("value", frame=f)

    # Object animation and a child with a parent inverse
    par = cube("Pai", 0.6)
    par.data.materials.append(ma)
    for f, loc, rot, s in ((1, (-2.5, 0, 0), (0, 0, 0), (1, 1, 1)),
                           (12, (-2.5, 1, 0.5), (0.5, 0.3, 1.2), (1.4, 1.4, 1.4)),
                           (24, (-2.0, 0, 1), (0, 0, 2.5), (1, 1, 1))):
        key(par, "location", f, loc)
        key(par, "rotation_euler", f, rot)
        key(par, "scale", f, s)
    child = cube("Filho", 0.25)
    child.data.materials.append(mb)
    child.location = (-1.6, 0.4, 0.3)
    child.rotation_euler = (0.3, 0.1, 0.2)
    sc.frame_set(1)
    bpy.context.view_layer.update()
    child.parent = par
    child.matrix_parent_inverse = par.matrix_world.inverted()

    cam = link(bpy.data.objects.new("Camera", bpy.data.cameras.new("Camera")))
    cam.data.lens = 42.0
    cam.rotation_euler = (math.radians(80), 0, math.radians(5))
    key(cam, "location", 1, (0, -9, 2))
    key(cam, "location", 24, (1.5, -7, 2.5))

    def light(name, kind, energy, color, loc, rot=(0, 0, 0)):
        la = bpy.data.lights.new(name, kind)
        la.energy, la.color = energy, color
        ob = link(bpy.data.objects.new(name, la))
        ob.location, ob.rotation_euler = loc, rot
        return ob

    light("Sol", "SUN", 3.0, (1.0, 0.9, 0.8), (0, 0, 5), (0.6, 0.2, 0))
    light("Ponto", "POINT", 100.0, (0.2, 0.5, 1.0), (2, -2, 3))
    sp = light("Spot", "SPOT", 200.0, (1.0, 0.4, 0.4), (-3, -3, 4), (0.8, 0, -0.7))
    sp.data.spot_size, sp.data.spot_blend = math.radians(45), 0.3
    ar = light("Area", "AREA", 50.0, (0.5, 1.0, 0.5), (0, 3, 3), (-0.9, 0, 0))
    ar.data.size = 2.0
    sc.frame_set(1)


def export_all(out):
    p = lambda ext: os.path.join(out, "scene." + ext)
    bpy.ops.wm.save_as_mainfile(filepath=p("blend"), relative_remap=False)
    bpy.ops.export_scene.fbx(filepath=p("fbx"), path_mode="COPY", embed_textures=True, add_leaf_bones=False,
                             bake_anim_use_all_actions=False, bake_anim_use_nla_strips=False)
    bpy.ops.wm.usd_export(filepath=p("usdc"), export_animation=True, export_armatures=True, export_shapekeys=True)
    bpy.ops.wm.alembic_export(filepath=p("abc"), start=1, end=24, face_sets=True, as_background_job=False)
    bpy.ops.export_scene.gltf(filepath=p("glb"), export_format="GLB", export_cameras=True, export_lights=True)


# ---------------------------------------------------------------------------
# Dump
# ---------------------------------------------------------------------------

def image_behind(socket, seen=0):
    if not socket.is_linked or seen > 6:
        return None
    n = socket.links[0].from_node
    if n.type == "TEX_IMAGE":
        if not n.image:
            return None
        return os.path.basename(bpy.path.abspath(n.image.filepath) or n.image.name).replace("\\", "/")
    for s in n.inputs:
        r = image_behind(s, seen + 1)
        if r:
            return r
    return None


def dump_material(ma):
    d = {"base_color": [0.8, 0.8, 0.8], "metallic": 0.0, "roughness": 0.5, "textures": {}}
    if not ma.node_tree:
        return d
    bsdf = next((n for n in ma.node_tree.nodes if n.type == "BSDF_PRINCIPLED"), None)
    if not bsdf:
        return d
    d["base_color"] = vec(bsdf.inputs["Base Color"].default_value[:3])
    d["metallic"] = r6(bsdf.inputs["Metallic"].default_value)
    d["roughness"] = r6(bsdf.inputs["Roughness"].default_value)
    for key_, sock in (("base_color", "Base Color"), ("metallic", "Metallic"), ("roughness", "Roughness"),
                       ("normal", "Normal")):
        img = image_behind(bsdf.inputs[sock])
        if img:
            d["textures"][key_] = img
    return d


def dump(path_json):
    sc = bpy.context.scene
    data = {"fps": r6(sc.render.fps / sc.render.fps_base), "range": [sc.frame_start, sc.frame_end], "objects": {},
            "materials": {}}
    objs = [o for o in sc.objects if not (o.type == "MESH" and o.name.startswith("Icosphere"))]
    sc.frame_set(FRAMES[0])
    for ob in objs:
        o = {"type": ob.type, "parent": ob.parent.name if ob.parent else "",
             "parent_bone": ob.parent_bone if ob.parent and ob.parent_type == "BONE" else "", "world": {}}
        if ob.type == "MESH":
            me = ob.data
            w = ob.matrix_world.copy()
            uv = me.uv_layers.active.data if me.uv_layers.active else None
            faces = []
            for p in me.polygons:
                slot = ob.material_slots[p.material_index] if p.material_index < len(ob.material_slots) else None
                faces.append({"s": int(p.use_smooth), "m": slot.material.name if slot and slot.material else "", "v": list(p.vertices),
                              "uv": [vec(uv[i].uv) if uv else [0, 0] for i in p.loop_indices]})
            names = [g.name for g in ob.vertex_groups]
            weights = {n: [0.0] * len(me.vertices) for n in names}
            for v in me.vertices:
                for g in v.groups:
                    weights[names[g.group]][v.index] = r6(g.weight)
            base = me.shape_keys.reference_key.data if me.shape_keys else me.vertices
            o["mesh"] = {"rest": [vec(w @ v.co) for v in base], "faces": faces, "weights": weights,
                         "shape_keys": [k.name for k in me.shape_keys.key_blocks] if me.shape_keys else [], "eval": {}}
        elif ob.type == "CAMERA":
            # the lens on a 36 mm wide frame with the same horizontal view (whatever the sensor fit says)
            fr = ob.data.view_frame(scene=sc)
            width = max(v.x for v in fr) - min(v.x for v in fr)
            o["camera"] = {"lens": r6(36.0 * -fr[0].z / width)}
        elif ob.type == "LIGHT":
            la = ob.data
            o["light"] = {"type": la.type, "energy": r6(la.energy), "color": vec(la.color)}
            if la.type == "SPOT":
                o["light"].update(spot_size=r6(la.spot_size), spot_blend=r6(la.spot_blend))
            if la.type == "AREA":
                o["light"]["size"] = r6(la.size)
        elif ob.type == "ARMATURE":
            o["bones"] = {b.name: {"parent": b.parent.name if b.parent else "", "eval": {}} for b in ob.data.bones}
        data["objects"][ob.name] = o
    for f in FRAMES:
        sc.frame_set(f)
        dg = bpy.context.evaluated_depsgraph_get()
        for ob in objs:
            o = data["objects"][ob.name]
            ev = ob.evaluated_get(dg)
            o["world"][str(f)] = [r6(ev.matrix_world[r][c]) for r in range(4) for c in range(4)]
            if ob.type == "MESH":
                me = ev.to_mesh()
                if len(me.vertices) == len(o["mesh"]["rest"]):
                    o["mesh"]["eval"][str(f)] = [vec(ev.matrix_world @ v.co) for v in me.vertices]
                else:
                    o["mesh"]["eval"][str(f)] = []
                ev.to_mesh_clear()
            if ob.type == "ARMATURE":
                for pb in ev.pose.bones:
                    o["bones"][pb.name]["eval"][str(f)] = [vec(ev.matrix_world @ pb.head), vec(ev.matrix_world @ pb.tail)]
    for ma in bpy.data.materials:
        if ma.users and ma.name != "Dots Stroke":
            data["materials"][ma.name] = dump_material(ma)
    with open(path_json, "w", encoding="utf-8") as fp:
        json.dump(data, fp, separators=(",", ":"))


def patch_light_import():
    """Blender 5.x's FBX importer stops on every light (lamp.cycles.cast_shadow is gone): without that line."""
    import importlib
    mod = importlib.import_module("io_scene_fbx.import_fbx")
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
            name = mod.elem_name_ensure_class(fbx_obj, b'NodeAttribute')
            return [la for la in bpy.data.lights if la.name.startswith(name)][-1]
    mod.blen_read_light = read_light


def import_file(path):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.fps = 24
    ext = os.path.splitext(path)[1].lower()
    if ext == ".fbx":
        patch_light_import()
        bpy.ops.import_scene.fbx(filepath=path)
    elif ext in (".usd", ".usda", ".usdc", ".usdz"):
        bpy.ops.wm.usd_import(filepath=path)
    elif ext == ".abc":
        bpy.ops.wm.alembic_import(filepath=path, as_background_job=False)
    elif ext in (".glb", ".gltf"):
        bpy.ops.import_scene.gltf(filepath=path)
        # one glTF animation per action: Blender plays only the first and parks the others in muted NLA tracks
        for idb in list(bpy.data.objects) + list(bpy.data.shape_keys):
            ad = idb.animation_data
            if ad and not ad.action and ad.nla_tracks and ad.nla_tracks[0].strips:
                st = ad.nla_tracks[0].strips[0]
                ad.action = st.action
                if getattr(st, "action_slot", None):
                    ad.action_slot = st.action_slot
    else:
        raise SystemExit("unknown format " + ext)


def main():
    args = sys.argv[sys.argv.index("--") + 1:]
    if args[0] == "scene":
        out = os.path.abspath(args[1])
        os.makedirs(out, exist_ok=True)
        build(out)
        dump(os.path.join(out, "truth.json"))
        export_all(out)
    else:
        import_file(os.path.abspath(args[1]))
        dump(os.path.abspath(args[2]))
    print("F6 OK")


main()

# Reference files for the glTF importer (tests/test_io_gltf.c): run inside each Blender version,
#
#   blender -b --factory-startup --python tools/gltf_ref.py -- <out_folder> [--all]
#
# It builds a test scene (meshes with two materials and JPEG/PNG textures, a smooth sphere with the material
# extensions, camera, point/sun/spot lights, an armature with a weighted mesh, two bone actions, an object action, a
# hierarchy and an object parented to a bone), exports it with Blender's glTF exporter (defaults: GLB) as scene.glb
# and imports that file back into an empty scene with Blender's importer (defaults). scene.json holds what Blender sees
# after that import: objects, world matrices and poses on a few frames, mesh vertices and weights, deformed vertices,
# bones, materials (node trees), images (sample pixels), cameras, lights and actions. With --all it also writes the
# .gltf variants (separate .bin + textures, and embedded data URIs) and the JPEG test images of the decoder test.
#
# Also: blender -b --factory-startup --python tools/gltf_ref.py -- --dump <file.glb|.gltf> <out.json> imports any
# file with Blender's importer and writes the same JSON (tlender_tests gltf-compare <file> <json> compares).
import json
import math
import os
import sys

import bpy
from mathutils import Matrix, Vector

FRAMES = [1, 6, 12, 20]


def argv_after_dashes():
    return sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def mat(m):
    return [[float(m[r][c]) for c in range(4)] for r in range(4)]


def vec(v):
    return [float(x) for x in v]


def clear_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.fps = 24
    sc.frame_start = 1
    sc.frame_end = 24
    sc.render.resolution_x = 1920
    sc.render.resolution_y = 1080


def action_fcurves(act):
    out = []
    if hasattr(act, "layers") and len(act.layers) > 0:
        for layer in act.layers:
            for strip in layer.strips:
                for cb in getattr(strip, "channelbags", []):
                    out.extend(cb.fcurves)
        if out:
            return out
    return list(getattr(act, "fcurves", []))


# --- Test images (OpenImageIO in Blender's Python) -----------------------------------------------------------------

def write_images(folder):
    import numpy as np
    import OpenImageIO as oiio
    os.makedirs(folder, exist_ok=True)
    w, h = 64, 48
    y, x = np.mgrid[0:h, 0:w]
    rgb = np.zeros((h, w, 3), dtype=np.uint8)
    rgb[..., 0] = (x * 255 // (w - 1)).astype(np.uint8)
    rgb[..., 1] = (y * 255 // (h - 1)).astype(np.uint8)
    rgb[..., 2] = (((x // 8 + y // 8) % 2) * 200 + 30).astype(np.uint8)

    def save(name, pixels, attrs=None):
        path = os.path.join(folder, name)
        spec = oiio.ImageSpec(pixels.shape[1], pixels.shape[0], pixels.shape[2], oiio.UINT8)
        for k, v in (attrs or {}).items():
            spec.attribute(k, v)
        out = oiio.ImageOutput.create(path)
        out.open(path, spec)
        out.write_image(pixels)
        out.close()
        return path

    paths = {}
    paths["albedo"] = save("albedo.jpg", rgb, {"Compression": "jpeg:85"})
    mr = np.zeros((h, w, 3), dtype=np.uint8)
    mr[..., 0] = 255
    mr[..., 1] = (x * 200 // (w - 1) + 40).astype(np.uint8)   # roughness
    mr[..., 2] = (y * 255 // (h - 1)).astype(np.uint8)        # metallic
    paths["mr"] = save("metal_rough.png", mr)
    nrm = np.zeros((h, w, 3), dtype=np.uint8)
    nrm[..., 0] = 128
    nrm[..., 1] = 128
    nrm[..., 2] = 255
    paths["normal"] = save("normal.png", nrm)
    emi = np.zeros((h, w, 3), dtype=np.uint8)
    emi[..., 0] = ((x // 4) % 2 * 255).astype(np.uint8)
    paths["emission"] = save("emission.jpg", emi, {"Compression": "jpeg:90"})
    return paths


def write_jpeg_tests(folder):
    """JPEG variants for the decoder test, and what libjpeg (OpenImageIO) decodes from each, as PNG."""
    import numpy as np
    import OpenImageIO as oiio
    os.makedirs(folder, exist_ok=True)
    w, h = 61, 45  # not multiples of 8 or 16: partial blocks and MCUs
    y, x = np.mgrid[0:h, 0:w]
    rgb = np.zeros((h, w, 3), dtype=np.uint8)
    rgb[..., 0] = ((np.sin(x * 0.31) * 0.5 + 0.5) * 255).astype(np.uint8)
    rgb[..., 1] = ((np.cos(y * 0.23 + x * 0.05) * 0.5 + 0.5) * 255).astype(np.uint8)
    rgb[..., 2] = (((x // 5 + y // 7) % 3) * 110).astype(np.uint8)
    gray = rgb[..., :1].copy()
    variants = [
        ("baseline_420", rgb, {"Compression": "jpeg:80"}),
        ("baseline_444", rgb, {"Compression": "jpeg:92", "jpeg:subsampling": "4:4:4"}),
        ("baseline_422", rgb, {"Compression": "jpeg:75", "jpeg:subsampling": "4:2:2"}),
        ("gray", gray, {"Compression": "jpeg:85"}),
        ("progressive_420", rgb, {"Compression": "jpeg:80", "jpeg:progressive": 1}),
        ("progressive_444", rgb, {"Compression": "jpeg:95", "jpeg:progressive": 1, "jpeg:subsampling": "4:4:4"}),
        ("progressive_gray", gray, {"Compression": "jpeg:70", "jpeg:progressive": 1}),
    ]
    for name, px, attrs in variants:
        path = os.path.join(folder, name + ".jpg")
        spec = oiio.ImageSpec(px.shape[1], px.shape[0], px.shape[2], oiio.UINT8)
        for k, v in attrs.items():
            spec.attribute(k, v)
        out = oiio.ImageOutput.create(path)
        out.open(path, spec)
        out.write_image(px)
        out.close()
        inp = oiio.ImageInput.open(path)
        dec = inp.read_image(oiio.UINT8)
        inp.close()
        dec = np.asarray(dec).reshape(h, w, -1)
        if dec.shape[2] == 1:
            dec = np.repeat(dec, 3, axis=2)
        ref = os.path.join(folder, name + "_ref.png")
        spec = oiio.ImageSpec(w, h, 3, oiio.UINT8)
        out = oiio.ImageOutput.create(ref)
        out.open(ref, spec)
        out.write_image(np.ascontiguousarray(dec[..., :3]))
        out.close()
        print("JPEG", name, "progressive" if "progressive" in name else "baseline")


# --- Scene -------------------------------------------------------------------------------------------------------

def principled(mat):
    mat.use_nodes = True
    return mat.node_tree.nodes.get("Principled BSDF")


def image_node(mat, path, non_color, x, y):
    nt = mat.node_tree
    n = nt.nodes.new("ShaderNodeTexImage")
    n.image = bpy.data.images.load(path, check_existing=True)
    if non_color:
        n.image.colorspace_settings.name = "Non-Color"
    n.location = (x, y)
    return n


def build_scene(images):
    clear_scene()
    sc = bpy.context.scene
    col = sc.collection

    # Materials
    m_tex = bpy.data.materials.new("Textured")
    p = principled(m_tex)
    t = image_node(m_tex, images["albedo"], False, -600, 300)
    m_tex.node_tree.links.new(t.outputs["Color"], p.inputs["Base Color"])
    p.inputs["Metallic"].default_value = 0.2
    p.inputs["Roughness"].default_value = 0.6

    m_pbr = bpy.data.materials.new("MetalRough")
    p = principled(m_pbr)
    nt = m_pbr.node_tree
    t = image_node(m_pbr, images["mr"], True, -800, 0)
    sep = nt.nodes.new("ShaderNodeSeparateColor")
    sep.location = (-500, 0)
    nt.links.new(t.outputs["Color"], sep.inputs["Color"])
    nt.links.new(sep.outputs["Green"], p.inputs["Roughness"])
    nt.links.new(sep.outputs["Blue"], p.inputs["Metallic"])
    nm = image_node(m_pbr, images["normal"], True, -800, -300)
    nmap = nt.nodes.new("ShaderNodeNormalMap")
    nt.links.new(nm.outputs["Color"], nmap.inputs["Color"])
    nt.links.new(nmap.outputs["Normal"], p.inputs["Normal"])
    em = image_node(m_pbr, images["emission"], False, -800, 300)
    nt.links.new(em.outputs["Color"], p.inputs["Emission Color"])
    p.inputs["Emission Strength"].default_value = 2.5
    p.inputs["Base Color"].default_value = (0.9, 0.3, 0.2, 1.0)
    p.inputs["Alpha"].default_value = 0.5
    if bpy.app.version < (4, 2, 0):
        m_pbr.blend_method = "BLEND"  # 4.2+: the exporter reads the alpha from the node tree

    m_ext = bpy.data.materials.new("Extensions")
    p = principled(m_ext)
    p.inputs["Base Color"].default_value = (0.1, 0.5, 0.8, 1.0)
    p.inputs["Roughness"].default_value = 0.25
    p.inputs["IOR"].default_value = 1.33
    p.inputs["Transmission Weight"].default_value = 0.7
    p.inputs["Coat Weight"].default_value = 0.4
    p.inputs["Coat Roughness"].default_value = 0.1
    p.inputs["Sheen Weight"].default_value = 1.0
    p.inputs["Sheen Tint"].default_value = (0.8, 0.6, 0.4, 1.0)
    p.inputs["Sheen Roughness"].default_value = 0.3
    p.inputs["Specular IOR Level"].default_value = 0.7
    p.inputs["Emission Color"].default_value = (1.0, 0.5, 0.0, 1.0)
    p.inputs["Emission Strength"].default_value = 3.0

    # Box: flat cube with two material slots, moved, rotated, scaled, child of an empty
    bpy.ops.mesh.primitive_cube_add(size=2.0, location=(0, 0, 0))
    box = bpy.context.object
    box.name = "Box"
    box.data.name = "BoxMesh"
    box.data.materials.append(m_tex)
    box.data.materials.append(m_pbr)
    for i, poly in enumerate(box.data.polygons):
        poly.material_index = 1 if i % 2 else 0
    pivot = bpy.data.objects.new("Pivot", None)
    col.objects.link(pivot)
    pivot.location = (3.0, -1.0, 0.5)
    pivot.rotation_euler = (0.2, 0.0, 0.7)
    box.parent = pivot
    box.location = (0.5, 0.25, 1.0)
    box.rotation_euler = (0.1, 0.3, -0.2)
    box.scale = (1.0, 0.5, 0.75)

    # Sphere: smooth, the material with extensions
    bpy.ops.mesh.primitive_uv_sphere_add(segments=16, ring_count=8, radius=0.8, location=(-3.0, 1.0, 1.0))
    sph = bpy.context.object
    sph.name = "Sphere"
    bpy.ops.object.shade_smooth()
    sph.data.materials.append(m_ext)

    # Camera and lights
    bpy.ops.object.camera_add(location=(7.0, -6.0, 5.0), rotation=(1.1, 0.0, 0.85))
    cam = bpy.context.object
    cam.name = "Cam"
    cam.data.lens = 35.0
    bpy.ops.object.light_add(type="POINT", location=(4.0, 1.0, 6.0))
    lp = bpy.context.object
    lp.name = "PointLight"
    lp.data.energy = 1000.0
    lp.data.color = (1.0, 0.9, 0.8)
    bpy.ops.object.light_add(type="SUN", location=(0.0, 0.0, 10.0), rotation=(0.6, 0.2, 0.3))
    ls = bpy.context.object
    ls.name = "SunLight"
    ls.data.energy = 3.0
    bpy.ops.object.light_add(type="SPOT", location=(-4.0, -4.0, 5.0), rotation=(0.8, 0.0, -0.8))
    lsp = bpy.context.object
    lsp.name = "SpotLight"
    lsp.data.energy = 500.0
    lsp.data.spot_size = math.radians(60.0)
    lsp.data.spot_blend = 0.3

    # Rig: a spine of three bones and an arm, a skinned tube
    bpy.ops.object.armature_add(location=(0.0, 3.0, 0.0))
    rig = bpy.context.object
    rig.name = "Rig"
    rig.data.name = "RigData"
    bpy.ops.object.mode_set(mode="EDIT")
    eb = rig.data.edit_bones
    b0 = eb[0]
    b0.name = "Root"
    b0.head = (0, 0, 0)
    b0.tail = (0, 0, 1.0)
    b1 = eb.new("Spine")
    b1.head = (0, 0, 1.0)
    b1.tail = (0, 0.1, 2.0)
    b1.parent = b0
    b1.use_connect = True
    b1.roll = 0.3
    b2 = eb.new("Head")
    b2.head = (0, 0.1, 2.0)
    b2.tail = (0, 0.1, 2.6)
    b2.parent = b1
    b2.use_connect = True
    b3 = eb.new("Arm")
    b3.head = (0.1, 0.1, 1.8)
    b3.tail = (1.0, 0.2, 1.7)
    b3.parent = b1
    b3.roll = -0.5
    bpy.ops.object.mode_set(mode="OBJECT")

    bpy.ops.mesh.primitive_cylinder_add(vertices=8, radius=0.3, depth=2.6, location=(0.0, 3.0, 1.3))
    tube = bpy.context.object
    tube.name = "Tube"
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.subdivide(number_cuts=6)
    bpy.ops.object.mode_set(mode="OBJECT")
    tube.data.materials.append(m_tex)
    groups = {n: tube.vertex_groups.new(name=n) for n in ("Root", "Spine", "Head", "Arm")}
    for v in tube.data.vertices:
        z = (tube.matrix_world @ v.co).z
        w_root = max(0.0, min(1.0, (1.4 - z) / 0.8))
        w_head = max(0.0, min(1.0, (z - 1.8) / 0.5))
        w_spine = max(0.0, 1.0 - w_root - w_head)
        for name, w in (("Root", w_root), ("Spine", w_spine), ("Head", w_head)):
            if w > 0.0:
                groups[name].add([v.index], w, "REPLACE")
        if v.co.x > 0.2 and z > 1.5:
            groups["Arm"].add([v.index], 0.3, "REPLACE")
    tube.parent = rig
    tube.matrix_parent_inverse = rig.matrix_world.inverted()
    mod = tube.modifiers.new("Armature", "ARMATURE")
    mod.object = rig

    # Hat parented to the Head bone
    bpy.ops.mesh.primitive_cone_add(vertices=6, radius1=0.3, depth=0.4, location=(0.0, 3.1, 2.8))
    hat = bpy.context.object
    hat.name = "Hat"
    world = hat.matrix_world.copy()
    hat.parent = rig
    hat.parent_type = "BONE"
    hat.parent_bone = "Head"
    hat.matrix_world = world

    # Actions: Wave (active) and Idle (in the NLA) on the rig, Spin on the sphere
    sc.frame_set(1)
    rig.animation_data_create()
    wave = bpy.data.actions.new("Wave")
    rig.animation_data.action = wave
    pb = rig.pose.bones
    for b in pb:
        b.rotation_mode = "QUATERNION"
    for f, a, l in ((1, 0.0, 0.0), (8, 0.6, 0.2), (16, -0.4, -0.1), (24, 0.0, 0.0)):
        pb["Spine"].rotation_quaternion = (math.cos(a / 2), math.sin(a / 2), 0.0, 0.0)
        pb["Spine"].keyframe_insert("rotation_quaternion", frame=f)
        pb["Arm"].rotation_quaternion = (math.cos(a), 0.0, 0.0, math.sin(a))
        pb["Arm"].keyframe_insert("rotation_quaternion", frame=f)
        pb["Root"].location = (l, 0.0, l * 0.5)
        pb["Root"].keyframe_insert("location", frame=f)
        pb["Head"].scale = (1.0 + l, 1.0, 1.0 - l)
        pb["Head"].keyframe_insert("scale", frame=f)
    idle = bpy.data.actions.new("Idle")
    rig.animation_data.action = idle
    for f, a in ((1, 0.0), (12, 0.25), (24, 0.0)):
        pb["Head"].rotation_quaternion = (math.cos(a), 0.0, math.sin(a), 0.0)
        pb["Head"].keyframe_insert("rotation_quaternion", frame=f)
    track = rig.animation_data.nla_tracks.new()
    track.name = "Idle"
    strip = track.strips.new("Idle", 1, idle)
    if hasattr(strip, "action_slot") and hasattr(idle, "slots") and len(idle.slots):
        strip.action_slot = idle.slots[0]
    rig.animation_data.action = wave
    if hasattr(rig.animation_data, "action_slot") and hasattr(wave, "slots") and len(wave.slots):
        rig.animation_data.action_slot = wave.slots[0]
    for b in pb:
        b.location = (0, 0, 0)
        b.rotation_quaternion = (1, 0, 0, 0)
        b.scale = (1, 1, 1)

    sph.animation_data_create()
    spin = bpy.data.actions.new("Spin")
    sph.animation_data.action = spin
    for f, z, h in ((1, 0.0, 1.0), (12, 1.5, 1.5), (24, 3.0, 1.0)):
        sph.rotation_euler = (0.0, 0.2 * z, z)
        sph.location = (-3.0, 1.0, h)
        sph.keyframe_insert("rotation_euler", frame=f)
        sph.keyframe_insert("location", frame=f)
    sc.frame_set(1)


# --- Dump --------------------------------------------------------------------------------------------------------

def dump_material(m):
    out = {"name": m.name, "nodes": [], "links": []}
    if not m.use_nodes or not m.node_tree:
        return out
    for n in m.node_tree.nodes:
        d = {"name": n.name, "type": n.bl_idname, "label": n.label, "inputs": {}}
        for s in n.inputs:
            if s.is_linked or not hasattr(s, "default_value"):
                continue
            v = s.default_value
            try:
                d["inputs"][s.identifier] = [float(x) for x in v]
            except TypeError:
                d["inputs"][s.identifier] = float(v)
        if n.bl_idname == "ShaderNodeTexImage" and n.image:
            d["image"] = os.path.basename(n.image.filepath_raw or n.image.name)
            d["image_name"] = n.image.name
            d["colorspace"] = n.image.colorspace_settings.name
            d["interpolation"] = n.interpolation
            d["extension"] = n.extension
        if n.bl_idname in ("ShaderNodeMath",):
            d["operation"] = n.operation
        if n.bl_idname == "ShaderNodeMix":
            d["blend_type"] = n.blend_type
            d["data_type"] = n.data_type
        out["nodes"].append(d)
    for l in m.node_tree.links:
        out["links"].append([l.from_node.name, l.from_socket.identifier, l.to_node.name, l.to_socket.identifier])
    return out


def dump_image(img):
    px = list(img.pixels)
    w, h = img.size
    samples = []
    for (x, y) in ((0, 0), (w - 1, 0), (w // 2, h // 2), (5, h - 3), (w - 7, h // 3)):
        i = (y * w + x) * 4
        samples.append([x, y, px[i], px[i + 1], px[i + 2], px[i + 3]])
    return {"name": img.name, "file": os.path.basename(img.filepath_raw), "size": [w, h], "samples": samples}


def dump_scene(path_json):
    sc = bpy.context.scene
    deps = bpy.context.evaluated_depsgraph_get()
    out = {"blender": bpy.app.version_string, "version": list(bpy.app.version), "fps": sc.render.fps,
           "frames": FRAMES, "objects": [], "materials": [], "images": [], "actions": []}
    # The importer's bone shape (an ico sphere in a hidden collection) is not part of the scene
    hidden = bpy.data.collections.get("glTF_not_exported")
    objs = [o for o in sc.objects if not (hidden and o.name in hidden.objects)]
    sc.frame_set(1)
    for o in objs:
        d = {"name": o.name, "type": o.type, "parent": o.parent.name if o.parent else "",
             "parent_type": o.parent_type, "parent_bone": o.parent_bone,
             "location": vec(o.location), "rotation_mode": o.rotation_mode,
             "rotation_quaternion": vec(o.rotation_quaternion), "rotation_euler": vec(o.rotation_euler),
             "scale": vec(o.scale), "matrix_parent_inverse": mat(o.matrix_parent_inverse),
             "action": o.animation_data.action.name if o.animation_data and o.animation_data.action else ""}
        if o.type == "EMPTY":
            d["empty_display_size"] = o.empty_display_size
        if o.type == "MESH":
            me = o.data
            d["mesh"] = me.name
            d["vertices"] = [vec(v.co) for v in me.vertices]
            d["polygons"] = [[list(p.vertices), p.material_index, p.use_smooth] for p in me.polygons]
            uv = me.uv_layers.active
            d["uvs"] = [vec(uv.data[i].uv) for i in range(len(me.loops))] if uv else []
            d["materials"] = [m.name if m else "" for m in me.materials]
            d["vertex_groups"] = [g.name for g in o.vertex_groups]
            weights = []
            for v in me.vertices:
                weights.append([[o.vertex_groups[g.group].name, g.weight] for g in v.groups])
            d["weights"] = weights
            d["modifiers"] = [[m.type, m.object.name if getattr(m, "object", None) else ""] for m in o.modifiers]
        if o.type == "CAMERA":
            c = o.data
            d["camera"] = {"type": c.type, "lens": c.lens, "angle_x": c.angle_x, "angle_y": c.angle_y,
                           "sensor_fit": c.sensor_fit, "sensor_width": c.sensor_width,
                           "sensor_height": c.sensor_height, "clip_start": c.clip_start, "clip_end": c.clip_end,
                           "res": [sc.render.resolution_x, sc.render.resolution_y]}
        if o.type == "LIGHT":
            l = o.data
            d["light"] = {"type": l.type, "energy": l.energy, "color": vec(l.color),
                          "radius": getattr(l, "shadow_soft_size", 0.0),
                          "spot_size": getattr(l, "spot_size", 0.0), "spot_blend": getattr(l, "spot_blend", 0.0),
                          "angle": getattr(l, "angle", 0.0)}
        if o.type == "ARMATURE":
            a = o.data
            d["show_in_front"] = o.show_in_front
            d["bones"] = [{"name": b.name, "parent": b.parent.name if b.parent else "", "head": vec(b.head_local),
                           "tail": vec(b.tail_local), "matrix_local": mat(b.matrix_local),
                           "use_connect": b.use_connect, "length": b.length} for b in a.bones]
            d["rest_pose"] = {pb.name: {"location": vec(pb.location),
                                        "rotation_quaternion": vec(pb.rotation_quaternion),
                                        "scale": vec(pb.scale)} for pb in o.pose.bones}
        out["objects"].append(d)
    # Frames: world matrices, poses and deformed vertices
    out["eval"] = []
    for f in FRAMES:
        sc.frame_set(f)
        deps = bpy.context.evaluated_depsgraph_get()
        fr = {"frame": f, "world": {}, "pose": {}, "deformed": {}}
        for o in objs:
            fr["world"][o.name] = mat(o.matrix_world)
            if o.type == "ARMATURE":
                fr["pose"][o.name] = {pb.name: mat(pb.matrix) for pb in o.pose.bones}
            if o.type == "MESH" and any(m.type == "ARMATURE" for m in o.modifiers):
                ev = o.evaluated_get(deps)
                me = ev.to_mesh()
                fr["deformed"][o.name] = [vec(ev.matrix_world @ v.co) for v in me.vertices]
                ev.to_mesh_clear()
        out["eval"].append(fr)
    # Every action the importer stashed in an object's NLA, played on its own: world matrix and pose per frame
    out["action_eval"] = []
    for o in objs:
        ad = o.animation_data
        if not ad:
            continue
        keep_action = ad.action
        keep_slot = getattr(ad, "action_slot", None)
        for track in ad.nla_tracks:
            for strip in track.strips:
                act = strip.action
                if not act:
                    continue
                ad.action = act
                if hasattr(ad, "action_slot") and getattr(strip, "action_slot", None):
                    ad.action_slot = strip.action_slot
                mute = [t.mute for t in ad.nla_tracks]
                for t in ad.nla_tracks:
                    t.mute = True
                entry = {"object": o.name, "action": act.name, "frames": []}
                for f in FRAMES:
                    sc.frame_set(f)
                    fe = {"frame": f, "world": mat(o.matrix_world)}
                    if o.type == "ARMATURE":
                        fe["pose"] = {pb.name: mat(pb.matrix) for pb in o.pose.bones}
                    entry["frames"].append(fe)
                out["action_eval"].append(entry)
                for t, m in zip(ad.nla_tracks, mute):
                    t.mute = m
        ad.action = keep_action
        if hasattr(ad, "action_slot") and keep_slot is not None:
            ad.action_slot = keep_slot
    sc.frame_set(1)
    out["materials"] = [dump_material(m) for m in bpy.data.materials]
    out["images"] = [dump_image(i) for i in bpy.data.images if i.size[0] > 0]
    for act in bpy.data.actions:
        fcs = []
        for fc in action_fcurves(act):
            fcs.append({"path": fc.data_path, "index": fc.array_index,
                        "keys": [[k.co[0], k.co[1], k.interpolation] for k in fc.keyframe_points]})
        out["actions"].append({"name": act.name, "fcurves": fcs})
    with open(path_json, "w", encoding="utf-8") as fp:
        json.dump(out, fp, indent=None, separators=(",", ":"))


def import_file(path):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.fps = 24
    sc.frame_start = 1
    sc.frame_end = 24
    sc.render.resolution_x = 1920
    sc.render.resolution_y = 1080
    bpy.ops.import_scene.gltf(filepath=path)


def main():
    args = argv_after_dashes()
    if len(args) >= 3 and args[0] == "--dump":
        import_file(os.path.abspath(args[1]))
        dump_scene(args[2])
        print("GLTF_REF dump", args[1], "->", args[2])
        return
    folder = os.path.abspath(args[0])
    os.makedirs(folder, exist_ok=True)
    full = "--all" in args
    tex = os.path.join(folder, "_src")
    images = write_images(tex)
    build_scene(images)
    glb = os.path.join(folder, "scene.glb")
    bpy.ops.export_scene.gltf(filepath=glb, export_cameras=True, export_lights=True)
    if full:
        try:
            bpy.context.preferences.addons["io_scene_gltf2"].preferences.allow_embedded_format = True
        except Exception:
            pass
        bpy.ops.export_scene.gltf(filepath=os.path.join(folder, "scene_sep.gltf"), export_format="GLTF_SEPARATE",
                                  export_cameras=True, export_lights=True)
        bpy.ops.export_scene.gltf(filepath=os.path.join(folder, "scene_emb.gltf"), export_format="GLTF_EMBEDDED",
                                  export_cameras=True, export_lights=True)
        write_jpeg_tests(os.path.join(os.path.dirname(folder), "jpeg"))
    import_file(glb)
    dump_scene(os.path.join(folder, "scene.json"))
    # The source textures are only for the export: the files carry their own copies
    for name in os.listdir(tex):
        os.remove(os.path.join(tex, name))
    os.rmdir(tex)
    print("GLTF_REF ok", bpy.app.version_string, folder)


main()

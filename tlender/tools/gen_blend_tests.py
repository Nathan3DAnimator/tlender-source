# Generates the .blend test files for Tlender's importer, each with a JSON reference dumped by Blender.
#
#   blender -b --factory-startup --python tools/gen_blend_tests.py -- <out_dir> [--big] [--only name,name]
#
# Files (all saved by the running Blender, e.g. 5.3):
#   cube_default.blend          factory startup scene, zstd-compressed
#   cube_default_raw.blend      same scene, uncompressed
#   primitives.blend            primitives, transforms, rotation modes, parenting, instances, hidden objects,
#                               cameras, all light types, world, render settings, materials, modifiers
#   animation.blend             animated objects (Bezier/linear/constant, quaternions, animated parents)
#   big_mesh.blend              (--big) 1M-triangle mesh, compressed; big_mesh_raw.blend uncompressed
#
# The JSON lists, per object: name, type, parent, world matrix (row-major), visibility, mesh counts and
# local bounds, camera/light settings, and for animated objects the F-curve keys plus world matrices
# sampled at every key frame.
import json
import math
import os
import sys
import time

import bpy
import bmesh
from mathutils import Euler, Matrix, Quaternion, Vector


def args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    out = argv[0] if argv else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "data", "blend")
    big = "--big" in argv
    only = None
    if "--only" in argv:
        only = set(argv[argv.index("--only") + 1].split(","))
    return os.path.abspath(out), big, only


# ---------------------------------------------------------------------------
# Reference dump
# ---------------------------------------------------------------------------

def mat_rows(m):
    return [round(m[r][c], 7) for r in range(4) for c in range(4)]


def channelbag_fcurves(ob):
    ad = ob.animation_data
    if not ad or not ad.action:
        return []
    act = ad.action
    # Layered (slotted) actions: Blender 4.4+
    if hasattr(act, "layers") and len(act.layers) and ad.action_slot:
        for layer in act.layers:
            for strip in layer.strips:
                cb = strip.channelbag(ad.action_slot)
                if cb:
                    return list(cb.fcurves)
        return []
    return list(getattr(act, "fcurves", []))


def principled_inputs(mat):
    if not mat or not mat.node_tree:
        return None
    for n in mat.node_tree.nodes:
        if n.type == "BSDF_PRINCIPLED":
            def val(name):
                s = n.inputs.get(name)
                if s is None:
                    return None
                v = s.default_value
                try:
                    return [round(x, 6) for x in v]
                except TypeError:
                    return round(v, 6)
            return {k: val(k) for k in ("Base Color", "Metallic", "Roughness", "IOR", "Alpha", "Emission Color",
                                        "Emission Strength", "Transmission Weight", "Coat Weight", "Sheen Weight",
                                        "Subsurface Weight")}
    return None


def dump(path):
    sc = bpy.context.scene
    vl = bpy.context.view_layer
    r = sc.render
    world = {"color": None, "strength": None}
    if sc.world:
        world["color"] = [round(x, 6) for x in sc.world.color]
        world["strength"] = 1.0
        nt = sc.world.node_tree
        if nt:
            for n in nt.nodes:
                if n.type == "BACKGROUND":
                    world["color"] = [round(x, 6) for x in n.inputs["Color"].default_value[:3]]
                    world["strength"] = round(n.inputs["Strength"].default_value, 6)
                    break
    samples = sc.eevee.taa_render_samples
    if r.engine == "CYCLES" and hasattr(sc, "cycles"):
        samples = sc.cycles.samples
    data = {
        "blender": bpy.app.version_string,
        "scene": sc.name,
        "camera": sc.camera.name if sc.camera else None,
        "active": vl.objects.active.name if vl.objects.active else None,
        "render": {"engine": r.engine, "res_x": r.resolution_x, "res_y": r.resolution_y,
                   "percent": r.resolution_percentage, "fps": round(r.fps / r.fps_base, 6),
                   "frame_start": sc.frame_start, "frame_end": sc.frame_end, "frame_current": sc.frame_current,
                   "samples": samples},
        "world": world,
        "objects": [],
        "materials": [],
    }
    frame0 = sc.frame_current
    mats = set()
    for ob in sc.objects:
        o = {"name": ob.name, "type": ob.type, "parent": ob.parent.name if ob.parent else None,
             "matrix": mat_rows(ob.matrix_world), "hide": ob.hide_get(), "hide_viewport": ob.hide_viewport,
             "selected": ob.select_get(), "rotation_mode": ob.rotation_mode,
             "modifiers": len(ob.modifiers), "constraints": len(ob.constraints),
             "color": [round(x, 6) for x in ob.color]}
        if ob.type == "MESH":
            me = ob.data
            n = len(me.vertices)
            co = [0.0] * (3 * n)
            me.vertices.foreach_get("co", co)
            if n:
                lo = [min(co[i::3]) for i in range(3)]
                hi = [max(co[i::3]) for i in range(3)]
            else:
                lo = hi = [0, 0, 0]
            sizes = [0] * len(me.polygons)
            me.polygons.foreach_get("loop_total", sizes)
            smooth = [False] * len(me.polygons)
            me.polygons.foreach_get("use_smooth", smooth)
            o["mesh"] = {"name": me.name, "verts": n, "faces": len(me.polygons), "corners": len(me.loops),
                         "tris": sum(s - 2 for s in sizes), "bmin": [round(x, 6) for x in lo],
                         "bmax": [round(x, 6) for x in hi], "smooth_faces": sum(1 for s in smooth if s),
                         "uv_maps": [uv.name for uv in me.uv_layers],
                         "first_uv": [round(x, 6) for x in me.uv_layers[0].data[0].uv] if me.uv_layers and len(me.loops) else None}
            o["materials"] = [s.material.name if s.material else None for s in ob.material_slots]
            for s in ob.material_slots:
                if s.material:
                    mats.add(s.material)
        elif ob.type == "CAMERA":
            c = ob.data
            o["camera"] = {"type": c.type, "lens": round(c.lens, 6), "sensor_width": round(c.sensor_width, 6),
                           "sensor_height": round(c.sensor_height, 6), "sensor_fit": c.sensor_fit,
                           "clip_start": round(c.clip_start, 6), "clip_end": round(c.clip_end, 6),
                           "ortho_scale": round(c.ortho_scale, 6), "shift_x": round(c.shift_x, 6),
                           "shift_y": round(c.shift_y, 6), "dof": c.dof.use_dof,
                           "focus_distance": round(c.dof.focus_distance, 6), "fstop": round(c.dof.aperture_fstop, 6),
                           "focus_object": c.dof.focus_object.name if c.dof.focus_object else None}
            # Field of view of the render (radians), the quantity Tlender must reproduce
            aspect = (r.resolution_x * r.pixel_aspect_x) / (r.resolution_y * r.pixel_aspect_y)
            fit = c.sensor_fit
            if fit == "AUTO":
                fit = "HORIZONTAL" if aspect >= 1 else "VERTICAL"
                sx = sy = c.sensor_width
            else:
                sx, sy = c.sensor_width, c.sensor_height
            if fit == "HORIZONTAL":
                hfov = 2 * math.atan(sx / 2 / c.lens)
                vfov = 2 * math.atan(math.tan(hfov / 2) / aspect)
            else:
                vfov = 2 * math.atan(sy / 2 / c.lens)
                hfov = 2 * math.atan(math.tan(vfov / 2) * aspect)
            o["camera"]["hfov"] = round(hfov, 7)
            o["camera"]["vfov"] = round(vfov, 7)
        elif ob.type == "LIGHT":
            l = ob.data
            o["light"] = {"type": l.type, "energy": round(l.energy, 6), "color": [round(x, 6) for x in l.color],
                          "radius": round(getattr(l, "shadow_soft_size", 0.0), 6),
                          "spot_size": round(getattr(l, "spot_size", 0.0), 6),
                          "spot_blend": round(getattr(l, "spot_blend", 0.0), 6),
                          "size": round(getattr(l, "size", 0.0), 6), "size_y": round(getattr(l, "size_y", 0.0), 6),
                          "shape": getattr(l, "shape", ""), "angle": round(getattr(l, "angle", 0.0), 6),
                          "exposure": round(getattr(l, "exposure", 0.0), 6)}
        fcs = channelbag_fcurves(ob)
        if fcs:
            curves = []
            frames = set()
            for fc in fcs:
                keys = [[round(k.co[0], 4), round(k.co[1], 6), k.interpolation] for k in fc.keyframe_points]
                curves.append({"path": fc.data_path, "index": fc.array_index, "keys": keys})
                for k in fc.keyframe_points:
                    frames.add(k.co[0])
            o["fcurves"] = curves
            o["key_frames"] = sorted(frames)
        mats_frames = None
        data["objects"].append(o)
    # World matrices at the key frames of each animated object and of its animated ancestors.
    for o in data["objects"]:
        ob = bpy.data.objects[o["name"]]
        frames = set(o.get("key_frames", []))
        p = ob.parent
        while p:
            po = next((x for x in data["objects"] if x["name"] == p.name), None)
            if po:
                frames |= set(po.get("key_frames", []))
            p = p.parent
        if not frames:
            continue
        samples = []
        for f in sorted(frames):
            sc.frame_set(int(math.floor(f)), subframe=f - math.floor(f))
            samples.append({"frame": round(f, 4), "matrix": mat_rows(ob.matrix_world)})
        o["samples"] = samples
    sc.frame_set(frame0)
    for m in sorted(mats, key=lambda m: m.name):
        data["materials"].append({"name": m.name, "diffuse_color": [round(x, 6) for x in m.diffuse_color],
                                  "principled": principled_inputs(m),
                                  "nodes": len(m.node_tree.nodes) if m.node_tree else 0,
                                  "links": len(m.node_tree.links) if m.node_tree else 0})
    with open(path, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=1)


def save(out, name, compress=True):
    path = os.path.join(out, name + ".blend")
    bpy.ops.wm.save_as_mainfile(filepath=path, compress=compress, copy=True)
    dump(os.path.join(out, name + ".json"))
    print("gerado:", path, os.path.getsize(path), "bytes")


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=False)


def link(ob, coll=None):
    (coll or bpy.context.scene.collection).objects.link(ob)
    return ob


def add_mesh_object(op, name, **kw):
    op(**kw)
    ob = bpy.context.active_object
    ob.name = name
    ob.data.name = name + "Mesh"
    return ob


# ---------------------------------------------------------------------------
# Scenes
# ---------------------------------------------------------------------------

def scene_cube(out):
    reset()
    save(out, "cube_default", compress=True)
    save(out, "cube_default_raw", compress=False)


def scene_primitives(out):
    reset()
    sc = bpy.context.scene
    m = bpy.ops.mesh
    # Primitives with assorted transforms
    plane = add_mesh_object(m.primitive_plane_add, "Plano", size=3, location=(0, 0, -1))
    sph = add_mesh_object(m.primitive_uv_sphere_add, "Esfera", segments=24, ring_count=12, radius=0.7,
                          location=(3, 0, 0.5))
    bpy.ops.object.shade_smooth()
    ico = add_mesh_object(m.primitive_ico_sphere_add, "Ico", subdivisions=3, radius=0.6, location=(-3, 1, 0.4))
    ico.rotation_mode = "QUATERNION"
    ico.rotation_quaternion = Quaternion((0.3, 1.0, -0.2), 0.9)
    cyl = add_mesh_object(m.primitive_cylinder_add, "Cilindro", vertices=16, radius=0.5, depth=1.5,
                          location=(0, 3, 0.75))
    cyl.rotation_mode = "ZYX"
    cyl.rotation_euler = (0.4, -0.3, 1.1)
    cone = add_mesh_object(m.primitive_cone_add, "Cone", vertices=12, location=(0, -3, 0.5))
    cone.rotation_mode = "AXIS_ANGLE"
    cone.rotation_axis_angle = (0.8, 0.0, 0.6, 0.8)
    torus = add_mesh_object(m.primitive_torus_add, "Toro", location=(3, 3, 0.3))
    torus.scale = (1.0, -0.5, 0.75)  # negative scale
    torus.rotation_euler = (0.2, 0.1, -0.7)
    monkey = add_mesh_object(m.primitive_monkey_add, "Macaco", location=(-3, -3, 1))
    monkey.delta_location = (0.0, 0.0, 0.5)
    monkey.delta_rotation_euler = (0.0, 0.0, 0.5)
    monkey.delta_scale = (1.2, 1.2, 1.2)
    m.primitive_cube_add(location=(6, 0, 0))  # stays named "Cube.001"

    # Linked duplicates (one mesh, three objects)
    base = add_mesh_object(m.primitive_cube_add, "Instancia", size=0.5, location=(-6, 0, 0))
    for i in range(2):
        dup = base.copy()
        dup.name = "Instancia.%03d" % (i + 1)
        dup.location = (-6, 1.5 * (i + 1), 0.25 * i)
        dup.rotation_euler = (0, 0, 0.3 * (i + 1))
        link(dup, base.users_collection[0])

    # Parent hierarchy: empty -> cube -> sphere -> cone, parented with parent-inverse matrices
    empty = bpy.data.objects.new("Vazio", None)
    link(empty)
    empty.location = (1, -6, 1)
    empty.rotation_euler = (0, 0, 0.785398)
    empty.scale = (2, 2, 2)
    pa = add_mesh_object(m.primitive_cube_add, "Pai", size=0.6, location=(2, -6, 1))
    fi = add_mesh_object(m.primitive_uv_sphere_add, "Filho", radius=0.3, location=(2.5, -6, 2))
    ne = add_mesh_object(m.primitive_cone_add, "Neto", radius1=0.2, depth=0.5, location=(3, -6.5, 2.5))
    bpy.context.view_layer.update()
    for child, parent in ((pa, empty), (fi, pa), (ne, fi)):
        mw = child.matrix_world.copy()
        child.parent = parent
        child.matrix_parent_inverse = parent.matrix_world.inverted()
        child.matrix_world = mw
    pa.rotation_euler = (0.3, 0.0, 0.2)  # after parenting: changes the children too
    fi.location.x += 0.2
    # Child without parent inverse (identity): local transform relative to the parent
    raw = add_mesh_object(m.primitive_cube_add, "FilhoSemInversa", size=0.2)
    raw.parent = pa
    raw.location = (0.5, 0.5, 0.5)

    # Hidden objects
    h1 = add_mesh_object(m.primitive_cube_add, "OcultoOlho", size=0.4, location=(6, 3, 0))
    h1.hide_set(True)
    h2 = add_mesh_object(m.primitive_cube_add, "OcultoViewport", size=0.4, location=(6, -3, 0))
    h2.hide_viewport = True

    # Collection hierarchy
    coll = bpy.data.collections.new("Grupo")
    sc.collection.children.link(coll)
    sub = bpy.data.collections.new("Subgrupo")
    coll.children.link(sub)
    g1 = add_mesh_object(m.primitive_cube_add, "NoGrupo", size=0.3, location=(0, 6, 0))
    for c in list(g1.users_collection):
        c.objects.unlink(g1)
    sub.objects.link(g1)

    # UV map and smooth shading on one object
    sph.data.uv_layers.new(name="UVExtra")

    # Modifiers and a constraint (reported as ignored)
    sph.modifiers.new("Subdiv", "SUBSURF")
    monkey.modifiers.new("Bevel", "BEVEL")
    monkey.modifiers.new("Solid", "SOLIDIFY")
    cone.constraints.new("COPY_LOCATION")

    # Materials
    mat = bpy.data.materials.new("Vermelho")
    mat.use_nodes = True
    bsdf = mat.node_tree.nodes.get("Principled BSDF")
    bsdf.inputs["Base Color"].default_value = (0.8, 0.1, 0.05, 1.0)
    bsdf.inputs["Metallic"].default_value = 0.25
    bsdf.inputs["Roughness"].default_value = 0.35
    bsdf.inputs["IOR"].default_value = 1.45
    bsdf.inputs["Emission Color"].default_value = (0.0, 0.2, 1.0, 1.0)
    bsdf.inputs["Emission Strength"].default_value = 2.0
    bsdf.inputs["Coat Weight"].default_value = 0.5
    mat.diffuse_color = (0.7, 0.2, 0.1, 1.0)
    sph.data.materials.append(mat)
    mat2 = bpy.data.materials.new("Vidro")
    mat2.use_nodes = True
    b2 = mat2.node_tree.nodes.get("Principled BSDF")
    b2.inputs["Transmission Weight"].default_value = 1.0
    b2.inputs["Roughness"].default_value = 0.05
    b2.inputs["Alpha"].default_value = 0.9
    b2.inputs["Base Color"].default_value = (0.9, 1.0, 0.95, 1.0)
    tex = mat2.node_tree.nodes.new("ShaderNodeTexNoise")
    mat2.node_tree.links.new(tex.outputs["Fac"], b2.inputs["Sheen Weight"])
    torus.data.materials.append(mat2)
    # Object-linked material slot overriding the mesh's
    cyl.data.materials.append(mat)
    cyl.material_slots[0].link = "OBJECT"
    cyl.material_slots[0].material = mat2
    plane.color = (0.2, 0.6, 0.3, 1.0)

    # Cameras: the scene camera with custom sensor/fit/DOF, plus a second one
    cam = bpy.data.objects["Camera"]
    cam.data.lens = 35
    cam.data.sensor_width = 24
    cam.data.sensor_height = 18
    cam.data.sensor_fit = "VERTICAL"
    cam.data.clip_start = 0.5
    cam.data.clip_end = 250
    cam.data.dof.use_dof = True
    cam.data.dof.focus_distance = 7.5
    cam.data.dof.aperture_fstop = 2.8
    cam.data.shift_x = 0.05
    cam2_data = bpy.data.cameras.new("CameraLateral")
    cam2_data.lens = 85
    cam2 = link(bpy.data.objects.new("CameraLateral", cam2_data))
    cam2.location = (0, -15, 2)
    cam2.rotation_euler = (math.radians(85), 0, 0)
    sc.camera = cam

    # Lights of every type
    bpy.data.objects["Light"].data.energy = 800
    bpy.data.objects["Light"].data.shadow_soft_size = 0.25
    bpy.data.objects["Light"].data.color = (1.0, 0.9, 0.8)
    for name, kind, loc in (("Sol", "SUN", (0, 0, 10)), ("Spot", "SPOT", (-4, 4, 5)), ("Area", "AREA", (4, -4, 5))):
        ld = bpy.data.lights.new(name, kind)
        lo = link(bpy.data.objects.new(name, ld))
        lo.location = loc
        lo.rotation_euler = (0.5, 0.2, 0.3)
    bpy.data.lights["Sol"].energy = 3.0
    bpy.data.lights["Sol"].angle = math.radians(2)
    bpy.data.lights["Spot"].energy = 1500
    bpy.data.lights["Spot"].spot_size = math.radians(40)
    bpy.data.lights["Spot"].spot_blend = 0.3
    bpy.data.lights["Spot"].color = (0.5, 0.7, 1.0)
    bpy.data.lights["Area"].energy = 300
    bpy.data.lights["Area"].shape = "RECTANGLE"
    bpy.data.lights["Area"].size = 2.0
    bpy.data.lights["Area"].size_y = 0.5

    # World and render settings
    bg = sc.world.node_tree.nodes.get("Background")
    bg.inputs["Color"].default_value = (0.1, 0.2, 0.4, 1.0)
    bg.inputs["Strength"].default_value = 0.7
    sc.render.engine = "CYCLES"
    sc.cycles.samples = 128
    sc.render.resolution_x = 1280
    sc.render.resolution_y = 720
    sc.render.resolution_percentage = 75
    sc.render.fps = 30
    sc.frame_start = 10
    sc.frame_end = 120
    sc.frame_current = 12

    bpy.context.view_layer.objects.active = torus
    bpy.ops.object.select_all(action="DESELECT")
    torus.select_set(True)
    save(out, "primitives")


def key(ob, path, frame, value, interp="BEZIER", index=-1):
    setattr(ob, path, value) if index < 0 else getattr(ob, path).__setitem__(index, value)
    ob.keyframe_insert(path, index=index, frame=frame)
    for fc in channelbag_fcurves(ob):
        if fc.data_path == path and (index < 0 or fc.array_index == index):
            for k in fc.keyframe_points:
                if abs(k.co[0] - frame) < 1e-4:
                    k.interpolation = interp


def scene_animation(out):
    reset()
    sc = bpy.context.scene
    sc.frame_start = 1
    sc.frame_end = 100
    cube = bpy.data.objects["Cube"]
    # Location: Bezier, rotation: linear, scale: constant, at different frames per channel group
    key(cube, "location", 1, (0, 0, 0))
    key(cube, "location", 25, (3, 1, 0.5))
    key(cube, "location", 60, (0, 4, 2))
    key(cube, "rotation_euler", 1, (0, 0, 0), "LINEAR")
    key(cube, "rotation_euler", 40, (0, 0, math.radians(400)), "LINEAR")  # > 360 degrees
    key(cube, "scale", 10, (1, 1, 1), "CONSTANT")
    key(cube, "scale", 50, (2, 1, 0.5), "CONSTANT")
    # Per-component keys at frames no other component has
    key(cube, "location", 33, 1.5, "BEZIER", index=2)

    # Quaternion rotation
    bpy.ops.mesh.primitive_monkey_add(location=(-4, 0, 0))
    q = bpy.context.active_object
    q.name = "Quat"
    q.rotation_mode = "QUATERNION"
    key(q, "rotation_quaternion", 1, Quaternion((1, 0, 0, 0)))
    key(q, "rotation_quaternion", 30, Quaternion((0, 0, 1), math.radians(120)))
    key(q, "rotation_quaternion", 70, Quaternion((1, 0, 0), math.radians(90)))

    # Animated parent with a static child and an animated child
    bpy.ops.mesh.primitive_cube_add(size=0.5, location=(4, 0, 0))
    p = bpy.context.active_object
    p.name = "PaiAnimado"
    key(p, "location", 1, (4, 0, 0))
    key(p, "location", 50, (4, 3, 1))
    key(p, "rotation_euler", 1, (0, 0, 0))
    key(p, "rotation_euler", 80, (0, 0, math.radians(180)))
    bpy.ops.mesh.primitive_uv_sphere_add(radius=0.25, location=(5, 0, 0))
    c = bpy.context.active_object
    c.name = "FilhoParado"
    c.parent = p
    c.matrix_parent_inverse = p.matrix_world.inverted()
    bpy.ops.mesh.primitive_cone_add(radius1=0.2, depth=0.4, location=(4, 0, 1))
    c2 = bpy.context.active_object
    c2.name = "FilhoAnimado"
    c2.parent = p
    c2.location = (0, 0, 1)
    key(c2, "location", 20, (0, 0, 1))
    key(c2, "location", 65, (1, 0, 1.5))

    # Many keys (one every 2 frames, a 2-turn spiral)
    bpy.ops.mesh.primitive_ico_sphere_add(radius=0.3, location=(0, -4, 0))
    sp = bpy.context.active_object
    sp.name = "Espiral"
    for i in range(0, 50):
        f = 1 + i * 2
        t = i / 49.0
        key(sp, "location", f, (math.cos(t * 4 * math.pi) * 2, -4 + math.sin(t * 4 * math.pi) * 2, t * 3))
    # Light animation (energy) is not imported: reported as ignored
    light = bpy.data.objects["Light"]
    light.data.energy = 500
    light.data.keyframe_insert("energy", frame=1)
    light.data.energy = 1500
    light.data.keyframe_insert("energy", frame=50)
    sc.frame_set(1)
    save(out, "animation")


def scene_big(out):
    reset()
    import numpy as np
    for ob in list(bpy.data.objects):
        if ob.type == "MESH":
            bpy.data.objects.remove(ob)
    n = 707  # 2 * 707^2 = 999,698 triangles
    xs = np.linspace(-5, 5, n + 1, dtype=np.float32)
    gx, gy = np.meshgrid(xs, xs)
    gz = 0.3 * np.sin(gx * 2.0) * np.cos(gy * 1.5)
    verts = np.stack([gx.ravel(), gy.ravel(), gz.ravel()], axis=1)
    idx = np.arange((n + 1) * (n + 1), dtype=np.int32).reshape(n + 1, n + 1)
    a = idx[:-1, :-1].ravel()
    b = idx[:-1, 1:].ravel()
    c = idx[1:, 1:].ravel()
    d = idx[1:, :-1].ravel()
    tris = np.empty((a.size * 2, 3), dtype=np.int32)
    tris[0::2] = np.stack([a, b, c], axis=1)
    tris[1::2] = np.stack([a, c, d], axis=1)
    me = bpy.data.meshes.new("Grade1M")
    me.vertices.add(len(verts))
    me.vertices.foreach_set("co", verts.ravel())
    me.loops.add(tris.size)
    me.loops.foreach_set("vertex_index", tris.ravel())
    me.polygons.add(len(tris))
    me.polygons.foreach_set("loop_start", np.arange(0, tris.size, 3, dtype=np.int32))
    me.update()
    ob = link(bpy.data.objects.new("Grade1M", me))
    ob.location = (0, 0, 1)
    t = time.time()
    save(out, "big_mesh", compress=True)
    print("big_mesh salvo em %.2f s" % (time.time() - t))
    save(out, "big_mesh_raw", compress=False)


def main():
    out, big, only = args()
    os.makedirs(out, exist_ok=True)
    scenes = [("cube", scene_cube), ("primitives", scene_primitives), ("animation", scene_animation)]
    if big:
        scenes.append(("big", scene_big))
    for name, fn in scenes:
        if only and name not in only:
            continue
        fn(out)


main()

# Reference files and checks of Tlender's USD importer/exporter (src/io_usd*.c), run inside Blender (it ships pxr):
#
#   blender -b --factory-startup --python tools/usd_ref.py -- gen [<out_root>]
#       Builds a test scene (meshes with material slots, an image texture, smooth/flat shading, a parented child, a
#       camera, every light type, an armature skinning a tube, object and bone animation), exports it with Blender's
#       USD exporter as .usda, .usdc and .usdz into <out_root>/vNNN/ (tests/data/usd by default) and dumps, for each
#       file, what pxr sees (<file>.pxr.json: every prim, attribute value, time sample, the local and world matrices)
#       and what Blender's importer makes of it (<file>.blender.json: objects, matrices at a few frames, meshes,
#       materials, cameras, lights, armatures, poses, skinned vertices).
#   blender ... -- comp [<out_root>]
#       The hand-written files of <out_root>/comp/*.usda (composition, xformOps, primvars, shaders...): each saved
#       again as .usdc by pxr, and both dumped (pxr and Blender), into <out_root>/comp/.
#   blender ... -- dump <file> <json>          what pxr sees of any file
#   blender ... -- verify <file> <expected.json>
#       A file written by Tlender (tlender_tests usd-export <folder>): opened with pxr (Usd.Stage.Open, flattened,
#       every prim valid) and imported with Blender's importer, both compared with what Tlender expected (objects,
#       world matrices at frames, mesh counts, deformed vertices, bones, lights, cameras); prints "OK" or the
#       differences and exits with 1.
import json
import math
import os
import shutil
import sys

import bpy
from mathutils import Matrix, Vector

V = bpy.app.version
FRAMES = [1, 6, 12, 19, 24]


def r6(x):
    return round(float(x), 6)


def vec(v):
    return [r6(x) for x in v]


def mat_rows(m):
    return [r6(m[r][c]) for r in range(len(m)) for c in range(len(m[0]))]


def op_kwargs(op, **kw):
    """Only the options this Blender's operator has."""
    names = {p.identifier for p in op.get_rna_type().properties}
    return {k: v for k, v in kw.items() if k in names}


# ---------------------------------------------------------------------------
# The test scene
# ---------------------------------------------------------------------------

def principled(name, base=(0.8, 0.8, 0.8, 1.0), rough=0.5, metal=0.0, ior=1.5, alpha=1.0, emission=None,
               strength=0.0, image=None, rough_image=None):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    nt = m.node_tree
    b = next(n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED')
    b.inputs["Base Color"].default_value = base
    b.inputs["Roughness"].default_value = rough
    b.inputs["Metallic"].default_value = metal
    b.inputs["IOR"].default_value = ior
    b.inputs["Alpha"].default_value = alpha
    if emission:
        key = "Emission Color" if "Emission Color" in b.inputs else "Emission"
        b.inputs[key].default_value = emission
        b.inputs["Emission Strength"].default_value = strength
    if image:
        t = nt.nodes.new("ShaderNodeTexImage")
        t.image = bpy.data.images.load(image)
        t.location = (-400, 200)
        nt.links.new(t.outputs["Color"], b.inputs["Base Color"])
    if rough_image:
        t = nt.nodes.new("ShaderNodeTexImage")
        t.image = bpy.data.images.load(rough_image, check_existing=True)
        t.image.colorspace_settings.name = "Non-Color"
        t.location = (-400, -100)
        nt.links.new(t.outputs["Color"], b.inputs["Roughness"])
    return m


def key_obj(ob, frame, loc=None, rot=None, scale=None):
    if loc is not None:
        ob.location = loc
        ob.keyframe_insert("location", frame=frame)
    if rot is not None:
        ob.rotation_euler = rot
        ob.keyframe_insert("rotation_euler", frame=frame)
    if scale is not None:
        ob.scale = scale
        ob.keyframe_insert("scale", frame=frame)


def build_scene(texture):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.frame_start, sc.frame_end = 1, 24
    sc.render.fps = 24
    col = sc.collection
    d = math.radians

    red = principled("Vermelho", base=(0.8, 0.1, 0.05, 1.0), rough=0.3, metal=0.2, ior=1.45)
    chk = principled("Xadrez", rough=0.6, image=texture)
    glow = principled("Brilho", base=(0.2, 0.4, 0.9, 1.0), rough=0.25, alpha=0.5, emission=(1.0, 0.5, 0.2, 1.0),
                      strength=2.0)

    bpy.ops.mesh.primitive_cube_add(size=2, location=(1, 2, 3), rotation=(d(10), d(20), d(30)))
    cube = bpy.context.active_object
    cube.name = "Cubo"
    cube.data.name = "CuboMalha"
    cube.scale = (1.0, 2.0, 0.5)
    cube.data.materials.append(red)
    cube.data.materials.append(chk)
    for i, p in enumerate(cube.data.polygons):
        p.material_index = 0 if i < 3 else 1
    key_obj(cube, 1, loc=(1, 2, 3), rot=(d(10), d(20), d(30)))
    key_obj(cube, 12, rot=(d(10), d(60), d(30)))
    key_obj(cube, 24, loc=(2, 2, 4), rot=(d(40), d(20), d(30)))

    bpy.ops.mesh.primitive_uv_sphere_add(segments=16, ring_count=8, radius=0.5, location=(1, 2, 5))
    sph = bpy.context.active_object
    sph.name = "Esfera"
    sph.data.name = "EsferaMalha"
    bpy.ops.object.shade_smooth()
    sph.data.materials.append(glow)
    sph.parent = cube
    sph.matrix_parent_inverse = cube.matrix_world.inverted()

    bpy.ops.object.camera_add(location=(7, -6, 5), rotation=(d(63), 0, d(47)))
    cam = bpy.context.active_object
    cam.name = "Camera"
    cam.data.lens = 35
    cam.data.sensor_width = 36
    cam.data.clip_start, cam.data.clip_end = 0.1, 200.0

    def light(name, kind, loc, rot=(0, 0, 0), **attrs):
        data = bpy.data.lights.new(name, kind)
        for k, v in attrs.items():
            setattr(data, k, v)
        ob = bpy.data.objects.new(name, data)
        col.objects.link(ob)
        ob.location = loc
        ob.rotation_euler = rot
        return ob

    light("Ponto", 'POINT', (4, 1, 6), energy=1000.0, color=(1.0, 0.9, 0.8), shadow_soft_size=0.25)
    light("Sol", 'SUN', (0, 0, 10), (d(30), d(10), 0), energy=3.0, angle=d(5))
    light("Holofote", 'SPOT', (-4, -4, 5), (d(45), 0, d(-45)), energy=500.0, spot_size=d(45), spot_blend=0.15,
          shadow_soft_size=0.1)
    light("AreaQuadrada", 'AREA', (0, -5, 4), (d(60), 0, 0), energy=200.0, shape='SQUARE', size=2.0)
    light("AreaRetangulo", 'AREA', (3, -5, 4), (d(60), 0, 0), energy=150.0, shape='RECTANGLE', size=1.0, size_y=0.5)
    light("AreaDisco", 'AREA', (-3, -5, 4), (d(60), 0, 0), energy=100.0, shape='DISK', size=1.5)

    # Armature with three bones skinning a tube (weights by hand: deterministic in every version)
    arm = bpy.data.armatures.new("RigDados")
    rig = bpy.data.objects.new("Rig", arm)
    col.objects.link(rig)
    rig.location = (-3, 0, 0)
    bpy.context.view_layer.objects.active = rig
    bpy.ops.object.mode_set(mode='EDIT')
    names = ["Raiz", "Meio", "Ponta"]
    prev = None
    for i, n in enumerate(names):
        e = arm.edit_bones.new(n)
        e.head = (0, 0, i)
        e.tail = (0, 0.1 * (i == 1), i + 1)
        if i == 1:
            e.roll = d(30)
        if prev:
            e.parent = prev
            e.use_connect = True
        prev = e
    bpy.ops.object.mode_set(mode='OBJECT')

    import bmesh
    bm = bmesh.new()
    rings, seg = 7, 12
    vs = []
    for r in range(rings):
        z = r * 0.5
        for s in range(seg):
            a = 2 * math.pi * s / seg
            vs.append(bm.verts.new((0.3 * math.cos(a), 0.3 * math.sin(a), z)))
    for r in range(rings - 1):
        for s in range(seg):
            a, b = r * seg + s, r * seg + (s + 1) % seg
            bm.faces.new((vs[a], vs[b], vs[b + seg], vs[a + seg]))
    me = bpy.data.meshes.new("TuboMalha")
    bm.to_mesh(me)
    tube = bpy.data.objects.new("Tubo", me)
    col.objects.link(tube)
    tube.parent = rig
    for n in names:
        tube.vertex_groups.new(name=n)
    for v in me.vertices:
        z = v.co.z
        for i, n in enumerate(names):
            w = max(0.0, 1.0 - abs(z - (i + 0.5)))
            if w > 0:
                tube.vertex_groups[n].add([v.index], w, 'REPLACE')
    mod = tube.modifiers.new("Armature", 'ARMATURE')
    mod.object = rig
    tube.data.materials.append(red)

    pb = rig.pose.bones
    for f, a, b, loc in ((1, 0, 0, (0, 0, 0)), (12, 35, 20, (0.2, 0, 0)), (24, -25, -10, (0, 0, 0.3))):
        pb["Meio"].rotation_quaternion = Matrix.Rotation(d(a), 4, 'X').to_quaternion()
        pb["Meio"].keyframe_insert("rotation_quaternion", frame=f)
        pb["Ponta"].rotation_quaternion = Matrix.Rotation(d(b), 4, 'Y').to_quaternion()
        pb["Ponta"].keyframe_insert("rotation_quaternion", frame=f)
        pb["Raiz"].location = loc
        pb["Raiz"].keyframe_insert("location", frame=f)
    key_obj(rig, 1, loc=(-3, 0, 0))
    key_obj(rig, 24, loc=(-3, 1, 0))
    sc.frame_set(1)


def export(path):
    kw = op_kwargs(bpy.ops.wm.usd_export, filepath=path, export_animation=True, export_materials=True,
                   export_uvmaps=True, export_normals=True, generate_preview_surface=True, export_textures=True,
                   export_textures_mode='NEW', relative_paths=True, export_armatures=True, overwrite_textures=True,
                   visible_objects_only=False, selected_objects_only=False, evaluation_mode='RENDER')
    bpy.ops.wm.usd_export(**kw)


# ---------------------------------------------------------------------------
# What pxr sees
# ---------------------------------------------------------------------------

def jval(v):
    """A pxr value as JSON (vectors, matrices as rows, quaternions as w x y z)."""
    from pxr import Gf, Sdf, Vt
    if v is None:
        return None
    if isinstance(v, bool):
        return v
    if isinstance(v, (int, float)):
        return r6(v) if isinstance(v, float) else v
    if isinstance(v, str):
        return v
    if isinstance(v, Sdf.AssetPath):
        return {"asset": v.path}
    if isinstance(v, Sdf.Path):
        return str(v)
    if isinstance(v, (Gf.Quatf, Gf.Quatd, Gf.Quath)):
        return [r6(v.real)] + vec(v.imaginary)
    if isinstance(v, (Gf.Matrix4d, Gf.Matrix4f, Gf.Matrix3d, Gf.Matrix3f, Gf.Matrix2d, Gf.Matrix2f)):
        n = 4 if isinstance(v, (Gf.Matrix4d, Gf.Matrix4f)) else 3 if isinstance(v, (Gf.Matrix3d, Gf.Matrix3f)) else 2
        return [r6(v[r][c]) for r in range(n) for c in range(n)]
    if hasattr(v, "__len__") and not isinstance(v, dict):
        return [jval(x) for x in v]
    if isinstance(v, dict):
        return {str(k): jval(x) for k, x in v.items()}
    try:
        return r6(v)
    except Exception:
        return str(v)


def dump_pxr(path, out):
    from pxr import Usd, UsdGeom, UsdShade
    stage = Usd.Stage.Open(path)
    meta = {
        "upAxis": UsdGeom.GetStageUpAxis(stage),
        "metersPerUnit": r6(UsdGeom.GetStageMetersPerUnit(stage)),
        "startTimeCode": r6(stage.GetStartTimeCode()),
        "endTimeCode": r6(stage.GetEndTimeCode()),
        "timeCodesPerSecond": r6(stage.GetTimeCodesPerSecond()),
        "framesPerSecond": r6(stage.GetFramesPerSecond()),
        "defaultPrim": stage.GetDefaultPrim().GetName() if stage.GetDefaultPrim() else "",
    }
    times = sorted({stage.GetStartTimeCode(), stage.GetEndTimeCode(),
                    (stage.GetStartTimeCode() + stage.GetEndTimeCode()) * 0.5})
    prims = []
    for p in stage.Traverse(Usd.TraverseInstanceProxies(Usd.PrimAllPrimsPredicate)):
        e = {"path": str(p.GetPath()), "type": str(p.GetTypeName()), "specifier": str(p.GetSpecifier()).split(".")[-1],
             "active": p.IsActive(), "instance": p.IsInstance(), "proxy": p.IsInstanceProxy(),
             "apiSchemas": [str(s) for s in p.GetAppliedSchemas()], "attrs": {}, "rels": {}}
        for a in p.GetAttributes():
            if not a.HasAuthoredValue() and not a.GetConnections():
                continue
            ae = {"type": str(a.GetTypeName()), "variability": str(a.GetVariability()).split(".")[-1]}
            if a.GetConnections():
                ae["connect"] = [str(c) for c in a.GetConnections()]
            interp = a.GetMetadata("interpolation")
            if interp:
                ae["interpolation"] = interp
            es = a.GetMetadata("elementSize")
            if es:
                ae["elementSize"] = es
            ts = a.GetTimeSamples()
            if ts:
                ae["samples"] = {repr(float(t)): jval(a.Get(t)) for t in ts}
            else:
                ae["value"] = jval(a.Get())
            e["attrs"][a.GetName()] = ae
        for r in p.GetRelationships():
            if r.GetTargets():
                e["rels"][r.GetName()] = [str(t) for t in r.GetTargets()]
        if p.IsA(UsdGeom.Xformable):
            xf = UsdGeom.Xformable(p)
            cache = {t: UsdGeom.XformCache(t) for t in times}
            e["local"] = {repr(float(t)): jval(xf.GetLocalTransformation(t)) for t in times}
            e["world"] = {repr(float(t)): jval(cache[t].GetLocalToWorldTransform(p)) for t in times}
            e["resetXformStack"] = xf.GetResetXformStack()
        if p.IsA(UsdGeom.Imageable):
            mat = UsdShade.MaterialBindingAPI(p).ComputeBoundMaterial()[0]
            if mat:
                e["material"] = str(mat.GetPath())
        prims.append(e)
    with open(out, "w") as f:
        json.dump({"blender": "%d.%d.%d" % V, "file": os.path.basename(path), "stage": meta, "prims": prims}, f,
                  indent=0)


# ---------------------------------------------------------------------------
# What Blender's importer makes of it
# ---------------------------------------------------------------------------

def principled_dump(m):
    e = {"name": m.name}
    if not m.use_nodes or not m.node_tree:
        e["diffuse"] = vec(m.diffuse_color)
        return e
    nt = m.node_tree
    b = next((n for n in nt.nodes if n.type == 'BSDF_PRINCIPLED'), None)
    if not b:
        return e
    vals, texs = {}, {}
    for inp in b.inputs:
        if not hasattr(inp, "default_value"):
            continue
        dv = inp.default_value
        vals[inp.name] = vec(dv) if hasattr(dv, "__len__") else r6(dv)
        if inp.is_linked:
            n = inp.links[0].from_node
            while n.type in ('SEPRGB', 'SEPARATE_COLOR', 'NORMAL_MAP') and n.inputs[0].is_linked:
                n = n.inputs[0].links[0].from_node
            if n.type == 'TEX_IMAGE' and n.image:
                texs[inp.name] = {"file": os.path.basename(n.image.filepath or n.image.name),
                                  "colorspace": n.image.colorspace_settings.name,
                                  "socket": inp.links[0].from_socket.name,
                                  "interpolation": n.interpolation, "extension": n.extension}
            else:
                texs[inp.name] = {"node": n.type}
    e["inputs"] = vals
    e["textures"] = texs
    e["blend_method"] = getattr(m, "blend_method", "")
    return e


def dump_blender(path, out):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    kw = op_kwargs(bpy.ops.wm.usd_import, filepath=path, import_textures_mode='IMPORT_NONE', set_frame_range=True)
    bpy.ops.wm.usd_import(**kw)
    sc = bpy.context.scene
    objs = list(sc.objects)
    res = {"blender": "%d.%d.%d" % V, "file": os.path.basename(path), "frame_start": sc.frame_start,
           "frame_end": sc.frame_end, "fps": r6(sc.render.fps / sc.render.fps_base), "objects": [], "materials": [],
           "frames": {}}
    for ob in objs:
        e = {"name": ob.name, "type": ob.type, "parent": ob.parent.name if ob.parent else "",
             "parent_type": ob.parent_type, "parent_bone": ob.parent_bone,
             "matrix_basis": mat_rows(ob.matrix_basis), "matrix_parent_inverse": mat_rows(ob.matrix_parent_inverse),
             "rotation_mode": ob.rotation_mode, "animated": bool(ob.animation_data and ob.animation_data.action)}
        if ob.type == 'MESH':
            me = ob.data
            e["mesh"] = {
                "co": [r6(c) for v in me.vertices for c in v.co],
                "face_sizes": [p.loop_total for p in me.polygons],
                "loops": [l.vertex_index for l in me.loops],
                "smooth": [bool(p.use_smooth) for p in me.polygons],
                "face_mat": [p.material_index for p in me.polygons],
                "slots": [s.material.name if s.material else "" for s in ob.material_slots],
                "uv": [r6(c) for d_ in me.uv_layers.active.data for c in d_.uv] if me.uv_layers.active else [],
                "vgroups": [g.name for g in ob.vertex_groups],
                "weights": [[[g.group, r6(g.weight)] for g in v.groups] for v in me.vertices],
                "modifiers": [[m.type, getattr(m, "object", None).name if getattr(m, "object", None) else ""]
                              for m in ob.modifiers],
            }
        elif ob.type == 'CAMERA':
            c = ob.data
            e["camera"] = {"type": c.type, "lens": r6(c.lens), "sensor_width": r6(c.sensor_width),
                           "sensor_height": r6(c.sensor_height), "sensor_fit": c.sensor_fit, "shift_x": r6(c.shift_x),
                           "shift_y": r6(c.shift_y), "clip_start": r6(c.clip_start), "clip_end": r6(c.clip_end)}
        elif ob.type == 'LIGHT':
            l = ob.data
            e["light"] = {"type": l.type, "energy": r6(l.energy), "color": vec(l.color),
                          "shadow_soft_size": r6(getattr(l, "shadow_soft_size", 0.0))}
            if l.type == 'SPOT':
                e["light"].update(spot_size=r6(l.spot_size), spot_blend=r6(l.spot_blend))
            if l.type == 'SUN':
                e["light"]["angle"] = r6(l.angle)
            if l.type == 'AREA':
                e["light"].update(shape=l.shape, size=r6(l.size), size_y=r6(l.size_y))
        elif ob.type == 'ARMATURE':
            e["bones"] = [{"name": b.name, "parent": b.parent.name if b.parent else "", "head": vec(b.head_local),
                           "tail": vec(b.tail_local), "matrix": mat_rows(b.matrix_local), "connected": b.use_connect,
                           "deform": b.use_deform} for b in ob.data.bones]
        res["objects"].append(e)
    for m in bpy.data.materials:
        res["materials"].append(principled_dump(m))
    dg = bpy.context.evaluated_depsgraph_get()
    for f in FRAMES:
        sc.frame_set(f)
        fe = {"world": {}, "bones": {}, "deformed": {}}
        for ob in objs:
            fe["world"][ob.name] = mat_rows(ob.matrix_world)
            if ob.type == 'ARMATURE':
                fe["bones"][ob.name] = {pb.name: mat_rows(pb.matrix) for pb in ob.pose.bones}
            if ob.type == 'MESH' and any(m.type in ('ARMATURE', 'MESH_SEQUENCE_CACHE') for m in ob.modifiers):
                ev = ob.evaluated_get(dg).to_mesh()
                fe["deformed"][ob.name] = [r6(c) for v in ev.vertices for c in v.co]
                ob.evaluated_get(dg).to_mesh_clear()
        res["frames"][str(f)] = fe
    with open(out, "w") as fp:
        json.dump(res, fp, indent=0)


# ---------------------------------------------------------------------------
# Verify a file written by Tlender
# ---------------------------------------------------------------------------

def find_obj(name, otype=None):
    """The object Blender's importer made for a name: "X.001" (an empty and its data object) may be "X" instead in
    versions that name the data object first."""
    base = name[:-4] if len(name) > 4 and name[-4] == "." and name[-3:].isdigit() else name
    cands = [name, base] + ["%s.%03d" % (base, k) for k in range(1, 4)]
    found = [o for o in (bpy.data.objects.get(c) for c in cands) if o is not None]
    if otype:
        for o in found:
            if o.type == otype:
                return o
    return found[0] if found else None


def verify(path, expected):
    from pxr import Usd, UsdGeom, Sdf
    with open(expected) as f:
        exp = json.load(f)
    errs = []
    stage = Usd.Stage.Open(path)
    if not stage:
        print("FAIL", path, "pxr could not open it")
        sys.exit(1)
    # The whole stage: every prim, attribute and relationship readable, flattens and saves again
    nprims = 0
    for p in stage.Traverse():
        nprims += 1
        if not p.IsValid():
            errs.append("prim invalid: %s" % p.GetPath())
        for a in p.GetAttributes():
            try:
                a.Get()
                for t in a.GetTimeSamples()[:3]:
                    a.Get(t)
            except Exception as ex:
                errs.append("attr %s: %s" % (a.GetPath(), ex))
    flat = stage.Flatten()
    tmp = path + ".flat.usda"
    flat.Export(tmp)
    os.remove(tmp)
    meta = exp.get("stage", {})
    if meta:
        if UsdGeom.GetStageUpAxis(stage) != meta.get("upAxis", "Z"):
            errs.append("upAxis %s" % UsdGeom.GetStageUpAxis(stage))
        for k in ("startTimeCode", "endTimeCode"):
            got = getattr(stage, "Get" + k[0].upper() + k[1:])()
            if abs(got - meta[k]) > 1e-6:
                errs.append("%s %g != %g" % (k, got, meta[k]))
    # pxr: world matrices of the prims Tlender says it wrote, at its frames
    for pe in exp.get("prims", []):
        p = stage.GetPrimAtPath(pe["path"])
        if not p:
            errs.append("missing prim %s" % pe["path"])
            continue
        if pe.get("type") and str(p.GetTypeName()) != pe["type"]:
            errs.append("%s type %s != %s" % (pe["path"], p.GetTypeName(), pe["type"]))
        for t, m in pe.get("world", {}).items():
            got = jval(UsdGeom.XformCache(float(t)).GetLocalToWorldTransform(p))
            dmax = max(abs(a - b) for a, b in zip(got, m))
            if dmax > 1e-4:
                errs.append("%s world at %s off by %.3g" % (pe["path"], t, dmax))
        if "points" in pe:
            n = len(UsdGeom.Mesh(p).GetPointsAttr().Get() or [])
            if n != pe["points"]:
                errs.append("%s points %d != %d" % (pe["path"], n, pe["points"]))
    # Blender's importer
    bpy.ops.wm.read_factory_settings(use_empty=True)
    kw = op_kwargs(bpy.ops.wm.usd_import, filepath=path, import_textures_mode='IMPORT_NONE', set_frame_range=True)
    bpy.ops.wm.usd_import(**kw)
    sc = bpy.context.scene
    dg = bpy.context.evaluated_depsgraph_get()
    for oe in exp.get("objects", []):
        ob = find_obj(oe["name"], oe.get("type"))
        if ob is None:
            errs.append("Blender: missing object %s" % oe["name"])
            continue
        if ob.type != oe["type"]:
            errs.append("Blender: %s is %s, expected %s" % (oe["name"], ob.type, oe["type"]))
        if "verts" in oe and ob.type == 'MESH':
            if len(ob.data.vertices) != oe["verts"] or len(ob.data.polygons) != oe["faces"]:
                errs.append("Blender: %s has %d/%d verts/faces, expected %d/%d" % (
                    oe["name"], len(ob.data.vertices), len(ob.data.polygons), oe["verts"], oe["faces"]))
            if "slots" in oe and len(ob.material_slots) != oe["slots"]:
                errs.append("Blender: %s has %d material slots, expected %d" % (oe["name"], len(ob.material_slots),
                                                                                 oe["slots"]))
        if "bones" in oe and ob.type == 'ARMATURE':
            names = sorted(b.name for b in ob.data.bones)
            if names != sorted(oe["bones"]):
                errs.append("Blender: %s bones %s" % (oe["name"], names[:6]))
        if "light" in oe and ob.type == 'LIGHT' and not (V < (4, 1, 0) and oe["light"] == "SUN"):  # 4.0: suns as points
            if ob.data.type != oe["light"]:
                errs.append("Blender: %s light %s != %s" % (oe["name"], ob.data.type, oe["light"]))
            if "energy" in oe and abs(ob.data.energy - oe["energy"]) > 1e-3 * max(1.0, oe["energy"]):
                errs.append("Blender: %s energy %g != %g" % (oe["name"], ob.data.energy, oe["energy"]))
        if "lens" in oe and ob.type == 'CAMERA' and abs(ob.data.lens - oe["lens"]) > 1e-3:
            errs.append("Blender: %s lens %g != %g" % (oe["name"], ob.data.lens, oe["lens"]))
    types = {oe["name"]: oe["type"] for oe in exp.get("objects", [])}
    for f, fe in exp.get("frames", {}).items():
        sc.frame_set(int(f))
        dg = bpy.context.evaluated_depsgraph_get()
        for name, m in fe.get("world", {}).items():
            ob = find_obj(name, types.get(name))
            if not ob:
                continue
            got = mat_rows(ob.matrix_world)
            # scale by the rows (Blender's import may keep scale and rotation apart): compare the 3x4 part
            dmax = max(abs(a - b) for a, b in zip(got[:12], m[:12]))
            if dmax > 2e-3:
                errs.append("Blender: %s world at frame %s off by %.3g" % (name, f, dmax))
        for name, co in fe.get("deformed", {}).items():
            ob = find_obj(name, types.get(name))
            if not ob or ob.type != 'MESH':
                continue
            ev = ob.evaluated_get(dg).to_mesh()
            got = [c for v in ev.vertices for c in (ob.matrix_world @ v.co)]
            ob.evaluated_get(dg).to_mesh_clear()
            if len(got) != len(co):
                errs.append("Blender: %s deformed has %d coords, expected %d" % (name, len(got), len(co)))
                continue
            dmax = max(abs(a - b) for a, b in zip(got, co)) if co else 0.0
            if dmax > 2e-3:
                errs.append("Blender: %s deformed at frame %s off by %.3g" % (name, f, dmax))
    if errs:
        print("FAIL", os.path.basename(path), "(%d prims)" % nprims)
        for e in errs[:40]:
            print("   ", e)
        sys.exit(1)
    print("OK", os.path.basename(path), "(%d prims, %d objects in Blender %d.%d)" % (nprims, len(bpy.data.objects),
                                                                                    V[0], V[1]))


# ---------------------------------------------------------------------------

def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    here = os.path.dirname(os.path.abspath(__file__))
    mode = argv[0] if argv else "gen"
    root = os.path.abspath(argv[1]) if len(argv) > 1 else os.path.join(here, "..", "tests", "data", "usd")
    if mode == "dump":
        dump_pxr(argv[1], argv[2])
    elif mode == "verify":
        verify(argv[1], argv[2])
    elif mode == "bench":  # bench <file>: Blender's import and export times of a file (best of 3)
        import time
        path = argv[1]
        best_i = best_e = 1e9
        for _ in range(3):
            bpy.ops.wm.read_factory_settings(use_empty=True)
            t0 = time.perf_counter()
            bpy.ops.wm.usd_import(**op_kwargs(bpy.ops.wm.usd_import, filepath=path, import_textures_mode='IMPORT_NONE'))
            t1 = time.perf_counter()
            out = path + ".blender" + os.path.splitext(path)[1]
            bpy.ops.wm.usd_export(**op_kwargs(bpy.ops.wm.usd_export, filepath=out, export_animation=False))
            t2 = time.perf_counter()
            os.remove(out)
            best_i, best_e = min(best_i, t1 - t0), min(best_e, t2 - t1)
        print("BENCH %s: import %.3f s, export %.3f s (Blender %d.%d)" % (os.path.basename(path), best_i, best_e, V[0], V[1]))
    elif mode == "gen":
        out = os.path.join(root, "v%d%02d" % (V[0], V[1]))
        os.makedirs(out, exist_ok=True)
        tex = os.path.join(root, "checker.png")
        if not os.path.exists(tex):
            shutil.copy(os.path.join(here, "..", "tests", "data", "blend", "textures", "checker.png"), tex)
        for ext in ("usda", "usdc", "usdz"):
            build_scene(tex)
            path = os.path.join(out, "scene." + ext)
            export(path)
            dump_pxr(path, path + ".pxr.json")
            dump_blender(path, path + ".blender.json")
            print("wrote", path)
    elif mode == "comp":
        d = os.path.join(root, "comp")
        from pxr import Sdf
        for name in sorted(os.listdir(d)):
            if not name.endswith(".usda") or name.startswith("_"):
                continue
            src = os.path.join(d, name)
            crate = src[:-1] + "c"
            Sdf.Layer.FindOrOpen(src).Export(crate)
            for p in (src, crate):
                dump_pxr(p, p + ".pxr.json")
                dump_blender(p, p + ".blender.json")
            print("dumped", name)


main()

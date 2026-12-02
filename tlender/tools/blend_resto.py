# The .blend "one to one" check (12/11/2026): what Blender sees in a file, dumped by RNA, against what it sees in the
# same file after Tlender imported and exported it. Covers custom properties of every kind, modifiers (every RNA
# setting), constraints, mesh data (UV maps, attributes, custom normals, loose edges) and object kinds.
#
#   blender -b --factory-startup --python tools/blend_resto.py -- --gen <out.blend>     (the test scene of this version)
#   blender -b --factory-startup <file.blend> --python tools/blend_resto.py -- --dump <out.json>
#   python tools/blend_resto.py --compare <a.json> <b.json> [--max N]                   (no Blender: prints the diffs)
#
# tools/blend_resto_all.ps1 runs the three for every installed Blender with `tlender_tests blend-resto-rt`.
import json
import math
import sys


def r6(x):
    return round(float(x), 6)


# ---------------------------------------------------------------------------
# Dump (inside Blender)
# ---------------------------------------------------------------------------

def prop_value(v, depth=0):
    import bpy
    import idprop
    if depth > 16:
        return "<deep>"
    if isinstance(v, idprop.types.IDPropertyGroup):
        return {"_group": {k: prop_value(v[k], depth + 1) for k in v.keys()}}
    if isinstance(v, idprop.types.IDPropertyArray):
        lst = v.to_list()
        return {"_array": [r6(x) if isinstance(x, float) else x for x in lst], "_tc": v.typecode}
    if isinstance(v, bpy.types.ID):
        return {"_id": type(v).__name__ + ":" + v.name}
    if isinstance(v, bytes):
        return {"_bytes": v.hex()}
    if isinstance(v, (list, tuple)):  # IDP_IDPARRAY of groups
        return {"_list": [prop_value(x, depth + 1) for x in v]}
    if v is None:
        return None
    if isinstance(v, bool):
        return v
    if isinstance(v, float):
        return {"_f": r6(v)}
    return v


def ui_of(owner, key):
    try:
        d = owner.id_properties_ui(key).as_dict()
    except Exception:
        return None
    out = {}
    for k, v in d.items():
        if isinstance(v, float):
            v = r6(v)
        elif isinstance(v, (list, tuple)):
            v = [r6(x) if isinstance(x, float) else x for x in v]
        out[k] = v
    return out


def props_of(owner):
    out = {}
    try:
        keys = list(owner.keys())
    except Exception:
        keys = []
    for k in keys:
        if k in ("_RNA_UI",):
            continue
        v = owner[k]
        if k == "cycles" and hasattr(v, "keys") and not len(v.keys()):
            continue  # an empty Cycles group: its defaults, the same as none
        out[k] = prop_value(v)
        ui = ui_of(owner, k)
        if ui:
            out[k + "@ui"] = ui
    sysget = getattr(owner, "bl_system_properties_get", None)
    if sysget:
        try:
            sp = sysget()
        except Exception:
            sp = None
        if sp:
            for k in sp.keys():
                if k == "cycles" and not len(sp[k].keys()):
                    continue
                out["sys:" + k] = prop_value(sp[k])
    return out


SKIP_RNA = {"rna_type", "name", "is_override_data_editable", "show_expanded", "is_active", "persistent_uid",
            "show_in_editmode", "show_on_cage", "use_apply_on_spline", "is_pin", "execution_time", "use_pin_to_last"}


def rna_values(st):
    """Every plain setting of a struct (modifier, constraint) as RNA shows it."""
    import bpy
    out = {}
    for p in st.bl_rna.properties:
        k = p.identifier
        if k in SKIP_RNA or p.is_readonly and p.type != 'POINTER':
            continue
        try:
            v = getattr(st, k)
        except Exception:
            continue
        if p.type == 'POINTER':
            if isinstance(v, bpy.types.ID):
                out[k] = "ID:" + v.name
            elif v is None:
                out[k] = None
            continue
        if p.type == 'COLLECTION':
            continue
        if p.type in ('INT', 'FLOAT', 'BOOLEAN') and getattr(p, "is_array", False) and p.array_length > 0:
            try:
                v = [r6(x) if isinstance(x, float) else x for x in (list(v) if p.array_dimensions[1] == 0 else [y for row in v for y in row])]
            except Exception:
                v = [r6(x) if isinstance(x, float) else x for x in v]
        elif p.type == 'FLOAT':
            v = r6(v)
        elif p.type == 'ENUM' and p.is_enum_flag:
            v = sorted(v)
        out[k] = v
    return out


def mesh_info(me):
    d = {"verts": len(me.vertices), "edges": len(me.edges), "faces": len(me.polygons), "loops": len(me.loops)}
    d["uv_layers"] = [u.name for u in me.uv_layers]
    d["uv_active_render"] = next((u.name for u in me.uv_layers if u.active_render), None)
    attrs = {}
    for a in me.attributes:
        if a.name.startswith(".") or a.name in ("position",):
            continue
        if a.name in ("sharp_face", "sharp_edge", "material_index") and not any(x.value for x in a.data):
            continue  # all off / zero: the same as none
        attrs[a.name] = a.domain + ":" + a.data_type
    d["attributes"] = attrs
    sums = {}
    for a in me.attributes:
        if a.name.startswith(".") or a.name in ("position",) or a.name in me.uv_layers:
            continue
        if a.name in ("sharp_face", "sharp_edge", "material_index") and not any(x.value for x in a.data):
            continue
        try:
            if a.data_type in ('FLOAT', 'INT', 'BOOLEAN', 'INT8'):
                sums[a.name] = r6(sum(float(x.value) for x in a.data))
            elif a.data_type in ('FLOAT_VECTOR', 'FLOAT2'):
                sums[a.name] = [r6(sum(x.vector[i] for x in a.data)) for i in range(len(a.data[0].vector))] if len(a.data) else []
            elif a.data_type in ('FLOAT_COLOR', 'BYTE_COLOR'):
                sums[a.name] = [r6(sum(x.color[i] for x in a.data)) for i in range(4)]
        except Exception:
            pass
    d["attribute_sums"] = sums
    d["color_attributes"] = [c.name for c in me.color_attributes]
    d["custom_normals"] = bool(getattr(me, "has_custom_normals", False))
    face_edges = set()
    for p in me.polygons:
        for k in p.edge_keys:
            face_edges.add(k)
    d["loose_edges"] = sum(1 for e in me.edges if e.key not in face_edges)
    d["props"] = props_of(me)
    # Corner normals (custom or not): a checksum of their directions, rounded
    try:
        if hasattr(me, "corner_normals"):
            ns = [tuple(round(x, 3) for x in n.vector) for n in me.corner_normals]
        else:
            me.calc_normals_split()
            ns = [tuple(round(x, 3) for x in l.normal) for l in me.loops]
        d["corner_normal_sum"] = [round(sum(n[i] for n in ns), 2) for i in range(3)]
        if len(ns) <= 64:
            d["corner_normals"] = [[round(x, 3) for x in n] for n in ns]
    except Exception:
        pass
    # UV maps beyond the first: a checksum
    sums = {}
    for u in me.uv_layers:
        sums[u.name] = [r6(sum(x.uv[0] for x in u.data)), r6(sum(x.uv[1] for x in u.data))]
    d["uv_sums"] = sums
    return d


def dump(path):
    import bpy
    out = {"version": bpy.app.version_string, "objects": {}, "materials": {}, "scenes": {}}
    for ob in bpy.data.objects:
        o = {"type": ob.type, "parent": ob.parent.name if ob.parent else None, "parent_type": ob.parent_type,
             "parent_bone": ob.parent_bone if ob.parent_type == 'BONE' else "",
             "instance_type": ob.instance_type,
             "instance_collection": ob.instance_collection.name if ob.instance_collection else None,
             "props": props_of(ob), "modifiers": [], "constraints": []}
        if ob.parent_type in ('VERTEX', 'VERTEX_3'):
            o["parent_vertices"] = list(ob.parent_vertices)
        for m in ob.modifiers:
            mv = rna_values(m)
            mv["type"] = m.type
            mv["name"] = m.name
            if m.type == 'HOOK':
                mv["vertex_indices"] = list(m.vertex_indices)
                mv["matrix_inverse"] = [r6(x) for row in m.matrix_inverse for x in row]
            o["modifiers"].append(mv)
        for c in ob.constraints:
            cv = rna_values(c)
            cv["type"] = c.type
            o["constraints"].append(cv)
        if ob.type == 'MESH':
            o["mesh"] = mesh_info(ob.data)
            if len(ob.modifiers):
                dg = bpy.context.evaluated_depsgraph_get()
                em = ob.evaluated_get(dg).to_mesh()
                o["eval"] = {"verts": len(em.vertices), "faces": len(em.polygons), "edges": len(em.edges)}
                ob.evaluated_get(dg).to_mesh_clear()
        if ob.type in ('CURVE', 'FONT', 'SURFACE'):
            cu = ob.data
            o["curve"] = {"splines": len(cu.splines), "dimensions": cu.dimensions, "bevel_depth": r6(cu.bevel_depth),
                          "extrude": r6(cu.extrude), "use_path": cu.use_path}
            if ob.type == 'FONT':
                o["curve"]["body"] = cu.body
        if ob.type == 'ARMATURE' and ob.pose:
            pb = {}
            for b in ob.pose.bones:
                e = {"props": props_of(b)}
                if len(ob.pose.bones) <= 40:  # the evaluated pose (armature space), for small rigs
                    e["pose_matrix"] = [r6(x) for row in b.matrix for x in row]
                if b.custom_shape:
                    e["shape"] = b.custom_shape.name
                cons = []
                for c in b.constraints:
                    cv = rna_values(c)
                    cv["type"] = c.type
                    cons.append(cv)
                if cons:
                    e["constraints"] = cons
                pb[b.name] = e
            o["pose_bones"] = pb
            o["bone_props"] = {b.name: props_of(b) for b in ob.data.bones if props_of(b)}
        if ob.data is not None and ob.type != 'MESH':
            dp = props_of(ob.data)
            if dp:
                o["data_props"] = dp
        out["objects"][ob.name] = o
    for ma in bpy.data.materials:
        out["materials"][ma.name] = {"props": props_of(ma)}
    for sc in bpy.data.scenes:
        out["scenes"][sc.name] = {"props": props_of(sc)}
    out["texts"] = {t.name: {"body": t.as_string(), "module": t.use_module} for t in bpy.data.texts}
    with open(path, "w", encoding="utf-8") as f:
        json.dump(out, f, indent=1, sort_keys=True, ensure_ascii=False)
    print("BLEND_RESTO_DUMP", path, len(out["objects"]), "objects")


# ---------------------------------------------------------------------------
# The test scene
# ---------------------------------------------------------------------------

def gen(path):
    import bpy
    import bmesh
    V = bpy.app.version
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    col = sc.collection

    def mesh_cube(name, size=1.0):
        me = bpy.data.meshes.new(name)
        bm = bmesh.new()
        bmesh.ops.create_cube(bm, size=size)
        bm.to_mesh(me)
        bm.free()
        ob = bpy.data.objects.new(name, me)
        col.objects.link(ob)
        return ob

    target = mesh_cube("Target")
    target.location = (3, 0, 0)

    # Custom properties of every kind
    ob = mesh_cube("Props")
    ob["texto"] = "ação: \"aspas\" e \\barra"
    ob["vazio"] = ""
    ob["bytes"] = b"\x00\x01\xfe"
    ob["ints"] = [1, -2, 3]
    ob["floats"] = [0.5, 1.25, -3.0]
    ob["bools"] = [True, False, True]
    ob["grande"] = 2 ** 30 + 7
    ob["duplo"] = 0.1
    ob["inteiro"] = 5
    ob["grupo"] = {"x": 1, "y": {"z": "fundo", "w": [1.0, 2.0]}, "b": True}
    ob["lista"] = [{"a": 1}, {"a": 2, "s": "dois"}, {}]
    ob["alvo"] = target
    ob["_oculta"] = 3
    ui = ob.id_properties_ui("floats")
    ui.update(min=-5.0, max=5.0, soft_min=-1.0, soft_max=2.0, description="Três números")
    ob.id_properties_ui("texto").update(description="Um texto")
    ob.id_properties_ui("inteiro").update(min=0, max=10, description="Um inteiro")
    # Properties of other owners: the mesh data, a material, the armature's Bone (below)
    ob.data["dado_da_malha"] = {"x": 2, "nome": "malha"}
    mat = bpy.data.materials.new("MatProps")
    mat["acabamento"] = "fosco"
    mat["fator"] = 0.75
    ob.data.materials.append(mat)
    # An add-on's registered properties (Blender 5's system properties; 4.x keeps them with the others)
    bpy.types.Object.tl_addon = bpy.props.StringProperty()
    bpy.types.Scene.tl_addon_n = bpy.props.IntProperty()
    ob.tl_addon = "do add-on"
    sc.tl_addon_n = 7
    sc["cena_texto"] = "da cena"
    sc.render.engine = 'CYCLES'
    sc.cycles.samples = 100
    sc.cycles.max_bounces = 6
    sc.cycles.pixel_filter_type = 'GAUSSIAN'
    sc["cena_grupo"] = {"a": 1, "b": [0.5, 0.25]}

    # An armature with bone properties (Rigify-like)
    arm = bpy.data.armatures.new("RigData")
    rig = bpy.data.objects.new("Rig", arm)
    col.objects.link(rig)
    bpy.context.view_layer.objects.active = rig
    bpy.ops.object.mode_set(mode='EDIT')
    b = arm.edit_bones.new("Bone")
    b.head = (0, 0, 0)
    b.tail = (0, 0, 1)
    b2 = arm.edit_bones.new("Bone.001")
    b2.head = (0, 0, 1)
    b2.tail = (0, 0, 2)
    b2.parent = b
    bpy.ops.object.mode_set(mode='POSE')
    pb = rig.pose.bones["Bone"]
    pb["rigify_type"] = "limbs.super_limb"
    pb["rigify_parameters"] = {"make_control": True, "fk_coll_refs": [{"name": "FK", "uid": 1234567891}],
                               "segments": 2, "rotation_axis": "automatic"}
    pb["ik_fk"] = 1.0
    pb["cor"] = [1.0, 0.5, 0.25]
    rig.pose.bones["Bone.001"]["peso"] = 0.25
    pb.id_properties_ui("ik_fk").update(min=0.0, max=1.0, step=0.1, precision=2, description="IK/FK")
    pb["modo"] = 1
    try:  # enum items of an int property (4.1+)
        pb.id_properties_ui("modo").update(items=[("A", "Primeiro", "o primeiro", 0), ("B", "Segundo", "", 1)])
    except Exception:
        pb.id_properties_ui("modo").update(min=0, max=1)
    # constraints: Copy Scale with use_add and no offset, the active one
    cs = rig.pose.bones["Bone.001"].constraints.new('COPY_SCALE')
    cs.target = rig
    cs.subtarget = "Bone"
    cs.use_add = True
    lr = rig.pose.bones["Bone.001"].constraints.new('LIMIT_ROTATION')
    lr.use_limit_x = True
    rig.pose.bones["Bone.001"].constraints.active = cs
    # Custom space: a bone moved in the space of another (rotated and scaled) bone
    bpy.ops.object.mode_set(mode='EDIT')
    for nm, h in (("Space", (1, 0, 0)), ("Moved", (2, 0, 0)), ("Goal", (2, 1, 0))):
        eb = arm.edit_bones.new(nm)
        eb.head = h
        eb.tail = (h[0], h[1], h[2] + 1)
    bpy.ops.object.mode_set(mode='POSE')
    sp = rig.pose.bones["Space"]
    sp.rotation_mode = 'XYZ'
    sp.rotation_euler = (0.3, -0.2, 0.5)
    sp.scale = (1.5, 0.8, 1.2)
    sp.rotation_mode = 'QUATERNION'
    mv = rig.pose.bones["Moved"]
    cl = mv.constraints.new('COPY_LOCATION')
    cl.target = rig
    cl.subtarget = "Goal"
    cl.use_x = True
    cl.use_y = False
    cl.use_z = True
    cl.owner_space = 'CUSTOM'
    cl.target_space = 'CUSTOM'
    cl.space_object = rig
    cl.space_subtarget = "Space"
    ld = rig.pose.bones["Goal"].constraints.new('LIMIT_DISTANCE')
    ld.target = rig
    ld.subtarget = "Space"
    ld.distance = 0.7
    ld.owner_space = 'CUSTOM'
    ld.target_space = 'CUSTOM'
    ld.space_object = rig
    ld.space_subtarget = "Space"
    bpy.ops.object.mode_set(mode='OBJECT')
    bpy.ops.object.mode_set(mode='OBJECT')
    rig["rig_id"] = "abc123"
    arm.bones["Bone"]["do_osso"] = 3
    arm["da_armature"] = "dados"
    # a Text datablock the rig points at (Rigify's rig_ui.py), with an empty-description property
    tx = bpy.data.texts.new("rig_ui.py")
    tx.write(chr(10).join(["", "", "import bpy", "# ação", "", "print('rig')"]))  # empty lines first, as Geo-Scatter's
    tx.use_fake_user = True
    rig["rig_ui"] = tx
    rig["vazia"] = 1.5
    rig.id_properties_ui("vazia").update(description="")

    # Edge Split: a smooth cube with one marked sharp edge, and one by angle only
    es = mesh_cube("Split")
    es.location = (0, 3, 0)
    for p in es.data.polygons:
        p.use_smooth = True
    try:
        es.data.edges[0].use_edge_sharp = True
    except Exception:
        pass
    m = es.modifiers.new("EdgeSplit", 'EDGE_SPLIT')
    m.split_angle = math.radians(40.0)
    try:  # edge creases and bevel weights (attributes in 4.0+)
        cr = es.data.attributes.new("crease_edge", 'FLOAT', 'EDGE')
        bwa = es.data.attributes.new("bevel_weight_edge", 'FLOAT', 'EDGE')
        for i in range(len(es.data.edges)):
            cr.data[i].value = 0.5 if i % 2 else 0.0
            bwa.data[i].value = 0.25 if i % 3 == 0 else 0.0
    except Exception:
        pass
    es.data.polygons[2].material_index = 3  # past its slots (none): Blender keeps it
    es2 = mesh_cube("SplitAngle")
    es2.location = (0, 6, 0)
    m = es2.modifiers.new("EdgeSplit", 'EDGE_SPLIT')
    m.use_edge_sharp = False
    m.split_angle = math.radians(10.0)

    # Mesh data: custom normals, more UV maps, color and generic attributes, loose edges
    nm = mesh_cube("Normals")
    nm.location = (6, 0, 0)
    me = nm.data
    for p in me.polygons:
        p.use_smooth = True
    if V < (4, 1, 0):
        me.use_auto_smooth = True
    ns = []
    for l in me.loops:
        v = me.vertices[l.vertex_index].co
        ns.append((v.x * 0.3 + 0.1, v.y * 0.2, v.z + 0.5))
    me.normals_split_custom_set(ns)
    uv2 = me.uv_layers.new(name="UVSegundo")
    for i, d in enumerate(uv2.data):
        d.uv = (0.1 * i, 1.0 - 0.05 * i)
    me.uv_layers.new(name="UVTerceiro")
    ca = me.color_attributes.new("Cor", 'BYTE_COLOR', 'CORNER')
    for i, d in enumerate(ca.data):
        d.color = (i / 24.0, 0.5, 1.0 - i / 24.0, 1.0)
    cp = me.color_attributes.new("CorPonto", 'FLOAT_COLOR', 'POINT')
    for i, d in enumerate(cp.data):
        d.color = (0.25, i / 8.0, 0.75, 0.5)
    fa = me.attributes.new("peso", 'FLOAT', 'POINT')
    for i, d in enumerate(fa.data):
        d.value = i * 0.125
    ia = me.attributes.new("grupo_face", 'INT', 'FACE')
    for i, d in enumerate(ia.data):
        d.value = i * 3 - 2
    va = me.attributes.new("dir", 'FLOAT_VECTOR', 'CORNER')
    for i, d in enumerate(va.data):
        d.vector = (i, -i, 0.5)
    ba = me.attributes.new("marca", 'BOOLEAN', 'EDGE')
    for i, d in enumerate(ba.data):
        d.value = i % 3 == 0
    fe = me.attributes.new("vinco", 'FLOAT', 'EDGE')
    for i, d in enumerate(fe.data):
        d.value = 0.1 * i
    f2 = me.attributes.new("uv_de_ponto", 'FLOAT2', 'POINT')
    for i, d in enumerate(f2.data):
        d.vector = (i, 2 * i)
    # Array fitted to a curve (a scaled Bézier curve)
    cu = bpy.data.curves.new("CurvaArray", 'CURVE')
    cu.dimensions = '3D'
    sp_ = cu.splines.new('BEZIER')
    sp_.bezier_points.add(1)
    sp_.bezier_points[0].co = (0, 0, 0)
    sp_.bezier_points[0].handle_left = (-1, 0, 0)
    sp_.bezier_points[0].handle_right = (1, 0.5, 0)
    sp_.bezier_points[1].co = (3.3, 1, 0)
    sp_.bezier_points[1].handle_left = (2.3, 1.5, 0)
    sp_.bezier_points[1].handle_right = (4.3, 0.5, 0)
    co_ = bpy.data.objects.new("CurvaArray", cu)
    col.objects.link(co_)
    # (no scale: Blender reads the curve's matrix before or after evaluating it depending on the order, 8 or 10 copies)
    co_.location = (0, -4, 0)
    ar = mesh_cube("ArrayCurva", size=0.5)
    ar.location = (0, -6, 0)
    am = ar.modifiers.new("Array", 'ARRAY')
    am.fit_type = 'FIT_CURVE'
    am.curve = co_
    # loose edges: a wire mesh with a face and two edges off it
    wm = bpy.data.meshes.new("Fios")
    wm.from_pydata([(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0), (2, 0, 0), (3, 0, 1)], [(1, 4), (4, 5)], [(0, 1, 2, 3)])
    wo = bpy.data.objects.new("Fios", wm)
    col.objects.link(wo)
    wo.location = (9, 0, 0)

    bpy.ops.wm.save_as_mainfile(filepath=path)
    print("BLEND_RESTO_GEN", path)


# ---------------------------------------------------------------------------
# Compare (plain Python)
# ---------------------------------------------------------------------------

def compare(a, b, path="", out=None, tol=1e-5):
    if out is None:
        out = []
    if isinstance(a, dict) and isinstance(b, dict):
        for k in sorted(set(a) | set(b)):
            if k not in a:
                out.append("+ %s/%s = %s" % (path, k, json.dumps(b[k], ensure_ascii=False)[:160]))
            elif k not in b:
                out.append("- %s/%s = %s" % (path, k, json.dumps(a[k], ensure_ascii=False)[:160]))
            else:
                compare(a[k], b[k], path + "/" + str(k), out, tol)
    elif isinstance(a, list) and isinstance(b, list):
        if len(a) != len(b):
            out.append("~ %s: %d itens -> %d" % (path, len(a), len(b)))
        for i in range(min(len(a), len(b))):
            compare(a[i], b[i], "%s[%d]" % (path, i), out, tol)
    elif isinstance(a, (int, float)) and isinstance(b, (int, float)) and not isinstance(a, bool) and not isinstance(b, bool):
        if abs(a - b) > tol * max(1.0, abs(a), abs(b)):
            out.append("~ %s: %r -> %r" % (path, a, b))
    elif a != b:
        out.append("~ %s: %s -> %s" % (path, json.dumps(a, ensure_ascii=False)[:120], json.dumps(b, ensure_ascii=False)[:120]))
    return out


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
    if argv and argv[0] == "--gen":
        gen(argv[1])
    elif argv and argv[0] == "--dump":
        dump(argv[1])
    elif argv and argv[0] == "--compare":
        a = json.load(open(argv[1], encoding="utf-8"))
        b = json.load(open(argv[2], encoding="utf-8"))
        mx = int(argv[argv.index("--max") + 1]) if "--max" in argv else 60
        diffs = compare(a.get("objects", {}), b.get("objects", {}), "objects")
        diffs += compare(a.get("materials", {}), b.get("materials", {}), "materials")
        diffs += compare(a.get("scenes", {}), b.get("scenes", {}), "scenes")
        diffs += compare(a.get("texts", {}), b.get("texts", {}), "texts")
        for d in diffs[:mx]:
            print(d)
        print("BLEND_RESTO_COMPARE %s %d diferença(s)" % ("OK" if not diffs else "FAIL", len(diffs)))
        return 0 if not diffs else 1


if __name__ == "__main__":
    r = main()
    if "bpy" not in sys.modules:
        sys.exit(r or 0)

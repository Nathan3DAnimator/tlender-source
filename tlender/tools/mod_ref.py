# Reference results of Blender's modifiers for tests/test_modifiers.c.
#   blender -b --factory-startup --python tools/mod_ref.py -- tests/mod_ref.inc
# Each case: the input mesh (vertices, faces, edge creases / bevel weights), the operand mesh or reference object
# frame (in the object's space; the object stays at the origin), the modifier settings by their RNA names, and what
# Blender's evaluated mesh has: vertex / edge / face counts, volume, area, bounds and the vertex positions.
import sys, math
import bpy, bmesh
from mathutils import Matrix, Vector

out_path = sys.argv[sys.argv.index("--") + 1] if "--" in sys.argv else "mod_ref.inc"

def clear():
    for ob in list(bpy.data.objects):
        bpy.data.objects.remove(ob, do_unlink=True)

def mesh_from_bm(bm, name="M"):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    return me

def prim(kind, **kw):
    bm = bmesh.new()
    if kind == "cube":
        bmesh.ops.create_cube(bm, size=kw.get("size", 2.0))
    elif kind == "uvsphere":
        bmesh.ops.create_uvsphere(bm, u_segments=kw.get("u", 32), v_segments=kw.get("v", 16), radius=kw.get("r", 1.0))
    elif kind == "ico":
        bmesh.ops.create_icosphere(bm, subdivisions=kw.get("sub", 2), radius=1.0)
    elif kind == "cyl":
        bmesh.ops.create_cone(bm, cap_ends=True, cap_tris=False, segments=kw.get("seg", 32), radius1=1.0, radius2=1.0, depth=2.0)
    elif kind == "grid":
        bmesh.ops.create_grid(bm, x_segments=kw.get("x", 3), y_segments=kw.get("y", 3), size=kw.get("size", 1.0))
    elif kind == "circle":
        bmesh.ops.create_circle(bm, cap_ends=False, segments=kw.get("seg", 8), radius=kw.get("r", 0.3))
    elif kind == "monkey":
        bmesh.ops.create_monkey(bm)
    elif kind == "torus":
        # Blender's Add Torus: 48 x 12, radii 1 and 0.25
        maj, mnr, R, r = kw.get("maj", 48), kw.get("mnr", 12), 1.0, 0.25
        verts = []
        for i in range(maj):
            a = 2 * math.pi * i / maj
            for j in range(mnr):
                b = 2 * math.pi * j / mnr
                verts.append(bm.verts.new(((R + r * math.cos(b)) * math.cos(a), (R + r * math.cos(b)) * math.sin(a), r * math.sin(b))))
        for i in range(maj):
            for j in range(mnr):
                a = verts[i * mnr + j]; b2 = verts[((i + 1) % maj) * mnr + j]
                c = verts[((i + 1) % maj) * mnr + (j + 1) % mnr]; d = verts[i * mnr + (j + 1) % mnr]
                bm.faces.new((a, b2, c, d))
    if "transform" in kw:
        bmesh.ops.transform(bm, matrix=kw["transform"], verts=bm.verts)
    if kw.get("delete_neg_x"):
        bmesh.ops.delete(bm, geom=[v for v in bm.verts if v.co.x < -1e-5], context='VERTS')
    if kw.get("split_all"):
        bmesh.ops.split_edges(bm, edges=bm.edges[:])
    if kw.get("triangulate"):
        bmesh.ops.triangulate(bm, faces=bm.faces[:])
    return mesh_from_bm(bm)

def set_edge_attr(me, name, pairs_values):
    attr = me.attributes.get(name) or me.attributes.new(name, 'FLOAT', 'EDGE')
    lookup = {}
    for e in me.edges:
        lookup[tuple(sorted(e.vertices))] = e.index
    for (a, b), v in pairs_values:
        idx = lookup.get(tuple(sorted((a, b))))
        if idx is not None:
            attr.data[idx].value = v

def edge_attrs(me):
    res = []
    cr = me.attributes.get("crease_edge")
    bw = me.attributes.get("bevel_weight_edge")
    for e in me.edges:
        c = cr.data[e.index].value if cr else 0.0
        w = bw.data[e.index].value if bw else 0.0
        if c or w:
            res.append((e.vertices[0], e.vertices[1], c, w))
    return res

def measure(me):
    # Triangles from each face's centroid: independent of the first corner (non-planar quads)
    vol = 0.0
    area = 0.0
    co = [v.co for v in me.vertices]
    for p in me.polygons:
        vs = [co[i] for i in p.vertices]
        c = sum(vs, Vector((0, 0, 0))) / len(vs)
        nw = Vector((0, 0, 0))
        for i in range(len(vs)):
            nw += vs[i].cross(vs[(i + 1) % len(vs)])
        area += nw.length / 2.0
        for i in range(len(vs)):
            a, b = vs[i], vs[(i + 1) % len(vs)]
            vol += c.dot(a.cross(b)) / 6.0
    return vol, area

cases = []

def case(name, me, mods, operand=None, ref_matrix=None, smooth=False):
    clear()
    if smooth:
        for p in me.polygons:
            p.use_smooth = True
    ob = bpy.data.objects.new("Obj", me)
    bpy.context.scene.collection.objects.link(ob)
    inp = {
        "verts": [tuple(v.co) for v in me.vertices],
        "faces": [tuple(p.vertices) for p in me.polygons],
        "loose": [tuple(e.vertices) for e in me.edges if e.is_loose],
        "eattr": edge_attrs(me),
        "smooth": smooth,
    }
    op = None
    ref = None
    if operand is not None:
        opme, opmat = operand
        opob = bpy.data.objects.new("Operand", opme)
        opob.matrix_world = opmat
        bpy.context.scene.collection.objects.link(opob)
        op = {"verts": [tuple(opmat @ v.co) for v in opme.vertices], "faces": [tuple(p.vertices) for p in opme.polygons]}
        ref = opob
    elif ref_matrix is not None:
        ref = bpy.data.objects.new("Ref", None)
        ref.matrix_world = ref_matrix
        bpy.context.scene.collection.objects.link(ref)
    params = []
    for t, props in mods:
        m = ob.modifiers.new(t.lower(), t)
        plist = []
        for k, v in props.items():
            if k in ("object", "mirror_object", "offset_object"):
                setattr(m, k, ref)
                if k == "offset_object":
                    m.use_object_offset = True
                plist.append((k, "REF"))
                continue
            setattr(m, k, v)
            plist.append((k, v))
        if t == "BOOLEAN" and "object" not in props:
            m.object = ref
            plist.append(("object", "REF"))
        params.append((t, plist))
    dg = bpy.context.evaluated_depsgraph_get()
    ev = ob.evaluated_get(dg)
    em = ev.to_mesh()
    vol, area = measure(em)
    pos = [tuple(v.co) for v in em.vertices]
    res = {"v": len(em.vertices), "e": len(em.edges), "f": len(em.polygons), "l": len(em.loops), "vol": vol,
           "area": area, "pos": pos}
    ev.to_mesh_clear()
    cases.append((name, inp, op, None if ref is None or operand is not None else [list(r) for r in ref.matrix_world],
                  params, res))

I = Matrix.Identity(4)
T = Matrix.Translation
R = lambda deg, axis: Matrix.Rotation(math.radians(deg), 4, axis)
S = lambda s: Matrix.Diagonal((s[0], s[1], s[2], 1.0))

# --- Mirror
case("mirror_offset_cube_x", prim("cube", transform=T((1.5, 0, 0))), [("MIRROR", {})])
case("mirror_half_sphere_merge", prim("uvsphere", delete_neg_x=True), [("MIRROR", {})])
case("mirror_half_sphere_nomerge", prim("uvsphere", delete_neg_x=True), [("MIRROR", {"use_mirror_merge": False})])
case("mirror_bisect_sphere", prim("uvsphere", transform=T((0.3, 0, 0))), [("MIRROR", {"use_bisect_axis": (True, False, False)})])
case("mirror_bisect_flip", prim("uvsphere", transform=T((0.3, 0, 0))),
     [("MIRROR", {"use_bisect_axis": (True, False, False), "use_bisect_flip_axis": (True, False, False)})])
case("mirror_xyz_cube", prim("cube", transform=T((1.5, 1.2, 1.1))), [("MIRROR", {"use_axis": (True, True, True)})])
case("mirror_object", prim("cube", transform=T((1.5, 0, 0))), [("MIRROR", {"mirror_object": None})],
     ref_matrix=T((2.0, 0.5, 0)) @ R(30, 'Z'))
case("mirror_merge_dist", prim("grid", x=4, y=4, size=1.0, transform=T((1.0, 0, 0))),
     [("MIRROR", {"merge_threshold": 0.1})])
# --- Array
case("array_count3", prim("cube"), [("ARRAY", {"count": 3})])
case("array_constant", prim("cube"), [("ARRAY", {"count": 4, "use_relative_offset": False, "use_constant_offset": True,
                                                 "constant_offset_displace": (0.0, 0.0, 3.0)})])
case("array_merge", prim("cube"), [("ARRAY", {"count": 3, "use_merge_vertices": True})])
case("array_merge_grid", prim("grid", x=3, y=3), [("ARRAY", {"count": 4, "use_merge_vertices": True})])
case("array_fit_length", prim("cube"), [("ARRAY", {"fit_type": 'FIT_LENGTH', "fit_length": 10.0})])
case("array_object", prim("cube", transform=T((3, 0, 0))), [("ARRAY", {"count": 6, "use_relative_offset": False,
                                                                        "offset_object": None})],
     ref_matrix=R(60, 'Z'))
case("array_merge_first_last", prim("grid", x=4, y=2, transform=T((3, 0, 0)) @ S((0.5, 0.5, 1))),
     [("ARRAY", {"count": 6, "use_relative_offset": False, "offset_object": None, "use_merge_vertices": True,
                 "use_merge_vertices_cap": True})], ref_matrix=R(60, 'Z'))
# --- Solidify
case("solidify_grid", prim("grid", x=3, y=3), [("SOLIDIFY", {"thickness": 0.2})])
case("solidify_grid_offset0_even", prim("grid", x=4, y=4, transform=R(10, 'X')),
     [("SOLIDIFY", {"thickness": 0.3, "offset": 0.0, "use_even_offset": True})])
case("solidify_norim", prim("grid", x=3, y=3), [("SOLIDIFY", {"thickness": 0.2, "use_rim": False})])
case("solidify_cube", prim("cube"), [("SOLIDIFY", {"thickness": 0.1})])
case("solidify_sphere_flip", prim("uvsphere", u=12, v=6), [("SOLIDIFY", {"thickness": 0.1, "offset": 1.0, "use_flip_normals": True})])
# --- Screw
case("screw_circle", prim("circle", seg=8, r=0.3, transform=T((1.0, 0, 0)) @ R(90, 'X')), [("SCREW", {})])
case("screw_offset_iter", prim("circle", seg=8, r=0.3, transform=T((1.0, 0, 0)) @ R(90, 'X')),
     [("SCREW", {"screw_offset": 1.0, "iterations": 2, "steps": 12})])
case("screw_half", prim("circle", seg=6, r=0.3, transform=T((1.0, 0, 0)) @ R(90, 'X')),
     [("SCREW", {"angle": math.pi, "steps": 8})])
# --- Triangulate
case("tri_cube", prim("cube"), [("TRIANGULATE", {})])
case("tri_cyl", prim("cyl"), [("TRIANGULATE", {})])
case("tri_cyl_clip", prim("cyl"), [("TRIANGULATE", {"ngon_method": 'CLIP'})])
case("tri_beauty", prim("grid", x=4, y=4, transform=S((1, 3, 1))), [("TRIANGULATE", {"quad_method": 'BEAUTY'})])
case("tri_minverts", prim("cyl"), [("TRIANGULATE", {"min_vertices": 5})])
# --- Weld
case("weld_split_cube", prim("cube", split_all=True), [("WELD", {})])
case("weld_big", prim("grid", x=8, y=8), [("WELD", {"merge_threshold": 0.3})])
case("weld_connected", prim("grid", x=8, y=8), [("WELD", {"merge_threshold": 0.3, "mode": 'CONNECTED'})])
# --- Displace
case("displace_normal", prim("cube"), [("DISPLACE", {"strength": 0.5})])
case("displace_z", prim("uvsphere", u=8, v=4), [("DISPLACE", {"direction": 'Z', "mid_level": 0.0})])
# --- Subdivision Surface
case("subsurf_cube_1", prim("cube"), [("SUBSURF", {"levels": 1})])
case("subsurf_cube_2", prim("cube"), [("SUBSURF", {"levels": 2})])
case("subsurf_cube_3", prim("cube"), [("SUBSURF", {"levels": 3})])
case("subsurf_cube_nolimit", prim("cube"), [("SUBSURF", {"levels": 2, "use_limit_surface": False})])
me = prim("cube")
set_edge_attr(me, "crease_edge", [((0, 1), 1.0), ((1, 3), 1.0), ((4, 5), 0.5)])
case("subsurf_cube_crease", me, [("SUBSURF", {"levels": 2})])
case("subsurf_grid_2", prim("grid", x=3, y=3), [("SUBSURF", {"levels": 2})])
case("subsurf_grid_1", prim("grid", x=3, y=3), [("SUBSURF", {"levels": 1})])
case("subsurf_grid_3", prim("grid", x=3, y=3), [("SUBSURF", {"levels": 3})])
case("subsurf_grid_2_q5", prim("grid", x=3, y=3), [("SUBSURF", {"levels": 2, "quality": 5})])
case("subsurf_grid_corners", prim("grid", x=3, y=3), [("SUBSURF", {"levels": 2, "boundary_smooth": 'PRESERVE_CORNERS'})])
case("subsurf_cyl_2", prim("cyl", seg=8), [("SUBSURF", {"levels": 2})])
case("subsurf_monkey_1", prim("monkey"), [("SUBSURF", {"levels": 1})])
case("subsurf_ico_1", prim("ico", sub=1), [("SUBSURF", {"levels": 1})])
case("subsurf_torus_1", prim("torus", maj=12, mnr=6), [("SUBSURF", {"levels": 1})])
# --- Bevel
case("bevel_cube", prim("cube"), [("BEVEL", {})])
case("bevel_cube_w02_s2", prim("cube"), [("BEVEL", {"width": 0.2, "segments": 2})])
case("bevel_cube_s3", prim("cube"), [("BEVEL", {"width": 0.2, "segments": 3})])
case("bevel_cube_s4_p", prim("cube"), [("BEVEL", {"width": 0.3, "segments": 4, "profile": 0.8})])
case("bevel_cube_flat_profile", prim("cube"), [("BEVEL", {"width": 0.3, "segments": 3, "profile": 0.25})])
me = prim("cube")
set_edge_attr(me, "bevel_weight_edge", [((0, 1), 1.0)])
case("bevel_one_edge", me, [("BEVEL", {"limit_method": 'WEIGHT', "width": 0.3, "segments": 2})])
me = prim("cube")
set_edge_attr(me, "bevel_weight_edge", [((0, 1), 1.0), ((1, 3), 1.0)])
case("bevel_two_edges", me, [("BEVEL", {"limit_method": 'WEIGHT', "width": 0.3, "segments": 3})])
case("bevel_cyl", prim("cyl", seg=16), [("BEVEL", {"width": 0.1, "segments": 2})])
case("bevel_width_type", prim("cube"), [("BEVEL", {"offset_type": 'WIDTH', "width": 0.3})])
case("bevel_depth_type", prim("cube"), [("BEVEL", {"offset_type": 'DEPTH', "width": 0.2})])
case("bevel_percent", prim("cube"), [("BEVEL", {"offset_type": 'PERCENT', "width_pct": 10.0})])
case("bevel_clamp", prim("cube"), [("BEVEL", {"width": 1.5})])
case("bevel_none_limit_sphere", prim("uvsphere", u=8, v=4), [("BEVEL", {"limit_method": 'NONE', "width": 0.05})])
# --- Boolean (the operand in the object's space)
case("bool_diff_offset", prim("cube"), [("BOOLEAN", {})], operand=(prim("cube"), T((1.0, 1.0, 1.0))))
case("bool_union_offset", prim("cube"), [("BOOLEAN", {"operation": 'UNION'})], operand=(prim("cube"), T((1.0, 1.0, 1.0))))
case("bool_inter_offset", prim("cube"), [("BOOLEAN", {"operation": 'INTERSECT'})], operand=(prim("cube"), T((1.0, 1.0, 1.0))))
case("bool_diff_cyl", prim("cube"), [("BOOLEAN", {})], operand=(prim("cyl", seg=16), S((0.5, 0.5, 2.0))))
case("bool_diff_coplanar_top", prim("cube"), [("BOOLEAN", {})], operand=(prim("cube"), T((0.5, 0.5, 0.5)) @ S((0.5, 0.5, 0.5))))
case("bool_diff_coplanar_slab", prim("cube"), [("BOOLEAN", {})], operand=(prim("cube"), T((0, 0, 1.0)) @ S((2.0, 2.0, 0.5))))
case("bool_union_touching", prim("cube"), [("BOOLEAN", {"operation": 'UNION'})], operand=(prim("cube"), T((2.0, 0.0, 0.0))))
case("bool_union_shifted_face", prim("cube"), [("BOOLEAN", {"operation": 'UNION'})], operand=(prim("cube"), T((2.0, 1.0, 0.0))))
case("bool_diff_vertex_on_face", prim("cube"), [("BOOLEAN", {})],
     operand=(prim("cube", transform=S((0.5, 0.5, 0.5))), T((0, 0, 1.0)) @ R(45, 'X') @ R(35.26438968, 'Y')))
case("bool_diff_sphere", prim("cube"), [("BOOLEAN", {})], operand=(prim("uvsphere", u=16, v=8), T((1.0, 0.0, 0.0))))
case("bool_inter_sphere", prim("cube"), [("BOOLEAN", {"operation": 'INTERSECT'})], operand=(prim("uvsphere", u=16, v=8), T((0.5, 0.2, 0.1))))
case("bool_diff_through_hole", prim("cube"), [("BOOLEAN", {})], operand=(prim("cube"), S((0.4, 0.4, 3.0))))
case("bool_diff_fast", prim("cube"), [("BOOLEAN", {"solver": 'FLOAT'})], operand=(prim("cube"), T((1.0, 1.0, 1.0))))
# --- Stacks
case("stack_mirror_bevel_subsurf", prim("cube", transform=T((1.5, 0, 0))), [("MIRROR", {}), ("BEVEL", {"width": 0.1}),
                                                                           ("SUBSURF", {"levels": 1})])
case("stack_array_solidify", prim("grid", x=2, y=2), [("ARRAY", {"count": 3}), ("SOLIDIFY", {"thickness": 0.1})])

# --- Write the include
def fl(x):
    s = "%.9g" % x
    if "." not in s and "e" not in s and "n" not in s and "i" not in s:
        s += ".0"
    return s + "f"

def cval(v):
    if isinstance(v, bool):
        return "1" if v else "0"
    if isinstance(v, (int,)):
        return str(v)
    if isinstance(v, float):
        return "%.9g" % v
    if isinstance(v, (tuple, list)):
        return ",".join(cval(x) for x in v)
    return str(v)

with open(out_path, "w", encoding="utf-8") as f:
    f.write("// Generated by tools/mod_ref.py in Blender %s. Do not edit.\n" % bpy.app.version_string)
    for ci, (name, inp, op, refm, params, res) in enumerate(cases):
        f.write("static const float mr_in_v_%d[] = {%s};\n" % (ci, ",".join(fl(c) for v in inp["verts"] for c in v) or "0"))
        faces = inp["faces"]
        f.write("static const int mr_in_f_%d[] = {%s};\n" % (ci, ",".join(str(x) for p in faces for x in [len(p)] + list(p)) or "0"))
        f.write("static const int mr_in_loose_%d[] = {%s};\n" % (ci, ",".join(str(x) for e in inp["loose"] for x in e) or "0"))
        f.write("static const float mr_in_ea_%d[] = {%s};\n" % (ci, ",".join(fl(x) for e in inp["eattr"] for x in e) or "0"))
        if op:
            f.write("static const float mr_op_v_%d[] = {%s};\n" % (ci, ",".join(fl(c) for v in op["verts"] for c in v)))
            f.write("static const int mr_op_f_%d[] = {%s};\n" % (ci, ",".join(str(x) for p in op["faces"] for x in [len(p)] + list(p))))
        f.write("static const float mr_out_v_%d[] = {%s};\n" % (ci, ",".join(fl(c) for v in res["pos"] for c in v) or "0"))
        ps = []
        for t, plist in params:
            ps.append("%s:%s" % (t, ";".join("%s=%s" % (k, cval(v)) for k, v in plist)))
    f.write("\nstatic const ModRefCase MOD_REF[] = {\n")
    for ci, (name, inp, op, refm, params, res) in enumerate(cases):
        ps = "|".join("%s:%s" % (t, ";".join("%s=%s" % (k, cval(v)) for k, v in plist)) for t, plist in params)
        refs = "{" + ",".join(fl(refm[c][r]) for r in range(4) for c in range(4)) + "}" if refm else "{0}"
        f.write('    { "%s", %d, mr_in_v_%d, %d, mr_in_f_%d, %d, mr_in_loose_%d, %d, mr_in_ea_%d, %d, %s, %s, %d, %s, %s, %s, %d,\n'
                % (name, len(inp["verts"]), ci, len(inp["faces"]), ci, len(inp["loose"]), ci, len(inp["eattr"]), ci,
                   1 if inp["smooth"] else 0,
                   ("mr_op_v_%d" % ci) if op else "NULL", ("mr_op_f_%d" % ci) if op else "NULL",
                   len(op["faces"]) if op else 0, ("%d" % len(op["verts"])) if op else "0", "1" if refm else "0", refs,
                   0))
        f.write('      "%s", %d, %d, %d, %d, %.9g, %.9g, mr_out_v_%d },\n' % (ps, res["v"], res["e"], res["f"], res["l"],
                                                                        res["vol"], res["area"], ci))
    f.write("};\n")
print("wrote", len(cases), "cases to", out_path)

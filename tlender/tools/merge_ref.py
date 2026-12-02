# Reference merges of Blender for tlender_tests merge (tests/test_merge.c).
#
#   blender -b --factory-startup --python tools/merge_ref.py -- tests/merge_ref.inc
#
# Builds small meshes with a UV map (and seams that split it), vertex groups, two material slots, smooth/flat faces and
# sharp edges, runs Blender's Merge (mesh.merge: At Center, At Cursor, Collapse, At First, At Last, with and without UVs),
# Merge by Distance (mesh.remove_doubles, also with Unselected) and Join (object.join), and writes each input and the
# mesh Blender left: vertices in order, faces, the UV of every corner, the weights, the material and smooth flag of each
# face, the seam/sharp edges, the loose edges and the vertex selection.
import math
import sys

import bmesh
import bpy
from mathutils import Matrix, Vector

OUT = []


def emit(s):
    OUT.append(s)


def fl(v):
    return "%.6ff" % v


def clear_scene():
    bpy.ops.object.mode_set(mode="OBJECT") if bpy.context.object and bpy.context.object.mode != "OBJECT" else None
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o, do_unlink=True)
    for m in list(bpy.data.meshes):
        bpy.data.meshes.remove(m)
    for m in list(bpy.data.materials):
        bpy.data.materials.remove(m)


def material(name):
    m = bpy.data.materials.get(name)
    return m if m else bpy.data.materials.new(name)


def make_object(name, bm, groups=(), mats=(), loc=(0, 0, 0), rot=(0, 0, 0), scale=(1, 1, 1)):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    for g in groups:
        ob.vertex_groups.new(name=g)
    for m in mats:
        me.materials.append(material(m))
    ob.location = loc
    ob.rotation_euler = rot
    ob.scale = scale
    return ob


def dump_mesh(prefix, ob):
    me = ob.data
    nv = len(me.vertices)
    co = []
    for v in me.vertices:
        co += [v.co.x, v.co.y, v.co.z]
    fs, lp = [], []
    for p in me.polygons:
        fs.append(p.loop_total)
        for li in range(p.loop_start, p.loop_start + p.loop_total):
            lp.append(me.loops[li].vertex_index)
    uv = []
    if me.uv_layers.active:
        data = me.uv_layers.active.data
        for p in me.polygons:
            for li in range(p.loop_start, p.loop_start + p.loop_total):
                uv += [data[li].uv.x, data[li].uv.y]
    ng = len(ob.vertex_groups)
    w = [0.0] * (nv * ng)
    for v in me.vertices:
        for g in v.groups:
            w[v.index * ng + g.group] = g.weight
    mat = [p.material_index for p in me.polygons]
    sm = [1 if p.use_smooth else 0 for p in me.polygons]
    face_keys = set()
    for p in me.polygons:
        for k in p.edge_keys:
            face_keys.add(tuple(sorted(k)))
    ef, lo = [], []
    for e in me.edges:
        a, b = sorted((e.vertices[0], e.vertices[1]))
        if (a, b) not in face_keys:
            lo += [a, b]
            continue
        flag = (1 if e.use_seam else 0) | (2 if e.use_edge_sharp else 0)
        if flag:
            ef += [a, b, flag]
    sel = [1 if v.select else 0 for v in me.vertices]
    names = [g.name for g in ob.vertex_groups]
    slots = [(m.name if m else "") for m in me.materials]

    def arr(kind, name, vals, f):
        emit("static const %s %s_%s[] = {%s};" % (kind, prefix, name, ", ".join(f(x) for x in vals) if vals else "0"))

    arr("float", "co", co, fl)
    arr("int", "fs", fs, str)
    arr("int", "lp", lp, str)
    arr("float", "uv", uv, fl)
    arr("float", "w", w, fl)
    arr("int", "mat", mat, str)
    arr("unsigned char", "sm", sm, str)
    arr("int", "ef", ef, str)
    arr("int", "lo", lo, str)
    arr("unsigned char", "sel", sel, str)
    emit("static const char* const %s_gn[] = {%s};" % (prefix, ", ".join('"%s"' % n for n in names) if names else "0"))
    emit("static const char* const %s_sl[] = {%s};" % (prefix, ", ".join('"%s"' % n for n in slots) if slots else "0"))
    return "{ %d, %d, %d, %d, %d, %d, %d, %d, %s_co, %s_fs, %s_lp, %s_uv, %s_w, %s_mat, %s_sm, %s_ef, %s_lo, %s_sel, %s_gn, %s_sl }" % (
        nv, len(fs), len(lp), 1 if me.uv_layers.active else 0, ng, len(ef) // 3, len(lo) // 2, len(slots),
        *([prefix] * 12))


# --- Meshes -----------------------------------------------------------------------------------------------------------

def grid_mesh(n=4, size=1.0, seam_col=2, flat_rows=(0,), sharp_row=1):
    # (n + 1)^2 vertices; the UVs of the faces right of column seam_col are shifted (a seam along it, marked)
    bm = bmesh.new()
    uvl = bm.loops.layers.uv.new("UVMap")
    dl = bm.verts.layers.deform.verify()
    vs = []
    for j in range(n + 1):
        for i in range(n + 1):
            v = bm.verts.new(((i / n * 2 - 1) * size, (j / n * 2 - 1) * size, 0.05 * math.sin(i * 1.3 + j * 0.7)))
            vs.append(v)
    bm.verts.ensure_lookup_table()
    for v in bm.verts:
        i, j = v.index % (n + 1), v.index // (n + 1)
        v[dl][0] = round(i / n, 3)
        if (i + j) % 2 == 0:
            v[dl][1] = round(0.25 + 0.5 * j / n, 3)
    for j in range(n):
        for i in range(n):
            a = vs[j * (n + 1) + i]
            b = vs[j * (n + 1) + i + 1]
            c = vs[(j + 1) * (n + 1) + i + 1]
            d = vs[(j + 1) * (n + 1) + i]
            f = bm.faces.new((a, b, c, d))
            f.material_index = 1 if i >= n // 2 else 0
            f.smooth = j not in flat_rows
            shift = 0.1 if i >= seam_col else 0.0
            for l in f.loops:
                ii, jj = l.vert.index % (n + 1), l.vert.index // (n + 1)
                l[uvl].uv = (ii / n * 0.8 + shift, jj / n * 0.8)
    bm.edges.ensure_lookup_table()
    for e in bm.edges:
        (a, b) = e.verts
        ia, ja = a.index % (n + 1), a.index // (n + 1)
        ib, jb = b.index % (n + 1), b.index // (n + 1)
        if ia == ib == seam_col:
            e.seam = True
        if ja == jb == sharp_row:
            e.smooth = False
    return bm


def two_cubes():
    bm = bmesh.new()
    uvl = bm.loops.layers.uv.new("UVMap")
    bmesh.ops.create_cube(bm, size=2.0, calc_uvs=True)
    r = bmesh.ops.create_cube(bm, size=2.0, calc_uvs=True)
    bmesh.ops.translate(bm, vec=(2.0, 0.0, 0.0), verts=r["verts"])
    bmesh.ops.translate(bm, vec=(0.00003, 0.0, 0.0), verts=[v for v in r["verts"] if v.co.x < 1.5])
    for f in bm.faces:
        f.smooth = True
    bm.edges.ensure_lookup_table()
    bm.edges[0].seam = True
    bm.edges[3].smooth = False
    return bm


def chain_cloud():
    # vertices closer than the threshold along chains (the merge order decides who keeps whom), with faces
    bm = bmesh.new()
    bm.loops.layers.uv.new("UVMap")
    vs = []
    for j in range(6):
        for i in range(9):
            jit = 0.003 * math.sin(i * 2.1 + j * 1.7)
            vs.append(bm.verts.new((i * 0.01 + jit, j * 0.011 - jit * 0.5, 0.002 * math.cos(i + j))))
    for j in range(5):
        for i in range(8):
            bm.faces.new((vs[j * 9 + i], vs[j * 9 + i + 1], vs[(j + 1) * 9 + i + 1], vs[(j + 1) * 9 + i]))
    return bm


def near_grids():
    bm = bmesh.new()
    bm.loops.layers.uv.new("UVMap")
    a = bmesh.ops.create_grid(bm, x_segments=3, y_segments=3, size=1.0, calc_uvs=True)
    b = bmesh.ops.create_grid(bm, x_segments=3, y_segments=3, size=1.0, calc_uvs=True)
    bmesh.ops.translate(bm, vec=(2.0 - 0.0004, 0.0003, 0.0), verts=b["verts"])
    return bm, a["verts"], b["verts"]


def tri_strip():
    bm = bmesh.new()
    bm.loops.layers.uv.new("UVMap")
    v = [bm.verts.new(p) for p in ((0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0), (3, 0, 0), (4, 0, 0), (3.5, 1, 0))]
    bm.faces.new((v[0], v[1], v[2]))
    bm.faces.new((v[0], v[2], v[3]))
    bm.faces.new((v[4], v[5], v[6]))
    return bm


def quad_fan():
    # a pentagon fan around a centre vertex plus an outer quad ring corner: merging opposite corners of a face
    bm = bmesh.new()
    bm.loops.layers.uv.new("UVMap")
    bmesh.ops.create_grid(bm, x_segments=3, y_segments=2, size=1.0, calc_uvs=True)
    return bm


def cube():
    bm = bmesh.new()
    bm.loops.layers.uv.new("UVMap")
    bmesh.ops.create_cube(bm, size=2.0, calc_uvs=True)
    return bm


# --- Cases ------------------------------------------------------------------------------------------------------------

CASES = []


def run_edit_case(name, bm, select, op, groups=("G0", "G1"), mats=("A", "B"), history=(), cursor=(0, 0, 0),
                  select_mode="VERT"):
    clear_scene()
    ob = make_object(name, bm, groups=groups, mats=mats)
    bpy.context.view_layer.objects.active = ob
    ob.select_set(True)
    prefix = "mr%d" % len(CASES)
    bpy.context.scene.cursor.location = cursor
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.context.tool_settings.mesh_select_mode = (select_mode == "VERT", select_mode == "EDGE", select_mode == "FACE")
    em = bmesh.from_edit_mesh(ob.data)
    em.verts.ensure_lookup_table()
    for v in em.verts:
        v.select_set(False)
    em.select_flush(False)
    for i in select:
        em.verts[i].select_set(True)
    em.select_flush(True)
    em.select_history.clear()
    for i in history:
        em.select_history.add(em.verts[i])
    bmesh.update_edit_mesh(ob.data)
    bpy.ops.object.mode_set(mode="OBJECT")  # the input with its selection (the history stays in the mesh)
    inp = dump_mesh(prefix + "i", ob)
    bpy.ops.object.mode_set(mode="EDIT")
    em = bmesh.from_edit_mesh(ob.data)
    if [e.index for e in em.select_history] != list(history):
        raise RuntimeError("%s: selection history lost" % name)
    kind, args = op
    if kind == "merge":
        r = bpy.ops.mesh.merge(type=args["type"], uvs=args.get("uvs", False))
    else:
        r = bpy.ops.mesh.remove_doubles(threshold=args["threshold"], use_unselected=args.get("unselected", False))
    bpy.ops.object.mode_set(mode="OBJECT")
    out = dump_mesh(prefix + "o", ob)
    first = history[0] if history else -1
    last = history[-1] if history else -1
    op_id = {"CENTER": 0, "CURSOR": 1, "COLLAPSE": 2, "FIRST": 3, "LAST": 4}.get(args.get("type"), 5)
    CASES.append('{ "%s", %d, %d, %d, %d, %s, %d, { %s, %s, %s }, %s, %s }' % (
        name, op_id, 1 if args.get("uvs") else 0, first, last, fl(args.get("threshold", 0.0)),
        1 if args.get("unselected") else 0, fl(cursor[0]), fl(cursor[1]), fl(cursor[2]), inp, out))


def main():
    out_path = sys.argv[sys.argv.index("--") + 1]
    quad = [6, 7, 12, 11]  # the 4 corners of a face of the 4x4 grid (its vertex row is 5 long)
    run_edit_case("center", grid_mesh(), quad, ("merge", {"type": "CENTER"}))
    run_edit_case("center_uvs", grid_mesh(), quad, ("merge", {"type": "CENTER", "uvs": True}))
    run_edit_case("cursor", grid_mesh(), quad + [18], ("merge", {"type": "CURSOR"}), cursor=(0.3, -0.2, 0.1))
    run_edit_case("first_uvs", grid_mesh(), quad, ("merge", {"type": "FIRST", "uvs": True}), history=(12, 6, 7, 11))
    run_edit_case("first", grid_mesh(), quad, ("merge", {"type": "FIRST"}), history=(12, 6, 7, 11))
    run_edit_case("last", grid_mesh(), quad, ("merge", {"type": "LAST"}), history=(12, 6, 7, 11))
    run_edit_case("last_uvs", grid_mesh(), [12, 13, 17], ("merge", {"type": "LAST", "uvs": True}), history=(17, 12, 13))
    run_edit_case("collapse", grid_mesh(), [1, 2, 3, 15, 20, 24], ("merge", {"type": "COLLAPSE"}))
    run_edit_case("collapse_uvs", grid_mesh(), [1, 2, 3, 15, 20, 24], ("merge", {"type": "COLLAPSE", "uvs": True}))
    run_edit_case("collapse_seam", grid_mesh(), [7, 12, 17], ("merge", {"type": "COLLAPSE", "uvs": True}))
    run_edit_case("triangle", tri_strip(), [4, 5], ("merge", {"type": "CENTER"}))
    run_edit_case("diagonal", quad_fan(), [5, 10], ("merge", {"type": "CENTER"}))
    run_edit_case("diagonal_far", quad_fan(), [1, 6], ("merge", {"type": "CENTER"}))
    run_edit_case("cube_top", cube(), [1, 3, 5, 7], ("merge", {"type": "CENTER"}))
    run_edit_case("cube_all", cube(), list(range(8)), ("merge", {"type": "CENTER"}))
    run_edit_case("doubles_cubes", two_cubes(), list(range(16)), ("doubles", {"threshold": 0.0001}))
    run_edit_case("doubles_chain", chain_cloud(), list(range(54)), ("doubles", {"threshold": 0.0125}))
    run_edit_case("doubles_chain_part", chain_cloud(), [i for i in range(54) if i % 4 != 1], ("doubles", {"threshold": 0.0125}))
    bm, a, b = near_grids()
    run_edit_case("doubles_unselected", bm, [v.index for v in b], ("doubles", {"threshold": 0.001, "unselected": True}))
    bm, a, b = near_grids()
    run_edit_case("doubles_selected_only", bm, [v.index for v in b], ("doubles", {"threshold": 0.001}))
    run_edit_case("doubles_grid_big", grid_mesh(n=6), list(range(49)), ("doubles", {"threshold": 0.35}))

    # Join: the active cube first, then the others in the scene's order; materials and groups by name
    clear_scene()
    bm = bmesh.new()
    bm.loops.layers.uv.new("UVMap")
    bmesh.ops.create_cube(bm, size=1.0, calc_uvs=True)
    for f in bm.faces:
        f.material_index = 0
    act = make_object("Cube", bm, groups=("Arm",), mats=("Red",), loc=(1, 0, 0.5), rot=(0, 0, math.radians(30)))
    me = act.data
    bm2 = grid_mesh(n=2)
    pl = make_object("Plane", bm2, groups=("G1", "Arm"), mats=("Blue", "Red"), loc=(0, 2, 0), rot=(math.radians(10), 0, 0),
                     scale=(2, 2, 1))
    bm3 = bmesh.new()
    bmesh.ops.create_cone(bm3, cap_ends=True, segments=6, radius1=0.5, radius2=0.5, depth=1.0)
    for f in bm3.faces:
        f.smooth = True
    cy = make_object("Cyl", bm3, groups=("Extra",), mats=(), loc=(-2, 0, 0), scale=(-1, 1, 1))
    dl = bm3  # weights on the cylinder: half its vertices in Extra
    for i, v in enumerate(cy.data.vertices):
        if i % 2 == 0:
            cy.vertex_groups["Extra"].add([i], 0.5, "REPLACE")
    objs = []
    for o in (act, pl, cy):
        objs.append(o)
    inputs = []
    for k, o in enumerate(objs):
        p = "jn%d" % k
        inputs.append('{ %s, { %s, %s, %s }, { %s, %s, %s }, { %s, %s, %s } }' % (
            dump_mesh(p, o), fl(o.location.x), fl(o.location.y), fl(o.location.z), fl(o.rotation_euler.x),
            fl(o.rotation_euler.y), fl(o.rotation_euler.z), fl(o.scale.x), fl(o.scale.y), fl(o.scale.z)))
    for o in bpy.data.objects:
        o.select_set(True)
    bpy.context.view_layer.objects.active = act
    bpy.ops.object.join()
    jout = dump_mesh("jno", act)

    with open(out_path, "w", newline="\n") as f:
        f.write("// Generated by tools/merge_ref.py in Blender %s: do not edit.\n\n" % bpy.app.version_string)
        f.write("\n".join(OUT))
        f.write("\n\nstatic const MergeRefCase k_merge_ref[] = {\n    ")
        f.write(",\n    ".join(CASES))
        f.write("\n};\n\nstatic const MergeRefJoinInput k_join_ref_in[] = {\n    ")
        f.write(",\n    ".join(inputs))
        f.write("\n};\n\nstatic const MergeRefMesh k_join_ref_out = %s;\n" % jout)
    print("merge_ref: %d cases written to %s" % (len(CASES), out_path))


main()

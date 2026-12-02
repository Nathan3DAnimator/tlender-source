# Reference results of Blender's mesh editing operators for tlender_tests hs (tests/test_hs.c).
#
#   blender -b --factory-startup --python tools/hs_ref.py -- tests/hs_ref.inc
#
# Builds a few meshes (cube, subdivided cube, cylinder, grid, UV sphere, a beveled box, a pipe), selects vertices,
# runs bpy.ops.mesh.<operator> with the given parameters in Edit Mode and writes, per case, the input mesh, the
# selection and the result: vertex, edge and face counts, how many faces of each size, and every vertex position
# (the test matches them as point sets). Parameters are written as a float array in the order the test reads them.
import math
import sys

import bmesh
import bpy


def cube(size=2.0):
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=size)
    return bm


def cube_sub():
    bm = cube()
    bmesh.ops.subdivide_edges(bm, edges=bm.edges[:], cuts=1, use_grid_fill=True)
    return bm


def cylinder():
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, cap_tris=False, segments=12, radius1=1.0, radius2=1.0, depth=2.0)
    bmesh.ops.subdivide_edges(bm, edges=[e for e in bm.edges if abs(e.verts[0].co.z - e.verts[1].co.z) > 1.0],
                              cuts=1, use_grid_fill=False)
    return bm


def grid():
    bm = bmesh.new()
    bmesh.ops.create_grid(bm, x_segments=5, y_segments=4, size=1.0)
    return bm


def sphere():
    bm = bmesh.new()
    bmesh.ops.create_uvsphere(bm, u_segments=12, v_segments=6, radius=1.0)
    return bm


def lbox():
    # an L-shaped prism: concave edges and vertices with an unbeveled edge between beveled ones
    bm = bmesh.new()
    pts = [(0, 0), (2, 0), (2, 1), (1, 1), (1, 2), (0, 2)]
    bot = [bm.verts.new((x, y, 0)) for x, y in pts]
    top = [bm.verts.new((x, y, 1)) for x, y in pts]
    bm.faces.new(list(reversed(bot)))
    bm.faces.new(top)
    for i in range(6):
        j = (i + 1) % 6
        bm.faces.new((bot[i], bot[j], top[j], top[i]))
    return bm


def slab():
    # a box with a skewed side (non-orthogonal faces)
    bm = bmesh.new()
    pts = [(0, 0), (3, 0), (2.4, 1.6), (0, 1.0)]
    bot = [bm.verts.new((x, y, 0)) for x, y in pts]
    top = [bm.verts.new((x * 0.9, y * 0.9, 0.8)) for x, y in pts]
    bm.faces.new(list(reversed(bot)))
    bm.faces.new(top)
    for i in range(4):
        j = (i + 1) % 4
        bm.faces.new((bot[i], bot[j], top[j], top[i]))
    return bm




def grid_hole():
    bm = grid()
    rm = [f for f in bm.faces if abs(f.calc_center_median().x) < 0.41 and abs(f.calc_center_median().y) < 0.51]
    bmesh.ops.delete(bm, geom=rm, context="FACES")
    return bm


def cylinder_open():
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=False, segments=12, radius1=1.0, radius2=1.0, depth=2.0)
    top = sorted([v for v in bm.verts if v.co.z > 0.99], key=lambda v: (round(v.co.x, 4), round(v.co.y, 4)))
    top[-1].co.x *= 1.6  # a clearly sharpest corner (where Grid Fill starts)
    return bm


def tri_grid():
    bm = grid()
    bmesh.ops.triangulate(bm, faces=bm.faces[:], quad_method='BEAUTY')
    return bm


def two_planes():
    bm = bmesh.new()
    a = [bm.verts.new(c) for c in ((-1, -1, 0), (1, -1, 0), (1, 1, 0), (-1, 1, 0))]
    b = [bm.verts.new(c) for c in ((-1, -1, 1.5), (1, -1, 1.5), (1, 1, 1.5), (-1, 1, 1.5))]
    bm.faces.new(list(reversed(a)))
    bm.faces.new(b)
    return bm


def plane_off():
    bm = bmesh.new()
    v = [bm.verts.new(c) for c in ((1, -0.3, 0), (2, -0.3, 0), (2, 0.3, 0.5), (1, 0.3, 0.5))]
    bm.faces.new(v)
    return bm


def cube_flip():
    bm = cube()
    bm.faces.ensure_lookup_table()
    bmesh.ops.reverse_faces(bm, faces=[bm.faces[1], bm.faces[3]])
    return bm

MESHES = [("cube", cube), ("cube_sub", cube_sub), ("cylinder", cylinder), ("grid", grid), ("sphere", sphere),
          ("lbox", lbox), ("slab", slab), ("grid_hole", grid_hole),
          ("cylinder_open", cylinder_open), ("tri_grid", tri_grid), ("two_planes", two_planes), ("plane_off", plane_off),
          ("cube_flip", cube_flip)]
MESH_INDEX = {n: i for i, (n, _) in enumerate(MESHES)}


# --- selections (vertex indices of the input mesh) ---

def sel_all(me):
    return list(range(len(me.vertices)))


def sel_edge(i):
    return lambda me: list(me.edges[i].vertices)


def sel_edges(ids):
    return lambda me: sorted({v for i in ids for v in me.edges[i].vertices})


def sel_face(i):
    return lambda me: list(me.polygons[i].vertices)


def sel_faces(ids):
    return lambda me: sorted({v for i in ids for v in me.polygons[i].vertices})


def sel_verts(ids):
    return lambda me: list(ids)


def sel_where(pred):
    return lambda me: [v.index for v in me.vertices if pred(v.co)]


OFFSET_TYPES = {"OFFSET": 0, "WIDTH": 1, "DEPTH": 2, "PERCENT": 3, "ABSOLUTE": 4}


def bevel(offset, segments=1, profile=0.5, offset_type="OFFSET", affect="EDGES", clamp=False, loop_slide=True):
    kw = dict(offset_type=offset_type, segments=segments, profile=profile, affect=affect, clamp_overlap=clamp,
              loop_slide=loop_slide)
    if offset_type == "PERCENT":
        kw["offset_pct"] = offset
    else:
        kw["offset"] = offset
    params = [offset, OFFSET_TYPES[offset_type], segments, profile, 1 if affect == "VERTICES" else 0,
              1 if clamp else 0, 1 if loop_slide else 0]
    return ("bevel", kw, params)


def inset(thickness, depth=0.0, individual=False, boundary=True, even=True, relative=False, outset=False,
          edge_rail=False):
    kw = dict(thickness=thickness, depth=depth, use_individual=individual, use_boundary=boundary,
              use_even_offset=even, use_relative_offset=relative, use_outset=outset, use_edge_rail=edge_rail)
    params = [thickness, depth, 1 if individual else 0, 1 if boundary else 0, 1 if even else 0,
              1 if relative else 0, 1 if outset else 0, 1 if edge_rail else 0]
    return ("inset", kw, params)


CASES = [
    # bevel: one edge, two edges at a corner, all edges (corner meshes), loops, vertices, offset types, clamp
    ("cube 1 edge", "cube", sel_edge(0), bevel(0.3)),
    ("cube 1 edge 3 seg", "cube", sel_edge(0), bevel(0.3, 3)),
    ("cube 1 edge 4 seg profile 0.8", "cube", sel_edge(0), bevel(0.3, 4, 0.8)),
    ("cube 2 edges", "cube", sel_edges([0, 1]), bevel(0.25)),
    ("cube 2 edges 3 seg", "cube", sel_edges([0, 1]), bevel(0.25, 3)),
    ("cube face edges", "cube", sel_face(0), bevel(0.3, 2)),
    ("cube all", "cube", sel_all, bevel(0.2)),
    ("cube all 2 seg", "cube", sel_all, bevel(0.2, 2)),
    ("cube all 3 seg", "cube", sel_all, bevel(0.2, 3)),
    ("cube all 4 seg", "cube", sel_all, bevel(0.2, 4)),
    ("cube all 5 seg", "cube", sel_all, bevel(0.2, 5)),
    ("cube all 3 seg profile 0.3", "cube", sel_all, bevel(0.2, 3, 0.3)),
    ("cube all width", "cube", sel_all, bevel(0.3, 1, 0.5, "WIDTH")),
    ("cube all depth", "cube", sel_all, bevel(0.3, 1, 0.5, "DEPTH")),
    ("cube all percent", "cube", sel_all, bevel(20.0, 2, 0.5, "PERCENT")),
    ("cube all absolute", "cube", sel_all, bevel(0.4, 1, 0.5, "ABSOLUTE")),
    ("cube all clamp", "cube", sel_all, bevel(1.5, 1, 0.5, "OFFSET", "EDGES", True)),
    ("cube vertex", "cube", sel_verts([0]), bevel(0.5, 1, 0.5, "OFFSET", "VERTICES")),
    ("cube vertex 3 seg", "cube", sel_verts([0]), bevel(0.5, 3, 0.5, "OFFSET", "VERTICES")),
    ("cube vertices all", "cube", sel_all, bevel(0.4, 2, 0.5, "OFFSET", "VERTICES")),
    ("cube_sub ring", "cube_sub", sel_where(lambda c: abs(c.z) < 1e-4), bevel(0.2, 2)),
    ("cube_sub mid edge", "cube_sub", sel_where(lambda c: abs(c.z) < 1e-4 and c.x > 0.99 and abs(c.y) < 1.01), bevel(0.2)),
    ("cylinder ring", "cylinder", sel_where(lambda c: abs(c.z) < 1e-4), bevel(0.15, 3)),
    ("cylinder cap", "cylinder", sel_where(lambda c: c.z > 0.99), bevel(0.1, 2)),
    ("grid line", "grid", sel_where(lambda c: abs(c.x - 0.2) < 1e-4), bevel(0.08, 2)),
    ("lbox all", "lbox", sel_all, bevel(0.15, 1)),
    ("lbox all 3 seg", "lbox", sel_all, bevel(0.15, 3)),
    ("lbox top rim", "lbox", sel_where(lambda c: c.z > 0.99), bevel(0.1, 2)),
    ("slab all", "slab", sel_all, bevel(0.1, 1)),
    ("slab all 2 seg", "slab", sel_all, bevel(0.1, 2)),
    ("sphere ring", "sphere", sel_where(lambda c: abs(c.z) < 1e-4), bevel(0.1, 2)),
    # inset
    ("inset cube face", "cube", sel_face(0), inset(0.3)),
    ("inset cube face depth", "cube", sel_face(0), inset(0.3, 0.2)),
    ("inset cube 2 faces", "cube", sel_faces([0, 1]), inset(0.25)),
    ("inset cube 2 faces individual", "cube", sel_faces([0, 1]), inset(0.25, 0.1, True)),
    ("inset cube_sub top", "cube_sub", sel_where(lambda c: c.z > 0.99), inset(0.2)),
    ("inset cube_sub top outset", "cube_sub", sel_where(lambda c: c.z > 0.99), inset(0.2, 0.0, False, True, True, False, True)),
    ("inset cylinder cap", "cylinder", sel_where(lambda c: c.z > 0.99), inset(0.2)),
    ("inset grid region", "grid", sel_where(lambda c: c.x < 0.0), inset(0.1)),
    ("inset grid region no boundary", "grid", sel_where(lambda c: c.x < 0.0), inset(0.1, 0.0, False, False)),
    ("inset slab top", "slab", sel_where(lambda c: c.z > 0.7), inset(0.15, 0.05)),
    ("inset sphere band individual", "sphere", sel_where(lambda c: abs(c.z) < 0.9), inset(0.05, 0.0, True)),
]




def gen(op, kw, params):
    return (op, kw, list(params) + [0.0] * (8 - len(params)))


def loopcut(v0, v1, cuts=1, smooth=0.0):
    return ("loopcut", dict(number_cuts=cuts, smoothness=smooth, falloff='INVERSE_SQUARE', object_index=0,
                            edge_pair=(v0, v1)), [v0, v1, cuts, smooth])


EXTRA_CASES = [
    ("loopcut cube", "cube", sel_verts([]), loopcut(0, 1, 1)),
    ("loopcut cube 3", "cube", sel_verts([]), loopcut(0, 1, 3)),
    ("loopcut cylinder", "cylinder", sel_verts([]), loopcut(0, 1, 2)),
    ("loopcut grid", "grid", sel_verts([]), loopcut(0, 1, 2)),
    ("bisect cube", "cube", sel_all, gen("bisect", dict(plane_co=(0, 0, 0.3), plane_no=(0, 0, 1), use_fill=False,
                                                        clear_inner=False, clear_outer=False), [0, 0, 0.3, 0, 0, 1, 0, 0])),
    ("bisect cube fill clear", "cube", sel_all, gen("bisect", dict(plane_co=(0, 0, 0.3), plane_no=(0.3, 0, 1), use_fill=True,
                                                                   clear_inner=False, clear_outer=True), [0, 0, 0.3, 0.3, 0, 1, 1, 2])),
    ("bisect sphere", "sphere", sel_all, gen("bisect", dict(plane_co=(0.2, 0, 0), plane_no=(1, 0.2, 0.1), use_fill=False,
                                                            clear_inner=True, clear_outer=False), [0.2, 0, 0, 1, 0.2, 0.1, 0, 1])),
    ("bridge two planes", "two_planes", sel_all, gen("bridge_edge_loops", dict(), [0])),
    ("bridge cylinder caps", "cylinder", sel_where(lambda c: abs(c.z) > 0.99), gen("bridge_edge_loops", dict(number_cuts=2, interpolation="LINEAR"), [2])),
    ("fill grid hole", "grid_hole", sel_where(lambda c: abs(c.x) < 0.61 and abs(c.y) < 0.51), gen("edge_face_add", dict(), [])),
    ("grid fill grid hole", "grid_hole", sel_where(lambda c: abs(c.x) < 0.61 and abs(c.y) < 0.51), gen("fill_grid", dict(offset=0), [0, 0])),
    ("dissolve verts", "cube_sub", sel_where(lambda c: abs(c.z) > 0.99 and abs(c.x) < 0.01 and abs(c.y) < 0.01), gen("dissolve_verts", dict(), [])),
    ("dissolve edges", "cube_sub", sel_where(lambda c: c.z > 0.99 and abs(c.x) < 0.01), gen("dissolve_edges", dict(), [1])),
    ("dissolve faces", "cube_sub", sel_where(lambda c: c.z > 0.99), gen("dissolve_faces", dict(), [0])),
    ("dissolve limited", "cube_sub", sel_all, gen("dissolve_limited", dict(angle_limit=0.0872665), [0.0872665])),
    ("triangulate", "cube_sub", sel_all, gen("quads_convert_to_tris", dict(quad_method='BEAUTY', ngon_method='BEAUTY'), [])),
    ("triangulate ngon", "cylinder", sel_where(lambda c: c.z > 0.99), gen("quads_convert_to_tris", dict(quad_method='BEAUTY', ngon_method='BEAUTY'), [])),
    ("tris to quads", "tri_grid", sel_all, gen("tris_convert_to_quads", dict(), [0.698132, 0.698132])),
    ("poke", "cube", sel_face(0), gen("poke", dict(), [0])),
    ("subdivide cube", "cube", sel_all, gen("subdivide", dict(number_cuts=2), [2])),
    ("subdivide face", "cube", sel_face(0), gen("subdivide", dict(number_cuts=1), [1])),
    ("split", "cube_sub", sel_where(lambda c: c.z > 0.99), gen("split", dict(), [])),
    ("duplicate", "cube_sub", sel_where(lambda c: c.z > 0.99), gen("duplicate", dict(), [])),
    ("spin", "plane_off", sel_all, gen("spin", dict(steps=6, angle=1.5708, center=(0, 0, 0), axis=(0, 0, 1)), [6, 1.5708, 0, 0, 0, 0, 0, 1])),
    ("normals consistent", "cube_flip", sel_all, gen("normals_make_consistent", dict(inside=False), [0])),
]
CASES += EXTRA_CASES


def to_object(name, bm):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(ob)
    return ob


def run_case(case, k, lines):
    title, mesh_name, sel, (op, kw, params) = case
    bm = dict(MESHES)[mesh_name]()
    ob = to_object("c%d" % k, bm)
    me = ob.data
    verts = sel(me)
    bpy.ops.object.select_all(action='DESELECT')
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.mode_set(mode='EDIT')
    bpy.context.tool_settings.mesh_select_mode = (True, False, False)
    bmv = bmesh.from_edit_mesh(me)
    for g in list(bmv.verts) + list(bmv.edges) + list(bmv.faces):
        g.select = False
    bmv.verts.ensure_lookup_table()
    for i in verts:
        bmv.verts[i].select = True
    bmv.select_flush(True)
    bmesh.update_edit_mesh(me)
    kw = dict(kw)
    if "edge_pair" in kw:
        # Loop Cut needs a view in Blender: its result is the edge ring subdivided (straight cuts across the quads)
        a, b = kw.pop("edge_pair")
        for g in list(bmv.verts) + list(bmv.edges) + list(bmv.faces):
            g.select = False
        bmv.edges.ensure_lookup_table()
        next(e for e in bmv.edges if {v.index for v in e.verts} == {a, b}).select = True
        bmesh.update_edit_mesh(me)
        bpy.context.tool_settings.mesh_select_mode = (False, True, False)
        bpy.ops.mesh.select_edge_ring_multi()
        op = "subdivide"
        kw = dict(number_cuts=kw["number_cuts"], smoothness=kw["smoothness"])
    try:
        getattr(bpy.ops.mesh, op)(**kw)
    except Exception as ex:  # operators that need a view: reported and left out
        print("FAILED", title, ex)
        bpy.ops.object.mode_set(mode='OBJECT')
        return None
    bpy.ops.object.mode_set(mode='OBJECT')
    nsel_out = sum(1 for v in me.vertices if v.select)
    hist = [0] * 9
    for p in me.polygons:
        hist[min(p.loop_total, 8)] += 1
    q = "hs%d_" % k
    lines.append("// %s" % title)
    lines.append("static const uint32_t %ssel[] = {%s};" % (q, ", ".join(map(str, verts)) or "0"))
    lines.append("static const float %sco[] = {%s};" % (q, ", ".join("%.6ff" % x for v in me.vertices for x in v.co)))
    return '    { "%s", %d, "%s", {%s}, %d, %ssel, %d, %d, %d, {%s}, %sco, %d },' % (
        title, MESH_INDEX[mesh_name], case[3][0], ", ".join("%.6ff" % x for x in params), len(verts), q, len(me.vertices),
        len(me.edges), len(me.polygons), ", ".join(map(str, hist)), q, nsel_out)


def main():
    out_path = sys.argv[sys.argv.index("--") + 1]
    lines = ["// Generated by tools/hs_ref.py in Blender %s: do not edit." % bpy.app.version_string, ""]
    for k, (name, make) in enumerate(MESHES):
        bm = make()
        me = bpy.data.meshes.new("in_" + name)
        bm.to_mesh(me)
        bm.free()
        p = "hsm%d_" % k
        lines.append("// %s" % name)
        lines.append("static const float %sco[] = {%s};" % (p, ", ".join("%.6ff" % x for v in me.vertices for x in v.co)))
        lines.append("static const uint32_t %ssize[] = {%s};" % (p, ", ".join(str(q.loop_total) for q in me.polygons)))
        lines.append("static const uint32_t %sloops[] = {%s};" % (p, ", ".join(str(l.vertex_index) for l in me.loops)))
    lines.append("static const HsMesh HS_MESH[] = {")
    for k, (name, make) in enumerate(MESHES):
        me = bpy.data.meshes["in_" + name]
        lines.append('    { "%s", %d, %d, hsm%d_co, hsm%d_size, hsm%d_loops },' % (name, len(me.vertices), len(me.polygons), k, k, k))
    lines.append("};")
    rows = []
    for k, case in enumerate(CASES):
        row = run_case(case, k, lines)
        if row:
            rows.append(row)
    lines.append("static const HsCase HS_CASE[] = {")
    lines.extend(rows)
    lines.append("};")
    with open(out_path, "w", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")
    print("wrote", out_path, len(CASES), "cases")


main()

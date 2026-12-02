# Reference results of Blender's Extrude (E: mesh.extrude_context_move) and of the Edit Mode toolbar's operators
# (vertices_smooth, transform.tosphere / push_pull, mesh.offset_edge_loops) for tlender_tests meshtools
# (tests/test_meshtools.c).
#
#   blender -b --factory-startup --python tools/meshtools_ref.py -- tests/meshtools_ref.inc
#
# Builds small meshes (a grid, a cube, a chain of loose edges with a lone vertex), selects vertices in a select mode
# (vertex: the vertices then a flush; edge: the edges between selected vertices; face: the faces with all of them
# selected), runs bpy.ops.mesh.extrude_context_move with a fixed translation and writes, per case, the input mesh,
# the selection and the result: counts, faces per size, loose edges, every vertex position and every face as its
# vertex indices (the test matches faces by their positions) and how many vertices end selected.
import sys

import bmesh
import bpy

MOVE = (0.13, 0.27, 0.41)


def grid():
    bm = bmesh.new()
    bmesh.ops.create_grid(bm, x_segments=3, y_segments=3, size=1.0)
    return bm


def cube():
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=2.0)
    return bm


def wire():
    # a chain of three loose edges and a lone vertex
    bm = bmesh.new()
    vs = [bm.verts.new((x, 0.5 * x * x, 0.0)) for x in (0.0, 1.0, 2.0, 3.0)]
    for a, b in zip(vs, vs[1:]):
        bm.edges.new((a, b))
    return bm


def grid_wire():
    # a grid with a loose edge hanging from a corner (faces and wire edges mixed)
    bm = grid()
    bm.verts.ensure_lookup_table()
    corner = min(bm.verts, key=lambda v: (v.co.x, v.co.y))
    tip = bm.verts.new((corner.co.x - 0.6, corner.co.y - 0.4, 0.2))
    bm.edges.new((corner, tip))
    return bm


def sphere():
    bm = bmesh.new()
    bmesh.ops.create_uvsphere(bm, u_segments=12, v_segments=6, radius=1.0)
    return bm


def tube():
    # an open tube with a ring of vertices around its middle (a closed edge loop)
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=False, cap_tris=False, segments=8, radius1=1.0, radius2=1.0, depth=2.0)
    bmesh.ops.subdivide_edges(bm, edges=[e for e in bm.edges if abs(e.verts[0].co.z - e.verts[1].co.z) > 1.0], cuts=1)
    return bm


MESHES = [("grid", grid), ("cube", cube), ("wire", wire), ("grid_wire", grid_wire), ("sphere", sphere), ("tube", tube)]
MESH_INDEX = {name: i for i, (name, _) in enumerate(MESHES)}

V, E, F = 0, 1, 2


def where(pred):
    return lambda me: [v.index for v in me.vertices if pred(v.co)]


def ids(*xs):
    return lambda me: list(xs)


def near(x, y):
    return lambda c: abs(c.x - x) < 1e-4 and abs(c.y - y) < 1e-4


# grid: 16 vertices at x, y in {-1, -1/3, 1/3, 1}
G = (-1.0, -1.0 / 3.0, 1.0 / 3.0, 1.0)
CASES = [
    ("grid: um vértice do canto", "grid", V, where(near(G[0], G[0]))),
    ("grid: um vértice do meio", "grid", V, where(near(G[1], G[2]))),
    ("grid: dois vértices soltos", "grid", V, where(lambda c: near(G[0], G[0])(c) or near(G[3], G[2])(c))),
    ("grid: dois vértices de uma aresta", "grid", V, where(lambda c: near(G[0], G[0])(c) or near(G[1], G[0])(c))),
    ("grid: três vértices em L", "grid", V,
     where(lambda c: near(G[0], G[0])(c) or near(G[1], G[0])(c) or near(G[1], G[1])(c))),
    ("grid: uma face e um vértice isolado", "grid", V,
     where(lambda c: (c.x < -0.3 and c.y < -0.3) or near(G[3], G[3])(c))),
    ("grid: uma face e uma aresta encostada", "grid", V,
     where(lambda c: (c.x < -0.3 and c.y < -0.3) or near(G[2], G[0])(c))),
    ("grid: tudo (sem bordas internas: casca fechada)", "grid", V, where(lambda c: True)),
    ("grid: arestas da borda (modo aresta)", "grid", E, where(lambda c: abs(c.y + 1.0) < 1e-4)),
    ("grid: duas faces (modo face)", "grid", F, where(lambda c: c.x < 0.4 and c.y < -0.3)),
    ("grid: faces e vértice (modo face)", "grid", F,
     where(lambda c: (c.x < -0.3 and c.y < -0.3) or near(G[3], G[3])(c))),
    ("cube: um vértice", "cube", V, ids(0)),
    ("cube: uma aresta", "cube", E, ids(0, 1)),
    ("cube: face de cima", "cube", F, where(lambda c: c.z > 0.5)),
    ("cube: face de cima (modo vértice)", "cube", V, where(lambda c: c.z > 0.5)),
    ("cube: face e vértice de baixo", "cube", V, where(lambda c: c.z > 0.5 or (c.x < 0 and c.y < 0))),
    ("wire: tudo", "wire", V, where(lambda c: True)),
    ("wire: uma ponta", "wire", V, ids(3)),
    ("wire: uma aresta (modo aresta)", "wire", E, ids(1, 2)),
    ("grid_wire: aresta solta e a face do canto", "grid_wire", V, where(lambda c: c.x < -0.3 and c.y < -0.3)),
    ("grid_wire: ponta da aresta solta", "grid_wire", V, where(lambda c: c.z > 0.1)),
]



# The toolbar's vertex tools and Offset Edge Loops (Shear and Rip Edge need a 3D view in Blender: left to the test's
# own checks). Params as the test reads them: smooth (factor, repeat), tosphere (factor), push_pull (distance),
# offset (cap). Offset Edge Loops is compared by its counts (Blender leaves the new loops on the old one, the slide
# needs a view).
OPS = [
    ("smooth: linha do meio da grade", "grid", V, where(lambda c: abs(c.y + 1.0 / 3.0) < 1e-4), "smooth", (0.5, 2)),
    ("smooth: esfera inteira", "sphere", V, where(lambda c: True), "smooth", (0.7, 3)),
    ("smooth: canto do cubo", "cube", V, ids(0), "smooth", (1.0, 1)),
    ("smooth: arestas soltas", "wire", V, ids(1, 2), "smooth", (0.5, 1)),
    ("para esfera: grade inteira", "grid", V, where(lambda c: True), "tosphere", (0.7,)),
    ("para esfera: metade da esfera", "sphere", V, where(lambda c: c.z > 0.1), "tosphere", (1.0,)),
    ("empurrar/puxar: grade inteira", "grid", V, where(lambda c: True), "push_pull", (0.3,)),
    ("empurrar/puxar: face de cima do cubo", "cube", V, where(lambda c: c.z > 0.5), "push_pull", (-0.25,)),
    ("loop deslocado: linha da grade", "grid", E, where(lambda c: abs(c.y + 1.0 / 3.0) < 1e-4), "offset", (0,)),
    ("loop deslocado: meia linha", "grid", E, where(lambda c: abs(c.y + 1.0 / 3.0) < 1e-4 and c.x < 0.4), "offset", (0,)),
    ("loop deslocado: meia linha, pontas fechadas", "grid", E,
     where(lambda c: abs(c.y + 1.0 / 3.0) < 1e-4 and c.x < 0.4), "offset", (1,)),
    ("loop deslocado: anel do tubo", "tube", E, where(lambda c: abs(c.z) < 1e-4), "offset", (0,)),
]


def run_op(case, k, lines):
    title, mesh_name, mode, sel, op, params = case
    bm = dict(MESHES)[mesh_name]()
    ob = to_object("o%d" % k, bm)
    me = ob.data
    verts = sel(me)
    bpy.ops.object.select_all(action='DESELECT')
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.mode_set(mode='EDIT')
    bpy.context.tool_settings.mesh_select_mode = (mode == V, mode == E, mode == F)
    bmv = bmesh.from_edit_mesh(me)
    for g in list(bmv.verts) + list(bmv.edges) + list(bmv.faces):
        g.select = False
    bmv.verts.ensure_lookup_table()
    for i in verts:
        bmv.verts[i].select = True
    bmv.select_flush(True)
    bmesh.update_edit_mesh(me)
    if op == "smooth":
        bpy.ops.mesh.vertices_smooth(factor=params[0], repeat=params[1])
    elif op == "tosphere":
        bpy.ops.transform.tosphere(value=params[0])
    elif op == "push_pull":
        bpy.ops.transform.push_pull(value=params[0])
    else:
        bpy.ops.mesh.offset_edge_loops(use_cap_endpoint=bool(params[0]))
    bpy.ops.object.mode_set(mode='OBJECT')
    hist = [0] * 9
    for p in me.polygons:
        hist[min(p.loop_total, 8)] += 1
    q = "op%d_" % k
    lines.append("// %s" % title)
    lines.append("static const uint32_t %ssel[] = {%s};" % (q, ", ".join(map(str, verts)) or "0"))
    nloose = write_mesh(lines, q, me)
    nsel = sum(1 for v in me.vertices if v.select)
    pv = list(params) + [0] * (4 - len(params))
    return '    { "%s", %d, %d, %d, %ssel, "%s", {%s}, %d, %d, %d, %d, {%s}, %sco, %ssize, %sloops, %sloose, %d },' % (
        title, MESH_INDEX[mesh_name], mode, len(verts), q, op, ", ".join("%.6ff" % x for x in pv), len(me.vertices),
        len(me.edges), len(me.polygons), nloose, ", ".join(map(str, hist)), q, q, q, q, nsel)


def to_object(name, bm):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(ob)
    return ob


def write_mesh(lines, p, me):
    lines.append("static const float %sco[] = {%s};" % (p, ", ".join("%.6ff" % x for v in me.vertices for x in v.co) or "0"))
    lines.append("static const uint32_t %ssize[] = {%s};" % (p, ", ".join(str(q.loop_total) for q in me.polygons) or "0"))
    lines.append("static const uint32_t %sloops[] = {%s};" % (p, ", ".join(str(l.vertex_index) for l in me.loops) or "0"))
    face_keys = set()
    for q in me.polygons:
        for k in q.edge_keys:
            face_keys.add(tuple(sorted(k)))
    loose = [tuple(sorted(e.vertices)) for e in me.edges if tuple(sorted(e.vertices)) not in face_keys]
    lines.append("static const uint32_t %sloose[] = {%s};" % (p, ", ".join("%d, %d" % k for k in loose) or "0"))
    return len(loose)


def run_case(case, k, lines):
    title, mesh_name, mode, sel = case
    bm = dict(MESHES)[mesh_name]()
    ob = to_object("c%d" % k, bm)
    me = ob.data
    verts = sel(me)
    bpy.ops.object.select_all(action='DESELECT')
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.mode_set(mode='EDIT')
    bpy.context.tool_settings.mesh_select_mode = (mode == V, mode == E, mode == F)
    bmv = bmesh.from_edit_mesh(me)
    for g in list(bmv.verts) + list(bmv.edges) + list(bmv.faces):
        g.select = False
    vs = set(verts)
    if mode == V:
        bmv.verts.ensure_lookup_table()
        for i in verts:
            bmv.verts[i].select = True
        bmv.select_flush(True)
    elif mode == E:
        for e in bmv.edges:
            if all(v.index in vs for v in e.verts):
                e.select_set(True)
    else:
        for f in bmv.faces:
            if all(v.index in vs for v in f.verts):
                f.select_set(True)
    bmv.select_mode = {('VERT', 'EDGE', 'FACE')[mode]}
    bmesh.update_edit_mesh(me)
    bpy.ops.mesh.extrude_context_move(TRANSFORM_OT_translate={"value": MOVE})
    bpy.ops.object.mode_set(mode='OBJECT')
    hist = [0] * 9
    for p in me.polygons:
        hist[min(p.loop_total, 8)] += 1
    q = "ex%d_" % k
    lines.append("// %s" % title)
    lines.append("static const uint32_t %ssel[] = {%s};" % (q, ", ".join(map(str, verts)) or "0"))
    nloose = write_mesh(lines, q, me)
    nsel = sum(1 for v in me.vertices if v.select)
    return '    { "%s", %d, %d, %d, %ssel, %d, %d, %d, %d, {%s}, %sco, %ssize, %sloops, %sloose, %d },' % (
        title, MESH_INDEX[mesh_name], mode, len(verts), q, len(me.vertices), len(me.edges), len(me.polygons), nloose,
        ", ".join(map(str, hist)), q, q, q, q, nsel)


def main():
    out_path = sys.argv[sys.argv.index("--") + 1]
    lines = ["// Generated by tools/meshtools_ref.py in Blender %s: do not edit." % bpy.app.version_string, "",
             "static const float EX_MOVE[3] = {%.6ff, %.6ff, %.6ff};" % MOVE]
    nloose_in = []
    for k, (name, make) in enumerate(MESHES):
        bm = make()
        me = bpy.data.meshes.new("in_" + name)
        bm.to_mesh(me)
        bm.free()
        lines.append("// %s" % name)
        nloose_in.append(write_mesh(lines, "exm%d_" % k, me))
    lines.append("static const ExMesh EX_MESH[] = {")
    for k, (name, make) in enumerate(MESHES):
        me = bpy.data.meshes["in_" + name]
        lines.append('    { "%s", %d, %d, %d, exm%d_co, exm%d_size, exm%d_loops, exm%d_loose },' % (
            name, len(me.vertices), len(me.polygons), nloose_in[k], k, k, k, k))
    lines.append("};")
    rows = [run_case(case, k, lines) for k, case in enumerate(CASES)]
    lines.append("static const ExCase EX_CASE[] = {")
    lines.extend(rows)
    lines.append("};")
    rows = [run_op(case, k, lines) for k, case in enumerate(OPS)]
    lines.append("static const ExOpCase EX_OP[] = {")
    lines.extend(rows)
    lines.append("};")
    with open(out_path, "w", newline="\n", encoding="utf-8") as fh:
        fh.write("\n".join(lines) + "\n")
    print("wrote", out_path, len(CASES) + len(OPS), "cases")


main()

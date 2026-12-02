# The 10 reference graphs of the Geometry Nodes (plan items M2d, M2e): each built in Blender as a node group on its own
# object's Geometry Nodes modifier, evaluated, and measured (counts, box, center of the vertices, area, volume, the mean
# of a stored attribute). Writes <out>.txt (one line per graph, read by tests/test_geonodes2.c) and <out>.blend (the
# groups and objects: the .blend importer's test, M2e).
#
#   blender -b --factory-startup --python tools/geonodes_ref.py -- tests/data/geonodes/geonodes_ref
#
# The same graphs are built in C by test_geonodes2.c (gn_ref_build); keep both in step.
import bpy
import sys
import math

out = sys.argv[sys.argv.index("--") + 1]
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)


def group(name):
    ng = bpy.data.node_groups.new(name, "GeometryNodeTree")
    ng.interface.new_socket("Geometry", in_out='INPUT', socket_type='NodeSocketGeometry')
    ng.interface.new_socket("Geometry", in_out='OUTPUT', socket_type='NodeSocketGeometry')
    gi = ng.nodes.new("NodeGroupInput")
    go = ng.nodes.new("NodeGroupOutput")
    gi.location = (-600, 0)
    go.location = (600, 0)
    return ng, gi, go


def node(ng, idname, x=0, y=0, **inputs):
    n = ng.nodes.new(idname)
    n.location = (x, y)
    for k, v in inputs.items():
        n.inputs[k.replace("_", " ")].default_value = v
    return n


def link(ng, a, a_sock, b, b_sock):
    ng.links.new(a.outputs[a_sock], b.inputs[b_sock])


graphs = []

# 1. a grid moved up by noise
ng, gi, go = group("gr01_grid_noise")
grid = node(ng, "GeometryNodeMeshGrid", -400, 0, Size_X=2.0, Size_Y=2.0, Vertices_X=11, Vertices_Y=11)
sp = node(ng, "GeometryNodeSetPosition", 200, 0)
nz = node(ng, "ShaderNodeTexNoise", -400, -300)
nz.inputs["Scale"].default_value = 2.0
cb = node(ng, "ShaderNodeCombineXYZ", -150, -300)
link(ng, grid, "Mesh", sp, "Geometry")
link(ng, nz, "Fac", cb, "Z")
link(ng, cb, "Vector", sp, "Offset")
link(ng, sp, "Geometry", go, 0)
graphs.append(ng)

# 2. a cube subdivided twice (no smoothing)
ng, gi, go = group("gr02_cube_subdivide")
cube = node(ng, "GeometryNodeMeshCube", -300, 0, Size=(2.0, 2.0, 2.0))
sd = node(ng, "GeometryNodeSubdivideMesh", 0, 0, Level=2)
link(ng, cube, "Mesh", sd, "Mesh")
link(ng, sd, "Mesh", go, 0)
graphs.append(ng)

# 3. a UV sphere moved, turned and stretched
ng, gi, go = group("gr03_uvsphere_transform")
uv = node(ng, "GeometryNodeMeshUVSphere", -300, 0, Segments=16, Rings=8, Radius=1.0)
tr = node(ng, "GeometryNodeTransform", 0, 0, Translation=(1.0, 2.0, 3.0), Rotation=(0.3, 0.0, 0.5), Scale=(1.0, 2.0, 1.0))
link(ng, uv, "Mesh", tr, "Geometry")
link(ng, tr, "Geometry", go, 0)
graphs.append(ng)

# 4. an ico sphere with its faces extruded as one region
ng, gi, go = group("gr04_ico_extrude")
ico = node(ng, "GeometryNodeMeshIcoSphere", -300, 0, Radius=1.0, Subdivisions=2)
ex = node(ng, "GeometryNodeExtrudeMesh", 0, 0, Offset_Scale=0.25, Individual=False)
link(ng, ico, "Mesh", ex, "Mesh")
link(ng, ex, "Mesh", go, 0)
graphs.append(ng)

# 5. a cube with a cylinder taken away
ng, gi, go = group("gr05_boolean")
cube = node(ng, "GeometryNodeMeshCube", -300, 100, Size=(2.0, 2.0, 2.0))
cyl = node(ng, "GeometryNodeMeshCylinder", -300, -200, Vertices=32, Radius=0.5, Depth=3.0)
bo = node(ng, "GeometryNodeMeshBoolean", 0, 0)
bo.operation = 'DIFFERENCE'
bo.solver = 'EXACT'
link(ng, cube, "Mesh", bo, "Mesh 1")
link(ng, cyl, "Mesh", bo, "Mesh 2")
link(ng, bo, "Mesh", go, 0)
graphs.append(ng)

# 6. cubes instanced on a line of points, stretched, realized
ng, gi, go = group("gr06_instances")
line = node(ng, "GeometryNodeMeshLine", -400, 0, Count=5, Offset=(2.0, 0.0, 0.0))
inst_cube = node(ng, "GeometryNodeMeshCube", -400, -300, Size=(0.5, 0.5, 0.5))
iop = node(ng, "GeometryNodeInstanceOnPoints", -100, 0, Scale=(1.0, 1.0, 2.0))
re = node(ng, "GeometryNodeRealizeInstances", 200, 0)
link(ng, line, "Mesh", iop, "Points")
link(ng, inst_cube, "Mesh", iop, "Instance")
link(ng, iop, "Instances", re, "Geometry")
link(ng, re, "Geometry", go, 0)
graphs.append(ng)

# 7. a circle swept with a smaller circle (a torus)
ng, gi, go = group("gr07_curve_to_mesh")
c1 = node(ng, "GeometryNodeCurvePrimitiveCircle", -300, 0, Resolution=16, Radius=2.0)
c2 = node(ng, "GeometryNodeCurvePrimitiveCircle", -300, -300, Resolution=8, Radius=0.5)
cm = node(ng, "GeometryNodeCurveToMesh", 0, 0)
link(ng, c1, "Curve", cm, "Curve")
link(ng, c2, "Curve", cm, "Profile Curve")
link(ng, cm, "Mesh", go, 0)
graphs.append(ng)

# 8. a grid and a cone joined, the distance to the origin stored
ng, gi, go = group("gr08_join_store")
grid = node(ng, "GeometryNodeMeshGrid", -500, 100, Size_X=1.0, Size_Y=1.0, Vertices_X=3, Vertices_Y=3)
cone = node(ng, "GeometryNodeMeshCone", -500, -200, Vertices=32, Depth=2.0)
jn = node(ng, "GeometryNodeJoinGeometry", -200, 0)
st = node(ng, "GeometryNodeStoreNamedAttribute", 100, 0)
st.data_type = 'FLOAT'
st.domain = 'POINT'
st.inputs["Name"].default_value = "dist"
pos = node(ng, "GeometryNodeInputPosition", -200, -300)
ln = node(ng, "ShaderNodeVectorMath", 0, -300)
ln.operation = 'LENGTH'
link(ng, grid, "Mesh", jn, "Geometry")
link(ng, cone, "Mesh", jn, "Geometry")
link(ng, jn, "Geometry", st, "Geometry")
link(ng, pos, "Position", ln, 0)
link(ng, ln, "Value", st, "Value")
link(ng, st, "Geometry", go, 0)
graphs.append(ng)

# 9. a switch picks the ico sphere; its normals captured, then scaled and pushed out by them
ng, gi, go = group("gr09_switch_capture")
uv = node(ng, "GeometryNodeMeshUVSphere", -700, 200, Segments=12, Rings=6)
ico = node(ng, "GeometryNodeMeshIcoSphere", -700, -100, Subdivisions=3)
sw = node(ng, "GeometryNodeSwitch", -450, 0)
sw.input_type = 'GEOMETRY'
sw.inputs["Switch"].default_value = True
cap = node(ng, "GeometryNodeCaptureAttribute", -200, 0)
cap.domain = 'POINT'
cap.capture_items.new('VECTOR', "Normal")
nrm = node(ng, "GeometryNodeInputNormal", -450, -300)
tr = node(ng, "GeometryNodeTransform", 50, 0, Scale=(2.0, 2.0, 2.0))
sc = node(ng, "ShaderNodeVectorMath", 50, -300)
sc.operation = 'SCALE'
sc.inputs["Scale"].default_value = 0.1
sp = node(ng, "GeometryNodeSetPosition", 300, 0)
link(ng, uv, "Mesh", sw, "False")
link(ng, ico, "Mesh", sw, "True")
link(ng, sw, "Output", cap, "Geometry")
link(ng, nrm, "Normal", cap, "Normal")  # 5.x: the captured item after Geometry and Selection
link(ng, cap, "Geometry", tr, "Geometry")
link(ng, cap, "Normal", sc, 0)
link(ng, tr, "Geometry", sp, "Geometry")
link(ng, sc, "Vector", sp, "Offset")
link(ng, sp, "Geometry", go, 0)
graphs.append(ng)

# 10. a repeat zone: three times scaled by 1.5 and lifted by 1
ng, gi, go = group("gr10_repeat")
grid = node(ng, "GeometryNodeMeshGrid", -600, 0, Size_X=1.0, Size_Y=1.0, Vertices_X=2, Vertices_Y=2)
rin = node(ng, "GeometryNodeRepeatInput", -350, 0)
rout = node(ng, "GeometryNodeRepeatOutput", 250, 0)
rin.pair_with_output(rout)
rin.inputs["Iterations"].default_value = 3
tr = node(ng, "GeometryNodeTransform", -50, 0, Translation=(0.0, 0.0, 1.0), Scale=(1.5, 1.5, 1.5))
link(ng, grid, "Mesh", rin, "Geometry")
link(ng, rin, "Geometry", tr, "Geometry")
link(ng, tr, "Geometry", rout, "Geometry")
link(ng, rout, "Geometry", go, 0)
graphs.append(ng)

# not measured: a group with a node Tlender has no equivalent for (the importer's report names it; M2e)
ng, gi, go = group("gx_unsupported")
mp = node(ng, "GeometryNodeMeshToPoints", 0, 0)
link(ng, gi, 0, mp, "Mesh")
link(ng, mp, "Points", go, 0)
ox = bpy.data.objects.new("gx_unsupported", bpy.data.meshes.new("gx_unsupported"))
bpy.context.scene.collection.objects.link(ox)
ox.modifiers.new("GeometryNodes", 'NODES').node_group = ng

# measuring
dg = bpy.context.evaluated_depsgraph_get()
lines = []
for i, ng in enumerate(graphs):
    me = bpy.data.meshes.new(ng.name)
    ob = bpy.data.objects.new(ng.name, me)
    ob.location = (i * 6.0, 0, 0)
    bpy.context.scene.collection.objects.link(ob)
    md = ob.modifiers.new("GeometryNodes", 'NODES')
    md.node_group = ng
dg = bpy.context.evaluated_depsgraph_get()
dg.update()
for ng in graphs:
    ob = bpy.data.objects[ng.name]
    ev = ob.evaluated_get(dg)
    m = ev.to_mesh()
    m.calc_loop_triangles()
    nv = len(m.vertices)
    co = [v.co.copy() for v in m.vertices]
    bmin = [min(c[k] for c in co) for k in range(3)] if nv else [0, 0, 0]
    bmax = [max(c[k] for c in co) for k in range(3)] if nv else [0, 0, 0]
    cen = [sum(c[k] for c in co) / nv for k in range(3)] if nv else [0, 0, 0]
    area = sum(p.area for p in m.polygons)
    vol = 0.0
    for t in m.loop_triangles:
        a, b, c = (m.vertices[t.vertices[k]].co for k in range(3))
        vol += a.dot(b.cross(c)) / 6.0
    attr = 0.0
    if "dist" in m.attributes:
        vals = [d.value for d in m.attributes["dist"].data]
        attr = sum(vals) / len(vals) if vals else 0.0
    lines.append("%s %d %d %d %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f" % (
        ng.name, nv, len(m.edges), len(m.polygons), bmin[0], bmin[1], bmin[2], bmax[0], bmax[1], bmax[2],
        cen[0], cen[1], cen[2], area, abs(vol), attr))
    ev.to_mesh_clear()

with open(out + ".txt", "w") as f:
    f.write("# Blender %s: name verts edges faces bmin(3) bmax(3) center(3) area volume mean(dist)\n" % bpy.app.version_string)
    f.write("\n".join(lines) + "\n")
bpy.ops.wm.save_as_mainfile(filepath=out + ".blend", compress=False)
print("\n".join(lines))

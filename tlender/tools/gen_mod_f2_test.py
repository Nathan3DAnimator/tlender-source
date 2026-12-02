# Writes tests/data/mod_f2/mod_f2.blend and mod_f2.json for tests/test_mod_f2.c (`tlender_tests modf2`): the four
# modifiers of plan item M7b (Decimate, Remesh, Shrinkwrap, Lattice) on small meshes, with what Blender evaluates
# (counts, area, volume, bounds, the deformed positions and, for Decimate, how far the result is from the input).
#   blender -b --factory-startup --python tools/gen_mod_f2_test.py -- <out dir>
import bpy, bmesh, json, math, os, sys
from mathutils import Vector
from mathutils.bvhtree import BVHTree

out_dir = sys.argv[sys.argv.index("--") + 1] if "--" in sys.argv else os.path.join(os.path.dirname(__file__), "..", "tests", "data", "mod_f2")
os.makedirs(out_dir, exist_ok=True)

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
ref = {"blender": bpy.app.version_string}


def new_object(name, bm, loc=(0, 0, 0)):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    ob.location = loc
    scene.collection.objects.link(ob)
    return ob


def sphere(name, seg=32, rings=16, radius=1.0, loc=(0, 0, 0)):
    bm = bmesh.new()
    bmesh.ops.create_uvsphere(bm, u_segments=seg, v_segments=rings, radius=radius)
    return new_object(name, bm, loc)


def ico(name, sub=3, radius=1.0, loc=(0, 0, 0)):
    bm = bmesh.new()
    bmesh.ops.create_icosphere(bm, subdivisions=sub, radius=radius)
    return new_object(name, bm, loc)


def grid(name, cuts, size, loc=(0, 0, 0)):
    bm = bmesh.new()
    bmesh.ops.create_grid(bm, x_segments=cuts, y_segments=cuts, size=size * 0.5)
    return new_object(name, bm, loc)


def cube_grid(name, cuts, loc=(0, 0, 0)):
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=2.0)
    bmesh.ops.subdivide_edges(bm, edges=bm.edges[:], cuts=cuts, use_grid_fill=True)
    return new_object(name, bm, loc)


def torus(name, major=1.0, minor=0.35, seg=48, ring=16, loc=(0, 0, 0)):
    bm = bmesh.new()
    for i in range(seg):
        a = 2 * math.pi * i / seg
        for j in range(ring):
            b = 2 * math.pi * j / ring
            r = major + minor * math.cos(b)
            bm.verts.new((r * math.cos(a), r * math.sin(a), minor * math.sin(b)))
    bm.verts.ensure_lookup_table()
    for i in range(seg):
        for j in range(ring):
            i1, j1 = (i + 1) % seg, (j + 1) % ring
            bm.faces.new((bm.verts[i * ring + j], bm.verts[i1 * ring + j], bm.verts[i1 * ring + j1], bm.verts[i * ring + j1]))
    bm.normal_update()
    return new_object(name, bm, loc)


def lattice(name, u, v, w, interp, loc=(0, 0, 0), scale=(1, 1, 1), rot=(0, 0, 0)):
    lt = bpy.data.lattices.new(name)
    ref.setdefault("lattice_default_interp", lt.interpolation_type_u)
    lt.points_u, lt.points_v, lt.points_w = u, v, w
    lt.interpolation_type_u = lt.interpolation_type_v = lt.interpolation_type_w = interp
    ob = bpy.data.objects.new(name, lt)
    ob.location, ob.scale, ob.rotation_euler = loc, scale, rot
    scene.collection.objects.link(ob)
    return ob


# --- Decimate -----------------------------------------------------------------------------------------------------
def decimate(ob, **kw):
    m = ob.modifiers.new("Decimate", 'DECIMATE')
    for k, v in kw.items():
        setattr(m, k, v)
    return m


decimate(sphere("DecSphere"), ratio=0.5)
decimate(sphere("DecSphereTri"), ratio=0.25, use_collapse_triangulate=True)
decimate(torus("DecTorus"), ratio=0.3)
decimate(ico("DecIco", 4), ratio=0.1)
decimate(cube_grid("UnsubCube2", 3), decimate_type='UNSUBDIV', iterations=2)
decimate(cube_grid("UnsubCube4", 3), decimate_type='UNSUBDIV', iterations=4)
decimate(grid("UnsubGrid", 8, 2.0), decimate_type='UNSUBDIV', iterations=2)
decimate(cube_grid("PlanarCube", 3), decimate_type='DISSOLVE', angle_limit=math.radians(5))
decimate(sphere("PlanarSphere"), decimate_type='DISSOLVE', angle_limit=math.radians(15))

# --- Remesh -------------------------------------------------------------------------------------------------------
def remesh(ob, **kw):
    m = ob.modifiers.new("Remesh", 'REMESH')
    for k, v in kw.items():
        setattr(m, k, v)
    return m


remesh(torus("RemVoxelTorus"), mode='VOXEL', voxel_size=0.08)
remesh(sphere("RemVoxelSphere"), mode='VOXEL', voxel_size=0.1)
remesh(torus("RemBlocksTorus"), mode='BLOCKS', octree_depth=4)
remesh(torus("RemSmoothTorus"), mode='SMOOTH', octree_depth=5)
remesh(sphere("RemSmoothSphere"), mode='SMOOTH', octree_depth=4, scale=0.8)
remesh(sphere("RemBlocksSphere"), mode='BLOCKS', octree_depth=3)
rs = remesh(sphere("RemParams"), mode='SMOOTH', octree_depth=6, scale=0.75, threshold=0.5, use_remove_disconnected=False,
            use_smooth_shade=True)

# --- Shrinkwrap ---------------------------------------------------------------------------------------------------
target = sphere("SwTarget", 24, 12, 1.0)
target_t = torus("SwTorus", 1.0, 0.4, 32, 12, loc=(0, 0, 0))
target_t.location = (4, 0, 0)


def shrink(ob, tgt, **kw):
    m = ob.modifiers.new("Shrinkwrap", 'SHRINKWRAP')
    m.target = tgt
    for k, v in kw.items():
        setattr(m, k, v)
    return m


shrink(grid("SwNearest", 12, 3.0, (0.1, 0.05, 1.5)), target)
shrink(grid("SwNearestOff", 12, 3.0, (0.1, 0.05, 1.5)), target, offset=0.1)
shrink(grid("SwAbove", 12, 3.0, (0.1, 0.05, 1.5)), target, wrap_mode='ABOVE_SURFACE', offset=0.1)
shrink(grid("SwOutside", 12, 3.0, (0.1, 0.05, 0.5)), target, wrap_mode='OUTSIDE', offset=0.05)
shrink(grid("SwInside", 12, 3.0, (0.1, 0.05, 0.5)), target, wrap_mode='INSIDE', offset=0.05)
shrink(grid("SwOutsideSurf", 12, 3.0, (0.1, 0.05, 0.5)), target, wrap_mode='OUTSIDE_SURFACE', offset=0.05)
shrink(grid("SwProjectZ", 12, 3.0, (0.1, 0.05, 2.0)), target, wrap_method='PROJECT', use_project_z=True,
       use_negative_direction=True, use_positive_direction=False)
shrink(grid("SwProjectLimit", 12, 3.0, (0.1, 0.05, 2.0)), target, wrap_method='PROJECT', use_project_z=True,
       use_negative_direction=True, use_positive_direction=False, project_limit=1.3, offset=0.02)
shrink(grid("SwProjectCull", 12, 3.0, (0.1, 0.05, 2.0)), target, wrap_method='PROJECT', use_project_z=True,
       use_negative_direction=True, use_positive_direction=False, cull_face='FRONT')
shrink(grid("SwProjectCullBack", 12, 3.0, (0.1, 0.05, 2.0)), target, wrap_method='PROJECT', use_project_z=True,
       use_negative_direction=True, use_positive_direction=False, cull_face='BACK')
shrink(grid("SwProjectAbove", 12, 3.0, (0.1, 0.05, 2.0)), target, wrap_method='PROJECT', use_project_z=True,
       use_negative_direction=True, use_positive_direction=False, wrap_mode='ABOVE_SURFACE', offset=0.1)
shrink(ico("SwProjectNormal", 3, 2.0), target, wrap_method='PROJECT', use_negative_direction=True, use_positive_direction=False)
shrink(grid("SwVertex", 12, 3.0, (0.1, 0.05, 1.5)), target, wrap_method='NEAREST_VERTEX')
shrink(grid("SwVertexOff", 12, 3.0, (0.1, 0.05, 1.5)), target, wrap_method='NEAREST_VERTEX', offset=0.2)
shrink(grid("SwTorusNearest", 12, 3.0, (4.2, 0.1, 0.9)), target_t, offset=0.03)
g = grid("SwGroup", 12, 3.0, (0.1, 0.05, 1.5))
vg = g.vertex_groups.new(name="Half")
for v in g.data.vertices:
    vg.add([v.index], max(0.0, min(1.0, v.co.x / 1.5 * 0.5 + 0.5)), 'REPLACE')
shrink(g, target, vertex_group="Half")
gi = grid("SwGroupInv", 12, 3.0, (0.1, 0.05, 1.5))
vgi = gi.vertex_groups.new(name="Half")
for v in gi.data.vertices:
    vgi.add([v.index], max(0.0, min(1.0, v.co.x / 1.5 * 0.5 + 0.5)), 'REPLACE')
shrink(gi, target, vertex_group="Half", invert_vertex_group=True, offset=0.05)

# --- Lattice ------------------------------------------------------------------------------------------------------
def lat_mod(ob, lt, **kw):
    m = ob.modifiers.new("Lattice", 'LATTICE')
    m.object = lt
    for k, v in kw.items():
        setattr(m, k, v)
    return m


def bend(lt_ob, amount):
    lt = lt_ob.data
    for i, p in enumerate(lt.points):
        c = p.co
        p.co_deform = (c.x + amount * c.z * c.z + 0.05 * math.sin(i * 1.7), c.y * (1.0 + amount * c.z), c.z + amount * 0.5 * c.x * c.y)


l1 = lattice("LatA", 2, 2, 2, 'KEY_LINEAR', (0, 0, 6), (2.5, 2.5, 2.5))
bend(l1, 0.6)
lat_mod(sphere("LatLinear", 24, 12, 1.0, (0, 0, 6)), l1)
l2 = lattice("LatB", 3, 3, 3, 'KEY_BSPLINE', (4, 0, 6), (2.5, 2.5, 2.5))
bend(l2, 0.8)
lat_mod(sphere("LatBspline", 24, 12, 1.0, (4, 0, 6)), l2)
l3 = lattice("LatC", 4, 2, 3, 'KEY_CARDINAL', (8, 0.2, 6.1), (3.0, 2.2, 2.6), (0.2, 0.1, 0.4))
bend(l3, 0.7)
lat_mod(sphere("LatCardinal", 24, 12, 1.0, (8, 0, 6)), l3)
# partly outside the cage, half strength
l4 = lattice("LatD", 3, 2, 2, 'KEY_BSPLINE', (12, 0, 6), (1.2, 1.2, 1.2))
bend(l4, 0.9)
lat_mod(sphere("LatOutside", 24, 12, 1.0, (12, 0, 6)), l4, strength=0.5)
l5 = lattice("LatE", 3, 3, 3, 'KEY_LINEAR', (16, 0, 6), (2.5, 2.5, 2.5))
bend(l5, 0.8)
lg = sphere("LatGroup", 24, 12, 1.0, (16, 0, 6))
lvg = lg.vertex_groups.new(name="Top")
for v in lg.data.vertices:
    lvg.add([v.index], max(0.0, min(1.0, v.co.z * 0.5 + 0.5)), 'REPLACE')
lat_mod(lg, l5, vertex_group="Top")

# --- What Blender evaluates ---------------------------------------------------------------------------------------
bpy.context.view_layer.update()
dg = bpy.context.evaluated_depsgraph_get()
for ob in scene.objects:
    if ob.type == 'LATTICE':
        lt = ob.data
        ref[ob.name] = {"points": [lt.points_u, lt.points_v, lt.points_w], "interp": lt.interpolation_type_u,
                        "co": [list(p.co_deform) for p in lt.points]}
        continue
    if ob.type != 'MESH':
        continue
    e = ob.evaluated_get(dg)
    me = e.to_mesh()
    bm = bmesh.new()
    bm.from_mesh(me)
    lo = Vector((min(v.co.x for v in me.vertices), min(v.co.y for v in me.vertices), min(v.co.z for v in me.vertices))) if me.vertices else Vector()
    hi = Vector((max(v.co.x for v in me.vertices), max(v.co.y for v in me.vertices), max(v.co.z for v in me.vertices))) if me.vertices else Vector()
    d = {"nv": len(me.vertices), "nf": len(me.polygons), "tris": sum(len(p.vertices) - 2 for p in me.polygons),
         "quads": sum(1 for p in me.polygons if len(p.vertices) == 4),
         "area": sum(p.area for p in me.polygons), "volume": bm.calc_volume(signed=True), "lo": list(lo), "hi": list(hi),
         "base_nv": len(ob.data.vertices), "base_nf": len(ob.data.polygons),
         "base_tris": sum(len(p.vertices) - 2 for p in ob.data.polygons)}
    mods = [m.type for m in ob.modifiers]
    if mods and mods[0] in ('SHRINKWRAP', 'LATTICE'):
        d["co"] = [list(v.co) for v in me.vertices]
        d["rest"] = [list(v.co) for v in ob.data.vertices]
    if mods and mods[0] in ('DECIMATE', 'REMESH'):  # how far the result is from the input's surface, and back
        src = bmesh.new()
        src.from_mesh(ob.data)
        tree = BVHTree.FromBMesh(src)
        d["dev"] = max((tree.find_nearest(v.co)[3] or 0.0) for v in me.vertices) if me.vertices else 0.0
        tree2 = BVHTree.FromBMesh(bm)
        d["dev_back"] = max((tree2.find_nearest(v.co)[3] or 0.0) for v in ob.data.vertices) if me.vertices else 0.0
        src.free()
    bm.free()
    e.to_mesh_clear()
    ref[ob.name] = d

bpy.ops.wm.save_as_mainfile(filepath=os.path.join(out_dir, "mod_f2.blend"), compress=False)
with open(os.path.join(out_dir, "mod_f2.json"), "w") as f:
    json.dump(ref, f)
print("mod_f2: %d objects" % len(ref))

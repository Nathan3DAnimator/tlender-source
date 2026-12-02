# Mantaflow (Blender's Fluid, FLIP liquid) references for the Tlender liquid tests (tests/test_liquid.c):
#   blender -b --factory-startup --python tools/liquid_ref.py -- <out.txt> [resolution] [frames]
# Two scenes, each baked with the Fluid modifier's defaults except where noted:
#   dam: a 2 x 1 x 1 m tank (the domain, all walls), a 0.5 x 1 x 0.6 m column of water at -X (a Geometry flow);
#   quick: the default cube with Object > Quick Effects > Quick Liquid (Blender's own domain around it).
# Per frame the surface mesh's front (max x), mean height of its vertices, its volume, and the bake time of the scene.
# Output: one line per scene and frame: "<scene> <frame> <front> <zmean> <volume> <verts>", then "time <scene> <seconds>".
import bmesh
import bpy
import os
import sys
import tempfile
import time

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
out_path = argv[0] if argv else "liquid_ref.txt"
res = int(argv[1]) if len(argv) > 1 else 64
frames = int(argv[2]) if len(argv) > 2 else 48


def clear():
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete()


def box(name, center, size):
    bpy.ops.mesh.primitive_cube_add(size=1.0, location=center)
    o = bpy.context.active_object
    o.name = name
    o.scale = size
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    return o


HX = (0.25, 0.75, 1.25, 1.75)


# The surface's height at x (the highest vertex within 4 cm of x, |y - 0.5| < 0.3): the dam break's profile
def heights(xs):
    h = []
    for x0 in HX:
        zs = [p.z for p in xs if abs(p.x - x0) < 0.04 and abs(p.y - 0.5) < 0.3]
        h.append(max(zs) if zs else 0.0)
    return h


def mesh_stats(o, dg):
    ev = o.evaluated_get(dg)
    me = ev.to_mesh()
    n = len(me.vertices)
    if n == 0:
        ev.to_mesh_clear()
        return 0.0, 0.0, 0.0, 0, [0.0] * len(HX)
    mw = ev.matrix_world
    xs = [(mw @ v.co) for v in me.vertices]
    front = max(p.x for p in xs)
    zmean = sum(p.z for p in xs) / n
    bm = bmesh.new()
    bm.from_mesh(me)
    bm.transform(mw)
    vol = bm.calc_volume(signed=False)
    bm.free()
    ev.to_mesh_clear()
    return front, zmean, vol, n, heights(xs)


def bake(domain, cache):
    dm = domain.modifiers["Fluid"].domain_settings
    dm.cache_directory = cache
    dm.cache_type = "ALL"
    bpy.context.view_layer.objects.active = domain
    with bpy.context.temp_override(active_object=domain, object=domain):
        t0 = time.perf_counter()
        bpy.ops.fluid.bake_all()
        return time.perf_counter() - t0


lines = []
scene = bpy.context.scene
scene.frame_start = 1
scene.frame_end = frames

# --- dam break ---
clear()
dom = box("Domain", (1.0, 0.5, 0.5), (2.0, 1.0, 1.0))
col = box("Column", (0.25, 0.5, 0.3), (0.5, 1.0, 0.6))
m = dom.modifiers.new("Fluid", "FLUID")
m.fluid_type = "DOMAIN"
d = m.domain_settings
d.domain_type = "LIQUID"
d.resolution_max = res
d.use_mesh = True
d.cache_frame_start = 1
d.cache_frame_end = frames
f = col.modifiers.new("Fluid", "FLUID")
f.fluid_type = "FLOW"
f.flow_settings.flow_type = "LIQUID"
f.flow_settings.flow_behavior = "GEOMETRY"
col.hide_render = True
cache = tempfile.mkdtemp(prefix="tlender_liquid_ref_")
t = bake(dom, cache)
dg = bpy.context.evaluated_depsgraph_get()
for fr in range(1, frames + 1):
    scene.frame_set(fr)
    dg = bpy.context.evaluated_depsgraph_get()
    front, zm, vol, n, h = mesh_stats(dom, dg)
    lines.append("dam %d %.5f %.5f %.5f %d" % (fr, front, zm, vol, n))
    lines.append("damh %d %.5f %.5f %.5f %.5f" % (fr, h[0], h[1], h[2], h[3]))
lines.append("time dam %.3f" % t)
print("dam: %.2f s" % t)

# --- Quick Liquid on the default cube (the factory scene's: the operator wants its material) ---
bpy.ops.wm.read_factory_settings(use_empty=False)
scene = bpy.context.scene
scene.frame_start = 1
scene.frame_end = frames
cube = bpy.data.objects["Cube"]
bpy.ops.object.select_all(action="DESELECT")
bpy.context.view_layer.objects.active = cube
cube.select_set(True)
with bpy.context.temp_override(active_object=cube, selected_objects=[cube], selected_editable_objects=[cube]):
    bpy.ops.object.quick_liquid()
dom = [o for o in scene.objects if o.modifiers and o.modifiers[0].type == "FLUID" and o.modifiers[0].fluid_type == "DOMAIN"][0]
d = dom.modifiers[0].domain_settings
d.use_mesh = True  # Quick Liquid shows only the particles: the surface to measure
d.cache_frame_start = 1
d.cache_frame_end = frames
cache2 = tempfile.mkdtemp(prefix="tlender_liquid_quick_")
t = bake(dom, cache2)
lo = [min((dom.matrix_world @ v.co)[a] for v in dom.data.vertices) for a in range(3)]
hi = [max((dom.matrix_world @ v.co)[a] for v in dom.data.vertices) for a in range(3)]
lines.append("quickbox %.4f %.4f %.4f %.4f %.4f %.4f %d" % (lo[0], lo[1], lo[2], hi[0], hi[1], hi[2], d.resolution_max))
for fr in range(1, frames + 1):
    scene.frame_set(fr)
    dg = bpy.context.evaluated_depsgraph_get()
    front, zm, vol, n, h = mesh_stats(dom, dg)
    lines.append("quick %d %.5f %.5f %.5f %d" % (fr, front, zm, vol, n))
lines.append("time quick %.3f" % t)
print("quick: %.2f s" % t)

with open(out_path, "w") as fo:
    fo.write("# Mantaflow (Blender %s) dam break %d cells, %d frames; Quick Liquid; front zmean volume verts\n" %
             (bpy.app.version_string, res, frames))
    fo.write("\n".join(lines) + "\n")
print("wrote", out_path)

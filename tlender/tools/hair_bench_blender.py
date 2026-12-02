# The hair bench on Blender's side (tlender_tests bench-hair is Tlender's): the same surface (UV sphere 256 x 128,
# radius 1), about 2000 guides of 12 points (Generate Hair Curves) and millions of children by Blender's hair node
# groups (Interpolate Hair Curves with 4 guides, Clump, Hair Curves Noise, Frizz), timed per evaluation: once at rest
# and with the surface deforming every frame (a shape key that changes).
#   blender -b --factory-startup --python tools/hair_bench_blender.py -- 1 2 5      (millions of children)
import sys
import time

import bpy

counts = [float(a) for a in sys.argv[sys.argv.index("--") + 1:]] if "--" in sys.argv else [1.0, 2.0, 5.0]

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.mesh.primitive_uv_sphere_add(segments=256, ring_count=128, radius=1.0)
sphere = bpy.context.active_object
sphere.shape_key_add(name="Basis")
squash = sphere.shape_key_add(name="Squash")
for v, k in zip(sphere.data.vertices, squash.data):
    p = v.co
    k.co = (p.x * (1.0 + 0.3 * p.z), p.y, p.z * 0.85)
area = sum(f.area for f in sphere.data.polygons)

path = bpy.utils.system_resource('DATAFILES') + "/assets/nodes/procedural_hair_node_assets.blend"
names = ["Generate Hair Curves", "Interpolate Hair Curves", "Clump Hair Curves", "Hair Curves Noise", "Frizz Hair Curves"]
with bpy.data.libraries.load(path) as (src, dst):
    dst.node_groups = names
groups = {g.name: g for g in bpy.data.node_groups}


def inputs(group):
    return {it.name: it.identifier for it in group.interface.items_tree if getattr(it, "in_out", None) == "INPUT"}


cu = bpy.data.hair_curves.new("Hair")
cu.surface = sphere
cu.surface_uv_map = "UVMap"
ob = bpy.data.objects.new("Hair", cu)
bpy.context.scene.collection.objects.link(ob)
ob.parent = sphere


def add(group_name, values):
    m = ob.modifiers.new(group_name, "NODES")
    m.node_group = groups[group_name]
    ids = inputs(groups[group_name])
    for k, v in values.items():
        m[ids[k]] = v
    return m


add("Generate Hair Curves", {"Surface": sphere, "Hair Length": 0.2, "Control Points": 12, "Density": 2000.0 / area})
interp = add("Interpolate Hair Curves", {"Surface": sphere, "Interpolation Guides": 4, "Density": 1000.0})
add("Clump Hair Curves", {"Factor": 0.4})
add("Hair Curves Noise", {})
add("Frizz Hair Curves", {"Distance": 0.003})
dens_id = inputs(groups["Interpolate Hair Curves"])["Density"]
dg = bpy.context.evaluated_depsgraph_get()


def evaluate():
    t0 = time.perf_counter()
    bpy.context.view_layer.update()
    e = ob.evaluated_get(dg)
    n = len(e.data.curves)
    return time.perf_counter() - t0, n


for c in counts:
    interp[dens_id] = c * 1e6 / area
    ob.update_tag()
    t, n = evaluate()
    best = t
    for r in range(2):
        ob.update_tag()
        best = min(best, evaluate()[0])
    deformed = []
    for f in range(4):
        squash.value = 0.2 * (f + 1)
        sphere.data.update()
        deformed.append(evaluate()[0])
    print("%.1f M de fios (%d curvas): avaliação %.0f ms (primeira %.0f ms), superfície deformada %.0f ms/quadro"
          % (c, n, best * 1e3, t * 1e3, min(deformed) * 1e3))
    squash.value = 0.0

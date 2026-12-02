# Reference cloth simulations from Blender (tlender_tests cloth compares with them).
#   blender -b --factory-startup --python tools/cloth_ref.py -- tests/data/cloth/cloth_ref_v501.txt
# Each case: a header "case <name> <verts>" and "frame <f>" blocks of "x y z" per vertex (world space).
import bpy, bmesh, sys
from mathutils import Vector

out_path = sys.argv[sys.argv.index("--") + 1]
lines = []

def clear():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.frame_start = 1
    sc.frame_end = 250
    sc.render.fps = 24
    return sc

def grid(name, sx, sy, nx, ny, loc=(0, 0, 0), rot=(0, 0, 0)):
    bpy.ops.mesh.primitive_grid_add(x_subdivisions=nx, y_subdivisions=ny, size=1, location=loc, rotation=rot)
    ob = bpy.context.object
    ob.name = name
    ob.scale = (sx, sy, 1)
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    return ob

def pin_group(ob, pred):
    vg = ob.vertex_groups.new(name="pin")
    idx = [v.index for v in ob.data.vertices if pred(v.co)]
    vg.add(idx, 1.0, 'REPLACE')
    return vg

def cloth(ob, **kw):
    m = ob.modifiers.new("Cloth", 'CLOTH')
    for k, v in kw.items():
        setattr(m.settings, k, v)
    m.point_cache.frame_start = 1
    m.point_cache.frame_end = 250
    return m

def dump(name, ob, frames):
    sc = bpy.context.scene
    dg = bpy.context.evaluated_depsgraph_get()
    n = len(ob.data.vertices)
    lines.append("case %s %d" % (name, n))
    me0 = ob.data
    # topology: faces (vertex indices) so the test builds the same mesh
    lines.append("faces %d" % len(me0.polygons))
    for p in me0.polygons:
        lines.append(" ".join(str(v) for v in p.vertices))
    lines.append("rest")
    for v in me0.vertices:
        co = ob.matrix_world @ v.co
        lines.append("%.6f %.6f %.6f" % tuple(co))
    last = max(frames)
    for f in range(1, last + 1):
        sc.frame_set(f)
        if f in frames:
            dg = bpy.context.evaluated_depsgraph_get()
            ev = ob.evaluated_get(dg)
            me = ev.to_mesh()
            lines.append("frame %d" % f)
            for v in me.vertices:
                co = ob.matrix_world @ v.co
                lines.append("%.6f %.6f %.6f" % tuple(co))
            ev.to_mesh_clear()

# A: a 2 m cloth (32 x 32 vertices) falls 1 m onto a sphere of radius 0.6 with collision
clear()
bpy.ops.mesh.primitive_uv_sphere_add(radius=0.6, segments=48, ring_count=24, location=(0, 0, 0))
sph = bpy.context.object
bpy.ops.object.shade_smooth()
sph.modifiers.new("Collision", 'COLLISION')
ob = grid("Drape", 2, 2, 32, 32, loc=(0, 0, 1.0))
cloth(ob)
dump("drape_sphere", ob, [10, 20, 30, 40, 60, 90])
lines.append("sphere 0.6")

# B: the same cloth flat at z=0, pinned at its two corners of the edge y = +1
clear()
ob = grid("Pinned", 2, 2, 32, 32)
pin_group(ob, lambda c: c.y > 0.99 and abs(c.x) > 0.99)
cloth(ob, vertex_group_mass="pin")
dump("pinned_corners", ob, [10, 20, 40, 60, 90, 120])

# B2: the same, settled (air damping 5): the hanging shape at rest
clear()
ob = grid("Settled", 2, 2, 32, 32)
pin_group(ob, lambda c: c.y > 0.99 and abs(c.x) > 0.99)
cloth(ob, vertex_group_mass="pin", air_damping=5.0)
dump("pinned_settled", ob, [250])

# C: bending: a strip 2 x 0.25 m (40 x 5 quads) pinned at x = -1, flat; the tip sags by the bending stiffness
for b in (0.5, 5.0, 50.0, 500.0):
    clear()
    ob = grid("Strip", 2, 0.25, 41, 6)
    pin_group(ob, lambda c: c.x < -0.99)
    cloth(ob, vertex_group_mass="pin", bending_stiffness=b, quality=10)
    dump("strip_bend_%g" % b, ob, [60, 120])

# C2: stiff strips that hold (settled with air damping): the static sag by the bending stiffness
for b in (2000.0, 10000.0, 50000.0):
    clear()
    ob = grid("Strip", 2, 0.25, 41, 6)
    pin_group(ob, lambda c: c.x < -0.99)
    cloth(ob, vertex_group_mass="pin", bending_stiffness=b, quality=10, air_damping=10.0)
    dump("strip_hold_%g" % b, ob, [200])

# D: stretch: a strip 0.25 x 2 m hanging from its top edge; the length at rest by the tension stiffness
for t in (5.0, 15.0, 80.0):
    clear()
    ob = grid("Hang", 0.25, 2, 6, 41, rot=(1.5707963, 0, 0))
    pin_group(ob, lambda c: c.y > 0.99)
    cloth(ob, vertex_group_mass="pin", tension_stiffness=t, compression_stiffness=t, shear_stiffness=t, quality=10)
    dump("hang_tension_%g" % t, ob, [60, 120])

with open(out_path, "w") as f:
    f.write("\n".join(lines) + "\n")
print("wrote", out_path, len(lines), "lines")

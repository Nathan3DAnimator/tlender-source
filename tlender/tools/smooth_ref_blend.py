# Small .blend files for `tlender_tests smooth` (tests/test_smooth.c): a cylinder with Auto Smooth at 42 degrees and
# one marked sharp edge, the way the running Blender keeps it (4.0: on the mesh; 4.1+: the Smooth by Angle modifier).
#   blender -b --factory-startup --python tools/smooth_ref_blend.py -- tests/data/smooth/auto_smooth_<version>.blend
import bpy, math, sys
out = sys.argv[sys.argv.index("--") + 1]
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
bpy.ops.mesh.primitive_cylinder_add(vertices=16)
ob = bpy.context.object
me = ob.data
me.edges[0].use_edge_sharp = True
if bpy.app.version >= (4, 1, 0):
    bpy.ops.object.shade_auto_smooth(angle=math.radians(42.0))
else:
    bpy.ops.object.shade_smooth()
    me.use_auto_smooth = True
    me.auto_smooth_angle = math.radians(42.0)
bpy.ops.wm.save_as_mainfile(filepath=out, compress=True)  # zstd: the importer reads it
print("faces", len(me.polygons), "sharp", sum(1 for e in me.edges if e.use_edge_sharp))

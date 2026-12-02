# A liquid level set written by another program for the Tlender VDB import (tests/test_liquid.c): Blender's Mantaflow
# liquid cache in OpenVDB format (its "phi" grid, the surface's signed distance, as LiquiGen and Houdini export liquids).
#   blender -b --factory-startup --python tools/liquid_vdb_ref.py -- <out folder> [frame]
# The dam break of tools/liquid_ref.py at 32 cells, baked to `frame`; writes mantaflow_liquid_v<ver>.vdb (the data
# cache of that frame) and .txt: the grids of the file and the bounds and vertex count of Blender's own liquid mesh.
# With the openvdb module (5.1): also openvdb_torus_levelset.vdb, a torus level set made by OpenVDB from its polygons.
import bpy
import os
import shutil
import sys
import tempfile

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
out = argv[0] if argv else "."
frame = int(argv[1]) if len(argv) > 1 else 12
ver = "%d%02d" % (bpy.app.version[0], bpy.app.version[1])

bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete()


def box(name, center, size):
    bpy.ops.mesh.primitive_cube_add(size=1.0, location=center)
    o = bpy.context.active_object
    o.name = name
    o.scale = size
    bpy.ops.object.transform_apply(location=False, rotation=False, scale=True)
    return o


scene = bpy.context.scene
scene.frame_start, scene.frame_end = 1, frame
dom = box("Domain", (1.0, 0.5, 0.5), (2.0, 1.0, 1.0))
col = box("Column", (0.25, 0.5, 0.3), (0.5, 1.0, 0.6))
m = dom.modifiers.new("Fluid", "FLUID")
m.fluid_type = "DOMAIN"
d = m.domain_settings
d.domain_type = "LIQUID"
d.resolution_max = 32
d.use_mesh = True
d.cache_type = "ALL"
d.cache_data_format = "OPENVDB"
d.cache_frame_start, d.cache_frame_end = 1, frame
cache = tempfile.mkdtemp(prefix="tlender_liquid_vdb_")
d.cache_directory = cache
f = col.modifiers.new("Fluid", "FLUID")
f.fluid_type = "FLOW"
f.flow_settings.flow_type = "LIQUID"
f.flow_settings.flow_behavior = "GEOMETRY"
bpy.context.view_layer.objects.active = dom
with bpy.context.temp_override(active_object=dom, object=dom):
    bpy.ops.fluid.bake_all()
data = os.path.join(cache, "data")
files = sorted(x for x in os.listdir(data) if x.endswith(".vdb"))
src = [x for x in files if x.endswith("%04d.vdb" % frame)]
os.makedirs(out, exist_ok=True)
dst = os.path.join(out, "mantaflow_liquid_v%s.vdb" % ver)
shutil.copyfile(os.path.join(data, src[0]), dst)
scene.frame_set(frame)
ev = dom.evaluated_get(bpy.context.evaluated_depsgraph_get())
me = ev.to_mesh()
pts = [ev.matrix_world @ v.co for v in me.vertices]
lo = [min(p[a] for p in pts) for a in range(3)]
hi = [max(p[a] for p in pts) for a in range(3)]
lines = ["# Blender %s, Mantaflow dam break 32 cells, frame %d: %s" % (bpy.app.version_string, frame, src[0])]
try:
    import openvdb as vdb
    grids, meta = vdb.readAll(dst)
    for g in grids:
        lines.append("grid %s %s %s" % (g.name, g.valueTypeName, str(g.gridClass)))
except ImportError:
    pass
lines.append("mesh %d %.5f %.5f %.5f %.5f %.5f %.5f" % (len(pts), lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]))
ev.to_mesh_clear()
with open(os.path.join(out, "mantaflow_liquid_v%s.txt" % ver), "w", newline="\n") as fo:
    fo.write("\n".join(lines) + "\n")
shutil.rmtree(cache, ignore_errors=True)
print("wrote", dst, os.path.getsize(dst), "bytes")

# A torus (R 0.5, r 0.2, centre (0.3, -0.2, 0.4)) as a level set made by OpenVDB from its polygons: the import as a mesh
# is compared with the analytic volume 2 pi^2 R r^2 and the bounds.
try:
    import openvdb as vdb
    import numpy as np
    bpy.ops.mesh.primitive_torus_add(major_radius=0.5, minor_radius=0.2, major_segments=96, minor_segments=48, location=(0.3, -0.2, 0.4))
    t = bpy.context.active_object
    me = t.data
    pts = np.array([tuple(t.matrix_world @ v.co) for v in me.vertices], dtype=np.float32)
    quads = np.array([tuple(p.vertices) for p in me.polygons if len(p.vertices) == 4], dtype=np.int32)
    xf = vdb.createLinearTransform(voxelSize=0.02)
    g = vdb.FloatGrid.createLevelSetFromPolygons(pts, quads=quads, transform=xf, halfWidth=3.0)
    g.name = "surface"
    p = os.path.join(out, "openvdb_torus_levelset.vdb")
    vdb.write(p, grids=[g])
    print("wrote", p, os.path.getsize(p), "bytes")
except ImportError:
    print("no openvdb module: no torus")

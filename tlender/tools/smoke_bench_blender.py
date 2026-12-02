# Mantaflow's side of `tlender_tests bench-smoke` (tests/test_smoke.c): a fire in a 2 m cube domain of res^3 cells (the
# emitter a sphere of fuel at the bottom, Blender's Quick Smoke defaults otherwise), baked for `frames` frames.
#   blender -b --factory-startup --python tools/smoke_bench_blender.py -- <res> <frames> [<cache folder>]
# Prints the bake time per frame. The cache folder (default: a temp folder) is deleted afterwards.
import sys, os, time, shutil, tempfile
import bpy

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
res = int(argv[0]) if len(argv) > 0 else 256
frames = int(argv[1]) if len(argv) > 1 else 60
cache = argv[2] if len(argv) > 2 else tempfile.mkdtemp(prefix="tl_smoke_bench_")

bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
sc.frame_start, sc.frame_end = 1, frames + 1
bpy.ops.mesh.primitive_uv_sphere_add(radius=0.25, location=(0, 0, 0.35))
em = bpy.context.active_object
bpy.ops.mesh.primitive_cube_add(size=2.0, location=(0, 0, 1.0))
dom = bpy.context.active_object
m = dom.modifiers.new("Fluid", 'FLUID')
m.fluid_type = 'DOMAIN'
ds = m.domain_settings
ds.domain_type = 'GAS'
ds.resolution_max = res
ds.use_adaptive_domain = False
ds.cache_type = 'ALL'
ds.cache_directory = cache
ds.cache_frame_start = 1
ds.cache_frame_end = frames + 1
ds.use_noise = False
f = em.modifiers.new("Fluid", 'FLUID')
f.fluid_type = 'FLOW'
f.flow_settings.flow_type = 'FIRE'
f.flow_settings.flow_behavior = 'INFLOW'
f.flow_settings.fuel_amount = 2.0
bpy.context.view_layer.objects.active = dom
dom.select_set(True)
t0 = time.perf_counter()
with bpy.context.temp_override(object=dom, active_object=dom):
    bpy.ops.fluid.bake_data()
t = time.perf_counter() - t0
print("MANTAFLOW res %d, %d frames: %.1f ms/frame (%.2f frames/s), total %.1f s" % (res, frames + 1, t * 1000.0 / (frames + 1),
                                                                                  (frames + 1) / t, t))
shutil.rmtree(cache, ignore_errors=True)

# The Blender side of `tlender_tests bench-particles <millions> simple`: a cube emitter 2 m above the origin, N
# particles born between frames 1 and 10 with a 1000-frame life, Newtonian physics with the scene gravity only; times
# frame_set for frames 13..30 (the particles' steps, point cache in memory) and a jump back to frame 5 and on to 29.
#   blender -b --factory-startup --python tools/particles_bench_blender.py -- 1
import sys
import time

import bpy

millions = float(sys.argv[sys.argv.index("--") + 1]) if "--" in sys.argv else 1.0
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
bpy.ops.mesh.primitive_cube_add(location=(0, 0, 2))
ob = bpy.context.object
ob.modifiers.new("ParticleSystem", "PARTICLE_SYSTEM")
ps = ob.particle_systems[0].settings
ps.count = int(millions * 1e6)
ps.frame_start = 1
ps.frame_end = 10
ps.lifetime = 1000
ps.factor_random = 1.5
ps.display_method = "DOT"
ob.particle_systems[0].point_cache.frame_end = 250
scene.frame_set(1)
depsgraph = bpy.context.evaluated_depsgraph_get()
t0 = time.perf_counter()
for f in range(2, 13):
    scene.frame_set(f)
t1 = time.perf_counter()
for f in range(13, 31):
    scene.frame_set(f)
t2 = time.perf_counter()
scene.frame_set(5)
t3 = time.perf_counter()
scene.frame_set(29)
t4 = time.perf_counter()
print("blender %s: %.1f M particles" % (bpy.app.version_string, millions))
print("  frames 2-12: %.1f ms/frame" % ((t1 - t0) * 1000 / 11))
print("  frames 13-30: %.1f ms/frame" % ((t2 - t1) * 1000 / 18))
print("  back to 5: %.1f ms, on to 29: %.1f ms" % ((t3 - t2) * 1000, (t4 - t3) * 1000))

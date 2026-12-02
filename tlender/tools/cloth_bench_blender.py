# The Blender side of tlender_tests bench-cloth: a square cloth of N vertices (2 m) falling on a sphere of 0.6 m, Cloth
# with the defaults (quality 5), 24 fps; prints ms per frame (frames 12..48, the first ones fall freely), with and
# without self collision.
#   blender -b --factory-startup --python tools/cloth_bench_blender.py -- 10000 50000 100000
import bpy, sys, time, math

sizes = [int(a) for a in sys.argv[sys.argv.index("--") + 1:]] or [100000]
for n in sizes:
    for self_col in ((False, True) if n <= 20000 else (False,)):
        bpy.ops.wm.read_factory_settings(use_empty=True)
        side = int(math.sqrt(n))
        bpy.ops.mesh.primitive_grid_add(x_subdivisions=side - 1, y_subdivisions=side - 1, size=2.0, location=(0, 0, 1))
        cl = bpy.context.object
        md = cl.modifiers.new("Cloth", "CLOTH")
        md.collision_settings.use_self_collision = self_col
        md.point_cache.frame_end = 48
        bpy.ops.mesh.primitive_uv_sphere_add(radius=0.6, segments=64, ring_count=32)
        bpy.context.object.modifiers.new("Collision", "COLLISION")
        sc = bpy.context.scene
        sc.frame_start, sc.frame_end = 1, 48
        tot, cnt = 0.0, 0
        for f in range(1, 49):
            t0 = time.perf_counter()
            sc.frame_set(f)
            dt = time.perf_counter() - t0
            if f >= 12:
                tot += dt
                cnt += 1
        print("BENCH %d vértices%s: %.1f ms/quadro" % (len(cl.data.vertices), " + autocolisão" if self_col else "", 1000 * tot / cnt), flush=True)

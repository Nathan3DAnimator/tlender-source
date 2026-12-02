# The scene of `tlender_tests bench-rigid <n> stack|loose` in Blender (Bullet), timed frame by frame:
#   blender -b --factory-startup --python tools/rigid_bench_blender.py -- <n> stack|loose [frames]
# Boxes of 0.5 m (Box shape, 1 kg) falling into a pit of four walls (stack) or loose on a floor; default world (10
# substeps, 10 iterations), 24 fps.
import math
import sys
import time

import bpy
from mathutils import Quaternion, Vector

argv = sys.argv[sys.argv.index('--') + 1:]
n = int(argv[0]) if argv else 10000
kind = argv[1] if len(argv) > 1 else 'stack'
frames = int(argv[2]) if len(argv) > 2 else 120
loose = kind == 'loose'

bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
sc.frame_start, sc.frame_end = 1, frames + 1


def box_mesh(name, hx, hy, hz):
    bpy.ops.mesh.primitive_cube_add(size=2)
    o = bpy.context.object
    m = o.data
    m.name = name
    for v in m.vertices:
        v.co = Vector((v.co.x * hx, v.co.y * hy, v.co.z * hz))
    bpy.data.objects.remove(o)
    return m


def add(name, mesh, loc, rot=None):
    o = bpy.data.objects.new(name, mesh)
    o.location = loc
    if rot:
        o.rotation_mode = 'QUATERNION'
        o.rotation_quaternion = rot
    sc.collection.objects.link(o)
    return o


ground = add('Ground', box_mesh('G', 200, 200, 0.5), (0, 0, -0.5))
statics = [ground]
side = int(math.ceil(math.sqrt(n / (1.0 if loose else 10.0))))
pit = side * 0.5 * 0.5 + 0.6
if not loose:
    wm, wm2 = box_mesh('W', 0.5, 20, 20), box_mesh('W2', 20, 0.5, 20)
    statics += [add('W0', wm, (-pit - 0.5, 0, 10)), add('W1', wm, (pit + 0.5, 0, 10)),
                add('W2', wm2, (0, -pit - 0.5, 10)), add('W3', wm2, (0, pit + 0.5, 10))]
bm = box_mesh('B', 0.25, 0.25, 0.25)
bodies = []
sp = 1.5 if loose else 0.55
for i in range(n):
    layer, r = divmod(i, side * side)
    p = (((r % side) - 0.5 * side) * sp, ((r // side) - 0.5 * side) * sp,
         0.3 + layer * (2.0 if loose else 0.6) + (1.0 if loose else 0.0))
    q = Quaternion(Vector((0.3, 1.0, 0.2)).normalized(), 0.13 * (i % 7))
    bodies.append(add('Box%05d' % i, bm, p, q))

t0 = time.perf_counter()
for objs, kind_rb in ((statics, 'PASSIVE'), (bodies, 'ACTIVE')):
    bpy.ops.object.select_all(action='DESELECT')
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    bpy.ops.rigidbody.objects_add(type=kind_rb)
for o in statics + bodies:
    o.rigid_body.collision_shape = 'BOX'
w = sc.rigidbody_world
w.point_cache.frame_start, w.point_cache.frame_end = 1, frames + 1
print('setup %.1f s' % (time.perf_counter() - t0))

sc.frame_set(1)
times = []
for f in range(2, frames + 2):
    t = time.perf_counter()
    sc.frame_set(f)
    times.append((time.perf_counter() - t) * 1000.0)
    if f % 24 == 0:
        print('frame %d: %.1f ms' % (f, times[-1]), flush=True)
print('BLENDER bench %s: %d bodies, %d frames: mean %.2f ms/frame, worst %.2f ms' %
      (kind, n, frames, sum(times) / len(times), max(times)))

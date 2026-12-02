# References of the mesh maps (tests/test_meshmaps.c) from Cycles' bake, written as text (one line per pixel, bottom
# row first, as Tlender's images):
#   normal.txt  the relief of test_mm_relief (z = 0.01 sin(2 pi x) cos(2 pi y) on [-0.1, 2.1]^2, 200 x 200 quads, smooth)
#               baked onto the flat 2 x 2 plane on [0, 2]^2 (UV = xy / 2), 64 x 64, Selected to Active, tangent space
#   ao.txt      the floor beside the tall wall of test_mm_ao_corner (the low poly alone), 64 x 64, AO with 1024 samples
#
#   blender -b --factory-startup --python tools/meshmaps_ref.py -- tests/data/meshmaps
import math
import os
import sys

import bpy
import bmesh

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
out_dir = argv[0] if argv else "tests/data/meshmaps"
os.makedirs(out_dir, exist_ok=True)
SIZE = 64


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    return scene


def grid(name, n, x0, size, height, uv_rect=(0.0, 0.0, 1.0, 1.0)):
    me = bpy.data.meshes.new(name)
    bm = bmesh.new()
    verts = []
    for j in range(n + 1):
        for i in range(n + 1):
            x, y = x0 + size * i / n, x0 + size * j / n
            verts.append(bm.verts.new((x, y, height(x, y) if height else 0.0)))
    uv = bm.loops.layers.uv.new("UVMap")
    u0, v0, u1, v1 = uv_rect
    for j in range(n):
        for i in range(n):
            a = j * (n + 1) + i
            f = bm.faces.new((verts[a], verts[a + 1], verts[a + n + 2], verts[a + n + 1]))
            for loop, (ci, cj) in zip(f.loops, ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1))):
                loop[uv].uv = (u0 + (u1 - u0) * ci / n, v0 + (v1 - v0) * cj / n)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    return ob


def bake_target(ob, name):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    img = bpy.data.images.new(name, SIZE, SIZE, float_buffer=True)
    img.colorspace_settings.name = "Non-Color"
    tex = mat.node_tree.nodes.new("ShaderNodeTexImage")
    tex.image = img
    mat.node_tree.nodes.active = tex
    ob.data.materials.append(mat)
    return img


def write(img, path, channels):
    px = list(img.pixels)
    with open(path, "w") as f:
        f.write(f"{SIZE} {SIZE} {channels}\n")
        for k in range(SIZE * SIZE):
            f.write(" ".join(f"{px[k * 4 + c]:.6f}" for c in range(channels)) + "\n")


# Normal: high relief over the low plane
scene = reset()
low = grid("Low", 2, 0.0, 2.0, None, (0.0, 0.0, 1.0, 1.0))
high = grid("High", 200, -0.1, 2.2, lambda x, y: 0.01 * math.sin(2 * math.pi * x) * math.cos(2 * math.pi * y))
for p in high.data.polygons:
    p.use_smooth = True
img = bake_target(low, "normal")
scene.cycles.samples = 16
bake = scene.render.bake
bake.use_selected_to_active = True
bake.cage_extrusion = 0.01 * math.sqrt(8.0)
bake.max_ray_distance = 0.02 * math.sqrt(8.0)
bake.margin = 0
bpy.ops.object.select_all(action="DESELECT")
high.select_set(True)
low.select_set(True)
bpy.context.view_layer.objects.active = low
bpy.ops.object.bake(type="NORMAL", normal_space="TANGENT")
write(img, os.path.join(out_dir, "normal.txt"), 3)

# AO: the floor beside the wall (one mesh, its own occluder)
scene = reset()
me = bpy.data.meshes.new("Canto")
bm = bmesh.new()
f0, f1, f2, f3 = (bm.verts.new(p) for p in ((0, -50, 0), (1, -50, 0), (1, 50, 0), (0, 50, 0)))
w0, w1 = bm.verts.new((0, -50, 100)), bm.verts.new((0, 50, 100))
uv = bm.loops.layers.uv.new("UVMap")
fa = bm.faces.new((f0, f1, f2, f3))
for loop, c in zip(fa.loops, ((0, 0), (0.45, 0), (0.45, 1), (0, 1))):
    loop[uv].uv = c
fb = bm.faces.new((f0, f3, w1, w0))
for loop, c in zip(fb.loops, ((0.55, 0), (1, 0), (1, 1), (0.55, 1))):
    loop[uv].uv = c
bm.to_mesh(me)
bm.free()
ob = bpy.data.objects.new("Canto", me)
scene.collection.objects.link(ob)
img = bake_target(ob, "ao")
scene.cycles.samples = 1024
scene.world = bpy.data.worlds.new("W")
scene.world.light_settings.distance = 1e6
scene.render.bake.use_selected_to_active = False
scene.render.bake.margin = 0
bpy.context.view_layer.objects.active = ob
ob.select_set(True)
bpy.ops.object.bake(type="AO")
write(img, os.path.join(out_dir, "ao.txt"), 1)
print("meshmaps_ref: ok")

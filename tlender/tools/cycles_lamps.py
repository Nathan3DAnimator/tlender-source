# Brightness of Blender's sun, spot and area lights in Cycles, for the scenes of test_lamps
# (tests/test_shading.c): a diffuse plane of albedo 0.5 under one light, direct light only, seen from
# above through an orthographic camera 10 cm wide. Run with:
#   blender -b --factory-startup --python tools/cycles_lamps.py
import math
import os
import tempfile

import bpy


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.engine = 'CYCLES'
    sc.cycles.device = 'CPU'
    sc.cycles.samples = 256
    sc.cycles.use_denoising = False
    sc.cycles.use_adaptive_sampling = False
    sc.cycles.max_bounces = 0
    sc.view_settings.view_transform = 'Standard'
    sc.render.resolution_x = sc.render.resolution_y = 8
    sc.render.resolution_percentage = 100
    world = bpy.data.worlds.new("World")
    world.use_nodes = True
    world.node_tree.nodes["Background"].inputs[0].default_value = (0, 0, 0, 1)
    sc.world = world

    bpy.ops.mesh.primitive_plane_add(size=2)
    plane = bpy.context.object
    plane.scale = (50, 50, 1)
    mat = bpy.data.materials.new("Difuso")
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    dif = nt.nodes.new("ShaderNodeBsdfDiffuse")
    dif.inputs["Color"].default_value = (0.5, 0.5, 0.5, 1)
    nt.links.new(dif.outputs[0], out.inputs[0])
    plane.data.materials.append(mat)
    camera_at(0.0)


def camera_at(x):
    sc = bpy.context.scene
    if sc.camera is None:
        cam = bpy.data.objects.new("Camera", bpy.data.cameras.new("Camera"))
        sc.collection.objects.link(cam)
        sc.camera = cam
    cam = sc.camera
    cam.data.type = 'ORTHO'
    cam.data.ortho_scale = 0.1
    cam.location = (x, 0, 0.5)
    cam.rotation_euler = (0, 0, 0)


def add_light(kind, loc):
    data = bpy.data.lights.new(kind.title(), kind)
    ob = bpy.data.objects.new(kind.title(), data)
    bpy.context.scene.collection.objects.link(ob)
    ob.location = loc
    return ob


def mean():
    path = os.path.join(tempfile.gettempdir(), "tlender_cycles_lamps.exr")
    sc = bpy.context.scene
    sc.render.image_settings.file_format = 'OPEN_EXR'
    sc.render.image_settings.color_depth = '32'
    sc.render.filepath = path
    bpy.ops.render.render(write_still=True)
    img = bpy.data.images.load(path, check_existing=False)
    px = list(img.pixels)
    bpy.data.images.remove(img)
    n = len(px) // 4
    return sum(px[i * 4] + px[i * 4 + 1] + px[i * 4 + 2] for i in range(n)) / (3 * n)


def corner_factor(a, b, h):
    x, y = a / h, b / h
    sx, sy = math.sqrt(1 + x * x), math.sqrt(1 + y * y)
    return (x / sx * math.atan(y / sx) + y / sy * math.atan(x / sy)) / (2 * math.pi)


rows = []
k = 0.5 / math.pi

reset()
sun = add_light('SUN', (3, -2, 5))
sun.data.energy = 2.0
rows.append(("sol de intensidade 2, de cima", mean(), k * 2))
sun.rotation_euler.x = math.radians(60)
rows.append(("sol a 60 graus", mean(), k * 1))
sun.rotation_euler.x = 0
sun.data.angle = math.radians(40)
rows.append(("sol de 40 graus de diâmetro", mean(), k * 2))

reset()
spot = add_light('SPOT', (0, 0, 2))
spot.data.energy = 1000
spot.data.shadow_soft_size = 0
spot.data.spot_size = math.radians(45)
spot.data.spot_blend = 0.15
rows.append(("holofote de 1000 W a 2 m, no eixo", mean(), k * 1000 / (4 * math.pi * 4)))
camera_at(1.5)
rows.append(("holofote fora do cone", mean(), 0.0))
camera_at(0.0)
spot.data.shadow_soft_size = 0.1
rows.append(("holofote com raio 0,1 m", mean(), k * 1000 / (4 * math.pi * 4)))

reset()
area = add_light('AREA', (0, 0, 1))
area.data.energy = 100
area.data.shape = 'SQUARE'
area.data.size = 1
rows.append(("área quadrada de 1 m, 100 W, a 1 m", mean(), k * 100 * 4 * corner_factor(0.5, 0.5, 1)))
area.data.shape = 'RECTANGLE'
area.data.size_y = 0.25
rows.append(("área retangular 1 x 0,25 m", mean(), k * 100 / 0.25 * 4 * corner_factor(0.5, 0.125, 1)))
area.data.shape = 'DISK'
rows.append(("área em disco de 1 m", mean(), k * 100 / (math.pi * 0.25) * 0.2))
area.rotation_euler.x = math.pi
rows.append(("área virada para cima", mean(), 0.0))

print("\nCycles (Blender %s), média da imagem:" % bpy.app.version_string)
for name, got, expected in rows:
    print("  %-38s Cycles %.4f   analítico %.4f" % (name, got, expected))

# Cycles references of the thin film of the Principled BSDF (A4, tests/test_thinfilm.c): what an orthographic camera
# 10 cm wide sees on a plane with a thin film under a white World, with a black floor below (what crosses the plane is
# lost), from above (the reflection: the film's Fresnel) and from below (what the film lets through), at a few angles
# from the normal; and a soap bubble (a sphere of IOR 1 with a film) seen from above. Writes one line per case,
# "name@angle r g b" (the mean linear color), to the file given after "--":
#   blender -b --factory-startup --python tools/cycles_thinfilm.py -- tests/data/thinfilm/cycles_thinfilm.txt
import math
import os
import sys
import tempfile

import bpy


def reset(bounces=8):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.engine = 'CYCLES'
    sc.cycles.device = 'CPU'
    sc.cycles.samples = 256
    sc.cycles.use_denoising = False
    sc.cycles.use_adaptive_sampling = False
    sc.cycles.max_bounces = bounces
    sc.cycles.diffuse_bounces = bounces
    sc.cycles.glossy_bounces = bounces
    sc.cycles.transmission_bounces = bounces
    sc.cycles.transparent_max_bounces = bounces
    sc.cycles.sample_clamp_direct = 0.0
    sc.cycles.sample_clamp_indirect = 0.0
    sc.cycles.blur_glossy = 0.0
    sc.cycles.caustics_reflective = True
    sc.cycles.caustics_refractive = True
    sc.cycles.light_sampling_threshold = 0.0
    sc.view_settings.view_transform = 'Standard'
    sc.render.resolution_x = sc.render.resolution_y = 8
    sc.render.resolution_percentage = 100
    world = bpy.data.worlds.new("World")
    world.use_nodes = True
    world.node_tree.nodes["Background"].inputs[0].default_value = (1, 1, 1, 1)
    world.node_tree.nodes["Background"].inputs[1].default_value = 1.0
    sc.world = world
    # the black floor
    bpy.ops.mesh.primitive_plane_add(size=2, location=(0, 0, -1))
    floor = bpy.context.object
    floor.scale = (500, 500, 1)
    mat = bpy.data.materials.new("Preto")
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    dif = nt.nodes.new("ShaderNodeBsdfDiffuse")
    dif.inputs["Color"].default_value = (0, 0, 0, 1)
    nt.links.new(dif.outputs[0], out.inputs[0])
    floor.data.materials.append(mat)


def film_material(kind, thickness, film_ior):
    mat = bpy.data.materials.new("Filme")
    mat.use_nodes = True
    p = mat.node_tree.nodes["Principled BSDF"]
    p.inputs["Roughness"].default_value = 0.0
    p.inputs["Thin Film Thickness"].default_value = thickness
    p.inputs["Thin Film IOR"].default_value = film_ior
    if kind == "opaque":  # the specular layer over a black base
        p.inputs["Base Color"].default_value = (0, 0, 0, 1)
        p.inputs["IOR"].default_value = 1.5
    elif kind == "glass":
        p.inputs["Base Color"].default_value = (1, 1, 1, 1)
        p.inputs["Transmission Weight"].default_value = 1.0
        p.inputs["IOR"].default_value = 1.5
    elif kind == "bubble":
        p.inputs["Base Color"].default_value = (1, 1, 1, 1)
        p.inputs["Transmission Weight"].default_value = 1.0
        p.inputs["IOR"].default_value = 1.0
    elif kind == "metal":
        p.inputs["Base Color"].default_value = (0.8, 0.8, 0.8, 1)
        p.inputs["Metallic"].default_value = 1.0
    return mat


def camera(angle_deg, below, half=0.05, dist=0.5, target=(0, 0, 0)):
    sc = bpy.context.scene
    cam = bpy.data.objects.new("Camera", bpy.data.cameras.new("Camera"))
    sc.collection.objects.link(cam)
    sc.camera = cam
    cam.data.type = 'ORTHO'
    cam.data.ortho_scale = half * 2.0
    cam.data.clip_start = 0.001
    a = math.radians(angle_deg)
    if below:
        cam.location = (target[0] + math.sin(a) * dist, target[1], target[2] - math.cos(a) * dist)
        cam.rotation_euler = (0, math.pi - a, 0)
    else:
        cam.location = (target[0] + math.sin(a) * dist, target[1], target[2] + math.cos(a) * dist)
        cam.rotation_euler = (0, a, 0)


def mean_rgb():
    path = os.path.join(tempfile.gettempdir(), "tlender_cycles_thinfilm.exr")
    sc = bpy.context.scene
    sc.render.image_settings.file_format = 'OPEN_EXR'
    sc.render.image_settings.color_depth = '32'
    sc.render.filepath = path
    bpy.ops.render.render(write_still=True)
    img = bpy.data.images.load(path, check_existing=False)
    px = list(img.pixels)
    bpy.data.images.remove(img)
    n = len(px) // 4
    return [sum(px[i * 4 + c] for i in range(n)) / n for c in range(3)]


LINES = []


def record(name, angle):
    rgb = mean_rgb()
    LINES.append("%s@%g %.6f %.6f %.6f" % (name, angle, rgb[0], rgb[1], rgb[2]))
    print(LINES[-1])


def plane_case(kind, thickness, film_ior, angle, below=False):
    reset()
    bpy.ops.mesh.primitive_plane_add(size=2, location=(0, 0, 0))
    plane = bpy.context.object
    plane.scale = (50, 50, 1)
    plane.data.materials.append(film_material(kind, thickness, film_ior))
    camera(angle, below)
    record("film_%s%s_t%d_n%g" % (kind, "_below" if below else "", thickness, film_ior), angle)


def main():
    out_path = sys.argv[sys.argv.index("--") + 1]
    for kind in ("opaque", "glass", "bubble"):
        for thickness in (0, 150, 300, 450, 600):
            for angle in (0, 45, 70):
                plane_case(kind, thickness, 1.33, angle)
    for angle in (0, 45, 70):
        plane_case("glass", 400, 1.8, angle)
        plane_case("bubble", 400, 1.8, angle)
        plane_case("bubble", 300, 1.33, angle, below=True)
        plane_case("glass", 300, 1.33, angle, below=True)
        plane_case("metal", 0, 1.33, angle)
        plane_case("metal", 300, 1.33, angle)
    # the soap bubble: a sphere of IOR 1 with a film, seen from above over the black floor
    for thickness in (300, 500):
        reset(12)
        bpy.context.scene.cycles.samples = 256
        bpy.context.scene.render.resolution_x = bpy.context.scene.render.resolution_y = 64
        bpy.ops.mesh.primitive_uv_sphere_add(segments=64, ring_count=32, radius=1.0, location=(0, 0, 1.5))
        sph = bpy.context.object
        bpy.ops.object.shade_smooth()
        sph.data.materials.append(film_material("bubble", thickness, 1.33))
        camera(0, False, half=1.25, dist=2.5, target=(0, 0, 1.5))
        record("bubble_sphere_t%d" % thickness, 0)

    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w") as f:
        f.write("# Cycles %s, tools/cycles_thinfilm.py\n" % bpy.app.version_string)
        f.write("\n".join(LINES) + "\n")
    print("wrote", out_path)


main()

# Cycles references of the Lighting session (tests/test_lighting.c): what a diffuse plane of albedo 0.5 receives
# from one light with the light settings Tlender added (temperature, exposure, spread, normalize, IES, light and
# shadow linking), direct light only, seen from above through an orthographic camera 10 cm wide. Writes one line per
# case, "name r g b" (the mean linear color), to the file given after "--":
#   blender -b --factory-startup --python tools/cycles_lighting.py -- tests/data/lighting/cycles_lighting.txt
import math
import os
import sys
import tempfile

import bpy

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, "..", "tests", "data", "lighting")


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.engine = 'CYCLES'
    sc.cycles.device = 'CPU'
    sc.cycles.samples = 1024
    sc.cycles.use_denoising = False
    sc.cycles.use_adaptive_sampling = False
    sc.cycles.max_bounces = 0
    sc.cycles.light_sampling_threshold = 0.0
    sc.view_settings.view_transform = 'Standard'
    sc.render.resolution_x = sc.render.resolution_y = 8
    sc.render.resolution_percentage = 100
    world = bpy.data.worlds.new("World")
    world.use_nodes = True
    world.node_tree.nodes["Background"].inputs[0].default_value = (0, 0, 0, 1)
    sc.world = world
    plane = add_plane("Plane", (0, 0, 0), 50)
    return plane


def add_plane(name, loc, scale):
    bpy.ops.mesh.primitive_plane_add(size=2, location=loc)
    plane = bpy.context.object
    plane.name = name
    plane.scale = (scale, scale, 1)
    mat = bpy.data.materials.get("Difuso")
    if mat is None:
        mat = bpy.data.materials.new("Difuso")
        mat.use_nodes = True
        nt = mat.node_tree
        nt.nodes.clear()
        out = nt.nodes.new("ShaderNodeOutputMaterial")
        dif = nt.nodes.new("ShaderNodeBsdfDiffuse")
        dif.inputs["Color"].default_value = (0.5, 0.5, 0.5, 1)
        nt.links.new(dif.outputs[0], out.inputs[0])
    plane.data.materials.append(mat)
    return plane


def camera_at(x, y=0.0):
    sc = bpy.context.scene
    if sc.camera is None:
        cam = bpy.data.objects.new("Camera", bpy.data.cameras.new("Camera"))
        sc.collection.objects.link(cam)
        sc.camera = cam
    cam = sc.camera
    cam.data.type = 'ORTHO'
    cam.data.ortho_scale = 0.1
    cam.location = (x, y, 0.5)
    cam.rotation_euler = (0, 0, 0)


def add_light(kind, loc, energy=1000.0):
    data = bpy.data.lights.new(kind.title(), kind)
    data.energy = energy
    if kind in ('POINT', 'SPOT'):
        data.shadow_soft_size = 0.0
    ob = bpy.data.objects.new(kind.title(), data)
    bpy.context.scene.collection.objects.link(ob)
    ob.location = loc
    return ob


def mean_rgb():
    path = os.path.join(tempfile.gettempdir(), "tlender_cycles_lighting.exr")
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


def record(name, xs=(0.0,)):
    for x in xs:
        camera_at(x)
        r, g, b = mean_rgb()
        LINES.append("%s@%g %.7g %.7g %.7g" % (name, x, r, g, b))
        print(LINES[-1])


def ies_light(path, loc):
    ob = add_light('POINT', loc, 1000.0)
    data = ob.data
    data.use_nodes = True
    nt = data.node_tree
    em = nt.nodes["Emission"]
    ies = nt.nodes.new("ShaderNodeTexIES")
    ies.mode = 'EXTERNAL'
    ies.filepath = path
    nt.links.new(ies.outputs[0], em.inputs["Strength"])
    return ob


def main():
    out_path = sys.argv[sys.argv.index("--") + 1] if "--" in sys.argv else os.path.join(DATA, "cycles_lighting.txt")

    # Temperature (Blender 4.5+: color x the blackbody's, luminance 1) and exposure (power x 2^exposure)
    reset()
    l = add_light('POINT', (0, 0, 2))
    l.data.use_temperature = True
    l.data.temperature = 3000
    record("temperature3000")
    l.data.temperature = 9000
    l.data.color = (0.5, 1.0, 1.0)
    record("temperature9000_color")
    l.data.use_temperature = False
    l.data.color = (1, 1, 1)
    l.data.exposure = 1.5
    record("exposure1.5")

    # Area spread: a 1 m square 1 m above, the plane under its center and beside it
    for deg in (180, 120, 90, 60, 30, 10):
        reset()
        l = add_light('AREA', (0, 0, 1), 100.0)
        l.data.size = 1.0
        l.data.spread = math.radians(deg)
        record("spread%d" % deg, (0.0, 0.4, 0.8, 1.5))
    # Normalize off: a 2 m square emits P / pi per m^2 (not P / (pi A)); a point of radius 0.2 likewise
    reset()
    l = add_light('AREA', (0, 0, 1), 100.0)
    l.data.size = 2.0
    l.data.normalize = False
    record("area_unnormalized", (0.0, 1.5))
    reset()
    l = add_light('POINT', (0, 0, 2), 100.0)
    l.data.shadow_soft_size = 0.2
    l.data.normalize = False
    record("point_unnormalized")

    # IES profiles (Cycles' IES Texture into the Emission strength of a point light)
    for name in ("sym", "quad"):
        reset()
        ies_light(os.path.join(DATA, name + ".ies"), (0, 0, 2))
        record("ies_" + name, (0.0, 0.7, 1.4, 2.5, 4.0))
        if name == "quad":
            for y in (0.7, 1.4):
                camera_at(0.5, y)
                r, g, b = mean_rgb()
                LINES.append("ies_quad_y%g@0.5 %.7g %.7g %.7g" % (y, r, g, b))
                print(LINES[-1])

    # Light linking: the receiver collection holds another plane: the floor is not lit (Include), then everything
    # but that plane is (Exclude); the shadow linking's blocker collection: a cube over the floor that casts no shadow
    reset()
    l = add_light('POINT', (0, 0, 2), 1000.0)
    other = add_plane("Other", (10, 10, -5), 1)
    rc = bpy.data.collections.new("Receivers")
    bpy.context.scene.collection.children.link(rc)
    rc.objects.link(other)
    l.light_linking.receiver_collection = rc
    record("link_include_other")
    for co in rc.collection_objects:
        co.light_linking.link_state = 'EXCLUDE'
    record("link_exclude_other")
    rc.objects.link(bpy.data.objects["Plane"])
    for co in rc.collection_objects:
        co.light_linking.link_state = 'EXCLUDE'
    record("link_exclude_floor")
    reset()
    l = add_light('POINT', (0, 0, 2), 1000.0)
    bpy.ops.mesh.primitive_cube_add(size=0.5, location=(0, 0, 1))
    cube = bpy.context.object
    record("shadow_blocked")
    bc = bpy.data.collections.new("Blockers")
    bpy.context.scene.collection.children.link(bc)
    bc.objects.link(cube)
    l.light_linking.blocker_collection = bc
    for co in bc.collection_objects:
        co.light_linking.link_state = 'EXCLUDE'
    record("shadow_unblocked")
    l.data.use_shadow = False
    l.light_linking.blocker_collection = None
    record("shadow_off")

    with open(out_path, "w") as f:
        f.write("# Cycles %s, tools/cycles_lighting.py\n" % bpy.app.version_string)
        f.write("\n".join(LINES) + "\n")
    print("wrote", out_path)


main()

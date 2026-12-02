# Reference values of Blender's Sky Texture for tests/test_sky.c: the World is a Sky Texture, and a perspective camera of
# a very narrow field of view (2 x 2 pixels) looks along each test direction; the mean of its pixels is the sky's
# radiance there (Cycles, linear). The sun disc cases look at the sun's center.
#   blender -b --factory-startup --python tools/cycles_sky.py -- tests/data/sky/cycles_sky.txt
import bpy, sys, math, os, mathutils

out = sys.argv[sys.argv.index("--") + 1]
CASES = [
    # name, type, elevation (deg), rotation (deg), altitude, air, aerosol, ozone, disc
    ("single_15", "SINGLE_SCATTERING", 15, 0, 100, 1, 1, 1, False),
    ("single_2", "SINGLE_SCATTERING", 2, 30, 100, 1, 1, 1, False),
    ("single_60", "SINGLE_SCATTERING", 60, 40, 100, 1, 1, 1, False),
    ("single_dense", "SINGLE_SCATTERING", 15, 0, 3000, 2, 3, 0.5, False),
    ("multi_15", "MULTIPLE_SCATTERING", 15, 0, 100, 1, 1, 1, False),
    ("multi_2", "MULTIPLE_SCATTERING", 2, 30, 100, 1, 1, 1, False),
    ("multi_60", "MULTIPLE_SCATTERING", 60, 40, 100, 1, 1, 1, False),
    ("single_disc", "SINGLE_SCATTERING", 30, 20, 100, 1, 1, 1, True),
    ("multi_disc", "MULTIPLE_SCATTERING", 8, 0, 100, 1, 1, 1, True),
]
ELEV = [1, 5, 15, 30, 60, 89]
AZ = [0, 90, 180]

scene = bpy.context.scene
scene.render.engine = 'CYCLES'
scene.cycles.device = 'CPU'
scene.cycles.samples = 64
scene.cycles.use_denoising = False
scene.cycles.pixel_filter_type = 'BOX'
scene.cycles.filter_width = 1.0
scene.render.resolution_x = 2
scene.render.resolution_y = 2
scene.render.resolution_percentage = 100
scene.view_settings.view_transform = 'Standard'
scene.render.image_settings.file_format = 'OPEN_EXR'
scene.render.image_settings.color_depth = '32'
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
cam_data = bpy.data.cameras.new("C")
cam_data.sensor_fit = 'HORIZONTAL'
cam = bpy.data.objects.new("C", cam_data)
scene.collection.objects.link(cam)
scene.camera = cam
world = bpy.data.worlds.new("W")
scene.world = world
world.use_nodes = True
nt = world.node_tree
nt.nodes.clear()
sky = nt.nodes.new("ShaderNodeTexSky")
bg = nt.nodes.new("ShaderNodeBackground")
wo = nt.nodes.new("ShaderNodeOutputWorld")
nt.links.new(sky.outputs[0], bg.inputs[0])
nt.links.new(bg.outputs[0], wo.inputs[0])
tmp = os.path.join(os.path.dirname(os.path.abspath(out)), "_sky_tmp.exr")

def look(d, lens):
    cam_data.lens = lens
    cam.rotation_mode = 'QUATERNION'
    cam.rotation_quaternion = mathutils.Vector(d).to_track_quat('-Z', 'Y')
    scene.render.filepath = tmp
    bpy.ops.render.render(write_still=True)
    img = bpy.data.images.load(tmp, check_existing=False)
    px = list(img.pixels)
    n = len(px) // 4
    rgb = [sum(px[i * 4 + c] for i in range(n)) / n for c in range(3)]
    bpy.data.images.remove(img)
    return rgb

def sdir(elev, rot):
    e, r = math.radians(elev), math.pi / 2 - math.radians(rot)
    return (math.cos(e) * math.cos(r), math.cos(e) * math.sin(r), math.sin(e))

with open(out, "w") as f:
    for (name, typ, el, rot, alt, air, aer, oz, disc) in CASES:
        sky.sky_type = typ
        sky.sun_elevation = math.radians(el)
        sky.sun_rotation = math.radians(rot)
        sky.altitude = alt
        sky.air_density = air
        sky.aerosol_density = aer
        sky.ozone_density = oz
        sky.sun_disc = disc
        sky.sun_size = math.radians(0.545)
        sky.sun_intensity = 1.0
        f.write("case %s %s %g %g %g %g %g %g %d\n" % (name, typ, el, rot, alt, air, aer, oz, int(disc)))
        sun_az = math.atan2(sdir(el, rot)[1], sdir(el, rot)[0])
        dirs = []
        if disc:
            dirs.append(sdir(el, rot))
        else:
            for e in ELEV:
                for a in AZ:
                    az = sun_az + math.radians(a)
                    dirs.append((math.cos(math.radians(e)) * math.cos(az), math.cos(math.radians(e)) * math.sin(az), math.sin(math.radians(e))))
            for e in (-5, -20):
                az = sun_az + math.radians(90)
                dirs.append((math.cos(math.radians(e)) * math.cos(az), math.cos(math.radians(e)) * math.sin(az), math.sin(math.radians(e))))
        for d in dirs:
            rgb = look(d, 20000.0 if disc else 3000.0)
            f.write("dir %.7f %.7f %.7f %.7g %.7g %.7g\n" % (d[0], d[1], d[2], rgb[0], rgb[1], rgb[2]))
        f.flush()
os.remove(tmp)
print("ok", out)

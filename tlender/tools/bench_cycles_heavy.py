# Same heavy scene as `tlender_tests bench-heavy`, rendered with Cycles. Usage:
#   blender -b --factory-startup --python bench_cycles_heavy.py -- <out_dir> [cpu] [mblur]
# mblur: a quarter of the spheres move (1.3 m and a quarter turn per frame, as `tlender_tests bench-mblur`), OptiX 256 spp
# at frame 2 without and with motion blur.
import math, sys, time, bpy

args = sys.argv[sys.argv.index("--") + 1:]
out_dir = args[0]
with_cpu = "cpu" in args[1:]
with_mblur = "mblur" in args[1:]

for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
scene = bpy.context.scene

def frac(x):
    return x - math.floor(x)

# Material: diffuse BSDF with the object color (Object Info), like Tlender's Lambertian material.
mat = bpy.data.materials.new("ObjColor")
mat.use_nodes = True
nt = mat.node_tree
nt.nodes.clear()
info = nt.nodes.new("ShaderNodeObjectInfo")
diff = nt.nodes.new("ShaderNodeBsdfDiffuse")
outn = nt.nodes.new("ShaderNodeOutputMaterial")
nt.links.new(info.outputs["Color"], diff.inputs["Color"])
nt.links.new(diff.outputs[0], outn.inputs[0])

t0 = time.perf_counter()
bpy.ops.mesh.primitive_plane_add(size=2, location=(0, 0, 0))
plane = bpy.context.object
plane.scale = (40, 40, 1)
plane.color = (0.8, 0.8, 0.8, 1)
plane.data.materials.append(mat)

bpy.ops.mesh.primitive_uv_sphere_add(segments=64, ring_count=32, radius=1.0)
proto = bpy.context.object
proto.data.materials.append(mat)
base_mesh = proto.data
bpy.data.objects.remove(proto)
for i in range(20):
    for j in range(20):
        me = base_mesh.copy()  # one mesh per object: no instancing, like Tlender
        ob = bpy.data.objects.new(f"Sphere{i}_{j}", me)
        ob.location = ((i - 9.5) * 2.6, (j - 9.5) * 2.6, 1.0)
        ob.color = (0.25 + 0.6 * frac(i * 0.37 + 0.1), 0.25 + 0.6 * frac(j * 0.53 + 0.2),
                    0.25 + 0.6 * frac((i + j) * 0.29 + 0.3), 1)
        scene.collection.objects.link(ob)
        if with_mblur and (i * 20 + j) % 4 == 0:
            x = ob.location.x
            ob.location.x = x - 1.3
            ob.keyframe_insert("location", index=0, frame=1)
            ob.rotation_euler[2] = 0.0
            ob.keyframe_insert("rotation_euler", index=2, frame=1)
            ob.location.x = x + 1.3
            ob.keyframe_insert("location", index=0, frame=3)
            ob.rotation_euler[2] = math.pi
            ob.keyframe_insert("rotation_euler", index=2, frame=3)
            action = ob.animation_data.action
            curves = action.fcurves if hasattr(action, "fcurves") and len(action.fcurves) else [
                cv for l in action.layers for s in l.strips for b in s.channelbags for cv in b.fcurves]
            for cv in curves:
                for k in cv.keyframe_points:
                    k.interpolation = "LINEAR"

for pos, watts, radius, color in [((0, 0, 14), 6000, 1.0, (1, 1, 1)),
                                  ((-20, -14, 7), 3000, 0.5, (1, 0.85, 0.7)),
                                  ((18, 16, 9), 2500, 0.5, (0.7, 0.8, 1))]:
    ld = bpy.data.lights.new("L", "POINT")
    ld.energy = watts
    ld.shadow_soft_size = radius
    ld.color = color
    lo = bpy.data.objects.new("L", ld)
    lo.location = pos
    scene.collection.objects.link(lo)

cd = bpy.data.cameras.new("Cam")
cd.lens = 35
co = bpy.data.objects.new("Cam", cd)
co.location = (0, -38, 22)
co.rotation_euler = (math.atan2(38, 22), 0, 0)
scene.collection.objects.link(co)
scene.camera = co
scene.world.node_tree.nodes["Background"].inputs[0].default_value = (0.0508, 0.0508, 0.0508, 1)
scene.world.node_tree.nodes["Background"].inputs[1].default_value = 1.0
tris = sum(len(o.data.polygons) for o in scene.objects if o.type == "MESH")
print(f"scene built in {time.perf_counter() - t0:.2f} s, {len(scene.objects)} objects")

scene.render.engine = "CYCLES"
scene.render.resolution_x, scene.render.resolution_y, scene.render.resolution_percentage = 1920, 1080, 100
scene.view_settings.view_transform = "Standard"
scene.view_settings.look = "None"
c = scene.cycles
c.use_adaptive_sampling = False
c.max_bounces = 4
c.diffuse_bounces = 4
c.glossy_bounces = 4
c.transmission_bounces = 4
c.transparent_max_bounces = 4
c.volume_bounces = 0
c.pixel_filter_type = "BOX"
c.filter_width = 1.0
c.denoiser = "OPENIMAGEDENOISE"
c.denoising_input_passes = "RGB_ALBEDO_NORMAL"
scene.render.image_settings.file_format = "PNG"

prefs = bpy.context.preferences.addons["cycles"].preferences

def use_device(kind):
    if kind == "CPU":
        c.device = "CPU"
        return
    prefs.compute_device_type = kind
    prefs.get_devices()
    for d in prefs.devices:
        d.use = d.type == kind
    c.device = "GPU"

def bench(label, kind, samples, denoise, runs=2):
    use_device(kind)
    c.samples = samples
    c.use_denoising = denoise
    c.denoising_use_gpu = kind != "CPU"
    scene.render.filepath = f"{out_dir}/cycles_{label}.png"
    for run in range(1, runs + 1):
        t = time.perf_counter()
        bpy.ops.render.render(write_still=(run == runs))
        print(f"BENCH Cycles {label} run {run}: {time.perf_counter() - t:.2f} s")

if with_mblur:
    scene.frame_set(2)
    scene.render.use_motion_blur = False
    bench("optix_256spp_still", "OPTIX", 256, False)
    scene.render.use_motion_blur = True
    scene.render.motion_blur_shutter = 0.5
    bench("optix_256spp_mblur", "OPTIX", 256, False)
    sys.exit(0)
bench("optix_256spp", "OPTIX", 256, False)
bench("optix_32spp_oidn", "OPTIX", 32, True)
if with_cpu:
    bench("cpu_64spp", "CPU", 64, False, runs=1)

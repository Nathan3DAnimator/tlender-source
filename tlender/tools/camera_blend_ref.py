# Reference for the camera settings in .blend files (tests/test_camera.c): writes a scene with three cameras with
# every setting changed (perspective with depth of field on an object, orthographic, fisheye) plus the pixel filter,
# the denoiser's prefilter and the safe areas, and a text file with what Blender's RNA shows; or checks a file
# against such a text file (the files the Tlender exports).
#   blender -b --factory-startup --python tools/camera_blend_ref.py -- gen tests/data/camera/camera_vNNN.blend
#   blender -b <file.blend> --factory-startup --python tools/camera_blend_ref.py -- check tests/data/camera/camera_v510.txt
import math, os, sys, bpy

args = sys.argv[sys.argv.index("--") + 1:]
mode = args[0]


def f4(v):
    return "%.4f" % v


def dump_camera(ob):
    c = ob.data
    d = c.dof
    lines = [
        "%s type %s" % (ob.name, c.type),
        "%s lens %s" % (ob.name, f4(c.lens)),
        "%s sensor %s %s %s" % (ob.name, f4(c.sensor_width), f4(c.sensor_height), c.sensor_fit),
        "%s shift %s %s" % (ob.name, f4(c.shift_x), f4(c.shift_y)),
        "%s clip %s %s" % (ob.name, f4(c.clip_start), f4(c.clip_end)),
        "%s ortho %s" % (ob.name, f4(c.ortho_scale)),
        "%s dof %d %s %s %d %s %s %s" % (ob.name, int(d.use_dof), f4(d.focus_distance), f4(d.aperture_fstop), d.aperture_blades,
                                         f4(d.aperture_rotation), f4(d.aperture_ratio), d.focus_object.name if d.focus_object else "-"),
        "%s display %s %d %d %d %d %s" % (ob.name, f4(c.display_size), int(c.show_limits), int(c.show_name),
                                          int(c.show_passepartout), int(c.show_safe_areas), f4(c.passepartout_alpha)),
        "%s guides %d %d %d %d" % (ob.name, int(c.show_composition_thirds), int(c.show_composition_golden),
                                   int(c.show_composition_center), int(c.show_composition_harmony_tri_a)),
    ]
    if hasattr(c, "panorama_type"):
        lines.append("%s pano %s %s %s %s %s" % (ob.name, c.panorama_type, f4(c.fisheye_fov), f4(c.fisheye_lens),
                                                f4(c.latitude_min), f4(c.longitude_max)))
    return lines


def dump(scene):
    lines = []
    for name in ("CamPersp", "CamOrtho", "CamFish"):
        ob = bpy.data.objects.get(name)
        if ob:
            lines += dump_camera(ob)
    cy = scene.cycles
    lines.append("filter %s %s" % (cy.pixel_filter_type, f4(cy.filter_width)))
    lines.append("prefilter %s" % cy.denoising_prefilter)
    sa = scene.safe_areas
    lines.append("safe %s %s %s %s" % (f4(sa.title[0]), f4(sa.title[1]), f4(sa.action[0]), f4(sa.action[1])))
    return lines


if mode == "gen":
    out = args[1]
    scene = bpy.context.scene
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    target = bpy.data.objects.new("Target", None)
    target.location = (0.5, 6.0, 1.0)
    scene.collection.objects.link(target)

    def cam(name, loc):
        cd = bpy.data.cameras.new(name)
        co = bpy.data.objects.new(name, cd)
        co.location = loc
        co.rotation_euler = (math.radians(90), 0, 0)
        scene.collection.objects.link(co)
        return co, cd

    co, c = cam("CamPersp", (0, 0, 0))
    c.lens = 35.0
    c.sensor_width, c.sensor_height, c.sensor_fit = 23.6, 15.6, "HORIZONTAL"
    c.shift_x, c.shift_y = 0.15, -0.05
    c.clip_start, c.clip_end = 0.25, 250.0
    c.dof.use_dof = True
    c.dof.focus_object = target
    c.dof.focus_distance = 4.5
    c.dof.aperture_fstop = 1.8
    c.dof.aperture_blades = 7
    c.dof.aperture_rotation = math.radians(20)
    c.dof.aperture_ratio = 1.5
    c.display_size = 0.6
    c.show_limits = True
    c.show_name = True
    c.show_safe_areas = True
    c.passepartout_alpha = 0.8
    c.show_composition_thirds = True
    c.show_composition_harmony_tri_a = True
    scene.camera = co
    co, c = cam("CamOrtho", (3, 0, 0))
    c.type = "ORTHO"
    c.ortho_scale = 8.5
    c.sensor_fit = "VERTICAL"
    c.show_composition_golden = True
    c.show_composition_center = True
    c.show_passepartout = False
    co, c = cam("CamFish", (-3, 0, 0))
    c.type = "PANO"
    if hasattr(c, "panorama_type"):
        c.panorama_type = "FISHEYE_EQUISOLID"
        c.fisheye_fov = math.radians(160)
        c.fisheye_lens = 8.0
        c.latitude_min = math.radians(-60)
        c.longitude_max = math.radians(150)
    scene.render.engine = "CYCLES"
    scene.cycles.pixel_filter_type = "GAUSSIAN"
    scene.cycles.filter_width = 2.0
    scene.cycles.denoising_prefilter = "FAST"
    scene.safe_areas.title = (0.12, 0.06)
    scene.safe_areas.action = (0.04, 0.03)
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(out), compress=True)
    with open(os.path.splitext(out)[0] + ".txt", "w") as f:
        f.write("\n".join(dump(scene)) + "\n")
    print("wrote", out)
elif mode == "check":
    want = [l.strip() for l in open(args[1]) if l.strip()]
    got = dump(bpy.context.scene)
    ok = True
    for w in want:
        key = " ".join(w.split()[:2])
        g = next((x for x in got if " ".join(x.split()[:2]) == key), None)
        if g is None:
            if key.endswith(" pano"):
                continue  # an older Blender without the camera's panorama in its DNA
            print("MISSING", w)
            ok = False
        elif g != w:
            print("DIFF", w, "|", g)
            ok = False
    print("OK" if ok else "FAILED", bpy.data.filepath)
    sys.exit(0 if ok else 1)

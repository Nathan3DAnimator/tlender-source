# Reference for the motion blur settings in .blend files (tests/test_motion.c): writes a scene with every motion blur
# setting changed and a text file with what Blender's RNA shows, or checks a file against such a text file.
#   blender -b --factory-startup --python tools/mblur_blend_ref.py -- gen tests/data/mblur/mblur_vNNN.blend
#   blender -b <file.blend> --factory-startup --python tools/mblur_blend_ref.py -- check tests/data/mblur/mblur_v510.txt
import os, sys, bpy

args = sys.argv[sys.argv.index("--") + 1:]
mode = args[0]


def dump(scene):
    r = scene.render
    lines = [
        "use_motion_blur %d" % int(r.use_motion_blur),
        "shutter %.4f" % r.motion_blur_shutter,
        "position %s" % (r.motion_blur_position if hasattr(r, "motion_blur_position") else scene.cycles.motion_blur_position),
        "steps %d" % scene.eevee.motion_blur_steps,
        "pass_vector %d" % int(scene.view_layers[0].use_pass_vector),
    ]
    if hasattr(scene, "cycles") and hasattr(scene.cycles, "rolling_shutter_type"):
        lines.append("rolling %s %.4f" % (scene.cycles.rolling_shutter_type, scene.cycles.rolling_shutter_duration))
    cm = r.motion_blur_shutter_curve
    cm.update()
    lines.append("curve " + " ".join("%.3f" % cm.evaluate(cm.curves[0], i / 16.0) for i in range(17)))
    return lines


if mode == "gen":
    out = args[1]
    scene = bpy.context.scene
    r = scene.render
    r.use_motion_blur = True
    r.motion_blur_shutter = 0.7
    if hasattr(r, "motion_blur_position"):
        r.motion_blur_position = "START"
    else:  # before 4.2: Cycles' own property
        scene.cycles.motion_blur_position = "START"
    scene.eevee.motion_blur_steps = 3
    scene.view_layers[0].use_pass_vector = True
    scene.render.engine = "CYCLES"
    scene.cycles.rolling_shutter_type = "TOP"
    scene.cycles.rolling_shutter_duration = 0.25
    bpy.ops.render.shutter_curve_preset(shape="ROOT")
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
        key = w.split()[0]
        g = next((x for x in got if x.split()[0] == key), None)
        if key == "curve" and g is not None:
            a = [float(v) for v in w.split()[1:]]
            b = [float(v) for v in g.split()[1:]]
            if max(abs(x - y) for x, y in zip(a, b)) > 0.03:
                print("DIFF", w, "|", g)
                ok = False
        elif g != w:
            print("DIFF", w, "|", g)
            ok = False
    print("OK" if ok else "FAILED", bpy.data.filepath)
    sys.exit(0 if ok else 1)

# The world matrix, lens and focus distance of every camera of a .blend at every frame of its range, and the scene
# camera of each frame (Blender's evaluated values: constraints such as the Camera Solver, the markers' camera switch).
# tlender_tests blend-camera-frames <file.blend> <this json> compares the Tlender's import with it.
#   blender -b --factory-startup <file.blend> --python tools/blend_camera_frames.py -- out.json [step]
import bpy, json, sys

argv = sys.argv[sys.argv.index("--") + 1:]
out = argv[0]
step = int(argv[1]) if len(argv) > 1 else 1
sc = bpy.context.scene
cams = [o for o in sc.objects if o.type == "CAMERA"]
res = {"scene": sc.name, "frame_start": sc.frame_start, "frame_end": sc.frame_end, "frames": {}}
for f in range(sc.frame_start, sc.frame_end + 1, step):
    sc.frame_set(f)
    dg = bpy.context.evaluated_depsgraph_get()
    fr = {"camera": sc.camera.name if sc.camera else "", "objects": {}}
    for o in cams:
        try:
            e = o.evaluated_get(dg)
        except Exception:  # not evaluated (an excluded collection): the original
            e = o
        fr["objects"][o.name] = {"matrix": [e.matrix_world[r][c] for c in range(4) for r in range(4)],
                                 "lens": e.data.lens, "focus": e.data.dof.focus_distance}
    res["frames"][str(f)] = fr
with open(out, "w", encoding="utf-8") as fp:
    json.dump(res, fp)
print("blend_camera_frames: %d quadros, %d câmeras -> %s" % (len(res["frames"]), len(cams), out))

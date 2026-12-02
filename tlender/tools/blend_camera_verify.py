# Blender -> Tlender -> Blender, checked in Blender: a .blend written by the Tlender (tlender_tests blend-reexport or
# blend-camera <folder>) against what Blender had in the original file.
#   frames.json (tools/blend_camera_frames.py on the original): the cameras' world matrices, lens, focus and the camera
#               that films each frame (markers, Camera Solver with its movie clip, animation)
#   cuts.json   (tools/gen_blend_cameras.py, optional): the markers, Lock Markers, the preview range, the frame rate,
#               every camera setting and the World's nodes
#   blender -b --factory-startup <exported.blend> --python tools/blend_camera_verify.py -- frames.json [cuts.json]
# Prints "BLEND_CAMERA_VERIFY OK <n> checks" or "BLEND_CAMERA_VERIFY FAIL <n> ..." with the first differences.
import bpy, json, math, sys

argv = sys.argv[sys.argv.index("--") + 1:]
frames = json.load(open(argv[0], encoding="utf-8")) if argv[0] != "-" else None
cuts = json.load(open(argv[1], encoding="utf-8")) if len(argv) > 1 else None
sc = bpy.context.scene
fails = []
checks = [0]


def check(ok, msg):
    checks[0] += 1
    if not ok:
        fails.append(msg)


def close(a, b, tol=1e-3):
    return abs(a - b) <= tol * max(1.0, abs(a), abs(b))


if frames:
    for key, fr in frames["frames"].items():
        f = int(key)
        sc.frame_set(f)
        dg = bpy.context.evaluated_depsgraph_get()
        cam = sc.camera.name if sc.camera else ""
        check(cam == fr["camera"], "quadro %d: câmera %s, esperado %s" % (f, cam, fr["camera"]))
        for name, o in fr["objects"].items():
            ob = bpy.data.objects.get(name)
            if not ob:
                check(False, "%s não existe" % name)
                continue
            try:
                e = ob.evaluated_get(dg)
            except Exception:
                e = ob
            m = [e.matrix_world[r][c] for c in range(4) for r in range(4)]
            d = max(abs(a - b) for a, b in zip(m, o["matrix"]))
            check(d < 1e-3, "quadro %d: matriz de %s difere %.6f" % (f, name, d))
            check(close(e.data.lens, o["lens"]), "quadro %d: lente de %s %.4f, esperado %.4f" % (f, name, e.data.lens, o["lens"]))
            check(close(e.data.dof.focus_distance, o["focus"]), "quadro %d: foco de %s" % (f, name))

if cuts:
    mk = [(m.name, m.frame, m.camera.name if m.camera else "", m.select) for m in sc.timeline_markers]
    want = [(m["name"], m["frame"], m["camera"], m["select"]) for m in cuts["markers"]]
    check(sorted(mk) == sorted(want), "marcadores %s, esperado %s" % (sorted(mk), sorted(want)))
    check(sc.tool_settings.lock_markers == cuts["lock_markers"], "travar marcadores")
    check(sc.use_preview_range == cuts["use_preview"] and sc.frame_preview_start == cuts["preview_start"] and
          sc.frame_preview_end == cuts["preview_end"], "intervalo de prévia")
    check(close(sc.render.fps / sc.render.fps_base, cuts["fps"], 1e-5), "fps %.5f" % (sc.render.fps / sc.render.fps_base))
    panos = [e.identifier for e in bpy.types.Camera.bl_rna.properties["panorama_type"].enum_items]
    for name, rna in cuts["cameras"].items():
        ob = bpy.data.objects.get(name)
        if not ob or ob.type != "CAMERA":
            check(False, "câmera %s não existe" % name)
            continue
        cd = ob.data
        for key, v in rna.items():
            if name == "CamA" and key in ("lens", "dof.focus_distance"):
                continue  # animated: the frames check them
            if key in ("name", "name_full", "is_editable", "is_missing", "is_runtime_data", "is_embedded_data", "use_fake_user",
                       "use_extra_user", "is_library_indirect", "id_type", "is_linked_packed", "angle", "angle_x", "angle_y",
                       "stereo", "show_mist", "show_background_images", "custom_mode", "custom_bytecode_hash",
                       "composition_guide_color"):
                continue  # not camera settings (the angles follow the lens; mist and the OSL camera: not the Tlender's)
            if key == "panorama_type" and v not in panos:
                continue
            o = cd.dof if key.startswith("dof.") else cd
            k = key[4:] if key.startswith("dof.") else key
            if not hasattr(o, k):
                continue  # a setting this version does not have
            got = getattr(o, k)
            got = got.name if hasattr(got, "name") else ("" if got is None else got)
            v = "" if v is None else v
            if isinstance(v, float):
                ok = isinstance(got, (int, float)) and close(float(got), v, 1e-4)
            else:
                ok = got == v
            check(ok, "%s.%s = %r, esperado %r" % (name, key, got, v))
    w = sc.world
    ids = sorted(n.bl_idname for n in w.node_tree.nodes) if w and w.node_tree else []
    check("ShaderNodeTexSky" in ids and "ShaderNodeTexEnvironment" in ids, "World: %s" % ids)

if fails:
    print("BLEND_CAMERA_VERIFY FAIL %d de %d: %s" % (len(fails), checks[0], " | ".join(fails[:8])))
else:
    print("BLEND_CAMERA_VERIFY OK %d verificações" % checks[0])

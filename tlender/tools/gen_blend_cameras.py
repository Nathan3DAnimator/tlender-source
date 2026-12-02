# Test files of the camera cuts and the cameras (tlender_tests blend-camera), one set per Blender version, each with a
# JSON of what Blender has (the camera that films every frame, the markers, the cameras' settings, the scene):
#   cuts_<ver>.blend  the active scene "Scene": cameras of every type (perspective with shift / sensor fit / clipping /
#                     depth of field on a bone, orthographic, every panorama of the version), markers bound to them
#                     (one hidden from the render: skipped; one in an excluded collection; one of another scene; one
#                     linked from lib_<ver>.blend), a plain marker, selected markers, Lock Markers, a preview range,
#                     23.976 fps, the lens and the focus distance animated, a World with a Sky and an HDRI (env.png)
#   edit_<ver>.blend  the active scene "Edit" has no objects: Scene strips of "Layout" with their own cameras (an
#                     offset, a hold of a later part, a muted strip, one on a higher channel over another, one in a meta)
#   self_<ver>.blend  "Scene" cuts itself: Scene strips of the scene with their cameras (frames as they are)
#   blender -b --factory-startup --python tools/gen_blend_cameras.py -- <folder>
import bpy, json, math, os, sys

out_dir = os.path.abspath(sys.argv[sys.argv.index("--") + 1])
os.makedirs(out_dir, exist_ok=True)
ver = "%d%02d" % (bpy.app.version[0], bpy.app.version[1])
bpy.context.preferences.filepaths.save_version = 0  # no .blend1 next to the files


def strips_of(ed):
    return ed.strips if hasattr(ed, "strips") else ed.sequences


def strips_all(ed):
    return ed.strips_all if hasattr(ed, "strips_all") else ed.sequences_all


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    return bpy.context.scene


def new_cam(sc, name, loc, coll=None, **props):
    cd = bpy.data.cameras.new(name)
    for k, v in props.items():
        if "." in k:
            a, b = k.split(".")
            setattr(getattr(cd, a), b, v)
        else:
            setattr(cd, k, v)
    ob = bpy.data.objects.new(name, cd)
    (coll or sc.collection).objects.link(ob)
    ob.location = loc
    ob.rotation_euler = (1.2, 0.0, 0.3 * len(bpy.data.cameras))
    return ob


def cam_rna(cd):
    d = {}
    for p in cd.bl_rna.properties:
        if p.type in ("FLOAT", "INT", "BOOLEAN", "ENUM") and getattr(p, "array_length", 0) == 0 and not getattr(p, "is_enum_flag", False):
            if p.identifier in ("users", "session_uid", "tag", "is_evaluated"):
                continue
            d[p.identifier] = getattr(cd, p.identifier)
    for p in cd.dof.bl_rna.properties:
        if p.identifier == "rna_type":
            continue
        v = getattr(cd.dof, p.identifier)
        d["dof." + p.identifier] = v.name if hasattr(v, "name") else v
    return d


def frames_cameras(sc):
    cams = {}
    for f in range(sc.frame_start, sc.frame_end + 1):
        sc.frame_set(f)
        cams[str(f)] = sc.camera.name if sc.camera else ""
    return cams


def save(name, exp):
    path = os.path.join(out_dir, "%s_%s.blend" % (name, ver))
    bpy.ops.wm.save_as_mainfile(filepath=path)
    if "frames" in exp:  # what the saved file gives when Blender opens it again
        bpy.ops.wm.open_mainfile(filepath=path)
        sc = bpy.data.scenes[exp["scene"]]
        exp["frames"] = frames_cameras(sc)
        exp["markers"] = [{"name": m.name, "frame": m.frame, "camera": m.camera.name if m.camera else "", "select": m.select}
                          for m in sc.timeline_markers]
    with open(path[:-6] + ".json", "w", encoding="utf-8") as fp:
        json.dump(exp, fp, indent=1, sort_keys=True)
    print("gen_blend_cameras:", path)


# --- The library with a camera ----------------------------------------------------------------------------------------
sc = reset()
sc.name = "Lib"
new_cam(sc, "LibCam", (0, -20, 3), lens=85.0)
lib_path = os.path.join(out_dir, "lib_%s.blend" % ver)
bpy.ops.wm.save_as_mainfile(filepath=lib_path)

# --- cuts --------------------------------------------------------------------------------------------------------------
sc = reset()
sc.name = "Scene"
sc.frame_start, sc.frame_end = 1, 100
sc.render.fps, sc.render.fps_base = 24, 1.001
sc.render.resolution_x, sc.render.resolution_y = 1280, 720
sc.use_preview_range = True
sc.frame_preview_start, sc.frame_preview_end = 5, 80
sc.tool_settings.lock_markers = True
panos = [e.identifier for e in bpy.types.Camera.bl_rna.properties["panorama_type"].enum_items]
arm_d = bpy.data.armatures.new("Rig")
arm = bpy.data.objects.new("Rig", arm_d)
sc.collection.objects.link(arm)
bpy.context.view_layer.objects.active = arm
bpy.ops.object.mode_set(mode="EDIT")
b = arm_d.edit_bones.new("Head")
b.head, b.tail = (0, 2, 1.5), (0, 2, 2.0)
bpy.ops.object.mode_set(mode="OBJECT")
cam_a = new_cam(sc, "CamA", (0, -10, 2), lens=35.0, shift_x=0.1, shift_y=-0.05, sensor_fit="VERTICAL",
                sensor_height=20.0, clip_start=0.25, clip_end=250.0, lens_unit="FOV", display_size=0.6,
                show_passepartout=True, passepartout_alpha=0.8, show_name=True, show_composition_thirds=True,
                show_safe_areas=True, show_limits=True, **{"dof.use_dof": True, "dof.aperture_fstop": 1.4,
                                                            "dof.aperture_blades": 6, "dof.aperture_rotation": 0.4,
                                                            "dof.aperture_ratio": 1.6, "dof.focus_distance": 7.5})
cam_a.data.dof.focus_object = arm
cam_a.data.dof.focus_subtarget = "Head"
cam_o = new_cam(sc, "CamOrtho", (8, -8, 5), type="ORTHO", ortho_scale=12.5, sensor_fit="HORIZONTAL", sensor_width=30.0)
pano_cams = []
pano_props = {
    "EQUIRECTANGULAR": dict(latitude_min=-1.2, latitude_max=1.0, longitude_min=-2.5, longitude_max=2.0),
    "FISHEYE_EQUIDISTANT": dict(fisheye_fov=3.0),
    "FISHEYE_EQUISOLID": dict(fisheye_fov=3.1, fisheye_lens=8.0),
    "MIRRORBALL": {},
    "FISHEYE_LENS_POLYNOMIAL": dict(fisheye_polynomial_k0=0.01, fisheye_polynomial_k1=-0.05, fisheye_polynomial_k2=0.0002,
                                    fisheye_polynomial_k3=-1e-5, fisheye_polynomial_k4=1e-7),
    "EQUIANGULAR_CUBEMAP_FACE": {},
    "CENTRAL_CYLINDRICAL": dict(central_cylindrical_range_u_min=-1.5, central_cylindrical_range_u_max=2.0,
                                central_cylindrical_range_v_min=-0.5, central_cylindrical_range_v_max=1.5,
                                central_cylindrical_radius=2.0),
}
for i, p in enumerate(panos):
    pano_cams.append(new_cam(sc, "Pano_" + p, (-6 + i, 6, 1), type="PANO", panorama_type=p, shift_x=0.02 * i,
                             **pano_props.get(p, {})))
hidden = new_cam(sc, "CamHidden", (3, -3, 3))
hidden.hide_render = True
excl = bpy.data.collections.new("Excluded")
sc.collection.children.link(excl)
cam_x = new_cam(sc, "CamExcluded", (-3, -9, 2), excl)
bpy.context.view_layer.layer_collection.children["Excluded"].exclude = True
other = bpy.data.scenes.new("Other")
cam_other = new_cam(other, "CamOther", (12, 0, 4))
with bpy.data.libraries.load(lib_path, link=True) as (src, dst):
    dst.objects = ["LibCam"]
cam_lib = dst.objects[0]
sc.collection.objects.link(cam_lib)  # a marker alone does not keep a linked object in the file
# animation of the camera data: the lens and the focus distance
cd = cam_a.data
cd.lens = 35.0
cd.keyframe_insert("lens", frame=1)
cd.lens = 70.0
cd.keyframe_insert("lens", frame=50)
cd.dof.focus_distance = 7.5
cd.dof.keyframe_insert("focus_distance", frame=1)
cd.dof.focus_distance = 3.0
cd.dof.keyframe_insert("focus_distance", frame=40)
cuts = [(1, "F_01", cam_a), (10, "F_10", cam_o), (20, "F_20", hidden), (25, "F_25", pano_cams[0]),
        (35, "F_35", cam_x), (45, "F_45", cam_other), (55, "F_55", cam_lib), (65, "F_65", pano_cams[-1]),
        (90, "F_90", cam_a)]
for f, n, c in cuts:
    m = sc.timeline_markers.new(n, frame=f)
    m.camera = c
    m.select = f in (10, 55)
sc.timeline_markers.new("plain", frame=30).select = True
sc.camera = cam_a
# World: a Sky and an HDRI
img = bpy.data.images.new("env", 8, 4, float_buffer=False)
img.pixels = [0.2, 0.4, 0.8, 1.0] * 32
img.filepath_raw = os.path.join(out_dir, "env.png")
img.file_format = "PNG"
img.save()
w = bpy.data.worlds.new("SkyHDRI")
w.use_nodes = True
nt = w.node_tree
bg = nt.nodes["Background"]
sky = nt.nodes.new("ShaderNodeTexSky")
env = nt.nodes.new("ShaderNodeTexEnvironment")
env.image = img
add = nt.nodes.new("ShaderNodeMixRGB")
add.blend_type = "ADD"
add.inputs[0].default_value = 1.0
nt.links.new(sky.outputs[0], add.inputs[1])
nt.links.new(env.outputs[0], add.inputs[2])
nt.links.new(add.outputs[0], bg.inputs["Color"])
bg.inputs["Strength"].default_value = 1.7
sc.world = w
exp = {
    "scene": "Scene", "frame_start": 1, "frame_end": 100, "fps": 24 / 1.001, "use_preview": True,
    "preview_start": 5, "preview_end": 80, "lock_markers": True,
    "markers": [{"name": m.name, "frame": m.frame, "camera": m.camera.name if m.camera else "", "select": m.select}
                for m in sc.timeline_markers],
    "cameras": {ob.name: cam_rna(ob.data) for ob in sc.objects if ob.type == "CAMERA"},
    "lens_at": {}, "focus_at": {},
    "world_nodes": sorted(n.bl_idname for n in nt.nodes),
}
exp["cameras"]["CamOther"] = cam_rna(cam_other.data)
exp["cameras"]["LibCam"] = cam_rna(cam_lib.data)
for f in (1, 25, 50, 80):
    sc.frame_set(f)
    exp["lens_at"][str(f)] = cam_a.data.lens
    exp["focus_at"][str(f)] = cam_a.data.dof.focus_distance
exp["frames"] = frames_cameras(sc)
sc.frame_set(1)
save("cuts", exp)


# --- edit / self: Scene strips with cameras ---------------------------------------------------------------------------
def strip_cuts(edit, target):
    """The target's frame and camera at each edit frame (the topmost strip), and from it the cut per target frame."""
    ed = edit.sequence_editor
    ss = [s for s in strips_all(ed) if s.type == "SCENE" and s.scene == target and not s.mute
          and getattr(s, "scene_input", "CAMERA") == "CAMERA"]
    per_target = {}
    for f in range(min(int(s.frame_final_start) for s in ss), max(int(s.frame_final_end) for s in ss)):
        top = None
        for s in ss:
            if s.frame_final_start <= f < s.frame_final_end and (top is None or s.channel > top.channel):
                top = s
        if top is None:
            continue
        src = target.frame_start + top.animation_offset_start + (f - top.frame_start)
        cam = top.scene_camera.name if top.scene_camera else (target.camera.name if target.camera else "")
        per_target.setdefault(str(int(src)), cam)  # the first time the edit shows it
    return per_target


def scene_strip(ss, name, target, channel, at, src, length, cam):
    """A Scene strip: edit frames [at, at + length) show the target's frames from src on, through cam."""
    off = src - target.frame_start
    st = ss.new_scene(name, target, channel, at - off)
    if off:
        st.animation_offset_start = off  # Blender keeps the content in place: the strip now starts at `at`
    st.frame_final_start = at
    st.frame_final_end = at + length
    st.scene_camera = cam
    return st


def cut_scene(sc_target, edit, self_cut):
    cams = [new_cam(sc_target, n, (i * 4.0, -12, 2)) for i, n in enumerate(["Shot1", "Shot2", "Shot3"])]
    # a camera in no collection of the target (of the scene "Other")
    other_cam = bpy.data.objects.new("ShotOther", bpy.data.cameras.new("ShotOther"))
    bpy.data.scenes["Other"].collection.objects.link(other_cam)
    sc_target.camera = cams[0]
    ss = strips_of(edit.sequence_editor_create())
    if self_cut:  # the frames as they are: 1-19 Shot1, 20-39 Shot2 (over a longer one below), 40-60 ShotOther
        scene_strip(ss, "sh010", sc_target, 1, 1, 1, 39, cams[0])
        scene_strip(ss, "sh020", sc_target, 2, 20, 20, 20, cams[1])
        scene_strip(ss, "sh025", sc_target, 3, 30, 30, 5, cams[2]).mute = True
        scene_strip(ss, "sh040", sc_target, 1, 40, 40, 21, other_cam)
    else:  # an edit: 1-20 shows 1-20 (Shot1), 21-40 shows 31-50 (Shot2), 41-50 shows 21-30 (Shot3), 51-60 shows 51-60
        scene_strip(ss, "sh010", sc_target, 1, 1, 1, 20, cams[0])
        scene_strip(ss, "sh020", sc_target, 1, 21, 31, 20, cams[1])
        scene_strip(ss, "sh025", sc_target, 2, 25, 70, 5, cams[2]).mute = True
        scene_strip(ss, "sh030", sc_target, 2, 41, 21, 10, cams[2])
        scene_strip(ss, "sh040", sc_target, 3, 51, 51, 10, other_cam)
    return cams


sc = reset()
sc.name = "Edit"
layout = bpy.data.scenes.new("Layout")
layout.frame_start, layout.frame_end = 1, 80
bpy.data.scenes.new("Other")
cut_scene(layout, sc, False)
exp = {"scene": "Layout", "edit": "Edit", "shots": strip_cuts(sc, layout),
       "strips": [{"name": s.name, "start": s.frame_start, "final": [s.frame_final_start, s.frame_final_end],
                   "anim_start": s.animation_offset_start, "channel": s.channel, "mute": s.mute,
                   "camera": s.scene_camera.name if s.scene_camera else ""} for s in strips_all(sc.sequence_editor)]}
save("edit", exp)

sc = reset()
sc.name = "Scene"
sc.frame_start, sc.frame_end = 1, 70
bpy.data.scenes.new("Other")
cut_scene(sc, sc, True)
exp = {"scene": "Scene", "shots": strip_cuts(sc, sc)}
save("self", exp)

# Run inside Blender: blender -b --factory-startup --python gen_vse_meta_scene.py -- <out_dir>
# The files of the M5d test (tlender_tests vse-meta): a scene with a meta strip (a color strip, a text strip and a cross
# between two colors inside) and two scene strips (one through a camera, one through the scene's sequencer), saved as
# meta_cena.blend; and what Blender sees of it in meta_cena.txt (one line per strip, the strips inside a meta after it,
# indented). With "--dump <file.blend> <out.txt>" it writes the same listing for any file (the test runs it on the
# .blend Tlender exports).
import os
import sys

import bpy

args = sys.argv[sys.argv.index("--") + 1:]


def strips_of(owner):
    return owner.strips if hasattr(owner, "strips") else owner.sequences


def dump(sc, path):
    ed = sc.sequence_editor
    lines = ["blender %s" % bpy.app.version_string]

    def walk(coll, depth):
        for s in sorted(strips_of(coll), key=lambda s: (s.channel, s.frame_final_start, s.name)):
            row = "%s%s %s ch=%d start=%g final=%g-%g" % ("  " * depth, s.type, s.name, s.channel, s.frame_start,
                                                        s.frame_final_start, s.frame_final_end)
            if s.type == "COLOR":
                row += " color=%.3f,%.3f,%.3f" % tuple(s.color)
            if s.type == "TEXT":
                row += " text=%s" % s.text
            if s.type == "SCENE":
                row += " scene=%s camera=%s input=%s" % (s.scene.name if s.scene else "-",
                                                        s.scene_camera.name if s.scene_camera else "-", s.scene_input)
            if hasattr(s, "input_1") and s.input_1:
                row += " in1=%s" % s.input_1.name
            if hasattr(s, "input_2") and s.input_2:
                row += " in2=%s" % s.input_2.name
            lines.append(row)
            if s.type == "META":
                walk(s, depth + 1)

    if ed:
        walk(ed, 0)
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


if args and args[0] == "--dump":
    bpy.ops.wm.open_mainfile(filepath=args[1])
    dump(bpy.context.scene, args[2])
    sys.exit(0)

out = args[0]
os.makedirs(out, exist_ok=True)
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
sc.frame_start, sc.frame_end = 1, 60
cam = bpy.data.objects.new("CamLateral", bpy.data.cameras.new("CamLateral"))
sc.collection.objects.link(cam)
cam.location = (6, -6, 3)
sc.camera = cam
ed = sc.sequence_editor_create()
coll = strips_of(ed)
new_effect = coll.new_effect
a = new_effect(name="Azul", type="COLOR", channel=1, frame_start=1, length=30)
a.color = (0.1, 0.2, 0.9)
b = new_effect(name="Verde", type="COLOR", channel=2, frame_start=20, length=30)
b.color = (0.1, 0.8, 0.2)
x = new_effect(name="Cruzar", type="CROSS", channel=3, frame_start=20, length=10, input1=a, input2=b)
t = new_effect(name="Titulo", type="TEXT", channel=4, frame_start=1, length=40)
t.text = "Meta de teste"
for s in strips_of(ed):
    s.select = s.name in ("Azul", "Verde", "Cruzar", "Titulo")
bpy.context.view_layer.update()
# Make Meta from the four (the operator needs the editor's context)
override_ok = False
try:
    win = bpy.context.window_manager.windows[0]
    area = win.screen.areas[0]
    area.type = "SEQUENCE_EDITOR"
    with bpy.context.temp_override(window=win, area=area, region=area.regions[-1], scene=sc):
        bpy.ops.sequencer.meta_make()
    override_ok = True
except Exception as e:  # background mode without a window: build the meta by hand
    print("meta_make:", e)
if not override_ok:
    meta = coll.new_meta(name="MetaStrip", channel=1, frame_start=1) if hasattr(coll, "new_meta") else None
    for nm in ("Azul", "Verde", "Titulo", "Cruzar"):  # an effect follows its inputs in by itself
        allx = ed.strips_all if hasattr(ed, "strips_all") else ed.sequences_all
        s = allx[nm]
        if s.name not in [c.name for c in strips_of(meta)]:
            try:
                s.move_to_meta(meta)
            except RuntimeError as e:
                print("move", nm, e)
    # its range: the strips it holds (moving strips in by Python does not update it; Make Meta needs the editor)
    ends = [c.frame_final_end for c in strips_of(meta)]
    meta.frame_final_duration = int(max(ends) - meta.frame_final_start)
s1 = coll.new_scene(name="CenaCam", scene=sc, channel=6, frame_start=61)
s1.scene_camera = cam
s1.scene_input = "CAMERA"
s2 = coll.new_scene(name="CenaSeq", scene=sc, channel=7, frame_start=61)
s2.scene_input = "SEQUENCER"
path = os.path.join(out, "meta_cena.blend")
bpy.ops.wm.save_as_mainfile(filepath=path)
dump(sc, os.path.join(out, "meta_cena.txt"))
print("vse meta scene:", path)

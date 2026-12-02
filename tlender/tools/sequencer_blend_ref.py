# Reference .blend files with sound strips for tlender_tests audio (the .blend importer and exporter of the sequencer):
#   blender -b --factory-startup --python tools/sequencer_blend_ref.py -- gen tests/data/audio/seq_vNNN.blend
# writes a scene with three sound strips (the test WAV files, relative paths): channels, frame start, trims, volume,
# pan, mute, lock, a volume animation, a muted / locked channel, and a .txt next to it with what Blender sees
# (one line per strip: name sound channel start offset_start offset_end final_start final_end volume pan mute lock).
#   blender -b <file.blend> --python tools/sequencer_blend_ref.py -- dump <out.txt>
# writes the same lines for any file (to check the exporter's .blend files).
import os
import sys

import bpy

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
mode = argv[0] if argv else "gen"


def strips_of(scene):
    ed = scene.sequence_editor
    if not ed:
        return []
    coll = getattr(ed, "strips_all", None)
    if coll is None:
        coll = ed.sequences_all
    return sorted(coll, key=lambda s: s.name)


def dump(scene, path):
    lines = []
    for s in strips_of(scene):
        if s.type != 'SOUND':
            continue
        snd = s.sound
        fp = snd.filepath if snd else ""
        lines.append("strip %s|%s|%s|%d|%.6f|%.6f|%.6f|%.6f|%.6f|%.6f|%.6f|%d|%d" % (
            s.name, snd.name if snd else "", os.path.basename(bpy.path.abspath(fp)), s.channel, s.frame_start,
            s.frame_offset_start, s.frame_offset_end, s.frame_final_start, s.frame_final_end, s.volume, s.pan,
            1 if s.mute else 0, 1 if s.lock else 0))
    ed = scene.sequence_editor
    if ed and hasattr(ed, "channels"):
        for i, c in enumerate(ed.channels):
            if c.mute or c.lock or (c.name and c.name != "Channel %d" % i):
                lines.append("channel %d|%s|%d|%d" % (i, c.name, 1 if c.mute else 0, 1 if c.lock else 0))
    lines.append("scene %d %d %.6f %d %d" % (scene.frame_start, scene.frame_end, scene.render.fps / scene.render.fps_base,
                                             1 if scene.use_audio else 0, 1 if scene.use_audio_scrub else 0))
    lines.append("audio %.6f %s" % (scene.audio_volume, scene.sync_mode))
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")


if mode == "gen":
    out = argv[1]
    bpy.ops.wm.read_factory_settings(use_empty=True)  # a small file: no default objects
    scene = bpy.context.scene
    scene.frame_start = 1
    scene.frame_end = 120
    scene.render.fps = 24
    scene.audio_volume = 0.8
    scene.use_audio_scrub = True
    scene.sync_mode = 'AUDIO_SYNC'
    if not scene.sequence_editor:
        scene.sequence_editor_create()
    ed = scene.sequence_editor
    data = os.path.dirname(os.path.abspath(out))
    coll = getattr(ed, "strips", None)
    if coll is None:
        coll = ed.sequences
    new_sound = getattr(coll, "new_sound")
    a = new_sound("Voice", os.path.join(data, "mono_s16.wav"), 2, 10)
    b = new_sound("Music", os.path.join(data, "stereo_s16.flac"), 1, 1)
    c = new_sound("Hit", os.path.join(data, "stereo_f32.wav"), 3, 40)
    a.volume = 0.5
    a.pan = -0.3
    a.frame_offset_start = 1
    b.frame_offset_end = 2
    b.lock = True
    c.mute = True
    c.volume = 1.5
    a.keyframe_insert("volume", frame=10)
    a.volume = 1.0
    a.keyframe_insert("volume", frame=16)
    if hasattr(ed, "channels"):
        ed.channels[3].mute = True
        ed.channels[1].lock = True
        ed.channels[2].name = "Dialogue"
    bpy.ops.file.make_paths_relative() if bpy.data.filepath else None
    bpy.ops.wm.save_as_mainfile(filepath=out, relative_remap=True)
    dump(scene, os.path.splitext(out)[0] + ".txt")
elif mode == "dump":
    dump(bpy.context.scene, argv[1])

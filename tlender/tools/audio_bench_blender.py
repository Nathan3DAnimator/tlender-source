# The Blender side of `tlender_tests bench-audio`: a long stereo sound in N strips (fades, volume keys, pan) mixed down.
#   blender -b --factory-startup --python tools/audio_bench_blender.py -- <scratch folder> [minutes] [strips]
import bpy, aud, os, sys, time

args = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
folder = args[0] if args else "."
minutes = float(args[1]) if len(args) > 1 else 10.0
strips = int(args[2]) if len(args) > 2 else 32
os.makedirs(folder, exist_ok=True)
src = os.path.join(folder, "bench_src.wav")
left = aud.Sound.sine(220.0, 44100).volume(0.4)
right = aud.Sound.sine(330.0, 44100).volume(0.4)
mix = left.rechannel(1).mix(right.rechannel(1)).rechannel(2).limit(0.0, minutes * 60.0)
mix.write(src, 44100, aud.CHANNELS_STEREO, aud.FORMAT_S16, aud.CONTAINER_WAV, aud.CODEC_PCM)

sc = bpy.context.scene
sc.render.fps = 24
sc.render.ffmpeg.audio_mixrate = 48000
ed = sc.sequence_editor_create()
coll = ed.strips if hasattr(ed, "strips") else ed.sequences
length = 0
for i in range(strips):
    s = coll.new_sound("s%d" % i, src, 1 + i % 32, 1 + i * 3)
    s.pan = (i % 5) * 0.4 - 0.8
    s.volume = 0.5
    s.keyframe_insert("volume", frame=100)
    s.volume = 1.0
    s.keyframe_insert("volume", frame=400)
    length = max(length, s.frame_final_end)
sc.frame_start = 1
sc.frame_end = int(minutes * 60 * 24)
out = os.path.join(folder, "bench_mix.wav")
t0 = time.perf_counter()
bpy.ops.sound.mixdown(filepath=out, container="WAV", codec="PCM", format="F32", accuracy=1024)
t = time.perf_counter() - t0
print("BENCH blender %s: %d strips, mixdown de %.1f min: %.0f ms" % (bpy.app.version_string, strips, minutes, t * 1e3))

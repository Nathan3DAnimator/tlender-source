# Reference sounds for tlender_tests audio (tests/test_audio.c), made with Blender's own audio library (aud, with its
# ffmpeg encoders and decoders):
#   blender -b --factory-startup --python tools/audio_ref.py -- tests/data/audio
# Writes a test signal (tones, a chirp and noise; mono and stereo) as WAV (u8, s16, s24, f32), FLAC (16 and 24 bits),
# MP3, Ogg Vorbis, Opus and AAC (ADTS), and for every file what aud decodes from it as <file>.ref.wav (float 32) with
# a line in refs.txt: file frames channels rate.
import math
import os
import struct
import sys

import aud
import numpy as np

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
out = argv[0] if argv else "tests/data/audio"
os.makedirs(out, exist_ok=True)

RATE = 44100
N = int(RATE * 0.3)
t = np.arange(N) / RATE
rng = np.random.default_rng(1)
chirp = 0.2 * np.sin(2 * math.pi * (200 * t + 2000 * t * t))
left = 0.4 * np.sin(2 * math.pi * 440 * t) + 0.2 * np.sin(2 * math.pi * 1234.5 * t) + chirp + 0.03 * rng.standard_normal(N)
right = 0.35 * np.sin(2 * math.pi * 660 * t) + 0.15 * np.sin(2 * math.pi * 97 * t) + 0.03 * rng.standard_normal(N)
env = np.minimum(1.0, np.minimum(t / 0.01, (0.3 - t) / 0.01))  # no clicks at the ends (lossy coders)
left *= env
right *= env
mono = np.clip(left, -0.99, 0.99).astype(np.float32).reshape(-1, 1)
stereo = np.clip(np.stack([left, right], axis=1), -0.99, 0.99).astype(np.float32)


def write_wav_f32(path, data, rate):
    frames, ch = data.shape
    raw = data.astype("<f4").tobytes()
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(raw)) + b"WAVEfmt " +
                struct.pack("<IHHIIHH", 16, 3, ch, rate, rate * ch * 4, ch * 4, 32) + b"data" +
                struct.pack("<I", len(raw)) + raw)


# the source signals themselves (what the lossless files must decode to)
write_wav_f32(os.path.join(out, "source_mono.ref.wav"), mono, RATE)
write_wav_f32(os.path.join(out, "source_stereo.ref.wav"), stereo, RATE)

C = aud
cases = [
    ("mono_u8.wav", mono, C.FORMAT_U8, C.CONTAINER_WAV, C.CODEC_PCM, 0),
    ("mono_s16.wav", mono, C.FORMAT_S16, C.CONTAINER_WAV, C.CODEC_PCM, 0),
    ("stereo_s24.wav", stereo, C.FORMAT_S24, C.CONTAINER_WAV, C.CODEC_PCM, 0),
    ("stereo_f32.wav", stereo, C.FORMAT_FLOAT32, C.CONTAINER_WAV, C.CODEC_PCM, 0),
    ("mono_s16.flac", mono, C.FORMAT_S16, C.CONTAINER_FLAC, C.CODEC_FLAC, 0),
    ("stereo_s16.flac", stereo, C.FORMAT_S16, C.CONTAINER_FLAC, C.CODEC_FLAC, 0),
    ("stereo_s24.flac", stereo, C.FORMAT_S32, C.CONTAINER_FLAC, C.CODEC_FLAC, 0),
    ("stereo.mp3", stereo, C.FORMAT_S16, C.CONTAINER_MP3, C.CODEC_MP3, 192000),
    ("mono.mp3", mono, C.FORMAT_S16, C.CONTAINER_MP3, C.CODEC_MP3, 128000),
    ("stereo.ogg", stereo, C.FORMAT_FLOAT32, C.CONTAINER_OGG, C.CODEC_VORBIS, 192000),
    ("stereo.aac", stereo, C.FORMAT_FLOAT32, C.CONTAINER_AAC, C.CODEC_AAC, 192000),
    ("stereo_opus.ogg", stereo, C.FORMAT_FLOAT32, C.CONTAINER_OGG, C.CODEC_OPUS, 128000),
]
lines = []
for name, data, fmt, cont, codec, br in cases:
    path = os.path.join(out, name)
    snd = aud.Sound.buffer(data, RATE)
    rate = 48000 if codec == C.CODEC_OPUS else RATE  # Opus only codes 48 kHz
    if rate != RATE:
        snd = snd.resample(rate, aud.QUALITY_HIGH if hasattr(aud, "QUALITY_HIGH") else True)
    try:
        snd.write(path, rate, data.shape[1], fmt, cont, codec, br, 1024)
    except Exception as e:
        print("skip", name, e)
        continue
    dec = aud.Sound(path).data()
    write_wav_f32(path + ".ref.wav", dec.astype(np.float32), rate)
    lines.append("%s %d %d %d" % (name, dec.shape[0], dec.shape[1], rate))
    print(name, dec.shape, os.path.getsize(path))
with open(os.path.join(out, "refs.txt"), "w") as f:
    f.write("# file frames channels rate (what Blender's aud decodes, in <file>.ref.wav)\n")
    f.write("\n".join(lines) + "\n")

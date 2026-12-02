// Sound driving the animation (plan item I38; Blender's Bake Sound to F-Curves and the idea of Cinema 4D's Sound
// Effector): the loudness of one frequency band of a sound file, frame by frame, becomes the keys of an animation
// channel (one linear key per frame), so an object moves with the music.
//
// The band: a band-pass made of a 2nd order high-pass at the low frequency and a 2nd order low-pass at the high one
// (the biquads of Robert Bristow-Johnson's Audio EQ Cookbook, Q = 1/sqrt(2)); the absolute value followed by an envelope
// with attack and release times (Blender's options of the same names); per frame, the envelope's largest value inside
// the frame. 0 Hz low: no high-pass; high at or above half the sample rate: no low-pass.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "scene.h"

typedef struct SoundBakeSettings {
    float low_hz, high_hz;   // the band (0, 100000: everything; Blender's defaults)
    float attack_s;          // seconds for the envelope to rise (0.005)
    float release_s;         // seconds for it to fall (0.2)
    float amplitude;         // the envelope (0..1 for a full scale sound) times this (1)
    float offset;            // added to every key (0)
    bool additive;           // the keys add the envelope to the value the channel had (else they replace it)
} SoundBakeSettings;

void sound_bake_defaults(SoundBakeSettings* b);

// The band's envelope of a mono signal at `rate`, one value per frame: frame k covers [start_s + k / fps,
// start_s + (k + 1) / fps). out: `frames` values (0 past the end of the sound). False on bad arguments.
bool sound_band_envelope(const float* mono, int64_t n, int rate, const SoundBakeSettings* b, float fps, float start_s,
                         int frames, float* out);

// Bakes a sound file into a channel (AnimChannel: CH_LOC_X...) of an object's action on layer 0, from the scene's first
// frame to its last (the sound starts at the first frame): the channel's old keys in the range are replaced. Returns
// the number of keys, -1 with the reason in err (translated).
int sound_bake_channel(Scene* s, int object, int channel, const char* path, const SoundBakeSettings* b, char* err, int err_cap);

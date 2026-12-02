// The mixer of the sequencer's sound strips (Blender's aud::Sequence): a plan made from the scene on the main thread
// (the audible strips with their sounds, sample ranges and gains: immutable, shared with the audio thread), and the
// mixing of any range of samples of the scene's timeline from it, as stereo float.
//
// The scene's time maps to samples as sample = time * rate, time = frame / fps (Blender's: frame 0 at t = 0). A strip
// whose content begins at `start` plays its sound's sample 0 at scene sample round((start - content_start) * rate /
// fps) (+ the sound offset), and only inside its visible range [round(left * rate / fps), round(right * rate / fps)):
// both halves of a cut play exactly the samples of the whole strip.
//   - volume: the strip's value or curve (evaluated every AUDIO_MIX_BLOCK samples and interpolated linearly), times its
//     fades, times the scene volume;
//   - pan (-1..1): a balance (the far side down to 0 at +-1, the near side at 1: a centered sound plays at full level
//     in both channels, as Blender's);
//   - muted strips, muted channels and the channels left out by a solo are not in the plan.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "action.h"
#include "audio.h"

struct Scene;
struct Sequencer;

#define AUDIO_MIX_BLOCK 32

typedef struct MixStrip {
    AudioSound* sound;         // a reference (released with the plan)
    int64_t vis0, vis1;        // scene samples where it plays [vis0, vis1)
    int64_t origin;            // scene sample of the sound's sample 0
    float volume, pan;         // constant values (no curve)
    const FCurve* volume_curve; // NULL without keys (owned by the plan)
    const FCurve* pan_curve;
    double left, right;        // visible frames (fades)
    float fade_in, fade_out;   // frames
} MixStrip;

typedef struct MixPlan {
    int rate;
    double fps;
    float master;              // scene volume (0 when muted)
    int count;
    MixStrip* strips;
    FCurve* curves;            // copies of the strips' curves
    int curve_count;
    int64_t end;               // the last sample any strip plays (exclusive)
    uint64_t key;              // what it was made from (app: rebuild when it changes)
} MixPlan;

// The plan of the scene's sequencer at `rate` (the sounds acquired from the cache: still loading ones play silence
// until they are ready). NULL without strips or memory.
MixPlan* mix_plan_build(const struct Sequencer* q, double fps, int rate);
void mix_plan_free(MixPlan* p);
// A hash of what the plan depends on (strips, channels, sounds, fps, volume): equal = the plan can stay.
uint64_t mix_plan_key(const struct Sequencer* q, double fps, int rate);

// The scene's plan (plan item I13): the sequencer's strips plus the sounds of the NLA clips (nla.h: a strip's sound plays
// from the strip's first frame to its last, at its volume). NULL when nothing is audible. The key is 0 then.
MixPlan* mix_plan_build_scene(const struct Scene* s, double fps, int rate);
uint64_t mix_plan_key_scene(const struct Scene* s, double fps, int rate);

// Mixes n stereo frames of the scene starting at scene sample `pos` into out (2 * n floats, overwritten).
void audio_mix(const MixPlan* p, int64_t pos, int n, float* out);
// The whole range [first, first + n) mixed into a new buffer (stereo; channels 1 gives a mono downmix). The
// mixdown and the movie's audio track; NULL without memory.
float* audio_mix_range(const MixPlan* p, int64_t first, int64_t n, int channels);

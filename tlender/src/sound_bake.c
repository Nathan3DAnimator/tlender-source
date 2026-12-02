// Sound driving the animation (plan item I38): see sound_bake.h.
#include "sound_bake.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "action.h"
#include "anim.h"
#include "audio.h"
#include "i18n.h"

void sound_bake_defaults(SoundBakeSettings* b) {
    memset(b, 0, sizeof *b);
    b->low_hz = 0.0f;
    b->high_hz = 100000.0f;
    b->attack_s = 0.005f;
    b->release_s = 0.2f;
    b->amplitude = 1.0f;
}

// A 2nd order section (RBJ cookbook), normalized by a0
typedef struct Biquad {
    double b0, b1, b2, a1, a2;
    double x1, x2, y1, y2;
    bool on;
} Biquad;

static void biquad_set(Biquad* q, bool high, double f0, double rate) {
    memset(q, 0, sizeof *q);
    double w0 = 2.0 * 3.14159265358979323846 * f0 / rate;
    double cw = cos(w0), alpha = sin(w0) / (2.0 * 0.70710678118654752); // Q = 1/sqrt(2)
    double a0 = 1.0 + alpha;
    if (high) {
        q->b0 = (1.0 + cw) / 2.0 / a0;
        q->b1 = -(1.0 + cw) / a0;
        q->b2 = (1.0 + cw) / 2.0 / a0;
    } else {
        q->b0 = (1.0 - cw) / 2.0 / a0;
        q->b1 = (1.0 - cw) / a0;
        q->b2 = (1.0 - cw) / 2.0 / a0;
    }
    q->a1 = -2.0 * cw / a0;
    q->a2 = (1.0 - alpha) / a0;
    q->on = true;
}

static inline double biquad_run(Biquad* q, double x) {
    if (!q->on) return x;
    double y = q->b0 * x + q->b1 * q->x1 + q->b2 * q->x2 - q->a1 * q->y1 - q->a2 * q->y2;
    q->x2 = q->x1, q->x1 = x;
    q->y2 = q->y1, q->y1 = y;
    return y;
}

bool sound_band_envelope(const float* mono, int64_t n, int rate, const SoundBakeSettings* b, float fps, float start_s,
                         int frames, float* out) {
    if (!mono || n < 0 || rate <= 0 || fps <= 0.0f || frames < 0 || !out) return false;
    Biquad hp, lp;
    memset(&hp, 0, sizeof hp);
    memset(&lp, 0, sizeof lp);
    double nyq = 0.5 * rate;
    if (b->low_hz > 0.0f && b->low_hz < nyq) biquad_set(&hp, true, b->low_hz, rate);
    if (b->high_hz > 0.0f && b->high_hz < nyq * 0.999) biquad_set(&lp, false, b->high_hz, rate);
    // envelope follower: one-pole smoothing toward |x|, with the attack's time constant going up, the release's down
    double ka = b->attack_s > 0.0f ? exp(-1.0 / (b->attack_s * rate)) : 0.0;
    double kr = b->release_s > 0.0f ? exp(-1.0 / (b->release_s * rate)) : 0.0;
    for (int k = 0; k < frames; k++) out[k] = 0.0f;
    double env = 0.0;
    for (int64_t i = 0; i < n; i++) {
        double x = biquad_run(&lp, biquad_run(&hp, mono[i]));
        double a = fabs(x);
        env = a > env ? a + ka * (env - a) : a + kr * (env - a);
        double t = (double)i / rate - start_s;
        if (t < 0.0) continue;
        int64_t k = (int64_t)floor(t * fps);
        if (k >= frames) break;
        float v = (float)env * b->amplitude;
        if (v > out[k]) out[k] = v;
    }
    return true;
}

static float channel_value(const Object* o, int ch) {
    switch (ch) {
    case CH_LOC_X: return o->loc.x;
    case CH_LOC_Y: return o->loc.y;
    case CH_LOC_Z: return o->loc.z;
    case CH_ROT_X: return o->rot.x;
    case CH_ROT_Y: return o->rot.y;
    case CH_ROT_Z: return o->rot.z;
    case CH_SCALE_X: return o->scale.x;
    case CH_SCALE_Y: return o->scale.y;
    case CH_SCALE_Z: return o->scale.z;
    default: return 0.0f;
    }
}

int sound_bake_channel(Scene* s, int object, int channel, const char* path, const SoundBakeSettings* b, char* err, int err_cap) {
    if (object < 0 || object >= s->object_count || channel < CH_LOC_X || channel > CH_SCALE_Z) {
        snprintf(err, err_cap, "%s", TR("Escolha um objeto e um canal de localização, rotação ou escala"));
        return -1;
    }
    AudioPcm pcm;
    memset(&pcm, 0, sizeof pcm);
    char derr[160] = "";
    if (!path || !path[0] || !audio_decode_file(path, &pcm, derr, sizeof derr)) {
        snprintf(err, err_cap, TR("Não foi possível ler o som: %s"), derr[0] ? derr : (path ? path : ""));
        return -1;
    }
    float* mono = malloc(sizeof *mono * (size_t)(pcm.frames ? pcm.frames : 1));
    int f0 = s->frame_start, f1 = s->frame_end;
    int frames = f1 >= f0 ? f1 - f0 + 1 : 0;
    float* env = malloc(sizeof *env * (size_t)(frames ? frames : 1));
    int made = -1;
    if (mono && env) {
        for (int64_t i = 0; i < pcm.frames; i++) {
            float sum = 0.0f;
            for (int c = 0; c < pcm.channels; c++) sum += pcm.data[i * pcm.channels + c];
            mono[i] = sum / (float)pcm.channels;
        }
        float fps = s->fps > 0.0f ? s->fps : 24.0f;
        Action* a = sound_band_envelope(mono, pcm.frames, pcm.rate, b, fps, 0.0f, frames, env) ? anim_object_action(s, object, 0, true) : NULL;
        FCurve* c = a ? action_ensure_curve(a, NULL, channel, NULL) : NULL;
        if (c) {
            float base = b->additive ? channel_value(&s->objects[object], channel) : 0.0f;
            for (int k = c->count - 1; k >= 0; k--) // the old keys of the range go
                if (c->keys[k].frame >= (float)f0 - 0.01f && c->keys[k].frame <= (float)f1 + 0.01f) fcurve_delete_key(c, k);
            made = 0;
            for (int k = 0; k < frames; k++)
                if (fcurve_insert_ex(c, (float)(f0 + k), base + b->offset + env[k], INTERP_LINEAR, KEYTYPE_GENERATED) >= 0) made++;
            fcurve_handles_recalc(c);
            action_touch(a);
        } else {
            snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        }
    } else {
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
    }
    free(mono);
    free(env);
    audio_pcm_free(&pcm);
    return made;
}

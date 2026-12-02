// The sequencer's mixer (audio_mix.h).
#include "nla.h"
#include "scene.h"
#include "audio_mix.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "sequencer.h"

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

static uint64_t curve_hash(uint64_t h, const FCurve* c) {
    h = fnv(h, &c->count, sizeof c->count);
    for (int i = 0; i < c->count; i++) {
        const BezKey* k = &c->keys[i];
        h = fnv(h, &k->frame, sizeof k->frame * 6);
        h = fnv(h, &k->interp, 2);
    }
    h = fnv(h, &c->pre, 2);
    return fnv(h, &c->mute, sizeof c->mute);
}

static bool strip_audible(const Sequencer* q, const SeqStrip* s) {
    return !s->mute && s->type == SEQ_TYPE_SOUND && s->sound >= 0 && s->sound < q->sound_count &&
           seq_channel_audible(q, s->channel) && seq_strip_right(s) > seq_strip_left(s);
}

uint64_t mix_plan_key(const Sequencer* q, double fps, int rate) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &fps, sizeof fps);
    h = fnv(h, &rate, sizeof rate);
    float master = q->mute ? 0.0f : q->volume;
    h = fnv(h, &master, sizeof master);
    for (int i = 0; i < q->strip_count; i++) {
        const SeqStrip* s = &q->strips[i];
        if (!strip_audible(q, s)) continue;
        h = fnv(h, q->sounds[s->sound].path, strlen(q->sounds[s->sound].path));
        h = fnv(h, &s->start, sizeof(double) * 5);
        h = fnv(h, &s->sound_offset, sizeof(float) * 5);
        h = curve_hash(h, &s->volume_curve);
        h = curve_hash(h, &s->pan_curve);
    }
    return h;
}

static int64_t to_sample(double frame, double fps, int rate) { return (int64_t)llround(frame * rate / fps); }

MixPlan* mix_plan_build(const Sequencer* q, double fps, int rate) {
    if (!q || fps <= 0.0 || rate <= 0) return NULL;
    int n = 0, nc = 0;
    for (int i = 0; i < q->strip_count; i++)
        if (strip_audible(q, &q->strips[i])) {
            n++;
            nc += (q->strips[i].volume_curve.count > 0) + (q->strips[i].pan_curve.count > 0);
        }
    if (!n) return NULL;
    MixPlan* p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->rate = rate;
    p->fps = fps;
    p->master = q->mute ? 0.0f : q->volume;
    p->strips = calloc((size_t)n, sizeof *p->strips);
    p->curves = nc ? calloc((size_t)nc, sizeof *p->curves) : NULL;
    if (!p->strips || (nc && !p->curves)) {
        mix_plan_free(p);
        return NULL;
    }
    p->key = mix_plan_key(q, fps, rate);
    for (int i = 0; i < q->strip_count; i++) {
        const SeqStrip* s = &q->strips[i];
        if (!strip_audible(q, s)) continue;
        MixStrip* m = &p->strips[p->count++];
        m->sound = audio_sound_acquire(q->sounds[s->sound].path);
        m->left = seq_strip_left(s);
        m->right = seq_strip_right(s);
        m->vis0 = to_sample(m->left, fps, rate);
        m->vis1 = to_sample(m->right, fps, rate);
        m->origin = to_sample(s->start - s->content_start, fps, rate) - (int64_t)llround((double)s->sound_offset * rate);
        m->volume = s->volume;
        m->pan = s->pan;
        m->fade_in = s->fade_in;
        m->fade_out = s->fade_out;
        if (s->volume_curve.count && fcurve_copy(&p->curves[p->curve_count], &s->volume_curve))
            m->volume_curve = &p->curves[p->curve_count++];
        if (s->pan_curve.count && fcurve_copy(&p->curves[p->curve_count], &s->pan_curve))
            m->pan_curve = &p->curves[p->curve_count++];
        if (m->vis1 > p->end) p->end = m->vis1;
    }
    return p;
}

// --- The scene: the sequencer and the NLA clips' sounds ---------------------------------------------------------------

static bool clip_audible(const Scene* s, int track, const NlaStrip* st) {
    return st->sound[0] && !st->mute && st->sound_volume > 0.0f && st->end > st->start && nla_track_enabled(s, track);
}

static int clip_count(const Scene* s) {
    int n = 0;
    for (int t = 0; t < nla_track_total(s); t++) {
        const NlaTrack* tr = nla_track_c(s, t);
        for (int k = 0; k < tr->count; k++) n += clip_audible(s, t, &tr->strips[k]);
    }
    return n;
}

static bool seq_any_audible(const Sequencer* q) {
    for (int i = 0; q && i < q->strip_count; i++)
        if (strip_audible(q, &q->strips[i])) return true;
    return false;
}

uint64_t mix_plan_key_scene(const Scene* s, double fps, int rate) {
    const Sequencer* q = s->seq;
    bool seq = seq_any_audible(q);
    if (!seq && !clip_count(s)) return 0;
    uint64_t h = seq ? mix_plan_key(q, fps, rate) : 1469598103934665603ull;
    h = fnv(h, &fps, sizeof fps);
    h = fnv(h, &rate, sizeof rate);
    float master = q ? (q->mute ? 0.0f : q->volume) : 1.0f;
    h = fnv(h, &master, sizeof master);
    for (int t = 0; t < nla_track_total(s); t++) {
        const NlaTrack* tr = nla_track_c(s, t);
        for (int k = 0; k < tr->count; k++) {
            const NlaStrip* st = &tr->strips[k];
            if (!clip_audible(s, t, st)) continue;
            h = fnv(h, st->sound, strlen(st->sound));
            h = fnv(h, &st->start, sizeof st->start);
            h = fnv(h, &st->end, sizeof st->end);
            h = fnv(h, &st->sound_volume, sizeof st->sound_volume);
        }
    }
    return h ? h : 1;
}

MixPlan* mix_plan_build_scene(const Scene* s, double fps, int rate) {
    if (fps <= 0.0 || rate <= 0) return NULL;
    const Sequencer* q = s->seq;
    int clips = clip_count(s);
    MixPlan* p = seq_any_audible(q) ? mix_plan_build(q, fps, rate) : NULL;
    if (!clips) return p;
    if (!p) {
        p = calloc(1, sizeof *p);
        if (!p) return NULL;
        p->rate = rate;
        p->fps = fps;
        p->master = q ? (q->mute ? 0.0f : q->volume) : 1.0f;
    }
    MixStrip* ms = realloc(p->strips, sizeof *ms * (size_t)(p->count + clips));
    if (!ms) return p;
    p->strips = ms;
    for (int t = 0; t < nla_track_total(s); t++) {
        const NlaTrack* tr = nla_track_c(s, t);
        for (int k = 0; k < tr->count; k++) {
            const NlaStrip* st = &tr->strips[k];
            if (!clip_audible(s, t, st)) continue;
            MixStrip* m = &p->strips[p->count++];
            memset(m, 0, sizeof *m);
            m->sound = audio_sound_acquire(st->sound);
            m->left = st->start;
            m->right = st->end;
            m->vis0 = to_sample(m->left, fps, rate);
            m->vis1 = to_sample(m->right, fps, rate);
            m->origin = m->vis0; // the sound starts with the clip
            m->volume = st->sound_volume;
            if (m->vis1 > p->end) p->end = m->vis1;
        }
    }
    p->key = mix_plan_key_scene(s, fps, rate);
    return p;
}

void mix_plan_free(MixPlan* p) {
    if (!p) return;
    for (int i = 0; i < p->count; i++) audio_sound_release(p->strips[i].sound);
    for (int i = 0; i < p->curve_count; i++) fcurve_free(&p->curves[i]);
    free(p->curves);
    free(p->strips);
    free(p);
}

// Gain and pan of a strip at a scene sample
static void strip_gain(const MixPlan* p, const MixStrip* m, int64_t sample, float* gain, float* pan) {
    double frame = (double)sample * p->fps / p->rate;
    float v = m->volume_curve ? fcurve_eval(m->volume_curve, (float)frame) : m->volume;
    double f = 1.0;
    if (m->fade_in > 0.0f) {
        double t = (frame - m->left) / m->fade_in;
        if (t < f) f = t;
    }
    if (m->fade_out > 0.0f) {
        double t = (m->right - frame) / m->fade_out;
        if (t < f) f = t;
    }
    if (f < 0.0) f = 0.0;
    if (v < 0.0f) v = 0.0f;
    *gain = v * (float)f * p->master;
    float pn = m->pan_curve ? fcurve_eval(m->pan_curve, (float)frame) : m->pan;
    *pan = pn < -1.0f ? -1.0f : pn > 1.0f ? 1.0f : pn;
}

void audio_mix(const MixPlan* p, int64_t pos, int n, float* out) {
    memset(out, 0, (size_t)n * 2 * sizeof(float));
    if (!p || n <= 0) return;
    int64_t end = pos + n;
    for (int k = 0; k < p->count; k++) {
        const MixStrip* m = &p->strips[k];
        AudioSound* snd = m->sound;
        if (!snd || snd->state != AUDIO_SOUND_READY) continue;
        int64_t a = pos > m->vis0 ? pos : m->vis0, b = end < m->vis1 ? end : m->vis1;
        // the sound's own extent
        int64_t sa = m->origin, sb = m->origin + snd->frames;
        if (a < sa) a = sa;
        if (b > sb) b = sb;
        if (a >= b) continue;
        const float* data = snd->data;
        int ch = snd->channels;
        int64_t blk = (a / AUDIO_MIX_BLOCK) * AUDIO_MIX_BLOCK;
        float g0, p0, g1, p1;
        strip_gain(p, m, blk, &g0, &p0);
        for (; blk < b; blk += AUDIO_MIX_BLOCK) {
            strip_gain(p, m, blk + AUDIO_MIX_BLOCK, &g1, &p1);
            int64_t s0 = blk > a ? blk : a, s1 = blk + AUDIO_MIX_BLOCK < b ? blk + AUDIO_MIX_BLOCK : b;
            for (int64_t s = s0; s < s1; s++) {
                float t = (float)(s - blk) * (1.0f / AUDIO_MIX_BLOCK);
                float g = g0 + (g1 - g0) * t, pn = p0 + (p1 - p0) * t;
                float gl = pn > 0.0f ? 1.0f - pn : 1.0f, gr = pn < 0.0f ? 1.0f + pn : 1.0f;
                const float* x = data + (s - m->origin) * ch;
                float l = x[0], r = ch > 1 ? x[1] : x[0];
                float* o = out + (s - pos) * 2;
                o[0] += l * g * gl;
                o[1] += r * g * gr;
            }
            g0 = g1;
            p0 = p1;
        }
    }
}

float* audio_mix_range(const MixPlan* p, int64_t first, int64_t n, int channels) {
    if (n < 0) n = 0;
    float* out = malloc((size_t)(n > 0 ? n : 1) * 2 * sizeof(float));
    if (!out) return NULL;
    const int chunk = 65536;
    for (int64_t i = 0; i < n; i += chunk) {
        int len = (int)(n - i < chunk ? n - i : chunk);
        audio_mix(p, first + i, len, out + i * 2);
    }
    if (channels == 1)
        for (int64_t i = 0; i < n; i++) out[i] = 0.5f * (out[2 * i] + out[2 * i + 1]);
    return out;
}

#include "nla.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "armature.h"
#include "i18n.h"

#define NCH 10 // transform channels, anim.c's order: loc xyz, rot xyz, scale xyz, rot w
#define ROT_BITS ((1u << CH_ROT_X) | (1u << CH_ROT_Y) | (1u << CH_ROT_Z) | (1u << CH_ROT_W))
#define FRAME_EPS 1e-4f

// ---------------------------------------------------------------------------
// Data
// ---------------------------------------------------------------------------

void nla_strip_init(NlaStrip* st, const char* name) {
    memset(st, 0, sizeof *st);
    snprintf(st->name, sizeof st->name, "%s", name ? name : "");
    st->action = -1;
    st->scale = st->repeat = 1.0f;
    st->influence = 1.0f;
    st->sound_volume = 1.0f;
    fcurve_init(&st->influence_curve, "", CH_PROP, "influence");
    fcurve_init(&st->time_curve, "", CH_PROP, "strip_time");
}

void nla_strip_free(NlaStrip* st) {
    fcurve_free(&st->influence_curve);
    fcurve_free(&st->time_curve);
}

bool nla_strip_copy(NlaStrip* dst, const NlaStrip* src) {
    *dst = *src;
    memset(&dst->influence_curve, 0, sizeof dst->influence_curve);
    memset(&dst->time_curve, 0, sizeof dst->time_curve);
    bool ok = fcurve_copy(&dst->influence_curve, &src->influence_curve);
    ok = fcurve_copy(&dst->time_curve, &src->time_curve) && ok;
    return ok;
}

static void track_free(NlaTrack* t) {
    for (int i = 0; i < t->count; i++) nla_strip_free(&t->strips[i]);
    free(t->strips);
    t->strips = NULL;
    t->count = t->cap = 0;
}

void nla_free(NlaData* d) {
    if (!d) return;
    for (int i = 0; i < d->count; i++) track_free(&d->tracks[i]);
    free(d->tracks);
    free(d);
}

static bool track_copy(NlaTrack* dst, const NlaTrack* src) {
    *dst = *src;
    dst->strips = NULL;
    dst->count = dst->cap = 0;
    if (!src->count) return true;
    dst->strips = calloc((size_t)src->count, sizeof *dst->strips);
    if (!dst->strips) return false;
    dst->cap = src->count;
    for (int i = 0; i < src->count; i++) {
        nla_strip_copy(&dst->strips[i], &src->strips[i]);
        dst->count++;
    }
    return true;
}

NlaData* nla_copy(const NlaData* d) {
    if (!d || !d->count) return NULL;
    NlaData* c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->tracks = calloc((size_t)d->count, sizeof *c->tracks);
    if (!c->tracks) {
        free(c);
        return NULL;
    }
    c->cap = d->count;
    for (int i = 0; i < d->count; i++) {
        if (!track_copy(&c->tracks[i], &d->tracks[i])) break;
        c->count++;
    }
    return c;
}

int nla_track_total(const Scene* s) { return s->nla ? s->nla->count : 0; }

NlaTrack* nla_track(Scene* s, int track) { return s->nla && track >= 0 && track < s->nla->count ? &s->nla->tracks[track] : NULL; }

const NlaTrack* nla_track_c(const Scene* s, int track) {
    return s->nla && track >= 0 && track < s->nla->count ? &s->nla->tracks[track] : NULL;
}

int nla_object_track_count(const Scene* s, int object) {
    int n = 0;
    for (int i = 0; i < nla_track_total(s); i++) n += s->nla->tracks[i].object == object;
    return n;
}

int nla_object_track(const Scene* s, int object, int k) {
    for (int i = 0; i < nla_track_total(s); i++)
        if (s->nla->tracks[i].object == object && k-- == 0) return i;
    return -1;
}

bool nla_object_has(const Scene* s, int object) {
    for (int i = 0; i < nla_track_total(s); i++)
        if (s->nla->tracks[i].object == object && s->nla->tracks[i].count) return true;
    return false;
}

int nla_track_add(Scene* s, int object, const char* name) {
    if (object < 0 || object >= s->object_count) return -1;
    if (!s->nla) {
        s->nla = calloc(1, sizeof *s->nla);
        if (!s->nla) return -1;
    }
    NlaData* d = s->nla;
    if (d->count >= d->cap) {
        int cap = d->cap ? d->cap * 2 : 8;
        NlaTrack* nt = realloc(d->tracks, sizeof *nt * (size_t)cap);
        if (!nt) return -1;
        d->tracks = nt;
        d->cap = cap;
    }
    NlaTrack* t = &d->tracks[d->count];
    memset(t, 0, sizeof *t);
    t->object = object;
    // The name unique among the object's tracks: "NlaTrack", "NlaTrack.001"...
    const char* base = name && name[0] ? name : "NlaTrack";
    char stem[TL_NLA_NAME_LEN];
    snprintf(stem, sizeof stem, "%.*s", (int)sizeof stem - 5, base);
    for (int n = 0;; n++) {
        if (n == 0) snprintf(t->name, sizeof t->name, "%s", stem);
        else snprintf(t->name, sizeof t->name, "%s.%03d", stem, n);
        bool taken = false;
        for (int i = 0; i < d->count && !taken; i++)
            taken = d->tracks[i].object == object && strcmp(d->tracks[i].name, t->name) == 0;
        if (!taken) break;
    }
    return d->count++;
}

void nla_track_remove(Scene* s, int track) {
    NlaTrack* t = nla_track(s, track);
    if (!t) return;
    track_free(t);
    NlaData* d = s->nla;
    memmove(&d->tracks[track], &d->tracks[track + 1], sizeof *d->tracks * (size_t)(d->count - track - 1));
    d->count--;
    if (!d->count) {
        nla_free(d);
        s->nla = NULL;
    }
}

int nla_track_move(Scene* s, int track, int dir) {
    NlaTrack* t = nla_track(s, track);
    if (!t || !dir) return -1;
    int step = dir > 0 ? 1 : -1, j = track + step;
    while (j >= 0 && j < s->nla->count && s->nla->tracks[j].object != t->object) j += step;
    if (j < 0 || j >= s->nla->count) return -1;
    NlaTrack tmp = s->nla->tracks[j];
    s->nla->tracks[j] = *t;
    s->nla->tracks[track] = tmp;
    return j;
}

bool nla_track_enabled(const Scene* s, int track) {
    const NlaTrack* t = nla_track_c(s, track);
    if (!t || t->mute) return false;
    if (t->solo) return true;
    for (int i = 0; i < s->nla->count; i++)
        if (s->nla->tracks[i].object == t->object && s->nla->tracks[i].solo) return false;
    return true;
}

// ---------------------------------------------------------------------------
// Strips
// ---------------------------------------------------------------------------

static float act_length(const NlaStrip* st) {
    float l = st->act_end - st->act_start;
    return fabsf(l) < 1e-6f ? 1.0f : l; // a one-frame action lasts a frame (Blender)
}

void nla_strip_update_end(NlaStrip* st) {
    if (!(st->scale > 0.0f)) st->scale = 1.0f;
    if (!(st->repeat > 0.0f)) st->repeat = 1.0f;
    st->end = st->start + act_length(st) * st->scale * st->repeat;
}

bool nla_track_room(const NlaTrack* t, float start, float end, int ignore) {
    for (int i = 0; i < t->count; i++) {
        if (i == ignore) continue;
        if (start < t->strips[i].end - FRAME_EPS && end > t->strips[i].start + FRAME_EPS) return false;
    }
    return true;
}

int nla_strip_insert(Scene* s, int track, NlaStrip* src) {
    NlaTrack* t = nla_track(s, track);
    if (!t || !nla_track_room(t, src->start, src->end, -1)) return -1;
    if (t->count >= t->cap) {
        int cap = t->cap ? t->cap * 2 : 4;
        NlaStrip* ns = realloc(t->strips, sizeof *ns * (size_t)cap);
        if (!ns) return -1;
        t->strips = ns;
        t->cap = cap;
    }
    int at = 0;
    while (at < t->count && t->strips[at].start < src->start) at++;
    memmove(&t->strips[at + 1], &t->strips[at], sizeof *t->strips * (size_t)(t->count - at));
    t->strips[at] = *src;
    t->count++;
    return at;
}

int nla_strip_add(Scene* s, int track, int action, float start) {
    const Action* a = scene_action_c(s, action);
    if (!a) return -1;
    NlaStrip st;
    nla_strip_init(&st, a->name);
    st.action = action;
    action_clip_range(a, &st.act_start, &st.act_end);
    st.start = start;
    nla_strip_update_end(&st);
    int at = nla_strip_insert(s, track, &st);
    if (at < 0) nla_strip_free(&st);
    return at;
}

void nla_strip_remove(Scene* s, int track, int strip) {
    NlaTrack* t = nla_track(s, track);
    if (!t || strip < 0 || strip >= t->count) return;
    nla_strip_free(&t->strips[strip]);
    memmove(&t->strips[strip], &t->strips[strip + 1], sizeof *t->strips * (size_t)(t->count - strip - 1));
    t->count--;
}

static NlaStrip* strip_at(Scene* s, int track, int strip) {
    NlaTrack* t = nla_track(s, track);
    return t && strip >= 0 && strip < t->count ? &t->strips[strip] : NULL;
}

float nla_strip_move(Scene* s, int track, int strip, float start) {
    NlaStrip* st = strip_at(s, track, strip);
    if (!st) return 0.0f;
    NlaTrack* t = nla_track(s, track);
    float len = st->end - st->start;
    // Strips stay in order: the move stops at the neighbors
    float lo = strip > 0 ? t->strips[strip - 1].end : -1e9f;
    float hi = strip + 1 < t->count ? t->strips[strip + 1].start - len : 1e9f;
    if (hi < lo) hi = lo;
    start = start < lo ? lo : (start > hi ? hi : start);
    float d = start - st->start;
    st->start = start;
    st->end = start + len;
    // The strip's own curves are over scene frames: they go with it
    FCurve* cs[2] = { &st->influence_curve, &st->time_curve };
    for (int c = 0; c < 2; c++)
        for (int k = 0; k < cs[c]->count; k++) {
            BezKey* key = &cs[c]->keys[k];
            key->frame += d;
            key->lx += d;
            key->rx += d;
        }
    return start;
}

static float room_after(const NlaTrack* t, int strip) {
    return strip + 1 < t->count ? t->strips[strip + 1].start - t->strips[strip].start : 1e9f;
}

float nla_strip_set_scale(Scene* s, int track, int strip, float scale) {
    NlaStrip* st = strip_at(s, track, strip);
    if (!st) return 1.0f;
    float unit = act_length(st) * st->repeat, most = room_after(nla_track(s, track), strip) / unit;
    if (scale < 0.0001f) scale = 0.0001f;
    if (scale > most) scale = most;
    st->scale = scale;
    nla_strip_update_end(st);
    return scale;
}

float nla_strip_set_repeat(Scene* s, int track, int strip, float repeat) {
    NlaStrip* st = strip_at(s, track, strip);
    if (!st) return 1.0f;
    float unit = act_length(st) * st->scale, most = room_after(nla_track(s, track), strip) / unit;
    if (repeat < 0.01f) repeat = 0.01f;
    if (repeat > most) repeat = most;
    st->repeat = repeat;
    nla_strip_update_end(st);
    return repeat;
}

int nla_strip_to_track(Scene* s, int track, int strip, int dst_track) {
    NlaTrack* t = nla_track(s, track);
    NlaTrack* d = nla_track(s, dst_track);
    if (!t || !d || track == dst_track || strip < 0 || strip >= t->count || d->object != t->object || d->lock) return -1;
    NlaStrip st = t->strips[strip];
    if (!nla_track_room(d, st.start, st.end, -1)) return -1;
    int at = nla_strip_insert(s, dst_track, &st);
    if (at < 0) return -1;
    t = nla_track(s, track);
    memmove(&t->strips[strip], &t->strips[strip + 1], sizeof *t->strips * (size_t)(t->count - strip - 1));
    t->count--;
    return at;
}

void nla_select_all(Scene* s, int object, bool select) {
    for (int i = 0; i < nla_track_total(s); i++) {
        NlaTrack* t = &s->nla->tracks[i];
        if (object >= 0 && t->object != object) continue;
        for (int k = 0; k < t->count; k++) t->strips[k].select = select;
    }
}

int nla_strip_duplicate(Scene* s, int track, int strip) {
    NlaStrip* src = strip_at(s, track, strip);
    if (!src) return -1;
    NlaStrip copy;
    if (!nla_strip_copy(&copy, src)) {
        nla_strip_free(&copy);
        return -1;
    }
    int object = s->nla->tracks[track].object;
    int nt = nla_track_add(s, object, NULL);
    if (nt < 0 || nla_strip_insert(s, nt, &copy) < 0) {
        nla_strip_free(&copy);
        if (nt >= 0) nla_track_remove(s, nt);
        return -1;
    }
    // Right above the source track
    int at = nt;
    for (;;) {
        int below = -1;
        for (int j = at - 1; j >= 0 && below < 0; j--)
            if (s->nla->tracks[j].object == object) below = j;
        if (below < 0 || below == track) break;
        int moved = nla_track_move(s, at, -1);
        if (moved < 0) break;
        at = moved;
    }
    return at;
}

bool nla_strip_split(Scene* s, int track, int strip, float frame) {
    NlaStrip* st = strip_at(s, track, strip);
    if (!st || frame <= st->start + FRAME_EPS || frame >= st->end - FRAME_EPS) return false;
    if (fabsf(st->repeat - 1.0f) > 1e-5f || st->use_time) return false;
    NlaStrip b;
    if (!nla_strip_copy(&b, st)) {
        nla_strip_free(&b);
        return false;
    }
    float mid = nla_strip_time(st, frame); // the action frame at the cut
    float end = st->end;
    if (st->reversed) {
        st->act_start = mid;
        b.act_end = mid;
    } else {
        st->act_end = mid;
        b.act_start = mid;
    }
    st->end = frame;
    st->blend_out = 0.0f;
    b.start = frame;
    b.end = end;
    b.blend_in = 0.0f;
    b.enter = NLA_ENTER_BLEND;
    b.match_bone[0] = 0; // the halves already follow each other
    if (nla_strip_insert(s, track, &b) < 0) { // no room (rounding): undo
        st = strip_at(s, track, strip);
        st->end = end;
        if (st->reversed) st->act_start = b.act_start;
        else st->act_end = b.act_end;
        nla_strip_free(&b);
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Time and influence
// ---------------------------------------------------------------------------

float nla_strip_time(const NlaStrip* st, float frame) {
    float len = act_length(st), scale = st->scale > 0.0f ? st->scale : 1.0f;
    if (st->use_time && st->time_curve.count) {
        float t = fcurve_eval(&st->time_curve, frame);
        // Cyclic: the remainder inside the action's length, counted from 0 and not from the action's start (what
        // Blender does, measured on tests/data/nla: a file's warped clip plays the same here)
        if (st->time_cyclic) t = fmodf(t - st->act_start, len);
        return t;
    }
    // The last frame of a whole number of repeats shows the action's last frame, not its first again
    bool at_end = fabsf(frame - st->end) < FRAME_EPS && fabsf(st->repeat - floorf(st->repeat + 0.5f)) < 1e-5f;
    float into = fmodf(frame - st->start, len * scale) / scale;
    if (st->reversed) return at_end ? st->act_start : st->act_end - into;
    return at_end ? st->act_end : st->act_start + into;
}

float nla_strip_influence(const NlaStrip* st, float frame) {
    if (st->use_influence) {
        float v = st->influence_curve.count ? fcurve_eval(&st->influence_curve, frame) : st->influence;
        return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    }
    float in = st->enter == NLA_ENTER_INERTIAL ? 0.0f : fabsf(st->blend_in), out = fabsf(st->blend_out);
    if (in > 0.0f && frame <= st->start + in) return fabsf(frame - st->start) / in;
    if (out > 0.0f && frame >= st->end - out) return fabsf(st->end - frame) / out;
    return 1.0f;
}

// skip: a strip taken as absent (NULL: none). prefer: a strip that plays wherever it covers the frame (NULL: none):
// on the frame two clips share, the cut, the first one plays; matching a bone and inertialization look at the second.
static int track_strip_at(const NlaTrack* t, float frame, float* eval_frame, const NlaStrip* skip, const NlaStrip* prefer) {
    int found = -1, side = 0, prev = -1; // side: -1 before the strip, +1 after it
    if (prefer && prefer >= t->strips && prefer < t->strips + t->count && frame >= prefer->start && frame <= prefer->end) {
        if (eval_frame) *eval_frame = frame;
        return (int)(prefer - t->strips);
    }
    for (int i = 0; i < t->count; i++) {
        const NlaStrip* st = &t->strips[i];
        if (st == skip) continue;
        if (frame >= st->start && frame <= st->end) {
            found = i;
            break;
        }
        if (frame < st->start) {
            found = prev < 0 ? i : prev;
            side = prev < 0 ? -1 : 1;
            break;
        }
        prev = i;
    }
    if (found < 0 && prev >= 0) {
        found = prev;
        side = 1;
    }
    if (found < 0) return -1;
    const NlaStrip* st = &t->strips[found];
    float ef = frame;
    if (side < 0) {
        if (st->extend != NLA_EXTEND_HOLD) return -1;
        ef = st->start;
    } else if (side > 0) {
        if (st->extend == NLA_EXTEND_NOTHING) return -1;
        ef = st->end;
    }
    if (eval_frame) *eval_frame = ef;
    return found;
}

int nla_track_strip_at(const NlaTrack* t, float frame, float* eval_frame) { return track_strip_at(t, frame, eval_frame, NULL, NULL); }

static int playing(const Scene* s, int object, float frame, const NlaStrip* skip, const NlaStrip* prefer, NlaPlay* out, int cap) {
    int n = 0;
    for (int i = 0; i < nla_track_total(s) && n < cap; i++) {
        const NlaTrack* t = &s->nla->tracks[i];
        if (t->object != object || !nla_track_enabled(s, i)) continue;
        float ef = frame;
        int si = track_strip_at(t, frame, &ef, skip, prefer);
        if (si < 0) continue;
        const NlaStrip* st = &t->strips[si];
        const Action* a = scene_action_c(s, st->action);
        if (st->mute || !a) continue;
        float inf = nla_strip_influence(st, ef);
        if (inf <= 0.0f) continue; // no influence: as a muted strip (Blender)
        out[n].strip = st;
        out[n].action = a;
        out[n].track = i;
        out[n].frame = ef;
        out[n].time = nla_strip_time(st, ef);
        out[n].influence = inf;
        n++;
    }
    return n;
}

// Set while a bone is matched (nla_strip_match_bone): the strip plays on its first frame even next to another clip.
// g_skip: the strip is taken as absent (what the stack shows without it: the clip before, held or still playing).
static const NlaStrip* g_prefer;
static const NlaStrip* g_skip;

int nla_playing(const Scene* s, int object, float frame, NlaPlay* out, int cap) {
    return playing(s, object, frame, g_skip, g_prefer, out, cap);
}

// ---------------------------------------------------------------------------
// Blending
// ---------------------------------------------------------------------------

// q^t without picking a side of the sphere (Blender's pow of a unit quaternion: the angle scaled about the same axis).
static void quat_pow_raw(const float q[4], float t, float out[4]) {
    float w = q[0] < -1.0f ? -1.0f : (q[0] > 1.0f ? 1.0f : q[0]);
    float ang = t * acosf(w), s = sinf(ang);
    float l = sqrtf(q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    out[0] = cosf(ang);
    if (l < 1e-12f) {
        out[1] = out[2] = out[3] = 0.0f;
        return;
    }
    out[1] = q[1] / l * s;
    out[2] = q[2] / l * s;
    out[3] = q[3] / l * s;
}

static float blend_value(float lower, float strip, int blend, float inf) {
    switch (blend) {
    case NLA_BLEND_ADD: return lower + strip * inf;
    case NLA_BLEND_SUBTRACT: return lower - strip * inf;
    case NLA_BLEND_MULTIPLY: return inf * (lower * strip) + (1.0f - inf) * lower;
    default: return lower * (1.0f - inf) + strip * inf;
    }
}

void nla_blend(float* v, uint16_t* mask, const float* sv, uint16_t smask, int blend, float inf, bool is_bone) {
    if (!smask) return;
    // Channels first touched start from rest (a bone's rotation as a whole)
    uint16_t fresh = (uint16_t)(smask & ~*mask);
    if (is_bone && (smask & ROT_BITS) && (*mask & ROT_BITS) != ROT_BITS) fresh |= (uint16_t)(ROT_BITS & ~*mask);
    for (int ch = 0; ch < NCH; ch++)
        if (fresh & (1u << ch)) v[ch] = anim_channel_default(ch);
    *mask |= fresh;
    bool quat_combine = is_bone && blend == NLA_BLEND_COMBINE && (smask & ROT_BITS);
    for (int ch = 0; ch < NCH; ch++) {
        if (!(smask & (1u << ch))) continue;
        if (quat_combine && (ROT_BITS & (1u << ch))) continue;
        if (blend == NLA_BLEND_COMBINE) {
            bool scale = ch >= CH_SCALE_X && ch <= CH_SCALE_Z;
            if (scale) {
                float base = sv[ch];
                v[ch] *= base < 0.0f ? -powf(-base, inf) : powf(base, inf);
            } else {
                v[ch] += (sv[ch] - anim_channel_default(ch)) * inf;
            }
        } else {
            v[ch] = blend_value(v[ch], sv[ch], blend, inf);
        }
    }
    if (quat_combine) {
        static const int RC[4] = { CH_ROT_W, CH_ROT_X, CH_ROT_Y, CH_ROT_Z };
        float q[4] = { 1, 0, 0, 0 }, lower[4], p[4], out[4];
        for (int k = 0; k < 4; k++) {
            if (smask & (1u << RC[k])) q[k] = sv[RC[k]];
            lower[k] = v[RC[k]];
        }
        quat_normalize(q);
        quat_normalize(lower); // Blender normalizes both sides of a Combine
        quat_pow_raw(q, inf, p);
        quat_mul(lower, p, out);
        for (int k = 0; k < 4; k++) v[RC[k]] = out[k];
    }
}

float nla_curve_value(const Scene* s, const FCurve* c, float time) {
    return s->anim_stepped ? fcurve_eval_stepped(c, time) : fcurve_eval(c, time);
}

static const Armature* nla_armature(const Scene* s, int object) {
    return anim_object_armature((Scene*)s, object); // a lookup: nothing is changed
}

bool nla_strip_bone_offset(const Scene* s, int object, const NlaStrip* st, const char* bone, float out[3]) {
    if (!st->match_bone[0] || (st->match_offset[0] == 0.0f && st->match_offset[1] == 0.0f && st->match_offset[2] == 0.0f))
        return false;
    const Armature* a = nla_armature(s, object);
    int b = a ? armature_find_bone(a, bone) : -1;
    if (b < 0 || a->bones[b].parent >= 0) return false;
    const Bone* bn = &a->bones[b];
    const float* d = st->match_offset;
    if (bn->no_local_location) { // the channel is in the armature's axes
        memcpy(out, d, sizeof(float) * 3);
        return true;
    }
    for (int k = 0; k < 3; k++) // the rest axes are the columns of the rest matrix
        out[k] = bn->rest.m[k * 4] * d[0] + bn->rest.m[k * 4 + 1] * d[1] + bn->rest.m[k * 4 + 2] * d[2];
    return true;
}

// ---------------------------------------------------------------------------
// The stack
// ---------------------------------------------------------------------------

#define NLA_MAX_PLAY 64

// Per depth (the stack, and the stack at a clip's first frame for inertialization): a strip's values per target.
typedef struct EvalScratch {
    float (*sv)[NCH];
    uint16_t* smask;
    int* touched;
    const char** tname;
    int cap;
} EvalScratch;
static EvalScratch g_sc[2];

static bool scratch_reserve(EvalScratch* e, int targets) {
    if (targets <= e->cap) return true;
    int cap = targets * 2;
    float (*sv)[NCH] = realloc(e->sv, sizeof *sv * (size_t)cap);
    if (sv) e->sv = sv;
    uint16_t* sm = realloc(e->smask, sizeof *sm * (size_t)cap);
    if (sm) e->smask = sm;
    int* t = realloc(e->touched, sizeof *t * (size_t)cap);
    if (t) e->touched = t;
    const char** tn = realloc(e->tname, sizeof *tn * (size_t)cap);
    if (tn) e->tname = tn;
    if (!sv || !sm || !t || !tn) return false;
    memset(e->smask, 0, sizeof *e->smask * (size_t)cap);
    e->cap = cap;
    return true;
}

typedef struct StackEval {
    const Scene* s;
    int object, targets;
    bool bone0; // target 0 is a bone (the single-target evaluation of a bone)
    NlaFindTarget find;
    void* user;
} StackEval;

static float inertial_decay(const NlaStrip* st, float frame) {
    float x = (frame - st->start) / st->blend_in;
    x = x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
    return 1.0f - x * x * (3.0f - 2.0f * x); // the AnimGraph's inertialization curve (animgraph.c)
}

static bool strip_inertial_now(const NlaStrip* st, float frame) {
    return st->enter == NLA_ENTER_INERTIAL && st->blend_in > 0.0f && frame >= st->start && frame < st->start + st->blend_in;
}

// The stack up to top_track (-1: all), one strip taken as absent (NULL: none). depth 1: the stack at a clip's first
// frame, for its inertialization (no further recursion).
static void eval_stack(const StackEval* e, float frame, int top_track, const NlaStrip* skip, const NlaStrip* prefer, int depth,
                       NlaAcc* acc) {
    const Scene* s = e->s;
    EvalScratch* sc = &g_sc[depth];
    if (!scratch_reserve(sc, e->targets)) return;
    // Every channel some strip of an enabled track animates is the stack's, playing or not: it rests when nothing
    // plays it (so a frame's result never depends on the frame shown before).
    for (int i = 0; i < nla_track_total(s); i++) {
        const NlaTrack* t = &s->nla->tracks[i];
        if (t->object != e->object || !nla_track_enabled(s, i)) continue;
        if (top_track >= 0 && i > top_track) break;
        for (int k = 0; k < t->count; k++) {
            const Action* a = scene_action_c(s, t->strips[k].action);
            if (!a) continue;
            for (int c = 0; c < a->curve_count; c++) {
                const FCurve* cu = &a->curves[c];
                if (cu->channel >= NCH || cu->mute || cu->count == 0) continue;
                int tg = e->find(e->user, cu->bone);
                if (tg < 0) continue;
                bool is_bone = tg > 0 || e->bone0;
                uint16_t bits = (uint16_t)(1u << cu->channel);
                if (is_bone && (bits & ROT_BITS)) bits = ROT_BITS;
                bits &= (uint16_t)~acc[tg].mask;
                if (!bits) continue;
                for (int ch = 0; ch < NCH; ch++)
                    if (bits & (1u << ch)) acc[tg].v[ch] = anim_channel_default(ch);
                acc[tg].mask |= bits;
            }
        }
    }
    NlaPlay plays[NLA_MAX_PLAY];
    int n = playing(s, e->object, frame, skip, prefer, plays, NLA_MAX_PLAY);
    for (int i = 0; i < n; i++) {
        const NlaPlay* p = &plays[i];
        if (top_track >= 0 && p->track > top_track) break;
        int touched = 0;
        for (int c = 0; c < p->action->curve_count; c++) {
            const FCurve* cu = &p->action->curves[c];
            if (cu->channel >= NCH || cu->mute || cu->count == 0) continue;
            int tg = e->find(e->user, cu->bone);
            if (tg < 0) continue;
            if (!sc->smask[tg]) {
                sc->touched[touched++] = tg;
                sc->tname[tg] = cu->bone;
            }
            sc->sv[tg][cu->channel] = nla_curve_value(s, cu, p->time);
            sc->smask[tg] |= (uint16_t)(1u << cu->channel);
        }
        bool inertial = depth == 0 && touched && strip_inertial_now(p->strip, p->frame);
        NlaAcc* with = NULL;
        NlaAcc* without = NULL;
        if (inertial) {
            // What the stack shows where the clip enters, with and without it: the difference fades away
            with = malloc(sizeof *with * (size_t)e->targets * 2);
            if (with) {
                without = with + e->targets;
                for (int t = 0; t < e->targets * 2; t++) {
                    for (int ch = 0; ch < NCH; ch++) with[t].v[ch] = anim_channel_default(ch);
                    with[t].mask = 0;
                }
                eval_stack(e, p->strip->start, p->track, NULL, p->strip, 1, with);
                eval_stack(e, p->strip->start, p->track, p->strip, NULL, 1, without);
            }
        }
        float k = inertial ? inertial_decay(p->strip, p->frame) : 0.0f;
        for (int j = 0; j < touched; j++) {
            int tg = sc->touched[j];
            bool is_bone = tg > 0 || e->bone0;
            uint16_t smask = sc->smask[tg];
            float* sv = sc->sv[tg];
            float off[3];
            if (is_bone && (smask & 7u) && nla_strip_bone_offset(s, e->object, p->strip, sc->tname[tg], off))
                for (int a = 0; a < 3; a++)
                    if (smask & (1u << a)) sv[a] += off[a];
            float* v = acc[tg].v;
            nla_blend(v, &acc[tg].mask, sv, smask, p->strip->blend, p->influence, is_bone);
            sc->smask[tg] = 0;
            if (!with) continue;
            uint16_t mo = without[tg].mask;
            for (int ch = 0; ch < NCH; ch++) {
                if (!(smask & (1u << ch)) || !(mo & (1u << ch))) continue;
                if (is_bone && (ROT_BITS & (1u << ch))) continue;
                v[ch] += (without[tg].v[ch] - with[tg].v[ch]) * k;
            }
            if (is_bone && (smask & ROT_BITS) && (mo & ROT_BITS)) {
                static const int RC[4] = { CH_ROT_W, CH_ROT_X, CH_ROT_Y, CH_ROT_Z };
                float qa[4], qb[4], cur[4], inv[4], d[4], part[4], out[4], id[4] = { 1, 0, 0, 0 };
                for (int c = 0; c < 4; c++) {
                    qa[c] = without[tg].v[RC[c]];
                    qb[c] = with[tg].v[RC[c]];
                    cur[c] = v[RC[c]];
                }
                quat_normalize(qa);
                quat_normalize(qb);
                quat_conjugate(qb, inv);
                quat_mul(qa, inv, d);
                quat_normalize(d);
                quat_slerp(id, d, k, part);
                quat_mul(part, cur, out);
                for (int c = 0; c < 4; c++) v[RC[c]] = out[c];
            }
        }
        free(with);
    }
}

void nla_eval_object(const Scene* s, int object, float frame, NlaAcc* acc, int targets, NlaFindTarget find, void* user) {
    if (!nla_object_has(s, object)) return;
    StackEval e = { s, object, targets, false, find, user };
    eval_stack(&e, frame, -1, g_skip, g_prefer, 0, acc);
}

static int find_single(void* user, const char* bone) { return strcmp(bone, (const char*)user) == 0 ? 0 : -1; }

void nla_eval_target(const Scene* s, int object, const char* bone, bool is_bone, float frame, float* v, uint16_t* mask) {
    if (!nla_object_has(s, object)) return;
    NlaAcc acc;
    memcpy(acc.v, v, sizeof acc.v);
    acc.mask = *mask;
    StackEval e = { s, object, 1, is_bone, find_single, (void*)(bone ? bone : "") };
    eval_stack(&e, frame, -1, g_skip, g_prefer, 0, &acc);
    memcpy(v, acc.v, sizeof acc.v);
    *mask = acc.mask;
}

bool nla_prop_value(const Scene* s, int object, const char* bone, const char* prop, float frame, float* value) {
    if (!nla_object_has(s, object)) return false;
    NlaPlay plays[64];
    int n = playing(s, object, frame, g_skip, g_prefer, plays, 64);
    bool found = false;
    // A constraint's influence rests at 1, everything else at 0
    float v = strncmp(prop, "con", 3) == 0 && !strstr(prop, ".w") ? 1.0f : 0.0f;
    for (int i = 0; i < n; i++) {
        const FCurve* c = action_find_curve_c(plays[i].action, bone ? bone : "", CH_PROP, prop);
        if (!c || c->mute || c->count == 0) continue;
        float x = nla_curve_value(s, c, plays[i].time), inf = plays[i].influence;
        int blend = plays[i].strip->blend;
        v = blend == NLA_BLEND_COMBINE ? v + x * inf : blend_value(v, x, blend, inf);
        found = true;
    }
    if (found) *value = v;
    return found;
}

// ---------------------------------------------------------------------------
// Layers and the stack
// ---------------------------------------------------------------------------

int nla_push_down(Scene* s, int object, int layer) {
    if (object < 0 || object >= s->object_count || layer < 0 || layer >= s->layer_count) return -1;
    int ai = s->objects[object].layer_action[layer];
    const Action* a = scene_action_c(s, ai);
    if (!a || !a->curve_count) return -1;
    int track = nla_track_add(s, object, layer == 0 ? NULL : s->layers[layer].name);
    if (track < 0) return -1;
    float a0 = 0, a1 = 0;
    action_clip_range(a, &a0, &a1);
    int si = nla_strip_add(s, track, ai, a0);
    if (si < 0) {
        nla_track_remove(s, track);
        return -1;
    }
    NlaStrip* st = &s->nla->tracks[track].strips[si];
    if (layer > 0) {
        const AnimLayer* L = &s->layers[layer];
        if (L->mode == LAYER_ADDITIVE)
            st->blend = L->rot_mode == LAYER_ROT_QUATERNION && L->scale_mode == LAYER_SCALE_MULTIPLY ? NLA_BLEND_COMBINE : NLA_BLEND_ADD;
        else st->blend = NLA_BLEND_REPLACE;
        if (L->weight_curve.count || L->weight < 1.0f) {
            st->use_influence = true;
            st->influence = L->weight < 0.0f ? 0.0f : (L->weight > 1.0f ? 1.0f : L->weight);
            if (L->weight_curve.count) {
                fcurve_free(&st->influence_curve);
                fcurve_copy(&st->influence_curve, &L->weight_curve);
                snprintf(st->influence_curve.prop, sizeof st->influence_curve.prop, "influence");
            }
        }
        s->nla->tracks[track].mute = L->mute;
    }
    s->objects[object].layer_action[layer] = -1;
    return track;
}

bool nla_strip_to_base(Scene* s, int track, int strip) {
    NlaStrip* st = strip_at(s, track, strip);
    if (!st) return false;
    Object* o = &s->objects[s->nla->tracks[track].object];
    if (o->layer_action[0] >= 0 && scene_action_c(s, o->layer_action[0])) return false;
    if (!scene_action_c(s, st->action)) return false;
    o->layer_action[0] = st->action;
    nla_strip_remove(s, track, strip);
    if (!s->nla->tracks[track].count) nla_track_remove(s, track);
    return true;
}

bool nla_object_range(const Scene* s, int object, float* start, float* end) {
    float lo = 1e30f, hi = -1e30f;
    for (int i = 0; i < nla_track_total(s); i++) {
        const NlaTrack* t = &s->nla->tracks[i];
        if (t->object != object) continue;
        for (int k = 0; k < t->count; k++) {
            if (t->strips[k].start < lo) lo = t->strips[k].start;
            if (t->strips[k].end > hi) hi = t->strips[k].end;
        }
    }
    if (lo > hi) return false;
    if (start) *start = lo;
    if (end) *end = hi;
    return true;
}

// ---------------------------------------------------------------------------
// Studio clips (I13)
// ---------------------------------------------------------------------------

static vec3 bone_head_at(Scene* s, int object, Armature* arm, int bone, float frame) {
    anim_evaluate_object(s, object, frame);
    armature_update(arm);
    return bone_pose_head(&arm->bones[bone]);
}

float nla_strip_match_bone(Scene* s, int track, int strip, const char* bone) {
    NlaStrip* st = strip_at(s, track, strip);
    if (!st) return -1.0f;
    int object = s->nla->tracks[track].object;
    memset(st->match_offset, 0, sizeof st->match_offset);
    st->match_bone[0] = 0;
    if (!bone || !bone[0]) return 0.0f;
    Armature* arm = anim_object_armature(s, object);
    int b = arm ? armature_find_bone(arm, bone) : -1;
    if (b < 0) return -1.0f;
    // The pose channels as they are: the evaluations below overwrite them
    int nb = arm->bone_count;
    vec3* loc = malloc(sizeof *loc * (size_t)nb * 2);
    float (*quat)[4] = malloc(sizeof *quat * (size_t)nb);
    if (!loc || !quat) {
        free(loc);
        free(quat);
        return -1.0f;
    }
    for (int i = 0; i < nb; i++) {
        loc[i] = arm->bones[i].loc;
        loc[nb + i] = arm->bones[i].scale;
        memcpy(quat[i], arm->bones[i].quat, sizeof quat[i]);
    }
    Object saved = s->objects[object];
    // Where the stack leaves the bone without the clip, and where the clip alone (fully in) puts it
    g_skip = st;
    vec3 before = bone_head_at(s, object, arm, b, st->start);
    g_skip = NULL;
    bool use_inf = st->use_influence;
    float inf = st->influence, blend_in = st->blend_in;
    int keys = st->influence_curve.count, enter = st->enter;
    st->use_influence = true;
    st->influence = 1.0f;
    st->influence_curve.count = 0;
    st->blend_in = 0.0f;
    st->enter = NLA_ENTER_BLEND;
    g_prefer = st; // on its first frame the clip before still plays: this one is asked for
    vec3 alone = bone_head_at(s, object, arm, b, st->start);
    g_prefer = NULL;
    st->use_influence = use_inf;
    st->influence = inf;
    st->influence_curve.count = keys;
    st->blend_in = blend_in;
    st->enter = enter;
    vec3 d = v3_sub(before, alone);
    st->match_offset[0] = d.x;
    st->match_offset[1] = d.y;
    st->match_offset[2] = d.z;
    snprintf(st->match_bone, sizeof st->match_bone, "%s", bone);
    for (int i = 0; i < nb; i++) {
        arm->bones[i].loc = loc[i];
        arm->bones[i].scale = loc[nb + i];
        memcpy(arm->bones[i].quat, quat[i], sizeof quat[i]);
    }
    s->objects[object].loc = saved.loc;
    s->objects[object].rot = saved.rot;
    s->objects[object].scale = saved.scale;
    armature_update(arm);
    free(loc);
    free(quat);
    return v3_len(d);
}

void nla_strip_time_warp_init(NlaStrip* st) {
    if (st->time_curve.count) return;
    fcurve_insert_ex(&st->time_curve, st->start, st->reversed ? st->act_end : st->act_start, INTERP_LINEAR, KEYTYPE_KEYFRAME);
    fcurve_insert_ex(&st->time_curve, st->end, st->reversed ? st->act_start : st->act_end, INTERP_LINEAR, KEYTYPE_KEYFRAME);
}

int nla_sounds_at(const Scene* s, float frame, float fps, NlaSound* out, int cap) {
    int n = 0;
    if (fps <= 0.0f) fps = 24.0f;
    for (int i = 0; i < nla_track_total(s) && n < cap; i++) {
        const NlaTrack* t = &s->nla->tracks[i];
        if (!nla_track_enabled(s, i)) continue;
        for (int k = 0; k < t->count && n < cap; k++) {
            const NlaStrip* st = &t->strips[k];
            if (!st->sound[0] || st->mute || frame < st->start || frame > st->end) continue;
            out[n].path = st->sound;
            out[n].seconds = (frame - st->start) / fps;
            out[n].volume = st->sound_volume;
            out[n].start_frame = st->start;
            n++;
        }
    }
    return n;
}

// ---------------------------------------------------------------------------
// Maintenance
// ---------------------------------------------------------------------------

void nla_objects_removed(Scene* s, const int* remap, int old_count) {
    for (int i = nla_track_total(s) - 1; i >= 0; i--) {
        NlaTrack* t = &s->nla->tracks[i];
        int o = t->object >= 0 && t->object < old_count ? remap[t->object] : -1;
        if (o < 0) nla_track_remove(s, i);
        else t->object = o;
    }
}

void nla_objects_duplicated(Scene* s, const int* copy_of, int count) {
    int n = nla_track_total(s);
    for (int i = 0; i < n; i++) {
        int o = s->nla->tracks[i].object;
        if (o < 0 || o >= count || copy_of[o] < 0) continue;
        int nt = nla_track_add(s, copy_of[o], s->nla->tracks[i].name);
        if (nt < 0) return;
        NlaTrack* src = &s->nla->tracks[i];
        NlaTrack* dst = &s->nla->tracks[nt];
        NlaTrack copy;
        if (!track_copy(&copy, src)) continue;
        copy.object = dst->object;
        snprintf(copy.name, sizeof copy.name, "%s", dst->name);
        *dst = copy;
    }
}

void nla_action_removed(Scene* s, int action) {
    for (int i = 0; i < nla_track_total(s); i++)
        for (int k = 0; k < s->nla->tracks[i].count; k++)
            if (s->nla->tracks[i].strips[k].action == action) s->nla->tracks[i].strips[k].action = -1;
}

int nla_action_users(const Scene* s, int action) {
    int n = 0;
    for (int i = 0; i < nla_track_total(s); i++)
        for (int k = 0; k < s->nla->tracks[i].count; k++) n += s->nla->tracks[i].strips[k].action == action;
    return n;
}

void nla_bone_renamed(Scene* s, int object, const char* from, const char* to) {
    for (int i = 0; i < nla_track_total(s); i++) {
        NlaTrack* t = &s->nla->tracks[i];
        if (t->object != object) continue;
        for (int k = 0; k < t->count; k++)
            if (strcmp(t->strips[k].match_bone, from) == 0)
                snprintf(t->strips[k].match_bone, sizeof t->strips[k].match_bone, "%s", to);
    }
}

void nla_merge(Scene* dst, Scene* src, int object_base, const int* act_of, int act_count) {
    for (int i = 0; i < nla_track_total(src); i++) {
        NlaTrack* t = &src->nla->tracks[i];
        int nt = nla_track_add(dst, object_base + t->object, t->name);
        if (nt < 0) continue;
        NlaTrack* d = &dst->nla->tracks[nt];
        char name[TL_NLA_NAME_LEN];
        snprintf(name, sizeof name, "%s", d->name);
        int object = d->object;
        *d = *t; // the strips move
        d->object = object;
        snprintf(d->name, sizeof d->name, "%s", name);
        memset(t, 0, sizeof *t);
        for (int k = 0; k < d->count; k++) {
            int a = d->strips[k].action;
            d->strips[k].action = a >= 0 && a < act_count ? act_of[a] : -1;
        }
    }
    nla_free(src->nla);
    src->nla = NULL;
}

void nla_validate(Scene* s) {
    for (int i = nla_track_total(s) - 1; i >= 0; i--) {
        NlaTrack* t = &s->nla->tracks[i];
        if (t->object < 0 || t->object >= s->object_count) {
            nla_track_remove(s, i);
            continue;
        }
        for (int k = 0; k < t->count; k++)
            if (!scene_action_c(s, t->strips[k].action)) t->strips[k].action = -1;
    }
}

const char* nla_blend_name(int blend) {
    static const char* names[NLA_BLEND_COUNT] = { N_("Substituir"), N_("Combinar"), N_("Somar"), N_("Subtrair"), N_("Multiplicar") };
    return blend >= 0 && blend < NLA_BLEND_COUNT ? names[blend] : "";
}

const char* nla_extend_name(int extend) {
    static const char* names[NLA_EXTEND_COUNT] = { N_("Segurar"), N_("Segurar para frente"), N_("Nada") };
    return extend >= 0 && extend < NLA_EXTEND_COUNT ? names[extend] : "";
}

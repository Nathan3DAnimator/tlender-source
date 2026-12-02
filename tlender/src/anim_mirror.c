// Mirroring a whole action across X: curves swap sides by bone name and flip their sign where the channel does
// (anim_mirror_action), and loops move in time by part of their length (fcurve_cycle_offset).
#include "anim_mirror.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armature_mirror.h"

void fcurve_negate(FCurve* c) {
    for (int k = 0; k < c->count; k++) {
        BezKey* key = &c->keys[k];
        key->value = -key->value;
        key->ly = -key->ly;
        key->ry = -key->ry;
    }
    c->noise_strength = -c->noise_strength; // the noise is added: negated with the curve
}

// Channels whose value changes sign on the other side. Bones: location x and the quaternion's y and z (Blender's
// flip of a pose channel); the object: location x and Euler y and z (a rotation mirrored across the YZ plane).
static bool channel_flips(int ch) { return ch == CH_LOC_X || ch == CH_ROT_Y || ch == CH_ROT_Z; }

// ---------------------------------------------------------------------------
// Time offset of a loop
// ---------------------------------------------------------------------------

static bool is_cyclic_extrap(int e) { return e == EXTRAP_CYCLE || e == EXTRAP_CYCLE_OFFSET || e == EXTRAP_PINGPONG; }

// The key keeps its handles where they are now (no recalculation moves them).
static void freeze(BezKey* k) {
    k->hl = HANDLE_FREE;
    k->hr = HANDLE_FREE;
}

static float bez(float a, float b, float c, float d, float t) {
    float u = 1.0f - t;
    return u * u * u * a + 3.0f * u * u * t * b + 3.0f * u * t * t * c + t * t * t * d;
}

static float bez_d(float a, float b, float c, float d, float t) {
    float u = 1.0f - t;
    return 3.0f * u * u * (b - a) + 6.0f * u * t * (c - b) + 3.0f * t * t * (d - c);
}

static float lerpf(float a, float b, float t) { return a + (b - a) * t; }

// Inserts a key at frame f (no key there yet) so the curve keeps its shape: the Bezier segment is split exactly (de
// Casteljau on the segment as fcurve_eval sees it), linear and constant ones keep their line; a key past the ends
// continues the extrapolation. The keys whose neighbors change keep their handles (frozen). Returns its index.
static int insert_keep_shape(FCurve* c, float f) {
    float v = fcurve_eval(c, f);
    if (c->noise_strength != 0.0f) { // the key holds the curve without its noise
        FCurve tmp = *c;
        tmp.noise_strength = 0.0f;
        v = fcurve_eval(&tmp, f);
    }
    int n = c->count;
    if (n == 0) return fcurve_insert(c, f, v);
    int before = fcurve_key_before(c, f);
    if (before >= 0 && before < n - 1) { // inside a segment
        BezKey k0 = c->keys[before], k1 = c->keys[before + 1];
        int interp = k0.interp;
        BezKey nk = k0;
        nk.frame = f;
        nk.value = v;
        nk.select = 0;
        nk.type = KEYTYPE_KEYFRAME;
        float l = (f - k0.frame) / 3.0f, r = (k1.frame - f) / 3.0f;
        float slope = (k1.value - k0.value) / (k1.frame - k0.frame);
        nk.lx = f - l;
        nk.rx = f + r;
        nk.ly = interp == INTERP_LINEAR ? v - slope * l : v;
        nk.ry = interp == INTERP_LINEAR ? v + slope * r : v;
        nk.hl = nk.hr = HANDLE_FREE;
        bool split = interp == INTERP_BEZIER;
        float q0x = 0, q0y = 0, q2x = 0, q2y = 0;
        if (split) {
            float x0 = k0.frame, y0 = k0.value, x1 = k0.rx, y1 = k0.ry, x2 = k1.lx, y2 = k1.ly, x3 = k1.frame, y3 = k1.value;
            float len = x3 - x0;
            bezpart_correct(x0, y0, &x1, &y1, &x2, &y2, x3, y3); // fcurve_eval's correction
            float lo = 0.0f, hi = 1.0f, t = len > 0.0f ? (f - x0) / len : 0.0f;
            for (int it = 0; it < 40; it++) {
                float x = bez(x0, x1, x2, x3, t) - f;
                if (fabsf(x) < 1e-7f) break;
                if (x > 0.0f) hi = t;
                else lo = t;
                float dx = bez_d(x0, x1, x2, x3, t);
                float nt = dx != 0.0f ? t - x / dx : -1.0f;
                t = (nt > lo && nt < hi) ? nt : 0.5f * (lo + hi);
            }
            float ax = lerpf(x0, x1, t), ay = lerpf(y0, y1, t), bx = lerpf(x1, x2, t), by = lerpf(y1, y2, t);
            float cx = lerpf(x2, x3, t), cy = lerpf(y2, y3, t);
            float dx = lerpf(ax, bx, t), dy = lerpf(ay, by, t), ex = lerpf(bx, cx, t), ey = lerpf(by, cy, t);
            nk.value = lerpf(dy, ey, t);
            nk.lx = dx;
            nk.ly = dy;
            nk.rx = ex;
            nk.ry = ey;
            nk.hl = nk.hr = HANDLE_ALIGNED; // in line by construction
            q0x = ax;
            q0y = ay;
            q2x = cx;
            q2y = cy;
        }
        int at = fcurve_insert_ex(c, f, nk.value, interp, KEYTYPE_KEYFRAME);
        if (at < 0) return -1;
        c->keys[at] = nk;
        BezKey* p = &c->keys[at - 1];
        BezKey* q = &c->keys[at + 1];
        *p = k0;
        *q = k1;
        freeze(p);
        freeze(q);
        if (split) {
            p->rx = q0x;
            p->ry = q0y;
            q->lx = q2x;
            q->ly = q2y;
        }
        return at;
    }
    // Past an end: the new segment continues the extrapolation (constant, or linear along the end's slope).
    bool after = before >= n - 1;
    BezKey end = after ? c->keys[n - 1] : c->keys[0];
    int extrap = after ? c->post : c->pre;
    int at = fcurve_insert_ex(c, f, v, extrap == EXTRAP_LINEAR ? INTERP_LINEAR : INTERP_CONSTANT, KEYTYPE_KEYFRAME);
    if (at < 0) return -1;
    BezKey* nk = &c->keys[at];
    nk->hl = nk->hr = HANDLE_FREE;
    nk->lx = f - 1.0f;
    nk->rx = f + 1.0f;
    nk->ly = nk->ry = v;
    BezKey* e = &c->keys[after ? at - 1 : at + 1];
    *e = end;
    freeze(e);
    if (after) e->interp = (uint8_t)(extrap == EXTRAP_LINEAR ? INTERP_LINEAR : INTERP_CONSTANT);
    return at;
}

static int key_at(FCurve* c, float f) {
    int k = fcurve_find_key(c, f);
    return k >= 0 ? k : insert_keep_shape(c, f);
}

bool fcurve_cycle_offset(FCurve* c, float start, float end, float offset) {
    float len = end - start;
    if (c->count == 0 || len <= 1e-4f) return true;
    float off = fmodf(offset, len);
    if (off < 0.0f) off += len;
    if (off < 1e-4f || off > len - 1e-4f) return true;
    fcurve_handles_recalc(c);
    bool cyclic = is_cyclic_extrap(c->pre) || is_cyclic_extrap(c->post);
    // The loop's ends and the cut (the frame that becomes the start) get keys.
    float cut = end - off;
    int ks = key_at(c, start), ke = key_at(c, end), kc = key_at(c, cut);
    if (ks < 0 || ke < 0 || kc < 0) return true;
    ks = fcurve_find_key(c, start);
    ke = fcurve_find_key(c, end);
    kc = fcurve_find_key(c, cut);
    if (ks < 0 || ke < 0 || kc < 0 || kc == ks || kc == ke || ks == ke) return true; // a cut too close to an end
    float fs = c->keys[ks].frame, fe = c->keys[ke].frame, fc = c->keys[kc].frame;
    bool closed = fabsf(c->keys[ks].value - c->keys[ke].value) <= 1e-4f * (1.0f + fabsf(c->keys[ks].value));
    BezKey seam = c->keys[ks]; // start and end meet at start + off: in from the end, out from the start
    seam.lx = c->keys[ke].lx - len;
    seam.ly = c->keys[ke].ly;
    seam.hl = c->keys[ke].hl;
    BezKey cut_key = c->keys[kc];
    if (!cyclic) { // without cyclic extrapolation the recalculated handles at the new ends and the seam would differ
        freeze(&seam);
        freeze(&cut_key);
    }
    // Every other key moves by off, wrapped; the cut becomes both ends.
    int n = c->count, w = 0;
    BezKey* keys = malloc(sizeof *keys * (size_t)(n + 2));
    if (!keys) return closed;
    for (int i = 0; i < n; i++) {
        BezKey k = c->keys[i];
        if (i == ks || i == ke || i == kc) continue;
        float d = off;
        float rel = k.frame - fs + off;
        if (rel >= len) d -= len * floorf(rel / len);
        else if (rel < 0.0f) d += len * ceilf(-rel / len);
        k.frame += d;
        k.lx += d;
        k.rx += d;
        keys[w++] = k;
    }
    seam.frame += off;
    seam.lx += off;
    seam.rx += off;
    keys[w++] = seam;
    BezKey a = cut_key, b = cut_key;
    float da = fs - fc, db = fe - fc;
    a.frame += da;
    a.lx += da;
    a.rx += da;
    b.frame += db;
    b.lx += db;
    b.rx += db;
    keys[w++] = a;
    keys[w++] = b;
    // Sorted by frame (stable: no two keys share one now).
    for (int i = 1; i < w; i++) {
        BezKey k = keys[i];
        int j = i - 1;
        while (j >= 0 && keys[j].frame > k.frame) {
            keys[j + 1] = keys[j];
            j--;
        }
        keys[j + 1] = k;
    }
    if (w > c->cap) {
        BezKey* grown = realloc(c->keys, sizeof *grown * (size_t)w);
        if (!grown) {
            free(keys);
            return closed;
        }
        c->keys = grown;
        c->cap = w;
    }
    memcpy(c->keys, keys, sizeof *keys * (size_t)w);
    c->count = w;
    free(keys);
    // The noise modifier follows the keys (its phase moves with them).
    if (c->noise_strength != 0.0f) {
        float scale = c->noise_scale > 1e-4f ? c->noise_scale : 1e-4f;
        c->noise_phase -= off / (scale * 37.0f);
    }
    fcurve_handles_recalc(c);
    return closed;
}

// ---------------------------------------------------------------------------
// The action
// ---------------------------------------------------------------------------

// A bone resampled through the exact conversion (rests that aren't mirror images).
typedef struct Sampled {
    char target[TL_CURVE_BONE_LEN];
    int groups;          // KEY_LOC / KEY_ROT / KEY_SCALE it had curves for
    int frames;
    float* at;           // frames
    float* vals;         // 10 per frame: loc xyz, quat xyz, scale xyz, quat w (the channel order)
    uint8_t pre, post;
} Sampled;

static int channel_group(int ch) {
    if (ch <= CH_LOC_Z) return KEY_LOC;
    if (ch <= CH_ROT_Z || ch == CH_ROT_W) return KEY_ROT;
    if (ch <= CH_SCALE_Z) return KEY_SCALE;
    return 0;
}

static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

static bool sample_bone(const Action* act, const ArmMirrorMap* map, int bone, const char* name, const char* target, Sampled* s) {
    memset(s, 0, sizeof *s);
    snprintf(s->target, sizeof s->target, "%s", target);
    const FCurve* ch[CH_PROP] = { 0 };
    float lo = 1e30f, hi = -1e30f;
    int keys = 0;
    for (int i = 0; i < act->curve_count; i++) {
        const FCurve* c = &act->curves[i];
        if (c->channel >= CH_PROP || strcmp(c->bone, name) != 0) continue;
        ch[c->channel] = c;
        s->groups |= channel_group(c->channel);
        if (!s->pre && !s->post) {
            s->pre = c->pre;
            s->post = c->post;
        }
        for (int k = 0; k < c->count; k++) {
            lo = fminf(lo, c->keys[k].frame);
            hi = fmaxf(hi, c->keys[k].frame);
        }
        keys += c->count;
    }
    if (!keys) return false;
    // Every whole frame of the keyed range, and the keys' own frames.
    int whole = (int)(floorf(hi) - ceilf(lo)) + 1;
    if (whole < 0) whole = 0;
    s->at = malloc(sizeof *s->at * (size_t)(whole + keys + 2));
    if (!s->at) return false;
    int n = 0;
    for (int f = 0; f < whole; f++) s->at[n++] = ceilf(lo) + (float)f;
    for (int c = 0; c < CH_PROP; c++)
        if (ch[c])
            for (int k = 0; k < ch[c]->count; k++) s->at[n++] = ch[c]->keys[k].frame;
    qsort(s->at, (size_t)n, sizeof *s->at, cmp_float);
    int u = 0;
    for (int i = 0; i < n; i++)
        if (u == 0 || s->at[i] - s->at[u - 1] > 1e-3f) s->at[u++] = s->at[i];
    s->frames = u;
    s->vals = malloc(sizeof *s->vals * 10 * (size_t)(u ? u : 1));
    if (!s->vals) {
        free(s->at);
        s->at = NULL;
        return false;
    }
    float hint[4] = { 1, 0, 0, 0 };
    for (int i = 0; i < u; i++) {
        float v[10];
        for (int c = 0; c < CH_PROP; c++) v[c] = ch[c] ? fcurve_eval(ch[c], s->at[i]) : anim_channel_default(c);
        vec3 loc = v3(v[CH_LOC_X], v[CH_LOC_Y], v[CH_LOC_Z]), sc = v3(v[CH_SCALE_X], v[CH_SCALE_Y], v[CH_SCALE_Z]);
        float q[4] = { v[CH_ROT_W], v[CH_ROT_X], v[CH_ROT_Y], v[CH_ROT_Z] };
        arm_mirror_channel(map, bone, &loc, q, &sc, hint);
        memcpy(hint, q, sizeof hint);
        float* o = &s->vals[i * 10];
        o[CH_LOC_X] = loc.x;
        o[CH_LOC_Y] = loc.y;
        o[CH_LOC_Z] = loc.z;
        o[CH_ROT_X] = q[1];
        o[CH_ROT_Y] = q[2];
        o[CH_ROT_Z] = q[3];
        o[CH_ROT_W] = q[0];
        o[CH_SCALE_X] = sc.x;
        o[CH_SCALE_Y] = sc.y;
        o[CH_SCALE_Z] = sc.z;
    }
    return true;
}

void anim_mirror_action(Action* act, const Armature* arm, const MirrorActionOptions* opt, MirrorActionReport* rep) {
    MirrorActionReport dummy;
    if (!rep) rep = &dummy;
    memset(rep, 0, sizeof *rep);
    if (!act) return;
    float start = 0.0f, end = 0.0f;
    action_clip_range(act, &start, &end); // before anything moves
    const ArmMirrorMap* map = arm ? armature_mirror_map(arm) : NULL;
    int nc = act->curve_count;
    // What happens to each curve: 0 untouched, 1 flipped in place or moved to the other side, 2 replaced by samples.
    uint8_t* what = calloc((size_t)(nc ? nc : 1), 1);
    char(*dest)[TL_CURVE_BONE_LEN] = calloc((size_t)(nc ? nc : 1), sizeof *dest);
    Sampled* samples = NULL;
    int sample_count = 0;
    if (!what || !dest) goto done;
    for (int i = 0; i < nc; i++) {
        const FCurve* c = &act->curves[i];
        snprintf(dest[i], sizeof dest[i], "%s", c->bone);
        if (!c->bone[0]) { // the object's own curves
            if (opt->include_root) what[i] = 1;
            continue;
        }
        char other[TL_CURVE_BONE_LEN];
        bone_mirror_name(c->bone, other, sizeof other);
        int b = arm ? armature_find_bone(arm, c->bone) : -1;
        int ob = arm ? armature_find_bone(arm, other) : -1;
        bool central = strcmp(other, c->bone) == 0;
        if (opt->selected_only && arm) {
            bool sel = (b >= 0 && arm->bones[b].select) || (ob >= 0 && arm->bones[ob].select);
            if (!sel) continue;
        }
        if (central && !opt->include_root && b >= 0 && arm->bones[b].parent < 0) continue; // the root stays
        snprintf(dest[i], sizeof dest[i], "%s", other);
        what[i] = 1;
        if (c->channel < CH_PROP && map && b >= 0 && b < map->count && map->pair[b] >= 0 && !map->symmetric[b]) what[i] = 2;
    }
    // Resampled bones, read from the curves as they are before anything changes.
    for (int i = 0; i < nc; i++) {
        if (what[i] != 2) continue;
        bool done_bone = false;
        for (int j = 0; j < i && !done_bone; j++) done_bone = what[j] == 2 && strcmp(act->curves[j].bone, act->curves[i].bone) == 0;
        if (done_bone) continue;
        Sampled* grown = realloc(samples, sizeof *samples * (size_t)(sample_count + 1));
        if (!grown) break;
        samples = grown;
        int b = armature_find_bone(arm, act->curves[i].bone);
        if (sample_bone(act, map, b, act->curves[i].bone, dest[i], &samples[sample_count])) sample_count++;
    }
    rep->sampled_bones = sample_count;
    // Curves flipped and renamed in place; resampled ones go.
    int w = 0;
    for (int i = 0; i < nc; i++) {
        FCurve* c = &act->curves[i];
        if (what[i] == 2) {
            fcurve_free(c);
            continue;
        }
        if (what[i] == 1) {
            if (c->channel < CH_PROP && channel_flips(c->channel)) fcurve_negate(c);
            else if (c->channel == CH_PROP && c->bone[0] && bbone_prop_flips(c->prop)) fcurve_negate(c); // B-Bone curve X, rolls
            snprintf(c->bone, sizeof c->bone, "%s", dest[i]);
            rep->curves++;
        }
        if (w != i) act->curves[w] = *c;
        w++;
    }
    act->curve_count = w;
    for (int i = 0; i < sample_count; i++) {
        Sampled* s = &samples[i];
        for (int ch = 0; ch < CH_PROP; ch++) {
            if (!(s->groups & channel_group(ch))) continue;
            FCurve* c = action_ensure_curve(act, s->target, ch, "");
            if (!c) continue;
            c->pre = s->pre;
            c->post = s->post;
            for (int f = 0; f < s->frames; f++) fcurve_insert(c, s->at[f], s->vals[f * 10 + ch]);
            rep->curves++;
        }
    }
    // Time: every curve of the action moves together (the loop's range).
    if (opt->offset != 0.0f && end > start)
        for (int i = 0; i < act->curve_count; i++)
            if (!fcurve_cycle_offset(&act->curves[i], start, end, opt->offset)) rep->open_curves++;
    action_touch(act);
done:
    for (int i = 0; i < sample_count; i++) {
        free(samples[i].at);
        free(samples[i].vals);
    }
    free(samples);
    free(what);
    free(dest);
}

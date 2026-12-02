// Rotoscoping masks: the datablocks, the animation of the points, the tracks, evaluation and flattening, the mattes
// (mask.h). The rasterization is in mask_raster.c, the files in mask_io.c.
#include "mask.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

static void* grow(void* p, int* cap, int need, size_t elem) {
    if (need <= *cap) return p;
    int nc = *cap ? *cap : 4;
    while (nc < need) nc *= 2;
    void* np = realloc(p, (size_t)nc * elem);
    if (!np) return NULL;
    memset((char*)np + (size_t)*cap * elem, 0, (size_t)(nc - *cap) * elem);
    *cap = nc;
    return np;
}

// --- Names -------------------------------------------------------------------------------------------------------------

static void unique_name(const MaskSet* s, int skip, const char* want, char* out) {
    char base[MASK_NAME_LEN];
    snprintf(base, sizeof base, "%s", want && want[0] ? want : "Mask");
    // "Name.003" -> base "Name"
    size_t bl = strlen(base);
    if (bl > 4 && base[bl - 4] == '.' && base[bl - 3] >= '0' && base[bl - 3] <= '9' && base[bl - 2] >= '0' &&
        base[bl - 2] <= '9' && base[bl - 1] >= '0' && base[bl - 1] <= '9')
        base[bl - 4] = '\0';
    snprintf(out, MASK_NAME_LEN, "%s", want && want[0] ? want : base);
    for (int n = 1; n < 1000; n++) {
        bool taken = false;
        for (int i = 0; i < s->count && !taken; i++)
            if (i != skip && strcmp(s->masks[i].name, out) == 0) taken = true;
        if (!taken) return;
        snprintf(out, MASK_NAME_LEN, "%.*s.%03d", MASK_NAME_LEN - 5, base, n);
    }
}

// --- Datablocks --------------------------------------------------------------------------------------------------------

void mask_set_init(MaskSet* s) {
    memset(s, 0, sizeof *s);
    s->active = -1;
}

void mask_set_free(MaskSet* s) {
    for (int i = 0; i < s->count; i++) mask_free(&s->masks[i]);
    free(s->masks);
    mask_set_init(s);
}

bool mask_set_copy(MaskSet* dst, const MaskSet* src) {
    mask_set_init(dst);
    if (!src || !src->count) {
        if (src) dst->active = src->active;
        return true;
    }
    dst->masks = calloc((size_t)src->count, sizeof *dst->masks);
    if (!dst->masks) return false;
    dst->cap = src->count;
    for (int i = 0; i < src->count; i++) {
        if (!mask_copy(&dst->masks[i], &src->masks[i])) {
            dst->count = i;
            mask_set_free(dst);
            return false;
        }
        dst->count = i + 1;
    }
    dst->active = src->active;
    return true;
}

int mask_set_add(MaskSet* s, const char* name) {
    Mask* nm = grow(s->masks, &s->cap, s->count + 1, sizeof *s->masks);
    if (!nm) return -1;
    s->masks = nm;
    char n[MASK_NAME_LEN];
    unique_name(s, -1, name, n);
    Mask* m = &s->masks[s->count];
    mask_init(m, n);
    if (mask_add_layer(m, "MaskLayer", MASK_LAYER_SPLINES) < 0) {
        mask_free(m);
        return -1;
    }
    s->active = s->count;
    return s->count++;
}

void mask_set_remove(MaskSet* s, int index) {
    if (index < 0 || index >= s->count) return;
    mask_free(&s->masks[index]);
    memmove(&s->masks[index], &s->masks[index + 1], sizeof *s->masks * (size_t)(s->count - index - 1));
    s->count--;
    if (s->active >= s->count) s->active = s->count - 1;
}

int mask_set_find(const MaskSet* s, const char* name) {
    for (int i = 0; s && name && i < s->count; i++)
        if (strcmp(s->masks[i].name, name) == 0) return i;
    return -1;
}

bool mask_set_rename(MaskSet* s, int index, const char* name) {
    if (index < 0 || index >= s->count || !name || !name[0]) return false;
    char n[MASK_NAME_LEN];
    unique_name(s, index, name, n);
    snprintf(s->masks[index].name, MASK_NAME_LEN, "%s", n);
    mask_touch(&s->masks[index]);
    return true;
}

Mask* mask_set_active(MaskSet* s) {
    return s && s->active >= 0 && s->active < s->count ? &s->masks[s->active] : NULL;
}

void mask_init(Mask* m, const char* name) {
    memset(m, 0, sizeof *m);
    snprintf(m->name, sizeof m->name, "%s", name ? name : "Mask");
    m->frame_start = 1;
    m->frame_end = 250;
    m->active_layer = -1;
    m->revision = 1;
}

void mask_free(Mask* m) {
    for (int i = 0; i < m->layer_count; i++) mask_layer_free(&m->layers[i]);
    free(m->layers);
    m->layers = NULL;
    m->layer_count = m->layer_cap = 0;
}

bool mask_copy(Mask* dst, const Mask* src) {
    *dst = *src;
    dst->layers = NULL;
    dst->layer_count = dst->layer_cap = 0;
    if (!src->layer_count) return true;
    dst->layers = calloc((size_t)src->layer_count, sizeof *dst->layers);
    if (!dst->layers) return false;
    dst->layer_cap = src->layer_count;
    for (int i = 0; i < src->layer_count; i++) {
        if (!mask_layer_copy(&dst->layers[i], &src->layers[i])) {
            mask_free(dst);
            return false;
        }
        dst->layer_count = i + 1;
    }
    return true;
}

void mask_touch(Mask* m) {
    if (m) m->revision++;
}

void mask_layer_defaults(MaskLayer* l) {
    memset(l, 0, sizeof *l);
    snprintf(l->name, sizeof l->name, "MaskLayer");
    l->alpha = 1.0f;
    l->blend = MASK_BLEND_MERGE_ADD;
    l->falloff = MASK_FALLOFF_SMOOTH;
    l->color[0] = 1.0f, l->color[1] = 0.55f, l->color[2] = 0.1f;
    l->active_spline = -1;
    l->track.ref_frame = 1;
}

int mask_add_layer(Mask* m, const char* name, int kind) {
    MaskLayer* nl = grow(m->layers, &m->layer_cap, m->layer_count + 1, sizeof *m->layers);
    if (!nl) return -1;
    m->layers = nl;
    MaskLayer* l = &m->layers[m->layer_count];
    mask_layer_defaults(l);
    l->kind = kind;
    // a unique name inside the mask
    char base[MASK_NAME_LEN];
    snprintf(base, sizeof base, "%s", name && name[0] ? name : "MaskLayer");
    snprintf(l->name, sizeof l->name, "%s", base);
    for (int n = 1; n < 1000; n++) {
        bool taken = false;
        for (int i = 0; i < m->layer_count && !taken; i++)
            if (strcmp(m->layers[i].name, l->name) == 0) taken = true;
        if (!taken) break;
        snprintf(l->name, sizeof l->name, "%.*s.%03d", MASK_NAME_LEN - 5, base, n);
    }
    static const float colors[6][3] = { { 1, 0.55f, 0.1f }, { 0.2f, 0.8f, 1 }, { 0.5f, 1, 0.3f },
                                         { 1, 0.3f, 0.7f }, { 1, 0.9f, 0.2f }, { 0.7f, 0.5f, 1 } };
    memcpy(l->color, colors[m->layer_count % 6], sizeof l->color);
    m->active_layer = m->layer_count;
    mask_touch(m);
    return m->layer_count++;
}

void mask_remove_layer(Mask* m, int index) {
    if (index < 0 || index >= m->layer_count) return;
    mask_layer_free(&m->layers[index]);
    memmove(&m->layers[index], &m->layers[index + 1], sizeof *m->layers * (size_t)(m->layer_count - index - 1));
    m->layer_count--;
    if (m->active_layer >= m->layer_count) m->active_layer = m->layer_count - 1;
    mask_touch(m);
}

void mask_move_layer(Mask* m, int index, int to) {
    if (index < 0 || index >= m->layer_count || to < 0 || to >= m->layer_count || index == to) return;
    MaskLayer t = m->layers[index];
    if (to < index) memmove(&m->layers[to + 1], &m->layers[to], sizeof t * (size_t)(index - to));
    else memmove(&m->layers[index], &m->layers[index + 1], sizeof t * (size_t)(to - index));
    m->layers[to] = t;
    if (m->active_layer == index) m->active_layer = to;
    mask_touch(m);
}

void mask_spline_free(MaskSpline* sp) {
    for (int i = 0; i < sp->point_count; i++) free(sp->points[i].keys);
    free(sp->points);
    sp->points = NULL;
    sp->point_count = sp->point_cap = 0;
}

bool mask_spline_copy(MaskSpline* dst, const MaskSpline* src) {
    *dst = *src;
    dst->points = NULL;
    dst->point_count = dst->point_cap = 0;
    if (!src->point_count) return true;
    dst->points = calloc((size_t)src->point_count, sizeof *dst->points);
    if (!dst->points) return false;
    dst->point_cap = src->point_count;
    for (int i = 0; i < src->point_count; i++) {
        MaskPoint* p = &dst->points[i];
        *p = src->points[i];
        p->keys = NULL;
        p->key_cap = 0;
        if (p->key_count) {
            p->keys = malloc(sizeof *p->keys * (size_t)p->key_count);
            if (!p->keys) {
                dst->point_count = i;
                mask_spline_free(dst);
                return false;
            }
            memcpy(p->keys, src->points[i].keys, sizeof *p->keys * (size_t)p->key_count);
            p->key_cap = p->key_count;
        }
        dst->point_count = i + 1;
    }
    return true;
}

void mask_seed_free(MaskSeed* s) {
    free(s->pts);
    free(s->radius);
    s->pts = NULL;
    s->radius = NULL;
    s->count = 0;
}

float mask_seed_radius(const MaskSeed* s, int i) {
    float r = s && s->radius && i >= 0 && i < s->count ? s->radius[i] : 0.0f;
    return r > 0.0f ? r : MASK_PIN_RADIUS_DEFAULT;
}

// A copy of the seed's points and radii into d (d->pts / d->radius not owned yet); false without memory.
static bool seed_copy_arrays(MaskSeed* d, const MaskSeed* s) {
    d->pts = NULL, d->radius = NULL;
    if (!s->count) return true;
    d->pts = malloc(sizeof *d->pts * (size_t)s->count);
    if (s->radius) d->radius = malloc(sizeof *d->radius * (size_t)s->count);
    if (!d->pts || (s->radius && !d->radius)) {
        free(d->pts), free(d->radius);
        d->pts = NULL, d->radius = NULL, d->count = 0;
        return false;
    }
    memcpy(d->pts, s->pts, sizeof *d->pts * (size_t)s->count);
    if (s->radius) memcpy(d->radius, s->radius, sizeof *d->radius * (size_t)s->count);
    return true;
}

void mask_matte_frame_release(MaskMatteFrame* f) {
    if (f && tl_atomic_add(&f->refs, -1) <= 0) free(f);
}

void mask_matte_clear(MaskMatte* mt) {
    for (int i = 0; i < mt->count; i++) mask_matte_frame_release(mt->frames[i]);
    free(mt->frames);
    for (int i = 0; i < mt->seed_count; i++) mask_seed_free(&mt->seeds[i]);
    free(mt->seeds);
    memset(mt, 0, sizeof *mt);
}

void mask_layer_free(MaskLayer* l) {
    for (int i = 0; i < l->spline_count; i++) mask_spline_free(&l->splines[i]);
    free(l->splines);
    l->splines = NULL;
    l->spline_count = l->spline_cap = 0;
    mask_track_clear(&l->track);
    mask_matte_clear(&l->matte);
}

bool mask_layer_copy(MaskLayer* dst, const MaskLayer* src) {
    *dst = *src;
    dst->splines = NULL;
    dst->spline_count = dst->spline_cap = 0;
    memset(&dst->track, 0, sizeof dst->track);
    memset(&dst->matte, 0, sizeof dst->matte);
    dst->track.ref_frame = src->track.ref_frame;
    dst->track.enabled = src->track.enabled;
    bool ok = true;
    if (src->spline_count) {
        dst->splines = calloc((size_t)src->spline_count, sizeof *dst->splines);
        ok = dst->splines != NULL;
        if (ok) dst->spline_cap = src->spline_count;
        for (int i = 0; ok && i < src->spline_count; i++) {
            ok = mask_spline_copy(&dst->splines[i], &src->splines[i]);
            if (ok) dst->spline_count = i + 1;
        }
    }
    if (ok && src->track.count) {
        dst->track.h = malloc(sizeof *dst->track.h * (size_t)src->track.count);
        dst->track.valid = malloc((size_t)src->track.count);
        ok = dst->track.h && dst->track.valid;
        if (ok) {
            memcpy(dst->track.h, src->track.h, sizeof *dst->track.h * (size_t)src->track.count);
            memcpy(dst->track.valid, src->track.valid, (size_t)src->track.count);
            dst->track.first = src->track.first;
            dst->track.count = src->track.count;
        }
    }
    if (ok && src->matte.count) {
        dst->matte.frames = calloc((size_t)src->matte.count, sizeof *dst->matte.frames);
        ok = dst->matte.frames != NULL;
        if (ok) {
            dst->matte.first = src->matte.first;
            dst->matte.count = src->matte.count;
            for (int i = 0; i < src->matte.count; i++) {
                dst->matte.frames[i] = src->matte.frames[i];
                if (dst->matte.frames[i]) tl_atomic_add(&dst->matte.frames[i]->refs, 1);
            }
        }
    }
    if (ok && src->matte.seed_count) {
        dst->matte.seeds = calloc((size_t)src->matte.seed_count, sizeof *dst->matte.seeds);
        ok = dst->matte.seeds != NULL;
        for (int i = 0; ok && i < src->matte.seed_count; i++) {
            dst->matte.seeds[i] = src->matte.seeds[i];
            ok = seed_copy_arrays(&dst->matte.seeds[i], &src->matte.seeds[i]);
            dst->matte.seed_count = i + 1;
        }
    }
    if (!ok) mask_layer_free(dst);
    return ok;
}

int mask_layer_add_spline(MaskLayer* l, int type) {
    MaskSpline* ns = grow(l->splines, &l->spline_cap, l->spline_count + 1, sizeof *l->splines);
    if (!ns) return -1;
    l->splines = ns;
    MaskSpline* sp = &l->splines[l->spline_count];
    memset(sp, 0, sizeof *sp);
    sp->type = type;
    sp->fill = true;
    sp->stroke = 0.002f;
    l->active_spline = l->spline_count;
    return l->spline_count++;
}

void mask_layer_remove_spline(MaskLayer* l, int index) {
    if (index < 0 || index >= l->spline_count) return;
    mask_spline_free(&l->splines[index]);
    memmove(&l->splines[index], &l->splines[index + 1], sizeof *l->splines * (size_t)(l->spline_count - index - 1));
    l->spline_count--;
    if (l->active_spline >= l->spline_count) l->active_spline = l->spline_count - 1;
}

int mask_spline_add_point(MaskSpline* sp, int at, const MaskPointValue* v, int handle) {
    MaskPoint* np = grow(sp->points, &sp->point_cap, sp->point_count + 1, sizeof *sp->points);
    if (!np) return -1;
    sp->points = np;
    if (at < 0 || at > sp->point_count) at = sp->point_count;
    memmove(&sp->points[at + 1], &sp->points[at], sizeof *sp->points * (size_t)(sp->point_count - at));
    MaskPoint* p = &sp->points[at];
    memset(p, 0, sizeof *p);
    p->v = *v;
    p->handle = (uint8_t)handle;
    sp->point_count++;
    // A point inserted into an animated spline gets keys at the neighbors' key frames (its value there: the curve's,
    // approximated by its own value), so the shape keys stay complete.
    const MaskPoint* nb = sp->point_count > 1 ? &sp->points[at > 0 ? at - 1 : at + 1] : NULL;
    if (nb && nb->key_count) {
        for (int k = 0; k < nb->key_count; k++) {
            MaskPointValue keep = p->v;
            mask_point_key(p, nb->keys[k].frame, nb->keys[k].interp);
            p->v = keep;
        }
    }
    return at;
}

void mask_spline_remove_point(MaskSpline* sp, int index) {
    if (index < 0 || index >= sp->point_count) return;
    free(sp->points[index].keys);
    memmove(&sp->points[index], &sp->points[index + 1], sizeof *sp->points * (size_t)(sp->point_count - index - 1));
    sp->point_count--;
}

float mask_aspect(const Mask* m) {
    return m && m->width > 0 && m->height > 0 ? (float)m->width / (float)m->height : 1.0f;
}

// --- Animation ---------------------------------------------------------------------------------------------------------

static int key_find(const MaskPoint* p, int frame) { // first key with frame >= frame
    int lo = 0, hi = p->key_count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (p->keys[mid].frame < frame) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

static void val_lerp(const MaskPointValue* a, const MaskPointValue* b, float t, MaskPointValue* o) {
    const float* pa = &a->co[0];
    const float* pb = &b->co[0];
    float* po = &o->co[0];
    for (int i = 0; i < 7; i++) po[i] = pa[i] + (pb[i] - pa[i]) * t;
}

void mask_point_eval(const MaskPoint* p, float frame, MaskPointValue* out) {
    int n = p->key_count;
    if (n == 0) {
        *out = p->v;
        return;
    }
    if (frame <= (float)p->keys[0].frame) {
        *out = p->keys[0].v;
        return;
    }
    if (frame >= (float)p->keys[n - 1].frame) {
        *out = p->keys[n - 1].v;
        return;
    }
    int i = key_find(p, (int)floorf(frame) + 1) - 1; // keys[i].frame <= frame < keys[i + 1].frame
    if (i < 0) i = 0;
    while (i + 1 < n && (float)p->keys[i + 1].frame <= frame) i++;
    if (i >= n - 1) {
        *out = p->keys[n - 1].v;
        return;
    }
    const MaskPointKey* k1 = &p->keys[i];
    const MaskPointKey* k2 = &p->keys[i + 1];
    float t0 = (float)k1->frame, t1 = (float)k2->frame;
    float t = (frame - t0) / (t1 - t0);
    if (k1->interp == MASK_INTERP_CONSTANT) {
        *out = k1->v;
        return;
    }
    if (k1->interp == MASK_INTERP_LINEAR) {
        val_lerp(&k1->v, &k2->v, t, out);
        return;
    }
    // Smooth: cubic Hermite with Catmull-Rom tangents (non-uniform frames), clamped ends
    const MaskPointKey* k0 = i > 0 ? &p->keys[i - 1] : k1;
    const MaskPointKey* k3 = i + 2 < n ? &p->keys[i + 2] : k2;
    float tm = (float)k0->frame, tp = (float)k3->frame;
    float h00 = 2 * t * t * t - 3 * t * t + 1, h10 = t * t * t - 2 * t * t + t, h01 = -2 * t * t * t + 3 * t * t,
          h11 = t * t * t - t * t;
    const float* a = &k0->v.co[0];
    const float* b = &k1->v.co[0];
    const float* c = &k2->v.co[0];
    const float* d = &k3->v.co[0];
    float* o = &out->co[0];
    float dt = t1 - t0;
    for (int j = 0; j < 7; j++) {
        float m1 = k0 != k1 && t1 > tm ? (c[j] - a[j]) / (t1 - tm) * dt : (c[j] - b[j]);
        float m2 = k3 != k2 && tp > t0 ? (d[j] - b[j]) / (tp - t0) * dt : (c[j] - b[j]);
        o[j] = h00 * b[j] + h10 * m1 + h01 * c[j] + h11 * m2;
    }
}

void mask_point_key(MaskPoint* p, int frame, int interp) {
    int i = key_find(p, frame);
    if (i < p->key_count && p->keys[i].frame == frame) {
        p->keys[i].v = p->v;
        p->keys[i].interp = (uint8_t)interp;
        return;
    }
    MaskPointKey* nk = grow(p->keys, &p->key_cap, p->key_count + 1, sizeof *p->keys);
    if (!nk) return;
    p->keys = nk;
    memmove(&p->keys[i + 1], &p->keys[i], sizeof *p->keys * (size_t)(p->key_count - i));
    p->keys[i].frame = frame;
    p->keys[i].interp = (uint8_t)interp;
    p->keys[i].v = p->v;
    p->key_count++;
}

bool mask_point_unkey(MaskPoint* p, int frame) {
    int i = key_find(p, frame);
    if (i >= p->key_count || p->keys[i].frame != frame) return false;
    memmove(&p->keys[i], &p->keys[i + 1], sizeof *p->keys * (size_t)(p->key_count - i - 1));
    p->key_count--;
    return true;
}

bool mask_point_has_key(const MaskPoint* p, int frame) {
    int i = key_find(p, frame);
    return i < p->key_count && p->keys[i].frame == frame;
}

void mask_point_set(MaskPoint* p, int frame, const MaskPointValue* v) {
    p->v = *v;
    if (p->key_count) {
        int i = key_find(p, frame);
        int interp = i < p->key_count ? p->keys[i].interp : (i > 0 ? p->keys[i - 1].interp : MASK_INTERP_SMOOTH);
        mask_point_key(p, frame, interp);
    }
}

int mask_layer_key(MaskLayer* l, int frame, bool selected_only, int interp) {
    int n = 0;
    for (int s = 0; s < l->spline_count; s++)
        for (int i = 0; i < l->splines[s].point_count; i++) {
            MaskPoint* p = &l->splines[s].points[i];
            if (selected_only && !(p->select & MASK_SEL_POINT)) continue;
            MaskPointValue cur;
            mask_point_eval(p, (float)frame, &cur);
            p->v = cur;
            mask_point_key(p, frame, interp);
            n++;
        }
    return n;
}

int mask_layer_unkey(MaskLayer* l, int frame, bool selected_only) {
    int n = 0;
    for (int s = 0; s < l->spline_count; s++)
        for (int i = 0; i < l->splines[s].point_count; i++) {
            MaskPoint* p = &l->splines[s].points[i];
            if (selected_only && !(p->select & MASK_SEL_POINT)) continue;
            MaskPointValue cur;
            mask_point_eval(p, (float)frame, &cur);
            if (mask_point_unkey(p, frame)) {
                n++;
                if (!p->key_count) p->v = cur;
            }
        }
    return n;
}

static int cmp_int(const void* a, const void* b) { return *(const int*)a - *(const int*)b; }

int mask_layer_key_frames(const MaskLayer* l, int* out, int cap) {
    int n = 0;
    for (int s = 0; s < l->spline_count; s++)
        for (int i = 0; i < l->splines[s].point_count; i++) {
            const MaskPoint* p = &l->splines[s].points[i];
            for (int k = 0; k < p->key_count; k++) {
                int f = p->keys[k].frame, j;
                for (j = 0; j < n; j++)
                    if (out[j] == f) break;
                if (j == n && n < cap) out[n++] = f;
            }
        }
    qsort(out, (size_t)n, sizeof *out, cmp_int);
    return n;
}

// Auto handles: Blender's calchandleNurb for HD_AUTO (the tangent through the neighbors, each handle a third of its own
// chord, scaled down where the chords differ a lot); Vector handles point to the neighbors at a third.
void mask_values_calc_handles(MaskPointValue* v, const uint8_t* handle, int n, bool cyclic) {
    for (int i = 0; i < n; i++) {
        int h = handle[i];
        if (h != MASK_HANDLE_AUTO && h != MASK_HANDLE_VECTOR) continue;
        int ip = i - 1, in = i + 1;
        if (cyclic) ip = (ip + n) % n, in = in % n;
        float* c = v[i].co;
        float pv[2], nx[2];
        if (ip >= 0) pv[0] = v[ip].co[0], pv[1] = v[ip].co[1];
        else pv[0] = 2 * c[0] - (in < n ? v[in].co[0] : c[0]), pv[1] = 2 * c[1] - (in < n ? v[in].co[1] : c[1]);
        if (in < n) nx[0] = v[in].co[0], nx[1] = v[in].co[1];
        else nx[0] = 2 * c[0] - (ip >= 0 ? v[ip].co[0] : c[0]), nx[1] = 2 * c[1] - (ip >= 0 ? v[ip].co[1] : c[1]);
        float dp[2] = { c[0] - pv[0], c[1] - pv[1] }, dn[2] = { nx[0] - c[0], nx[1] - c[1] };
        float lp = sqrtf(dp[0] * dp[0] + dp[1] * dp[1]), ln = sqrtf(dn[0] * dn[0] + dn[1] * dn[1]);
        if (h == MASK_HANDLE_VECTOR) {
            v[i].h1[0] = c[0] - dp[0] / 3.0f, v[i].h1[1] = c[1] - dp[1] / 3.0f;
            v[i].h2[0] = c[0] + dn[0] / 3.0f, v[i].h2[1] = c[1] + dn[1] / 3.0f;
            continue;
        }
        if (lp < 1e-12f) lp = 1e-12f;
        if (ln < 1e-12f) ln = 1e-12f;
        // tangent: the normalized chords' sum (Blender's), handle lengths a third of each chord
        float t[2] = { dp[0] / lp + dn[0] / ln, dp[1] / lp + dn[1] / ln };
        float tl = sqrtf(t[0] * t[0] + t[1] * t[1]);
        if (tl < 1e-12f) t[0] = dn[0] / ln, t[1] = dn[1] / ln, tl = 1.0f;
        t[0] /= tl, t[1] /= tl;
        v[i].h1[0] = c[0] - t[0] * lp / 3.0f, v[i].h1[1] = c[1] - t[1] * lp / 3.0f;
        v[i].h2[0] = c[0] + t[0] * ln / 3.0f, v[i].h2[1] = c[1] + t[1] * ln / 3.0f;
    }
}

void mask_spline_calc_handles(MaskSpline* sp) {
    int n = sp->point_count;
    if (n <= 0) return;
    MaskPointValue* v = malloc(sizeof *v * (size_t)n);
    uint8_t* h = malloc((size_t)n);
    if (!v || !h) {
        free(v), free(h);
        return;
    }
    for (int i = 0; i < n; i++) h[i] = sp->points[i].handle;
    for (int i = 0; i < n; i++) v[i] = sp->points[i].v;
    mask_values_calc_handles(v, h, n, sp->cyclic);
    for (int i = 0; i < n; i++) sp->points[i].v = v[i];
    // the keys too (each key frame: the values at that frame)
    for (int i = 0; i < n; i++)
        for (int k = 0; k < sp->points[i].key_count; k++) {
            int f = sp->points[i].keys[k].frame;
            for (int j = 0; j < n; j++) mask_point_eval(&sp->points[j], (float)f, &v[j]);
            mask_values_calc_handles(v, h, n, sp->cyclic);
            if (h[i] == MASK_HANDLE_AUTO || h[i] == MASK_HANDLE_VECTOR) {
                memcpy(sp->points[i].keys[k].v.h1, v[i].h1, sizeof v[i].h1);
                memcpy(sp->points[i].keys[k].v.h2, v[i].h2, sizeof v[i].h2);
            }
        }
    free(v), free(h);
}

// --- Tracks ------------------------------------------------------------------------------------------------------------

void mat3_identity(float h[9]) {
    memset(h, 0, sizeof(float) * 9);
    h[0] = h[4] = h[8] = 1.0f;
}

void mat3_mul(const float a[9], const float b[9], float out[9]) {
    float r[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
    memcpy(out, r, sizeof r);
}

bool mat3_inverse(const float a[9], float out[9]) {
    double c0 = (double)a[4] * a[8] - (double)a[5] * a[7], c1 = (double)a[5] * a[6] - (double)a[3] * a[8],
           c2 = (double)a[3] * a[7] - (double)a[4] * a[6];
    double det = a[0] * c0 + a[1] * c1 + a[2] * c2;
    if (fabs(det) < 1e-20) return false;
    double id = 1.0 / det;
    float r[9] = { (float)(c0 * id),
                   (float)(((double)a[2] * a[7] - (double)a[1] * a[8]) * id),
                   (float)(((double)a[1] * a[5] - (double)a[2] * a[4]) * id),
                   (float)(c1 * id),
                   (float)(((double)a[0] * a[8] - (double)a[2] * a[6]) * id),
                   (float)(((double)a[2] * a[3] - (double)a[0] * a[5]) * id),
                   (float)(c2 * id),
                   (float)(((double)a[1] * a[6] - (double)a[0] * a[7]) * id),
                   (float)(((double)a[0] * a[4] - (double)a[1] * a[3]) * id) };
    memcpy(out, r, sizeof r);
    return true;
}

void mat3_apply(const float h[9], float x, float y, float* ox, float* oy) {
    float w = h[6] * x + h[7] * y + h[8];
    if (fabsf(w) < 1e-12f) w = 1e-12f;
    *ox = (h[0] * x + h[1] * y + h[2]) / w;
    *oy = (h[3] * x + h[4] * y + h[5]) / w;
}

void mask_track_clear(MaskTrack* t) {
    free(t->h);
    free(t->valid);
    t->h = NULL;
    t->valid = NULL;
    t->first = t->count = 0;
}

bool mask_track_set(MaskTrack* t, int frame, const float h[9]) {
    if (t->count == 0) {
        t->h = malloc(sizeof *t->h);
        t->valid = malloc(1);
        if (!t->h || !t->valid) {
            mask_track_clear(t);
            return false;
        }
        t->first = frame;
        t->count = 1;
    } else if (frame < t->first || frame >= t->first + t->count) {
        int nf = frame < t->first ? frame : t->first;
        int nl = frame >= t->first + t->count ? frame : t->first + t->count - 1;
        int nc = nl - nf + 1;
        float(*nh)[9] = malloc(sizeof *nh * (size_t)nc);
        uint8_t* nv = calloc((size_t)nc, 1);
        if (!nh || !nv) {
            free(nh), free(nv);
            return false;
        }
        for (int i = 0; i < nc; i++) mat3_identity(nh[i]);
        memcpy(nh[t->first - nf], t->h, sizeof *nh * (size_t)t->count);
        memcpy(nv + (t->first - nf), t->valid, (size_t)t->count);
        free(t->h), free(t->valid);
        t->h = nh, t->valid = nv, t->first = nf, t->count = nc;
    }
    memcpy(t->h[frame - t->first], h, sizeof(float) * 9);
    t->valid[frame - t->first] = 1;
    return true;
}

bool mask_track_get(const MaskTrack* t, int frame, float h[9]) {
    if (frame >= t->first && frame < t->first + t->count && t->valid[frame - t->first]) {
        memcpy(h, t->h[frame - t->first], sizeof(float) * 9);
        return true;
    }
    mat3_identity(h);
    return false;
}

void mask_track_eval(const MaskTrack* t, float frame, float h[9]) {
    mat3_identity(h);
    if (!t->enabled || t->count == 0) return;
    int f0 = (int)floorf(frame);
    float u = frame - (float)f0;
    // the nearest tracked frames at or before f0 and at or after f0 + 1 (held at the ends)
    int a = -1, b = -1;
    for (int f = f0; f >= t->first; f--)
        if (f < t->first + t->count && t->valid[f - t->first]) {
            a = f;
            break;
        }
    for (int f = u > 0 ? f0 + 1 : f0; f < t->first + t->count; f++)
        if (f >= t->first && t->valid[f - t->first]) {
            b = f;
            break;
        }
    if (a < 0 && b < 0) return;
    if (a < 0) a = b;
    if (b < 0) b = a;
    const float* ha = t->h[a - t->first];
    const float* hb = t->h[b - t->first];
    if (a == b) {
        memcpy(h, ha, sizeof(float) * 9);
        return;
    }
    float w = (frame - (float)a) / (float)(b - a);
    if (w < 0) w = 0;
    if (w > 1) w = 1;
    // element-wise after normalizing h[8] = 1
    float sa = fabsf(ha[8]) > 1e-12f ? 1.0f / ha[8] : 1.0f, sb = fabsf(hb[8]) > 1e-12f ? 1.0f / hb[8] : 1.0f;
    for (int i = 0; i < 9; i++) h[i] = ha[i] * sa * (1 - w) + hb[i] * sb * w;
}

// --- Evaluation --------------------------------------------------------------------------------------------------------

void mask_to_pixels(const Mask* m, float nx, float ny, float* px, float* py) {
    float w = m->width > 0 ? (float)m->width : 1.0f, h = m->height > 0 ? (float)m->height : 1.0f;
    *px = nx * w;
    *py = ny * h;
}

void mask_from_pixels(const Mask* m, float px, float py, float* nx, float* ny) {
    float w = m->width > 0 ? (float)m->width : 1.0f, h = m->height > 0 ? (float)m->height : 1.0f;
    *nx = px / w;
    *ny = py / h;
}

float mask_feather_scale(const Mask* m) {
    float w = m->width > 0 ? (float)m->width : 1.0f, h = m->height > 0 ? (float)m->height : 1.0f;
    return w > h ? w : h;
}

MaskPointValue* mask_spline_eval(const Mask* m, const MaskLayer* l, const MaskSpline* sp, float frame, int* n) {
    *n = 0;
    if (sp->point_count <= 0) return NULL;
    MaskPointValue* v = malloc(sizeof *v * (size_t)sp->point_count);
    if (!v) return NULL;
    float h[9];
    mask_track_eval(&l->track, frame, h);
    bool tracked = l->track.enabled && l->track.count > 0;
    float fs = mask_feather_scale(m);
    for (int i = 0; i < sp->point_count; i++) {
        MaskPointValue* o = &v[i];
        mask_point_eval(&sp->points[i], frame, o);
        float* xy[3] = { o->co, o->h1, o->h2 };
        for (int k = 0; k < 3; k++) {
            float px, py;
            mask_to_pixels(m, xy[k][0], xy[k][1], &px, &py);
            if (tracked) mat3_apply(h, px, py, &px, &py);
            xy[k][0] = px, xy[k][1] = py;
        }
        o->feather *= fs;
    }
    *n = sp->point_count;
    return v;
}

typedef struct Poly {
    float *xy, *f;
    int n, cap;
} Poly;

static bool poly_push(Poly* p, float x, float y, float f) {
    if (p->n >= p->cap) {
        int nc = p->cap ? p->cap * 2 : 256;
        float* nxy = realloc(p->xy, sizeof(float) * 2 * (size_t)nc);
        if (!nxy) return false;
        p->xy = nxy;
        float* nf = realloc(p->f, sizeof(float) * (size_t)nc);
        if (!nf) return false;
        p->f = nf;
        p->cap = nc;
    }
    p->xy[p->n * 2] = x, p->xy[p->n * 2 + 1] = y, p->f[p->n] = f;
    p->n++;
    return true;
}

static float smooth01(float t) { return t * t * (3 - 2 * t); }

int mask_spline_flatten(const Mask* m, const MaskLayer* l, const MaskSpline* sp, float frame, float tol, float** xy,
                        float** feather) {
    *xy = NULL;
    *feather = NULL;
    int n;
    MaskPointValue* v = mask_spline_eval(m, l, sp, frame, &n);
    if (!v) return 0;
    if (tol <= 0.0f) tol = 0.25f;
    Poly p = { 0 };
    bool ok = true;
    if (n == 1) {
        ok = poly_push(&p, v[0].co[0], v[0].co[1], v[0].feather);
    } else if (sp->type == MASK_SPLINE_BSPLINE) {
        // uniform cubic B-spline; open splines through their ends (reflected phantom points)
        int segs = sp->cyclic ? n : n - 1;
        for (int s = 0; s < segs && ok; s++) {
            const float* P[4];
            float fP[4];
            float ph[2][2];
            for (int k = 0; k < 4; k++) {
                int idx = s - 1 + k;
                if (sp->cyclic) {
                    idx = ((idx % n) + n) % n;
                    P[k] = v[idx].co, fP[k] = v[idx].feather;
                } else if (idx < 0) {
                    ph[0][0] = 2 * v[0].co[0] - v[1].co[0], ph[0][1] = 2 * v[0].co[1] - v[1].co[1];
                    P[k] = ph[0], fP[k] = v[0].feather;
                } else if (idx >= n) {
                    ph[1][0] = 2 * v[n - 1].co[0] - v[n - 2].co[0], ph[1][1] = 2 * v[n - 1].co[1] - v[n - 2].co[1];
                    P[k] = ph[1], fP[k] = v[n - 1].feather;
                } else {
                    P[k] = v[idx].co, fP[k] = v[idx].feather;
                }
            }
            float dd = 0;
            for (int k = 0; k < 2; k++) {
                float dx = P[k][0] - 2 * P[k + 1][0] + P[k + 2][0], dy = P[k][1] - 2 * P[k + 1][1] + P[k + 2][1];
                float d = sqrtf(dx * dx + dy * dy);
                if (d > dd) dd = d;
            }
            int steps = sp->resolution > 0 ? sp->resolution : (int)ceilf(sqrtf(dd * 0.75f / tol));
            if (steps < 1) steps = 1;
            if (steps > 1024) steps = 1024;
            int last = (!sp->cyclic && s == segs - 1) ? steps : steps - 1;
            for (int i = 0; i <= last && ok; i++) {
                float t = (float)i / (float)steps, t2 = t * t, t3 = t2 * t;
                float b0 = (1 - 3 * t + 3 * t2 - t3) / 6.0f, b1 = (4 - 6 * t2 + 3 * t3) / 6.0f,
                      b2 = (1 + 3 * t + 3 * t2 - 3 * t3) / 6.0f, b3 = t3 / 6.0f;
                float x = b0 * P[0][0] + b1 * P[1][0] + b2 * P[2][0] + b3 * P[3][0];
                float y = b0 * P[0][1] + b1 * P[1][1] + b2 * P[2][1] + b3 * P[3][1];
                float f = b0 * fP[0] + b1 * fP[1] + b2 * fP[2] + b3 * fP[3];
                ok = poly_push(&p, x, y, f);
            }
        }
    } else {
        int segs = sp->cyclic ? n : n - 1;
        for (int s = 0; s < segs && ok; s++) {
            const MaskPointValue* a = &v[s];
            const MaskPointValue* b = &v[(s + 1) % n];
            const float* p0 = a->co;
            const float* p1 = a->h2;
            const float* p2 = b->h1;
            const float* p3 = b->co;
            float d1x = p0[0] - 2 * p1[0] + p2[0], d1y = p0[1] - 2 * p1[1] + p2[1];
            float d2x = p1[0] - 2 * p2[0] + p3[0], d2y = p1[1] - 2 * p2[1] + p3[1];
            float dd = fmaxf(sqrtf(d1x * d1x + d1y * d1y), sqrtf(d2x * d2x + d2y * d2y));
            int steps = sp->resolution > 0 ? sp->resolution : (int)ceilf(sqrtf(dd * 0.75f / tol));
            if (steps < 1) steps = 1;
            if (steps > 1024) steps = 1024;
            int last = (!sp->cyclic && s == segs - 1) ? steps : steps - 1;
            for (int i = 0; i <= last && ok; i++) {
                float t = (float)i / (float)steps, u = 1 - t;
                float c0 = u * u * u, c1 = 3 * u * u * t, c2 = 3 * u * t * t, c3 = t * t * t;
                float x = c0 * p0[0] + c1 * p1[0] + c2 * p2[0] + c3 * p3[0];
                float y = c0 * p0[1] + c1 * p1[1] + c2 * p2[1] + c3 * p3[1];
                float f = a->feather + (b->feather - a->feather) * smooth01(t);
                ok = poly_push(&p, x, y, f);
            }
        }
    }
    free(v);
    if (!ok) {
        free(p.xy), free(p.f);
        return 0;
    }
    *xy = p.xy;
    *feather = p.f;
    return p.n;
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

uint64_t mask_hash(const Mask* m, float frame) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &m->width, sizeof m->width);
    h = fnv(h, &m->height, sizeof m->height);
    h = fnv(h, &frame, sizeof frame);
    h = fnv(h, &m->layer_count, sizeof m->layer_count);
    for (int li = 0; li < m->layer_count; li++) {
        const MaskLayer* l = &m->layers[li];
        h = fnv(h, &l->kind, sizeof l->kind);
        h = fnv(h, &l->alpha, sizeof l->alpha);
        h = fnv(h, &l->blend, sizeof l->blend);
        h = fnv(h, &l->falloff, sizeof l->falloff);
        uint8_t flags[5] = { l->invert, l->holes, l->hide, l->hide_render, l->track.enabled };
        h = fnv(h, flags, sizeof flags);
        float th[9];
        mask_track_eval(&l->track, frame, th);
        h = fnv(h, th, sizeof th);
        for (int s = 0; s < l->spline_count; s++) {
            const MaskSpline* sp = &l->splines[s];
            h = fnv(h, &sp->type, sizeof sp->type);
            uint8_t sf[2] = { sp->cyclic, sp->fill };
            h = fnv(h, sf, sizeof sf);
            h = fnv(h, &sp->resolution, sizeof sp->resolution);
            h = fnv(h, &sp->stroke, sizeof sp->stroke);
            h = fnv(h, &sp->point_count, sizeof sp->point_count);
            for (int i = 0; i < sp->point_count; i++) {
                MaskPointValue v;
                mask_point_eval(&sp->points[i], frame, &v);
                h = fnv(h, &v, sizeof v);
            }
        }
        if (l->kind == MASK_LAYER_MATTE) {
            int f = (int)lrintf(frame);
            const MaskMatteFrame* mf =
                f >= l->matte.first && f < l->matte.first + l->matte.count ? l->matte.frames[f - l->matte.first] : NULL;
            int has = mf != NULL;
            h = fnv(h, &has, sizeof has);
            if (mf) h = fnv(fnv(h, &mf->width, sizeof(int) * 2), mf->data, mf->len); // the content (copies differ in address)
        }
    }
    return h ? h : 1;
}

// --- Mattes: run-length of bytes or of 16-bit words (mattes are long runs of 0 and 1 with a soft edge) -----------------

static size_t rle_encode(const uint8_t* in, size_t n, uint8_t* out) { // out: up to 2 * n + 16 bytes
    size_t o = 0;
    size_t i = 0;
    while (i < n) {
        uint8_t v = in[i];
        size_t j = i + 1;
        while (j < n && in[j] == v) j++;
        size_t run = j - i;
        out[o++] = v;
        while (run >= 0x80) {
            out[o++] = (uint8_t)(run & 0x7F) | 0x80;
            run >>= 7;
        }
        out[o++] = (uint8_t)run;
        i = j;
    }
    return o;
}

// 16 bits: the value (little endian) then the run as above. out: up to 3 * n + 16 bytes.
static size_t rle_encode16(const uint16_t* in, size_t n, uint8_t* out) {
    size_t o = 0, i = 0;
    while (i < n) {
        uint16_t v = in[i];
        size_t j = i + 1;
        while (j < n && in[j] == v) j++;
        size_t run = j - i;
        out[o++] = (uint8_t)(v & 0xFF);
        out[o++] = (uint8_t)(v >> 8);
        while (run >= 0x80) {
            out[o++] = (uint8_t)(run & 0x7F) | 0x80;
            run >>= 7;
        }
        out[o++] = (uint8_t)run;
        i = j;
    }
    return o;
}

static bool rle_decode16(const uint8_t* in, size_t len, uint16_t* out, size_t n) {
    size_t i = 0, o = 0;
    while (i + 1 < len && o < n) {
        uint16_t v = (uint16_t)(in[i] | (in[i + 1] << 8));
        i += 2;
        size_t run = 0;
        int shift = 0;
        while (i < len) {
            uint8_t b = in[i++];
            run |= (size_t)(b & 0x7F) << shift;
            shift += 7;
            if (!(b & 0x80)) break;
            if (shift > 56) return false;
        }
        if (run > n - o) return false;
        for (size_t k = 0; k < run; k++) out[o + k] = v;
        o += run;
    }
    return o == n;
}

static bool rle_decode(const uint8_t* in, size_t len, uint8_t* out, size_t n) {
    size_t i = 0, o = 0;
    while (i < len && o < n) {
        uint8_t v = in[i++];
        size_t run = 0;
        int shift = 0;
        while (i < len) {
            uint8_t b = in[i++];
            run |= (size_t)(b & 0x7F) << shift;
            shift += 7;
            if (!(b & 0x80)) break;
            if (shift > 56) return false;
        }
        if (run > n - o) return false;
        memset(out + o, v, run);
        o += run;
    }
    return o == n;
}

static bool matte_place(MaskLayer* l, int frame, MaskMatteFrame* f);

bool mask_matte_set(MaskLayer* l, int frame, const uint8_t* alpha, int w, int h) {
    size_t n = (size_t)w * h;
    uint8_t* tmp = malloc(2 * n + 16);
    if (!tmp) return false;
    size_t len = rle_encode(alpha, n, tmp);
    MaskMatteFrame* f = malloc(sizeof *f + len);
    if (!f) {
        free(tmp);
        return false;
    }
    f->refs = 1;
    f->width = w, f->height = h, f->bits = 8, f->len = len;
    memcpy(f->data, tmp, len);
    free(tmp);
    return matte_place(l, frame, f);
}

bool mask_matte_set16(MaskLayer* l, int frame, const uint16_t* alpha, int w, int h) {
    size_t n = (size_t)w * h;
    uint8_t* tmp = malloc(3 * n + 16);
    if (!tmp) return false;
    size_t len = rle_encode16(alpha, n, tmp);
    MaskMatteFrame* f = malloc(sizeof *f + len);
    if (!f) {
        free(tmp);
        return false;
    }
    f->refs = 1;
    f->width = w, f->height = h, f->bits = 16, f->len = len;
    memcpy(f->data, tmp, len);
    free(tmp);
    return matte_place(l, frame, f);
}

// Puts a new frame at `frame` (the layer's array grows), replacing the one there; frees f on failure.
static bool matte_place(MaskLayer* l, int frame, MaskMatteFrame* f) {
    MaskMatte* mt = &l->matte;
    if (mt->count == 0) {
        mt->frames = calloc(1, sizeof *mt->frames);
        if (!mt->frames) {
            free(f);
            return false;
        }
        mt->first = frame, mt->count = 1;
    } else if (frame < mt->first || frame >= mt->first + mt->count) {
        int nf = frame < mt->first ? frame : mt->first;
        int nl = frame >= mt->first + mt->count ? frame : mt->first + mt->count - 1;
        MaskMatteFrame** nfr = calloc((size_t)(nl - nf + 1), sizeof *nfr);
        if (!nfr) {
            free(f);
            return false;
        }
        memcpy(nfr + (mt->first - nf), mt->frames, sizeof *nfr * (size_t)mt->count);
        free(mt->frames);
        mt->frames = nfr, mt->first = nf, mt->count = nl - nf + 1;
    }
    MaskMatteFrame** slot = &mt->frames[frame - mt->first];
    mask_matte_frame_release(*slot);
    *slot = f;
    return true;
}

static const MaskMatteFrame* matte_at(const MaskLayer* l, int frame) {
    const MaskMatte* mt = &l->matte;
    return frame >= mt->first && frame < mt->first + mt->count ? mt->frames[frame - mt->first] : NULL;
}

bool mask_matte_has(const MaskLayer* l, int frame) { return matte_at(l, frame) != NULL; }

MaskMatteFrame* mask_matte_take(MaskLayer* l, int frame) {
    MaskMatte* mt = &l->matte;
    if (frame < mt->first || frame >= mt->first + mt->count) return NULL;
    MaskMatteFrame* f = mt->frames[frame - mt->first];
    mt->frames[frame - mt->first] = NULL;
    return f;
}

bool mask_matte_put(MaskLayer* l, int frame, MaskMatteFrame* f) { return f && matte_place(l, frame, f); }

uint8_t* mask_matte_get(const MaskLayer* l, int frame, int* w, int* h) {
    const MaskMatteFrame* f = matte_at(l, frame);
    if (!f) return NULL;
    size_t n = (size_t)f->width * f->height;
    uint8_t* out = malloc(n ? n : 1);
    if (!out) return NULL;
    bool ok;
    if (f->bits == 16) {
        uint16_t* t = malloc(sizeof *t * (n ? n : 1));
        ok = t && rle_decode16(f->data, f->len, t, n);
        for (size_t i = 0; ok && i < n; i++) out[i] = (uint8_t)(((uint32_t)t[i] * 255u + 32767u) / 65535u);
        free(t);
    } else {
        ok = rle_decode(f->data, f->len, out, n);
    }
    if (!ok) {
        free(out);
        return NULL;
    }
    *w = f->width, *h = f->height;
    return out;
}

uint16_t* mask_matte_get16(const MaskLayer* l, int frame, int* w, int* h) {
    const MaskMatteFrame* f = matte_at(l, frame);
    if (!f) return NULL;
    size_t n = (size_t)f->width * f->height;
    uint16_t* out = malloc(sizeof *out * (n ? n : 1));
    if (!out) return NULL;
    bool ok;
    if (f->bits == 16) {
        ok = rle_decode16(f->data, f->len, out, n);
    } else {
        uint8_t* t = malloc(n ? n : 1);
        ok = t && rle_decode(f->data, f->len, t, n);
        for (size_t i = 0; ok && i < n; i++) out[i] = (uint16_t)(t[i] * 257u);
        free(t);
    }
    if (!ok) {
        free(out);
        return NULL;
    }
    *w = f->width, *h = f->height;
    return out;
}

int mask_matte_bits(const MaskLayer* l, int frame) {
    const MaskMatteFrame* f = matte_at(l, frame);
    return f ? f->bits : 0;
}

int mask_matte_frames(const MaskLayer* l) {
    int n = 0;
    for (int i = 0; i < l->matte.count; i++) n += l->matte.frames[i] != NULL;
    return n;
}

void mask_seed_set(MaskLayer* l, const MaskSeed* s) {
    MaskMatte* mt = &l->matte;
    int i;
    for (i = 0; i < mt->seed_count; i++)
        if (mt->seeds[i].frame == s->frame) break;
    if (i == mt->seed_count) {
        MaskSeed* ns = realloc(mt->seeds, sizeof *ns * (size_t)(mt->seed_count + 1));
        if (!ns) return;
        mt->seeds = ns;
        memset(&mt->seeds[i], 0, sizeof mt->seeds[i]);
        mt->seed_count++;
    }
    MaskSeed* d = &mt->seeds[i];
    mask_seed_free(d);
    *d = *s;
    seed_copy_arrays(d, s);
}

const MaskSeed* mask_seed_get(const MaskLayer* l, int frame) {
    for (int i = 0; i < l->matte.seed_count; i++)
        if (l->matte.seeds[i].frame == frame) return &l->matte.seeds[i];
    return NULL;
}

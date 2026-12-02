// 2D drawing over the view by frame (drawover.h).
#include "drawover.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "seq_render.h"

#define DOP_PER_LINE 32 // points per "dop" line of the file

static void stroke_free(DrawStroke* st) {
    free(st->pts);
    free(st->pressure);
    st->pts = st->pressure = NULL;
    st->count = 0;
}

void drawover_init(Drawover* d) {
    memset(d, 0, sizeof *d);
    d->layer_count = 1;
    snprintf(d->layers[0].name, sizeof d->layers[0].name, "%s", "Camada");
    d->layers[0].opacity = 1.0f;
    d->onion_before = d->onion_after = 1;
    d->in_playblast = true;
}

void drawover_free(Drawover* d) {
    if (!d) return;
    for (int i = 0; i < d->stroke_count; i++) stroke_free(&d->strokes[i]);
    free(d->strokes);
    free(d->keys);
    memset(d, 0, sizeof *d);
}

bool drawover_copy(Drawover* dst, const Drawover* src) {
    *dst = *src;
    dst->keys = NULL;
    dst->strokes = NULL;
    dst->key_cap = dst->key_count = 0;
    dst->stroke_cap = dst->stroke_count = 0;
    if (src->key_count) {
        dst->keys = malloc(sizeof *dst->keys * (size_t)src->key_count);
        if (!dst->keys) goto fail;
        memcpy(dst->keys, src->keys, sizeof *dst->keys * (size_t)src->key_count);
        dst->key_count = dst->key_cap = src->key_count;
    }
    if (src->stroke_count) {
        dst->strokes = calloc((size_t)src->stroke_count, sizeof *dst->strokes);
        if (!dst->strokes) goto fail;
        dst->stroke_cap = src->stroke_count;
        for (int i = 0; i < src->stroke_count; i++) {
            const DrawStroke* a = &src->strokes[i];
            DrawStroke* b = &dst->strokes[i];
            *b = *a;
            b->pts = NULL;
            b->pressure = NULL;
            b->count = 0;
            dst->stroke_count = i + 1;
            if (a->count) {
                b->pts = malloc(sizeof *b->pts * 2 * (size_t)a->count);
                if (!b->pts) goto fail;
                memcpy(b->pts, a->pts, sizeof *b->pts * 2 * (size_t)a->count);
                if (a->pressure) {
                    b->pressure = malloc(sizeof *b->pressure * (size_t)a->count);
                    if (!b->pressure) goto fail;
                    memcpy(b->pressure, a->pressure, sizeof *b->pressure * (size_t)a->count);
                }
                b->count = a->count;
            }
        }
    }
    return true;
fail:
    drawover_free(dst);
    return false;
}

bool drawover_empty(const Drawover* d) { return !d || d->stroke_count == 0; }

int drawover_layer_add(Drawover* d, const char* name) {
    if (d->layer_count >= DRAWOVER_MAX_LAYERS) return -1;
    DrawLayer* l = &d->layers[d->layer_count];
    memset(l, 0, sizeof *l);
    snprintf(l->name, sizeof l->name, "%s", name && name[0] ? name : "Camada");
    l->opacity = 1.0f;
    d->layer_active = d->layer_count++;
    return d->layer_active;
}

void drawover_layer_remove(Drawover* d, int layer) {
    if (layer < 0 || layer >= d->layer_count) return;
    for (int k = d->key_count - 1; k >= 0; k--)
        if (d->keys[k].layer == layer) drawover_key_remove(d, k);
    if (d->layer_count == 1) return;
    for (int i = layer; i < d->layer_count - 1; i++) d->layers[i] = d->layers[i + 1];
    d->layer_count--;
    for (int k = 0; k < d->key_count; k++)
        if (d->keys[k].layer > layer) d->keys[k].layer--;
    for (int i = 0; i < d->stroke_count; i++)
        if (d->strokes[i].layer > layer) d->strokes[i].layer--;
    if (d->layer_active >= d->layer_count) d->layer_active = d->layer_count - 1;
}

int drawover_key_find(const Drawover* d, int layer, int frame) {
    for (int k = 0; k < d->key_count; k++)
        if (d->keys[k].layer == layer && d->keys[k].frame == frame) return k;
    return -1;
}

int drawover_key_visible(const Drawover* d, int layer, int frame) {
    int best = -1;
    for (int k = 0; k < d->key_count; k++) {
        const DrawKey* key = &d->keys[k];
        if (key->layer != layer || key->frame > frame) continue;
        if (best < 0 || key->frame > d->keys[best].frame) best = k;
    }
    if (best < 0) return -1;
    const DrawKey* key = &d->keys[best];
    if (key->hold > 0 && frame >= key->frame + key->hold) return -1;
    return best;
}

static int key_cmp(const void* a, const void* b) {
    const DrawKey *x = a, *y = b;
    if (x->layer != y->layer) return x->layer < y->layer ? -1 : 1;
    return x->frame < y->frame ? -1 : x->frame > y->frame;
}

int drawover_key_add(Drawover* d, int layer, int frame, int hold) {
    if (layer < 0 || layer >= d->layer_count) return -1;
    int k = drawover_key_find(d, layer, frame);
    if (k >= 0) {
        d->keys[k].hold = hold < 0 ? 0 : hold;
        return k;
    }
    if (d->key_count == d->key_cap) {
        int cap = d->key_cap ? d->key_cap * 2 : 16;
        DrawKey* nk = realloc(d->keys, sizeof *nk * (size_t)cap);
        if (!nk) return -1;
        d->keys = nk;
        d->key_cap = cap;
    }
    DrawKey key = { layer, frame, hold < 0 ? 0 : hold };
    d->keys[d->key_count++] = key;
    qsort(d->keys, (size_t)d->key_count, sizeof *d->keys, key_cmp);
    return drawover_key_find(d, layer, frame);
}

void drawover_key_remove(Drawover* d, int key) {
    if (key < 0 || key >= d->key_count) return;
    DrawKey k = d->keys[key];
    for (int i = d->stroke_count - 1; i >= 0; i--)
        if (d->strokes[i].layer == k.layer && d->strokes[i].frame == k.frame) drawover_stroke_remove(d, i);
    memmove(&d->keys[key], &d->keys[key + 1], sizeof *d->keys * (size_t)(d->key_count - key - 1));
    d->key_count--;
}

bool drawover_key_move(Drawover* d, int key, int frame) {
    if (key < 0 || key >= d->key_count) return false;
    DrawKey* k = &d->keys[key];
    if (k->frame == frame) return true;
    if (drawover_key_find(d, k->layer, frame) >= 0) return false;
    for (int i = 0; i < d->stroke_count; i++)
        if (d->strokes[i].layer == k->layer && d->strokes[i].frame == k->frame) d->strokes[i].frame = frame;
    k->frame = frame;
    qsort(d->keys, (size_t)d->key_count, sizeof *d->keys, key_cmp);
    return true;
}

int drawover_key_neighbors(const Drawover* d, int layer, int frame, int dir, int* frames, int cap) {
    int n = 0;
    int at = frame;
    while (n < cap) {
        int best = -1;
        for (int k = 0; k < d->key_count; k++) {
            const DrawKey* key = &d->keys[k];
            if (key->layer != layer) continue;
            if (dir < 0 ? key->frame >= at : key->frame <= at) continue;
            if (best < 0 || (dir < 0 ? key->frame > d->keys[best].frame : key->frame < d->keys[best].frame)) best = k;
        }
        if (best < 0) break;
        frames[n++] = d->keys[best].frame;
        at = d->keys[best].frame;
    }
    return n;
}

int drawover_key_for_drawing(Drawover* d, int layer, int frame, int new_hold) {
    if (layer < 0 || layer >= d->layer_count) return -1;
    int k = drawover_key_find(d, layer, frame);
    if (k >= 0) return k;
    k = drawover_key_visible(d, layer, frame);
    if (k >= 0 && d->keys[k].hold > 0) return k; // an interval set by the animator: the drawing goes into it
    return drawover_key_add(d, layer, frame, new_hold);
}

int drawover_stroke_add(Drawover* d, int key, int kind, int space, const float color[4], float width, const float* pts,
                        const float* pressure, int n, const char* text) {
    if (key < 0 || key >= d->key_count || n <= 0 || !pts) return -1;
    if (d->stroke_count == d->stroke_cap) {
        int cap = d->stroke_cap ? d->stroke_cap * 2 : 32;
        DrawStroke* ns = realloc(d->strokes, sizeof *ns * (size_t)cap);
        if (!ns) return -1;
        d->strokes = ns;
        d->stroke_cap = cap;
    }
    DrawStroke st;
    memset(&st, 0, sizeof st);
    st.layer = d->keys[key].layer;
    st.frame = d->keys[key].frame;
    st.kind = (uint8_t)(kind >= 0 && kind < DRAW_KIND_COUNT ? kind : DRAW_FREEHAND);
    st.space = (uint8_t)(space == DRAW_SPACE_CAMERA ? DRAW_SPACE_CAMERA : DRAW_SPACE_VIEW);
    memcpy(st.color, color, sizeof st.color);
    st.width = width > 0.0f ? width : 0.004f;
    st.pts = malloc(sizeof *st.pts * 2 * (size_t)n);
    if (!st.pts) return -1;
    memcpy(st.pts, pts, sizeof *st.pts * 2 * (size_t)n);
    if (pressure) {
        st.pressure = malloc(sizeof *st.pressure * (size_t)n);
        if (st.pressure) memcpy(st.pressure, pressure, sizeof *st.pressure * (size_t)n);
    }
    st.count = n;
    if (text) snprintf(st.text, sizeof st.text, "%s", text);
    d->strokes[d->stroke_count] = st;
    return d->stroke_count++;
}

void drawover_stroke_remove(Drawover* d, int stroke) {
    if (stroke < 0 || stroke >= d->stroke_count) return;
    stroke_free(&d->strokes[stroke]);
    memmove(&d->strokes[stroke], &d->strokes[stroke + 1], sizeof *d->strokes * (size_t)(d->stroke_count - stroke - 1));
    d->stroke_count--;
}

int drawover_key_stroke_count(const Drawover* d, int key) {
    if (key < 0 || key >= d->key_count) return 0;
    int n = 0;
    for (int i = 0; i < d->stroke_count; i++)
        if (d->strokes[i].layer == d->keys[key].layer && d->strokes[i].frame == d->keys[key].frame) n++;
    return n;
}

static float seg_dist(float px, float py, float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
    float t = l2 > 1e-12f ? ((px - ax) * dx + (py - ay) * dy) / l2 : 0.0f;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    float cx = ax + dx * t - px, cy = ay + dy * t - py;
    return sqrtf(cx * cx + cy * cy);
}

int drawover_erase(Drawover* d, int layer, int frame, float x, float y, float r, float aspect) {
    int key = drawover_key_visible(d, layer, frame);
    if (key < 0 || d->layers[layer].lock) return 0;
    int kf = d->keys[key].frame;
    if (aspect <= 0.0f) aspect = 1.0f;
    int changed = 0;
    // the distances in the frame's height units: x scaled by the aspect
    for (int i = d->stroke_count - 1; i >= 0; i--) {
        DrawStroke* st = &d->strokes[i];
        if (st->layer != layer || st->frame != kf) continue;
        if (st->kind != DRAW_FREEHAND) {
            bool hit = false;
            if (st->kind == DRAW_TEXT) {
                float h = st->width, w = h * 0.6f * (float)strlen(st->text) / aspect;
                hit = x >= st->pts[0] - r / aspect && x <= st->pts[0] + w + r / aspect && y >= st->pts[1] - r && y <= st->pts[1] + h + r;
            } else {
                hit = st->count >= 2 && seg_dist(x * aspect, y, st->pts[0] * aspect, st->pts[1], st->pts[2] * aspect, st->pts[3]) <= r;
            }
            if (hit) {
                drawover_stroke_remove(d, i);
                changed++;
            }
            continue;
        }
        // freehand: drop the points under the eraser; the runs that are left become strokes
        bool any = false;
        for (int p = 0; p < st->count && !any; p++) any = hypotf((st->pts[p * 2] - x) * aspect, st->pts[p * 2 + 1] - y) <= r;
        if (!any) continue;
        changed++;
        DrawStroke src = *st;
        // detach: the stroke's slot goes, then the runs are added back (they take new slots at the end)
        memmove(&d->strokes[i], &d->strokes[i + 1], sizeof *d->strokes * (size_t)(d->stroke_count - i - 1));
        d->stroke_count--;
        int run0 = -1;
        int k = drawover_key_find(d, layer, kf);
        for (int p = 0; p <= src.count; p++) {
            bool keep = p < src.count && hypotf((src.pts[p * 2] - x) * aspect, src.pts[p * 2 + 1] - y) > r;
            if (keep && run0 < 0) run0 = p;
            if (!keep && run0 >= 0) {
                int n = p - run0;
                if (n >= 2 && k >= 0)
                    drawover_stroke_add(d, k, DRAW_FREEHAND, src.space, src.color, src.width, &src.pts[run0 * 2],
                                        src.pressure ? &src.pressure[run0] : NULL, n, NULL);
                run0 = -1;
            }
        }
        stroke_free(&src);
    }
    return changed;
}

void drawover_each_visible(const Drawover* d, int frame, DrawStrokeFn fn, void* user) {
    if (!d) return;
    for (int l = 0; l < d->layer_count; l++) {
        if (d->layers[l].hide) continue;
        int key = drawover_key_visible(d, l, frame);
        if (key < 0) continue;
        int kf = d->keys[key].frame;
        for (int i = 0; i < d->stroke_count; i++)
            if (d->strokes[i].layer == l && d->strokes[i].frame == kf) fn(&d->strokes[i], d->layers[l].opacity, user);
    }
}

static void count_fn(const DrawStroke* st, float opacity, void* user) {
    (void)st, (void)opacity;
    (*(int*)user)++;
}

int drawover_visible_count(const Drawover* d, int frame) {
    int n = 0;
    drawover_each_visible(d, frame, count_fn, &n);
    return n;
}

// --- File ----------------------------------------------------------------------------------------------------------

static void clean(char* dst, size_t cap, const char* src) {
    snprintf(dst, cap, "%s", src);
    for (char* p = dst; *p; p++)
        if (*p == '\n' || *p == '\r') *p = ' ';
}

void drawover_write(FILE* f, const Drawover* d) {
    if (!d || (!d->stroke_count && !d->key_count)) return;
    fprintf(f, "drawover %d %d %d %d %d %d %d %d\n", d->layer_count, d->key_count, d->stroke_count, d->layer_active, d->onion ? 1 : 0,
            d->onion_before, d->onion_after, d->in_playblast ? 1 : 0);
    for (int l = 0; l < d->layer_count; l++) {
        char name[DRAWOVER_LAYER_NAME];
        clean(name, sizeof name, d->layers[l].name);
        fprintf(f, "dol %d %d %.9g %s\n", d->layers[l].hide ? 1 : 0, d->layers[l].lock ? 1 : 0, d->layers[l].opacity, name);
    }
    for (int k = 0; k < d->key_count; k++) fprintf(f, "dok %d %d %d\n", d->keys[k].layer, d->keys[k].frame, d->keys[k].hold);
    for (int i = 0; i < d->stroke_count; i++) {
        const DrawStroke* st = &d->strokes[i];
        fprintf(f, "dos %d %d %d %d %.9g %.9g %.9g %.9g %.9g %d %d\n", st->layer, st->frame, st->kind, st->space, st->color[0], st->color[1],
                st->color[2], st->color[3], st->width, st->count, st->pressure ? 1 : 0);
        for (int p = 0; p < st->count; p += DOP_PER_LINE) {
            fprintf(f, "dop");
            for (int q = p; q < st->count && q < p + DOP_PER_LINE; q++) {
                fprintf(f, " %.7g %.7g", st->pts[q * 2], st->pts[q * 2 + 1]);
                if (st->pressure) fprintf(f, " %.4g", st->pressure[q]);
            }
            fprintf(f, "\n");
        }
        if (st->kind == DRAW_TEXT) {
            char t[DRAWOVER_TEXT_LEN];
            clean(t, sizeof t, st->text);
            fprintf(f, "dot %s\n", t);
        }
    }
}

bool drawover_read(Drawover* d, const char* first, bool (*next)(void* user, char* out, size_t cap), void* user) {
    drawover_init(d);
    int nl = 0, nk = 0, ns = 0, active = 0, onion = 0, ob = 1, oa = 1, pb = 1;
    if (sscanf(first, "drawover %d %d %d %d %d %d %d %d", &nl, &nk, &ns, &active, &onion, &ob, &oa, &pb) != 8 || nl < 1 ||
        nl > DRAWOVER_MAX_LAYERS || nk < 0 || ns < 0 || nk > 1000000 || ns > 10000000)
        return false;
    // a "dop" line holds DOP_PER_LINE points of 3 numbers
    size_t cap = 64 + DOP_PER_LINE * 3 * 24;
    char* line = malloc(cap);
    if (!line) return false;
    bool ok = false;
    d->layer_count = nl;
    d->onion = onion != 0, d->onion_before = ob, d->onion_after = oa, d->in_playblast = pb != 0;
    for (int l = 0; l < nl; l++) {
        int hide = 0, lock = 0, at = 0;
        float op = 1.0f;
        if (!next(user, line, cap) || sscanf(line, "dol %d %d %f %n", &hide, &lock, &op, &at) < 3) goto done;
        d->layers[l].hide = hide != 0, d->layers[l].lock = lock != 0, d->layers[l].opacity = op;
        snprintf(d->layers[l].name, sizeof d->layers[l].name, "%s", at > 0 ? line + at : "");
    }
    d->layer_active = active >= 0 && active < nl ? active : 0;
    for (int k = 0; k < nk; k++) {
        int layer = 0, frame = 0, hold = 0;
        if (!next(user, line, cap) || sscanf(line, "dok %d %d %d", &layer, &frame, &hold) != 3 || layer < 0 || layer >= nl) goto done;
        if (drawover_key_add(d, layer, frame, hold) < 0) goto done;
    }
    for (int i = 0; i < ns; i++) {
        int layer = 0, frame = 0, kind = 0, space = 0, count = 0, has_p = 0;
        float col[4], width;
        if (!next(user, line, cap) || sscanf(line, "dos %d %d %d %d %f %f %f %f %f %d %d", &layer, &frame, &kind, &space, &col[0], &col[1],
                                             &col[2], &col[3], &width, &count, &has_p) != 11 ||
            count < 1 || count > 1000000)
            goto done;
        float* pts = malloc(sizeof *pts * 2 * (size_t)count);
        float* prs = has_p ? malloc(sizeof *prs * (size_t)count) : NULL;
        bool good = pts && (!has_p || prs);
        for (int p = 0; good && p < count; p += DOP_PER_LINE) {
            good = next(user, line, cap) && strncmp(line, "dop", 3) == 0;
            const char* c = line + 3;
            for (int q = p; good && q < count && q < p + DOP_PER_LINE; q++) {
                char* e;
                pts[q * 2] = strtof(c, &e);
                good = e != c;
                c = e;
                pts[q * 2 + 1] = strtof(c, &e);
                good = good && e != c;
                c = e;
                if (has_p) {
                    prs[q] = strtof(c, &e);
                    good = good && e != c;
                    c = e;
                }
            }
        }
        char text[DRAWOVER_TEXT_LEN] = "";
        if (good && kind == DRAW_TEXT) {
            good = next(user, line, cap) && strncmp(line, "dot", 3) == 0;
            if (good) snprintf(text, sizeof text, "%s", line[3] == ' ' ? line + 4 : "");
        }
        int key = good ? drawover_key_find(d, layer, frame) : -1;
        if (good && key < 0) key = drawover_key_add(d, layer, frame, 0);
        good = good && key >= 0 && drawover_stroke_add(d, key, kind, space, col, width, pts, prs, count, text) >= 0;
        free(pts);
        free(prs);
        if (!good) goto done;
    }
    ok = true;
done:
    free(line);
    if (!ok) drawover_free(d);
    return ok;
}

// --- Rasterizing (the playblast) -------------------------------------------------------------------------------------

typedef struct Raster {
    uint8_t* rgba;
    int w, h;
    int painted;
} Raster;

static void blend_px(Raster* r, int x, int y, const float c[4], float cov) {
    if (x < 0 || y < 0 || x >= r->w || y >= r->h || cov <= 0.0f) return;
    float a = c[3] * (cov > 1.0f ? 1.0f : cov);
    uint8_t* p = &r->rgba[((size_t)y * r->w + x) * 4];
    for (int k = 0; k < 3; k++) {
        float v = c[k] < 0.0f ? 0.0f : (c[k] > 1.0f ? 1.0f : c[k]);
        p[k] = (uint8_t)lroundf((float)p[k] * (1.0f - a) + v * 255.0f * a);
    }
}

// A capsule from (ax, ay) to (bx, by) with radii ra, rb (pixels), coverage by distance (1 px of antialiasing). The
// pixels of the joint between two segments are painted by both: the max of the two is not tracked, so a thick
// translucent stroke darkens slightly at its joints (the viewport's ImGui polyline does the same).
static void capsule(Raster* r, float ax, float ay, float bx, float by, float ra, float rb, const float c[4]) {
    float rm = fmaxf(ra, rb) + 1.0f;
    int x0 = (int)floorf(fminf(ax, bx) - rm), x1 = (int)ceilf(fmaxf(ax, bx) + rm);
    int y0 = (int)floorf(fminf(ay, by) - rm), y1 = (int)ceilf(fmaxf(ay, by) + rm);
    if (x1 < 0 || y1 < 0 || x0 >= r->w || y0 >= r->h) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= r->w) x1 = r->w - 1;
    if (y1 >= r->h) y1 = r->h - 1;
    float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f;
            float t = l2 > 1e-9f ? ((px - ax) * dx + (py - ay) * dy) / l2 : 0.0f;
            t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
            float cx = ax + dx * t - px, cy = ay + dy * t - py;
            float rad = ra + (rb - ra) * t;
            float cov = rad + 0.5f - sqrtf(cx * cx + cy * cy);
            if (cov > 0.0f) blend_px(r, x, y, c, cov);
        }
}

typedef struct RenderCtx {
    Raster* r;
    float alpha;
} RenderCtx;

static void render_stroke(const DrawStroke* st, float opacity, void* user) {
    RenderCtx* ctx = user;
    Raster* r = ctx->r;
    float c[4] = { st->color[0], st->color[1], st->color[2], st->color[3] * opacity * ctx->alpha };
    float W = (float)r->w, H = (float)r->h;
    float rad = fmaxf(st->width * H * 0.5f, 0.5f);
    r->painted++;
    if (st->kind == DRAW_TEXT) {
        int tw = 0, th = 0;
        float* m = seq_text_mask(st->text, fmaxf(st->width * H, 4.0f), 0.0f, &tw, &th);
        if (!m) return;
        int ox = (int)lroundf(st->pts[0] * W), oy = (int)lroundf(st->pts[1] * H);
        for (int y = 0; y < th; y++)
            for (int x = 0; x < tw; x++) blend_px(r, ox + x, oy + y, c, m[(size_t)y * tw + x]);
        free(m);
        return;
    }
    if (st->count == 1) {
        capsule(r, st->pts[0] * W, st->pts[1] * H, st->pts[0] * W, st->pts[1] * H, rad, rad, c);
        return;
    }
    for (int i = 0; i + 1 < st->count; i++) {
        float pa = st->pressure ? fmaxf(st->pressure[i], 0.1f) : 1.0f, pb = st->pressure ? fmaxf(st->pressure[i + 1], 0.1f) : 1.0f;
        capsule(r, st->pts[i * 2] * W, st->pts[i * 2 + 1] * H, st->pts[i * 2 + 2] * W, st->pts[i * 2 + 3] * H, rad * pa, rad * pb, c);
    }
    if (st->kind == DRAW_ARROW && st->count >= 2) { // the head: two strokes back from the tip, 30 degrees each side
        float ax = st->pts[0] * W, ay = st->pts[1] * H, bx = st->pts[2] * W, by = st->pts[3] * H;
        float dx = bx - ax, dy = by - ay, len = sqrtf(dx * dx + dy * dy);
        if (len < 1e-3f) return;
        dx /= len, dy /= len;
        float hl = fminf(len * 0.35f, fmaxf(rad * 6.0f, 12.0f));
        for (int s = -1; s <= 1; s += 2) {
            float cs = 0.866f, sn = 0.5f * (float)s;
            float hx = -(dx * cs - dy * sn), hy = -(dx * sn + dy * cs);
            capsule(r, bx, by, bx + hx * hl, by + hy * hl, rad, rad, c);
        }
    }
}

int drawover_render_rgba(const Drawover* d, int frame, uint8_t* rgba, int w, int h) {
    if (!d || !rgba || w <= 0 || h <= 0) return 0;
    Raster r = { rgba, w, h, 0 };
    RenderCtx ctx = { &r, 1.0f };
    drawover_each_visible(d, frame, render_stroke, &ctx);
    return r.painted;
}

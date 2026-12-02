// Brush strokes and the other painting tools of the texturing (texbrush.h).
#include "texbrush.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh.h"
#include "platform.h"
#include "scene.h"
#include "texcomp.h"

#define TK_BASE_T const uint32_t*
#define TK_WORD(base, i) ((base)[i])
#define TK_SAMPLE(plane, x, y, tile) tk4(0.0f, 0.0f, 0.0f, 0.0f)
#define TK_OP(i) 0u
#include "kernel/texpaint_kernel.h"

#define BRUSH_FILL_UID 0xfff00000u

void texbrush_default(TexBrush* b) {
    memset(b, 0, sizeof *b);
    b->size = 40.0f;
    b->flow = 1.0f;
    b->opacity = 1.0f;
    b->hardness = 0.5f;
    b->spacing = 0.1f;
    b->occlusion = true;
    b->pressure_size = true;
    b->mask_value = 1.0f;
    b->stencil_scale = 512.0f;
    b->smudge = 0.5f;
    b->clone_dx = -80.0f;
    b->fill_mode = TFM_POLYGON;
    b->seed = 1;
    for (int c = 0; c < TCH_COUNT; c++) {
        const TexChannelDef* d = texchannel_def(c);
        b->ch[c].on = c == TCH_BASE_COLOR || c == TCH_ROUGHNESS || c == TCH_METALLIC || c == TCH_HEIGHT;
        memcpy(b->ch[c].value, d->def, sizeof d->def);
    }
    b->ch[TCH_BASE_COLOR].value[0] = 0.8f; // a light gray
    b->ch[TCH_BASE_COLOR].value[1] = 0.8f;
    b->ch[TCH_BASE_COLOR].value[2] = 0.8f;
    b->ch[TCH_ROUGHNESS].value[0] = b->ch[TCH_ROUGHNESS].value[1] = b->ch[TCH_ROUGHNESS].value[2] = 0.3f;
    b->ch[TCH_HEIGHT].value[0] = b->ch[TCH_HEIGHT].value[1] = b->ch[TCH_HEIGHT].value[2] = 0.0f;
    texfill_default(&b->fill);
}

static uint32_t xorshift(uint32_t* s) {
    uint32_t x = *s ? *s : 0x9e3779b9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}
static float frand(uint32_t* s) { return (xorshift(s) & 0xffffff) / 16777215.0f; }

// --- Stroke setup -------------------------------------------------------------------------------------------------

static bool channel_painted(const TexStroke* st, int c) {
    if (st->mask) return c == 0;
    return st->t->ch[c].on && st->brush.ch[c].on;
}

bool texstroke_begin(TexStroke* st, Scene* s, TexProject* p, TexSet* t, int tool, const TexBrush* brush,
                     const TexView* view, TexDepth* depth) {
    memset(st, 0, sizeof *st);
    if (!t || t->active < 0 || t->active >= t->layer_count) return false;
    TexLayer* l = &t->layers[t->active];
    // folders and instances have no content to paint; their masks are painted like any (Substance's folder masks)
    if ((l->type == TLT_FOLDER || l->type == TLT_INSTANCE) && !(t->active_mask && l->has_mask)) return false;
    st->scene = s;
    st->p = p;
    st->t = t;
    st->layer = t->active;
    st->mask = t->active_mask && l->has_mask;
    st->effect = t->active_effect;
    st->tool = tool;
    st->brush = *brush;
    st->view = *view;
    st->depth = brush->occlusion ? depth : NULL;
    st->rng = brush->seed * 2654435761u + 12345u;
    st->mesh = texcomp_mesh(s, p, NULL);
    st->pm = texcomp_posmap(s, p, t);
    if (!st->mesh || !st->pm) return false;
    TexDepth* dd = depth;
    st->depth = brush->occlusion ? dd : NULL;
    // a fill layer gets a paint effect on top of its content when painted (Substance paints fill layers' masks; here
    // painting the content of a fill adds the paint over it)
    if (!st->mask) {
        bool has_paint = false;
        for (int i = 0; i < l->content_count; i++) has_paint |= l->content[i].type == TFX_PAINT;
        if (!has_paint) texlayer_add_effect(texpaint_data(s), l, false, TFX_PAINT);
    }
    int any = 0;
    for (int c = 0; c < TCH_COUNT; c++) {
        if (!channel_painted(st, c)) continue;
        st->target[c] = texlayer_paint_plane(l, t, st->mask, st->effect, c);
        if (!st->target[c]) continue;
        st->before[c] = texplane_copy(st->target[c]);
        if (!st->before[c]) {
            texstroke_cancel(st);
            return false;
        }
        if (tool == TT_PAINT && brush->use_fill && !st->mask && brush->fill.src[c].kind >= TSRC_IMAGE)
            st->fill_src[c] = texcomp_fill_plane(s, p, t, &brush->fill, BRUSH_FILL_UID + (uint32_t)c, c);
        if (tool == TT_CLONE && !st->mask) st->clone_src[c] = texcomp_channel(s, p, t, c);
        any++;
    }
    if (tool == TT_CLONE && st->mask) st->clone_src[0] = NULL;
    if (!any) {
        texstroke_cancel(st);
        return false;
    }
    st->nblocks = st->pm->bw * st->pm->bh * st->pm->tiles;
    st->alpha = calloc((size_t)st->nblocks, sizeof *st->alpha);
    st->dirty = calloc((size_t)st->nblocks, 1);
    if (!st->alpha || !st->dirty) {
        texstroke_cancel(st);
        return false;
    }
    return true;
}

static void stroke_free(TexStroke* st) {
    for (int c = 0; c < TCH_COUNT; c++) {
        texplane_free(st->before[c]);
        st->before[c] = NULL;
    }
    if (st->alpha)
        for (int i = 0; i < st->nblocks; i++) free(st->alpha[i]);
    free(st->alpha);
    free(st->dirty);
    st->alpha = NULL;
    st->dirty = NULL;
}

void texstroke_abandon(TexStroke* st) {
    stroke_free(st);
    st->t = NULL;
}

void texstroke_cancel(TexStroke* st) {
    if (!st->t) return;
    TexLayer* l = st->layer >= 0 && st->layer < st->t->layer_count ? &st->t->layers[st->layer] : NULL;
    for (int c = 0; c < TCH_COUNT; c++) {
        if (!st->target[c] || !st->before[c] || !l) continue;
        // put the copy back in place of the target (the target's blocks go)
        TexEffect* arr = st->mask ? l->mask : l->content;
        int count = st->mask ? l->mask_count : l->content_count;
        for (int e = 0; e < count; e++)
            if (arr[e].paint[c] == st->target[c]) {
                texplane_free(arr[e].paint[c]);
                arr[e].paint[c] = st->before[c];
                st->before[c] = NULL;
            }
    }
    stroke_free(st);
    st->t = NULL;
}

int texstroke_end(TexStroke* st) {
    if (!st->t) return 0;
    int written = 0;
    for (int i = 0; i < st->nblocks; i++) {
        if (!st->dirty[i]) continue;
        written++;
        int per = st->pm->bw * st->pm->bh, tile = i / per, rem = i % per, by = rem / st->pm->bw, bx = rem % st->pm->bw;
        for (int c = 0; c < TCH_COUNT; c++) {
            TexPlane* tg = st->target[c];
            TexPlane* bf = st->before[c];
            if (!tg || !bf) continue;
            int bi = texplane_block_index(tg, tile, bx, by);
            TexBlock* nb = tg->blocks[bi];
            TexBlock* ob = bf->blocks[bi];
            if (!nb || nb == ob) continue;
            // unchanged: share the old block again (nothing spent on an untouched candidate)
            size_t bytes = texfmt_block_words(tg->fmt) * 4;
            bool same;
            if (ob) same = memcmp(nb->data, ob->data, bytes) == 0;
            else {
                same = true;
                float v[4];
                for (int k = 0; k < TEX_BLOCK_TEXELS && same; k += 97) {
                    texblock_fetch(nb, tg->fmt, k, v);
                    same = fabsf(v[3] - tg->def[3]) < 1e-6f && fabsf(v[0] - tg->def[0]) < 1e-6f;
                }
                if (same) { // sparse probe passed: check all
                    TexBlock* probe = malloc(sizeof(TexBlock) + bytes);
                    if (probe) {
                        texblock_fill(probe, tg->fmt, tg->def);
                        same = memcmp(probe->data, nb->data, bytes) == 0;
                        free(probe);
                    } else {
                        same = false;
                    }
                }
            }
            if (same) {
                texplane_block_drop(tg, tile, bx, by); // the stroke's copy goes
                if (ob) {
                    ob->refs++;
                    tg->blocks[bi] = ob;
                }
            }
        }
    }
    TexLayer* l = &st->t->layers[st->layer];
    texlayer_touch(l);
    texset_touch(st->t);
    stroke_free(st);
    st->t = NULL;
    return written;
}

// --- Dabs ---------------------------------------------------------------------------------------------------------

typedef struct DabCtx {
    TexStroke* st;
    float cx, cy, r;
    float ca, sa;          // the alpha's rotation
    float flow;
    const int* blocks;
    int count;
    float mirror[8][3];    // the symmetry's sign flips (variant 0: none)
    int variants;
    float move_x, move_y;  // smudge: the mouse moved since the last dab (pixels)
} DabCtx;

static float alpha_sample(const TexImage* a, float u, float v) {
    if (u < 0 || v < 0 || u >= 1 || v >= 1) return 0.0f;
    float fx = u * a->width - 0.5f, fy = v * a->height - 0.5f;
    int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
    float tx = fx - x0, ty = fy - y0, acc = 0;
    for (int j = 0; j < 2; j++)
        for (int i = 0; i < 2; i++) {
            int x = x0 + i < 0 ? 0 : x0 + i >= a->width ? a->width - 1 : x0 + i;
            int y = y0 + j < 0 ? 0 : y0 + j >= a->height ? a->height - 1 : y0 + j;
            acc += a->data[((size_t)y * a->width + x) * a->channels] * (i ? tx : 1 - tx) * (j ? ty : 1 - ty);
        }
    return acc;
}

void texstroke_set_uv_view(TexStroke* st, float x0, float y0, float pixels_per_uv) {
    st->uv2d = true;
    st->uv2d_x = x0;
    st->uv2d_y = y0;
    st->uv2d_scale = pixels_per_uv > 1e-6f ? pixels_per_uv : 1.0f;
}

void texstroke_uv_screen(const TexStroke* st, int tile, int x, int y, float* sx, float* sy) {
    int num = st->t && st->t->tiles && tile < st->t->tile_count ? st->t->tiles[tile] : 1001;
    int col = (num - 1001) % 10, row = (num - 1001) / 10;
    float u = col + (x + 0.5f) / st->t->width, v = row + (y + 0.5f) / st->t->height;
    *sx = st->uv2d_x + u * st->uv2d_scale;
    *sy = st->uv2d_y - v * st->uv2d_scale;
}

// The brush's shape at an offset from the dab's center (pixels): falloff or alpha, 0 outside.
static float shape_weight(const DabCtx* c, float dx, float dy) {
    const TexStroke* st = c->st;
    float d2 = dx * dx + dy * dy;
    if (d2 >= c->r * c->r) return 0.0f;
    float d = sqrtf(d2) / c->r;
    float f = tk_falloff(d, st->brush.hardness);
    if (st->brush.alpha_img && st->brush.alpha_img->data) {
        float lx = (dx * c->ca + dy * c->sa) / c->r, ly = (-dx * c->sa + dy * c->ca) / c->r;
        f = alpha_sample(st->brush.alpha_img, lx * 0.5f + 0.5f, 0.5f - ly * 0.5f);
    }
    return f;
}

// The brush's weight at a surface point (object space p, face normal n) for the dab: 0 outside, behind, hidden.
static float point_weight(const DabCtx* c, vec3 p, vec3 n, uint32_t tri, float* osx, float* osy) {
    const TexStroke* st = c->st;
    float sx, sy, sz;
    if (!texdepth_project(st->view.mvp, st->view.width, st->view.height, p, &sx, &sy, &sz)) return 0.0f;
    if (osx) *osx = sx;
    if (osy) *osy = sy;
    float dx = sx - c->cx, dy = sy - c->cy, d2 = dx * dx + dy * dy;
    if (d2 >= c->r * c->r) return 0.0f;
    vec3 vd = st->view.ortho ? st->view.eye : v3_sub(st->view.eye, p);
    float facing = v3_dot(n, vd);
    if (!st->brush.backface && facing <= 0.0f) return 0.0f;
    if (st->depth) { // visible: one of the 2x2 pixels around it holds its own triangle or passes the depth test
        const TexDepth* dp = st->depth;
        int x0 = (int)floorf(sx - 0.5f), y0 = (int)floorf(sy - 0.5f);
        bool vis = false;
        for (int k = 0; k < 4 && !vis; k++) {
            int px = x0 + (k & 1), py = y0 + (k >> 1);
            if (px < 0 || py < 0 || px >= dp->width || py >= dp->height) continue;
            size_t at = (size_t)py * dp->width + px;
            float zb = dp->z[at];
            float bias = fmaxf(1e-6f, (1.0f - zb) * 0.004f);
            vis = (tri != TEXPOS_NONE && dp->tri[at] == tri) || sz <= zb + bias;
        }
        if (!vis) return 0.0f;
    }
    float d = sqrtf(d2) / c->r;
    float f = tk_falloff(d, st->brush.hardness);
    if (st->brush.alpha_img && st->brush.alpha_img->data) {
        float lx = (dx * c->ca + dy * c->sa) / c->r, ly = (-dx * c->sa + dy * c->ca) / c->r;
        f = alpha_sample(st->brush.alpha_img, lx * 0.5f + 0.5f, 0.5f - ly * 0.5f);
        if (d >= 1.0f) f = 0.0f;
    }
    if (st->brush.angle_fade > 0.0f) {
        float l = v3_len(vd);
        float cosv = l > 1e-9f ? fabsf(facing) / l : 1.0f;
        f *= 1.0f - st->brush.angle_fade * (1.0f - cosv);
    }
    return f;
}

static void decode_before(const TexStroke* st, int c, int bi, int i, float v[4]) {
    const TexPlane* bf = st->before[c];
    const TexBlock* b = bf->blocks[bi];
    if (b) texblock_fetch(b, bf->fmt, i, v);
    else memcpy(v, bf->def, sizeof(float) * 4);
}

static bool stencil_color(const TexStroke* st, float sx, float sy, float rgb[3], float* a) {
    const TlImage* im = image_cache_get(st->brush.stencil);
    if (!im || !im->texels || im->width < 1) return false;
    const TexBrush* b = &st->brush;
    float dx = sx - b->stencil_x, dy = sy - b->stencil_y;
    float c = cosf(-b->stencil_angle), s = sinf(-b->stencil_angle);
    float lx = dx * c - dy * s, ly = dx * s + dy * c;
    float sc = b->stencil_scale > 1 ? b->stencil_scale : 1;
    float u = lx / sc + 0.5f, v = 0.5f - ly / (sc * (float)im->height / im->width);
    if (b->stencil_tile) {
        u -= floorf(u);
        v -= floorf(v);
    } else if (u < 0 || v < 0 || u >= 1 || v >= 1) {
        return false;
    }
    int x = (int)(u * im->width), y = (int)(v * im->height);
    if (x >= im->width) x = im->width - 1;
    if (y >= im->height) y = im->height - 1;
    const uint32_t* tx = image_texels(im, IMAGE_TEXELS_RAW);
    uint32_t p = tx[(size_t)y * im->width + x];
    rgb[0] = (p & 255) / 255.0f;
    rgb[1] = ((p >> 8) & 255) / 255.0f;
    rgb[2] = ((p >> 16) & 255) / 255.0f;
    *a = ((p >> 24) & 255) / 255.0f;
    return true;
}

// The value a channel's source gives at a texel (the brush's value, its fill's plane, the stencil, the clone source).
static bool source_value(const DabCtx* c, int ch, int tile, int x, int y, float sx, float sy, float out[3], float* srca) {
    const TexStroke* st = c->st;
    *srca = 1.0f;
    const TexChannelDef* d = texchannel_def(ch);
    if (st->tool == TT_PROJECTION) {
        float rgb[3], a;
        if (!stencil_color(st, sx, sy, rgb, &a)) return false;
        if (d->kind == TCK_GRAY) rgb[0] = rgb[1] = rgb[2] = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
        memcpy(out, rgb, sizeof rgb);
        *srca = a;
        return true;
    }
    if (st->tool == TT_CLONE) {
        const TexPlane* src = st->clone_src[ch];
        uint32_t tri;
        float b1, b2;
        if (!src || !st->depth || !texdepth_pick(st->depth, st->mesh, sx + st->brush.clone_dx, sy + st->brush.clone_dy, &tri, &b1, &b2))
            return false;
        const float* ua = st->mesh->uv[st->mesh->rindices[3 * tri]];
        const float* ub = st->mesh->uv[st->mesh->rindices[3 * tri + 1]];
        const float* uc = st->mesh->uv[st->mesh->rindices[3 * tri + 2]];
        float b0 = 1 - b1 - b2, u = ua[0] * b0 + ub[0] * b1 + uc[0] * b2, v = ua[1] * b0 + ub[1] * b1 + uc[1] * b2;
        int tx = (int)((u - floorf(u)) * st->t->width), ty = (int)((v - floorf(v)) * st->t->height);
        float val[4];
        texplane_fetch(src, tile, tx, ty, val);
        memcpy(out, val, sizeof(float) * 3);
        return true;
    }
    if (st->fill_src[ch]) {
        float val[4];
        texplane_fetch(st->fill_src[ch], tile, x, y, val);
        memcpy(out, val, sizeof(float) * 3);
        return true;
    }
    if (st->brush.use_fill && st->brush.fill.src[ch].kind == TSRC_UNIFORM) {
        memcpy(out, st->brush.fill.src[ch].value, sizeof(float) * 3);
        return true;
    }
    memcpy(out, st->brush.ch[ch].value, sizeof(float) * 3);
    if (d->kind == TCK_GRAY) out[1] = out[2] = out[0];
    return true;
}

// The surface point of a texel's neighbor projected (smudge's texel-per-pixel jacobian).
static bool texel_screen(const TexStroke* st, int tile, int x, int y, float* sx, float* sy) {
    vec3 p;
    float sz;
    if (st->uv2d) {
        texstroke_uv_screen(st, tile, x, y, sx, sy);
        return true;
    }
    if (!texposmap_point(st->pm, tile, x, y, &p, NULL)) return false;
    return texdepth_project(st->view.mvp, st->view.width, st->view.height, p, sx, sy, &sz);
}

static void dab_block(void* arg, int k) {
    DabCtx* c = arg;
    TexStroke* st = c->st;
    int bi = c->blocks[k];
    const TexPosBlock* pb = st->pm->blocks[bi];
    if (!pb) return;
    int per = st->pm->bw * st->pm->bh, tile = bi / per, rem = bi % per, by = rem / st->pm->bw, bx = rem % st->pm->bw;
    float* alpha = st->alpha[bi];
    bool wrote = false;
    for (int i = 0; i < TEX_BLOCK_TEXELS; i++) {
        uint32_t tri;
        float b1, b2;
        if (!texpos_texel(pb, i, &tri, &b1, &b2)) continue;
        float w = 0.0f, sx = 0, sy = 0;
        if (st->uv2d) {
            texstroke_uv_screen(st, tile, bx * TEX_BLOCK + i % TEX_BLOCK, by * TEX_BLOCK + i / TEX_BLOCK, &sx, &sy);
            w = shape_weight(c, sx - c->cx, sy - c->cy);
        }
        vec3 p = st->uv2d ? v3(0, 0, 0) : texgeom_tri_point(st->mesh, tri, b1, b2);
        vec3 n = st->uv2d ? v3(0, 0, 1) : texgeom_tri_face_normal(st->mesh, tri);
        for (int v = 0; !st->uv2d && v < c->variants; v++) {
            vec3 mp = v3(p.x * c->mirror[v][0], p.y * c->mirror[v][1], p.z * c->mirror[v][2]);
            vec3 mn = v3(n.x * c->mirror[v][0], n.y * c->mirror[v][1], n.z * c->mirror[v][2]);
            float msx, msy;
            float wv = point_weight(c, mp, mn, v == 0 ? tri : TEXPOS_NONE, &msx, &msy);
            if (wv > w) {
                w = wv;
                sx = msx;
                sy = msy;
            }
        }
        w *= c->flow;
        if (w <= 0.0f) continue;
        float a0 = alpha[i];
        float a1 = tk_stroke_alpha(a0, w, st->brush.opacity);
        if (a1 <= a0) continue;
        alpha[i] = a1;
        int x = bx * TEX_BLOCK + i % TEX_BLOCK, y = by * TEX_BLOCK + i / TEX_BLOCK;
        // smudge: the texel the paint comes from (the mouse's motion turned into texels)
        int srcx = x, srcy = y;
        if (st->tool == TT_SMUDGE && (c->move_x != 0.0f || c->move_y != 0.0f)) {
            float x0s, y0s, x1s, y1s, x2s, y2s;
            if (texel_screen(st, tile, x, y, &x0s, &y0s) && texel_screen(st, tile, x + 1, y, &x1s, &y1s) &&
                texel_screen(st, tile, x, y + 1, &x2s, &y2s)) {
                float j00 = x1s - x0s, j10 = y1s - y0s, j01 = x2s - x0s, j11 = y2s - y0s;
                float det = j00 * j11 - j01 * j10;
                if (fabsf(det) > 1e-9f) {
                    float mx = c->move_x * st->brush.smudge, my = c->move_y * st->brush.smudge;
                    float tx = (j11 * mx - j01 * my) / det, ty = (-j10 * mx + j00 * my) / det;
                    srcx = (int)floorf(x - tx + 0.5f);
                    srcy = (int)floorf(y - ty + 0.5f);
                }
            }
        }
        for (int ch = 0; ch < TCH_COUNT; ch++) {
            TexPlane* tg = st->target[ch];
            if (!tg || !st->before[ch]) continue;
            TexBlock* ob = tg->blocks[bi];
            if (!ob) continue;
            float bv[4];
            decode_before(st, ch, bi, i, bv);
            float out[4] = { bv[0], bv[1], bv[2], bv[3] };
            float s = a1;
            if (st->mask) {
                float target = st->tool == TT_ERASER ? 0.0f : st->brush.mask_value;
                if (st->tool == TT_SMUDGE) {
                    float src[4];
                    texplane_fetch(st->before[ch], tile, srcx, srcy, src);
                    target = src[0];
                }
                if (st->tool == TT_PROJECTION) {
                    float rgb[3], sa;
                    if (!stencil_color(st, sx, sy, rgb, &sa)) continue;
                    target = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
                    s *= sa;
                }
                out[0] = out[1] = out[2] = bv[0] + (target - bv[0]) * s;
            } else if (st->tool == TT_ERASER) {
                out[3] = bv[3] * (1.0f - s);
            } else if (st->tool == TT_SMUDGE) {
                float src[4];
                texplane_fetch(st->before[ch], tile, srcx, srcy, src);
                for (int q = 0; q < 4; q++) out[q] = bv[q] + (src[q] - bv[q]) * s;
            } else {
                float cv[3], sa;
                if (!source_value(c, ch, tile, x, y, sx, sy, cv, &sa)) continue;
                s *= sa;
                float a0v = bv[3], ao = s + a0v * (1.0f - s);
                for (int q = 0; q < 3; q++) out[q] = ao > 1e-8f ? (cv[q] * s + bv[q] * a0v * (1.0f - s)) / ao : cv[q];
                out[3] = ao;
                if (texchannel_def(ch)->kind == TCK_NORMAL) {
                    vec3 nn = tk_normal_encode(tk_normal_decode(v3(out[0], out[1], out[2])));
                    out[0] = nn.x;
                    out[1] = nn.y;
                    out[2] = nn.z;
                }
            }
            texblock_store(ob, tg->fmt, i, out);
            wrote = true;
        }
    }
    if (wrote) st->dirty[bi] = 1;
}

// The blocks whose surface may be under the dab (their bounds, mirrored, projected onto the circle's box).
int texstroke_candidates(const TexStroke* st, float x, float y, float radius, int* out, int cap) {
    const TexPosMap* pm = st->pm;
    int n = 0;
    int sym = st->brush.symmetry & 7;
    for (int bi = 0; bi < pm->bw * pm->bh * pm->tiles && n < cap; bi++) {
        const TexPosBlock* b = pm->blocks[bi];
        if (!b) continue;
        if (st->uv2d) { // the block's square in the 2D view
            int per = pm->bw * pm->bh, tile = bi / per, rem = bi % per, by = rem / pm->bw, bx = rem % pm->bw;
            float ax, ay, bxs, bys;
            texstroke_uv_screen(st, tile, bx * TEX_BLOCK, by * TEX_BLOCK, &ax, &ay);
            texstroke_uv_screen(st, tile, bx * TEX_BLOCK + TEX_BLOCK - 1, by * TEX_BLOCK + TEX_BLOCK - 1, &bxs, &bys);
            float pad = st->uv2d_scale / (float)st->t->width;
            if (!(fmaxf(ax, bxs) + pad < x - radius || fminf(ax, bxs) - pad > x + radius || fmaxf(ay, bys) + pad < y - radius ||
                  fminf(ay, bys) - pad > y + radius))
                out[n++] = bi;
            continue;
        }
        bool hit = false;
        for (int v = 0; v < 8 && !hit; v++) {
            if ((v & ~sym) != 0) continue;
            float sxv[3] = { (v & 1) ? -1.0f : 1.0f, (v & 2) ? -1.0f : 1.0f, (v & 4) ? -1.0f : 1.0f };
            float mnx = FLT_MAX, mny = FLT_MAX, mxx = -FLT_MAX, mxy = -FLT_MAX;
            bool behind = false;
            for (int k = 0; k < 8; k++) {
                vec3 p = v3((k & 1) ? b->bmax[0] : b->bmin[0], (k & 2) ? b->bmax[1] : b->bmin[1], (k & 4) ? b->bmax[2] : b->bmin[2]);
                p = v3(p.x * sxv[0], p.y * sxv[1], p.z * sxv[2]);
                float sx, sy, sz;
                if (!texdepth_project(st->view.mvp, st->view.width, st->view.height, p, &sx, &sy, &sz)) {
                    behind = true;
                    break;
                }
                mnx = fminf(mnx, sx);
                mny = fminf(mny, sy);
                mxx = fmaxf(mxx, sx);
                mxy = fmaxf(mxy, sy);
            }
            if (behind) hit = true; // crosses the eye's plane: test its texels
            else hit = !(mxx < x - radius || mnx > x + radius || mxy < y - radius || mny > y + radius);
        }
        if (hit) out[n++] = bi;
    }
    return n;
}

void texstroke_dab(TexStroke* st, float x, float y, float pressure) {
    if (!st->t) return;
    double t0 = tl_time_seconds();
    TexBrush* b = &st->brush;
    if (pressure < 0.0f) pressure = 1.0f;
    float r = b->size * (b->pressure_size ? fmaxf(pressure, 0.05f) : 1.0f);
    if (b->size_jitter > 0) r *= 1.0f + (frand(&st->rng) * 2 - 1) * b->size_jitter;
    if (b->pos_jitter > 0) {
        x += (frand(&st->rng) * 2 - 1) * b->pos_jitter * r;
        y += (frand(&st->rng) * 2 - 1) * b->pos_jitter * r;
    }
    if (r < 0.5f) r = 0.5f;
    float flow = b->flow * (b->pressure_flow ? pressure : 1.0f);
    if (b->flow_jitter > 0) flow *= 1.0f - frand(&st->rng) * b->flow_jitter;
    float angle = b->angle;
    if (b->follow_path && st->has_last && (x != st->last_x || y != st->last_y)) angle += atan2f(y - st->last_y, x - st->last_x);
    if (b->angle_jitter > 0) angle += (frand(&st->rng) * 2 - 1) * b->angle_jitter * 3.14159265f;
    int cap = st->nblocks;
    int* blocks = malloc(sizeof(int) * (size_t)(cap ? cap : 1));
    if (!blocks) return;
    int n = texstroke_candidates(st, x, y, r, blocks, cap);
    // writable blocks (copy on write) and the stroke's opacity, before the threads
    int k2 = 0;
    for (int k = 0; k < n; k++) {
        int bi = blocks[k];
        int per = st->pm->bw * st->pm->bh, tile = bi / per, rem = bi % per, by = rem / st->pm->bw, bx = rem % st->pm->bw;
        bool ok = true;
        if (!st->alpha[bi]) ok = (st->alpha[bi] = calloc(TEX_BLOCK_TEXELS, sizeof(float))) != NULL;
        for (int c = 0; ok && c < TCH_COUNT; c++)
            if (st->target[c]) ok = texplane_block_write(st->target[c], tile, bx, by) != NULL;
        if (ok) blocks[k2++] = bi;
    }
    DabCtx c;
    memset(&c, 0, sizeof c);
    c.st = st;
    c.cx = x;
    c.cy = y;
    c.r = r;
    c.ca = cosf(angle);
    c.sa = sinf(angle);
    c.flow = flow;
    c.blocks = blocks;
    c.count = k2;
    int sym = b->symmetry & 7;
    for (int v = 0; v < 8; v++) {
        if ((v & ~sym) != 0) continue;
        c.mirror[c.variants][0] = (v & 1) ? -1.0f : 1.0f;
        c.mirror[c.variants][1] = (v & 2) ? -1.0f : 1.0f;
        c.mirror[c.variants][2] = (v & 4) ? -1.0f : 1.0f;
        c.variants++;
    }
    if (st->has_last) {
        c.move_x = x - st->last_x;
        c.move_y = y - st->last_y;
    }
    tl_parallel_for(k2, dab_block, &c);
    free(blocks);
    st->last_x = x;
    st->last_y = y;
    st->has_last = true;
    st->dabs++;
    st->dab_ms = (tl_time_seconds() - t0) * 1000.0;
}

void texstroke_to(TexStroke* st, float x, float y, float pressure) {
    if (!st->t) return;
    if (!st->has_last) {
        texstroke_dab(st, x, y, pressure);
        st->dist = 0;
        return;
    }
    float step = fmaxf(1.0f, st->brush.size * 2.0f * fmaxf(st->brush.spacing, 0.01f));
    float dx = x - st->last_x, dy = y - st->last_y, len = sqrtf(dx * dx + dy * dy);
    if (len < 1e-4f) return;
    float px = st->last_x, py = st->last_y, t = step - st->dist;
    while (t <= len) {
        texstroke_dab(st, px + dx * t / len, py + dy * t / len, pressure);
        t += step;
    }
    st->dist = len - (t - step);
    // the next dab measures from the path's end
    st->last_x = x;
    st->last_y = y;
}

// --- Polygon fill, picking ----------------------------------------------------------------------------------------

typedef struct FillSel {
    TexStroke* st;
    const uint8_t* tri_on; // per render triangle
    const int* blocks;
    int count;
} FillSel;

static void polyfill_block(void* arg, int k) {
    FillSel* f = arg;
    TexStroke* st = f->st;
    int bi = f->blocks[k];
    const TexPosBlock* pb = st->pm->blocks[bi];
    if (!pb) return;
    int per = st->pm->bw * st->pm->bh, tile = bi / per, rem = bi % per, by = rem / st->pm->bw, bx = rem % st->pm->bw;
    bool wrote = false;
    for (int i = 0; i < TEX_BLOCK_TEXELS; i++) {
        uint32_t tri;
        float b1, b2;
        if (!texpos_texel(pb, i, &tri, &b1, &b2) || !f->tri_on[tri]) continue;
        float s = st->brush.opacity;
        int x = bx * TEX_BLOCK + i % TEX_BLOCK, y = by * TEX_BLOCK + i / TEX_BLOCK;
        for (int ch = 0; ch < TCH_COUNT; ch++) {
            TexPlane* tg = st->target[ch];
            if (!tg) continue;
            TexBlock* ob = tg->blocks[bi];
            if (!ob) continue;
            float bv[4];
            decode_before(st, ch, bi, i, bv);
            float out[4] = { bv[0], bv[1], bv[2], bv[3] };
            if (st->mask) {
                out[0] = out[1] = out[2] = bv[0] + (st->brush.mask_value - bv[0]) * s;
            } else {
                DabCtx dc;
                memset(&dc, 0, sizeof dc);
                dc.st = st;
                float cv[3], sa;
                if (!source_value(&dc, ch, tile, x, y, 0, 0, cv, &sa)) continue;
                float ao = s + bv[3] * (1.0f - s);
                for (int q = 0; q < 3; q++) out[q] = ao > 1e-8f ? (cv[q] * s + bv[q] * bv[3] * (1.0f - s)) / ao : cv[q];
                out[3] = ao;
            }
            texblock_store(ob, tg->fmt, i, out);
            wrote = true;
        }
    }
    if (wrote) st->dirty[bi] = 1;
}

static int uf_find(int* p, int a) {
    while (p[a] != a) {
        p[a] = p[p[a]];
        a = p[a];
    }
    return a;
}

typedef struct KeyEnt { uint64_t key; int tri; } KeyEnt;

// Groups of render triangles: by shared mesh vertex (mesh parts) or by shared vertex and UV (UV chunks).
static int* tri_groups(const Mesh* m, bool by_uv) {
    uint32_t nt = m->rindex_count / 3;
    int* parent = malloc(sizeof(int) * (nt ? nt : 1));
    if (!parent) return NULL;
    for (uint32_t i = 0; i < nt; i++) parent[i] = (int)i;
    size_t cap = 1;
    while (cap < (size_t)nt * 6) cap <<= 1;
    KeyEnt* tab = malloc(sizeof *tab * cap);
    if (!tab) {
        free(parent);
        return NULL;
    }
    for (size_t i = 0; i < cap; i++) tab[i].tri = -1;
    for (uint32_t t = 0; t < nt; t++)
        for (int k = 0; k < 3; k++) {
            uint32_t rv = m->rindices[3 * t + k];
            uint64_t key = (uint64_t)m->loops[rv] + 1;
            if (by_uv) {
                int32_t qu = (int32_t)floorf(m->uv[rv][0] * 65536.0f), qv = (int32_t)floorf(m->uv[rv][1] * 65536.0f);
                key = key * 1000003ull ^ ((uint64_t)(uint32_t)qu << 32 | (uint32_t)qv);
            }
            size_t h = (size_t)(key * 11400714819323198485ull) & (cap - 1);
            while (tab[h].tri >= 0 && tab[h].key != key) h = (h + 1) & (cap - 1);
            if (tab[h].tri < 0) {
                tab[h].key = key;
                tab[h].tri = (int)t;
            } else {
                int a = uf_find(parent, (int)t), b = uf_find(parent, tab[h].tri);
                if (a != b) parent[a] = b;
            }
        }
    free(tab);
    for (uint32_t i = 0; i < nt; i++) parent[i] = uf_find(parent, (int)i);
    return parent;
}

int* texpaint_tri_groups(const Mesh* m, bool by_uv) { return m ? tri_groups(m, by_uv) : NULL; }

// The started stroke's target filled on the triangles in `on` (the stroke ends; `on` stays the caller's)
static bool fill_on(TexStroke* st, const uint8_t* on) {
    int* blocks = malloc(sizeof(int) * (size_t)(st->nblocks ? st->nblocks : 1));
    if (!blocks) {
        texstroke_cancel(st);
        return false;
    }
    int n = 0;
    for (int bi = 0; bi < st->nblocks; bi++) {
        const TexPosBlock* pb = st->pm->blocks[bi];
        if (!pb) continue;
        bool any = false;
        for (int i = 0; i < TEX_BLOCK_TEXELS && !any; i++) any = pb->tri[i] != TEXPOS_NONE && on[pb->tri[i]];
        if (!any) continue;
        int per = st->pm->bw * st->pm->bh, tile = bi / per, rem = bi % per;
        bool ok = true;
        for (int c = 0; ok && c < TCH_COUNT; c++)
            if (st->target[c]) ok = texplane_block_write(st->target[c], tile, rem % st->pm->bw, rem / st->pm->bw) != NULL;
        if (ok) blocks[n++] = bi;
    }
    FillSel f = { st, on, blocks, n };
    tl_parallel_for(n, polyfill_block, &f);
    free(blocks);
    texstroke_end(st);
    return true;
}

bool texpaint_fill_tris(Scene* s, TexProject* p, TexSet* t, const TexBrush* brush, const uint8_t* on) {
    TexStroke st;
    TexBrush b = *brush;
    b.occlusion = false;
    TexView view;
    memset(&view, 0, sizeof view);
    view.mvp = mat4_identity();
    view.width = view.height = 1;
    if (!on || !texstroke_begin(&st, s, p, t, TT_PAINT, &b, &view, NULL)) return false;
    return fill_on(&st, on);
}

bool texpaint_polyfill(Scene* s, TexProject* p, TexSet* t, const TexBrush* brush, const TexView* view, TexDepth* depth,
                       float x, float y) {
    TexStroke st;
    TexBrush b = *brush;
    b.occlusion = false;
    if (!texstroke_begin(&st, s, p, t, TT_PAINT, &b, view, NULL)) return false;
    uint32_t tri;
    float b1, b2;
    if (!texdepth_pick(depth, st.mesh, x, y, &tri, &b1, &b2)) {
        texstroke_cancel(&st);
        return false;
    }
    uint32_t nt = st.mesh->rindex_count / 3;
    uint8_t* on = calloc(nt ? nt : 1, 1);
    if (!on) {
        texstroke_cancel(&st);
        return false;
    }
    int mode = brush->fill_mode;
    if (mode == TFM_TRIANGLE) on[tri] = 1;
    else if (mode == TFM_POLYGON) {
        for (uint32_t i = 0; i < nt; i++) on[i] = st.mesh->tri_face[i] == st.mesh->tri_face[tri];
    } else if (mode == TFM_OBJECT) {
        memset(on, 1, nt);
    } else {
        int* g = tri_groups(st.mesh, mode == TFM_UV_CHUNK);
        if (g) {
            for (uint32_t i = 0; i < nt; i++) on[i] = g[i] == g[tri];
            free(g);
        }
    }
    bool ok = fill_on(&st, on);
    free(on);
    return ok;
}

bool texpaint_texel_at(Scene* s, TexProject* p, TexSet* t, const TexDepth* depth, float x, float y, int* tile, int* tx,
                       int* ty) {
    const Mesh* m = texcomp_mesh(s, p, NULL);
    uint32_t tri;
    float b1, b2;
    if (!m || !texdepth_pick(depth, m, x, y, &tri, &b1, &b2)) return false;
    uint32_t f = m->tri_face[tri];
    int fs = m->face_mat && f < m->face_count ? m->face_mat[f] : 0;
    if (fs != t->slot) return false;
    const float* ua = m->uv[m->rindices[3 * tri]];
    const float* ub = m->uv[m->rindices[3 * tri + 1]];
    const float* uc = m->uv[m->rindices[3 * tri + 2]];
    float b0 = 1 - b1 - b2, u = ua[0] * b0 + ub[0] * b1 + uc[0] * b2, v = ua[1] * b0 + ub[1] * b1 + uc[1] * b2;
    int tu = (int)floorf(u), tv = (int)floorf(v);
    int ti = t->udim ? texset_tile_index(t, 1001 + tu + 10 * tv) : 0;
    if (ti < 0) return false;
    *tile = ti;
    *tx = (int)((u - floorf(u)) * t->width);
    *ty = (int)((v - floorf(v)) * t->height);
    if (*tx >= t->width) *tx = t->width - 1;
    if (*ty >= t->height) *ty = t->height - 1;
    return true;
}

bool texpaint_pick(Scene* s, TexProject* p, TexSet* t, const TexDepth* depth, float x, float y, TexBrushChannel ch[TCH_COUNT]) {
    int tile, tx, ty;
    if (!texpaint_texel_at(s, p, t, depth, x, y, &tile, &tx, &ty)) return false;
    for (int c = 0; c < TCH_COUNT; c++) {
        if (!t->ch[c].on) continue;
        TexProgram pr;
        texprogram_init(&pr);
        if (texcomp_program(s, p, t, c, &pr)) {
            float v[4];
            texcomp_run_texel(&pr, tile, tx, ty, v);
            ch[c].value[0] = v[0];
            ch[c].value[1] = v[1];
            ch[c].value[2] = v[2];
        }
        texprogram_free(&pr);
    }
    return true;
}

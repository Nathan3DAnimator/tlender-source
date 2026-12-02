// Keying, masks and utilities of the compositor (Blender 5.1): Keying, Chroma Key, Ellipse / Box Mask, Depth Combine,
// Switch, Split, Normalize, Tonemap, and the File Output node's writing.
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comp_internal.h"
#include "i18n.h"

bool comp_feather(CompCtx* x, CompVal* v, int distance, int falloff); // comp_filter.c
bool comp_morph_step(CompCtx* x, CompVal* v, int distance);

static float lerpf_(float a, float b, float t) { return a + (b - a) * t; }
static float sat_(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

static void rgb_to_ycc709(const float* c, float* o) { // BLI rgb_to_ycc(BT709) / 255
    float r = 255.0f * c[0], g = 255.0f * c[1], b = 255.0f * c[2];
    o[0] = ((0.183f * r) + (0.614f * g) + (0.062f * b) + 16.0f) / 255.0f;
    o[1] = ((-0.101f * r) - (0.338f * g) + (0.439f * b) + 128.0f) / 255.0f;
    o[2] = ((0.439f * r) - (0.399f * g) - (0.040f * b) + 128.0f) / 255.0f;
}
static void ycc709_to_rgb(const float* c, float* o) { // inputs 0..1
    float y = 255.0f * c[0], cb = 255.0f * c[1], cr = 255.0f * c[2];
    o[0] = (1.164f * (y - 16.0f) + 1.793f * (cr - 128.0f)) / 255.0f;
    o[1] = (1.164f * (y - 16.0f) - 0.534f * (cr - 128.0f) - 0.213f * (cb - 128.0f)) / 255.0f;
    o[2] = (1.164f * (y - 16.0f) + 2.115f * (cb - 128.0f)) / 255.0f;
}

// --- Chroma Key ----------------------------------------------------------------------------------------------------------

static void chroma_px(const float* c, const float* key, float mn, float mx, float falloff, float* res, float* matte) {
    float cy[3], ky[3];
    rgb_to_ycc709(c, cy);
    rgb_to_ycc709(key, ky);
    float ccx = cy[1] * 2.0f - 1.0f, ccy = cy[2] * 2.0f - 1.0f;
    float kx = ky[1] * 2.0f - 1.0f, kyy = ky[2] * 2.0f - 1.0f;
    float kl = sqrtf(kx * kx + kyy * kyy);
    if (kl > 0.0f) kx /= kl, kyy /= kl;
    // rotate the color so the key lies on the x axis
    float rx = kx * ccx + kyy * ccy, ry = -kyy * ccx + kx * ccy;
    float fg = rx - fabsf(ry) / tanf(mx / 2.0f);
    float alpha = c[3];
    if (fg > 0.0f) {
        alpha = 1.0f - fg / falloff;
        if (fabsf(atan2f(ry, rx)) < mn / 2.0f) alpha = 0.0f;
    }
    *matte = fminf(alpha, c[3]);
    for (int k = 0; k < 4; k++) res[k] = c[k] * *matte;
}

typedef struct KeyJob {
    const CompVal *in, *key, *a, *b;
    CompVal *out, *out2, *out3;
    float p[8];
    int ip[4];
} KeyJob;

static void chroma_rows(void* arg, int y0, int y1) {
    KeyJob* j = arg;
    int w = j->in->w;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            int px = y * w + x;
            float c[4], k[4], mn[4], mx[4], fo[4], res[4], m;
            cv_get(j->in, px, c);
            cv_get(j->key, px, k);
            cv_get(&j->a[0], px, mn);
            cv_get(&j->a[1], px, mx);
            cv_get(&j->a[2], px, fo);
            chroma_px(c, k, mn[0], mx[0], fo[0], res, &m);
            memcpy(cv_data(j->out) + (size_t)px * 4, res, sizeof res);
            cv_data(j->out2)[px] = m;
        }
}

// --- Keying ----------------------------------------------------------------------------------------------------------------

static void sat_indices(const float* v, int* imax, int* i1, int* i2) {
    int m = (v[0] > v[1]) ? ((v[0] > v[2]) ? 0 : 2) : ((v[1] > v[2]) ? 1 : 2);
    int a = (m + 1) % 3, b = (m + 2) % 3;
    *imax = m;
    *i1 = a > b ? a : b; // the larger index
    *i2 = a < b ? a : b;
}

static void keying_matte_rows(void* arg, int y0, int y1) {
    KeyJob* j = arg; // in: blurred input; key; out2: matte
    int w = j->in->w;
    float balance = j->p[0];
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            int px = y * w + x;
            float c[4], k[4];
            cv_get(j->in, px, c);
            float* o = cv_data(j->out2) + px;
            if (fminf(fminf(c[0], c[1]), fminf(c[2], c[3])) > 1.0f) {
                *o = 1.0f;
                continue;
            }
            cv_get(j->key, px, k);
            int im, i1, i2;
            sat_indices(k, &im, &i1, &i2);
            float wa = lerpf_(c[i1], c[i2], balance);
            float in_sat = (c[im] - wa) * fabsf(1.0f - wa);
            float wk = lerpf_(k[i1], k[i2], balance);
            float key_sat = (k[im] - wk) * fabsf(1.0f - wk);
            if (in_sat < 0.0f) *o = 1.0f;
            else if (in_sat >= key_sat) *o = 0.0f;
            else *o = 1.0f - sat_(in_sat / key_sat);
        }
}

static void keying_tweak_rows(void* arg, int y0, int y1) {
    KeyJob* j = arg; // in: the matte; a[0]: garbage, a[1]: core; out2: tweaked; out3: edges
    int w = j->in->w, r = j->ip[0];
    float tol = j->p[1], black = j->p[2], white = j->p[3];
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            int px = y * w + x;
            float m[4], nb[4];
            cv_get(j->in, px, m);
            int count = 0;
            for (int dy = -r; dy <= r; dy++)
                for (int dx = -r; dx <= r; dx++) {
                    cv_load_extended(j->in, x + dx, y + dy, nb);
                    count += fabsf(m[0] - nb[0]) < tol;
                }
            bool edge = (float)count < (float)((r * 2 + 1) * (r * 2 + 1)) * 0.9f;
            float t = m[0];
            if (!edge && white != black) t = sat_((m[0] - black) / (white - black));
            float g[4], co[4];
            cv_get(&j->a[0], px, g);
            cv_get(&j->a[1], px, co);
            t = fminf(t, 1.0f - g[0]);
            t = fmaxf(t, co[0]);
            cv_data(j->out2)[px] = t;
            cv_data(j->out3)[px] = edge ? 1.0f : 0.0f;
        }
}

static void keying_image_rows(void* arg, int y0, int y1) {
    KeyJob* j = arg; // in: image; key; a[0]: the matte; out: image
    int w = j->in->w;
    float factor = j->p[4], balance = j->p[5];
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            int px = y * w + x;
            float c[4], k[4], m[4];
            cv_get(j->in, px, c);
            cv_get(j->key, px, k);
            cv_get(&j->a[0], px, m);
            for (int q = 0; q < 4; q++) c[q] *= m[0];
            int im, i1, i2;
            sat_indices(k, &im, &i1, &i2);
            float wa = lerpf_(c[i1], c[i2], balance);
            c[im] -= fmaxf(0.0f, (c[im] - wa) * factor);
            memcpy(cv_data(j->out) + (size_t)px * 4, c, sizeof c);
        }
}

static void chroma_blur_rows(void* arg, int y0, int y1) { // the blurred input's chroma back into the image
    KeyJob* j = arg; // in: the image; a[0]: the blurred chroma image; out: result
    int w = j->in->w;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            int px = y * w + x;
            float c[4], bc[4], ycc[3], rgb[3];
            cv_get(j->in, px, c);
            cv_get(&j->a[0], px, bc);
            rgb_to_ycc709(c, ycc);
            ycc[1] = bc[1], ycc[2] = bc[2];
            ycc709_to_rgb(ycc, rgb);
            float* o = cv_data(j->out) + (size_t)px * 4;
            o[0] = rgb[0], o[1] = rgb[1], o[2] = rgb[2], o[3] = c[3];
        }
}

bool comp_blur_separable(CompCtx* x, CompVal* v, float rx, float ry, int blur_type);

static bool exec_keying(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    CompVal img;
    if (!cv_realize_rotation_scale(x, &in[0], &img)) return false;
    if (!img.image) {
        out[0] = img;
        return true;
    }
    int w = img.w, h = img.h;
    CompVal key, garbage, core;
    bool ok = cv_realize(x, &in[1], w, h, img.xf, &key) && cv_realize(x, &in[8], w, h, img.xf, &garbage) &&
              cv_realize(x, &in[9], w, h, img.xf, &core);
    KeyJob j;
    memset(&j, 0, sizeof j);
    // pre-blur of the chroma
    CompVal blurred = img;
    bool own_blurred = false;
    int pre = (int)lrintf(in[2].v[0]);
    if (ok && pre > 0) {
        CompVal chroma;
        ok = cv_alloc_like(x, &chroma, CV_COLOR, &img);
        if (ok) {
            const float* s = cv_data(&img);
            float* d = cv_data(&chroma);
            for (size_t p = 0; p < (size_t)w * h; p++) {
                rgb_to_ycc709(s + p * 4, d + p * 4);
                d[p * 4 + 3] = s[p * 4 + 3];
            }
            ok = comp_blur_separable(x, &chroma, (float)pre / 2.0f, (float)pre / 2.0f, CMP_BLUR_BOX);
        }
        if (ok) ok = cv_alloc_like(x, &blurred, CV_COLOR, &img);
        if (ok) {
            own_blurred = true;
            j.in = &img, j.a = &chroma, j.out = &blurred;
            comp_parallel_rows(h, chroma_blur_rows, &j);
        }
        cv_release(&chroma);
    }
    CompVal matte, tweaked;
    if (ok) ok = cv_alloc_like(x, &matte, CV_FLOAT, &img);
    if (ok) {
        memset(&j, 0, sizeof j);
        j.in = &blurred, j.key = &key, j.out2 = &matte;
        j.p[0] = sat_(in[3].v[0]);
        comp_parallel_rows(h, keying_matte_rows, &j);
    }
    if (own_blurred) cv_release(&blurred);
    if (ok) ok = cv_alloc_like(x, &tweaked, CV_FLOAT, &img) && cv_alloc_like(x, &out[2], CV_FLOAT, &img);
    if (ok) {
        CompVal gc[2] = { garbage, core };
        memset(&j, 0, sizeof j);
        j.in = &matte, j.a = gc, j.out2 = &tweaked, j.out3 = &out[2];
        j.ip[0] = (int)fmaxf(0.0f, in[6].v[0]);
        j.p[1] = sat_(in[7].v[0]), j.p[2] = sat_(in[4].v[0]), j.p[3] = sat_(in[5].v[0]);
        comp_parallel_rows(h, keying_tweak_rows, &j);
    }
    cv_release(&matte);
    // post-processing: blur, dilate / erode, feather
    int post_blur = (int)fmaxf(0.0f, in[10].v[0]), dilate = (int)lrintf(in[11].v[0]), feather = (int)lrintf(in[12].v[0]);
    if (ok && post_blur > 0) ok = comp_blur_separable(x, &tweaked, (float)post_blur / 2.0f, (float)post_blur / 2.0f, CMP_BLUR_BOX);
    if (ok && dilate != 0) { // circular morphological distance
        CompVal morphed;
        ok = cv_alloc_like(x, &morphed, CV_FLOAT, &tweaked);
        if (ok) {
            int r = abs(dilate), r2 = r * r;
            const float* s = cv_data(&tweaked);
            float* d = cv_data(&morphed);
            for (int y = 0; y < h; y++)
                for (int xx = 0; xx < w; xx++) {
                    float v = dilate > 0 ? -FLT_MAX : FLT_MAX;
                    for (int dy = -r; dy <= r; dy++)
                        for (int dx = -r; dx <= r; dx++) {
                            int sx = xx + dx, sy = y + dy;
                            if (sx < 0 || sy < 0 || sx >= w || sy >= h || dx * dx + dy * dy > r2) continue;
                            v = dilate > 0 ? fmaxf(v, s[(size_t)sy * w + sx]) : fminf(v, s[(size_t)sy * w + sx]);
                        }
                    d[(size_t)y * w + xx] = v;
                }
            cv_release(&tweaked);
            tweaked = morphed;
        }
    }
    if (ok && feather != 0) ok = comp_feather(x, &tweaked, feather, cmp_menu(n, 13));
    if (ok) ok = cv_alloc_like(x, &out[0], CV_COLOR, &img);
    if (ok) {
        memset(&j, 0, sizeof j);
        j.in = &img, j.key = &key, j.a = &tweaked, j.out = &out[0];
        j.p[4] = fmaxf(0.0f, in[14].v[0]), j.p[5] = sat_(in[15].v[0]);
        comp_parallel_rows(h, keying_image_rows, &j);
        out[1] = tweaked;
    } else {
        cv_release(&tweaked);
    }
    cv_release(&key), cv_release(&garbage), cv_release(&core), cv_release(&img);
    return ok;
}

// --- Masks -------------------------------------------------------------------------------------------------------------------

typedef struct MaskJob {
    const CompVal *base, *value;
    CompVal* out;
    int op;
    bool ellipse;
    float lx, ly, rx, ry, c, s;
} MaskJob;

static void mask_rows(void* arg, int y0, int y1) {
    MaskJob* j = arg;
    int w = j->out->w, h = j->out->h;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float u = (float)x / (float)(w - 1 > 0 ? w - 1 : 1), v = (float)y / (float)(h - 1 > 0 ? h - 1 : 1);
            u -= j->lx, v -= j->ly;
            v *= (float)h / (float)w;
            float ru = j->c * u + j->s * v, rv = -j->s * u + j->c * v;
            bool inside = j->ellipse ? sqrtf((ru / j->rx) * (ru / j->rx) + (rv / j->ry) * (rv / j->ry)) < 1.0f
                                     : (fabsf(ru) < j->rx && fabsf(rv) < j->ry);
            float b[4], val[4];
            cv_get(j->base, y * w + x, b);
            cv_get(j->value, y * w + x, val);
            float o;
            switch (j->op) {
            case CMP_MASK_SUBTRACT: o = inside ? sat_(b[0] - val[0]) : b[0]; break;
            case CMP_MASK_MULTIPLY: o = inside ? b[0] * val[0] : 0.0f; break;
            case CMP_MASK_NOT: o = inside ? (b[0] > 0.0f ? 0.0f : val[0]) : b[0]; break;
            default: o = inside ? fmaxf(b[0], val[0]) : b[0]; break;
            }
            cv_data(j->out)[(size_t)y * w + x] = o;
        }
}

static bool exec_mask(CompCtx* x, const Node* n, CompVal* in, CompVal* out, bool ellipse) {
    float sx = fmaxf(0.0f, in[4].v[0]), sy = fmaxf(0.0f, in[4].v[1]);
    if (sx == 0.0f || sy == 0.0f) { // Blender: an empty mask shares the base
        cv_share(&out[0], &in[1]);
        return true;
    }
    int w = x->render_w, h = x->render_h;
    float ident[6];
    xf_identity(ident);
    const float* xf = ident;
    if (in[1].image) w = in[1].w, h = in[1].h, xf = in[1].xf;
    CompVal base, value;
    bool ok = cv_realize(x, &in[1], w, h, xf, &base) && cv_realize(x, &in[2], w, h, xf, &value) &&
              cv_alloc(x, &out[0], CV_FLOAT, w, h, xf);
    if (ok) {
        float ang = in[5].v[0];
        MaskJob j = { &base, &value, &out[0], cmp_menu(n, 0), ellipse, in[3].v[0], in[3].v[1],
                      ellipse ? sx / 2.0f : sx / 2.0f, ellipse ? sy / 2.0f : sy / 2.0f, cosf(ang), sinf(ang) };
        comp_parallel_rows(h, mask_rows, &j);
    }
    cv_release(&base), cv_release(&value);
    return ok;
}

// --- Depth Combine, Switch, Split, Normalize, Tonemap ------------------------------------------------------------------------

typedef struct ZJob {
    CompVal real[4];
    CompVal *out, *outz;
    const float* mask; // anti-aliased: the smoothed comparison mask
    bool use_alpha;
} ZJob;

static void zcombine_rows(void* arg, int y0, int y1) {
    ZJob* j = arg;
    int w = j->out->w;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            int px = y * w + x;
            float a[4], za[4], b[4], zb[4];
            cv_get(&j->real[0], px, a);
            cv_get(&j->real[1], px, za);
            cv_get(&j->real[2], px, b);
            cv_get(&j->real[3], px, zb);
            float fg[4], bg[4];
            float m = j->mask ? j->mask[px] : (za[0] < zb[0] ? 1.0f : 0.0f);
            for (int k = 0; k < 4; k++) fg[k] = lerpf_(b[k], a[k], m), bg[k] = lerpf_(a[k], b[k], m);
            float mix = j->use_alpha ? fg[3] : 1.0f;
            float* o = cv_data(j->out) + (size_t)px * 4;
            for (int k = 0; k < 4; k++) o[k] = lerpf_(bg[k], fg[k], mix);
            if (j->use_alpha) o[3] = fmaxf(b[3], a[3]);
            cv_data(j->outz)[px] = fminf(za[0], zb[0]);
        }
}

static bool exec_zcombine(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    bool use_alpha = cmp_bool(n, 4), aa = cmp_bool(n, 5);
    int dom = -1;
    static const int order[4] = { 0, 2, 1, 3 };
    for (int k = 0; k < 4 && dom < 0; k++)
        if (in[order[k]].image) dom = order[k];
    if (dom < 0) {
        float m = in[1].v[0] < in[3].v[0] ? 1.0f : 0.0f;
        float mix = m * (use_alpha ? in[0].v[3] : 1.0f), c[4];
        for (int k = 0; k < 4; k++) c[k] = lerpf_(in[2].v[k], in[0].v[k], mix);
        if (use_alpha) c[3] = fmaxf(in[2].v[3], in[0].v[3]);
        cv_single(&out[0], CV_COLOR, c[0], c[1], c[2], c[3]);
        cv_single(&out[1], CV_FLOAT, lerpf_(in[3].v[0], in[1].v[0], m), 0, 0, 1);
        return true;
    }
    const CompVal* d = &in[dom];
    ZJob j;
    memset(&j, 0, sizeof j);
    j.use_alpha = use_alpha;
    bool ok = true;
    for (int k = 0; k < 4 && ok; k++) ok = cv_realize(x, &in[k], d->w, d->h, d->xf, &j.real[k]);
    ok = ok && cv_alloc_like(x, &out[0], CV_COLOR, d) && cv_alloc_like(x, &out[1], CV_FLOAT, d);
    float* mask = NULL;
    if (ok && aa) { // Blender anti-aliases the comparison with SMAA: here a 3x3 tent over it
        size_t np = (size_t)d->w * d->h;
        float* raw = malloc(sizeof(float) * np);
        mask = malloc(sizeof(float) * np);
        ok = raw && mask;
        for (size_t p = 0; ok && p < np; p++) {
            float za[4], zb[4];
            cv_get(&j.real[1], (int)p, za);
            cv_get(&j.real[3], (int)p, zb);
            raw[p] = za[0] < zb[0] ? 1.0f : 0.0f;
        }
        for (int y = 0; ok && y < d->h; y++)
            for (int xx = 0; xx < d->w; xx++) {
                float acc = 0, wsum = 0;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        int sx = xx + dx, sy = y + dy;
                        if (sx < 0 || sy < 0 || sx >= d->w || sy >= d->h) continue;
                        float wt = (dx ? 1.0f : 2.0f) * (dy ? 1.0f : 2.0f);
                        acc += raw[(size_t)sy * d->w + sx] * wt, wsum += wt;
                    }
                float r = raw[(size_t)y * d->w + xx];
                float sm = acc / wsum;
                mask[(size_t)y * d->w + xx] = (r > 0.5f) ? fmaxf(sm, 0.5f) : fminf(sm, 0.5f);
            }
        free(raw);
        j.mask = mask;
    }
    if (ok) {
        j.out = &out[0], j.outz = &out[1];
        comp_parallel_rows(d->h, zcombine_rows, &j);
    }
    free(mask);
    for (int k = 0; k < 4; k++) cv_release(&j.real[k]);
    return ok;
}

static bool exec_split(CompCtx* x, CompVal* in, CompVal* out) {
    const CompVal* d = in[2].image ? &in[2] : (in[3].image ? &in[3] : NULL);
    if (!d) {
        cv_share(&out[0], &in[2]);
        return true;
    }
    CompVal a, b;
    bool ok = cv_realize(x, &in[2], d->w, d->h, d->xf, &a) && cv_realize(x, &in[3], d->w, d->h, d->xf, &b) &&
              cv_alloc_like(x, &out[0], CV_COLOR, d);
    if (ok) {
        float rot = in[1].v[0], nx = -sinf(rot), ny = cosf(rot);
        float lx = (float)d->w * in[0].v[0], ly = (float)d->h * in[0].v[1];
        for (int y = 0; y < d->h; y++)
            for (int xx = 0; xx < d->w; xx++) {
                float proj = nx * (lx - (float)xx) + ny * (ly - (float)y);
                cv_get(proj <= 0.0f ? &a : &b, y * d->w + xx, cv_data(&out[0]) + ((size_t)y * d->w + xx) * 4);
            }
    }
    cv_release(&a), cv_release(&b);
    return ok;
}

static bool exec_normalize(CompCtx* x, CompVal* in, CompVal* out) {
    if (!in[0].image) {
        cv_share(&out[0], &in[0]);
        return true;
    }
    const float* s = cv_data(&in[0]);
    size_t np = (size_t)in[0].w * in[0].h;
    float mn = FLT_MAX, mx = -FLT_MAX;
    for (size_t p = 0; p < np; p++)
        if (s[p] >= -10000.0f && s[p] <= 10000.0f) mn = fminf(mn, s[p]), mx = fmaxf(mx, s[p]);
    float scale = mx != mn ? 1.0f / (mx - mn) : 0.0f;
    if (!cv_alloc_like(x, &out[0], CV_FLOAT, &in[0])) return false;
    float* d = cv_data(&out[0]);
    for (size_t p = 0; p < np; p++) d[p] = sat_((s[p] - mn) * scale);
    return true;
}

static bool exec_tonemap(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    if (!in[0].image) {
        cv_share(&out[0], &in[0]);
        return true;
    }
    const CompVal* im = &in[0];
    size_t np = (size_t)im->w * im->h;
    const float* s = cv_data(im);
    const float lr = 0.2126729f, lg = 0.7151522f, lb = 0.0721750f;
    double sum_log = 0.0, sum[4] = { 0, 0, 0, 0 };
    float lmax = -FLT_MAX, lmin = FLT_MAX;
    for (size_t p = 0; p < np; p++) {
        const float* c = s + p * 4;
        float l = c[0] * lr + c[1] * lg + c[2] * lb;
        sum_log += log(fmax(l, 1e-5));
        lmax = fmaxf(lmax, l), lmin = fminf(lmin, l);
        for (int k = 0; k < 4; k++) sum[k] += c[k];
    }
    float avg_log = (float)(sum_log / (double)np);
    if (!cv_alloc_like(x, &out[0], CV_COLOR, im)) return false;
    float* d = cv_data(&out[0]);
    if (cmp_menu(n, 1) == CMP_TONEMAP_SIMPLE) {
        float gm = expf(avg_log);
        float key = fmaxf(0.0f, in[2].v[0]), blend = fmaxf(0.0f, in[3].v[0]), gamma = fmaxf(0.0f, in[4].v[0]);
        float ls = gm != 0.0f ? key / gm : 0.0f, ig = gamma != 0.0f ? 1.0f / gamma : 0.0f;
        for (size_t p = 0; p < np; p++)
            for (int k = 0; k < 3; k++) {
                float sc = s[p * 4 + k] * ls, den = blend + sc;
                float t = den != 0.0f ? sc / den : 0.0f;
                if (ig != 0.0f) t = powf(fmaxf(t, 0.0f), ig);
                d[p * 4 + k] = t;
                d[p * 4 + 3] = s[p * 4 + 3];
            }
        return true;
    }
    float intensity = expf(-in[5].v[0]), contrast = fmaxf(0.0f, in[6].v[0]);
    float la = sat_(in[7].v[0]), ca = sat_(in[8].v[0]);
    if (contrast == 0.0f) {
        float lmx = logf(fmaxf(lmax, 1e-5f)), lmn = logf(fmaxf(lmin, 1e-5f));
        if (lmx == lmn) contrast = 1.0f;
        else contrast = 0.3f + 0.7f * powf((lmx - avg_log) / (lmx - lmn), 1.4f);
    }
    float mean[4], gal[4];
    for (int k = 0; k < 4; k++) mean[k] = (float)(sum[k] / (double)np);
    float ml = mean[0] * lr + mean[1] * lg + mean[2] * lb;
    for (int k = 0; k < 4; k++) gal[k] = lerpf_(ml, mean[k], ca);
    for (size_t p = 0; p < np; p++) {
        const float* c = s + p * 4;
        float l = c[0] * lr + c[1] * lg + c[2] * lb;
        for (int k = 0; k < 3; k++) {
            float local = lerpf_(l, c[k], ca);
            float level = lerpf_(gal[k], local, la);
            float semi = powf(intensity * level, contrast);
            float den = c[k] + semi;
            d[p * 4 + k] = den != 0.0f ? c[k] / den : 0.0f;
        }
        d[p * 4 + 3] = c[3];
    }
    return true;
}

bool comp_exec_matte(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    switch (n->type) {
    case CMP_NODE_KEYING: return exec_keying(x, n, in, out);
    case CMP_NODE_CHROMA_MATTE: {
        CompVal img;
        if (!cv_realize_rotation_scale(x, &in[0], &img)) return false;
        if (!img.image) {
            float res[4], m;
            chroma_px(img.v, in[1].v, in[2].v[0], in[3].v[0], in[4].v[0], res, &m);
            cv_single(&out[0], CV_COLOR, res[0], res[1], res[2], res[3]);
            cv_single(&out[1], CV_FLOAT, m, m, m, 1);
            return true;
        }
        CompVal key, a[3];
        bool ok = cv_realize(x, &in[1], img.w, img.h, img.xf, &key);
        for (int k = 0; k < 3 && ok; k++) ok = cv_realize(x, &in[2 + k], img.w, img.h, img.xf, &a[k]);
        ok = ok && cv_alloc_like(x, &out[0], CV_COLOR, &img) && cv_alloc_like(x, &out[1], CV_FLOAT, &img);
        if (ok) {
            KeyJob j;
            memset(&j, 0, sizeof j);
            j.in = &img, j.key = &key, j.a = a, j.out = &out[0], j.out2 = &out[1];
            comp_parallel_rows(img.h, chroma_rows, &j);
        }
        cv_release(&key), cv_release(&a[0]), cv_release(&a[1]), cv_release(&a[2]), cv_release(&img);
        return ok;
    }
    case CMP_NODE_ELLIPSE_MASK: return exec_mask(x, n, in, out, true);
    case CMP_NODE_BOX_MASK: return exec_mask(x, n, in, out, false);
    case CMP_NODE_Z_COMBINE: return exec_zcombine(x, n, in, out);
    case CMP_NODE_SWITCH: cv_share(&out[0], cmp_bool(n, 0) ? &in[2] : &in[1]); return true;
    case CMP_NODE_SPLIT: return exec_split(x, in, out);
    case CMP_NODE_NORMALIZE: return exec_normalize(x, in, out);
    case CMP_NODE_TONEMAP: return exec_tonemap(x, n, in, out);
    default: return true;
    }
}

// --- File Output ----------------------------------------------------------------------------------------------------------------

bool comp_write_file_output(CompCtx* x, const Node* n, const CompImage* img) {
    const CompInput* in = x->in;
    if (!in->write_image || !img->rgba || !n->image[0]) return false;
    char path[1024];
    const char* p = n->image;
    if (p[0] == '/' && p[1] == '/') {
        const char* dir = in->blend_dir && in->blend_dir[0] ? in->blend_dir : ".";
        snprintf(path, sizeof path, "%s/%s", dir, p + 2);
    } else {
        snprintf(path, sizeof path, "%s", p);
    }
    // "####": the frame, zero padded to the number of '#' (Blender's BLI_path_frame); none: 4 digits at the end
    char out[1024];
    char* hash = strrchr(path, '#');
    if (hash) {
        char* start = hash;
        while (start > path && start[-1] == '#') start--;
        int digits = (int)(hash - start) + 1;
        *start = '\0';
        snprintf(out, sizeof out, "%s%0*d%s", path, digits, in->frame, hash + 1);
    } else {
        snprintf(out, sizeof out, "%s%04d", path, in->frame);
    }
    char err[160] = "";
    if (!in->write_image(in->write_user, out, img->rgba, img->width, img->height, err, sizeof err)) {
        comp_fail(x, err[0] ? err : TR("Erro ao salvar a imagem da composição"));
        return false;
    }
    return true;
}

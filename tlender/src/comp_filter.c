// Filter nodes of the compositor: Blur, Bokeh Image, Bokeh Blur, Filter, Dilate/Erode, Kuwahara, Pixelate, Denoise,
// Vector Blur (Blender 5.1's CPU algorithms).
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "comp_internal.h"
#include "denoise.h"
#include "i18n.h"
#include "platform.h"

static float clampf_(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }

// ---------------------------------------------------------------------------------------------------------------------
// Separable symmetric blur (Blender's symmetric_separable_blur: a horizontal pass written transposed, then the same
// pass over it)
// ---------------------------------------------------------------------------------------------------------------------

typedef struct SepJob {
    const float* src;
    float* dst;   // transposed: dst is h x w
    int w, h, ch; // the source's
    const float* weights;
    int nw;       // weights[0] center .. weights[nw - 1]
} SepJob;

static void sep_rows(void* arg, int y0, int y1) {
    SepJob* j = arg;
    int w = j->w, ch = j->ch;
    for (int y = y0; y < y1; y++) {
        const float* row = j->src + (size_t)y * w * ch;
        for (int x = 0; x < w; x++) {
            float acc[4] = { 0, 0, 0, 0 };
            const float* c = row + (size_t)x * ch;
            for (int k = 0; k < ch; k++) acc[k] = c[k] * j->weights[0];
            for (int i = 1; i < j->nw; i++) {
                float wt = j->weights[i];
                int xa = x + i < w ? x + i : w - 1, xb = x - i >= 0 ? x - i : 0;
                const float* a = row + (size_t)xa * ch;
                const float* b = row + (size_t)xb * ch;
                for (int k = 0; k < ch; k++) acc[k] += (a[k] + b[k]) * wt;
            }
            float* o = j->dst + ((size_t)x * j->h + y) * ch;
            for (int k = 0; k < ch; k++) o[k] = acc[k];
        }
    }
}

// Weights of a symmetric filter of a radius (Blender's SymmetricSeparableBlurWeights), normalized.
static float* blur_weights(int type, float radius, int* count) {
    int n = (int)ceilf(radius) + 1;
    float* w = malloc(sizeof(float) * (size_t)n);
    if (!w) return NULL;
    float sum = 0.0f;
    w[0] = comp_filter_kernel(type, 0.0f);
    sum += w[0];
    float scale = radius > 0.0f ? 1.0f / radius : 0.0f;
    for (int i = 1; i < n; i++) {
        w[i] = comp_filter_kernel(type, (float)i * scale);
        sum += w[i] * 2.0f;
    }
    for (int i = 0; i < n; i++) w[i] /= sum;
    *count = n;
    return w;
}

bool comp_blur_separable(CompCtx* x, CompVal* v, float rx, float ry, int blur_type) {
    if (!v->image) return true;
    int w = v->w, h = v->h, ch = cv_channels(v->kind);
    float* tmp = malloc(sizeof(float) * (size_t)w * h * ch);
    int nx = 0, ny = 0;
    float* wx = blur_weights(blur_type, rx, &nx);
    float* wy = blur_weights(blur_type, ry, &ny);
    if (!tmp || !wx || !wy) {
        free(tmp), free(wx), free(wy);
        comp_fail(x, TR("Memória insuficiente para a composição"));
        return false;
    }
    SepJob a = { cv_data(v), tmp, w, h, ch, wx, nx };
    comp_parallel_rows(h, sep_rows, &a);
    SepJob b = { tmp, cv_data(v), h, w, ch, wy, ny };
    comp_parallel_rows(w, sep_rows, &b);
    free(tmp), free(wx), free(wy);
    return true;
}

// --- Deriche recursive Gaussian (Blender's deriche_gaussian_blur), in doubles ----------------------------------------

typedef struct Deriche {
    double ff_causal[4], ff_noncausal[4], fb[4];
    double b_causal, b_noncausal;
} Deriche;

static void deriche_coefficients(double sigma, Deriche* d) {
    const double a0 = 1.6797292232361107, a1 = 3.7348298269103580, b0 = 1.7831906544515104, b1 = 1.7228297663338028,
                 c0 = -0.6802783501806897, c1 = -0.2598300478959625, w0 = 0.6318113174569493, w1 = 1.9969276832487770;
    double n0 = a0 + c0;
    double n1 = exp(-b1 / sigma) * (c1 * sin(w1 / sigma) - (c0 + 2.0 * a0) * cos(w1 / sigma)) +
                exp(-b0 / sigma) * (a1 * sin(w0 / sigma) - (2.0 * c0 + a0) * cos(w0 / sigma));
    double n2 = 2.0 * exp(-(b0 / sigma) - (b1 / sigma)) *
                    ((a0 + c0) * cos(w1 / sigma) * cos(w0 / sigma) - cos(w1 / sigma) * a1 * sin(w0 / sigma) -
                     cos(w0 / sigma) * c1 * sin(w1 / sigma)) +
                c0 * exp(-2.0 * (b0 / sigma)) + a0 * exp(-2.0 * (b1 / sigma));
    double n3 = exp(-(b1 / sigma) - 2.0 * (b0 / sigma)) * (c1 * sin(w1 / sigma) - cos(w1 / sigma) * c0) +
                exp(-(b0 / sigma) - 2.0 * (b1 / sigma)) * (a1 * sin(w0 / sigma) - cos(w0 / sigma) * a0);
    double d1 = -2.0 * exp(-(b0 / sigma)) * cos(w0 / sigma) - 2.0 * exp(-(b1 / sigma)) * cos(w1 / sigma);
    double d2 = 4.0 * cos(w1 / sigma) * cos(w0 / sigma) * exp(-(b0 / sigma) - (b1 / sigma)) + exp(-2.0 * (b1 / sigma)) +
                exp(-2.0 * (b0 / sigma));
    double d3 = -2.0 * cos(w0 / sigma) * exp(-(b0 / sigma) - 2.0 * (b1 / sigma)) -
                2.0 * cos(w1 / sigma) * exp(-(b1 / sigma) - 2.0 * (b0 / sigma));
    double d4 = exp(-2.0 * (b0 / sigma) - 2.0 * (b1 / sigma));
    double ff[4] = { n0, n1, n2, n3 }, fb[4] = { d1, d2, d3, d4 };
    double ffs = ff[0] + ff[1] + ff[2] + ff[3], fbs = 1.0 + fb[0] + fb[1] + fb[2] + fb[3];
    double norm = 2.0 * (ffs / fbs) - ff[0];
    for (int i = 0; i < 4; i++) ff[i] /= norm;
    memcpy(d->ff_causal, ff, sizeof ff);
    memcpy(d->fb, fb, sizeof fb);
    d->ff_noncausal[0] = ff[1] - fb[0] * ff[0];
    d->ff_noncausal[1] = ff[2] - fb[1] * ff[0];
    d->ff_noncausal[2] = ff[3] - fb[2] * ff[0];
    d->ff_noncausal[3] = -fb[3] * ff[0];
    ffs = ff[0] + ff[1] + ff[2] + ff[3];
    d->b_causal = ffs / fbs;
    double nfs = d->ff_noncausal[0] + d->ff_noncausal[1] + d->ff_noncausal[2] + d->ff_noncausal[3];
    d->b_noncausal = nfs / fbs;
}

typedef struct DericheJob {
    const float* src;
    float* dst; // transposed
    int w, h, ch;
    const Deriche* d;
} DericheJob;

static void deriche_rows(void* arg, int y0, int y1) {
    DericheJob* j = arg;
    int w = j->w, ch = j->ch;
    double* causal = malloc(sizeof(double) * (size_t)w * 4);
    if (!causal) return;
    for (int y = y0; y < y1; y++) {
        const float* row = j->src + (size_t)y * w * ch;
        for (int pass = 0; pass < 2; pass++) {
            bool is_causal = pass == 0;
            const double* ff = is_causal ? j->d->ff_causal : j->d->ff_noncausal;
            double bc = is_causal ? j->d->b_causal : j->d->b_noncausal;
            for (int k = 0; k < ch; k++) {
                double in[5], out[5];
                float bnd = row[(size_t)(is_causal ? 0 : w - 1) * ch + k];
                for (int i = 0; i < 5; i++) in[i] = bnd, out[i] = bnd * bc;
                int first = is_causal ? 0 : 1;
                for (int xx = 0; xx < w; xx++) {
                    int x = is_causal ? xx : w - 1 - xx;
                    in[0] = row[(size_t)x * ch + k];
                    out[0] = 0.0;
                    for (int i = 0; i < 4; i++) {
                        out[0] += ff[i] * in[first + i];
                        out[0] -= j->d->fb[i] * out[i + 1];
                    }
                    if (is_causal) causal[(size_t)x * 4 + k] = out[0];
                    else j->dst[((size_t)x * j->h + y) * ch + k] = (float)(causal[(size_t)x * 4 + k] + out[0]);
                    for (int i = 4; i >= 1; i--) in[i] = in[i - 1], out[i] = out[i - 1];
                }
            }
        }
    }
    free(causal);
}

bool comp_blur_recursive(CompCtx* x, CompVal* v, float rx, float ry) {
    if (!v->image) return true;
    float sx = fmaxf(1.0f, rx) / 3.0f, sy = fmaxf(1.0f, ry) / 3.0f;
    if (fmaxf(sx, sy) < 3.0f) return comp_blur_separable(x, v, rx, ry, CMP_BLUR_GAUSS);
    int w = v->w, h = v->h, ch = cv_channels(v->kind);
    float* tmp = malloc(sizeof(float) * (size_t)w * h * ch);
    if (!tmp) {
        comp_fail(x, TR("Memória insuficiente para a composição"));
        return false;
    }
    Deriche dx, dy;
    deriche_coefficients(sx, &dx);
    deriche_coefficients(sy, &dy);
    DericheJob a = { cv_data(v), tmp, w, h, ch, &dx };
    comp_parallel_rows(h, deriche_rows, &a);
    DericheJob b = { tmp, cv_data(v), h, w, ch, &dy };
    comp_parallel_rows(w, deriche_rows, &b);
    free(tmp);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Blur node
// ---------------------------------------------------------------------------------------------------------------------

// A copy of an image padded by (px, py) zero pixels on each side (Extend Bounds), the domain kept centered.
static bool pad_image(CompCtx* x, const CompVal* src, int px, int py, bool extend, CompVal* dst) {
    if (!cv_alloc(x, dst, src->kind, src->w + 2 * px, src->h + 2 * py, src->xf)) return false;
    int ch = cv_channels(src->kind);
    float* d = cv_data(dst);
    for (int y = 0; y < dst->h; y++)
        for (int xx = 0; xx < dst->w; xx++) {
            float c[4];
            if (extend) cv_load_extended(src, xx - px, y - py, c);
            else cv_load_zero(src, xx - px, y - py, c);
            if (ch == 1) d[(size_t)y * dst->w + xx] = c[0];
            else memcpy(d + ((size_t)y * dst->w + xx) * 4, c, sizeof c);
        }
    return true;
}

static bool copy_image(CompCtx* x, const CompVal* src, CompVal* dst) {
    if (!cv_alloc_like(x, dst, src->kind, src)) return false;
    memcpy(cv_data(dst), cv_data(src), sizeof(float) * dst->buf->floats);
    return true;
}

// Variable size symmetric blur (the Size input is an image): Blender's execute_variable_size_cpu.
typedef struct VarBlurJob {
    const CompVal *in, *size;
    CompVal* out;
    const float* weights; // 2D quadrant weights (nw x nw), sampled bilinearly
    int nwx, nwy;
} VarBlurJob;

static float sample_weights(const VarBlurJob* j, float u, float v) {
    float tx = u * (float)j->nwx - 0.5f, ty = v * (float)j->nwy - 0.5f;
    int x0 = (int)floorf(tx), y0 = (int)floorf(ty);
    float fx = tx - (float)x0, fy = ty - (float)y0;
    float acc = 0.0f;
    for (int k = 0; k < 4; k++) {
        int xx = x0 + (k & 1), yy = y0 + (k >> 1);
        xx = xx < 0 ? 0 : (xx >= j->nwx ? j->nwx - 1 : xx);
        yy = yy < 0 ? 0 : (yy >= j->nwy ? j->nwy - 1 : yy);
        float wgt = ((k & 1) ? fx : 1 - fx) * ((k >> 1) ? fy : 1 - fy);
        acc += wgt * j->weights[yy * j->nwx + xx];
    }
    return acc;
}

static void var_blur_rows(void* arg, int y0, int y1) {
    VarBlurJob* j = arg;
    int w = j->out->w;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float sz[4];
            cv_get(j->size, y * w + x, sz);
            float sx = fmaxf(0.0f, sz[0]), sy = fmaxf(0.0f, sz[1]);
            int rx = (int)ceilf(sx), ry = (int)ceilf(sy);
            float csx = 1.0f / (sx + 1.0f), csy = 1.0f / (sy + 1.0f);
            float acc[4] = { 0, 0, 0, 0 }, wacc = 0.0f, c[4];
            float cw = j->weights[0];
            cv_load_extended(j->in, x, y, c);
            for (int k = 0; k < 4; k++) acc[k] += c[k] * cw;
            wacc += cw;
            for (int dy = -ry; dy <= ry; dy++)
                for (int dx = -rx; dx <= rx; dx++) {
                    if (!dx && !dy) continue;
                    float u = ((float)abs(dx) + 0.5f) * csx, v = ((float)abs(dy) + 0.5f) * csy;
                    if (!dx) u = 0.0f;
                    if (!dy) v = 0.0f;
                    float wt = sample_weights(j, u, v);
                    cv_load_extended(j->in, x + dx, y + dy, c);
                    for (int k = 0; k < 4; k++) acc[k] += c[k] * wt;
                    wacc += wt;
                }
            float* o = cv_data(j->out) + ((size_t)y * w + x) * 4;
            for (int k = 0; k < 4; k++) o[k] = wacc != 0.0f ? acc[k] / wacc : 0.0f;
        }
}

// Blender's SymmetricBlurWeights: the upper-right quadrant of a radial 2D filter (the 1D kernel at
// the length of the scaled offset), normalized.
static float* blur_weights_2d(int type, float rx, float ry, int* nx, int* ny) {
    *nx = (int)ceilf(rx) + 1, *ny = (int)ceilf(ry) + 1;
    float* w = malloc(sizeof(float) * (size_t)(*nx) * (*ny));
    if (!w) return NULL;
    float scx = rx > 0.0f ? 1.0f / rx : 0.0f, scy = ry > 0.0f ? 1.0f / ry : 0.0f, sum = 0.0f;
    for (int y = 0; y < *ny; y++)
        for (int x = 0; x < *nx; x++) {
            float u = (float)x * scx, t = (float)y * scy;
            float v = comp_filter_kernel(type, sqrtf(u * u + t * t));
            w[y * (*nx) + x] = v;
            sum += v * (float)((x ? 2 : 1) * (y ? 2 : 1));
        }
    for (int i = 0; i < (*nx) * (*ny); i++) w[i] /= sum;
    return w;
}

typedef struct Blur2DJob {
    const CompVal* in;
    CompVal* out;
    const float* weights;
    int nx, ny;
} Blur2DJob;

static void blur2d_rows(void* arg, int y0, int y1) {
    Blur2DJob* j = arg;
    int w = j->out->w;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float acc[4] = { 0, 0, 0, 0 }, c[4];
            for (int dy = -(j->ny - 1); dy < j->ny; dy++)
                for (int dx = -(j->nx - 1); dx < j->nx; dx++) {
                    float wt = j->weights[abs(dy) * j->nx + abs(dx)];
                    cv_load_extended(j->in, x + dx, y + dy, c);
                    for (int k = 0; k < 4; k++) acc[k] += c[k] * wt;
                }
            memcpy(cv_data(j->out) + ((size_t)y * w + x) * 4, acc, sizeof acc);
        }
}

static bool exec_blur(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    CompVal img;
    if (!cv_realize_rotation_scale(x, &in[0], &img)) return false;
    if (!img.image) {
        out[0] = img;
        return true;
    }
    int type = cmp_menu(n, 2);
    bool extend = cmp_bool(n, 3), separable = cmp_bool(n, 4);
    CompVal size;
    if (!cv_realize(x, &in[1], img.w, img.h, img.xf, &size)) {
        cv_release(&img);
        return false;
    }
    if (!size.image) { // constant size
        float rx = fmaxf(0.0f, size.v[0]), ry = fmaxf(0.0f, size.v[1]);
        if (rx == 0.0f && ry == 0.0f) {
            out[0] = img;
            return true;
        }
        CompVal work;
        bool ok = extend ? pad_image(x, &img, (int)ceilf(rx), (int)ceilf(ry), false, &work) : copy_image(x, &img, &work);
        cv_release(&img);
        if (!ok) return false;
        if (type == CMP_BLUR_FAST_GAUSS) ok = comp_blur_recursive(x, &work, rx, ry);
        else if (separable || type == CMP_BLUR_GAUSS) ok = comp_blur_separable(x, &work, rx, ry, type);
        else {
            int nx, ny;
            float* wts = blur_weights_2d(type, rx, ry, &nx, &ny);
            ok = wts && cv_alloc_like(x, &out[0], CV_COLOR, &work);
            if (ok) {
                Blur2DJob j = { &work, &out[0], wts, nx, ny };
                comp_parallel_rows(work.h, blur2d_rows, &j);
            }
            free(wts);
            cv_release(&work);
            return ok;
        }
        if (!ok) {
            cv_release(&work);
            return false;
        }
        out[0] = work;
        return true;
    }
    // Variable size: the maximum size's 2D weights, sampled per pixel
    float mx = 0.0f, my = 0.0f;
    const float* sd = cv_data(&size);
    for (size_t p = 0; p < (size_t)size.w * size.h; p++) mx = fmaxf(mx, sd[p * 4]), my = fmaxf(my, sd[p * 4 + 1]);
    CompVal work = img, wsize = size;
    bool ok = true;
    if (extend) {
        ok = pad_image(x, &img, (int)ceilf(mx), (int)ceilf(my), false, &work) &&
             pad_image(x, &size, (int)ceilf(mx), (int)ceilf(my), true, &wsize);
    }
    int nx = 0, ny = 0;
    float* wts = ok ? blur_weights_2d(type, mx, my, &nx, &ny) : NULL;
    ok = ok && wts && cv_alloc_like(x, &out[0], CV_COLOR, &work);
    if (ok) {
        VarBlurJob j = { &work, &wsize, &out[0], wts, nx, ny };
        comp_parallel_rows(work.h, var_blur_rows, &j);
    }
    free(wts);
    if (extend) cv_release(&work), cv_release(&wsize);
    cv_release(&img);
    cv_release(&size);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Bokeh Image and Bokeh Blur
// ---------------------------------------------------------------------------------------------------------------------

static float bokeh_value(float px, float py, float circumradius, float ext_angle, float rotation, float roundness,
                         float catadioptric) {
    if (circumradius == 0.0f) return 0.0f;
    float a = atan2f(py, px) + rotation;
    float two_pi = 6.28318530718f;
    a = a - two_pi * floorf(a / two_pi);
    int vi = (int)(a / ext_angle);
    float a0 = ext_angle * (float)vi - rotation, a1 = ext_angle * (float)(vi + 1) - rotation;
    float v0x = cosf(a0) * circumradius, v0y = sinf(a0) * circumradius;
    float v1x = cosf(a1) * circumradius, v1y = sinf(a1) * circumradius;
    float lx = v1x - v0x, ly = v1y - v0y;
    float t = ((px - v0x) * lx + (py - v0y) * ly) / (lx * lx + ly * ly);
    float cx = v0x + lx * t, cy = v0y + ly * t;
    float dist_edge = sqrtf(cx * cx + cy * cy);
    float dist_round = dist_edge + (circumradius - dist_edge) * roundness;
    float d = sqrtf(px * px + py * py);
    if (d > dist_round) return 0.0f;
    float cat = dist_round * catadioptric;
    if (d < cat) return 0.0f;
    if (dist_round - d < 1.0f) return dist_round - d;
    if (catadioptric != 0.0f && d - cat < 1.0f) return d - cat;
    return 1.0f;
}

// Blender's BokehKernel / compositor_bokeh_image (size x size, the polygon's circumradius half the width).
bool comp_bokeh_kernel(CompCtx* x, int size, int sides, float rotation, float roundness, float catadioptric,
                       float lens_shift, CompVal* out) {
    if (!cv_alloc(x, out, CV_COLOR, size, size, NULL)) return false;
    float ext = 6.28318530718f / (float)sides;
    float rot = rotation - (1.5707963268f - ext); // the second vertex on the positive y axis
    float cr = (float)size / 2.0f;
    float* d = cv_data(out);
    float min_shift = fabsf(lens_shift * cr), med_shift = min_shift / 2.0f;
    for (int y = 0; y < size; y++)
        for (int xx = 0; xx < size; xx++) {
            float px = (float)xx + 0.5f - cr, py = (float)y + 0.5f - cr;
            float mn = bokeh_value(px, py, cr - min_shift, ext, rot, roundness, catadioptric);
            float md = bokeh_value(px, py, cr - med_shift, ext, rot, roundness, catadioptric);
            float mx = bokeh_value(px, py, cr, ext, rot, roundness, catadioptric);
            float* o = d + ((size_t)y * size + xx) * 4;
            o[0] = mn, o[1] = md, o[2] = mx, o[3] = (mx + md + mn) / 3.0f;
            if (lens_shift < 0.0f) o[0] = mx, o[2] = mn;
        }
    return true;
}

typedef struct BokehBlurJob {
    const CompVal *in, *mask, *size, *weights;
    CompVal* out;
    const float* kernel; // constant size: (2r + 1)^2 RGBA
    int radius;
} BokehBlurJob;

static void bokeh_blur_rows(void* arg, int y0, int y1) {
    BokehBlurJob* j = arg;
    int w = j->out->w, r = j->radius;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float m[4], c[4];
            cv_get(j->mask, y * w + x, m);
            float* o = cv_data(j->out) + ((size_t)y * w + x) * 4;
            if (m[0] == 0.0f) {
                cv_load_zero(j->in, x, y, o);
                continue;
            }
            float acc[4] = { 0, 0, 0, 0 }, wacc[4] = { 0, 0, 0, 0 };
            if (!j->size) {
                int n = 2 * r + 1;
                for (int dy = -r; dy <= r; dy++)
                    for (int dx = -r; dx <= r; dx++) {
                        const float* wt = j->kernel + ((size_t)(dy + r) * n + (dx + r)) * 4;
                        cv_load_extended(j->in, x + dx, y + dy, c);
                        for (int k = 0; k < 4; k++) acc[k] += c[k] * wt[k], wacc[k] += wt[k];
                    }
            } else {
                float cs[4];
                cv_get(j->size, y * w + x, cs);
                float center = fmaxf(0.0f, cs[0]);
                for (int dy = -r; dy <= r; dy++)
                    for (int dx = -r; dx <= r; dx++) {
                        float s[4];
                        cv_load_extended(j->size, x + dx, y + dy, s);
                        float sz = fminf(center, fmaxf(0.0f, s[0]));
                        if (fmaxf((float)abs(dx), (float)abs(dy)) > sz) continue;
                        float wt[4];
                        if (!dx && !dy) wt[0] = wt[1] = wt[2] = wt[3] = 1.0f;
                        else
                            cv_sample_bilinear_extended(j->weights, 1.0f - ((float)dx + sz + 0.5f) / (sz * 2.0f + 1.0f),
                                                        1.0f - ((float)dy + sz + 0.5f) / (sz * 2.0f + 1.0f), wt);
                        cv_load_extended(j->in, x + dx, y + dy, c);
                        for (int k = 0; k < 4; k++) acc[k] += c[k] * wt[k], wacc[k] += wt[k];
                    }
            }
            for (int k = 0; k < 4; k++) o[k] = wacc[k] != 0.0f ? acc[k] / wacc[k] : 0.0f;
        }
}

static bool exec_bokeh_blur(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    CompVal img;
    if (!cv_realize_rotation_scale(x, &in[0], &img)) return false;
    bool constant = !in[2].image;
    if (!img.image || (constant && (int)fmaxf(0.0f, in[2].v[0]) == 0) || (!in[3].image && in[3].v[0] == 0.0f)) {
        out[0] = img;
        return true;
    }
    CompVal size, mask;
    bool ok = cv_realize(x, &in[2], img.w, img.h, img.xf, &size) && cv_realize(x, &in[3], img.w, img.h, img.xf, &mask);
    int radius = 0;
    if (ok && constant) radius = (int)fmaxf(0.0f, size.v[0]);
    else if (ok) {
        float mx = 0.0f;
        for (size_t p = 0; p < (size_t)size.w * size.h; p++) mx = fmaxf(mx, cv_data(&size)[p]);
        radius = (int)fmaxf(0.0f, mx);
    }
    CompVal work = img, wsize = size, wmask = mask;
    if (ok && cmp_bool(n, 4)) { // Extend Bounds
        ok = pad_image(x, &img, radius, radius, false, &work);
        if (ok && size.image) ok = pad_image(x, &size, radius, radius, true, &wsize);
        if (ok && mask.image) ok = pad_image(x, &mask, radius, radius, true, &wmask);
    }
    float* kernel = NULL;
    if (ok && constant) { // the bokeh sampled at the kernel's texels, inverted
        int k = 2 * radius + 1;
        kernel = malloc(sizeof(float) * 4 * (size_t)k * k);
        ok = kernel != NULL;
        for (int y = 0; ok && y < k; y++)
            for (int xx = 0; xx < k; xx++)
                cv_sample_bilinear_extended(&in[1], 1.0f - ((float)xx + 0.5f) / (float)k, 1.0f - ((float)y + 0.5f) / (float)k,
                                            kernel + ((size_t)y * k + xx) * 4);
    }
    ok = ok && cv_alloc_like(x, &out[0], CV_COLOR, &work);
    if (ok) {
        BokehBlurJob j = { &work, &wmask, constant ? NULL : &wsize, &in[1], &out[0], kernel, radius };
        comp_parallel_rows(work.h, bokeh_blur_rows, &j);
    }
    free(kernel);
    if (work.buf != img.buf) cv_release(&work);
    if (wsize.buf != size.buf) cv_release(&wsize);
    if (wmask.buf != mask.buf) cv_release(&wmask);
    cv_release(&img), cv_release(&size), cv_release(&mask);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Filter, Pixelate, Dilate/Erode, Kuwahara
// ---------------------------------------------------------------------------------------------------------------------

typedef struct FilterJob {
    const CompVal *in, *fac;
    CompVal* out;
    float k[3][3];
    bool edge;
} FilterJob;

static void filter_rows(void* arg, int y0, int y1) {
    FilterJob* j = arg;
    int w = j->out->w;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float c[4], f[4], center[4];
            cv_get(j->fac, y * w + x, f);
            cv_load_zero(j->in, x, y, center);
            float* o = cv_data(j->out) + ((size_t)y * w + x) * 4;
            if (j->edge) {
                float cx[3] = { 0, 0, 0 }, cy[3] = { 0, 0, 0 };
                for (int jj = 0; jj < 3; jj++)
                    for (int i = 0; i < 3; i++) {
                        cv_load_extended(j->in, x + i - 1, y + jj - 1, c);
                        for (int k = 0; k < 3; k++) cx[k] += c[k] * j->k[jj][i], cy[k] += c[k] * j->k[i][jj];
                    }
                for (int k = 0; k < 3; k++) {
                    float m = sqrtf(cx[k] * cx[k] + cy[k] * cy[k]);
                    o[k] = center[k] + (m - center[k]) * f[0];
                }
                o[3] = center[3];
            } else {
                float acc[4] = { 0, 0, 0, 0 };
                for (int jj = 0; jj < 3; jj++)
                    for (int i = 0; i < 3; i++) {
                        cv_load_extended(j->in, x + i - 1, y + jj - 1, c);
                        for (int k = 0; k < 4; k++) acc[k] += c[k] * j->k[jj][i];
                    }
                for (int k = 0; k < 4; k++) o[k] = fmaxf(center[k] + (acc[k] - center[k]) * f[0], 0.0f);
            }
        }
}

static bool exec_filter(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    CompVal img;
    if (!cv_realize_rotation_scale(x, &in[0], &img)) return false;
    if (!img.image) {
        out[0] = img;
        return true;
    }
    static const float K[8][3][3] = {
        [CMP_FILTER_SOFT] = { { 1 / 16.f, 2 / 16.f, 1 / 16.f }, { 2 / 16.f, 4 / 16.f, 2 / 16.f }, { 1 / 16.f, 2 / 16.f, 1 / 16.f } },
        [CMP_FILTER_SHARP_BOX] = { { -1, -1, -1 }, { -1, 9, -1 }, { -1, -1, -1 } },
        [CMP_FILTER_LAPLACE] = { { -1 / 8.f, -1 / 8.f, -1 / 8.f }, { -1 / 8.f, 1, -1 / 8.f }, { -1 / 8.f, -1 / 8.f, -1 / 8.f } },
        [CMP_FILTER_SOBEL] = { { 1, 0, -1 }, { 2, 0, -2 }, { 1, 0, -1 } },
        [CMP_FILTER_PREWITT] = { { 1, 0, -1 }, { 1, 0, -1 }, { 1, 0, -1 } },
        [CMP_FILTER_KIRSCH] = { { 5, -3, -2 }, { 5, -3, -2 }, { 5, -3, -2 } },
        [CMP_FILTER_SHADOW] = { { 1, 2, 1 }, { 0, 1, 0 }, { -1, -2, -1 } },
        [CMP_FILTER_SHARP_DIAMOND] = { { 0, -1, 0 }, { -1, 5, -1 }, { 0, -1, 0 } },
    };
    int type = cmp_menu(n, 2);
    if (type < 0 || type > 7) type = 0;
    FilterJob j;
    j.edge = type == CMP_FILTER_LAPLACE || type == CMP_FILTER_SOBEL || type == CMP_FILTER_PREWITT || type == CMP_FILTER_KIRSCH;
    memcpy(j.k, K[type], sizeof j.k);
    CompVal fac;
    bool ok = cv_realize(x, &in[1], img.w, img.h, img.xf, &fac) && cv_alloc_like(x, &out[0], CV_COLOR, &img);
    if (ok) {
        j.in = &img, j.fac = &fac, j.out = &out[0];
        comp_parallel_rows(img.h, filter_rows, &j);
    }
    cv_release(&fac);
    cv_release(&img);
    return ok;
}

typedef struct PixJob {
    const CompVal* in;
    CompVal* out;
    int size;
} PixJob;

static void pixelate_rows(void* arg, int y0, int y1) {
    PixJob* j = arg;
    int w = j->out->w, h = j->out->h, s = j->size;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            int sx = (x / s) * s, sy = (y / s) * s, ex = sx + s < w ? sx + s : w, ey = sy + s < h ? sy + s : h;
            float acc[4] = { 0, 0, 0, 0 }, c[4];
            for (int yy = sy; yy < ey; yy++)
                for (int xx = sx; xx < ex; xx++) {
                    cv_load_zero(j->in, xx, yy, c);
                    for (int k = 0; k < 4; k++) acc[k] += c[k];
                }
            float cnt = (float)((ex - sx) * (ey - sy));
            float* o = cv_data(j->out) + ((size_t)y * w + x) * 4;
            for (int k = 0; k < 4; k++) o[k] = acc[k] / cnt;
        }
}

static bool exec_pixelate(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    (void)n;
    int size = (int)lrintf(in[1].v[0]);
    if (size < 1) size = 1;
    CompVal img;
    if (!cv_realize_rotation_scale(x, &in[0], &img)) return false;
    if (!img.image || size == 1) {
        out[0] = img;
        return true;
    }
    bool ok = cv_alloc_like(x, &out[0], CV_COLOR, &img);
    if (ok) {
        PixJob j = { &img, &out[0], size };
        comp_parallel_rows(img.h, pixelate_rows, &j);
    }
    cv_release(&img);
    return ok;
}

// --- Dilate / Erode ---

typedef struct MorphJob {
    const float* src;
    float* dst; // transposed for the step passes
    int w, h, size, radius;
    bool dilate;
    int falloff;
    float inset;
    const float* weights; // feather
    const float* falloffs;
} MorphJob;

static void step_rows(void* arg, int y0, int y1) { // van Herk/Gil-Werman along rows, written transposed
    MorphJob* j = arg;
    int size = j->size, w = j->w;
    float limit = j->dilate ? -FLT_MAX : FLT_MAX;
    float* pre = malloc(sizeof(float) * (size_t)size * 2);
    if (!pre) return;
    float* suf = pre + size;
    int tiles = (w + size - 1) / size;
    for (int y = y0; y < y1; y++) {
        const float* row = j->src + (size_t)y * w;
        for (int t = 0; t < tiles; t++) {
            int start = t * size, center = start + size / 2;
            float pv = limit, sv = limit;
            for (int i = 0; i < size; i++) {
                int xr = center + i, xl = center - i;
                float r = xr >= 0 && xr < w ? row[xr] : limit, l = xl >= 0 && xl < w ? row[xl] : limit;
                pv = j->dilate ? fmaxf(pv, r) : fminf(pv, r);
                pre[i] = pv;
                sv = j->dilate ? fmaxf(sv, l) : fminf(sv, l);
                suf[size - 1 - i] = sv;
            }
            for (int xx = start; xx < start + size && xx < w; xx++) {
                int ti = xx - start;
                float v = j->dilate ? fmaxf(pre[ti], suf[ti]) : fminf(pre[ti], suf[ti]);
                j->dst[(size_t)xx * j->h + y] = v;
            }
        }
    }
    free(pre);
}

static void distance_rows(void* arg, int y0, int y1) {
    MorphJob* j = arg;
    int r = j->radius, r2 = r * r, w = j->w, h = j->h;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float v = j->dilate ? -FLT_MAX : FLT_MAX;
            int sy = y - r < 0 ? -y : -r, ey = y + r + 1 > h ? h - y : r + 1;
            int sx = x - r < 0 ? -x : -r, ex = x + r + 1 > w ? w - x : r + 1;
            for (int dy = sy; dy < ey; dy++)
                for (int dx = sx; dx < ex; dx++) {
                    if (dx * dx + dy * dy > r2) continue;
                    float s = j->src[(size_t)(y + dy) * w + x + dx];
                    v = j->dilate ? fmaxf(v, s) : fminf(v, s);
                }
            j->dst[(size_t)y * w + x] = v;
        }
}

static void threshold_rows(void* arg, int y0, int y1) {
    MorphJob* j = arg;
    int r = j->radius, w = j->w, h = j->h;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            bool cm = j->src[(size_t)y * w + x] > 0.5f;
            int mind = r * r * 2;
            int sy = y - r < 0 ? -y : -r, ey = y + r + 1 > h ? h - y : r + 1;
            int sx = x - r < 0 ? -x : -r, ex = x + r + 1 > w ? w - x : r + 1;
            for (int dy = sy; dy < ey; dy++)
                for (int dx = sx; dx < ex; dx++) {
                    bool sm = j->src[(size_t)(y + dy) * w + x + dx] > 0.5f;
                    if (cm != sm && dx * dx + dy * dy < mind) mind = dx * dx + dy * dy;
                }
            float sd = sqrtf((float)mind) * (cm ? 1.0f : -1.0f);
            j->dst[(size_t)y * w + x] = clampf_((sd + (float)j->size) / j->inset, 0.0f, 1.0f);
        }
}

static void feather_rows(void* arg, int y0, int y1) { // one pass, written transposed
    MorphJob* j = arg;
    int w = j->w, n = j->radius + 1;
    bool erode = !j->dilate;
    for (int y = y0; y < y1; y++) {
        const float* row = j->src + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            float c = row[x];
            if (erode) c = 1.0f - c;
            float acc = c * j->weights[0], lim = c, lim_f = 1.0f;
            for (int i = 1; i < n; i++) {
                float wt = j->weights[i], fo = j->falloffs[i];
                for (int s = -1; s < 2; s += 2) {
                    int xx = x + s * i;
                    xx = xx < 0 ? 0 : (xx >= w ? w - 1 : xx);
                    float v = row[xx];
                    if (erode) v = 1.0f - v;
                    acc += v * wt;
                    float fd = v * fo;
                    if (fd > lim) lim = fd, lim_f = fo;
                }
            }
            float v = acc + (lim - acc) * lim_f;
            if (erode) v = 1.0f - v;
            j->dst[(size_t)x * j->h + y] = v;
        }
    }
}

static float distance_falloff(int type, float x) {
    x = 1.0f - x;
    switch (type) {
    case CMP_FALLOFF_SMOOTH: return 3.0f * x * x - 2.0f * x * x * x;
    case CMP_FALLOFF_SPHERE: return sqrtf(fmaxf(0.0f, 2.0f * x - x * x));
    case CMP_FALLOFF_ROOT: return sqrtf(fmaxf(0.0f, x));
    case CMP_FALLOFF_SHARP: return x * x;
    case CMP_FALLOFF_INVSQUARE: return x * (2.0f - x);
    default: return x;
    }
}

// Blender's morphological_distance_feather (also used by Keying's feather).
bool comp_feather(CompCtx* x, CompVal* v, int distance, int falloff) {
    if (!v->image || distance == 0) return true;
    int r = abs(distance), n = r + 1, w = v->w, h = v->h;
    float* wts = malloc(sizeof(float) * (size_t)n * 2);
    float* tmp = malloc(sizeof(float) * (size_t)w * h);
    if (!wts || !tmp) {
        free(wts), free(tmp);
        comp_fail(x, TR("Memória insuficiente para a composição"));
        return false;
    }
    float* fo = wts + n;
    float sum = 0.0f, scale = 1.0f / (float)r;
    for (int i = 0; i < n; i++) {
        wts[i] = comp_filter_kernel(CMP_BLUR_GAUSS, (float)i * scale);
        sum += i ? wts[i] * 2.0f : wts[i];
        fo[i] = distance_falloff(falloff, (float)i * scale);
    }
    for (int i = 0; i < n; i++) wts[i] /= sum;
    MorphJob a = { cv_data(v), tmp, w, h, 0, r, distance > 0, falloff, 0, wts, fo };
    comp_parallel_rows(h, feather_rows, &a);
    MorphJob b = { tmp, cv_data(v), h, w, 0, r, distance > 0, falloff, 0, wts, fo };
    comp_parallel_rows(w, feather_rows, &b);
    free(wts), free(tmp);
    return true;
}

// Step (square) dilate / erode of a float image in place: Blender's van Herk/Gil-Werman passes.
bool comp_morph_step(CompCtx* x, CompVal* v, int distance) {
    if (!v->image || distance == 0) return true;
    int w = v->w, h = v->h;
    float* tmp = malloc(sizeof(float) * (size_t)w * h);
    if (!tmp) {
        comp_fail(x, TR("Memória insuficiente para a composição"));
        return false;
    }
    int size = abs(distance) * 2 + 1;
    MorphJob a = { cv_data(v), tmp, w, h, size, 0, distance > 0 };
    comp_parallel_rows(h, step_rows, &a);
    MorphJob b = { tmp, cv_data(v), h, w, size, 0, distance > 0 };
    comp_parallel_rows(w, step_rows, &b);
    free(tmp);
    return true;
}

static bool exec_dilate(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    int size = (int)lrintf(in[1].v[0]);
    int type = cmp_menu(n, 2);
    float falloff_size = fmaxf(0.0f, in[3].v[0]);
    int falloff = cmp_menu(n, 4);
    CompVal m;
    if (!cv_realize_rotation_scale(x, &in[0], &m)) return false;
    if (!m.image || (size == 0 && type != CMP_DILATE_THRESHOLD)) {
        out[0] = m;
        return true;
    }
    CompVal work;
    bool ok;
    if (type == CMP_DILATE_STEP || type == CMP_DILATE_FEATHER) {
        ok = copy_image(x, &m, &work);
        if (ok) ok = type == CMP_DILATE_STEP ? comp_morph_step(x, &work, size) : comp_feather(x, &work, size, falloff);
    } else {
        ok = cv_alloc_like(x, &work, CV_FLOAT, &m);
        if (ok) {
            MorphJob j = { cv_data(&m), cv_data(&work), m.w, m.h, size, 0, size > 0 };
            if (type == CMP_DILATE_DISTANCE) {
                j.radius = abs(size);
                comp_parallel_rows(m.h, distance_rows, &j);
            } else { // threshold (without Blender's SMAA for falloffs under 2 pixels)
                j.inset = fmaxf(falloff_size, 10e-6f);
                j.radius = (int)ceilf(falloff_size) + abs(size);
                comp_parallel_rows(m.h, threshold_rows, &j);
            }
        }
    }
    cv_release(&m);
    if (!ok) return false;
    out[0] = work;
    return true;
}

// --- Kuwahara ---

typedef struct KuwJob {
    const CompVal* in;
    const CompVal* size;
    CompVal* out;
    const double* sat;  // summed area tables (w + 1) x (h + 1) x 4 of color and squared color
    const double* sat2;
    const float* tensor; // anisotropic: the smoothed structure tensor (4 per pixel)
    float sharpness, eccentricity;
    bool use_sat;
} KuwJob;

static void sat_sum(const double* t, int w, int x0, int y0, int x1, int y1, double* out) { // inclusive bounds
    int W = w + 1;
    const double* a = t + ((size_t)(y1 + 1) * W + (x1 + 1)) * 4;
    const double* b = t + ((size_t)y0 * W + (x1 + 1)) * 4;
    const double* c = t + ((size_t)(y1 + 1) * W + x0) * 4;
    const double* d = t + ((size_t)y0 * W + x0) * 4;
    for (int k = 0; k < 4; k++) out[k] = a[k] - b[k] - c[k] + d[k];
}

static void kuwahara_classic_rows(void* arg, int y0, int y1) {
    KuwJob* j = arg;
    int w = j->out->w, h = j->out->h;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float s[4];
            cv_get(j->size, y * w + x, s);
            int r = s[0] > 0.0f ? (int)s[0] : 0;
            double mean[4][4], mean2[4][4];
            for (int q = 0; q < 4; q++) {
                int sx = (q % 2) * 2 - 1, sy = (q / 2) * 2 - 1;
                int lx = x - (sx > 0 ? 0 : r), ly = y - (sy > 0 ? 0 : r);
                int ux = x + (sx < 0 ? 0 : r), uy = y + (sy < 0 ? 0 : r);
                int clx = lx < 0 ? 0 : (lx > w - 1 ? w - 1 : lx), cly = ly < 0 ? 0 : (ly > h - 1 ? h - 1 : ly);
                int cux = ux < 0 ? 0 : (ux > w - 1 ? w - 1 : ux), cuy = uy < 0 ? 0 : (uy > h - 1 ? h - 1 : uy);
                double cnt = (double)((cux - clx + 1) * (cuy - cly + 1));
                if (j->use_sat) {
                    sat_sum(j->sat, w, clx, cly, cux, cuy, mean[q]);
                    sat_sum(j->sat2, w, clx, cly, cux, cuy, mean2[q]);
                } else {
                    for (int k = 0; k < 4; k++) mean[q][k] = mean2[q][k] = 0.0;
                    for (int jj = 0; jj <= r; jj++)
                        for (int i = 0; i <= r; i++) {
                            float c[4];
                            cv_load_zero(j->in, x + i * sx, y + jj * sy, c);
                            for (int k = 0; k < 4; k++) mean[q][k] += c[k], mean2[q][k] += (double)c[k] * c[k];
                        }
                }
                for (int k = 0; k < 4; k++) mean[q][k] /= cnt, mean2[q][k] /= cnt;
            }
            double minv = DBL_MAX;
            int best = 0;
            for (int q = 0; q < 4; q++) {
                double v = 0.0;
                for (int k = 0; k < 3; k++) v += mean2[q][k] - mean[q][k] * mean[q][k];
                if (v < minv) minv = v, best = q;
            }
            float* o = cv_data(j->out) + ((size_t)y * w + x) * 4;
            for (int k = 0; k < 4; k++) o[k] = (float)mean[best][k];
        }
}

static void kuwahara_aniso_rows(void* arg, int y0, int y1) {
    KuwJob* j = arg;
    int w = j->out->w;
    int h = j->out->h;
    const float* src = cv_data(j->in);
    const float pi = 3.14159265358979f;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            const float* st = j->tensor + ((size_t)y * w + x) * 4;
            float dxdx = st[0], dxdy = st[1], dydy = st[3];
            float ft = (dxdx + dydy) / 2.0f, sr = sqrtf((dxdx - dydy) * (dxdx - dydy) + 4.0f * dxdy * dxdy) / 2.0f;
            float e1 = ft + sr, e2 = ft - sr;
            float evx = e1 - dxdx, evy = -dxdy;
            float el = sqrtf(evx * evx + evy * evy);
            float ux = el != 0.0f ? evx / el : 1.0f, uy = el != 0.0f ? evy / el : 1.0f;
            float esum = e1 + e2, ediff = e1 - e2;
            float aniso = esum > 0.0f ? ediff / esum : 0.0f;
            float sz[4];
            cv_get(j->size, y * w + x, sz);
            float radius = fmaxf(0.0f, sz[0]);
            float* o = cv_data(j->out) + ((size_t)y * w + x) * 4;
            if (radius == 0.0f) {
                cv_load_zero(j->in, x, y, o);
                continue;
            }
            float ecc = j->eccentricity;
            float wf = (ecc + aniso) / ecc;
            float ew = wf * radius, eh = radius / wf;
            float cs = ux, sn = uy;
            // inverse ellipse matrix (columns): (cos / ew, -sin / eh), (sin / ew, cos / eh)
            float m00 = cs / ew, m10 = -sn / eh, m01 = sn / ew, m11 = cs / eh;
            float majx = ew * ux, majy = ew * uy, minx = eh * uy * -1.0f, miny = eh * ux;
            int bx = (int)ceilf(sqrtf(majx * majx + minx * minx)), by = (int)ceilf(sqrtf(majy * majy + miny * miny));
            const int ns = 8;
            float sco = 2.0f / radius;
            float sea = (1.5f * pi) / (float)ns;
            float cso = (sco + cosf(sea)) / (sinf(sea) * sinf(sea));
            float wm2[8][4], wm[8][4], sw[8];
            float center[4];
            cv_load_zero(j->in, x, y, center);
            float cw = 1.0f / (float)ns;
            for (int i = 0; i < ns; i++) {
                for (int k = 0; k < 4; k++) wm[i][k] = center[k] * cw, wm2[i][k] = center[k] * center[k] * cw;
                sw[i] = cw;
            }
            for (int jj = 0; jj <= by; jj++)
                for (int ii = -bx; ii <= bx; ii++) {
                    if (jj == 0 && ii <= 0) continue;
                    float dpx = m00 * (float)ii + m01 * (float)jj, dpy = m10 * (float)ii + m11 * (float)jj;
                    float dl2 = dpx * dpx + dpy * dpy;
                    if (dl2 > 1.0f) continue;
                    float swt[8];
                    float px = sco - cso * dpx * dpx, py = sco - cso * dpy * dpy;
                    float t;
                    t = fmaxf(0.0f, dpy + px), swt[0] = t * t;
                    t = fmaxf(0.0f, -dpx + py), swt[2] = t * t;
                    t = fmaxf(0.0f, -dpy + px), swt[4] = t * t;
                    t = fmaxf(0.0f, dpx + py), swt[6] = t * t;
                    float rx = 0.70710678f * (dpx - dpy), ry = 0.70710678f * (dpx + dpy);
                    float rpx = sco - cso * rx * rx, rpy = sco - cso * ry * ry;
                    t = fmaxf(0.0f, ry + rpx), swt[1] = t * t;
                    t = fmaxf(0.0f, -rx + rpy), swt[3] = t * t;
                    t = fmaxf(0.0f, -ry + rpx), swt[5] = t * t;
                    t = fmaxf(0.0f, rx + rpy), swt[7] = t * t;
                    float ssum = 0.0f;
                    for (int k = 0; k < 8; k++) ssum += swt[k];
                    float rgw = expf(-pi * dl2) / ssum;
                    // The pixel and its mirror (extended boundaries), into the sectors that weigh them (most weigh 0)
                    int ux0 = x + ii < 0 ? 0 : (x + ii >= w ? w - 1 : x + ii), uy0 = y + jj >= h ? h - 1 : y + jj;
                    int lx0 = x - ii < 0 ? 0 : (x - ii >= w ? w - 1 : x - ii), ly0 = y - jj < 0 ? 0 : y - jj;
                    const float* up = src + ((size_t)uy0 * w + ux0) * 4;
                    const float* lo = src + ((size_t)ly0 * w + lx0) * 4;
                    for (int k = 0; k < ns; k++) {
                        if (swt[k] == 0.0f) continue;
                        float wt = swt[k] * rgw;
                        int li = (k + ns / 2) % ns;
                        sw[k] += wt;
                        sw[li] += wt;
                        for (int c = 0; c < 4; c++) {
                            wm[k][c] += up[c] * wt;
                            wm[li][c] += lo[c] * wt;
                        }
                        for (int c = 0; c < 3; c++) { // (the alpha's spread is not used)
                            wm2[k][c] += up[c] * up[c] * wt;
                            wm2[li][c] += lo[c] * lo[c] * wt;
                        }
                    }
                }
            float sumw = 0.0f, ws[4] = { 0, 0, 0, 0 };
            for (int i = 0; i < ns; i++) {
                float sd = 0.0f;
                for (int c = 0; c < 4; c++) wm[i][c] /= sw[i], wm2[i][c] /= sw[i];
                for (int c = 0; c < 3; c++) sd += sqrtf(fabsf(wm2[i][c] - wm[i][c] * wm[i][c]));
                float wt = 1.0f / powf(fmaxf(0.02f, sd), j->sharpness);
                sumw += wt;
                for (int c = 0; c < 4; c++) ws[c] += wm[i][c] * wt;
            }
            if (sumw == 0.0f) memcpy(o, center, sizeof center);
            else
                for (int c = 0; c < 4; c++) o[c] = ws[c] / sumw;
        }
}

static void tensor_rows(void* arg, int y0, int y1) {
    KuwJob* j = arg;
    int w = j->in->w;
    const float cw = 0.182f, mw = 1.0f - 2.0f * cw;
    float* t = (float*)j->tensor;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float c[8][4];
            static const int off[8][2] = { { -1, 1 }, { -1, 0 }, { -1, -1 }, { 1, 1 }, { 1, 0 }, { 1, -1 }, { 0, 1 }, { 0, -1 } };
            for (int k = 0; k < 8; k++) cv_load_extended(j->in, x + off[k][0], y + off[k][1], c[k]);
            float dx[3], dy[3];
            for (int k = 0; k < 3; k++) {
                dx[k] = -cw * c[0][k] - mw * c[1][k] - cw * c[2][k] + cw * c[3][k] + mw * c[4][k] + cw * c[5][k];
                dy[k] = cw * c[0][k] + mw * c[6][k] + cw * c[3][k] - cw * c[2][k] - mw * c[7][k] - cw * c[5][k];
            }
            float* o = t + ((size_t)y * w + x) * 4;
            o[0] = dx[0] * dx[0] + dx[1] * dx[1] + dx[2] * dx[2];
            o[1] = o[2] = dx[0] * dy[0] + dx[1] * dy[1] + dx[2] * dy[2];
            o[3] = dy[0] * dy[0] + dy[1] * dy[1] + dy[2] * dy[2];
        }
}

static bool exec_kuwahara(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    CompVal img;
    if (!cv_realize_rotation_scale(x, &in[0], &img)) return false;
    if (!img.image) {
        out[0] = img;
        return true;
    }
    CompVal size;
    bool ok = cv_realize(x, &in[1], img.w, img.h, img.xf, &size) && cv_alloc_like(x, &out[0], CV_COLOR, &img);
    KuwJob j;
    memset(&j, 0, sizeof j);
    j.in = &img, j.size = &size, j.out = &out[0];
    double* sat = NULL;
    CompVal tensor = { 0 };
    if (ok && cmp_menu(n, 2) == CMP_KUWAHARA_CLASSIC) {
        j.use_sat = !cmp_bool(n, 6) && (size.image || size.v[0] > 5.0f);
        if (j.use_sat) {
            int W = img.w + 1, H = img.h + 1;
            sat = calloc((size_t)W * H * 8, sizeof(double));
            ok = sat != NULL;
            if (ok) {
                double* s1 = sat;
                double* s2 = sat + (size_t)W * H * 4;
                const float* d = cv_data(&img);
                for (int y = 0; y < img.h; y++)
                    for (int xx = 0; xx < img.w; xx++)
                        for (int k = 0; k < 4; k++) {
                            double v = d[((size_t)y * img.w + xx) * 4 + k];
                            size_t p = ((size_t)(y + 1) * W + (xx + 1)) * 4 + k;
                            size_t l = ((size_t)(y + 1) * W + xx) * 4 + k, u = ((size_t)y * W + (xx + 1)) * 4 + k,
                                   ul = ((size_t)y * W + xx) * 4 + k;
                            s1[p] = v + s1[l] + s1[u] - s1[ul];
                            s2[p] = v * v + s2[l] + s2[u] - s2[ul];
                        }
                j.sat = s1, j.sat2 = s2;
            }
        }
        if (ok) comp_parallel_rows(img.h, kuwahara_classic_rows, &j);
    } else if (ok) {
        ok = cv_alloc_like(x, &tensor, CV_COLOR, &img);
        if (ok) {
            j.tensor = cv_data(&tensor);
            comp_parallel_rows(img.h, tensor_rows, &j);
            float uni = (float)(in[3].v[0] > 0 ? (int)in[3].v[0] : 0);
            ok = comp_blur_separable(x, &tensor, uni, uni, CMP_BLUR_GAUSS);
        }
        if (ok) {
            float sh = in[4].v[0];
            j.sharpness = sh * sh * 16.0f;
            j.eccentricity = 1.0f / fmaxf(0.01f, in[5].v[0]);
            comp_parallel_rows(img.h, kuwahara_aniso_rows, &j);
        }
        cv_release(&tensor);
    }
    free(sat);
    cv_release(&size);
    cv_release(&img);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Denoise
// ---------------------------------------------------------------------------------------------------------------------

static bool exec_denoise(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    CompVal img;
    if (!cv_realize_rotation_scale(x, &in[0], &img)) return false;
    if (!img.image) {
        out[0] = img;
        return true;
    }
    int w = img.w, h = img.h;
    size_t np = (size_t)w * h;
    float* rgb = malloc(sizeof(float) * np * 3);
    float* res = malloc(sizeof(float) * np * 3);
    float* alb = in[1].image ? malloc(sizeof(float) * np * 3) : NULL;
    float* nor = in[2].image ? malloc(sizeof(float) * np * 3) : NULL;
    CompVal ra = { 0 }, rn = { 0 };
    bool ok = rgb && res && (!in[1].image || alb) && (!in[2].image || nor) && cv_alloc_like(x, &out[0], CV_COLOR, &img);
    if (ok && alb) ok = cv_realize(x, &in[1], w, h, img.xf, &ra);
    if (ok && nor) ok = cv_realize(x, &in[2], w, h, img.xf, &rn);
    if (ok) {
        // OIDN reads top row first, as the render buffers: flip
        for (int y = 0; y < h; y++)
            for (int xx = 0; xx < w; xx++) {
                size_t s = (size_t)y * w + xx, d = (size_t)(h - 1 - y) * w + xx;
                const float* c = cv_data(&img) + s * 4;
                memcpy(rgb + d * 3, c, 3 * sizeof(float));
                if (alb) memcpy(alb + d * 3, cv_data(&ra) + s * 4, 3 * sizeof(float));
                if (nor) memcpy(nor + d * 3, cv_data(&rn) + s * 4, 3 * sizeof(float));
            }
        bool hdr = cmp_bool(n, 3);
        bool done;
        char err[160] = "";
        if (x->in->denoise) done = x->in->denoise(x->in->denoise_user, rgb, alb, nor, res, w, h, hdr);
        else done = denoise_image(rgb, alb, nor, res, w, h, err, sizeof err);
        float* o = cv_data(&out[0]);
        for (int y = 0; y < h; y++)
            for (int xx = 0; xx < w; xx++) {
                size_t s = (size_t)y * w + xx, d = (size_t)(h - 1 - y) * w + xx;
                const float* src = done ? res + d * 3 : rgb + d * 3;
                o[s * 4] = src[0], o[s * 4 + 1] = src[1], o[s * 4 + 2] = src[2];
                o[s * 4 + 3] = cv_data(&img)[s * 4 + 3];
            }
    } else {
        comp_fail(x, TR("Memória insuficiente para a composição"));
    }
    free(rgb), free(res), free(alb), free(nor);
    cv_release(&ra), cv_release(&rn), cv_release(&img);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Vector Blur: each pixel is smeared along its motion (Blender's Vector pass: xy the motion to the previous frame, zw to
// the next), depth-aware (nearer samples cover farther ones), the shutter scaling the motion.
// ---------------------------------------------------------------------------------------------------------------------

typedef struct VecJob {
    const CompVal *in, *speed, *depth;
    CompVal* out;
    int samples;
    float shutter;
} VecJob;

static void vector_rows(void* arg, int y0, int y1) {
    VecJob* j = arg;
    int w = j->out->w;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float sp[4], dz[4], c[4];
            cv_get(j->speed, y * w + x, sp);
            cv_get(j->depth, y * w + x, dz);
            float acc[4] = { 0, 0, 0, 0 }, wsum = 0.0f;
            // The motion over the shutter: half of it towards the previous frame, half towards the next
            float px = -sp[0] * j->shutter * 0.5f, py = -sp[1] * j->shutter * 0.5f;
            float nx = sp[2] * j->shutter * 0.5f, ny = sp[3] * j->shutter * 0.5f;
            for (int s = 0; s < j->samples; s++) {
                float t = ((float)s + 0.5f) / (float)j->samples * 2.0f - 1.0f; // -1..1
                float ox = t < 0.0f ? -t * px : t * nx, oy = t < 0.0f ? -t * py : t * ny;
                float sx = (float)x + 0.5f + ox, sy = (float)y + 0.5f + oy;
                float sd[4];
                cv_sample(j->depth, sx / (float)w, sy / (float)j->out->h, CMP_INTERP_NEAREST, CMP_EXT_EXTEND,
                          CMP_EXT_EXTEND, sd);
                float wt = sd[0] + 1e-4f < dz[0] ? 0.5f : 1.0f; // samples in front count less (they don't trail)
                cv_sample(j->in, sx / (float)w, sy / (float)j->out->h, CMP_INTERP_BILINEAR, CMP_EXT_EXTEND,
                          CMP_EXT_EXTEND, c);
                for (int k = 0; k < 4; k++) acc[k] += c[k] * wt;
                wsum += wt;
            }
            float* o = cv_data(j->out) + ((size_t)y * w + x) * 4;
            for (int k = 0; k < 4; k++) o[k] = acc[k] / wsum;
        }
}

static bool exec_vector_blur(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    (void)n;
    CompVal img;
    if (!cv_realize_rotation_scale(x, &in[0], &img)) return false;
    int samples = (int)lrintf(in[3].v[0]);
    if (!img.image || !in[1].image || samples < 1) { // no motion: nothing to blur
        out[0] = img;
        return true;
    }
    CompVal sp, dz;
    bool ok = cv_realize(x, &in[1], img.w, img.h, img.xf, &sp) && cv_realize(x, &in[2], img.w, img.h, img.xf, &dz) &&
              cv_alloc_like(x, &out[0], CV_COLOR, &img);
    if (ok) {
        VecJob j = { &img, &sp, &dz, &out[0], samples > 256 ? 256 : samples, fmaxf(0.0f, in[4].v[0]) };
        comp_parallel_rows(img.h, vector_rows, &j);
    }
    cv_release(&sp), cv_release(&dz), cv_release(&img);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------

bool comp_exec_filter(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    switch (n->type) {
    case CMP_NODE_BLUR: return exec_blur(x, n, in, out);
    case CMP_NODE_BOKEH_IMAGE: {
        int flaps = (int)lrintf(in[0].v[0]);
        if (flaps < 3) flaps = 3;
        if (flaps > 24) flaps = 24;
        return comp_bokeh_kernel(x, 512, flaps, in[1].v[0], in[2].v[0], in[3].v[0], in[4].v[0], &out[0]);
    }
    case CMP_NODE_BOKEH_BLUR: return exec_bokeh_blur(x, n, in, out);
    case CMP_NODE_FILTER: return exec_filter(x, n, in, out);
    case CMP_NODE_DILATE_ERODE: return exec_dilate(x, n, in, out);
    case CMP_NODE_KUWAHARA: return exec_kuwahara(x, n, in, out);
    case CMP_NODE_PIXELATE: return exec_pixelate(x, n, in, out);
    case CMP_NODE_DENOISE: return exec_denoise(x, n, in, out);
    case CMP_NODE_VECTOR_BLUR: return exec_vector_blur(x, n, in, out);
    default: return true;
    }
}

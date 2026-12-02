// Transform nodes (Blender 5.1): Transform, Scale, Translate and Rotate only change the image's domain (realized later
// with their interpolation and extensions); Crop, Flip and Lens Distortion make new pixels.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "comp_internal.h"
#include "i18n.h"
#include "comp_kernel.h"

static void aff_premul(CompVal* v, const float* m) { // v.xf = m * v.xf
    const float* a = m;
    float b[6], t[6];
    memcpy(b, v->xf, sizeof b);
    t[0] = a[0] * b[0] + a[1] * b[3];
    t[1] = a[0] * b[1] + a[1] * b[4];
    t[2] = a[0] * b[2] + a[1] * b[5] + a[2];
    t[3] = a[3] * b[0] + a[4] * b[3];
    t[4] = a[3] * b[1] + a[4] * b[4];
    t[5] = a[3] * b[2] + a[4] * b[5] + a[5];
    memcpy(v->xf, t, sizeof t);
}

// The realization options of the transform nodes' last three inputs (Interpolation, Extension X / Y).
static void set_realization(CompVal* v, const Node* n, int first) {
    int interp = cmp_menu(n, first);
    v->interp = (uint8_t)(interp == CMP_INTERP_ANISOTROPIC ? CMP_INTERP_BICUBIC : interp);
    v->ext_x = (uint8_t)cmp_menu(n, first + 1);
    v->ext_y = (uint8_t)cmp_menu(n, first + 2);
}

static void loc_rot_scale(float tx, float ty, float angle, float sx, float sy, float* m) {
    float c = cosf(angle), s = sinf(angle);
    m[0] = c * sx, m[1] = -s * sy, m[2] = tx;
    m[3] = s * sx, m[4] = c * sy, m[5] = ty;
}

typedef struct ScaleJob {
    const CompVal *in, *sx, *sy;
    CompVal* out;
    int interp, ex, ey;
} ScaleJob;

static void scale_rows(void* arg, int y0, int y1) {
    ScaleJob* j = arg;
    int w = j->out->w, h = j->out->h;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float a[4], b[4];
            cv_get(j->sx, y * w + x, a);
            cv_get(j->sy, y * w + x, b);
            float u = ((float)x + 0.5f) / (float)w, v = ((float)y + 0.5f) / (float)h;
            u = 0.5f + (u - 0.5f) / fmaxf(a[0], 0.0001f);
            v = 0.5f + (v - 0.5f) / fmaxf(b[0], 0.0001f);
            cv_sample(j->in, u, v, j->interp, j->ex, j->ey, cv_data(j->out) + ((size_t)y * w + x) * 4);
        }
}

typedef struct LensJob {
    const CompVal* in;
    CompVal* out;
    float cd[3], scale, dispersion;
    bool jitter, horizontal;
} LensJob;

static float lens_scale(float distortion, float d2) { return 1.0f / (1.0f + sqrtf(fmaxf(0.0f, 1.0f - distortion * d2))); }

static int lens_steps(float distortion, bool jitter) {
    if (jitter) return distortion < 4.0f ? 2 : (int)sqrtf(distortion + 1.0f);
    return (int)(distortion + 1.0f);
}

static void lens_rows(void* arg, int y0, int y1) {
    LensJob* j = arg;
    int w = j->out->w, h = j->out->h;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            float* o = cv_data(j->out) + ((size_t)y * w + x) * 4;
            if (j->horizontal) {
                float u = ((float)x + 0.5f) / (float)w, v = ((float)y + 0.5f) / (float)h;
                float r[4], g[4], b[4];
                cv_sample_bilinear_zero(j->in, u + j->dispersion, v, r);
                cv_load_zero(j->in, x, y, g);
                cv_sample_bilinear_zero(j->in, u - j->dispersion, v, b);
                o[0] = r[0], o[1] = g[1], o[2] = b[2], o[3] = (r[3] + g[3] + b[3]) / 3.0f;
                continue;
            }
            float cx = (float)w / 2.0f, cy = (float)h / 2.0f;
            float uvx = j->scale * ((float)x + 0.5f - cx) / cx, uvy = j->scale * ((float)y + 0.5f - cy) / cy;
            float d2 = uvx * uvx + uvy * uvy;
            if (j->cd[0] * d2 > 1.0f || j->cd[1] * d2 > 1.0f || j->cd[2] * d2 > 1.0f) {
                o[0] = o[1] = o[2] = o[3] = 0.0f;
                continue;
            }
            // the number of integration steps between the channels
            float pos[3][2];
            for (int k = 0; k < 3; k++) {
                float s = lens_scale(j->cd[k], d2);
                pos[k][0] = (uvx * s + 0.5f) * (float)w, pos[k][1] = (uvy * s + 0.5f) * (float)h;
            }
            float dr = sqrtf((pos[0][0] - pos[1][0]) * (pos[0][0] - pos[1][0]) + (pos[0][1] - pos[1][1]) * (pos[0][1] - pos[1][1]));
            float db = sqrtf((pos[1][0] - pos[2][0]) * (pos[1][0] - pos[2][0]) + (pos[1][1] - pos[2][1]) * (pos[1][1] - pos[2][1]));
            int sr = lens_steps(dr, j->jitter), sb = lens_steps(db, j->jitter);
            int steps[4] = { sr, sr + sb, sb, sr + sb };
            float col[4] = { 0, 0, 0, 0 };
            for (int pass = 0; pass < 2; pass++) {
                int start = pass, end = pass + 1, n = pass == 0 ? sr : sb;
                float amount = j->cd[end] - j->cd[start];
                for (int i = 0; i < n; i++) {
                    float jit = j->jitter ? uint_to_float_incl(hash_uint3((kuint)x, (kuint)y, (kuint)(start * n + i))) : 0.5f;
                    float inc = ((float)i + jit) / (float)n;
                    float s = lens_scale(j->cd[start] + inc * amount, d2);
                    float c[4];
                    cv_sample_bilinear_zero(j->in, uvx * s + 0.5f, uvy * s + 0.5f, c);
                    col[start] += (1.0f - inc) * c[start];
                    col[end] += inc * c[end];
                    col[3] += c[3];
                }
            }
            for (int k = 0; k < 3; k++) o[k] = steps[k] ? col[k] * 2.0f / (float)steps[k] : 0.0f;
            o[3] = steps[3] ? col[3] / (float)steps[3] : 0.0f;
        }
}

static bool exec_lens(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    CompVal img;
    if (!cv_realize_rotation_scale(x, &in[0], &img)) return false;
    int type = cmp_menu(n, 1);
    float distortion = fminf(fmaxf(n->in[2][0], -0.999f), 1.0f), dispersion = fminf(fmaxf(n->in[3][0], 0.0f), 1.0f);
    bool jitter = cmp_bool(n, 4), fit = cmp_bool(n, 5);
    bool identity = !img.image || (type == CMP_LENS_HORIZONTAL ? dispersion == 0.0f
                                                               : (!jitter && distortion == 0.0f && dispersion == 0.0f));
    if (identity) {
        out[0] = img;
        return true;
    }
    LensJob j;
    memset(&j, 0, sizeof j);
    j.in = &img, j.jitter = jitter;
    if (type == CMP_LENS_HORIZONTAL) {
        j.horizontal = true;
        j.dispersion = dispersion * 5.0f / (float)img.w;
    } else {
        float d = dispersion / 4.0f;
        float r = fminf(fmaxf(distortion + d, -0.999f), 1.0f), b = fminf(fmaxf(distortion - d, -0.999f), 1.0f);
        float mx = fmaxf(r, fmaxf(distortion, b));
        j.scale = fit && mx > 0.0f ? 1.0f / (1.0f + 2.0f * mx) : 1.0f / (1.0f + mx);
        j.cd[0] = r * 4.0f, j.cd[1] = distortion * 4.0f, j.cd[2] = b * 4.0f;
    }
    bool ok = cv_alloc_like(x, &out[0], CV_COLOR, &img);
    if (ok) {
        j.out = &out[0];
        comp_parallel_rows(img.h, lens_rows, &j);
    }
    cv_release(&img);
    return ok;
}

bool comp_exec_transform(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    float m[6];
    switch (n->type) {
    case CMP_NODE_TRANSFORM: {
        cv_share(&out[0], &in[0]);
        if (!out[0].image) return true;
        float s = in[4].v[0];
        loc_rot_scale(in[1].v[0], in[2].v[0], in[3].v[0], s, s, m);
        aff_premul(&out[0], m);
        set_realization(&out[0], n, 5);
        return true;
    }
    case CMP_NODE_TRANSLATE:
        cv_share(&out[0], &in[0]);
        if (!out[0].image) return true;
        loc_rot_scale(in[1].v[0], in[2].v[0], 0.0f, 1.0f, 1.0f, m);
        aff_premul(&out[0], m);
        set_realization(&out[0], n, 3);
        return true;
    case CMP_NODE_ROTATE:
        cv_share(&out[0], &in[0]);
        if (!out[0].image) return true;
        loc_rot_scale(0.0f, 0.0f, in[1].v[0], 1.0f, 1.0f, m);
        aff_premul(&out[0], m);
        set_realization(&out[0], n, 2);
        return true;
    case CMP_NODE_SCALE: {
        int type = cmp_menu(n, 1);
        bool variable = type == CMP_SCALE_RELATIVE && (in[2].image || in[3].image);
        if (!in[0].image) {
            cv_share(&out[0], &in[0]);
            return true;
        }
        if (variable) {
            int interp = cmp_menu(n, 5);
            if (interp == CMP_INTERP_ANISOTROPIC) interp = CMP_INTERP_BICUBIC;
            CompVal sx, sy;
            bool ok = cv_realize(x, &in[2], in[0].w, in[0].h, in[0].xf, &sx) &&
                      cv_realize(x, &in[3], in[0].w, in[0].h, in[0].xf, &sy) && cv_alloc_like(x, &out[0], CV_COLOR, &in[0]);
            if (ok) {
                ScaleJob j = { &in[0], &sx, &sy, &out[0], interp, cmp_menu(n, 6), cmp_menu(n, 7) };
                comp_parallel_rows(in[0].h, scale_rows, &j);
            }
            cv_release(&sx), cv_release(&sy);
            return ok;
        }
        float sx = 1.0f, sy = 1.0f, iw = (float)in[0].w, ih = (float)in[0].h;
        float rw = (float)x->render_w, rh = (float)x->render_h;
        if (type == CMP_SCALE_RELATIVE) sx = in[2].v[0], sy = in[3].v[0];
        else if (type == CMP_SCALE_ABSOLUTE) sx = in[2].v[0] / iw, sy = in[3].v[0] / ih;
        else if (type == CMP_SCALE_SCENE_SIZE) sx = sy = 1.0f; // the render percentage (always 100% in Tlender)
        else {
            float ax = rw / iw, ay = rh / ih;
            int frame = cmp_menu(n, 4);
            if (frame == CMP_SCALE_FIT) sx = sy = fminf(ax, ay);
            else if (frame == CMP_SCALE_CROP) sx = sy = fmaxf(ax, ay);
            else sx = ax, sy = ay;
        }
        cv_share(&out[0], &in[0]);
        loc_rot_scale(0.0f, 0.0f, 0.0f, sx, sy, m);
        aff_premul(&out[0], m);
        set_realization(&out[0], n, 5);
        return true;
    }
    case CMP_NODE_CROP: {
        const CompVal* im = &in[0];
        if (!im->image) {
            cv_share(&out[0], im);
            return true;
        }
        int cx = (int)lrintf(in[1].v[0]), cy = (int)lrintf(in[2].v[0]);
        cx = cx < 0 ? 0 : (cx > im->w - 1 ? im->w - 1 : cx);
        cy = cy < 0 ? 0 : (cy > im->h - 1 ? im->h - 1 : cy);
        int cw = (int)lrintf(in[3].v[0]), ch = (int)lrintf(in[4].v[0]);
        if (cw < 1) cw = 1;
        if (ch < 1) ch = 1;
        int x0 = cx, y0 = cy, x1 = cx + cw < im->w ? cx + cw : im->w, y1 = cy + ch < im->h ? cy + ch : im->h;
        if (x0 == 0 && y0 == 0 && x1 == im->w && y1 == im->h) {
            cv_share(&out[0], im);
            return true;
        }
        if (cmp_bool(n, 5)) { // Alpha Crop: outside the bounds becomes transparent
            if (!cv_alloc_like(x, &out[0], CV_COLOR, im)) return false;
            float* o = cv_data(&out[0]);
            for (int y = 0; y < im->h; y++)
                for (int xx = 0; xx < im->w; xx++) {
                    float* p = o + ((size_t)y * im->w + xx) * 4;
                    if (xx >= x0 && y >= y0 && xx < x1 && y < y1) cv_load_zero(im, xx, y, p);
                    else p[0] = p[1] = p[2] = p[3] = 0.0f;
                }
            return true;
        }
        if (!cv_alloc(x, &out[0], CV_COLOR, x1 - x0, y1 - y0, im->xf)) return false;
        float* o = cv_data(&out[0]);
        for (int y = y0; y < y1; y++)
            for (int xx = x0; xx < x1; xx++) cv_load_zero(im, xx, y, o + ((size_t)(y - y0) * (x1 - x0) + (xx - x0)) * 4);
        return true;
    }
    case CMP_NODE_FLIP: {
        bool fx = cmp_bool(n, 1), fy = cmp_bool(n, 2);
        if (!in[0].image || (!fx && !fy)) {
            cv_share(&out[0], &in[0]);
            return true;
        }
        if (!cv_alloc_like(x, &out[0], CV_COLOR, &in[0])) return false;
        int w = in[0].w, h = in[0].h;
        float* o = cv_data(&out[0]);
        for (int y = 0; y < h; y++)
            for (int xx = 0; xx < w; xx++) cv_load_zero(&in[0], fx ? w - 1 - xx : xx, fy ? h - 1 - y : y, o + ((size_t)y * w + xx) * 4);
        return true;
    }
    case CMP_NODE_LENS_DIST: return exec_lens(x, n, in, out);
    default: return true;
    }
}

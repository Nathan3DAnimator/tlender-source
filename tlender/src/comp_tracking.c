// The compositor's Tracking nodes: Movie Clip, Movie Distortion, Stabilize 2D and Tracking Composite (the render over
// the footage with the catchers' shadow, the plate's lens, blur, grain and color).
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "comp_internal.h"

static const CompClip* node_clip(CompCtx* x, const Node* n) {
    if (!n->image[0] || !x->in->clip) return NULL;
    return x->in->clip(x->in->clip_user, n->image, x->in->frame);
}

// An input image on the render's grid (identity transform), or the single value as is.
static bool realize_on_render(CompCtx* x, const CompVal* in, CompVal* out) {
    if (!in->image) {
        *out = *in;
        out->buf = NULL;
        return true;
    }
    if (in->w == x->render_w && in->h == x->render_h && xf_is_identity(in->xf, 1e-6f)) {
        cv_share(out, in);
        return true;
    }
    float xf[6];
    xf_identity(xf);
    return cv_realize(x, in, x->render_w, x->render_h, xf, out);
}

static bool clip_image(CompCtx* x, const CompClip* cl, CompVal* out) {
    if (!cl || !cl->rgba || cl->width <= 0 || cl->height <= 0) {
        cv_single(out, CV_COLOR, 0, 0, 0, 0);
        return true;
    }
    if (!cv_alloc(x, out, CV_COLOR, cl->width, cl->height, NULL)) return false;
    memcpy(cv_data(out), cl->rgba, sizeof(float) * 4 * (size_t)cl->width * cl->height);
    return true;
}

// --- Lens -------------------------------------------------------------------------------------------------------------

static void distort_n(const CompClip* c, float x, float y, float* ox, float* oy) {
    float r2 = x * x + y * y;
    if (c->model == 1) { // division: undistorted = distorted / (1 + k1 r_d^2 + k2 r_d^4): fixed point
        float dx = x, dy = y;
        for (int i = 0; i < 20; i++) {
            float rd2 = dx * dx + dy * dy, s = 1 + c->k[0] * rd2 + c->k[1] * rd2 * rd2;
            dx = x * s, dy = y * s;
        }
        *ox = dx, *oy = dy;
        return;
    }
    float rad = 1 + c->k[0] * r2 + c->k[1] * r2 * r2 + c->k[2] * r2 * r2 * r2;
    *ox = x * rad, *oy = y * rad;
    if (c->model == 2) {
        *ox += 2 * c->p[0] * x * y + c->p[1] * (r2 + 2 * x * x);
        *oy += c->p[0] * (r2 + 2 * y * y) + 2 * c->p[1] * x * y;
    }
}

static void undistort_n(const CompClip* c, float xd, float yd, float* xn, float* yn) {
    if (c->model == 1) {
        float r2 = xd * xd + yd * yd, s = 1 + c->k[0] * r2 + c->k[1] * r2 * r2;
        *xn = xd / s, *yn = yd / s;
        return;
    }
    float x = xd, y = yd;
    for (int it = 0; it < 12; it++) {
        float ex, ey;
        distort_n(c, x, y, &ex, &ey);
        ex -= xd, ey -= yd;
        if (fabsf(ex) + fabsf(ey) < 1e-8f) break;
        const float h = 1e-4f;
        float ax, ay, bx, by;
        distort_n(c, x + h, y, &ax, &ay);
        distort_n(c, x, y + h, &bx, &by);
        float j00 = (ax - (ex + xd)) / h, j10 = (ay - (ey + yd)) / h, j01 = (bx - (ex + xd)) / h, j11 = (by - (ey + yd)) / h;
        float det = j00 * j11 - j01 * j10;
        if (fabsf(det) < 1e-12f) break;
        x -= (j11 * ex - j01 * ey) / det;
        y -= (-j10 * ex + j00 * ey) / det;
    }
    *xn = x, *yn = y;
}

typedef struct WarpJob {
    const CompVal* src;
    CompVal* dst;
    const CompClip* clip;
    int mode;      // 0 undistort, 1 distort, 2 stabilize, 3 stabilize inverted
    int interp;
    float sx, sy;  // clip pixels per image pixel
} WarpJob;

static void warp_rows(void* arg, int y0, int y1) {
    WarpJob* j = arg;
    const CompVal* s = j->src;
    int w = j->dst->w, h = j->dst->h, ch = cv_channels(j->dst->kind);
    float* o = cv_data(j->dst);
    const CompClip* c = j->clip;
    float ca = cosf(c->stab_angle), sa = sinf(c->stab_angle);
    float cx = 0.5f * (float)c->width, cy = 0.5f * (float)c->height;
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < w; x++) {
            // the pixel's center in clip pixels, y down
            float px = ((float)x + 0.5f) * j->sx, py = ((float)(h - 1 - y) + 0.5f) * j->sy;
            float qx = px, qy = py;
            if (j->mode == 0 || j->mode == 1) {
                float xn = (px - c->cx) / c->focal, yn = (py - c->cy) / c->focal;
                float ox, oy;
                if (j->mode == 0) distort_n(c, xn, yn, &ox, &oy); // undistorted output reads the distorted source
                else undistort_n(c, xn, yn, &ox, &oy);
                qx = ox * c->focal + c->cx, qy = oy * c->focal + c->cy;
            } else {
                // stabilized: p' = S R (p - c) + c + t; the output reads p = R^-1 (p' - c - t) / S + c
                float sc = c->stab_scale > 1e-6f ? c->stab_scale : 1.0f;
                if (j->mode == 2) {
                    float dx = px - cx - c->stab_tx, dy = py - cy - c->stab_ty;
                    qx = (ca * dx + sa * dy) / sc + cx;
                    qy = (-sa * dx + ca * dy) / sc + cy;
                } else {
                    float dx = px - cx, dy = py - cy;
                    qx = sc * (ca * dx - sa * dy) + cx + c->stab_tx;
                    qy = sc * (sa * dx + ca * dy) + cy + c->stab_ty;
                }
            }
            // back to the source image's normalized coordinates (row 0 at the bottom)
            float u = qx / j->sx / (float)s->w, v = ((float)h - qy / j->sy) / (float)s->h;
            float val[4];
            cv_sample(s, u, v, j->interp, CMP_EXT_CLIP, CMP_EXT_CLIP, val);
            float* d = o + ((size_t)y * w + x) * ch;
            for (int k = 0; k < ch; k++) d[k] = val[k];
        }
}

static bool warp(CompCtx* x, const CompVal* in, const CompClip* c, int mode, int interp, CompVal* out) {
    if (!in->image || !c || c->width <= 0) {
        cv_share(out, in);

        return true;
    }
    if (!cv_alloc_like(x, out, in->kind, in)) return false;
    WarpJob j = { in, out, c, mode, interp, (float)c->width / (float)in->w, (float)c->height / (float)in->h };
    comp_parallel_rows(in->h, warp_rows, &j);
    return true;
}

// --- Tracking Composite ------------------------------------------------------------------------------------------------

static inline uint32_t hash_u32(uint32_t v) {
    v ^= v >> 16;
    v *= 0x7feb352dU;
    v ^= v >> 15;
    v *= 0x846ca68bU;
    v ^= v >> 16;
    return v;
}

typedef struct MixJob {
    float* cg;          // premultiplied (rgba, the matte in a)
    const float* plate; // rgba
    const float* shadow;
    int w, h;
    float shadow_strength, grain_amount, color;
    const CompClip* look;
    float* noise;       // 3 per pixel (unit gaussian, the grain's size applied)
    float* out;
} MixJob;

static void mix_rows(void* arg, int y0, int y1) {
    MixJob* j = arg;
    float black = 0, tint[3] = { 1, 1, 1 };
    if (j->look) {
        float wl = 0.2126f * j->look->white[0] + 0.7152f * j->look->white[1] + 0.0722f * j->look->white[2];
        for (int k = 0; k < 3; k++)
            tint[k] = 1 + (wl > 1e-6f ? j->look->white[k] / wl - 1 : 0) * 0.5f * j->color;
    }
    for (int y = y0; y < y1; y++)
        for (int x = 0; x < j->w; x++) {
            size_t p = (size_t)y * j->w + x;
            const float* pl = j->plate + p * 4;
            float sh = j->shadow ? j->shadow[p] : 1.0f;
            float shf = 1 - j->shadow_strength * (1 - sh);
            float* cg = j->cg + p * 4;
            float m = cg[3] < 0 ? 0 : (cg[3] > 1 ? 1 : cg[3]);
            float* o = j->out + p * 4;
            for (int k = 0; k < 3; k++) {
                float c = cg[k] * tint[k] + black * m;
                float g = 0;
                if (j->look && j->noise) g = j->noise[p * 3 + k] * j->look->grain[k] * j->grain_amount * m;
                o[k] = pl[k] * shf * (1 - m) + c + g;
            }
            o[3] = 1;
        }
}

static void gauss_blur_rgba(float* img, int w, int h, float sigma) {
    if (sigma < 0.2f) return;
    int r = (int)ceilf(sigma * 3);
    if (r > 64) r = 64;
    float k[129];
    float sum = 0;
    for (int i = -r; i <= r; i++) sum += k[i + r] = expf(-0.5f * (float)(i * i) / (sigma * sigma));
    for (int i = 0; i <= 2 * r; i++) k[i] /= sum;
    float* tmp = malloc(sizeof(float) * 4 * (size_t)w * h);
    if (!tmp) return;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float a[4] = { 0, 0, 0, 0 };
            for (int i = -r; i <= r; i++) {
                int xx = x + i < 0 ? 0 : (x + i >= w ? w - 1 : x + i);
                const float* s = img + ((size_t)y * w + xx) * 4;
                for (int c = 0; c < 4; c++) a[c] += k[i + r] * s[c];
            }
            memcpy(tmp + ((size_t)y * w + x) * 4, a, sizeof a);
        }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float a[4] = { 0, 0, 0, 0 };
            for (int i = -r; i <= r; i++) {
                int yy = y + i < 0 ? 0 : (y + i >= h ? h - 1 : y + i);
                const float* s = tmp + ((size_t)yy * w + x) * 4;
                for (int c = 0; c < 4; c++) a[c] += k[i + r] * s[c];
            }
            memcpy(img + ((size_t)y * w + x) * 4, a, sizeof a);
        }
    free(tmp);
}

static bool exec_composite(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    const CompClip* cl = node_clip(x, n);
    int W = x->render_w, H = x->render_h;
    bool distort = cmp_bool(n, 8);
    // the inputs on the render's grid
    CompVal cg, matte, shadow, plate;
    memset(&cg, 0, sizeof cg), memset(&matte, 0, sizeof matte), memset(&shadow, 0, sizeof shadow);
    memset(&plate, 0, sizeof plate);
    bool ok = realize_on_render(x, &in[0], &cg) && realize_on_render(x, &in[1], &matte) &&
              realize_on_render(x, &in[2], &shadow);
    // the plate: the linked input, else the node's clip
    CompVal pl_src;
    memset(&pl_src, 0, sizeof pl_src);
    if (ok) {
        if (in[3].image) ok = realize_on_render(x, &in[3], &plate);
        else if (cl && cl->rgba) ok = clip_image(x, cl, &pl_src) && realize_on_render(x, &pl_src, &plate);
        else cv_share(&plate, &in[3]);
    }
    // distort the render's layers like the footage's lens
    if (ok && distort && cl && cl->focal > 0) {
        CompVal t;
        memset(&t, 0, sizeof t);
        if (cg.image) {
            ok = warp(x, &cg, cl, 1, CMP_INTERP_BILINEAR, &t);
            cv_release(&cg);
            cg = t;
        }
        if (ok && matte.image) {
            memset(&t, 0, sizeof t);
            ok = warp(x, &matte, cl, 1, CMP_INTERP_BILINEAR, &t);
            cv_release(&matte);
            matte = t;
        }
        if (ok && shadow.image) {
            memset(&t, 0, sizeof t);
            ok = warp(x, &shadow, cl, 1, CMP_INTERP_BILINEAR, &t);
            cv_release(&shadow);
            shadow = t;
        }
    }
    float* cgp = ok ? malloc(sizeof(float) * 4 * (size_t)W * H) : NULL;
    float* pp = ok ? malloc(sizeof(float) * 4 * (size_t)W * H) : NULL;
    float* sp = ok && shadow.image ? malloc(sizeof(float) * (size_t)W * H) : NULL;
    float* noise = NULL;
    if (cgp && pp) {
        for (int p = 0; p < W * H; p++) {
            float c[4], m[4], pl[4];
            cv_get(&cg, p, c);
            cv_get(&matte, p, m);
            cv_get(&plate, p, pl);
            float a = m[0] < 0 ? 0 : (m[0] > 1 ? 1 : m[0]);
            cgp[p * 4] = c[0] * a, cgp[p * 4 + 1] = c[1] * a, cgp[p * 4 + 2] = c[2] * a, cgp[p * 4 + 3] = a;
            memcpy(pp + (size_t)p * 4, pl, sizeof pl);
            if (sp) {
                float s[4];
                cv_get(&shadow, p, s);
                sp[p] = s[0];
            }
        }
        // the footage's softness on the render
        float blur = cl ? cl->blur_px * in[6].v[0] : 0;
        if (blur > 0.2f) gauss_blur_rgba(cgp, W, H, blur);
        // grain: unit Gaussian noise, its size from the footage, fixed per frame
        float grain_amount = in[5].v[0];
        if (cl && grain_amount > 0 && (cl->grain[0] + cl->grain[1] + cl->grain[2]) > 0) {
            noise = malloc(sizeof(float) * 3 * (size_t)W * H);
            if (noise) {
                uint32_t seed = hash_u32((uint32_t)x->in->frame * 747796405u + 1u);
                for (size_t p = 0; p < (size_t)W * H; p++)
                    for (int k = 0; k < 3; k++) {
                        uint32_t a = hash_u32((uint32_t)(p * 3 + (size_t)k) ^ seed), b = hash_u32(a + 0x68e31da4u);
                        float u1 = ((float)(a >> 8) + 0.5f) * (1.0f / 16777216.0f), u2 = (float)(b >> 8) * (1.0f / 16777216.0f);
                        noise[p * 3 + k] = sqrtf(-2.0f * logf(u1)) * cosf(6.2831853f * u2);
                    }
                float gs = cl->grain_size;
                if (gs > 1.05f) { // coarser grain: blur and renormalize
                    float sig = 0.5f * (gs - 1.0f) + 0.3f;
                    float* rgba = malloc(sizeof(float) * 4 * (size_t)W * H);
                    if (rgba) {
                        for (size_t p = 0; p < (size_t)W * H; p++)
                            rgba[p * 4] = noise[p * 3], rgba[p * 4 + 1] = noise[p * 3 + 1], rgba[p * 4 + 2] = noise[p * 3 + 2],
                            rgba[p * 4 + 3] = 0;
                        gauss_blur_rgba(rgba, W, H, sig);
                        // the std of blurred unit noise: 1 / (2 sqrt(pi) sigma)
                        float norm = 2.0f * sqrtf(3.14159265f) * sig;
                        for (size_t p = 0; p < (size_t)W * H; p++)
                            for (int k = 0; k < 3; k++) noise[p * 3 + k] = rgba[p * 4 + k] * norm;
                        free(rgba);
                    }
                }
            }
        }
        if (!cv_alloc(x, &out[0], CV_COLOR, W, H, NULL)) ok = false;
        if (ok) {
            MixJob j = { cgp, pp, sp, W, H, in[4].v[0], grain_amount, in[7].v[0], cl, noise, cv_data(&out[0]) };
            comp_parallel_rows(H, mix_rows, &j);
        }
    } else {
        ok = false;
    }
    free(cgp), free(pp), free(sp), free(noise);
    cv_release(&cg), cv_release(&matte), cv_release(&shadow), cv_release(&plate), cv_release(&pl_src);
    if (!ok && !x->failed) comp_fail(x, "Sem memória.");
    return ok;
}

bool comp_exec_tracking(CompCtx* x, const Node* n, CompVal* in, CompVal* out) {
    const CompClip* cl = node_clip(x, n);
    switch (n->type) {
    case CMP_NODE_MOVIECLIP: {
        if (!clip_image(x, cl, &out[0])) return false;
        if (out[0].image) {
            if (!cv_alloc_like(x, &out[1], CV_FLOAT, &out[0])) return false;
            const float* s = cv_data(&out[0]);
            float* a = cv_data(&out[1]);
            for (size_t p = 0; p < (size_t)out[0].w * out[0].h; p++) a[p] = s[p * 4 + 3];
        } else {
            cv_single(&out[1], CV_FLOAT, 0, 0, 0, 1);
        }
        bool st = cl && cl->stab;
        cv_single(&out[2], CV_FLOAT, st ? cl->stab_tx : 0, 0, 0, 1);
        cv_single(&out[3], CV_FLOAT, st ? -cl->stab_ty : 0, 0, 0, 1); // y up, as Blender's
        cv_single(&out[4], CV_FLOAT, st ? cl->stab_scale : 1, 0, 0, 1);
        cv_single(&out[5], CV_FLOAT, st ? -cl->stab_angle : 0, 0, 0, 1);
        return true;
    }
    case CMP_NODE_MOVIE_DISTORTION: return warp(x, &in[0], cl, cmp_menu(n, 1) == 1 ? 1 : 0, CMP_INTERP_BILINEAR, &out[0]);
    case CMP_NODE_STABILIZE: {
        if (!cl || !cl->stab) {
            cv_share(&out[0], &in[0]);

            return true;
        }
        int interp = cmp_menu(n, 1);
        return warp(x, &in[0], cl, cmp_bool(n, 2) ? 3 : 2, interp, &out[0]);
    }
    case CMP_NODE_TRACK_COMPOSITE: return exec_composite(x, n, in, out);
    default: return true;
    }
}

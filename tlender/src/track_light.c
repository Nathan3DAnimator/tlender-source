// The shot's light and look from the solved footage (track_light.h).
#include "track_light.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "colormgmt.h"
#include "i18n.h"
#include "image_hdr.h"
#include "kernel/kernel_svm_types.h"
#include "nodes.h"
#include "platform.h"
#include "retopo.h"
#include "scene.h"
#include "tasks.h"
#include "track_scene.h"
#include "world.h"

void look_settings_default(LookSettings* s) {
    memset(s, 0, sizeof *s);
    s->frames = 6;
    s->hdri = true;
    s->hdri_width = 512;
    s->ground_albedo = 0.25f;
}

static int flt_cmp(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}

static float median_of(float* v, int n) {
    if (n <= 0) return 0;
    qsort(v, (size_t)n, sizeof(float), flt_cmp);
    return v[n / 2];
}

// --- Grain and blur ------------------------------------------------------------------------------------------------

void look_grain(const float* rgb, int w, int h, float sigma[3], float* size) {
    sigma[0] = sigma[1] = sigma[2] = 0;
    *size = 1;
    if (w < 16 || h < 16) return;
    // flat pixels: the lowest third of the 3x3 gradient magnitude, sampled on a grid (a few hundred thousand)
    int step = (int)sqrt((double)w * h / 250000.0) + 1;
    int cap = ((w / step) + 1) * ((h / step) + 1);
    float* gm = malloc(sizeof(float) * (size_t)cap);
    float* res[3] = { malloc(sizeof(float) * (size_t)cap), malloc(sizeof(float) * (size_t)cap),
                      malloc(sizeof(float) * (size_t)cap) };
    float* res2 = malloc(sizeof(float) * (size_t)cap);
    if (!gm || !res[0] || !res[1] || !res[2] || !res2) goto done;
    int n = 0;
    for (int y = 2; y < h - 2; y += step)
        for (int x = 2; x < w - 2; x += step) {
            float mean[3] = { 0, 0, 0 };
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++)
                    for (int k = 0; k < 3; k++) mean[k] += rgb[((size_t)(y + dy) * w + x + dx) * 3 + k];
            for (int k = 0; k < 3; k++) mean[k] /= 9;
            float lum = 0.2126f * mean[0] + 0.7152f * mean[1] + 0.0722f * mean[2];
            const float* l = rgb + ((size_t)y * w + x - 2) * 3;
            const float* r = rgb + ((size_t)y * w + x + 2) * 3;
            const float* u = rgb + ((size_t)(y - 2) * w + x) * 3;
            const float* d = rgb + ((size_t)(y + 2) * w + x) * 3;
            float gx = (r[0] + r[1] + r[2]) - (l[0] + l[1] + l[2]), gy = (d[0] + d[1] + d[2]) - (u[0] + u[1] + u[2]);
            gm[n] = sqrtf(gx * gx + gy * gy) / (lum + 0.02f);
            for (int k = 0; k < 3; k++) res[k][n] = rgb[((size_t)y * w + x) * 3 + k] - mean[k];
            n++;
        }
    float* sorted = malloc(sizeof(float) * (size_t)n);
    if (!sorted) goto done;
    memcpy(sorted, gm, sizeof(float) * (size_t)n);
    qsort(sorted, (size_t)n, sizeof(float), flt_cmp);
    float thr = sorted[n / 3];
    free(sorted);
    for (int k = 0; k < 3; k++) {
        int m = 0;
        for (int i = 0; i < n; i++)
            if (gm[i] <= thr) res2[m++] = fabsf(res[k][i]);
        // MAD of the residual of a 3x3 mean: sigma_r = sigma sqrt(72 / 81)
        sigma[k] = median_of(res2, m) * 1.4826f / 0.9428f;
    }
    // size: the noise of the 2x2 means falls by 2 when white, less when the grain is coarse
    {
        int m = 0;
        for (int y = 2; y + 3 < h - 2; y += step * 2)
            for (int x = 2; x + 3 < w - 2; x += step * 2) {
                if (m >= cap) break;
                float g[4];
                for (int q = 0; q < 4; q++) {
                    int xx = x + (q & 1) * 2, yy = y + (q >> 1) * 2;
                    const float* p0 = rgb + ((size_t)yy * w + xx) * 3;
                    const float* p1 = rgb + ((size_t)yy * w + xx + 1) * 3;
                    const float* p2 = rgb + ((size_t)(yy + 1) * w + xx) * 3;
                    const float* p3 = rgb + ((size_t)(yy + 1) * w + xx + 1) * 3;
                    g[q] = 0.25f * (p0[1] + p1[1] + p2[1] + p3[1]);
                }
                // the 2x2 means' local deviation from their own mean
                float mm = 0.25f * (g[0] + g[1] + g[2] + g[3]);
                res2[m++] = fabsf(g[0] - mm);
            }
        float sd = median_of(res2, m) * 1.4826f / 0.866f;
        float ratio = sigma[1] > 1e-6f ? sd / sigma[1] : 0.5f; // 0.5 for white noise
        float s = ratio * 2.0f;
        *size = s < 1 ? 1 : (s > 4 ? 4 : s);
    }
done:
    free(gm), free(res[0]), free(res[1]), free(res[2]), free(res2);
}

static void blur_gauss(const float* src, float* dst, int w, int h, float sigma) {
    int r = (int)ceilf(sigma * 3);
    float k[64];
    if (r > 31) r = 31;
    float s = 0;
    for (int i = -r; i <= r; i++) s += k[i + r] = expf(-0.5f * i * i / (sigma * sigma));
    for (int i = 0; i <= 2 * r; i++) k[i] /= s;
    float* tmp = malloc(sizeof(float) * (size_t)w * h);
    if (!tmp) {
        memcpy(dst, src, sizeof(float) * (size_t)w * h);
        return;
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float a = 0;
            for (int i = -r; i <= r; i++) {
                int xx = x + i < 0 ? 0 : (x + i >= w ? w - 1 : x + i);
                a += k[i + r] * src[(size_t)y * w + xx];
            }
            tmp[(size_t)y * w + x] = a;
        }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float a = 0;
            for (int i = -r; i <= r; i++) {
                int yy = y + i < 0 ? 0 : (y + i >= h ? h - 1 : y + i);
                a += k[i + r] * tmp[(size_t)yy * w + x];
            }
            dst[(size_t)y * w + x] = a;
        }
    free(tmp);
}

float look_blur(const float* gray, int w, int h) {
    if (w < 16 || h < 16) return 0;
    const float sb = 1.0f;
    float* b = malloc(sizeof(float) * (size_t)w * h);
    float* g0 = malloc(sizeof(float) * (size_t)w * h);
    float* g1 = malloc(sizeof(float) * (size_t)w * h);
    float result = 0;
    if (b && g0 && g1) {
        blur_gauss(gray, b, w, h, sb);
        for (int y = 1; y < h - 1; y++)
            for (int x = 1; x < w - 1; x++) {
                size_t p = (size_t)y * w + x;
                float ax = 0.5f * (gray[p + 1] - gray[p - 1]), ay = 0.5f * (gray[p + w] - gray[p - w]);
                float bx = 0.5f * (b[p + 1] - b[p - 1]), by = 0.5f * (b[p + w] - b[p - w]);
                g0[p] = sqrtf(ax * ax + ay * ay);
                g1[p] = sqrtf(bx * bx + by * by);
            }
        // the strongest local maxima of the gradient: the edges
        int cap = 20000, n = 0;
        float* mags = malloc(sizeof(float) * (size_t)w * h / 4 + 16);
        float* ratios = malloc(sizeof(float) * (size_t)cap);
        if (mags && ratios) {
            int nm = 0;
            for (int y = 2; y < h - 2; y += 2)
                for (int x = 2; x < w - 2; x += 2) mags[nm++] = g0[(size_t)y * w + x];
            qsort(mags, (size_t)nm, sizeof(float), flt_cmp);
            float thr = mags[nm - 1 - nm / 50];
            if (thr > 1e-4f) {
                for (int y = 2; y < h - 2 && n < cap; y++)
                    for (int x = 2; x < w - 2 && n < cap; x++) {
                        size_t p = (size_t)y * w + x;
                        float m = g0[p];
                        if (m < thr) continue;
                        // a ridge across the gradient: a maximum along x or y
                        bool peak = (m >= g0[p - 1] && m >= g0[p + 1]) || (m >= g0[p - w] && m >= g0[p + w]);
                        if (!peak || g1[p] < 1e-6f) continue;
                        float R = m / g1[p];
                        if (R > 1.0001f) ratios[n++] = sb / sqrtf(R * R - 1);
                    }
                if (n > 20) result = median_of(ratios, n);
            }
        }
        free(mags), free(ratios);
    }
    free(b), free(g0), free(g1);
    // an ideal step sampled by pixels already measures ~0.5 px: remove the pixel's own spread
    if (result > 0) result = sqrtf(fmaxf(0.0f, result * result - 0.25f));
    return result;
}

// --- The sun from the shadows ----------------------------------------------------------------------------------------

typedef struct VoteJob {
    const RetopoSurface* surf;
    const vec3* pts;
    const vec3* nrm;
    const bool* shadow;
    int n;
    const vec3* dirs;
    float* score;
    float eps;
} VoteJob;

static void vote_item(void* arg, int k) {
    VoteJob* j = arg;
    vec3 d = j->dirs[k];
    int agree = 0, used = 0;
    for (int i = 0; i < j->n; i++) {
        if (v3_dot(j->nrm[i], d) <= 0.02f) { // facing away: in its own shadow, says nothing about occluders
            if (j->shadow[i]) agree++;
            used++;
            continue;
        }
        vec3 o = v3_add(j->pts[i], v3_scale(j->nrm[i], j->eps));
        vec3 hit, hn;
        uint32_t tri;
        bool blocked = retopo_surface_ray(j->surf, o, d, &hit, &hn, &tri) >= 0.0f;
        agree += blocked == j->shadow[i];
        used++;
    }
    j->score[k] = used ? (float)agree / (float)used : 0;
}

static void fib_dirs(vec3* out, int n, vec3 axis, float max_angle) {
    // Fibonacci points on a spherical cap around axis
    vec3 a = fabsf(axis.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0);
    vec3 u = v3_norm(v3_cross(axis, a)), v = v3_cross(axis, u);
    float cmin = cosf(max_angle);
    float ga = (float)M_PI * (3.0f - sqrtf(5.0f));
    for (int i = 0; i < n; i++) {
        float z = 1.0f - (1.0f - cmin) * ((float)i + 0.5f) / (float)n;
        float r = sqrtf(fmaxf(0.0f, 1 - z * z));
        float ph = ga * (float)i;
        out[i] = v3_norm(v3_add(v3_scale(axis, z), v3_add(v3_scale(u, r * cosf(ph)), v3_scale(v, r * sinf(ph)))));
    }
}

float look_sun_vote(const vec3* pts, const vec3* nrm, const bool* shadow, int n, const vec3* tri_v, int nv,
                    const uint32_t (*tri)[3], int nt, vec3* sun_dir) {
    RetopoSurface surf;
    memset(&surf, 0, sizeof surf);
    if (n < 10 || !retopo_surface_build_raw(&surf, tri_v, (uint32_t)nv, tri, (uint32_t)nt)) return 0;
    // the scene's size for the ray offset
    vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (int i = 0; i < nv; i++) lo = v3_min(lo, tri_v[i]), hi = v3_max(hi, tri_v[i]);
    float eps = 1e-4f * v3_len(v3_sub(hi, lo)) + 1e-5f;
    int nd = 1200;
    vec3* dirs = malloc(sizeof(vec3) * (size_t)nd);
    float* score = malloc(sizeof(float) * (size_t)nd);
    float best = 0;
    if (dirs && score) {
        fib_dirs(dirs, nd, v3(0, 0, 1), (float)M_PI * 0.47f); // the upper hemisphere (sun above 5 degrees)
        VoteJob j = { &surf, pts, nrm, shadow, n, dirs, score, eps };
        tl_parallel_for(nd, vote_item, &j);
        int bi = 0;
        for (int k = 1; k < nd; k++)
            if (score[k] > score[bi]) bi = k;
        vec3 b = dirs[bi];
        best = score[bi];
        // refine around it
        fib_dirs(dirs, 400, b, 0.12f);
        j.dirs = dirs;
        tl_parallel_for(400, vote_item, &j);
        for (int k = 0; k < 400; k++)
            if (score[k] > best && dirs[k].z > 0.05f) best = score[k], b = dirs[k];
        *sun_dir = b;
    }
    free(dirs), free(score);
    retopo_surface_free(&surf);
    return best;
}

// --- Estimation over the clip ---------------------------------------------------------------------------------------

typedef struct Soup {
    vec3* v;
    int nv, vcap;
    uint32_t (*t)[3];
    int nt, tcap;
} Soup;

static bool soup_add_mesh(Soup* sp, const Mesh* m, mat4 W) {
    if (!m || !m->tri_count) return false;
    int base = sp->nv;
    if (sp->nv + (int)m->rvert_count > sp->vcap) {
        int nc = sp->nv + (int)m->rvert_count + 1024;
        vec3* nvp = realloc(sp->v, sizeof(vec3) * (size_t)nc);
        if (!nvp) return false;
        sp->v = nvp, sp->vcap = nc;
    }
    if (sp->nt + (int)m->tri_count > sp->tcap) {
        int nc = sp->nt + (int)m->tri_count + 1024;
        uint32_t(*ntp)[3] = realloc(sp->t, sizeof(*sp->t) * (size_t)nc);
        if (!ntp) return false;
        sp->t = ntp, sp->tcap = nc;
    }
    for (uint32_t i = 0; i < m->rvert_count; i++)
        sp->v[sp->nv++] = mat4_mul_point(W, v3(m->rverts[i].pos[0], m->rverts[i].pos[1], m->rverts[i].pos[2]));
    for (uint32_t t = 0; t < m->tri_count; t++) {
        for (int k = 0; k < 3; k++) sp->t[sp->nt][k] = (uint32_t)base + m->rindices[t * 3 + k];
        sp->nt++;
    }
    return true;
}

// The estimate on a clip with the receivers / occluders as a triangle soup (no scene: also on a worker thread).
static bool estimate_look(MovieClip* c, const LookSettings* set, Soup* sp_in, volatile int* cancel, char* msg,
                          size_t msg_cap) {
    LookSettings ls;
    if (set) ls = *set;
    else look_settings_default(&ls);
    TrackObject* co = &c->objects[0];
    ClipLook look;
    memset(&look, 0, sizeof look);
    look.white[0] = look.white[1] = look.white[2] = 1;
    int nf = ls.frames > 0 ? ls.frames : 6;
    int ncam = co->cam_count;
    int frames[32], nfr = 0;
    if (ncam > 0) {
        if (nf > ncam) nf = ncam;
        if (nf > 32) nf = 32;
        for (int i = 0; i < nf; i++) frames[nfr++] = co->cams[(int)((double)i * (ncam - 1) / (nf > 1 ? nf - 1 : 1))].frame;
    } else {
        int n = c->frames < 6 ? c->frames : 6;
        for (int i = 0; i < n; i++) frames[nfr++] = 1 + i * (c->frames - 1) / (n > 1 ? n - 1 : 1);
    }
    // Grain, blur, color: over the sampled frames (medians)
    float gs[3][32], gsize[32], bl[32], wh[3][32], blk[32];
    int ng = 0;
    for (int i = 0; i < nfr; i++) {
        if (track_cancelled(cancel)) return false;
        int w, h;
        const float* lin = clip_linear_acquire(c, frames[i], &w, &h);
        if (!lin) continue;
        float sg[3];
        look_grain(lin, w, h, sg, &gsize[ng]);
        for (int k = 0; k < 3; k++) gs[k][ng] = sg[k];
        float* gray = malloc(sizeof(float) * (size_t)w * h);
        if (gray) {
            for (size_t p = 0; p < (size_t)w * h; p++)
                gray[p] = sqrtf(fmaxf(0.0f, 0.2126f * lin[p * 3] + 0.7152f * lin[p * 3 + 1] + 0.0722f * lin[p * 3 + 2]));
            bl[ng] = look_blur(gray, w, h);
            // white patch: the mean of the brightest 2% (not clipped), and the black level (0.5th percentile)
            float* lum = gray; // reuse: luminance
            for (size_t p = 0; p < (size_t)w * h; p++)
                lum[p] = 0.2126f * lin[p * 3] + 0.7152f * lin[p * 3 + 1] + 0.0722f * lin[p * 3 + 2];
            float* sorted = malloc(sizeof(float) * (size_t)w * h / 16 + 16);
            int ns = 0;
            for (size_t p = 0; sorted && p < (size_t)w * h; p += 16) sorted[ns++] = lum[p];
            if (sorted && ns > 10) {
                qsort(sorted, (size_t)ns, sizeof(float), flt_cmp);
                float hi = sorted[ns - 1 - ns / 50];
                blk[ng] = sorted[ns / 200];
                double acc[3] = { 0, 0, 0 };
                int na = 0;
                for (size_t p = 0; p < (size_t)w * h; p += 4) {
                    if (lum[p] < hi || lum[p] > 0.98f) continue;
                    for (int k = 0; k < 3; k++) acc[k] += lin[p * 3 + k];
                    na++;
                }
                double l = 0.2126 * acc[0] + 0.7152 * acc[1] + 0.0722 * acc[2];
                for (int k = 0; k < 3; k++) wh[k][ng] = na && l > 0 ? (float)(acc[k] / l) : 1.0f;
            } else {
                blk[ng] = 0;
                for (int k = 0; k < 3; k++) wh[k][ng] = 1;
            }
            free(sorted);
            free(gray);
        }
        clip_linear_release(c, lin);
        ng++;
        task_step(0.3f * (float)(i + 1) / (float)nfr);
    }
    if (ng) {
        for (int k = 0; k < 3; k++) look.grain[k] = median_of(gs[k], ng), look.white[k] = median_of(wh[k], ng);
        look.grain_size = median_of(gsize, ng);
        look.blur_px = median_of(bl, ng);
        look.black_level = median_of(blk, ng);
    }
    // The light: needs the solved camera and shadow catchers to sample
    char found[192] = "";
    Soup sp = *sp_in;
    // also the visible non-catcher meshes count as occluders only when the user made them from the footage: no
    vec3 sun = v3(0, 0, 0);
    float conf = 0, lit_l = 0, shd_l = 0, cosd = 1;
    if (sp.nt > 0) {
        RetopoSurface surf;
        memset(&surf, 0, sizeof surf);
        if (retopo_surface_build_raw(&surf, sp.v, (uint32_t)sp.nv, (const uint32_t(*)[3])sp.t, (uint32_t)sp.nt)) {
            int cap = nfr * 96 * 54;
            vec3* pts = malloc(sizeof(vec3) * (size_t)cap);
            vec3* nrm = malloc(sizeof(vec3) * (size_t)cap);
            float* lum = malloc(sizeof(float) * (size_t)cap);
            bool* shadow = malloc(sizeof(bool) * (size_t)cap);
            int n = 0;
            for (int i = 0; pts && nrm && lum && shadow && i < nfr; i++) {
                mat4 W;
                if (!track_camera_world(c, (float)frames[i], &W)) continue;
                int w, h;
                const float* lin = clip_linear_acquire(c, frames[i], &w, &h);
                if (!lin) continue;
                float f = clip_focal_px(c), cx, cy;
                clip_principal(c, &cx, &cy);
                vec3 o = v3(W.m[12], W.m[13], W.m[14]);
                for (int gy = 0; gy < 54; gy++)
                    for (int gx = 0; gx < 96; gx++) {
                        float px = ((float)gx + 0.5f) * (float)w / 96.0f, py = ((float)gy + 0.5f) * (float)h / 54.0f;
                        float xn, yn;
                        clip_undistort(&c->camera, f, cx, cy, px, py, &xn, &yn);
                        vec3 d = v3_norm(mat4_mul_dir(W, v3(xn, -yn, -1)));
                        vec3 hit, hn;
                        uint32_t tri;
                        if (retopo_surface_ray(&surf, o, d, &hit, &hn, &tri) < 0) continue;
                        if (v3_dot(hn, d) > 0) hn = v3_scale(hn, -1);
                        const float* p = lin + ((size_t)(int)py * w + (int)px) * 3;
                        float l = 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2];
                        if (l <= 0.002f || l >= 0.97f || n >= cap) continue;
                        pts[n] = hit, nrm[n] = hn, lum[n] = l;
                        n++;
                    }
                clip_linear_release(c, lin);
            }
            if (n >= 40) {
                // two clusters of log luminance (k-means)
                float lo = FLT_MAX, hi = -FLT_MAX;
                for (int i = 0; i < n; i++) lo = fminf(lo, logf(lum[i])), hi = fmaxf(hi, logf(lum[i]));
                float m0 = lo, m1 = hi;
                for (int it = 0; it < 20; it++) {
                    double s0 = 0, s1 = 0;
                    int c0 = 0, c1 = 0;
                    for (int i = 0; i < n; i++) {
                        float ll = logf(lum[i]);
                        if (fabsf(ll - m0) < fabsf(ll - m1)) s0 += ll, c0++;
                        else s1 += ll, c1++;
                    }
                    if (c0) m0 = (float)(s0 / c0);
                    if (c1) m1 = (float)(s1 / c1);
                }
                int ns = 0;
                for (int i = 0; i < n; i++) {
                    float ll = logf(lum[i]);
                    shadow[i] = fabsf(ll - m0) < fabsf(ll - m1);
                    ns += shadow[i];
                }
                bool contrast = m1 - m0 > logf(1.4f) && ns > n / 25 && ns < n - n / 25;
                if (contrast) {
                    conf = look_sun_vote(pts, nrm, shadow, n, sp.v, sp.nv, (const uint32_t(*)[3])sp.t, sp.nt, &sun);
                    float base = (float)(ns > n - ns ? ns : n - ns) / (float)n;
                    conf = base < 1 ? fmaxf(0.0f, (conf - base) / (1 - base)) : 0;
                    lit_l = expf(m1), shd_l = expf(m0);
                    // mean cosine of the lit points to the sun
                    double cs = 0;
                    int cn = 0;
                    for (int i = 0; i < n; i++)
                        if (!shadow[i]) cs += fmax(0.05, v3_dot(nrm[i], sun)), cn++;
                    cosd = cn ? (float)(cs / cn) : 1;
                } else {
                    // no shadows: the sky only (the brightness of the surfaces)
                    double a = 0;
                    for (int i = 0; i < n; i++) a += lum[i];
                    shd_l = (float)(a / n);
                }
            }
            free(pts), free(nrm), free(lum), free(shadow);
        }
        retopo_surface_free(&surf);
    }
    task_step(0.7f);
    float albedo = ls.ground_albedo > 0.01f ? ls.ground_albedo : 0.25f;
    if (conf > 0.15f && v3_len(sun) > 0.5f) {
        look.sun_dir = sun;
        look.sun_confidence = conf;
        look.sun_strength = (float)M_PI * fmaxf(0.0f, lit_l - shd_l) / (albedo * cosd);
        snprintf(found, sizeof found, TR("sol a %.0f° de altura (confiança %.0f%%)"),
                 asinf(fminf(1.0f, sun.z)) * 180.0f / (float)M_PI, conf * 100.0f);
    } else {
        snprintf(found, sizeof found, "%s", TR("sem sombras claras: só a luz do céu"));
    }
    float sky = shd_l > 0 ? shd_l / albedo : 0.5f;
    for (int k = 0; k < 3; k++) look.ambient[k] = sky * look.white[k];
    // The environment: the footage's pixels by direction, holes filled, scaled to the sky
    if (ls.hdri && ncam > 0) {
        int W = ls.hdri_width >= 64 ? ls.hdri_width : 512, H = W / 2;
        double* acc = calloc((size_t)W * H * 4, sizeof(double));
        if (acc) {
            for (int i = 0; i < nfr; i++) {
                if (track_cancelled(cancel)) break;
                mat4 M;
                if (!track_camera_world(c, (float)frames[i], &M)) continue;
                int w, h;
                const float* lin = clip_linear_acquire(c, frames[i], &w, &h);
                if (!lin) continue;
                float f = clip_focal_px(c), cx, cy;
                clip_principal(c, &cx, &cy);
                int step = w / 320 > 1 ? w / 320 : 1;
                for (int y = 0; y < h; y += step)
                    for (int x = 0; x < w; x += step) {
                        float xn, yn;
                        clip_undistort(&c->camera, f, cx, cy, x + 0.5f, y + 0.5f, &xn, &yn);
                        vec3 d = v3_norm(mat4_mul_dir(M, v3(xn, -yn, -1)));
                        // Cycles' equirectangular: u = -atan2(y, x) / 2pi + 0.5, v = atan2(z, hypot(x, y)) / pi + 0.5
                        float u = -atan2f(d.y, d.x) / (2.0f * (float)M_PI) + 0.5f;
                        float v = atan2f(d.z, hypotf(d.x, d.y)) / (float)M_PI + 0.5f;
                        int ix = (int)(u * W) % W, iy = (int)((1 - v) * H);
                        if (iy < 0) iy = 0;
                        if (iy >= H) iy = H - 1;
                        const float* p = lin + ((size_t)y * w + x) * 3;
                        double* a = acc + ((size_t)iy * W + ix) * 4;
                        a[0] += p[0], a[1] += p[1], a[2] += p[2], a[3] += 1;
                    }
                clip_linear_release(c, lin);
            }
            // push-pull: fill the empty texels from coarser averages
            float* img = malloc(sizeof(float) * 4 * (size_t)W * H);
            if (img) {
                for (size_t p = 0; p < (size_t)W * H; p++) {
                    double n = acc[p * 4 + 3];
                    for (int k = 0; k < 3; k++) img[p * 4 + k] = n > 0 ? (float)(acc[p * 4 + k] / n) : 0;
                    img[p * 4 + 3] = n > 0 ? 1.0f : 0.0f;
                }
                for (int level = 1; level < 9; level++) {
                    int sc = 1 << level;
                    int lw = (W + sc - 1) / sc, lh = (H + sc - 1) / sc;
                    for (int by = 0; by < lh; by++)
                        for (int bx = 0; bx < lw; bx++) {
                            double sum[3] = { 0, 0, 0 };
                            int cnt = 0;
                            for (int y = by * sc; y < (by + 1) * sc && y < H; y++)
                                for (int x = bx * sc; x < (bx + 1) * sc && x < W; x++) {
                                    float* q = img + ((size_t)y * W + x) * 4;
                                    if (q[3] < 0.5f) continue;
                                    sum[0] += q[0], sum[1] += q[1], sum[2] += q[2];
                                    cnt++;
                                }
                            if (!cnt) continue;
                            for (int y = by * sc; y < (by + 1) * sc && y < H; y++)
                                for (int x = bx * sc; x < (bx + 1) * sc && x < W; x++) {
                                    float* q = img + ((size_t)y * W + x) * 4;
                                    if (q[3] > 0.25f) continue;
                                    q[0] = (float)(sum[0] / cnt), q[1] = (float)(sum[1] / cnt), q[2] = (float)(sum[2] / cnt);
                                    q[3] = 0.4f; // filled (still counted as data at the next level)
                                }
                        }
                }
                // sky scale: the upper half's mean radiance becomes the ambient
                double up = 0;
                int nup = 0;
                for (int y = 0; y < H / 2; y++)
                    for (int x = 0; x < W; x++) {
                        float* q = img + ((size_t)y * W + x) * 4;
                        up += 0.2126 * q[0] + 0.7152 * q[1] + 0.0722 * q[2];
                        nup++;
                    }
                float scale = nup && up > 0 ? (float)(sky / (up / nup)) : 1.0f;
                for (size_t p = 0; p < (size_t)W * H; p++) {
                    for (int k = 0; k < 3; k++) img[p * 4 + k] *= scale;
                    img[p * 4 + 3] = 1;
                }
                char dir[TL_CLIP_PATH_LEN];
                if (ls.hdri_dir[0]) snprintf(dir, sizeof dir, "%s", ls.hdri_dir);
                else {
                    const char* tmp = getenv("TEMP");
                    snprintf(dir, sizeof dir, "%s", tmp ? tmp : ".");
                }
                char path[TL_CLIP_PATH_LEN];
                snprintf(path, sizeof path, "%s/tlender_tracking_%s.hdr", dir, c->name);
                for (char* q = path + strlen(dir) + 1; *q; q++)
                    if (*q == ' ' || *q == ':' || *q == '\\' || *q == '/') *q = '_';
                if (hdr_write_radiance(path, img, W, H)) snprintf(look.hdri_path, sizeof look.hdri_path, "%s", path);
                free(img);
            }
            free(acc);
        }
    }
    look.valid = true;
    c->look = look;
    c->revision++;
    if (msg)
        snprintf(msg, msg_cap, TR("Luz: %s; grão %.3f, desfoque %.2f px."), found,
                 (look.grain[0] + look.grain[1] + look.grain[2]) / 3.0f, look.blur_px);
    task_step(1.0f);
    return true;
}

bool track_estimate_look(Scene* s, int clip_index, const LookSettings* set, volatile int* cancel, char* msg,
                         size_t msg_cap) {
    TrackingData* td = s->tracking;
    if (!td || clip_index < 0 || clip_index >= td->clip_count) return false;
    MovieClip* c = &td->clips[clip_index];
    Soup sp;
    memset(&sp, 0, sizeof sp);
    for (int i = 0; c->objects[0].cam_count && i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type == OBJ_MESH && o->is_shadow_catcher && o->visible)
            soup_add_mesh(&sp, object_eval_mesh(s, o), object_matrix(o));
    }
    bool ok = estimate_look(c, set, &sp, cancel, msg, msg_cap);
    free(sp.v), free(sp.t);
    return ok;
}

bool track_estimate_look_meshes(MovieClip* c, const LookSettings* set, const Mesh* const* meshes, int n,
                                volatile int* cancel, char* msg, size_t msg_cap) {
    Soup sp;
    memset(&sp, 0, sizeof sp);
    for (int i = 0; c->objects[0].cam_count && i < n; i++) soup_add_mesh(&sp, meshes[i], mat4_identity());
    bool ok = estimate_look(c, set, &sp, cancel, msg, msg_cap);
    free(sp.v), free(sp.t);
    return ok;
}

bool track_apply_light(Scene* s, int clip_index) {
    TrackingData* td = s->tracking;
    if (!td || clip_index < 0 || clip_index >= td->clip_count) return false;
    MovieClip* c = &td->clips[clip_index];
    const ClipLook* L = &c->look;
    if (!L->valid) return false;
    s->render.view_transform = VIEW_STANDARD; // the plate is display-referred sRGB
    s->render.exposure = 0;
    // The sun
    if (L->sun_strength > 0 && v3_len(L->sun_dir) > 0.5f) {
        int li = -1;
        for (int i = 0; i < s->object_count; i++)
            if (s->objects[i].type == OBJ_LIGHT && strcmp(s->objects[i].name, TR("Sol do tracking")) == 0) li = i;
        if (li < 0) {
            li = scene_add_light_type(s, v3(0, 0, 5), LIGHT_SUN);
            if (li >= 0) scene_rename_object(s, li, TR("Sol do tracking"));
        }
        if (li >= 0) {
            Object* o = &s->objects[li];
            o->light_type = LIGHT_SUN;
            o->light_power_w = L->sun_strength;
            for (int k = 0; k < 3; k++) o->light_color[k] = L->white[k] / fmaxf(fmaxf(L->white[0], L->white[1]), L->white[2]);
            o->light_angle = 0.0262f; // 1.5 degrees: a slightly soft sun
            float q[4];
            quat_between(v3(0, 0, 1), v3_norm(L->sun_dir), q); // a sun shines along its -Z
            o->rot = mat4_to_euler_xyz(mat4_from_quat(q));
        }
    }
    // The World: the HDRI when there is one, else the sky color
    if (world_ensure_tree(&s->world, &s->render)) {
        NodeTree* t = s->world.tree;
        int bg = world_background_node(t);
        if (bg >= 0) {
            if (L->hdri_path[0]) {
                int env = -1;
                for (int i = 0; i < t->node_count; i++)
                    if (t->nodes[i].type == NODE_TEX_ENVIRONMENT) env = i;
                if (env < 0) env = nodetree_add_node(t, NODE_TEX_ENVIRONMENT, t->nodes[bg].x - 260, t->nodes[bg].y);
                if (env >= 0) {
                    snprintf(t->nodes[env].image, sizeof t->nodes[env].image, "%s", L->hdri_path);
                    nodetree_link(t, env, 0, bg, 0);
                }
                t->nodes[bg].in[1][0] = 1.0f;
            } else {
                for (int k = 0; k < 3; k++) t->nodes[bg].in[0][k] = L->ambient[k];
                t->nodes[bg].in[1][0] = 1.0f;
            }
        }
    }
    return true;
}

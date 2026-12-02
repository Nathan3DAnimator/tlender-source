// The key's PBR maps (key_pbr.h).
#include "key_pbr.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "imageout.h"
#include "mocap_models.h"
#include "nn_runtime.h"
#include "platform.h"

void key_pbr_params_default(KeyPbrParams* p) {
    memset(p, 0, sizeof *p);
    p->normal_engine = KPBR_AUTO;
    p->material_engine = KPBR_AUTO;
    p->normal_hq = true;
    p->moge_tokens = 0;
    p->marigold_steps = 0;
    p->marigold_side = 0;
    p->roughness = 0.6f;
    p->metallic = 0.0f;
    p->detail = 0.0f;
}

bool key_pbr_maps_alloc(KeyPbrMaps* m, int w, int h) {
    memset(m, 0, sizeof *m);
    size_t n = (size_t)w * h;
    m->w = w, m->h = h;
    m->albedo = malloc(sizeof(float) * n * 3);
    m->normal = malloc(sizeof(float) * n * 3);
    m->rough = malloc(sizeof(float) * n);
    m->metal = malloc(sizeof(float) * n);
    m->alpha = malloc(sizeof(float) * n);
    if (!m->albedo || !m->normal || !m->rough || !m->metal || !m->alpha) {
        key_pbr_maps_free(m);
        return false;
    }
    return true;
}

void key_pbr_maps_free(KeyPbrMaps* m) {
    if (!m) return;
    free(m->albedo), free(m->normal), free(m->rough), free(m->metal), free(m->alpha);
    memset(m, 0, sizeof *m);
}

const char* key_pbr_map_name(int map) {
    static const char* const k[KPBR_MAP_COUNT] = { "albedo", "normal", "roughness", "metallic" };
    return map >= 0 && map < KPBR_MAP_COUNT ? k[map] : "";
}

static inline float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
static inline float srgb_to_lin(float c) {
    c = clamp01(c);
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}
static inline float lin_to_srgb(float c) {
    c = clamp01(c);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}
static inline float lum(const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }
static void normalize3(float* n) {
    float l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (l > 1e-12f) n[0] /= l, n[1] /= l, n[2] /= l;
    else n[0] = n[1] = 0, n[2] = 1;
}

// --- Resampling (rows in either order: the same on both sides) --------------------------------------------------------

// Bilinear (half-pixel centers, as align_corners false) of a c-channel image.
static void resize_bilinear(const float* in, int iw, int ih, int c, float* out, int ow, int oh) {
    float sx = (float)iw / (float)ow, sy = (float)ih / (float)oh;
    for (int y = 0; y < oh; y++) {
        float fy = ((float)y + 0.5f) * sy - 0.5f;
        if (fy < 0) fy = 0;
        int y0 = (int)fy;
        if (y0 > ih - 1) y0 = ih - 1;
        int y1 = y0 + 1 < ih ? y0 + 1 : y0;
        float ay = fy - (float)y0;
        if (ay > 1) ay = 1;
        for (int x = 0; x < ow; x++) {
            float fx = ((float)x + 0.5f) * sx - 0.5f;
            if (fx < 0) fx = 0;
            int x0 = (int)fx;
            if (x0 > iw - 1) x0 = iw - 1;
            int x1 = x0 + 1 < iw ? x0 + 1 : x0;
            float ax = fx - (float)x0;
            if (ax > 1) ax = 1;
            for (int k = 0; k < c; k++) {
                float a = in[((size_t)y0 * iw + x0) * c + k] * (1 - ax) + in[((size_t)y0 * iw + x1) * c + k] * ax;
                float b = in[((size_t)y1 * iw + x0) * c + k] * (1 - ax) + in[((size_t)y1 * iw + x1) * c + k] * ax;
                out[((size_t)y * ow + x) * c + k] = a + (b - a) * ay;
            }
        }
    }
}

// One axis of the antialiased bilinear resize (PyTorch's interpolate(antialias=True), PIL's triangle filter): n_in ->
// n_out samples spaced `stride` floats apart, `count` lines spaced `line` floats apart.
static void aa_axis(const float* in, float* out, int n_in, int n_out, int count, size_t stride_in, size_t line_in,
                    size_t stride_out, size_t line_out) {
    double scale = (double)n_in / (double)n_out;
    double support = scale > 1.0 ? scale : 1.0; // the triangle's radius in input samples
    double inv = scale > 1.0 ? 1.0 / scale : 1.0;
    int taps = (int)ceil(support) * 2 + 2;
    double* w = malloc(sizeof(double) * (size_t)taps);
    if (!w) return;
    for (int o = 0; o < n_out; o++) {
        double center = scale * ((double)o + 0.5);
        int lo = (int)(center - support + 0.5), hi = (int)(center + support + 0.5);
        if (lo < 0) lo = 0;
        if (hi > n_in) hi = n_in;
        double tot = 0;
        int nt = 0;
        for (int j = lo; j < hi && nt < taps; j++, nt++) {
            double x = ((double)j - center + 0.5) * inv;
            double v = 1.0 - fabs(x);
            w[nt] = v > 0 ? v : 0;
            tot += w[nt];
        }
        for (int l = 0; l < count; l++) {
            double acc = 0;
            for (int t = 0; t < nt; t++) acc += w[t] * in[(size_t)l * line_in + (size_t)(lo + t) * stride_in];
            out[(size_t)l * line_out + (size_t)o * stride_out] = (float)(tot > 0 ? acc / tot : 0);
        }
    }
    free(w);
}

// Antialiased bilinear of a planar c-channel image (c planes of iw x ih).
static bool resize_aa_planar(const float* in, int iw, int ih, int c, float* out, int ow, int oh) {
    float* tmp = malloc(sizeof(float) * (size_t)ow * ih * c);
    if (!tmp) return false;
    for (int k = 0; k < c; k++) {
        aa_axis(in + (size_t)k * iw * ih, tmp + (size_t)k * ow * ih, iw, ow, ih, 1, (size_t)iw, 1, (size_t)ow);
        aa_axis(tmp + (size_t)k * ow * ih, out + (size_t)k * ow * oh, ih, oh, ow, (size_t)ow, 1, (size_t)ow, 1);
    }
    free(tmp);
    return true;
}

// --- Own normals: the silhouette inflated -----------------------------------------------------------------------------

// Gauss-Seidel sweeps of lap(u) = -4 (in full-resolution pixels; `s` the grid's pixel size in them) inside `in`.
static void poisson_sweeps(float* u, const uint8_t* in, int w, int h, float s, int sweeps) {
    float rhs = 4.0f * s * s;
    for (int it = 0; it < sweeps; it++)
        for (int par = 0; par < 2; par++) // red-black: the neighbors of one color are all of the other
            for (int y = 0; y < h; y++)
                for (int x = (y + par) & 1; x < w; x += 2) {
                    size_t i = (size_t)y * w + x;
                    if (!in[i]) continue;
                    float a = x > 0 ? u[i - 1] : 0, b = x + 1 < w ? u[i + 1] : 0;
                    float c = y > 0 ? u[i - w] : 0, d = y + 1 < h ? u[i + w] : 0;
                    float v = (a + b + c + d + rhs) * 0.25f;
                    u[i] += 1.8f * (v - u[i]); // successive over-relaxation
                    if (u[i] < 0) u[i] = 0;
                }
}

// u of the inflation on a grid of w x h (pixel size s) from the domain `in`, coarse to fine.
static bool poisson_solve(const uint8_t* in, int w, int h, float s, float* u, int depth) {
    int cw = (w + 1) / 2, ch = (h + 1) / 2;
    memset(u, 0, sizeof(float) * (size_t)w * h);
    if (depth < 8 && cw >= 8 && ch >= 8) {
        uint8_t* cin = calloc((size_t)cw * ch, 1);
        float* cu = malloc(sizeof(float) * (size_t)cw * ch);
        if (!cin || !cu) {
            free(cin), free(cu);
            return false;
        }
        for (int y = 0; y < ch; y++) // a coarse cell is inside when most of its fine cells are
            for (int x = 0; x < cw; x++) {
                int n = 0, t = 0;
                for (int dy = 0; dy < 2; dy++)
                    for (int dx = 0; dx < 2; dx++) {
                        int fx = 2 * x + dx, fy = 2 * y + dy;
                        if (fx < w && fy < h) t++, n += in[(size_t)fy * w + fx] != 0;
                    }
                cin[(size_t)y * cw + x] = n * 2 >= t;
            }
        bool ok = poisson_solve(cin, cw, ch, s * 2.0f, cu, depth + 1);
        for (int y = 0; ok && y < h; y++)
            for (int x = 0; x < w; x++) {
                size_t i = (size_t)y * w + x;
                if (!in[i]) continue;
                float fx = ((float)x + 0.5f) * 0.5f - 0.5f, fy = ((float)y + 0.5f) * 0.5f - 0.5f;
                if (fx < 0) fx = 0;
                if (fy < 0) fy = 0;
                int x0 = (int)fx, y0 = (int)fy;
                if (x0 > cw - 1) x0 = cw - 1;
                if (y0 > ch - 1) y0 = ch - 1;
                int x1 = x0 + 1 < cw ? x0 + 1 : x0, y1 = y0 + 1 < ch ? y0 + 1 : y0;
                float ax = fx - (float)x0, ay = fy - (float)y0;
                float a = cu[(size_t)y0 * cw + x0] * (1 - ax) + cu[(size_t)y0 * cw + x1] * ax;
                float b = cu[(size_t)y1 * cw + x0] * (1 - ax) + cu[(size_t)y1 * cw + x1] * ax;
                u[i] = a + (b - a) * ay;
            }
        free(cin), free(cu);
        if (!ok) return false;
        poisson_sweeps(u, in, w, h, s, 40);
    } else {
        poisson_sweeps(u, in, w, h, s, 600);
    }
    return true;
}

// A separable box blur (radius r, 3 passes ~ a Gaussian) of a w x h plane, in place.
static void blur_plane(float* p, int w, int h, int r) {
    if (r < 1) return;
    int m = w > h ? w : h;
    float* line = malloc(sizeof(float) * (size_t)(m + 1));
    if (!line) return;
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < h; y++) {
            float* row = p + (size_t)y * w;
            line[0] = 0;
            for (int x = 0; x < w; x++) line[x + 1] = line[x] + row[x];
            for (int x = 0; x < w; x++) {
                int a = x - r < 0 ? 0 : x - r, b = x + r + 1 > w ? w : x + r + 1;
                row[x] = (line[b] - line[a]) / (float)(b - a);
            }
        }
        for (int x = 0; x < w; x++) {
            line[0] = 0;
            for (int y = 0; y < h; y++) line[y + 1] = line[y] + p[(size_t)y * w + x];
            for (int y = 0; y < h; y++) {
                int a = y - r < 0 ? 0 : y - r, b = y + r + 1 > h ? h : y + r + 1;
                p[(size_t)y * w + x] = (line[b] - line[a]) / (float)(b - a);
            }
        }
    }
    free(line);
}

bool key_pbr_normals_own(const RotoRGB* img, const float* alpha, float detail, float* normal) {
    int W = img->w, H = img->h;
    size_t n = (size_t)W * H;
    // the solve on a grid of at most 512 on the longer side
    int big = W > H ? W : H;
    float sc = big > 512 ? 512.0f / (float)big : 1.0f;
    int gw = (int)lrintf((float)W * sc), gh = (int)lrintf((float)H * sc);
    if (gw < 1) gw = 1;
    if (gh < 1) gh = 1;
    float* ga = malloc(sizeof(float) * (size_t)gw * gh);
    uint8_t* gin = malloc((size_t)gw * gh);
    float* gu = malloc(sizeof(float) * (size_t)gw * gh);
    float* hgt = malloc(sizeof(float) * n);
    if (!ga || !gin || !gu || !hgt) {
        free(ga), free(gin), free(gu), free(hgt);
        return false;
    }
    if (sc < 1.0f) {
        float* pl = malloc(sizeof(float) * n);
        if (pl) {
            memcpy(pl, alpha, sizeof(float) * n);
            resize_aa_planar(pl, W, H, 1, ga, gw, gh);
            free(pl);
        } else resize_bilinear(alpha, W, H, 1, ga, gw, gh);
    } else memcpy(ga, alpha, sizeof(float) * n);
    for (size_t i = 0; i < (size_t)gw * gh; i++) gin[i] = ga[i] > 0.5f;
    float s = (float)W / (float)gw; // the grid's pixel in full-resolution pixels
    bool ok = poisson_solve(gin, gw, gh, s, gu, 0);
    if (ok) {
        float* up = malloc(sizeof(float) * n);
        if (!up) ok = false;
        else {
            resize_bilinear(gu, gw, gh, 1, up, W, H);
            for (size_t i = 0; i < n; i++) hgt[i] = alpha[i] > 0.5f && up[i] > 0 ? sqrtf(up[i]) : 0.0f;
            free(up);
        }
    }
    free(ga), free(gin), free(gu);
    if (!ok) {
        free(hgt);
        return false;
    }
    // detail: the high frequencies of the image's log luminance as a bump (dark creases sink)
    float* hp = NULL;
    if (detail > 0) {
        hp = malloc(sizeof(float) * n);
        float* lo = malloc(sizeof(float) * n);
        if (hp && lo) {
            for (size_t i = 0; i < n; i++) {
                float c[3] = { srgb_to_lin(img->p[i * 3]), srgb_to_lin(img->p[i * 3 + 1]), srgb_to_lin(img->p[i * 3 + 2]) };
                hp[i] = logf(lum(c) + 0.02f);
            }
            memcpy(lo, hp, sizeof(float) * n);
            int r = (int)lrintf((float)big / 400.0f) + 1;
            blur_plane(lo, W, H, r);
            float k = detail * 6.0f * (float)r; // a log-luminance step of 0.1 tilts ~ detail * 30 degrees
            for (size_t i = 0; i < n; i++) hp[i] = (hp[i] - lo[i]) * k;
        } else free(hp), hp = NULL;
        free(lo);
    }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            float* o = &normal[i * 3];
            if (alpha[i] <= 0.5f) {
                o[0] = o[1] = 0, o[2] = 1;
                // just outside a hard edge: the normal of the edge itself
                continue;
            }
            int xl = x > 0 ? x - 1 : x, xr = x + 1 < W ? x + 1 : x, yd = y > 0 ? y - 1 : y, yu = y + 1 < H ? y + 1 : y;
            float gx = (hgt[(size_t)y * W + xr] - hgt[(size_t)y * W + xl]) / (float)(xr - xl > 0 ? xr - xl : 1);
            float gy = (hgt[(size_t)yu * W + x] - hgt[(size_t)yd * W + x]) / (float)(yu - yd > 0 ? yu - yd : 1);
            if (hp) {
                gx += (hp[(size_t)y * W + xr] - hp[(size_t)y * W + xl]) * 0.5f;
                gy += (hp[(size_t)yu * W + x] - hp[(size_t)yd * W + x]) * 0.5f;
            }
            o[0] = -gx, o[1] = -gy, o[2] = 1.0f; // y up: row 0 at the bottom
            normalize3(o);
        }
    free(hgt), free(hp);
    return true;
}

// --- The own light and albedo -----------------------------------------------------------------------------------------

bool key_pbr_light_fit(const RotoRGB* img, const float* alpha, const float* normal, float dir[3], float* ambient,
                       float* strength) {
    size_t n = (size_t)img->w * img->h;
    size_t cnt = 0;
    for (size_t i = 0; i < n; i++) cnt += alpha[i] > 0.9f;
    dir[0] = 0, dir[1] = 0, dir[2] = 1, *ambient = 0.2f, *strength = 0.8f;
    if (cnt < 16) return false;
    size_t step = cnt > 20000 ? cnt / 20000 : 1, m = 0;
    float* Y = malloc(sizeof(float) * (cnt / step + 2));
    float* N = malloc(sizeof(float) * 3 * (cnt / step + 2));
    if (!Y || !N) {
        free(Y), free(N);
        return false;
    }
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        if (alpha[i] <= 0.9f) continue;
        if (k++ % step) continue;
        float c[3] = { srgb_to_lin(img->p[i * 3]), srgb_to_lin(img->p[i * 3 + 1]), srgb_to_lin(img->p[i * 3 + 2]) };
        Y[m] = lum(c);
        memcpy(&N[m * 3], &normal[i * 3], sizeof(float) * 3);
        m++;
    }
    // the residual of the best ambient + strength for a direction (both >= 0)
    double best = 1e300;
    float bd[3] = { 0, 0, 1 }, ba = 0, bs = 0;
    for (int pass = 0; pass < 3; pass++) {
        int cand = pass == 0 ? 600 : 200;
        float cx = bd[0], cy = bd[1], cz = bd[2];
        float spread = pass == 0 ? 2.0f : (pass == 1 ? 0.25f : 0.06f);
        for (int c = 0; c < cand; c++) {
            float d[3];
            if (pass == 0) { // a Fibonacci sphere
                float zz = 1.0f - 2.0f * ((float)c + 0.5f) / (float)cand;
                float r = sqrtf(fmaxf(0.0f, 1.0f - zz * zz)), ph = (float)c * 2.39996323f;
                d[0] = r * cosf(ph), d[1] = r * sinf(ph), d[2] = zz;
            } else { // around the best one
                float zz = 1.0f - 2.0f * ((float)c + 0.5f) / (float)cand;
                float r = sqrtf(fmaxf(0.0f, 1.0f - zz * zz)), ph = (float)c * 2.39996323f;
                d[0] = cx + spread * r * cosf(ph), d[1] = cy + spread * r * sinf(ph), d[2] = cz + spread * zz;
                normalize3(d);
            }
            double sc = 0, scc = 0, sy = 0, scy = 0, syy = 0;
            for (size_t i = 0; i < m; i++) {
                float v = N[i * 3] * d[0] + N[i * 3 + 1] * d[1] + N[i * 3 + 2] * d[2];
                double cc = v > 0 ? v : 0;
                sc += cc, scc += cc * cc, sy += Y[i], scy += cc * Y[i], syy += (double)Y[i] * Y[i];
            }
            double M = (double)m, det = M * scc - sc * sc;
            double a, b;
            if (det > 1e-9 * M * M) {
                a = (scc * sy - sc * scy) / det;
                b = (M * scy - sc * sy) / det;
            } else a = sy / M, b = 0;
            if (b < 0) b = 0, a = sy / M;
            if (a < 0) a = 0, b = scc > 0 ? scy / scc : 0;
            double res = syy - 2 * a * sy - 2 * b * scy + a * a * M + 2 * a * b * sc + b * b * scc;
            if (res < best) best = res, bd[0] = d[0], bd[1] = d[1], bd[2] = d[2], ba = (float)a, bs = (float)b;
        }
    }
    free(Y), free(N);
    memcpy(dir, bd, sizeof bd);
    *ambient = ba, *strength = bs;
    return true;
}

static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : (x > y);
}

bool key_pbr_albedo_own(const RotoRGB* img, const float* alpha, const float* normal, const float dir[3], float ambient,
                        float strength, float* albedo) {
    size_t n = (size_t)img->w * img->h;
    float* S = malloc(sizeof(float) * n);
    if (!S) return false;
    size_t cnt = 0;
    float* vals = malloc(sizeof(float) * n);
    for (size_t i = 0; i < n; i++) {
        const float* nn = &normal[i * 3];
        float c = nn[0] * dir[0] + nn[1] * dir[1] + nn[2] * dir[2];
        S[i] = ambient + strength * (c > 0 ? c : 0);
        if (vals && alpha[i] > 0.9f) vals[cnt++] = S[i];
    }
    float top = ambient + strength;
    if (vals && cnt > 0) {
        qsort(vals, cnt, sizeof(float), cmp_float);
        top = vals[(size_t)((double)(cnt - 1) * 0.95)];
    }
    free(vals);
    if (top <= 1e-6f) top = 1.0f;
    float floor_s = 0.08f * top; // the darkest shading divided by: a pixel in the light's shadow stays dark, not black
    for (size_t i = 0; i < n; i++) {
        float* o = &albedo[i * 3];
        if (alpha[i] < 1.0f / 255.0f) {
            o[0] = o[1] = o[2] = 0;
            continue;
        }
        float sh = (S[i] > floor_s ? S[i] : floor_s) / top;
        for (int k = 0; k < 3; k++) o[k] = lin_to_srgb(srgb_to_lin(img->p[i * 3 + k]) / sh);
    }
    free(S);
    return true;
}

// --- The networks ------------------------------------------------------------------------------------------------------

typedef struct PbrNet {
    NnSession* sess;       // free shapes (the CPU, or the GPU when a fixed one cannot be made)
    NnSession* fixed;      // the GPU session for one input size
    int fw, fh;            // its size
    bool fixed_failed;     // no fixed session for that size (DirectML could not build it): the free one runs it
    bool dml;
    char path[1200], device[48], model[48], id[40];
} PbrNet;
static PbrNet* g_moge;
static PbrNet* g_mg[3]; // Marigold: encoder, UNet, decoder

static void net_close(PbrNet* n) {
    if (!n) return;
    nn_close(n->sess), nn_close(n->fixed);
    free(n);
}

void key_pbr_release_all(void) {
    net_close(g_moge);
    g_moge = NULL;
    for (int i = 0; i < 3; i++) net_close(g_mg[i]), g_mg[i] = NULL;
}

static bool want_gpu(void) {
    const char* env = getenv("TLENDER_NN_CPU");
    return !(env && env[0] == '1');
}

static PbrNet* net_open(const MocapModelInfo* m, const char* label, char* err, size_t cap) {
    if (!nn_runtime_load(NULL, err, cap)) return NULL;
    PbrNet* n = calloc(1, sizeof *n);
    if (!n) return NULL;
    mocap_model_path(m, NULL, n->path, sizeof n->path);
    snprintf(n->id, sizeof n->id, "%s", m->id);
    snprintf(n->model, sizeof n->model, "%s", label);
    bool gpu = want_gpu();
    n->sess = nn_open_file(n->path, gpu ? NN_DEVICE_GPU : NN_DEVICE_CPU, 0, err, cap);
    if (!n->sess && gpu) n->sess = nn_open_file(n->path, NN_DEVICE_CPU, 0, err, cap);
    if (!n->sess) {
        free(n);
        return NULL;
    }
    n->dml = nn_device(n->sess) == NN_DEVICE_GPU;
    snprintf(n->device, sizeof n->device, "%s", nn_device_name(n->sess));
    return n;
}

// Runs a network, on the GPU with a session of fixed size (`dims`: "name=v,..." of its free input dimensions) when it
// runs there; a GPU that fails falls back to the CPU for good.
static bool net_run(PbrNet* n, const char* dims, int fw, int fh, const NnTensor* in, int nin, NnOutput* out, int nout,
                    char* err, size_t cap) {
    NnSession* use = n->sess;
    if (n->dml && dims) {
        if (n->fw != fw || n->fh != fh) {
            nn_close(n->fixed), n->fixed = NULL;
            n->fixed_failed = false;
        }
        if (!n->fixed && !n->fixed_failed) {
            double t0 = tl_time_seconds();
            n->fixed = nn_open_fixed(n->path, NN_DEVICE_GPU, 0, dims, 0, err, cap);
            n->fw = fw, n->fh = fh;
            n->fixed_failed = n->fixed == NULL;
            if (getenv("TLENDER_PBR_DEBUG"))
                printf("[pbr] %s: sessão fixa %s (%s) em %.0f ms\n", n->model, dims, n->fixed ? "ok" : "falhou",
                       (tl_time_seconds() - t0) * 1000.0);
        }
        if (n->fixed) use = n->fixed;
    }
    bool ok = use && nn_run(use, in, nin, out, nout, err, cap);
    if (!ok && n->dml) {
        nn_close(n->sess), nn_close(n->fixed);
        n->fixed = NULL;
        n->dml = false;
        n->sess = nn_open_file(n->path, NN_DEVICE_CPU, 0, err, cap);
        if (n->sess) {
            snprintf(n->device, sizeof n->device, "%s", nn_device_name(n->sess));
            for (int i = 0; i < nout; i++)
                if (out[i].alloc && out[i].data) free(out[i].data), out[i].data = NULL;
            ok = nn_run(n->sess, in, nin, out, nout, err, cap);
        }
    }
    return ok;
}

static const MocapModelInfo* moge_model(bool hq) {
    const MocapModelInfo* b = mocap_model_find("pbr-moge2-vitb");
    const MocapModelInfo* s = mocap_model_find("pbr-moge2-vits");
#ifndef __ANDROID__
    if (hq && b && mocap_model_installed(b)) return b;
#else
    (void)hq, (void)b;
#endif
    if (s && mocap_model_installed(s)) return s;
    return NULL;
}

bool key_pbr_moge_available(bool hq, char* why, size_t cap) {
    if (!moge_model(hq)) {
        if (why) snprintf(why, cap, "%s", TR("MoGe-2 não instalado: baixe em Preferências > IA > Modelos do recorte (key)."));
        return false;
    }
    return nn_runtime_available(why, cap);
}

bool key_pbr_normals_moge(const RotoRGB* img, bool hq, int tokens, float* normal, char* model, size_t model_cap,
                          char* device, size_t device_cap, char* err, size_t err_cap) {
    const MocapModelInfo* m = moge_model(hq);
    if (!m) {
        key_pbr_moge_available(hq, err, err_cap);
        return false;
    }
    if (g_moge && strcmp(g_moge->id, m->id) != 0) net_close(g_moge), g_moge = NULL;
    if (!g_moge) g_moge = net_open(m, strcmp(m->id, "pbr-moge2-vitb") == 0 ? "MoGe-2 ViT-B" : "MoGe-2 ViT-S", err, err_cap);
    if (!g_moge) return false;
    int W = img->w, H = img->h;
    // the network's input: at most 1024 on the longer side (its own resolution is the tokens'; the head upsamples)
    int big = W > H ? W : H;
    float sc = big > 1024 ? 1024.0f / (float)big : 1.0f;
    int iw = (int)lrintf((float)W * sc), ih = (int)lrintf((float)H * sc);
    if (iw < 14) iw = 14;
    if (ih < 14) ih = 14;
    size_t ip = (size_t)iw * ih;
    float* planar = malloc(sizeof(float) * (size_t)W * H * 3);
    float* in = malloc(sizeof(float) * ip * 3);
    float* out = malloc(sizeof(float) * ip * 3);
    if (!planar || !in || !out) {
        free(planar), free(in), free(out);
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    for (int y = 0; y < H; y++) // planar RGB, top row first (the network's)
        for (int x = 0; x < W; x++)
            for (int k = 0; k < 3; k++)
                planar[(size_t)k * W * H + (size_t)y * W + x] = img->p[((size_t)(H - 1 - y) * W + x) * 3 + k];
    if (iw != W || ih != H) resize_aa_planar(planar, W, H, 3, in, iw, ih);
    else memcpy(in, planar, sizeof(float) * ip * 3);
    free(planar);
    int64_t nt = tokens > 0 ? tokens : 2500;
    if (nt < 1200) nt = 1200;
    if (nt > 3600) nt = 3600;
    NnTensor t[2] = { { "image", in, { 1, 3, ih, iw }, 4, NN_F32 }, { "num_tokens", &nt, { 0 }, 0, NN_I64 } };
    NnOutput o = { "normal", out, ip * 3, false, { 0 }, 0 };
    char dims[96];
    snprintf(dims, sizeof dims, "batch_size=1,height=%d,width=%d", ih, iw);
    bool ok = net_run(g_moge, dims, iw, ih, t, 2, &o, 1, err, err_cap);
    free(in);
    if (ok) {
        // OpenCV camera (x right, y down, z forward) -> x right, y up, z toward the camera; rows back to the bottom first
        float* full = out;
        float* up = NULL;
        if (iw != W || ih != H) {
            up = malloc(sizeof(float) * (size_t)W * H * 3);
            if (up) resize_bilinear(out, iw, ih, 3, up, W, H), full = up;
        }
        if (full == out && (iw != W || ih != H)) ok = false, snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        for (int y = 0; ok && y < H; y++)
            for (int x = 0; x < W; x++) {
                const float* s = &full[((size_t)y * W + x) * 3];
                float* d = &normal[((size_t)(H - 1 - y) * W + x) * 3];
                d[0] = s[0], d[1] = -s[1], d[2] = -s[2];
                normalize3(d);
            }
        free(up);
    }
    free(out);
    if (ok) {
        if (model) snprintf(model, model_cap, "%s", g_moge->model);
        if (device) snprintf(device, device_cap, "%s", g_moge->device);
    }
    return ok;
}

// --- Marigold ------------------------------------------------------------------------------------------------------

static const char* const k_mg_ids[3] = { "pbr-marigold-vae-enc", "pbr-marigold-unet", "pbr-marigold-vae-dec" };

bool key_pbr_marigold_available(char* why, size_t cap) {
#ifdef __ANDROID__
    if (why) snprintf(why, cap, "%s", TR("Marigold não roda no celular: usa o caminho próprio."));
    return false;
#else
    for (int i = 0; i < 3; i++) {
        const MocapModelInfo* m = mocap_model_find(k_mg_ids[i]);
        if (!m || !mocap_model_installed(m)) {
            if (why)
                snprintf(why, cap, "%s",
                         TR("Marigold não instalado: rode tools/fetch_marigold.ps1 e instale a pasta em Preferências > IA."));
            return false;
        }
    }
    return nn_runtime_available(why, cap);
#endif
}

// The DDIM schedule of Marigold v1-1: scaled-linear betas (0.00085 .. 0.012, 1000 steps) rescaled to a zero terminal SNR;
// alphas_cumprod into ac[1000].
static void marigold_schedule(double* ac) {
    double b0 = sqrt(0.00085), b1 = sqrt(0.012), prod = 1.0;
    double* abs_ = malloc(sizeof(double) * 1000);
    if (!abs_) {
        for (int i = 0; i < 1000; i++) ac[i] = 1.0 - (double)i / 1000.0;
        return;
    }
    for (int i = 0; i < 1000; i++) {
        double b = b0 + (b1 - b0) * (double)i / 999.0;
        prod *= 1.0 - b * b;
        abs_[i] = sqrt(prod);
    }
    double a0 = abs_[0], aT = abs_[999];
    for (int i = 0; i < 1000; i++) {
        double v = (abs_[i] - aT) * a0 / (a0 - aT);
        ac[i] = v * v;
    }
    free(abs_);
}

// A standard normal from a fixed seed (the latents' noise: the same maps for the same frame).
static uint64_t g_rng;
static double rng_u(void) {
    g_rng ^= g_rng << 13, g_rng ^= g_rng >> 7, g_rng ^= g_rng << 17;
    return ((double)(g_rng >> 11) + 0.5) / 9007199254740992.0;
}
static void gaussian_fill(float* p, size_t n, uint64_t seed) {
    g_rng = seed ? seed : 0x9E3779B97F4A7C15ull;
    for (size_t i = 0; i < n; i += 2) {
        double u = rng_u(), v = rng_u(), r = sqrt(-2.0 * log(u));
        p[i] = (float)(r * cos(6.283185307179586 * v));
        if (i + 1 < n) p[i + 1] = (float)(r * sin(6.283185307179586 * v));
    }
}

// The noise of the key's Marigold (tests: the reference gets the same): 1 x 8 x lh x lw.
void key_pbr_marigold_noise(float* p, int lw, int lh);
void key_pbr_marigold_noise(float* p, int lw, int lh) { gaussian_fill(p, (size_t)8 * lw * lh, 20261125ull); }

// The processing size for an image (diffusers' resize_to_max_edge: h * side // max, w * side // max).
void key_pbr_marigold_size(int w, int h, int side, int* pw, int* ph);
void key_pbr_marigold_size(int w, int h, int side, int* pw, int* ph) {
    int big = w > h ? w : h;
    *pw = (int)((long long)w * side / big), *ph = (int)((long long)h * side / big);
    if (*pw < 8) *pw = 8;
    if (*ph < 8) *ph = 8;
}

bool key_pbr_material_marigold(const RotoRGB* img, int steps, int side, float* albedo, float* rough, float* metal,
                               char* device, size_t device_cap, char* err, size_t err_cap) {
    if (!key_pbr_marigold_available(err, err_cap)) return false;
    static const char* const labels[3] = { "Marigold VAE enc", "Marigold UNet", "Marigold VAE dec" };
    for (int i = 0; i < 3; i++)
        if (!g_mg[i]) {
            g_mg[i] = net_open(mocap_model_find(k_mg_ids[i]), labels[i], err, err_cap);
            if (!g_mg[i]) return false;
        }
    if (steps <= 0) steps = 4;
    if (steps > 10) steps = 10;
    if (side <= 0) side = 768;
    side = (side + 7) / 8 * 8;
    int W = img->w, H = img->h, pw, ph;
    key_pbr_marigold_size(W, H, side, &pw, &ph);
    // padded (replicate, right and bottom) to 64: diffusers pads to the VAE's 8, but the exported UNet takes only
    // latents whose sides are multiples of 8 (its three 2x upsamplings were traced without the size-matching branch);
    // the extra rows are cut off with the rest of the padding (a 768 x 576 image is the same as diffusers')
    int PW = (pw + 63) / 64 * 64, PH = (ph + 63) / 64 * 64;
    int lw = PW / 8, lh = PH / 8;
    size_t P = (size_t)PW * PH, L = (size_t)lw * lh;
    float* planar = malloc(sizeof(float) * (size_t)W * H * 3);
    float* small = malloc(sizeof(float) * (size_t)pw * ph * 3);
    float* x = malloc(sizeof(float) * P * 3);
    float* lat = malloc(sizeof(float) * L * 4);
    float* z = malloc(sizeof(float) * L * 8);
    float* sample = malloc(sizeof(float) * L * 12);
    float* v = malloc(sizeof(float) * L * 8);
    float* dec = malloc(sizeof(float) * P * 3 * 2);
    bool ok = planar && small && x && lat && z && sample && v && dec;
    if (!ok) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
    if (ok) {
        for (int y = 0; y < H; y++)
            for (int xx = 0; xx < W; xx++)
                for (int k = 0; k < 3; k++)
                    planar[(size_t)k * W * H + (size_t)y * W + xx] = clamp01(img->p[((size_t)(H - 1 - y) * W + xx) * 3 + k]);
        ok = resize_aa_planar(planar, W, H, 3, small, pw, ph);
        for (int k = 0; ok && k < 3; k++)
            for (int y = 0; y < PH; y++)
                for (int xx = 0; xx < PW; xx++) {
                    int sy = y < ph ? y : ph - 1, sx = xx < pw ? xx : pw - 1;
                    x[(size_t)k * P + (size_t)y * PW + xx] = small[(size_t)k * pw * ph + (size_t)sy * pw + sx] * 2.0f - 1.0f;
                }
    }
    char dims[96];
    if (ok) {
        NnTensor t = { "image", x, { 1, 3, PH, PW }, 4, NN_F32 };
        NnOutput o = { "latent", lat, L * 4, false, { 0 }, 0 };
        snprintf(dims, sizeof dims, "height=%d,width=%d", PH, PW);
        ok = net_run(g_mg[0], dims, PW, PH, &t, 1, &o, 1, err, err_cap);
    }
    if (ok) {
        double ac[1000];
        marigold_schedule(ac);
        key_pbr_marigold_noise(z, lw, lh);
        int ratio = 1000 / steps;
        snprintf(dims, sizeof dims, "height=%d,width=%d", lh, lw);
        for (int s = 0; ok && s < steps; s++) {
            // trailing timesteps: round(1000 - s * 1000 / steps) - 1
            int t = (int)lround(1000.0 - (double)s * 1000.0 / (double)steps) - 1;
            int tp = t - ratio;
            memcpy(sample, lat, sizeof(float) * L * 4);
            memcpy(sample + L * 4, z, sizeof(float) * L * 8);
            float tf = (float)t;
            NnTensor in[2] = { { "sample", sample, { 1, 12, lh, lw }, 4, NN_F32 }, { "timestep", &tf, { 1 }, 1, NN_F32 } };
            NnOutput o = { "v", v, L * 8, false, { 0 }, 0 };
            ok = net_run(g_mg[1], dims, lw, lh, in, 2, &o, 1, err, err_cap);
            if (!ok) break;
            double a = ac[t], ap = tp >= 0 ? ac[tp] : ac[0];
            double sa = sqrt(a), s1a = sqrt(1.0 - a), sap = sqrt(ap), s1ap = sqrt(1.0 - ap);
            for (size_t i = 0; i < L * 8; i++) { // DDIM (eta 0) with a v-prediction
                double x0 = sa * z[i] - s1a * v[i];
                double eps = sa * v[i] + s1a * z[i];
                z[i] = (float)(sap * x0 + s1ap * eps);
            }
        }
    }
    for (int k = 0; ok && k < 2; k++) {
        NnTensor t = { "latent", z + L * 4 * k, { 1, 4, lh, lw }, 4, NN_F32 };
        NnOutput o = { "image", dec + P * 3 * k, P * 3, false, { 0 }, 0 };
        snprintf(dims, sizeof dims, "height=%d,width=%d", lh, lw);
        ok = net_run(g_mg[2], dims, lw, lh, &t, 1, &o, 1, err, err_cap);
    }
    if (ok) {
        // unpad, back to the image's size (bilinear, no antialias, as match_input_resolution), interleaved, bottom first
        float* crop = malloc(sizeof(float) * (size_t)pw * ph * 3);
        float* full = malloc(sizeof(float) * (size_t)W * H * 3);
        ok = crop && full;
        for (int k = 0; ok && k < 2; k++) {
            for (int y = 0; y < ph; y++)
                for (int xx = 0; xx < pw; xx++)
                    for (int c = 0; c < 3; c++)
                        crop[((size_t)y * pw + xx) * 3 + c] = dec[P * 3 * k + (size_t)c * P + (size_t)y * PW + xx];
            resize_bilinear(crop, pw, ph, 3, full, W, H);
            for (int y = 0; y < H; y++)
                for (int xx = 0; xx < W; xx++) {
                    const float* s = &full[((size_t)y * W + xx) * 3];
                    size_t d = (size_t)(H - 1 - y) * W + xx;
                    if (k == 0 && albedo)
                        for (int c = 0; c < 3; c++) albedo[d * 3 + c] = clamp01(s[c]);
                    if (k == 1) {
                        if (rough) rough[d] = clamp01(s[0]);
                        if (metal) metal[d] = clamp01(s[1]);
                    }
                }
        }
        if (!ok) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        free(crop), free(full);
    }
    if (ok && device) snprintf(device, device_cap, "%s", g_mg[1]->device);
    free(planar), free(small), free(x), free(lat), free(z), free(sample), free(v), free(dec);
    return ok;
}

// --- All of it -----------------------------------------------------------------------------------------------------------

bool key_pbr_compute(const RotoRGB* img, const float* alpha, const KeyPbrParams* p, KeyPbrMaps* out, KeyPbrReport* rep,
                     char* err, size_t err_cap) {
    KeyPbrParams def;
    if (!p) key_pbr_params_default(&def), p = &def;
    KeyPbrReport tmp;
    if (!rep) rep = &tmp;
    memset(rep, 0, sizeof *rep);
    char e2[256];
    if (!err) err = e2, err_cap = sizeof e2;
    err[0] = 0;
    int W = img->w, H = img->h;
    size_t n = (size_t)W * H;
    if (!key_pbr_maps_alloc(out, W, H)) {
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    memcpy(out->alpha, alpha, sizeof(float) * n);
    // normals
    double t0 = tl_time_seconds();
    bool done = false;
    if (p->normal_engine != KPBR_OWN) {
        char why[256] = "";
        if (key_pbr_moge_available(p->normal_hq, why, sizeof why) || p->normal_engine == KPBR_NETWORK) {
            done = key_pbr_normals_moge(img, p->normal_hq, p->moge_tokens, out->normal, rep->normal_model,
                                        sizeof rep->normal_model, rep->normal_device, sizeof rep->normal_device, why,
                                        sizeof why);
        }
        if (!done) {
            if (p->normal_engine == KPBR_NETWORK) {
                snprintf(err, err_cap, "%s", why);
                key_pbr_maps_free(out);
                return false;
            }
            snprintf(rep->why, sizeof rep->why, "%s", why);
        }
    }
    if (done) rep->normal_by = KPBR_NETWORK;
    else {
        if (!key_pbr_normals_own(img, alpha, p->detail, out->normal)) {
            snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
            key_pbr_maps_free(out);
            return false;
        }
        rep->normal_by = KPBR_OWN;
        snprintf(rep->normal_model, sizeof rep->normal_model, "%s", TR("próprio (silhueta)"));
        snprintf(rep->normal_device, sizeof rep->normal_device, "CPU");
    }
    rep->ms_normal = (tl_time_seconds() - t0) * 1000.0;
    // the light on those normals (also reported with the network's material: the scene's light can be matched to it)
    key_pbr_light_fit(img, alpha, out->normal, rep->light_dir, &rep->light_ambient, &rep->light_strength);
    // albedo, roughness, metallic
    t0 = tl_time_seconds();
    done = false;
    if (p->material_engine != KPBR_OWN) {
        char why[256] = "";
        if (key_pbr_marigold_available(why, sizeof why) || p->material_engine == KPBR_NETWORK)
            done = key_pbr_material_marigold(img, p->marigold_steps, p->marigold_side, out->albedo, out->rough, out->metal,
                                             rep->material_device, sizeof rep->material_device, why, sizeof why);
        if (!done) {
            if (p->material_engine == KPBR_NETWORK) {
                snprintf(err, err_cap, "%s", why);
                key_pbr_maps_free(out);
                return false;
            }
            if (!rep->why[0]) snprintf(rep->why, sizeof rep->why, "%s", why);
        }
    }
    if (done) {
        rep->material_by = KPBR_NETWORK;
        snprintf(rep->material_model, sizeof rep->material_model, "Marigold IID-appearance v1-1");
        if (!p->metal_from_network) // the constant (see KeyPbrParams.metal_from_network)
            for (size_t i = 0; i < n; i++) out->metal[i] = clamp01(p->metallic);
    } else {
        if (!key_pbr_albedo_own(img, alpha, out->normal, rep->light_dir, rep->light_ambient, rep->light_strength,
                                out->albedo)) {
            snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
            key_pbr_maps_free(out);
            return false;
        }
        for (size_t i = 0; i < n; i++) out->rough[i] = clamp01(p->roughness), out->metal[i] = clamp01(p->metallic);
        rep->material_by = KPBR_OWN;
        snprintf(rep->material_model, sizeof rep->material_model, "%s", TR("próprio (imagem ÷ sombreamento)"));
        snprintf(rep->material_device, sizeof rep->material_device, "CPU");
    }
    rep->ms_material = (tl_time_seconds() - t0) * 1000.0;
    // only inside the alpha
    for (size_t i = 0; i < n; i++) {
        if (alpha[i] >= 1.0f / 255.0f) continue;
        out->albedo[i * 3] = out->albedo[i * 3 + 1] = out->albedo[i * 3 + 2] = 0;
        out->normal[i * 3] = out->normal[i * 3 + 1] = 0, out->normal[i * 3 + 2] = 1;
        out->rough[i] = clamp01(p->roughness), out->metal[i] = clamp01(p->metallic);
    }
    return true;
}

// --- Measures ---------------------------------------------------------------------------------------------------------

double key_pbr_angular_error(const float* a, const float* b, const float* w, size_t n) {
    double s = 0, sw = 0;
    for (size_t i = 0; i < n; i++) {
        double wi = w ? w[i] : 1.0;
        if (wi <= 0) continue;
        double d = (double)a[i * 3] * b[i * 3] + (double)a[i * 3 + 1] * b[i * 3 + 1] + (double)a[i * 3 + 2] * b[i * 3 + 2];
        double la = sqrt((double)a[i * 3] * a[i * 3] + (double)a[i * 3 + 1] * a[i * 3 + 1] + (double)a[i * 3 + 2] * a[i * 3 + 2]);
        double lb = sqrt((double)b[i * 3] * b[i * 3] + (double)b[i * 3 + 1] * b[i * 3 + 1] + (double)b[i * 3 + 2] * b[i * 3 + 2]);
        if (la < 1e-9 || lb < 1e-9) continue;
        d /= la * lb;
        if (d > 1) d = 1;
        if (d < -1) d = -1;
        s += wi * acos(d) * 57.29577951308232, sw += wi;
    }
    return sw > 0 ? s / sw : 0;
}

double key_pbr_albedo_error(const float* a, const float* t, const float* w, size_t n) {
    double sat = 0, saa = 0, sw = 0;
    for (size_t i = 0; i < n; i++) {
        double wi = w ? w[i] : 1.0;
        if (wi <= 0) continue;
        for (int k = 0; k < 3; k++) {
            double x = srgb_to_lin(a[i * 3 + k]), y = srgb_to_lin(t[i * 3 + k]);
            sat += wi * x * y, saa += wi * x * x;
        }
        sw += wi;
    }
    double s = saa > 0 ? sat / saa : 1.0, e = 0;
    for (size_t i = 0; i < n; i++) {
        double wi = w ? w[i] : 1.0;
        if (wi <= 0) continue;
        for (int k = 0; k < 3; k++) {
            double d = s * srgb_to_lin(a[i * 3 + k]) - srgb_to_lin(t[i * 3 + k]);
            e += wi * d * d;
        }
    }
    return sw > 0 ? sqrt(e / (3.0 * sw)) : 0;
}

double key_pbr_scalar_error(const float* a, const float* t, const float* w, size_t n) {
    double s = 0, sw = 0;
    for (size_t i = 0; i < n; i++) {
        double wi = w ? w[i] : 1.0;
        if (wi <= 0) continue;
        s += wi * fabs((double)a[i] - t[i]), sw += wi;
    }
    return sw > 0 ? s / sw : 0;
}

// --- Files ----------------------------------------------------------------------------------------------------------------

bool key_pbr_write_maps(const char* prefix, const KeyPbrMaps* m, int format, char* err, size_t err_cap) {
    bool exr = format == IMF_OPEN_EXR;
    int W = m->w, H = m->h;
    size_t n = (size_t)W * H;
    float* rgb = malloc(sizeof(float) * n * 3);
    float* a = malloc(sizeof(float) * n);
    if (!rgb || !a) {
        free(rgb), free(a);
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    bool ok = true;
    for (int map = 0; ok && map < KPBR_MAP_COUNT; map++) {
        OutputSettings o;
        output_settings_default(&o);
        o.file_format = exr ? IMF_OPEN_EXR : IMF_PNG;
        o.color_mode = IMC_RGBA;
        o.color_depth = 16;
        output_settings_validate(&o);
        o.color_mode = map == KPBR_MAP_ALBEDO ? IMC_RGBA : IMC_RGB;
        for (int y = 0; y < H; y++) // top row first
            for (int x = 0; x < W; x++) {
                size_t s = (size_t)(H - 1 - y) * W + x, d = (size_t)y * W + x;
                float al = clamp01(m->alpha[s]);
                a[d] = map == KPBR_MAP_ALBEDO ? al : 1.0f;
                for (int k = 0; k < 3; k++) {
                    float v;
                    if (map == KPBR_MAP_ALBEDO) v = exr ? srgb_to_lin(m->albedo[s * 3 + k]) * al : clamp01(m->albedo[s * 3 + k]);
                    else if (map == KPBR_MAP_NORMAL) v = exr ? m->normal[s * 3 + k] : clamp01(m->normal[s * 3 + k] * 0.5f + 0.5f);
                    else v = clamp01(map == KPBR_MAP_ROUGH ? m->rough[s] : m->metal[s]);
                    rgb[d * 3 + k] = v;
                }
            }
        char path[1200];
        snprintf(path, sizeof path, "%s_%s.%s", prefix, key_pbr_map_name(map), exr ? "exr" : "png");
        OutImage im = { .w = W, .h = H, .linear = rgb, .display = rgb, .alpha = a, .layer = "ViewLayer" };
        ok = image_write(path, &im, &o, err, err_cap);
    }
    free(rgb), free(a);
    return ok;
}

// S15: the ocean (ocean.h). Tessendorf's FFT ocean over a periodic tile, a polar grid with LOD to the horizon, the wake
// of the liquid effectors that move at the sea's level and the hole of the liquid tanks in it.
//
// Published methods only: Tessendorf, "Simulating Ocean Water" (SIGGRAPH course 2001: the spectrum's random amplitudes,
// the dispersion, the choppy displacement, the Jacobian); Pierson & Moskowitz 1964 and Hasselmann et al. 1973 (JONSWAP)
// for the wind's spectra and their usual directional spreading; Kelvin's ship wake by stationary phase (the
// construction of the wave groups emitted at each past position: Lamb, "Hydrodynamics", and Lighthill's "Waves in
// Fluids"). The FFT is the radix-2 Cooley-Tukey algorithm.
#include "ocean.h"

#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "liquid_presets.h"
#include "liquid.h"
#include "material_presets.h"
#include "mesh.h"
#include "mesh_attr.h"
#include "modifier.h"
#include "modifier_types.h"
#include "physics.h"
#include "platform.h"
#include "render.h"
#include "scene.h"

#define OCEAN_DEFORM_KEY 0x4F4345414E000000ull // "OCEAN": this mesh is the ocean's
#define OCEAN_PI 3.14159265358979f

void ocean_settings_defaults(LiquidSettings* ls) {
    ls->ocean_spectrum = OCEAN_PIERSON_MOSKOWITZ;
    ls->ocean_resolution = 256;
    ls->ocean_size = 200.0f;
    ls->ocean_wind = 10.0f;
    ls->ocean_direction = 0.0f;
    ls->ocean_fetch = 100.0f;
    ls->ocean_depth = 200.0f;
    ls->ocean_choppiness = 1.0f;
    ls->ocean_amplitude = 1.0f;
    ls->ocean_small = 0.3f;
    ls->ocean_foam = 1.0f;
    ls->ocean_foam_coverage = 0.3f;
    ls->ocean_radius = 5000.0f;
    ls->ocean_rings = 320;
    ls->ocean_segments = 256;
    ls->ocean_follow_camera = true;
    ls->ocean_seed = 0;
    ls->ocean_loop = 0.0f;
    ls->ocean_wake = 0.25f;
    ls->ocean_wake_time = 12.0f;
}

const char* ocean_spectrum_name(int sp) {
    static const char* const N[OCEAN_SPECTRUM_COUNT] = { N_("Phillips"), N_("Pierson-Moskowitz"), N_("JONSWAP") };
    return sp >= 0 && sp < OCEAN_SPECTRUM_COUNT ? N[sp] : "?";
}

// ---------------------------------------------------------------------------------------------------------------------
// FFT (radix 2, in place, interleaved complex floats; the inverse without the 1/n: the amplitudes are per mode)
// ---------------------------------------------------------------------------------------------------------------------

static void fft1(float* a, int n, int stride) {
    // bit reversal
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float* p = a + 2 * (size_t)i * stride;
            float* q = a + 2 * (size_t)j * stride;
            float tr = p[0], ti = p[1];
            p[0] = q[0], p[1] = q[1], q[0] = tr, q[1] = ti;
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        double ang = 2.0 * 3.14159265358979323846 / (double)len; // +: the inverse transform
        float wr = (float)cos(ang), wi = (float)sin(ang);
        for (int i = 0; i < n; i += len) {
            float cr = 1.0f, ci = 0.0f;
            for (int k = 0; k < len / 2; k++) {
                float* u = a + 2 * (size_t)(i + k) * stride;
                float* v = a + 2 * (size_t)(i + k + len / 2) * stride;
                float vr = v[0] * cr - v[1] * ci, vi = v[0] * ci + v[1] * cr;
                v[0] = u[0] - vr, v[1] = u[1] - vi;
                u[0] += vr, u[1] += vi;
                float nr = cr * wr - ci * wi;
                ci = cr * wi + ci * wr, cr = nr;
            }
        }
    }
}

typedef struct FftJob {
    float* a[3];
    int n;
    bool cols;
} FftJob;

static void fft_rows(void* arg, int r) {
    FftJob* j = arg;
    for (int f = 0; f < 3; f++) {
        if (!j->a[f]) continue;
        if (j->cols) fft1(j->a[f] + 2 * (size_t)r, j->n, j->n);
        else fft1(j->a[f] + 2 * (size_t)r * j->n, j->n, 1);
    }
}

// The 2D inverse transform of up to three fields (rows, then columns; in parallel)
static void ifft2(float* a, float* b, float* c, int n) {
    FftJob j = { { a, b, c }, n, false };
    tl_parallel_for(n, fft_rows, &j);
    j.cols = true;
    tl_parallel_for(n, fft_rows, &j);
}

// ---------------------------------------------------------------------------------------------------------------------
// Spectrum
// ---------------------------------------------------------------------------------------------------------------------

static uint32_t o_hash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
static float o_rnd(uint32_t a, uint32_t b, uint32_t c) {
    uint32_t h = o_hash(a * 0x9E3779B1u ^ o_hash(b + 0x85EBCA77u * c));
    return ((float)(h >> 8) + 0.5f) * (1.0f / 16777216.0f);
}
// Two normal deviates (Box-Muller) for the mode (i, j) of the seed: the same mode at any resolution
static void gauss2(int seed, int i, int j, float* g0, float* g1) {
    uint32_t key = (uint32_t)(i * 7919 + j * 104729);
    float u1 = o_rnd((uint32_t)seed, key, 1), u2 = o_rnd((uint32_t)seed, key, 2);
    float r = sqrtf(-2.0f * logf(u1));
    *g0 = r * cosf(2.0f * OCEAN_PI * u2);
    *g1 = r * sinf(2.0f * OCEAN_PI * u2);
}

static double dispersion(double k, double g, double depth) {
    double kd = k * depth;
    return sqrt(g * k * (kd > 20.0 ? 1.0 : tanh(kd)));
}
static double dispersion_dk(double k, double g, double depth) {
    double w = dispersion(k, g, depth);
    if (w <= 0.0) return 0.0;
    double kd = k * depth;
    double th = kd > 20.0 ? 1.0 : tanh(kd), sech2 = kd > 20.0 ? 0.0 : 1.0 - th * th;
    return g * (th + kd * sech2) / (2.0 * w);
}

// The frequency spectrum S(w) (m^2 s) of the wind
static double spectrum_w(const LiquidSettings* ls, double w, double g) {
    if (w <= 1e-6) return 0.0;
    double U = ls->ocean_wind > 0.1f ? ls->ocean_wind : 0.1;
    if (ls->ocean_spectrum == OCEAN_JONSWAP) {
        double F = (ls->ocean_fetch > 0.1f ? ls->ocean_fetch : 0.1) * 1000.0; // km -> m
        double wp = 22.0 * pow(g * g / (U * F), 1.0 / 3.0);
        double alpha = 0.076 * pow(U * U / (F * g), 0.22);
        double sigma = w <= wp ? 0.07 : 0.09;
        double r = exp(-(w - wp) * (w - wp) / (2.0 * sigma * sigma * wp * wp));
        return alpha * g * g / pow(w, 5.0) * exp(-1.25 * pow(wp / w, 4.0)) * pow(3.3, r);
    }
    // Pierson-Moskowitz (also the energy the Phillips spectrum is scaled to)
    double w0 = g / U;
    return 8.1e-3 * g * g / pow(w, 5.0) * exp(-0.74 * pow(w0 / w, 4.0));
}

// The variance density per unit k-area E(kx, ky) (m^4) without the Phillips scale
static double spectrum_k(const LiquidSettings* ls, double kx, double ky, double g) {
    double k = sqrt(kx * kx + ky * ky);
    if (k < 1e-6) return 0.0;
    double dir = (double)ls->ocean_direction * 3.14159265358979 / 180.0;
    double wx = cos(dir), wy = sin(dir);
    double c = (kx * wx + ky * wy) / k; // cos of the angle to the wind
    if (c <= 0.0) return 0.0;           // waves go with the wind
    double small = ls->ocean_small;
    double damp = exp(-k * k * small * small);
    if (ls->ocean_spectrum == OCEAN_PHILLIPS) {
        double U = ls->ocean_wind > 0.1f ? ls->ocean_wind : 0.1;
        double L = U * U / g;
        return exp(-1.0 / (k * L * k * L)) / (k * k * k * k) * c * c * damp;
    }
    double depth = ls->ocean_depth > 0.1f ? ls->ocean_depth : 0.1;
    double w = dispersion(k, g, depth);
    double spread = 2.0 / 3.14159265358979 * c * c; // the integral over the half plane is 1
    return spectrum_w(ls, w, g) * dispersion_dk(k, g, depth) / k * spread * damp;
}

static uint64_t spectrum_key(const LiquidSettings* ls, float g) {
    float v[] = { (float)ls->ocean_spectrum, (float)ls->ocean_resolution, ls->ocean_size, ls->ocean_wind, ls->ocean_direction,
                  ls->ocean_fetch, ls->ocean_depth, ls->ocean_amplitude, ls->ocean_small, (float)ls->ocean_seed, ls->ocean_loop, g };
    uint64_t h = 1469598103934665603ull;
    const uint8_t* p = (const uint8_t*)v;
    for (size_t i = 0; i < sizeof v; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static int tile_n(const LiquidSettings* ls) {
    int r = ls->ocean_resolution, n = 16;
    while (n < r && n < 1024) n <<= 1;
    return n;
}

static bool tile_alloc(OceanTile* t, int n) {
    if (t->n == n && t->h) return true;
    ocean_tile_free(t);
    size_t nn = (size_t)n * n;
    t->n = n;
    t->h = malloc(nn * 4), t->dx = malloc(nn * 4), t->dy = malloc(nn * 4), t->jac = malloc(nn * 4), t->vz = malloc(nn * 4);
    t->h0 = malloc(nn * 8), t->omega = malloc(nn * 4);
    bool ok = t->h && t->dx && t->dy && t->jac && t->vz && t->h0 && t->omega;
    t->levels = 0;
    for (int l = 0; (n >> l) >= 1 && l < 16; l++) t->levels = l + 1;
    for (int l = 1; l < t->levels && ok; l++)
        for (int c = 0; c < 4; c++) ok = (t->mip[c][l] = malloc((size_t)(n >> l) * (n >> l) * 4)) != NULL;
    t->mip[0][0] = t->h, t->mip[1][0] = t->dx, t->mip[2][0] = t->dy, t->mip[3][0] = malloc(nn * 4);
    ok = ok && t->mip[3][0];
    t->key = 0;
    if (!ok) ocean_tile_free(t);
    return ok;
}

void ocean_tile_free(OceanTile* t) {
    for (int l = 1; l < 16; l++)
        for (int c = 0; c < 4; c++) free(t->mip[c][l]);
    free(t->mip[3][0]);
    free(t->h), free(t->dx), free(t->dy), free(t->jac), free(t->vz), free(t->h0), free(t->omega);
    memset(t, 0, sizeof *t);
}

// The modes' amplitudes h0(k) = (g0 + i g1) sqrt(E dk^2 / 4) and frequencies: the mode k and the mirror of -k both
// carry |h0|^2 (expected 2 x E dk^2 / 4), so the heights' variance is the spectrum's integral
static void tile_spectrum(OceanTile* t, const LiquidSettings* ls, float g) {
    int n = t->n;
    double L = ls->ocean_size > 1.0f ? ls->ocean_size : 1.0;
    double dk = 2.0 * 3.14159265358979 / L;
    double depth = ls->ocean_depth > 0.1f ? ls->ocean_depth : 0.1;
    double scale = 1.0;
    if (ls->ocean_spectrum == OCEAN_PHILLIPS) { // the same energy as Pierson-Moskowitz for this wind
        LiquidSettings pm = *ls;
        pm.ocean_spectrum = OCEAN_PIERSON_MOSKOWITZ;
        double sp = 0.0, sm = 0.0;
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n; i++) {
                double kx = (i < n / 2 ? i : i - n) * dk, ky = (j < n / 2 ? j : j - n) * dk;
                sp += spectrum_k(ls, kx, ky, g), sm += spectrum_k(&pm, kx, ky, g);
            }
        scale = sp > 0.0 ? sm / sp : 0.0;
    }
    double loop_w = ls->ocean_loop > 0.0f ? 2.0 * 3.14159265358979 / ls->ocean_loop : 0.0;
    float amp = ls->ocean_amplitude;
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++) {
            int fi = i < n / 2 ? i : i - n, fj = j < n / 2 ? j : j - n;
            double kx = fi * dk, ky = fj * dk, k = sqrt(kx * kx + ky * ky);
            double e = spectrum_k(ls, kx, ky, g) * scale;
            float g0, g1;
            gauss2(ls->ocean_seed, fi, fj, &g0, &g1);
            float a = (float)sqrt(e * dk * dk * 0.25) * amp;
            size_t id = (size_t)j * n + i;
            t->h0[2 * id] = g0 * a, t->h0[2 * id + 1] = g1 * a;
            double w = dispersion(k, g, depth);
            if (loop_w > 0.0) w = floor(w / loop_w) * loop_w; // the waves repeat every loop seconds
            t->omega[id] = (float)w;
        }
    t->size = (float)L;
}

typedef struct TileJob {
    OceanTile* t;
    const LiquidSettings* ls;
    float* f1;
    float* f2;
    float time;
} TileJob;

// The fields' spectra at the time: F1 = h + i dh/dt, F2 = Dx + i Dy (both of real fields: hermitian spectra)
static void tile_fields(void* arg, int j) {
    TileJob* jb = arg;
    OceanTile* t = jb->t;
    int n = t->n;
    double dk = 2.0 * 3.14159265358979 / t->size;
    float lam = jb->ls->ocean_choppiness;
    for (int i = 0; i < n; i++) {
        size_t id = (size_t)j * n + i;
        size_t mid = (size_t)((n - j) % n) * n + (size_t)((n - i) % n); // -k
        float w = t->omega[id];
        float c = cosf(w * jb->time), s = sinf(w * jb->time);
        float ar = t->h0[2 * id], ai = t->h0[2 * id + 1];
        float br = t->h0[2 * mid], bi = -t->h0[2 * mid + 1]; // conj(h0(-k))
        // h~ = h0 e^{-iwt} + conj(h0(-k)) e^{iwt}: each mode travels along its k (with the wind)
        float p_r = ar * c + ai * s, p_i = ai * c - ar * s;
        float q_r = br * c - bi * s, q_i = br * s + bi * c;
        float hr = p_r + q_r, hi = p_i + q_i;
        // dh~/dt = -i w (p - q)
        float dr = w * (p_i - q_i), di = -w * (p_r - q_r);
        jb->f1[2 * id] = hr - di, jb->f1[2 * id + 1] = hi + dr; // h + i dh
        int fi = i < n / 2 ? i : i - n, fj = j < n / 2 ? j : j - n;
        float kx = (float)(fi * dk), ky = (float)(fj * dk), k = sqrtf(kx * kx + ky * ky);
        if (k < 1e-6f || i == n / 2 || j == n / 2) { // the Nyquist row and column: no displacement (their -k is themselves)
            jb->f2[2 * id] = jb->f2[2 * id + 1] = 0.0f;
            continue;
        }
        // D~ = -i k/|k| h~ lambda; F2 = Dx~ + i Dy~
        float ux = kx / k * lam, uy = ky / k * lam;
        float dxr = ux * hi, dxi = -ux * hr; // -i ux h
        float dyr = uy * hi, dyi = -uy * hr;
        jb->f2[2 * id] = dxr - dyi, jb->f2[2 * id + 1] = dxi + dyr;
    }
}

typedef struct UnpackJob {
    OceanTile* t;
    const float* f1;
    const float* f2;
    float foam, coverage;
} UnpackJob;

static void tile_unpack(void* arg, int j) {
    UnpackJob* u = arg;
    OceanTile* t = u->t;
    int n = t->n;
    for (int i = 0; i < n; i++) {
        size_t id = (size_t)j * n + i;
        t->h[id] = u->f1[2 * id], t->vz[id] = u->f1[2 * id + 1];
        t->dx[id] = u->f2[2 * id], t->dy[id] = u->f2[2 * id + 1];
    }
}

static void tile_jacobian(void* arg, int j) {
    UnpackJob* u = arg;
    OceanTile* t = u->t;
    int n = t->n;
    float inv = (float)n / t->size * 0.5f; // central differences over 2 texels
    float thr = 0.5f + u->coverage;
    for (int i = 0; i < n; i++) {
        int ip = (i + 1) % n, im = (i + n - 1) % n, jp = (j + 1) % n, jm = (j + n - 1) % n;
        float dxx = (t->dx[(size_t)j * n + ip] - t->dx[(size_t)j * n + im]) * inv;
        float dyy = (t->dy[(size_t)jp * n + i] - t->dy[(size_t)jm * n + i]) * inv;
        float dxy = (t->dx[(size_t)jp * n + i] - t->dx[(size_t)jm * n + i]) * inv;
        float dyx = (t->dy[(size_t)j * n + ip] - t->dy[(size_t)j * n + im]) * inv;
        float jac = (1.0f + dxx) * (1.0f + dyy) - dxy * dyx;
        size_t id = (size_t)j * n + i;
        t->jac[id] = jac;
        float f = (thr - jac) / 0.5f;
        t->mip[3][0][id] = (f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f) * u->foam;
    }
}

bool ocean_tile_eval(OceanTile* t, const LiquidSettings* ls, float g, float time) {
    int n = tile_n(ls);
    if (!tile_alloc(t, n)) return false;
    uint64_t key = spectrum_key(ls, g);
    if (key != t->key) {
        tile_spectrum(t, ls, g);
        t->key = key;
    }
    size_t nn = (size_t)n * n;
    float* f1 = malloc(nn * 8);
    float* f2 = malloc(nn * 8);
    if (!f1 || !f2) {
        free(f1), free(f2);
        return false;
    }
    TileJob jb = { t, ls, f1, f2, time };
    tl_parallel_for(n, tile_fields, &jb);
    ifft2(f1, f2, NULL, n);
    UnpackJob u = { t, f1, f2, ls->ocean_foam, ls->ocean_foam_coverage };
    tl_parallel_for(n, tile_unpack, &u);
    tl_parallel_for(n, tile_jacobian, &u);
    free(f1), free(f2);
    t->time = time;
    // the mip chain: 2 x 2 averages (periodic sizes are powers of two)
    for (int l = 1; l < t->levels; l++) {
        int m = n >> l, pm = n >> (l - 1);
        for (int c = 0; c < 4; c++) {
            const float* src = t->mip[c][l - 1];
            float* dst = t->mip[c][l];
            for (int j = 0; j < m; j++)
                for (int i = 0; i < m; i++)
                    dst[(size_t)j * m + i] = 0.25f * (src[(size_t)(2 * j) * pm + 2 * i] + src[(size_t)(2 * j) * pm + 2 * i + 1] +
                                                      src[(size_t)(2 * j + 1) * pm + 2 * i] + src[(size_t)(2 * j + 1) * pm + 2 * i + 1]);
        }
    }
    return true;
}

void ocean_tile_sample(const OceanTile* t, int level, float x, float y, float out[4]) {
    if (level < 0) level = 0;
    if (level >= t->levels) level = t->levels - 1;
    int m = t->n >> level;
    float u = x / t->size * (float)m - 0.5f, v = y / t->size * (float)m - 0.5f;
    float fu = floorf(u), fv = floorf(v);
    float tx = u - fu, ty = v - fv;
    int i0 = ((int)fu % m + m) % m, j0 = ((int)fv % m + m) % m;
    int i1 = (i0 + 1) % m, j1 = (j0 + 1) % m;
    for (int c = 0; c < 4; c++) {
        const float* a = t->mip[c][level];
        float v00 = a[(size_t)j0 * m + i0], v10 = a[(size_t)j0 * m + i1], v01 = a[(size_t)j1 * m + i0], v11 = a[(size_t)j1 * m + i1];
        out[c] = (v00 * (1 - tx) + v10 * tx) * (1 - ty) + (v01 * (1 - tx) + v11 * tx) * ty;
    }
}

void ocean_tile_sample_lod(const OceanTile* t, float width, float x, float y, float out[4]) {
    float texel = t->size / (float)t->n;
    float lv = width > texel ? log2f(width / texel) : 0.0f;
    if (lv >= (float)(t->levels - 1)) {
        ocean_tile_sample(t, t->levels - 1, x, y, out);
        return;
    }
    int l0 = (int)lv;
    float f = lv - (float)l0;
    ocean_tile_sample(t, l0, x, y, out);
    if (f > 1e-3f) {
        float b[4];
        ocean_tile_sample(t, l0 + 1, x, y, b);
        for (int c = 0; c < 4; c++) out[c] += (b[c] - out[c]) * f;
    }
}

float ocean_tile_hs(const OceanTile* t) {
    size_t nn = (size_t)t->n * t->n;
    double s = 0.0, s2 = 0.0;
    for (size_t i = 0; i < nn; i++) s += t->h[i], s2 += (double)t->h[i] * t->h[i];
    double mean = s / (double)nn, var = s2 / (double)nn - mean * mean;
    return (float)(4.0 * sqrt(var > 0.0 ? var : 0.0));
}

float ocean_pm_hs(float wind, float g) { return 4.0f * sqrtf(8.1e-3f / (4.0f * 0.74f)) * wind * wind / g; }

// ---------------------------------------------------------------------------------------------------------------------
// The wake (Kelvin by stationary phase over the past positions; a band of turbulent foam)
// ---------------------------------------------------------------------------------------------------------------------

void ocean_wake_at(const OceanWakePath* p, float strength, float foam_life, float g, float x, float y, float* height, float* foam) {
    *height = 0.0f, *foam = 0.0f;
    if (!p || p->count < 3 || p->fps <= 0.0f) return;
    if (p->bounded && (x < p->lo[0] || y < p->lo[1] || x > p->hi[0] || y > p->hi[1])) return; // nothing of it reaches here
    float W = p->width > 0.05f ? p->width : 0.05f;
    float life = foam_life > 0.1f ? foam_life : 0.1f;
    float prev_s = 0.0f;
    bool have_prev = false;
    float hsum = 0.0f, fmax = 0.0f;
    for (int k = 0; k < p->count - 1; k++) {
        float a = (float)k / p->fps;
        vec3 x0 = p->pos[k];
        vec3 nb = p->pos[k > 0 ? k - 1 : 0], ol = p->pos[k + 1];
        float span = (float)((k > 0 ? k - 1 : 0) - (k + 1));
        float vx = (nb.x - ol.x) / (-span) * p->fps, vy = (nb.y - ol.y) / (-span) * p->fps;
        float U = sqrtf(vx * vx + vy * vy);
        // the foam band along the path (the segment k .. k+1)
        {
            float sx = ol.x - x0.x, sy = ol.y - x0.y, l2 = sx * sx + sy * sy;
            float tt = l2 > 1e-8f ? ((x - x0.x) * sx + (y - x0.y) * sy) / l2 : 0.0f;
            tt = tt < 0.0f ? 0.0f : tt > 1.0f ? 1.0f : tt;
            float dx = x - (x0.x + sx * tt), dy = y - (x0.y + sy * tt);
            float w = 0.6f * W + 0.25f * a;
            float f = expf(-(dx * dx + dy * dy) / (w * w)) * expf(-a / life) * fminf(1.0f, U / 2.0f);
            if (f > fmax) fmax = f;
        }
        if (U < 0.3f) {
            have_prev = false;
            continue;
        }
        float fx = vx / U, fy = vy / U; // forward
        // the ring of the waves emitted here a seconds ago: centre x0 + fwd U a / 4, radius U a / 4
        float R = U * a * 0.25f;
        float cx = x0.x + fx * R, cy = x0.y + fy * R;
        float rx = x - cx, ry = y - cy;
        float s = sqrtf(rx * rx + ry * ry) - R;
        if (have_prev && ((prev_s > 0.0f) != (s > 0.0f)) && k > 0) {
            // a stationary point between k-1 and k: the waves of that age, direction and phase reach this point
            float t = prev_s / (prev_s - s);
            float as = a - (1.0f - t) / p->fps;
            vec3 xp = p->pos[k - 1];
            float ex = xp.x + (x0.x - xp.x) * t, ey = xp.y + (x0.y - xp.y) * t;
            float Rs = U * as * 0.25f;
            float ccx = ex + fx * Rs, ccy = ey + fy * Rs;
            float qx = x - ccx, qy = y - ccy;
            float lon = qx * fx + qy * fy, lat = -qx * fy + qy * fx;
            float beta = atan2f(lat, lon);
            float th = 0.5f * beta;
            float ct = cosf(th), st = sinf(th);
            float c2 = ct * ct < 0.02f ? 0.02f : ct * ct;
            float kap = g / (U * U * c2);
            float dirx = fx * ct - fy * st, diry = fy * ct + fx * st;
            float bx = ex + fx * U * as, by = ey + fy * U * as; // where a boat going straight would be now
            float psi = kap * ((x - bx) * dirx + (y - by) * diry);
            float amp = strength * fminf(1.0f, W / 2.0f) * expf(-as / (life * 1.5f)) / sqrtf(1.0f + U * as / (4.0f * W));
            float hull = kap * W * 0.25f; // a hull of width W makes little of the waves much shorter than itself
            amp *= expf(-hull * hull);
            float steep = 0.12f / kap; // ka <= 0.12
            if (amp > steep) amp = steep;
            hsum += amp * cosf(psi);
        }
        prev_s = s;
        have_prev = true;
    }
    *height = hsum;
    *foam = fmax;
}

// ---------------------------------------------------------------------------------------------------------------------
// The scene: the mesh of an ocean modifier
// ---------------------------------------------------------------------------------------------------------------------

typedef struct OceanTank {
    mat4 inv;            // world to the domain's unit box (-1..1)
    vec3 half;           // the box's half sizes (m)
} OceanTank;

typedef struct OceanRt {
    const Scene* scene;
    uint32_t uid;
    OceanTile tile;
    uint64_t shown_key;
    OceanStats stats;
    OceanWakePath* paths;
    int npaths, cap_paths;
    OceanTank* tanks;
    int ntanks, cap_tanks;
    bool seen;
} OceanRt;

static OceanRt** g_rt;
static int g_rt_count, g_rt_cap;

static OceanRt* rt_get(const Scene* s, uint32_t uid, bool make) {
    for (int i = 0; i < g_rt_count; i++)
        if (g_rt[i]->scene == s && g_rt[i]->uid == uid) return g_rt[i];
    if (!make) return NULL;
    if (g_rt_count == g_rt_cap) {
        int c = g_rt_cap ? g_rt_cap * 2 : 4;
        OceanRt** n = realloc(g_rt, sizeof *n * (size_t)c);
        if (!n) return NULL;
        g_rt = n, g_rt_cap = c;
    }
    OceanRt* r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->scene = s, r->uid = uid;
    g_rt[g_rt_count++] = r;
    return r;
}

static void rt_free(OceanRt* r) {
    ocean_tile_free(&r->tile);
    for (int i = 0; i < r->npaths; i++) free(r->paths[i].pos);
    free(r->paths), free(r->tanks);
    free(r);
}

void ocean_scene_freed(const Scene* s) {
    for (int i = g_rt_count - 1; i >= 0; i--)
        if (g_rt[i]->scene == s) {
            rt_free(g_rt[i]);
            g_rt[i] = g_rt[--g_rt_count];
        }
}

static float scene_gravity(const Scene* s) {
    float g = v3_len(s->gravity);
    return g > 0.1f ? g : 9.81f;
}

static void object_box(const Scene* s, int o, vec3* lo, vec3* hi) {
    const Object* ob = &s->objects[o];
    *lo = v3(-1, -1, -1), *hi = v3(1, 1, 1);
    if (ob->type == OBJ_MESH && ob->mesh >= 0) {
        const Mesh* m = &s->meshes[ob->mesh];
        if (m->vert_count) {
            *lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), *hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
            for (uint32_t v = 0; v < m->vert_count; v++) *lo = v3_min(*lo, m->co[v]), *hi = v3_max(*hi, m->co[v]);
        }
    }
}

// The liquid effectors at the sea's level leave a wake; the domains marked as tanks cut a hole
static void gather(OceanRt* r, Scene* s, int ocean_object, const LiquidSettings* ls, float sea) {
    for (int i = 0; i < r->npaths; i++) free(r->paths[i].pos);
    r->npaths = 0, r->ntanks = 0;
    float fps = s->fps > 0 ? s->fps : 24.0f;
    int K = (int)(ls->ocean_wake_time * fps);
    if (K > 600) K = 600;
    for (int mi = 0; mi < s->mods.count; mi++) {
        const Modifier* md = &s->mods.items[mi];
        if (md->type != MOD_LIQUID || md->object < 0 || md->object >= s->object_count || md->object == ocean_object) continue;
        if (!(md->flags & MODF_VIEWPORT)) continue;
        const LiquidSettings* el = &md->liquid;
        int o = md->object;
        vec3 lo, hi;
        object_box(s, o, &lo, &hi);
        mat4 w = object_matrix(&s->objects[o]);
        if (el->role == LIQ_DOMAIN && el->tank_in_ocean) {
            if (r->ntanks == r->cap_tanks) {
                int c = r->cap_tanks ? r->cap_tanks * 2 : 2;
                OceanTank* n = realloc(r->tanks, sizeof *n * (size_t)c);
                if (!n) continue;
                r->tanks = n, r->cap_tanks = c;
            }
            // the box in world: centre and half sizes along the object's axes (the cube's local box times the matrix)
            vec3 c = v3_scale(v3_add(lo, hi), 0.5f), h = v3_scale(v3_sub(hi, lo), 0.5f);
            mat4 box = mat4_mul(w, mat4_mul(mat4_translate(c), mat4_scale(v3(h.x > 1e-4f ? h.x : 1e-4f, h.y > 1e-4f ? h.y : 1e-4f, h.z > 1e-4f ? h.z : 1e-4f))));
            OceanTank* t = &r->tanks[r->ntanks];
            if (!mat4_inverse(box, &t->inv)) continue;
            t->half = v3(v3_len(v3(box.m[0], box.m[1], box.m[2])), v3_len(v3(box.m[4], box.m[5], box.m[6])), 0.0f);
            r->ntanks++;
            continue;
        }
        if (el->role != LIQ_EFFECTOR || !el->effector_use || ls->ocean_wake <= 0.0f || K < 3) continue;
        vec3 wlo = mat4_mul_point(w, lo), whi = mat4_mul_point(w, hi);
        float zlo = fminf(wlo.z, whi.z), zhi = fmaxf(wlo.z, whi.z);
        if (zlo > sea + 2.0f || zhi < sea - 3.0f) continue; // not at the sea's level
        if (r->npaths == r->cap_paths) {
            int c = r->cap_paths ? r->cap_paths * 2 : 2;
            OceanWakePath* n = realloc(r->paths, sizeof *n * (size_t)c);
            if (!n) continue;
            r->paths = n, r->cap_paths = c;
        }
        OceanWakePath* p = &r->paths[r->npaths];
        p->pos = malloc(sizeof(vec3) * (size_t)K);
        if (!p->pos) continue;
        p->fps = fps;
        p->count = 0;
        int first = s->frame_start;
        for (int k = 0; k < K; k++) {
            float f = (float)s->frame_current - (float)k;
            if (f < (float)first) break; // before the scene starts nothing moved
            mat4 m = k == 0 ? w : phys_object_matrix_at(s, o, f);
            p->pos[p->count++] = v3(m.m[12], m.m[13], m.m[14]);
        }
        vec3 sx = v3(w.m[0], w.m[1], w.m[2]), sy = v3(w.m[4], w.m[5], w.m[6]);
        float ex = (hi.x - lo.x) * v3_len(sx), ey = (hi.y - lo.y) * v3_len(sy);
        p->width = fminf(ex, ey);
        // the box everything of the wake stays in: each age's ring and the foam band around the path
        p->bounded = true;
        p->lo[0] = p->lo[1] = FLT_MAX, p->hi[0] = p->hi[1] = -FLT_MAX;
        for (int k = 0; k + 1 < p->count; k++) {
            float a = (float)k / fps;
            vec3 d = v3_sub(p->pos[k > 0 ? k - 1 : 0], p->pos[k + 1]);
            float U = sqrtf(d.x * d.x + d.y * d.y) * fps / (k > 0 ? 2.0f : 1.0f);
            float reach = 0.5f * U * a + 3.0f * (0.6f * p->width + 0.25f * a) + 1.0f; // the ring's far side from x0, the band
            p->lo[0] = fminf(p->lo[0], p->pos[k].x - reach), p->lo[1] = fminf(p->lo[1], p->pos[k].y - reach);
            p->hi[0] = fmaxf(p->hi[0], p->pos[k].x + reach), p->hi[1] = fmaxf(p->hi[1], p->pos[k].y + reach);
        }
        if (p->count >= 3) r->npaths++;
        else free(p->pos);
    }
}

typedef struct MeshJob {
    OceanRt* r;
    const LiquidSettings* ls;
    float g;
    vec3 center;
    float sea;
    int rings, segs;
    float r0, q;
    vec3* world;        // per vertex
    float* foam;
    float* velz;
    uint8_t* inside;    // per vertex: inside a tank
    mat4 inv;           // world to the object
} MeshJob;

static float tank_fade(const OceanRt* r, float x, float y, bool* inside) {
    float f = 1.0f;
    *inside = false;
    for (int i = 0; i < r->ntanks; i++) {
        const OceanTank* t = &r->tanks[i];
        vec3 u = mat4_mul_point(t->inv, v3(x, y, 0.0f));
        // outside distance in metres along the box's axes
        float ox = fmaxf(fabsf(u.x) - 1.0f, 0.0f) * t->half.x, oy = fmaxf(fabsf(u.y) - 1.0f, 0.0f) * t->half.y;
        float d = sqrtf(ox * ox + oy * oy);
        if (fabsf(u.x) <= 1.0f && fabsf(u.y) <= 1.0f) *inside = true;
        float margin = 0.5f * fminf(t->half.x, t->half.y);
        float s = d / (margin > 0.5f ? margin : 0.5f);
        s = s > 1.0f ? 1.0f : s;
        s = s * s * (3.0f - 2.0f * s);
        if (s < f) f = s;
    }
    return f;
}

static void mesh_ring(void* arg, int ri) {
    MeshJob* j = arg;
    OceanRt* r = j->r;
    int segs = j->segs;
    float rad = ri == 0 ? 0.0f : j->r0 * powf(j->q, (float)(ri - 1));
    // the footprint of a vertex: the larger of the radial and the tangential spacing
    float width = ri == 0 ? j->r0 : fmaxf(rad * (j->q - 1.0f), 2.0f * OCEAN_PI * rad / (float)segs);
    int n = ri == 0 ? 1 : segs;
    for (int sgi = 0; sgi < n; sgi++) {
        float a = 2.0f * OCEAN_PI * (float)sgi / (float)segs;
        float x = j->center.x + rad * cosf(a), y = j->center.y + rad * sinf(a);
        float smp[4];
        ocean_tile_sample_lod(&r->tile, width, x, y, smp);
        bool inside;
        float fade = tank_fade(r, x, y, &inside);
        float hz = smp[0] * fade, foam = smp[3] * fade;
        float dxs = smp[1] * fade, dys = smp[2] * fade;
        float wh = 0.0f, wf = 0.0f;
        for (int p = 0; p < r->npaths; p++) {
            float hh, ff;
            ocean_wake_at(&r->paths[p], j->ls->ocean_wake, j->ls->ocean_wake_time * 0.5f, j->g, x, y, &hh, &ff);
            wh += hh, wf = fmaxf(wf, ff);
        }
        float vz = 0.0f;
        size_t v = ri == 0 ? 0 : 1 + (size_t)(ri - 1) * segs + (size_t)sgi;
        j->world[v] = v3(x + dxs, y + dys, j->sea + hz + wh * fade); // Tessendorf: x + lambda D(x)
        foam = foam + wf * fade;
        j->foam[v] = foam > 1.0f ? 1.0f : foam;
        // the orbital motion's vertical speed (bilinear from the finest level)
        {
            int m = r->tile.n;
            float u = x / r->tile.size * (float)m, w = y / r->tile.size * (float)m;
            int i0 = (((int)floorf(u)) % m + m) % m, j0 = (((int)floorf(w)) % m + m) % m;
            vz = r->tile.vz[(size_t)j0 * m + i0] * fade;
        }
        j->velz[v] = vz;
        j->inside[v] = inside;
    }
}

static uint64_t mesh_key(const Scene* s, const LiquidSettings* ls, vec3 center, const mat4* w, const OceanRt* r) {
    uint64_t h = 1469598103934665603ull;
#define MIX(p, n)                                                                                                          \
    do {                                                                                                                   \
        const uint8_t* _b = (const uint8_t*)(p);                                                                           \
        for (size_t _i = 0; _i < (n); _i++) h = (h ^ _b[_i]) * 1099511628211ull;                                           \
    } while (0)
    MIX(&s->frame_current, sizeof s->frame_current);
    MIX(&center, sizeof center);
    MIX(w, sizeof *w);
    MIX(&ls->ocean_spectrum, offsetof(LiquidSettings, ocean_wake_time) + sizeof ls->ocean_wake_time - offsetof(LiquidSettings, ocean_spectrum));
    for (int i = 0; i < r->npaths; i++) MIX(r->paths[i].pos, sizeof(vec3) * (size_t)r->paths[i].count);
    for (int i = 0; i < r->ntanks; i++) MIX(&r->tanks[i], sizeof r->tanks[i]);
#undef MIX
    return h;
}

void ocean_evaluate(Scene* s, int mi) {
    const Modifier* md = &s->mods.items[mi];
    const LiquidSettings* ls = &md->liquid;
    int object = md->object;
    Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0) return;
    Mesh* m = &s->meshes[o->mesh];
    if (!(md->flags & MODF_VIEWPORT)) {
        if (m->deform_on && m->deform_key == OCEAN_DEFORM_KEY) m->deform_on = false, m->deform_serial++;
        return;
    }
    OceanRt* r = rt_get(s, ls->uid, true);
    if (!r) return;
    r->seen = true;
    double t0 = tl_time_seconds();
    float g = scene_gravity(s);
    mat4 w = object_matrix(o);
    float sea = w.m[14];
    // the centre: under the scene's camera (the grid follows it), else the object's origin
    vec3 center = v3(w.m[12], w.m[13], sea);
    int cam = ls->ocean_follow_camera ? render_find_camera(s) : -1;
    if (cam >= 0) {
        mat4 cwm = object_matrix(&s->objects[cam]);
        const mat4* cw = &cwm;
        center = v3(cw->m[12], cw->m[13], sea);
    }
    gather(r, s, object, ls, sea);
    uint64_t key = mesh_key(s, ls, center, &w, r);
    if (key == r->shown_key && m->deform_on && m->deform_key == OCEAN_DEFORM_KEY && m->deformed) return;
    float fps = s->fps > 0 ? s->fps : 24.0f;
    float time = (float)(s->frame_current - 1) / fps * (ls->time_scale > 0.0f ? ls->time_scale : 1.0f);
    double ta = tl_time_seconds();
    if (!ocean_tile_eval(&r->tile, ls, g, time)) return;
    double tb = tl_time_seconds();
    int rings = ls->ocean_rings < 8 ? 8 : ls->ocean_rings > 2048 ? 2048 : ls->ocean_rings;
    int segs = ls->ocean_segments < 8 ? 8 : ls->ocean_segments > 4096 ? 4096 : ls->ocean_segments;
    float R = ls->ocean_radius > 10.0f ? ls->ocean_radius : 10.0f;
    float q = 1.0f + 2.0f * OCEAN_PI / (float)segs; // square-ish cells: the radial step equals the tangential one
    float r0 = R / powf(q, (float)(rings - 2));
    size_t nv = 1 + (size_t)(rings - 1) * segs;
    MeshJob j = { r, ls, g, center, sea, rings, segs, r0, q, malloc(sizeof(vec3) * nv), malloc(sizeof(float) * nv),
                  malloc(sizeof(float) * nv), malloc(nv), mat4_identity() };
    if (!j.world || !j.foam || !j.velz || !j.inside) {
        free(j.world), free(j.foam), free(j.velz), free(j.inside);
        return;
    }
    double tw = tl_time_seconds();
    tl_parallel_for(rings, mesh_ring, &j);
    double tm = tl_time_seconds();
    // the mesh in the object's space: the centre fan, then quads between rings; quads with every corner in a tank go
    if (!m->deformed && !(m->deformed = calloc(1, sizeof *m->deformed))) goto done;
    Mesh* dm = m->deformed;
    GpuBuffer keep[5] = { dm->vbo, dm->ibo, dm->ebo, dm->tex_vbo, dm->tex_ibo };
    if (dm->used) mesh_free(dm);
    mesh_reset(dm);
    mat4 inv;
    if (!mat4_inverse(w, &inv)) inv = mat4_identity();
    size_t nf_cap = (size_t)segs * (size_t)(rings - 1);
    dm->co = malloc(sizeof *dm->co * nv);
    dm->vsel = calloc(nv, 1);
    dm->loops = malloc(sizeof *dm->loops * 4 * nf_cap);
    dm->uv = calloc(4 * nf_cap, sizeof *dm->uv);
    dm->lflag = calloc(4 * nf_cap, 1);
    dm->face_start = malloc(sizeof *dm->face_start * nf_cap);
    dm->face_size = malloc(sizeof *dm->face_size * nf_cap);
    dm->face_mat = calloc(nf_cap, sizeof *dm->face_mat);
    dm->face_pick = calloc(nf_cap, sizeof *dm->face_pick);
    dm->fflag = malloc(nf_cap);
    uint32_t nf = 0, nl = 0;
    if (dm->co && dm->vsel && dm->loops && dm->uv && dm->lflag && dm->face_start && dm->face_size && dm->face_mat && dm->face_pick && dm->fflag) {
        for (size_t v = 0; v < nv; v++) dm->co[v] = mat4_mul_point(inv, j.world[v]);
        for (int ri = 0; ri < rings - 1; ri++)
            for (int sg = 0; sg < segs; sg++) {
                int sn = (sg + 1) % segs;
                uint32_t a, b, c, d;
                if (ri == 0) { // the fan: a degenerate quad would be bad; a triangle
                    a = 0, b = (uint32_t)(1 + sg), c = (uint32_t)(1 + sn);
                    if (j.inside[a] && j.inside[b] && j.inside[c]) continue;
                    dm->face_start[nf] = nl, dm->face_size[nf] = 3;
                    dm->loops[nl++] = a, dm->loops[nl++] = b, dm->loops[nl++] = c;
                } else {
                    a = (uint32_t)(1 + (size_t)(ri - 1) * segs + sg), b = (uint32_t)(1 + (size_t)ri * segs + sg);
                    c = (uint32_t)(1 + (size_t)ri * segs + sn), d = (uint32_t)(1 + (size_t)(ri - 1) * segs + sn);
                    if (j.inside[a] && j.inside[b] && j.inside[c] && j.inside[d]) continue;
                    dm->face_start[nf] = nl, dm->face_size[nf] = 4;
                    dm->loops[nl++] = a, dm->loops[nl++] = b, dm->loops[nl++] = c, dm->loops[nl++] = d; // counter-clockwise from above
                }
                nf++;
            }
        // UVs: the world position over the tile (the textures repeat with the waves)
        for (uint32_t l = 0; l < nl; l++) {
            vec3 p = j.world[dm->loops[l]];
            dm->uv[l][0] = p.x / r->tile.size, dm->uv[l][1] = p.y / r->tile.size;
        }
        memset(dm->fflag, MESH_FACE_SMOOTH, nf ? nf : 1);
        dm->vert_count = dm->vert_cap = (uint32_t)nv;
        dm->loop_count = nl;
        dm->face_count = nf;
        dm->face_cap = (uint32_t)nf_cap;
        dm->loop_cap = (uint32_t)(4 * nf_cap);
        mesh_rebuild(dm);
        float* foam = mesh_attr_ensure(dm, "foam", MESH_ATTR_POINT, 1, false);
        if (foam && dm->vert_count == nv) {
            memcpy(foam, j.foam, sizeof(float) * nv);
            mesh_attr_changed(dm, "foam");
        }
        float* vel = mesh_attr_ensure(dm, "velocity", MESH_ATTR_POINT, 3, false);
        if (vel && dm->vert_count == nv) {
            for (size_t v = 0; v < nv; v++) vel[3 * v] = vel[3 * v + 1] = 0.0f, vel[3 * v + 2] = j.velz[v];
            mesh_attr_changed(dm, "velocity");
        }
    }
    dm->vbo = keep[0], dm->ibo = keep[1], dm->ebo = keep[2], dm->tex_vbo = keep[3], dm->tex_ibo = keep[4];
    dm->gpu_dirty = true;
    dm->uv_revision++;
    m->deform_rev = m->revision ^ 0x80000000u;
    m->deform_key = OCEAN_DEFORM_KEY;
    m->deform_on = true;
    m->deform_pending = false;
    m->deform_arm = -1;
    m->deform_sk = false;
    m->deform_serial++;
    r->shown_key = key;
    r->stats.verts = (int)nv;
    r->stats.faces = (int)nf;
done:;
    double te = tl_time_seconds();
    r->stats.wakes = r->npaths, r->stats.tanks = r->ntanks;
    r->stats.hs = ocean_tile_hs(&r->tile);
    r->stats.ms_fft = (tb - ta) * 1000.0;
    r->stats.ms_wake = (tm - tw) * 1000.0; // the vertices: sampling the tile and the wakes
    r->stats.ms_mesh = (te - tm) * 1000.0;
    r->stats.ms_total = (te - t0) * 1000.0;
    free(j.world), free(j.foam), free(j.velz), free(j.inside);
}

bool ocean_stats(const Scene* s, int object, OceanStats* out) {
    memset(out, 0, sizeof *out);
    int m = liquid_modifier_of(s, object);
    if (m < 0 || s->mods.items[m].liquid.role != LIQ_OCEAN) return false;
    OceanRt* r = rt_get(s, s->mods.items[m].liquid.uid, false);
    if (!r) return false;
    *out = r->stats;
    return true;
}

int ocean_add(Scene* s, vec3 at) {
    int o = scene_add_primitive(s, PRIM_PLANE, at);
    if (o < 0) return -1;
    snprintf(s->objects[o].name, sizeof s->objects[o].name, "%s", TR("Oceano"));
    int m = liquid_add(s, o, LIQ_OCEAN);
    if (m < 0) return o;
    int mat = -1;
    const char* name = TR(material_preset_name(MATPRESET_WATER_FOAM));
    for (int i = 0; i < s->material_count && mat < 0; i++)
        if (strcmp(s->materials[i].name, name) == 0) mat = i;
    if (mat < 0) mat = scene_add_material_preset(s, MATPRESET_WATER_FOAM);
    if (mat >= 0) object_set_material(&s->objects[o], mat);
    return o;
}

int ocean_boat_scene(Scene* s, vec3 at, bool tank) {
    int oc = ocean_add(s, at);
    if (oc < 0) return -1;
    s->frame_start = 1;
    if (s->frame_end < 240) s->frame_end = 240;
    // the boat: a hull of 6 x 2 m drawing 0.4 m, crossing along +X at 8 m/s
    int b = scene_add_primitive(s, PRIM_CUBE, v3_add(at, v3(-40.0f, 0.0f, 0.2f)));
    if (b >= 0) {
        Object* bo = &s->objects[b];
        snprintf(bo->name, sizeof bo->name, "%s", TR("Barco"));
        bo->scale = v3(3.0f, 1.0f, 0.6f);
        bo->loc = v3_add(at, v3(-40.0f, 0.0f, 0.2f));
        anim_key_object(s, b, 1.0f, KEY_LOC, 0, 0);
        bo = &s->objects[b];
        bo->loc = v3_add(at, v3(40.0f, 0.0f, 0.2f));
        anim_key_object(s, b, 241.0f, KEY_LOC, 0, 0);
        liquid_add(s, b, LIQ_EFFECTOR);
    }
    if (tank) {
        int d = scene_add_primitive(s, PRIM_CUBE, v3_add(at, v3(0.0f, 0.0f, -0.5f)));
        if (d >= 0) {
            snprintf(s->objects[d].name, sizeof s->objects[d].name, "%s", TR("Tanque"));
            s->objects[d].scale = v3(15.0f, 6.0f, 1.3f); // 30 x 12 x 2.6 m: from 1.8 m under the sea to 0.8 m over it
            int m = liquid_add(s, d, LIQ_DOMAIN);
            if (m >= 0) {
                LiquidSettings* ls = &s->mods.items[m].liquid;
                ls->resolution = 128;
                ls->frame_end = 240;
                ls->tank_in_ocean = true;
                ls->ww_spray = ls->ww_foam = ls->ww_bubbles = true;
                ls->ww_gpu = true;
                liquid_foam_shader(s, d);
            }
            int w = scene_add_primitive(s, PRIM_CUBE, v3_add(at, v3(0.0f, 0.0f, -0.9f)));
            if (w >= 0) {
                snprintf(s->objects[w].name, sizeof s->objects[w].name, "%s", TR("Água do tanque"));
                s->objects[w].scale = v3(15.0f, 6.0f, 0.9f); // to the sea's level
                int fm = liquid_add(s, w, LIQ_FLOW);
                if (fm >= 0) s->mods.items[fm].liquid.flow_behavior = LIQ_FLOW_GEOMETRY;
                s->objects[w].hide_render = true;
                s->objects[w].display_type = DISPLAY_WIRE;
            }
        }
    }
    scene_update_world(s);
    return oc;
}

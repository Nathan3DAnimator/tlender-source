// Volumetric clouds of the sky (sky.h): a layer between two spheres around the earth whose density is the
// "Perlin-Worley" model of real-time engines (Schneider, "The Real-time Volumetric Cloudscapes of Horizon Zero Dawn",
// 2015; Hillaire, "Physically Based Sky, Atmosphere and Cloud Rendering in Frostbite", 2016): a 2D coverage map moved by
// the wind, a height profile, a low-frequency shape eroded by high-frequency Worley noise, both from tileable 3D
// textures made once. Lit by the sun and the moon with a light march, a two-lobe Henyey-Greenstein phase and the
// octaves of multiple scattering (Wrenninge), an ambient sky / ground light, and the energy-conserving integration of
// the in-scattering over each step (Hillaire). Distant clouds fade into the horizon's haze.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "sky.h"

#ifndef v3_zero
#define v3_zero() v3(0.0f, 0.0f, 0.0f)
#endif

#define CL_PI 3.14159265358979323846f
#define EARTH_R 6360e3f
#define SHAPE_N 64
#define DETAIL_N 32
#define WEATHER_SCALE 22000.0f // m per tile of the coverage map at cloud scale 1
#define SHAPE_SCALE 5200.0f    // m per tile of the shape texture
#define DETAIL_SCALE 900.0f    // m per tile of the detail texture
#define SIGMA_T 0.045f         // extinction per m at density 1
#define WEATHER_SPREAD 2.5f   // how much the weather map moves the local coverage around the sky's
#define STORM_RHO 0.15f       // a storm cell's density (times the clouds' density): light gets a few hundred meters in

static float* g_shape;  // SHAPE_N^3 x 4
static float* g_detail; // DETAIL_N^3 x 3
static volatile int32_t g_init_state; // 0 none, 1 making, 2 ready
// The shape's mean density by coverage and height gradient (MEAN_N x MEAN_N, both 0..1): what a far sample whose step
// spans many noise cells sees (prefiltered: the noise averages out, the coverage map's banks stay)
#define MEAN_N 17
static float g_mean[MEAN_N][MEAN_N];
// The shape value above which a share c of the noise lies (c = i / (QUANT_N - 1)): a local coverage c covers that share
// of the layer (the noise's values are skewed high: the remap by 1 - c covered almost everything from c = 0.4 on)
#define QUANT_N 65
static float g_quant[QUANT_N];

static float threshold_of(float cov) {
    float x = (cov < 0.0f ? 0.0f : cov > 1.0f ? 1.0f : cov) * (QUANT_N - 1);
    int i = (int)x;
    if (i >= QUANT_N - 1) return g_quant[QUANT_N - 1];
    return g_quant[i] + (g_quant[i + 1] - g_quant[i]) * (x - i);
}

static uint32_t hash3(int x, int y, int z, uint32_t seed) {
    uint32_t h = (uint32_t)x * 0x8da6b343u ^ (uint32_t)y * 0xd8163841u ^ (uint32_t)z * 0xcb1ab31fu ^ seed * 0x9e3779b9u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}
static float hashf(uint32_t h) { return (float)(h & 0xffffff) / 16777216.0f; }
static int wrapi(int i, int n) { return ((i % n) + n) % n; }
static float fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }

// Tileable gradient noise (period p cells), in -1..1.
static float perlin3(float x, float y, float z, int p, uint32_t seed) {
    int x0 = (int)floorf(x), y0 = (int)floorf(y), z0 = (int)floorf(z);
    float fx = x - x0, fy = y - y0, fz = z - z0;
    float r = 0.0f;
    float u = fade(fx), v = fade(fy), w = fade(fz);
    float acc[8];
    for (int k = 0; k < 8; k++) {
        int dx = k & 1, dy = (k >> 1) & 1, dz = (k >> 2) & 1;
        uint32_t h = hash3(wrapi(x0 + dx, p), wrapi(y0 + dy, p), wrapi(z0 + dz, p), seed);
        float gx = hashf(h) * 2 - 1, gy = hashf(h * 747796405u + 1u) * 2 - 1, gz = hashf(h * 2891336453u + 7u) * 2 - 1;
        float gl = sqrtf(gx * gx + gy * gy + gz * gz) + 1e-6f;
        acc[k] = (gx * (fx - dx) + gy * (fy - dy) + gz * (fz - dz)) / gl;
    }
    float x00 = acc[0] + u * (acc[1] - acc[0]), x10 = acc[2] + u * (acc[3] - acc[2]);
    float x01 = acc[4] + u * (acc[5] - acc[4]), x11 = acc[6] + u * (acc[7] - acc[6]);
    float y0v = x00 + v * (x10 - x00), y1v = x01 + v * (x11 - x01);
    r = y0v + w * (y1v - y0v);
    return r * 1.5f;
}

// Tileable Worley noise: 1 - distance to the nearest feature point (in cells), 0..1.
static float worley3(float x, float y, float z, int p, uint32_t seed) {
    int x0 = (int)floorf(x), y0 = (int)floorf(y), z0 = (int)floorf(z);
    float best = 9.0f;
    for (int dz = -1; dz <= 1; dz++)
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                int cx = x0 + dx, cy = y0 + dy, cz = z0 + dz;
                uint32_t h = hash3(wrapi(cx, p), wrapi(cy, p), wrapi(cz, p), seed);
                float px = cx + hashf(h), py = cy + hashf(h * 747796405u + 1u), pz = cz + hashf(h * 2891336453u + 7u);
                float d = (px - x) * (px - x) + (py - y) * (py - y) + (pz - z) * (pz - z);
                if (d < best) best = d;
            }
    float d = sqrtf(best);
    return 1.0f - fminf(d, 1.0f);
}

static float worley_fbm(float x, float y, float z, int f, uint32_t seed) {
    return worley3(x * f, y * f, z * f, f, seed) * 0.625f + worley3(x * 2 * f, y * 2 * f, z * 2 * f, 2 * f, seed + 1) * 0.25f +
           worley3(x * 4 * f, y * 4 * f, z * 4 * f, 4 * f, seed + 2) * 0.125f;
}

static float remap(float v, float lo, float hi, float nlo, float nhi) {
    if (hi - lo == 0.0f) return nlo;
    return nlo + (v - lo) * (nhi - nlo) / (hi - lo);
}
static float sat(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
static float smoothf(float a, float b, float x) {
    float t = sat((x - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}

static void make_shape(void* arg, int z) {
    (void)arg;
    for (int y = 0; y < SHAPE_N; y++)
        for (int x = 0; x < SHAPE_N; x++) {
            float px = (x + 0.5f) / SHAPE_N, py = (y + 0.5f) / SHAPE_N, pz = (z + 0.5f) / SHAPE_N;
            float pf = 0.0f, amp = 1.0f, tot = 0.0f; // Perlin fbm, period 4..16 cells
            for (int o = 0; o < 3; o++) {
                int per = 4 << o;
                pf += perlin3(px * per, py * per, pz * per, per, 11u + o) * amp;
                tot += amp;
                amp *= 0.5f;
            }
            pf = sat(pf / tot * 0.5f + 0.5f);
            float wf = worley_fbm(px, py, pz, 4, 21u);
            float pw = remap(pf, 0.0f, 1.0f, wf, 1.0f); // Perlin-Worley: billowy Perlin
            float* o = g_shape + (((size_t)z * SHAPE_N + y) * SHAPE_N + x) * 4;
            o[0] = sat(pw);
            o[1] = worley_fbm(px, py, pz, 4, 31u);
            o[2] = worley_fbm(px, py, pz, 8, 41u);
            o[3] = worley_fbm(px, py, pz, 16, 51u);
        }
}

static void make_detail(void* arg, int z) {
    (void)arg;
    for (int y = 0; y < DETAIL_N; y++)
        for (int x = 0; x < DETAIL_N; x++) {
            float px = (x + 0.5f) / DETAIL_N, py = (y + 0.5f) / DETAIL_N, pz = (z + 0.5f) / DETAIL_N;
            float* o = g_detail + (((size_t)z * DETAIL_N + y) * DETAIL_N + x) * 3;
            o[0] = worley_fbm(px, py, pz, 2, 61u);
            o[1] = worley_fbm(px, py, pz, 4, 71u);
            o[2] = worley_fbm(px, py, pz, 8, 81u);
        }
}

// The shape's values (every 3rd texel): their quantiles (g_quant: the threshold that leaves a share c of them above it)
// and the mean of density()'s remaps for each coverage and gradient (g_mean).
static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}

static void make_mean(void) {
    enum { STRIDE = 3 };
    int n = 0;
    float* b0 = malloc(sizeof(float) * (SHAPE_N / STRIDE + 1) * (SHAPE_N / STRIDE + 1) * (SHAPE_N / STRIDE + 1));
    if (!b0) return;
    for (int z = 0; z < SHAPE_N; z += STRIDE)
        for (int y = 0; y < SHAPE_N; y += STRIDE)
            for (int x = 0; x < SHAPE_N; x += STRIDE) {
                const float* s = g_shape + (((size_t)z * SHAPE_N + y) * SHAPE_N + x) * 4;
                float low = s[1] * 0.625f + s[2] * 0.25f + s[3] * 0.125f;
                b0[n++] = remap(s[0], -(1.0f - low), 1.0f, 0.0f, 1.0f);
            }
    qsort(b0, (size_t)n, sizeof(float), cmp_float);
    for (int i = 0; i < QUANT_N; i++) { // a share c = i / (QUANT_N - 1) of the values above g_quant[i]
        float c = (float)i / (QUANT_N - 1);
        int k = (int)((1.0f - c) * (n - 1) + 0.5f);
        g_quant[i] = i == 0 ? 1.0f : i == QUANT_N - 1 ? 0.0f : b0[k];
    }
    for (int ci = 0; ci < MEAN_N; ci++)
        for (int gi = 0; gi < MEAN_N; gi++) {
            float cov = (float)ci / (MEAN_N - 1), grad = (float)gi / (MEAN_N - 1), thr = threshold_of(cov);
            double sum = 0.0;
            for (int i = 0; i < n; i++) {
                float b = remap(b0[i] * grad, thr, 1.0f, 0.0f, 1.0f) * (0.4f + 0.6f * cov); // as density()
                if (b > 0.0f) sum += b;
            }
            g_mean[ci][gi] = (float)(sum / n);
        }
    free(b0);
}

void sky_clouds_init(void) {
    if (tl_atomic_load(&g_init_state) == 2) return;
    if (tl_atomic_cas(&g_init_state, 0, 1)) {
        g_shape = malloc(sizeof(float) * 4 * SHAPE_N * SHAPE_N * SHAPE_N);
        g_detail = malloc(sizeof(float) * 3 * DETAIL_N * DETAIL_N * DETAIL_N);
        if (g_shape && g_detail) {
            tl_parallel_for(SHAPE_N, make_shape, NULL);
            tl_parallel_for(DETAIL_N, make_detail, NULL);
            make_mean();
        }
        tl_atomic_store(&g_init_state, 2);
        return;
    }
    while (tl_atomic_load(&g_init_state) != 2) tl_yield();
}

// Trilinear, wrapped lookup of a 3D texture with c channels.
static void tex3(const float* t, int n, int c, float x, float y, float z, float* out) {
    x = x * n - 0.5f, y = y * n - 0.5f, z = z * n - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y), z0 = (int)floorf(z);
    float fx = x - x0, fy = y - y0, fz = z - z0;
    int xa = wrapi(x0, n), xb = wrapi(x0 + 1, n), ya = wrapi(y0, n), yb = wrapi(y0 + 1, n), za = wrapi(z0, n), zb = wrapi(z0 + 1, n);
    const int xs[2] = { xa, xb }, ys[2] = { ya, yb }, zs[2] = { za, zb };
    for (int k = 0; k < c; k++) out[k] = 0.0f;
    for (int i = 0; i < 8; i++) {
        float w = ((i & 1) ? fx : 1 - fx) * ((i & 2) ? fy : 1 - fy) * ((i & 4) ? fz : 1 - fz);
        const float* v = t + (((size_t)zs[i >> 2] * n + ys[(i >> 1) & 1]) * n + xs[i & 1]) * c;
        for (int k = 0; k < c; k++) out[k] += v[k] * w;
    }
}

// The coverage map: smooth 2D value noise fbm (not tileable: it moves with the wind over an infinite plane).
static float vnoise2(float x, float y, uint32_t seed) {
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0;
    float u = fade(fx), v = fade(fy);
    float a = hashf(hash3(x0, y0, 0, seed)), b = hashf(hash3(x0 + 1, y0, 0, seed));
    float c = hashf(hash3(x0, y0 + 1, 0, seed)), d = hashf(hash3(x0 + 1, y0 + 1, 0, seed));
    return a + (b - a) * u + (c - a) * v + (a - b - c + d) * u * v;
}
static float weather(float x, float y) {
    float v = vnoise2(x, y, 3u) * 0.55f + vnoise2(x * 2.3f, y * 2.3f, 5u) * 0.28f + vnoise2(x * 5.1f, y * 5.1f, 7u) * 0.17f;
    return v;
}

typedef struct CloudFrame {
    float wx, wy;     // wind offset of the coverage (m)
    float sx, sy;     // the shapes' extra offset from the layer's bottom to its top (the wind's shear, wave 0.11), m
    float scale;
    float bottom, top; // heights above the ground (m)
    // storm cells (storm.h, wave 0.11); st NULL without them
    const SkyStorm* st;
    float shx, shy, lean; // the shear's direction (unit) and the towers' lean (m across per m up)
    float anx, any;       // where the anvils spread (unit: the wind at the tops relative to the ground's)
    float mvx, mvy;       // the cells' motion (unit): their gust front ahead
    float st_bottom, st_top; // the storm's lowest cloud and highest point (m)
} CloudFrame;

// The layer's offset by the wind at a height (the shear: faster and turned higher up).
static void wind_offset(const SkyParams* p, float h, float* x, float* y) {
    float k = sat(h / 10000.0f);
    float d = p->cloud_wind_speed * (1.0f + p->wind_shear * k) * p->cloud_time, a = p->cloud_wind_dir + p->wind_veer * k;
    *x = cosf(a) * d;
    *y = sinf(a) * d;
}

static CloudFrame frame_of(const SkyParams* p) {
    CloudFrame f;
    memset(&f, 0, sizeof f);
    float d = p->cloud_wind_speed * p->cloud_time;
    f.wx = cosf(p->cloud_wind_dir) * d;
    f.wy = sinf(p->cloud_wind_dir) * d;
    f.scale = p->cloud_scale;
    f.bottom = p->cloud_bottom;
    f.top = p->cloud_bottom + p->cloud_thickness;
    if (p->wind_shear != 0.0f || p->wind_veer != 0.0f) {
        float x0, y0, x1, y1;
        wind_offset(p, 0.5f * (f.bottom + f.top), &f.wx, &f.wy);
        wind_offset(p, f.bottom, &x0, &y0);
        wind_offset(p, f.top, &x1, &y1);
        f.sx = x1 - x0, f.sy = y1 - y0;
    }
    const SkyStorm* s = &p->storm;
    if (s->cell_count > 0) {
        f.st = s;
        float sl = sqrtf(s->shear_x * s->shear_x + s->shear_y * s->shear_y);
        f.mvx = s->move_x, f.mvy = s->move_y;
        f.shx = sl > 0.5f ? s->shear_x / sl : s->move_x;
        f.shy = sl > 0.5f ? s->shear_y / sl : s->move_y;
        f.lean = fminf(sl / 60.0f, 0.35f);
        f.anx = f.shx, f.any = f.shy;
        f.st_bottom = 1e30f, f.st_top = 0.0f;
        for (int i = 0; i < s->cell_count; i++) {
            const SkyStormCell* c = &s->cell[i];
            f.st_bottom = fminf(f.st_bottom, fminf(c->base - 250.0f, s->shelf ? s->shelf_height : c->base));
            f.st_top = fmaxf(f.st_top, c->top + 0.2f * (c->top - c->base) + 200.0f);
        }
        if (s->shafts) f.st_bottom = 0.0f;
        f.st_bottom = fmaxf(f.st_bottom, 0.0f);
    }
    return f;
}

// --- Storm cells (wave 0.11) -------------------------------------------------------------------------------------------
// A cumulonimbus seen from the ground: a flat, sharp base (lower under the updraft: the wall cloud), a tower leaning
// with the shear whose edges billow (the shape noise), an overshooting dome above the updraft, a flat-topped anvil
// fanning out downwind at the tropopause, mammatus pouches hanging from the anvil's underside, a shelf cloud (a low,
// striated wedge) along the gust front ahead of the storm with the flat base reaching it, and rain curtains under the
// base (slanted by the wind, streaky, evaporating as virga). Far samples (long steps) read the envelope without noise.

// 2D Worley: the distance to the nearest feature point (in cells).
static float worley2(float x, float y, uint32_t seed) {
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float best = 9.0f;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            uint32_t h = hash3(x0 + dx, y0 + dy, 0, seed);
            float px = x0 + dx + 0.15f + 0.7f * hashf(h), py = y0 + dy + 0.15f + 0.7f * hashf(h * 747796405u + 1u);
            float d = (px - x) * (px - x) + (py - y) * (py - y);
            if (d < best) best = d;
        }
    return sqrtf(best);
}

static float vnoise2(float x, float y, uint32_t seed);

// How far out a cell's clouds reach from its center (m): the bounds the march refines its steps in.
static float cell_reach(const CloudFrame* f, const SkyStormCell* c) {
    const SkyStorm* s = f->st;
    float r = c->radius * 2.0f + f->lean * (c->top - c->base);
    if (s->anvil) r = fmaxf(r, f->lean * (c->top - c->base) + s->anvil_size * 1.05f);
    if (s->shelf) r = fmaxf(r, c->radius * (1.45f + 0.2f * s->shelf_size));
    return r;
}

// The density of the clouds of a cell (not the rain), noise weighted by nw (0: the envelope).
static float cell_cloud(const SkyParams* p, const CloudFrame* f, const SkyStormCell* c, float x, float y, float h, float nw, int lod) {
    const SkyStorm* s = f->st;
    float B = c->base, T = c->top, R = c->radius, depth = fmaxf(T - B, 500.0f);
    float dome = s->overshoot ? 0.07f * depth : 0.0f;
    float dx0 = x - c->x, dy0 = y - c->y;
    float def = s->definition;
    // the billows, riding with the cell (offset by its own size: every cell its own shape): big turrets (the tile four
    // radii: lumps of 1 to 4 km), the billows on them (the shape noise at its scale) and the fine wisps (the detail)
    float big = 0.0f, bill = 0.0f, fib = 0.0f;
    float ox = c->top * 0.37f + c->radius * 1.7f, oy = c->radius * 0.61f;
    if (nw > 0.0f) {
        float sv[4];
        float sc = 4.0f * R;
        tex3(g_shape, SHAPE_N, 4, (dx0 + ox) / sc, (dy0 + oy) / sc, (h - B) / (0.7f * sc), sv);
        big = (sv[0] * 0.5f + (sv[1] * 0.625f + sv[2] * 0.25f + sv[3] * 0.125f) * 0.5f - 0.55f) * 2.2f * nw;
        sc = SHAPE_SCALE * 0.8f;
        tex3(g_shape, SHAPE_N, 4, (dx0 + oy) / sc, (dy0 + ox) / sc, h / sc, sv);
        bill = (sv[0] * 0.6f + (sv[1] * 0.625f + sv[2] * 0.25f + sv[3] * 0.125f) * 0.4f - 0.55f) * nw;
        if (lod == 0 && p->cloud_detail > 0.0f) {
            float dd[3];
            tex3(g_detail, DETAIL_N, 3, dx0 / DETAIL_SCALE, dy0 / DETAIL_SCALE, h / DETAIL_SCALE, dd);
            fib = (dd[0] * 0.625f + dd[1] * 0.25f + dd[2] * 0.125f - 0.5f) * nw * p->cloud_detail;
        }
    }
    float dens = 0.0f;
    float soft = 0.01f + 0.14f * (1.0f - def); // of the radius: definition 0.7 gives an edge of ~0.05 R
    // the tower: wide at the base, a little narrower in the middle, widening into the anvil; its outline the turrets
    float axx = f->shx * f->lean * (h - B), axy = f->shy * f->lean * (h - B);
    float tx = dx0 - axx, ty = dy0 - axy, d = sqrtf(tx * tx + ty * ty);
    float base = B - 180.0f * sat(1.0f - d / (0.45f * R)) * s->intensity; // the wall cloud under the updraft
    if (h >= base - 10.0f && h <= T + dome + 400.0f && d < R * 2.0f) {
        float hf = sat((h - B) / depth);
        float r = R * (1.0f - 0.1f * sinf(3.14159f * fminf(hf / 0.85f, 1.0f)) + 0.2f * sat((hf - 0.85f) / 0.15f));
        float top = T + dome * sat(1.0f - (d * d) / (0.3f * R * R)) + big * 0.12f * depth * sat(1.0f - d / R);
        float e = d / r - big * 0.45f - bill * 0.3f - fib * 0.2f;
        float side = sat((1.0f - e) / soft);
        float bottom = sat((h - base) / (25.0f + 120.0f * (1.0f - def)));
        // the top: rounded turrets (the lumps push it up and down), a cauliflower against the sky
        float upper = sat((top - h) / (100.0f + 250.0f * (1.0f - def)) + (big + bill * 0.5f) * 0.8f);
        dens = fmaxf(dens, side * bottom * upper * (0.85f + 0.5f * (big + bill)));
    }
    // the anvil: a fan downwind from the tower's top, flat on top (the tropopause), thick over the tower and thinning
    // downwind, its edges fibrous (ice streaks along the upper wind)
    float topx = dx0 - f->shx * f->lean * depth, topy = dy0 - f->shy * f->lean * depth;
    if (s->anvil && s->anvil_size > 0.0f && h <= T + 60.0f && h > T - s->anvil_thickness * 1.6f - s->mammatus_depth - 100.0f) {
        float A = s->anvil_size;
        float along = topx * f->anx + topy * f->any, across = -topx * f->any + topy * f->anx;
        float u = (along - 0.42f * A) / (0.58f * A);
        float half = (0.22f + 0.2f * sat((u + 1.0f) * 0.5f)) * A; // wider downwind: a fan
        half = fmaxf(half, R * 0.9f);
        float v = across / half;
        float e2 = u * u + v * v, e = sqrtf(e2);
        if (e < 1.3f) {
            float core = sat(1.0f - sqrtf(topx * topx + topy * topy) / (1.6f * R)); // thicker over the tower
            float down = sat((u + 1.0f) * 0.5f);
            float th = s->anvil_thickness * (0.25f + 0.75f * sat(1.0f - e2)) * (1.15f - 0.55f * down) + core * 0.6f * s->anvil_thickness;
            float streak = 0.0f;
            if (nw > 0.0f) { // streaks along the wind: the detail noise stretched along it
                float dd[3];
                tex3(g_detail, DETAIL_N, 3, along / (5.0f * DETAIL_SCALE), across / (0.8f * DETAIL_SCALE), h / (1.5f * DETAIL_SCALE), dd);
                streak = (dd[0] * 0.6f + dd[1] * 0.4f - 0.5f) * nw;
            }
            float ab = T - th + big * 0.08f * s->anvil_thickness * (1.0f - core); // a smooth, gently waving underside
            float rim = sat((e - 0.55f) / 0.45f); // erosion only towards the rim (no holes inside)
            float edge = sat((1.0f - e - streak * 0.5f * rim) / (0.05f + 0.25f * (1.0f - def)));
            float a = edge * sat((h - ab) / 60.0f) * sat((T + 30.0f - h) / 40.0f) * (0.4f + 0.6f * core) * (0.8f + 0.4f * streak); // ice: thinner
            dens = fmaxf(dens, a);
            // mammatus: rounded pouches hanging from its underside, downwind of the tower
            if (s->mammatus && s->mammatus_depth > 0.0f && h < ab + 30.0f && e > 0.1f) {
                float w = worley2((along + 0.37f * A) / s->mammatus_size, across / s->mammatus_size, 9u);
                float region = sat((e - 0.1f) / 0.2f) * sat((0.95f - e) / 0.25f) * (1.0f - core);
                float pouch = sqrtf(sat(1.0f - (w * w) / 0.36f)) * region;
                float bot = ab - s->mammatus_depth * pouch;
                if (pouch > 0.0f && h >= bot) dens = fmaxf(dens, 0.55f * sat((h - bot) / 30.0f) * edge);
            }
        }
    }
    // the shelf cloud along the gust front ahead (the motion), and the flat base reaching it
    if (s->shelf && s->shelf_size > 0.0f && h < B + 450.0f) {
        float u = dx0 * f->mvx + dy0 * f->mvy, v = -dx0 * f->mvy + dy0 * f->mvx;
        float S = s->shelf_size * R;
        if (u > -0.2f * R && fabsf(v) < S * 1.2f) {
            float front = R * (1.3f - 0.35f * (v / S) * (v / S)) + bill * 0.15f * R;
            float sb = front - u; // behind the front
            float W = 0.55f * R, SH = fminf(s->shelf_height, B - 50.0f);
            float ends = sat((S - fabsf(v)) / (0.3f * S));
            if (sb > -50.0f && ends > 0.0f) {
                float k = sat(sb / W);
                float hb = SH + (B - SH) * 0.55f * k - fib * 60.0f; // the underside rises towards the storm
                float ht = SH + 220.0f + (B + 120.0f - SH - 220.0f) * sqrtf(sat(sb / (0.45f * W))); // a rounded front face
                if (sb > W) hb = B - 60.0f, ht = B + 300.0f + bill * 150.0f; // the flat base behind it
                if (h >= hb && h <= ht) {
                    float band = 0.78f + 0.22f * sinf(((h - SH) / 75.0f + bill * 3.0f) * 6.2831853f); // its tiers
                    float a = sat((h - hb) / 40.0f) * sat((ht - h) / 60.0f) * sat((sb + 50.0f) / 120.0f) * ends * band;
                    dens = fmaxf(dens, a);
                }
            }
        }
    }
    return dens * (0.75f + 0.5f * s->intensity);
}

// The rain under a cell's base: curtains slanted by the wind, streaky (a 2D noise drawn down: vertical streaks),
// evaporating before the ground as virga; none near the camera (the Rain's drops are there).
static float cell_rain(const CloudFrame* f, const SkyStormCell* c, float x, float y, float h, float nw) {
    const SkyStorm* s = f->st;
    if (!s->shafts || s->shaft_density <= 0.0f || h >= c->base) return 0.0f;
    float B = c->base, R = c->radius * s->shaft_width;
    float fall = (B - h) / 7.0f; // s since it left the base
    float cx = c->x - f->mvx * 0.15f * c->radius + s->wind_x * fall * 0.5f;
    float cy = c->y - f->mvy * 0.15f * c->radius + s->wind_y * fall * 0.5f;
    float dx = x - cx, dy = y - cy;
    float dr = sqrtf(dx * dx + dy * dy) / R;
    if (dr > 1.3f) return 0.0f;
    float n = 0.5f, st = 0.5f;
    if (nw > 0.0f) {
        n = vnoise2(x / 900.0f, y / 900.0f, 41u) * 0.65f + vnoise2(x / 330.0f, y / 330.0f, 43u) * 0.35f;
        st = vnoise2(x / 120.0f + 0.37f * h / 900.0f, y / 120.0f, 47u);
        n = 0.5f + (n - 0.5f) * nw, st = 0.5f + (st - 0.5f) * nw;
    }
    float curtain = smoothf(0.25f, 0.7f, n + 0.45f * (1.0f - dr)) * sat((1.0f - dr) * 2.5f);
    float virga = sat((h - s->virga * B) / (0.2f * B + 1.0f));
    float near = sat((sqrtf(x * x + y * y) - 1200.0f) / 2500.0f);
    return s->shaft_density * 0.045f * curtain * (0.7f + 0.6f * st) * virga * near * (0.6f + 0.4f * s->intensity);
}

// Every cell's clouds and rain at a point (lod and foot as density()).
static float storm_density(const SkyParams* p, const CloudFrame* f, float x, float y, float h, int lod, float foot) {
    if (!f->st || h > f->st_top || h < 0.0f) return 0.0f;
    float nw = 1.0f - sat((foot - 350.0f) / 1500.0f);
    float cl = 0.0f, rain = 0.0f;
    for (int i = 0; i < f->st->cell_count; i++) {
        const SkyStormCell* c = &f->st->cell[i];
        float dx = x - c->x, dy = y - c->y, reach = cell_reach(f, c);
        if (dx * dx + dy * dy > reach * reach) continue;
        cl = fmaxf(cl, cell_cloud(p, f, c, x, y, h, nw, lod));
        rain += cell_rain(f, c, x, y, h, nw);
    }
    return cl * fmaxf(p->cloud_density, 0.3f) * STORM_RHO + rain;
}

// The storm's cloud above a point (the optical depth up, along the envelopes): what darkens the base and the rain.
static float storm_tau_up(const SkyParams* p, const CloudFrame* f, float x, float y, float h) {
    if (!f->st) return 0.0f;
    float tau = 0.0f;
    for (int i = 0; i < f->st->cell_count; i++) {
        const SkyStormCell* c = &f->st->cell[i];
        float dx = x - c->x, dy = y - c->y, reach = cell_reach(f, c);
        if (dx * dx + dy * dy > reach * reach) continue;
        // the envelope sampled up the column (4 points to the top)
        float top = c->top * 1.07f, from = fmaxf(h, c->base - 200.0f);
        if (from >= top) continue;
        float sum = 0.0f;
        for (int k = 0; k < 4; k++) {
            float z = from + (top - from) * (k + 0.5f) / 4.0f;
            sum += cell_cloud(p, f, c, x, y, z, 0.0f, 1);
        }
        tau += sum / 4.0f * (top - from);
    }
    return tau * fmaxf(p->cloud_density, 0.3f) * STORM_RHO * SIGMA_T;
}

// Coverage at a ground position (0..1).
static float coverage_at(const SkyParams* p, const CloudFrame* f, float x, float y) {
    float w = weather((x + f->wx) / (WEATHER_SCALE * f->scale), (y + f->wy) / (WEATHER_SCALE * f->scale));
    float cov = p->cloud_coverage;
    if (cov >= 0.999f) return 1.0f;
    // the sky's coverage moved up and down by the weather map (banks and clear patches), a local coverage that the
    // shape noise then turns into clouds (density()). Until 0.10 it was a ramp of the map that gave almost no clouds
    // below 0.4 and a solid, flat blanket from 0.6 on.
    return sat(cov + (w - 0.5f) * WEATHER_SPREAD) * sat(cov * 8.0f);
}

// The shape's mean (g_mean, bilinear).
static float mean_at(float cov, float grad) {
    float x = sat(cov) * (MEAN_N - 1), y = sat(grad) * (MEAN_N - 1);
    int x0 = (int)x, y0 = (int)y;
    int x1 = x0 + 1 < MEAN_N ? x0 + 1 : x0, y1 = y0 + 1 < MEAN_N ? y0 + 1 : y0;
    float fx = x - x0, fy = y - y0;
    return (g_mean[x0][y0] * (1 - fy) + g_mean[x0][y1] * fy) * (1 - fx) + (g_mean[x1][y0] * (1 - fy) + g_mean[x1][y1] * fy) * fx;
}

// lod 0: full detail; 1: no erosion (the light march far away). foot: the length of ray the sample stands for (m):
// a step that spans many cells of the shape noise reads its mean instead (sampling it there gave each direction its
// own random value: streaks near the horizon), so the far clouds keep the coverage map's banks, smooth.
static float density(const SkyParams* p, const CloudFrame* f, float x, float y, float h, float cov, int lod, float foot) {
    float hf = (h - f->bottom) / (f->top - f->bottom);
    if (hf <= 0.0f || hf >= 1.0f || cov <= 0.0f) return 0.0f;
    // a covered sky's base is not flat (wave 0.11; the 0.10 deck was almost uniform): it rises by up to a third of the
    // layer over kilometers, so the underside gets its darker and lighter areas
    float deck = sat((p->cloud_coverage - 0.8f) / 0.2f);
    if (deck > 0.0f) {
        float rl = weather((x + f->wx) / (7000.0f * f->scale), (y + f->wy) / (7000.0f * f->scale));
        hf -= rl * rl * 0.35f * deck; // raised (the march starts at the layer's bottom)
    }
    if (hf <= 0.0f) return 0.0f;
    // rounded bottoms, tops that taper (taller and fuller when the sky is covered: towers and anvils)
    float grad = sat(hf / 0.08f) * sat((1.0f - hf) / (0.25f + 0.55f * cov));
    float far = sat((foot - 250.0f * f->scale) / (1000.0f * f->scale));
    float mean = far > 0.0f ? mean_at(cov, grad) * (p->cloud_detail > 0.0f ? 1.0f - 0.15f * p->cloud_detail : 1.0f) : 0.0f;
    if (far >= 1.0f) return mean * p->cloud_density;
    float ox = f->wx + f->sx * (hf - 0.5f), oy = f->wy + f->sy * (hf - 0.5f); // the shear: shapes higher up move faster
    float sx = (x + ox * 0.6f) / (SHAPE_SCALE * f->scale), sy = (y + oy * 0.6f) / (SHAPE_SCALE * f->scale);
    float sz = h / (SHAPE_SCALE * f->scale);
    float s[4];
    tex3(g_shape, SHAPE_N, 4, sx, sy, sz, s);
    float low = s[1] * 0.625f + s[2] * 0.25f + s[3] * 0.125f;
    float base = remap(s[0], -(1.0f - low), 1.0f, 0.0f, 1.0f);
    base = remap(base * grad, threshold_of(cov), 1.0f, 0.0f, 1.0f) * (0.4f + 0.6f * cov); // scattered clouds dense too (not wisps)
    if (base <= 0.0f) return far * mean * p->cloud_density;
    if (lod == 0 && p->cloud_detail > 0.0f) {
        float dd[3];
        float dx = (x + ox * 0.9f) / (DETAIL_SCALE * f->scale), dy = (y + oy * 0.9f) / (DETAIL_SCALE * f->scale);
        tex3(g_detail, DETAIL_N, 3, dx, dy, h / (DETAIL_SCALE * f->scale), dd);
        float fbm = dd[0] * 0.625f + dd[1] * 0.25f + dd[2] * 0.125f;
        float m = fbm + (1.0f - 2.0f * fbm) * sat(hf * 6.0f); // wispy bottoms, billowy tops
        base = remap(base, m * 0.4f * p->cloud_detail, 1.0f, 0.0f, 1.0f);
    }
    base = base > 0.0f ? base : 0.0f;
    return (base + (mean - base) * far) * p->cloud_density;
}

float sky_cloud_density(const SkyParams* p, vec3 pos, int lod) {
    sky_clouds_init();
    CloudFrame f = frame_of(p);
    float d = density(p, &f, pos.x, pos.y, pos.z, coverage_at(p, &f, pos.x, pos.y), lod, 0.0f);
    return f.st ? fmaxf(d, storm_density(p, &f, pos.x, pos.y, pos.z, lod, 0.0f)) : d;
}

static float hg(float g, float mu) {
    float g2 = g * g;
    return (1.0f - g2) / (4.0f * CL_PI * powf(fmaxf(1.0f + g2 - 2.0f * g * mu, 1e-4f), 1.5f));
}
static float phase2(float mu, float k) { return 0.7f * hg(0.8f * k, mu) + 0.3f * hg(-0.25f * k, mu); }

// Ray (from the camera at height alt above the ground) and sphere of radius R + h: distance to its far side when
// inside, its near side when outside; -1 when it misses.
static float sphere_hit(float alt, vec3 d, float h, bool far) {
    float r0 = EARTH_R + alt, R = EARTH_R + h;
    float b = r0 * d.z, c = r0 * r0 - R * R;
    float disc = b * b - c;
    if (disc < 0.0f) return -1.0f;
    float s = sqrtf(disc);
    float t0 = -b - s, t1 = -b + s;
    if (far) return t1;
    return t0 > 0.0f ? t0 : t1;
}

// Optical depth towards a light from a point (local frame: x, y along the ground, h above it). With storm cells the
// steps go on through a whole tower (8 doubling steps: 15 km).
static float light_depth(const SkyParams* p, const CloudFrame* f, vec3 pos, vec3 L, float j) {
    static const float STEPS[8] = { 40.0f, 80.0f, 160.0f, 320.0f, 640.0f, 1280.0f, 2560.0f, 5120.0f };
    float tau = 0.0f, t = 0.0f;
    int n = f->st ? 8 : 6;
    float top = f->st ? fmaxf(f->top, f->st_top) : f->top;
    for (int i = 0; i < n; i++) {
        float dt = STEPS[i] * (f->st ? 1.5f : f->scale);
        t += (i == 0 ? j : 0.5f) * dt; // j: where the first sample falls (the storm march jitters it: no bands)
        vec3 q = v3_add(pos, v3_scale(L, t));
        t += (i == 0 ? 1.0f - j : 0.5f) * dt;
        if (q.z > top) break;
        float cov = coverage_at(p, f, q.x, q.y);
        float rho = density(p, f, q.x, q.y, q.z, cov, i < 3 ? 0 : 1, dt);
        if (f->st) rho = fmaxf(rho, storm_density(p, f, q.x, q.y, q.z, i < 3 ? 0 : 1, dt));
        tau += rho * SIGMA_T * dt;
    }
    return tau;
}

static vec3 v3s(vec3 a, float s) { return v3_scale(a, s); }

// The ray's span through a vertical cylinder (center cx, cy; radius r) below height top: [*a, *b], false when it misses.
static bool ray_cylinder(vec3 d, float cx, float cy, float r, float top, float* a, float* b) {
    float dl2 = d.x * d.x + d.y * d.y;
    if (dl2 < 1e-10f) { // straight up
        if (cx * cx + cy * cy > r * r) return false;
        *a = 0.0f, *b = top / fmaxf(d.z, 1e-4f);
        return true;
    }
    float tc = (cx * d.x + cy * d.y) / dl2;
    float qx = d.x * tc - cx, qy = d.y * tc - cy;
    float m2 = qx * qx + qy * qy;
    if (m2 > r * r) return false;
    float half = sqrtf((r * r - m2) / dl2);
    *a = fmaxf(tc - half, 0.0f);
    *b = tc + half;
    if (d.z > 1e-5f) *b = fminf(*b, top / d.z);
    return *b > *a;
}

#define MAX_SPANS (2 * STORM_MAX_CELLS + 1)

// The march with storm cells: the layer's span at its steps, every cell's bounds at fine steps (a few hundred meters:
// defined towers and bases), the rain below the bases from the ground. The layer near the horizon fades into its
// mean (as the march without cells), the cells do not (they are marched finely: no streaks, a far storm's base and
// rain stay down to the horizon).
static vec3 storm_march(const SkyParams* p, const SkyLight* l, const CloudFrame* fp, vec3 d, float jitter, float* trans) {
    const CloudFrame* f = fp;
    const SkyStorm* s = f->st;
    float a[MAX_SPANS], b[MAX_SPANS], st[MAX_SPANS];
    int ns = 0;
    static const int STEPS[4] = { 36, 56, 84, 128 };
    int q = p->cloud_quality < 0 ? 0 : p->cloud_quality > 3 ? 3 : p->cloud_quality;
    // the layer
    float w = sat(d.z / 0.04f);
    w = w * w * (3.0f - 2.0f * w);
    float layer_len = 0.0f;
    if (p->cloud_coverage > 0.0f) {
        float t0 = sphere_hit(0.0f, d, f->bottom, false), t1 = fminf(sphere_hit(0.0f, d, f->top, true), 90000.0f);
        if (t0 >= 0.0f && t1 > t0) {
            a[ns] = t0, b[ns] = t1, st[ns] = (t1 - t0) / STEPS[q];
            layer_len = t1 - t0;
            ns++;
        }
    }
    // the cells: the tower, its shelf and its rain at fine steps; the anvil only in its height band, at coarser ones
    // (smooth: one cylinder with the anvil's 30 km reach at fine steps made a near storm's bake 10-60 s)
    for (int i = 0; i < s->cell_count && ns + 2 <= MAX_SPANS; i++) {
        const SkyStormCell* c = &s->cell[i];
        float depth = c->top - c->base, ta, tb;
        float fine = fmaxf(fminf(c->radius * 0.035f, 300.0f), 50.0f) * (q >= 2 ? 0.7f : 1.0f);
        float core = c->radius * 2.0f;
        if (s->shelf) core = fmaxf(core, c->radius * (1.45f + 0.2f * s->shelf_size));
        float cx = c->x + f->shx * f->lean * 0.5f * depth, cy = c->y + f->shy * f->lean * 0.5f * depth;
        if (ray_cylinder(d, cx, cy, core + f->lean * 0.5f * depth, f->st_top, &ta, &tb) && (tb = fminf(tb, 120000.0f)) > ta) {
            a[ns] = ta, b[ns] = tb, st[ns] = fmaxf(fine, (tb - ta) / 700.0f);
            ns++;
        }
        if (s->anvil && s->anvil_size > 0.0f && d.z > 1e-4f) {
            float ax = c->x + f->shx * f->lean * depth, ay = c->y + f->shy * f->lean * depth;
            float zlo = c->top - 1.7f * s->anvil_thickness - s->mammatus_depth - 300.0f, zhi = c->top + 0.2f * depth + 200.0f;
            if (ray_cylinder(d, ax, ay, s->anvil_size * 1.1f + c->radius, zhi, &ta, &tb)) {
                // the slab's span along the ray (the earth's curvature lowers far points: a margin)
                float sa = fmaxf(zlo, 0.0f) / d.z, sb = zhi / d.z;
                sa -= sa * sa / (2.0f * EARTH_R) / d.z * 2.0f;
                ta = fmaxf(ta, fmaxf(sa, 0.0f)), tb = fminf(fminf(tb, sb), 120000.0f);
                if (tb > ta) {
                    a[ns] = ta, b[ns] = tb, st[ns] = fmaxf(2.5f * fine, (tb - ta) / 300.0f);
                    ns++;
                }
            }
        }
    }
    if (!ns) return v3_zero();
    float tmin = 1e30f, tmax = 0.0f;
    for (int i = 0; i < ns; i++) tmin = fminf(tmin, a[i]), tmax = fmaxf(tmax, b[i]);
    float mu_s = v3_dot(d, l->sun_dir), mu_m = v3_dot(d, l->moon_dir);
    bool sun_on = l->sun_rgb.x + l->sun_rgb.y + l->sun_rgb.z > 0.0f, moon_on = l->moon_rgb.x + l->moon_rgb.y + l->moon_rgb.z > 0.0f;
    float ph_s[3], ph_m[3];
    for (int o = 0; o < 3; o++) {
        float k = powf(0.5f, (float)o);
        ph_s[o] = phase2(mu_s, k);
        ph_m[o] = phase2(mu_m, k);
    }
    float albedo = sat(p->cloud_albedo), dark = 0.5f + s->darkness;
    vec3 L = v3_zero();
    float T = 1.0f, t_first = -1.0f, t = tmin, tau_first = -1.0f;
    for (int it = 0; it < 1200 && t < tmax && T > 0.01f; it++) {
        // the step: the finest span the ray is in; outside every span, on to the next one
        float dt = 1e30f, next = 1e30f;
        for (int i = 0; i < ns; i++) {
            if (t >= a[i] && t < b[i]) dt = fminf(dt, st[i]);
            else if (a[i] > t) next = fminf(next, a[i]);
        }
        if (dt >= 1e30f) {
            if (next >= 1e30f) break;
            t = next;
            continue;
        }
        if (next < 1e30f) dt = fminf(dt, fmaxf(next - t, 1.0f));
        float ts = t + jitter * dt; // the texel's phase on every step (one jittered first sample left wood-grain bands)
        t += dt;
        vec3 P = v3s(d, ts);
        float r = sqrtf(P.x * P.x + P.y * P.y + (EARTH_R + P.z) * (EARTH_R + P.z));
        float h = r - EARTH_R;
        float cov = p->cloud_coverage > 0.0f ? coverage_at(p, f, P.x, P.y) : 0.0f;
        float rl = cov > 0.0f ? density(p, f, P.x, P.y, h, cov, 0, dt) * w : 0.0f; // the layer fades near the horizon
        float rs = storm_density(p, f, P.x, P.y, h, 0, dt);
        float rho = fmaxf(rl, rs);
        if (rho <= 0.0f) continue;
        if (t_first < 0.0f) t_first = ts;
        float sig = rho * SIGMA_T, ss = sig * albedo;
        float lj = jitter + 0.618034f * (float)it;
        lj -= floorf(lj);
        vec3 pos = v3(P.x, P.y, h);
        vec3 S = v3_zero();
        if (sun_on) {
            float tau = light_depth(p, f, pos, l->sun_dir, lj);
            float m = 0.0f;
            for (int o = 0; o < 3; o++) m += powf(0.5f, (float)o) * expf(-tau * powf(0.5f, (float)o)) * ph_s[o];
            float powder = 1.0f - 0.5f * expf(-rho * 2.0f);
            S = v3_add(S, v3s(l->sun_rgb, m * powder));
        }
        if (moon_on) {
            float tau = light_depth(p, f, pos, l->moon_dir, lj);
            float m = 0.0f;
            for (int o = 0; o < 3; o++) m += powf(0.5f, (float)o) * expf(-tau * powf(0.5f, (float)o)) * ph_m[o];
            S = v3_add(S, v3s(l->moon_rgb, m));
        }
        // the ambient light: shaded by the layer above and below (as the march without cells) and by the storm's
        // column above (a cumulonimbus' base gets almost nothing from the sky above it: dark)
        float hf = sat((h - f->bottom) / (f->top - f->bottom));
        float tm = cov > 0.0f ? mean_at(cov, 0.7f) * p->cloud_density * SIGMA_T : 0.0f;
        float tau_up = tm * fmaxf(f->top - fmaxf(h, f->bottom), 0.0f), tau_dn = tm * fmaxf(fminf(h, f->top) - f->bottom, 0.0f);
        float tau_storm = storm_tau_up(p, f, P.x, P.y, h);
        if (tau_first < 0.0f) tau_first = tau_storm;
        float t_up = 1.0f / (1.0f + 0.15f * tau_up + 0.15f * dark * tau_storm), t_dn = 1.0f / (1.0f + 0.15f * tau_dn);
        // the ground below a storm is in its shadow, but its base still gets the light of the ground and the horizon
        // around it, from the side (dimmer deeper under the tower)
        float under = 1.0f / (1.0f + 0.004f * dark * tau_storm);
        vec3 amb = v3_add(v3s(l->ambient_bottom, (1.0f - hf) * t_dn * under), v3s(l->ambient_top, (0.35f + 0.65f * hf) * t_up));
        if (tau_storm > 0.0f) amb = v3_add(amb, v3s(l->haze_rgb, 0.12f * (1.3f - s->darkness) / (1.0f + 0.002f * tau_storm)));
        if (sun_on) {
            float mu = fmaxf(l->sun_dir.z, 0.05f), tu = tau_up + tau_storm;
            float deep = 1.0f - expf(-0.1f * tu);
            amb = v3_add(amb, v3s(l->sun_rgb, mu / CL_PI * deep / (1.0f + 0.15f * dark * tu / mu) * 0.5f));
        }
        S = v3_add(S, amb);
        float e = expf(-sig * dt);
        L = v3_add(L, v3s(S, T * ss * (1.0f - e) / fmaxf(sig, 1e-8f)));
        T *= e;
    }
    if (T <= 0.01f) T = 0.0f;
    // the layer's mean near the horizon (where it was faded out above), behind what was marched
    float tavg = 1.0f - 0.92f * sat(p->cloud_coverage);
    float Tl = p->cloud_coverage > 0.0f && layer_len > 0.0f ? tavg + (1.0f - tavg) * w : 1.0f;
    if (t_first < 0.0f) {
        if (Tl >= 1.0f) return v3_zero();
        t_first = tmax;
    }
    // aerial perspective (a storm is seen far, 50 km and more on a clear day: the haze thinner than the layer's)
    float fade = expf(-t_first / fmaxf(3.0f * l->haze_distance, 1.0f));
    float Tm = T * Tl;
    // the air in front of a storm's base is in its shadow: the haze it adds there is the shaded one
    float shade = tau_first > 0.0f ? 1.0f / (1.0f + 0.03f * tau_first) : 1.0f;
    L = v3_add(v3s(L, fade), v3s(l->haze_rgb, ((1.0f - Tm) - fade * (1.0f - T)) * shade));
    *trans = Tm;
    return L;
}

vec3 sky_cloud_march(const SkyParams* p, const SkyLight* l, vec3 d, float jitter, float* trans) {
    *trans = 1.0f;
    if (d.z < -0.02f) return v3_zero();
    CloudFrame f = frame_of(p);
    if (f.st) return storm_march(p, l, &f, d, jitter, trans);
    float alt = 0.0f; // the camera on the ground (the sky's altitude is the atmosphere's)
    float t0 = alt < f.bottom ? sphere_hit(alt, d, f.bottom, false) : 0.0f;
    float t1 = sphere_hit(alt, d, f.top, true);
    if (t0 < 0.0f || t1 <= t0) return v3_zero();
    t1 = fminf(t1, 90000.0f);
    if (t1 <= t0) return v3_zero();
    static const int STEPS[4] = { 36, 56, 84, 128 };
    int q = p->cloud_quality < 0 ? 0 : p->cloud_quality > 3 ? 3 : p->cloud_quality;
    int n = STEPS[q];
    float len = t1 - t0, dt = len / n;
    float mu_s = v3_dot(d, l->sun_dir), mu_m = v3_dot(d, l->moon_dir);
    bool sun_on = l->sun_rgb.x + l->sun_rgb.y + l->sun_rgb.z > 0.0f, moon_on = l->moon_rgb.x + l->moon_rgb.y + l->moon_rgb.z > 0.0f;
    float ph_s[3], ph_m[3];
    for (int o = 0; o < 3; o++) {
        float k = powf(0.5f, (float)o);
        ph_s[o] = phase2(mu_s, k);
        ph_m[o] = phase2(mu_m, k);
    }
    float albedo = sat(p->cloud_albedo);
    vec3 L = v3_zero();
    float T = 1.0f, t_first = -1.0f;
    float t = t0 + jitter * dt;
    for (int i = 0; i < n && T > 0.01f; i++, t += dt) {
        // the point in the local frame: x, y along the ground below it, h its height (the earth's curvature)
        vec3 P = v3s(d, t);
        float r = sqrtf(P.x * P.x + P.y * P.y + (EARTH_R + alt + P.z) * (EARTH_R + alt + P.z));
        float h = r - EARTH_R;
        float cov = coverage_at(p, &f, P.x, P.y);
        if (cov <= 0.0f) continue;
        float rho = density(p, &f, P.x, P.y, h, cov, 0, dt);
        if (rho <= 0.0f) continue;
        if (t_first < 0.0f) t_first = t;
        float st = rho * SIGMA_T, ss = st * albedo;
        vec3 pos = v3(P.x, P.y, h);
        vec3 S = v3_zero();
        if (sun_on) {
            float tau = light_depth(p, &f, pos, l->sun_dir, 0.5f);
            float m = 0.0f;
            for (int o = 0; o < 3; o++) m += powf(0.5f, (float)o) * expf(-tau * powf(0.5f, (float)o)) * ph_s[o];
            // powder: the sun-facing edges of dense clouds get darker in the cloud's core (Schneider)
            float powder = 1.0f - 0.5f * expf(-rho * 2.0f);
            S = v3_add(S, v3s(l->sun_rgb, m * powder));
        }
        if (moon_on) {
            float tau = light_depth(p, &f, pos, l->moon_dir, 0.5f);
            float m = 0.0f;
            for (int o = 0; o < 3; o++) m += powf(0.5f, (float)o) * expf(-tau * powf(0.5f, (float)o)) * ph_m[o];
            S = v3_add(S, v3s(l->moon_rgb, m));
        }
        float hf = sat((h - f.bottom) / (f.top - f.bottom));
        // the deck above and below shades the ambient light (a cloud's mean optical depth to the layer's top and bottom,
        // the diffuse transmission of a thick scattering slab 1 / (1 + 0.15 tau)): without it an overcast underside got
        // the whole sky's light, brighter than a clear sky
        // thicker and thinner parts of the deck (the weather map): an overcast sky gets its darker and lighter patches
        float wl = weather((P.x + f.wx) * 3.5f / (WEATHER_SCALE * f.scale), (P.y + f.wy) * 3.5f / (WEATHER_SCALE * f.scale));
        float tm = mean_at(cov, 0.7f) * p->cloud_density * SIGMA_T * (0.4f + 1.2f * wl);
        float tau_up = tm * (f.top - h), tau_dn = tm * (h - f.bottom);
        float t_up = 1.0f / (1.0f + 0.15f * tau_up), t_dn = 1.0f / (1.0f + 0.15f * tau_dn);
        // the light from below came through the deck around: dimmer under its thicker parts, brighter under the thinner
        float col = tm * (f.top - f.bottom), col_mean = col / (0.4f + 1.2f * wl);
        float under = (1.0f + 0.15f * col_mean) / (1.0f + 0.15f * col);
        vec3 amb = v3_add(v3s(l->ambient_bottom, (1.0f - hf) * t_dn * under), v3s(l->ambient_top, (0.35f + 0.65f * hf) * t_up));
        if (sun_on) { // the sunlight diffused through a thick deck (the octaves above fade out there)
            float mu = fmaxf(l->sun_dir.z, 0.05f);
            float deep = 1.0f - expf(-0.1f * tau_up);
            amb = v3_add(amb, v3s(l->sun_rgb, mu / CL_PI * deep / (1.0f + 0.15f * tau_up / mu) * 0.5f));
        }
        S = v3_add(S, amb);
        float e = expf(-st * dt);
        L = v3_add(L, v3s(S, T * ss * (1.0f - e) / fmaxf(st, 1e-8f)));
        T *= e;
    }
    if (T <= 0.01f) T = 0.0f; // the march stopped there: what is left would let the sun's disc show through a deck

    // Near the horizon the ray crosses tens of km of cloud in steps of a km or more: density() reads the noise's mean
    // there (the coverage's banks stay, no streaks). Only the last couple of degrees, where the haze hides them anyway,
    // become the clouds' mean over the sky: a transmittance from the coverage and the haze's color. (Up to 0.10 this
    // blend covered the 9 degrees above the horizon, most of the sky a camera sees: the clouds seemed missing.)
    float tavg = 1.0f - 0.92f * sat(p->cloud_coverage);
    float w = sat(d.z / 0.04f);
    w = w * w * (3.0f - 2.0f * w);
    if (t_first < 0.0f) {
        if (w >= 1.0f) return v3_zero();
        T = 1.0f, L = v3_zero(), t_first = len;
    }
    // aerial perspective: the far clouds fade into the horizon's haze
    float fade = expf(-t_first / fmaxf(l->haze_distance, 1.0f)) * w;
    float Tm = T * w + tavg * (1.0f - w);
    L = v3_add(v3s(L, fade), v3s(l->haze_rgb, (1.0f - Tm) - fade * (1.0f - T)));
    *trans = Tm;
    return L;
}

float sky_cloud_deck_transmittance(const SkyParams* p) {
    if (!p->clouds) return 1.0f;
    sky_clouds_init();
    float cov = sat(p->cloud_coverage);
    float tau = mean_at(cov, 0.7f) * p->cloud_density * SIGMA_T * p->cloud_thickness; // a column through the layer
    float t = 1.0f - cov + cov / (1.0f + 0.15f * tau);
    // storm cells: the share of the sky they cover seen from the origin (a storm overhead darkens the ground)
    for (int i = 0; i < p->storm.cell_count; i++) {
        const SkyStormCell* c = &p->storm.cell[i];
        float r = c->radius * 1.4f, d = fmaxf(sqrtf(c->x * c->x + c->y * c->y), r);
        float frac = fminf(1.0f, r * r / (2.0f * d * d) * sat((c->top - c->base) / (2.0f * r)) * 2.0f);
        t *= 1.0f - 0.85f * frac;
    }
    return t;
}

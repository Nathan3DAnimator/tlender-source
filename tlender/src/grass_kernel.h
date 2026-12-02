// The grass blades' math, in the common C/GLSL dialect of the kernel (kernel_compat.h): compiled into grass.c (the
// render's blades, the tests) and into shaders/grass.vert (the viewport), so both make the same blades.
//
// A blade grows from a root (grass.c: roots on the surface, per tile, in random order; each one a position, the
// surface normal and a rank u in 0..1) and is a quadratic Bezier p0 (root), p1, p2 (tip), the shape of Jahrmann and
// Wimmer's "Responsive Real-Time Grass Rendering" (2017): the tip leans by the blade's rest lean, the wind (the field's
// breeze plus the scene's force fields from a coarse grid, gusts traveling with it, each blade's sway) and the
// trampled grid (objects that pass push and flatten it), then p1 is put where the blade still rises and both control
// segments are scaled back to the blade's length. The level of detail draws the blades whose rank u is below the
// density kept at their distance, wider, and fades the ones near the cut.
//
// The including side defines, before including this file:
//   GK_PARAM(i)    float i of the field's parameters (GKP_*, grass_params)
//   GK_WIND(i)     float i of the wind grid (4 per cell: wind x, y (m/s, object space), unused, unused)
//   GK_TRAMPLE(i)  kuint i of the trampled grid (one per cell: push x, push y (snorm8), flatten (unorm8), unused)
#ifndef GRASS_KERNEL_H
#define GRASS_KERNEL_H

#include "kernel/kernel_compat.h"

// Parameters (floats)
#define GKP_HEIGHT 0
#define GKP_HEIGHT_RANDOM 1
#define GKP_WIDTH 2
#define GKP_TIP_WIDTH 3
#define GKP_BEND 4
#define GKP_BEND_RANDOM 5
#define GKP_COLOR_ROOT 6   // 3
#define GKP_COLOR_TIP 9    // 3
#define GKP_COLOR_RANDOM 12
#define GKP_DRY 13
#define GKP_DRY_COLOR 14   // 3
#define GKP_INV_PATCH 17
#define GKP_CLUMPING 18
#define GKP_SEED 19
#define GKP_TIME 20        // seconds (the scene's frame / fps)
#define GKP_WIND 21        // 2: the own breeze (m/s, object space)
#define GKP_RESPONSE 23
#define GKP_GUST 24
#define GKP_INV_GUST 25
#define GKP_SWAY 26
#define GKP_LOD_DIST 27
#define GKP_LOD_FALLOFF 28
#define GKP_MAX_DIST 29
#define GKP_SEGS 30        // 4: the segments of each LOD tier
#define GKP_T_ORIGIN 34    // 2: the trampled grid (object space): origin, inverse cell, size
#define GKP_T_INV_CELL 36
#define GKP_T_NX 37
#define GKP_T_NY 38
#define GKP_W_ORIGIN 39    // 2: the wind grid
#define GKP_W_INV_CELL 41
#define GKP_W_NX 42
#define GKP_W_NY 43
#define GKP_ROUGHNESS 44
#define GKP_TRANSLUCENCY 45
#define GKP_HAS_TRAMPLE 46
#define GKP_GUST_SPEED 47  // m/s: how fast the gusts travel
#define GKP_SIZE 48

#define GK_TIERS 4
#define GK_TIER_SHIFT 27u  // the draw's instance index: root index | tier << 27 (grass_gpu.c)
#define GK_ROOT_MASK 0x7ffffffu

KSTRUCT(GkBlade)
struct GkBlade {
    vec3 p0, p1, p2;  // the Bezier (object space)
    vec3 side;        // across the blade (unit)
    float width;      // at the root (m)
    float h;          // length (m)
    vec3 color_root, color_tip;
    float rand;       // per blade, 0..1
};

KFN kuint gk_hash(kuint x) { // lowbias32
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}
KFN float gk_rand(kuint h, kuint k) { return KFLOAT(gk_hash(h ^ (k * 0x9e3779b9u)) >> 8u) * (1.0f / 16777216.0f); }

// Smooth 2D value noise in 0..1 (cubic interpolation of a hashed lattice).
KFN float gk_lattice(int x, int y, kuint seed) {
    return KFLOAT(gk_hash(KUINT(x) * 0x8da6b343u ^ KUINT(y) * 0xd8163841u ^ seed) >> 8u) * (1.0f / 16777216.0f);
}
KFN float gk_noise2(float x, float y, kuint seed) {
    float fx = floorf(x), fy = floorf(y);
    int ix = KINT(fx), iy = KINT(fy);
    float tx = x - fx, ty = y - fy;
    tx = tx * tx * (3.0f - 2.0f * tx);
    ty = ty * ty * (3.0f - 2.0f * ty);
    float a = gk_lattice(ix, iy, seed), b = gk_lattice(ix + 1, iy, seed);
    float c = gk_lattice(ix, iy + 1, seed), d = gk_lattice(ix + 1, iy + 1, seed);
    return kmix(kmix(a, b, tx), kmix(c, d, tx), ty);
}

// The root record's packed word: octahedral normal (8 + 8 bits) and the rank u (16 bits).
KFN vec3 gk_oct_decode(float a, float b) {
    vec3 n = v3(a, b, 1.0f - fabsf(a) - fabsf(b));
    if (n.z < 0.0f) {
        float x = (1.0f - fabsf(b)) * (a >= 0.0f ? 1.0f : -1.0f);
        float y = (1.0f - fabsf(a)) * (b >= 0.0f ? 1.0f : -1.0f);
        n = v3(x, y, n.z);
    }
    return v3_norm(n);
}
KFN vec3 gk_root_normal(kuint w) {
    return gk_oct_decode((KFLOAT(w & 255u) - 128.0f) * (1.0f / 127.0f), (KFLOAT((w >> 8u) & 255u) - 128.0f) * (1.0f / 127.0f));
}
KFN float gk_root_rank(kuint w) { return (KFLOAT(w >> 16u) + 0.5f) * (1.0f / 65536.0f); }

// The density kept at distance d (the LOD: 1 near, (lod / d)^falloff beyond, 0 past the max distance, faded).
KFN float gk_lod_keep(KG_ARG_GK float d) {
    float lod = fmaxf(GK_PARAM(GKP_LOD_DIST), 0.01f);
    float k = d <= lod ? 1.0f : powf(lod / d, fmaxf(GK_PARAM(GKP_LOD_FALLOFF), 0.0f));
    float md = GK_PARAM(GKP_MAX_DIST);
    if (md > 0.0f) k *= ksaturate((md - d) / (0.1f * md));
    return k;
}

// The grids at a point of the surface (object space xy): the wind (m/s), the push (xy) and flatten (z) of the trample.
KFN vec3 gk_wind_at(KG_ARG_GK vec3 p) {
    float nx = GK_PARAM(GKP_W_NX), ny = GK_PARAM(GKP_W_NY);
    if (nx < 1.0f || ny < 1.0f) return v3(0.0f, 0.0f, 0.0f);
    float inv = GK_PARAM(GKP_W_INV_CELL);
    float gx = (p.x - GK_PARAM(GKP_W_ORIGIN)) * inv - 0.5f, gy = (p.y - GK_PARAM(GKP_W_ORIGIN + 1)) * inv - 0.5f;
    gx = clampf(gx, 0.0f, nx - 1.0f), gy = clampf(gy, 0.0f, ny - 1.0f);
    int x0 = KINT(floorf(gx)), y0 = KINT(floorf(gy));
    int x1 = KINT(fminf(KFLOAT(x0 + 1), nx - 1.0f)), y1 = KINT(fminf(KFLOAT(y0 + 1), ny - 1.0f));
    float tx = gx - KFLOAT(x0), ty = gy - KFLOAT(y0);
    int n = KINT(nx);
    int c00 = (y0 * n + x0) * 4, c10 = (y0 * n + x1) * 4, c01 = (y1 * n + x0) * 4, c11 = (y1 * n + x1) * 4;
    float wx = kmix(kmix(GK_WIND(c00), GK_WIND(c10), tx), kmix(GK_WIND(c01), GK_WIND(c11), tx), ty);
    float wy = kmix(kmix(GK_WIND(c00 + 1), GK_WIND(c10 + 1), tx), kmix(GK_WIND(c01 + 1), GK_WIND(c11 + 1), tx), ty);
    return v3(wx, wy, 0.0f);
}
KFN vec3 gk_unpack_trample(kuint w) {
    float x = KFLOAT(w & 255u), y = KFLOAT((w >> 8u) & 255u);
    x = x >= 128.0f ? x - 256.0f : x;
    y = y >= 128.0f ? y - 256.0f : y;
    return v3(fmaxf(x / 127.0f, -1.0f), fmaxf(y / 127.0f, -1.0f), KFLOAT((w >> 16u) & 255u) / 255.0f);
}
KFN vec3 gk_trample_at(KG_ARG_GK vec3 p) {
    if (GK_PARAM(GKP_HAS_TRAMPLE) < 0.5f) return v3(0.0f, 0.0f, 0.0f);
    float nx = GK_PARAM(GKP_T_NX), ny = GK_PARAM(GKP_T_NY), inv = GK_PARAM(GKP_T_INV_CELL);
    float gx = (p.x - GK_PARAM(GKP_T_ORIGIN)) * inv - 0.5f, gy = (p.y - GK_PARAM(GKP_T_ORIGIN + 1)) * inv - 0.5f;
    if (gx < -0.5f || gy < -0.5f || gx > nx - 0.5f || gy > ny - 0.5f) return v3(0.0f, 0.0f, 0.0f);
    gx = clampf(gx, 0.0f, nx - 1.0f), gy = clampf(gy, 0.0f, ny - 1.0f);
    int x0 = KINT(floorf(gx)), y0 = KINT(floorf(gy));
    int x1 = KINT(fminf(KFLOAT(x0 + 1), nx - 1.0f)), y1 = KINT(fminf(KFLOAT(y0 + 1), ny - 1.0f));
    float tx = gx - KFLOAT(x0), ty = gy - KFLOAT(y0);
    int n = KINT(nx);
    vec3 a = gk_unpack_trample(GK_TRAMPLE(y0 * n + x0)), b = gk_unpack_trample(GK_TRAMPLE(y0 * n + x1));
    vec3 c = gk_unpack_trample(GK_TRAMPLE(y1 * n + x0)), d = gk_unpack_trample(GK_TRAMPLE(y1 * n + x1));
    return v3_mix(v3_mix(a, b, tx), v3_mix(c, d, tx), ty);
}

// The blade of root `id` at p (object space, surface normal n): its shape at the parameters' time.
KFN GkBlade gk_blade(KG_ARG_GK vec3 p, vec3 n, kuint id) {
    GkBlade b;
    kuint seed = KUINT(GK_PARAM(GKP_SEED));
    kuint h = gk_hash(id * 0x2c1b3c6du ^ seed);
    float r0 = gk_rand(h, 1u), r1 = gk_rand(h, 2u), r2 = gk_rand(h, 3u), r3 = gk_rand(h, 4u), r4 = gk_rand(h, 5u);
    b.rand = r0;
    // grass grows up: mostly the object's Z, a little the surface's normal
    vec3 up = v3_norm(v3_add(v3_scale(n, 0.35f), v3(0.0f, 0.0f, 0.65f)));
    float clump = gk_noise2(p.x * GK_PARAM(GKP_INV_PATCH) * 2.0f, p.y * GK_PARAM(GKP_INV_PATCH) * 2.0f, seed ^ 0x51ed27u);
    float hl = GK_PARAM(GKP_HEIGHT) * (1.0f - GK_PARAM(GKP_HEIGHT_RANDOM) * r1) *
               (1.0f + 0.35f * GK_PARAM(GKP_CLUMPING) * (clump - 0.5f) * 2.0f);
    b.h = fmaxf(hl, 1e-4f);
    float phi = r2 * K_2PI;
    vec3 face = v3(cosf(phi), sinf(phi), 0.0f);
    face = v3_sub(face, v3_scale(up, v3_dot(face, up)));
    face = v3_len(face) > 1e-6f ? v3_norm(face) : v3(1.0f, 0.0f, 0.0f);
    b.side = v3_norm(v3_cross(up, face));
    b.width = GK_PARAM(GKP_WIDTH) * (0.75f + 0.5f * r3);
    // the tip: rest lean along the blade's face, the wind (breeze + fields, gusts, sway), the trample
    float lean = GK_PARAM(GKP_BEND) * (1.0f - GK_PARAM(GKP_BEND_RANDOM) + 2.0f * GK_PARAM(GKP_BEND_RANDOM) * r4);
    vec3 off = v3_scale(face, lean);
    vec3 w = v3_add(v3(GK_PARAM(GKP_WIND), GK_PARAM(GKP_WIND + 1), 0.0f), v3_scale(gk_wind_at(GK_PASS_GK p), GK_PARAM(GKP_RESPONSE)));
    float ws = v3_len(w);
    float t = GK_PARAM(GKP_TIME);
    if (ws > 1e-4f) {
        vec3 wd = v3_scale(w, 1.0f / ws);
        float ig = GK_PARAM(GKP_INV_GUST);
        float along = (p.x * wd.x + p.y * wd.y) * ig - t * GK_PARAM(GKP_GUST_SPEED) * ig;
        float across = (-p.x * wd.y + p.y * wd.x) * ig * 0.5f;
        float g = gk_noise2(along, across, seed ^ 0x9137u);
        float speed = ws * (1.0f + GK_PARAM(GKP_GUST) * (2.0f * g * g - 0.3f));
        float push = clampf(0.08f * powf(fmaxf(speed, 0.0f), 1.25f), 0.0f, 1.4f);
        float sway = GK_PARAM(GKP_SWAY) * (0.25f + 0.75f * fminf(speed * 0.15f, 1.0f)) *
                     sinf(t * (4.0f + 3.0f * r3) + r0 * K_2PI + along * 2.0f);
        off = v3_add(off, v3_scale(wd, push * (1.0f + 0.35f * sway)));
        off = v3_add(off, v3_scale(b.side, 0.25f * push * sway));
    } else if (GK_PARAM(GKP_SWAY) > 0.0f) {
        off = v3_add(off, v3_scale(face, 0.05f * GK_PARAM(GKP_SWAY) * sinf(t * (1.5f + r3) + r0 * K_2PI)));
    }
    vec3 tr = gk_trample_at(GK_PASS_GK p);
    off = v3_add(off, v3_scale(v3(tr.x, tr.y, 0.0f), 1.6f));
    vec3 tip = v3_add(p, v3_scale(v3_add(up, off), b.h));
    // flattened: the tip down near the ground, along the push (or the lean)
    float fl = ksaturate(tr.z);
    if (fl > 0.0f) {
        vec3 dir = v3_len(v3(tr.x, tr.y, 0.0f)) > 1e-3f ? v3_norm(v3(tr.x, tr.y, 0.0f)) : face;
        vec3 flat_tip = v3_add(p, v3_scale(v3_add(v3_scale(dir, 0.95f), v3_scale(up, 0.12f)), b.h));
        tip = v3_mix(tip, flat_tip, fl);
    }
    // p1 where the blade still rises (Jahrmann & Wimmer), then both segments scaled back to the length
    vec3 d = v3_sub(tip, p);
    float hz = v3_dot(d, up);
    if (hz < 0.05f * b.h) tip = v3_add(tip, v3_scale(up, 0.05f * b.h - hz)); // never below the ground
    d = v3_sub(tip, p);
    hz = v3_dot(d, up);
    float lh = v3_len(v3_sub(d, v3_scale(up, hz))) / b.h;
    vec3 p1 = v3_add(p, v3_scale(up, hz * fmaxf(1.0f - lh, 0.05f * fmaxf(lh, 1.0f))));
    float l0 = v3_len(d), l1 = v3_len(v3_sub(p1, p)) + v3_len(v3_sub(tip, p1));
    float len = (2.0f * l0 + l1) * (1.0f / 3.0f);
    float r = len > 1e-6f ? b.h / len : 1.0f;
    b.p0 = p;
    b.p1 = v3_add(p, v3_scale(v3_sub(p1, p), r));
    b.p2 = v3_add(b.p1, v3_scale(v3_sub(tip, p1), r));
    // colors: root to tip, varied per blade, dry patches
    float cr = GK_PARAM(GKP_COLOR_RANDOM);
    float vary = 1.0f + cr * (2.0f * r1 - 1.0f) * 0.5f;
    vec3 croot = v3(GK_PARAM(GKP_COLOR_ROOT), GK_PARAM(GKP_COLOR_ROOT + 1), GK_PARAM(GKP_COLOR_ROOT + 2));
    vec3 ctip = v3(GK_PARAM(GKP_COLOR_TIP), GK_PARAM(GKP_COLOR_TIP + 1), GK_PARAM(GKP_COLOR_TIP + 2));
    vec3 dry = v3(GK_PARAM(GKP_DRY_COLOR), GK_PARAM(GKP_DRY_COLOR + 1), GK_PARAM(GKP_DRY_COLOR + 2));
    float ip = GK_PARAM(GKP_INV_PATCH);
    float pn = 0.65f * gk_noise2(p.x * ip, p.y * ip, seed ^ 0x2545fu) + 0.35f * gk_noise2(p.x * ip * 3.1f, p.y * ip * 3.1f, seed ^ 0x77u);
    float dr = GK_PARAM(GKP_DRY);
    float dryk = dr > 0.0f ? ksmoothstep(1.0f - dr - 0.12f, 1.0f - dr + 0.12f, pn) : 0.0f;
    dryk = ksaturate(dryk + cr * 0.25f * (r4 - 0.5f));
    ctip = v3_scale(v3_mix(ctip, dry, dryk), vary);
    croot = v3_scale(v3_mix(croot, v3_scale(dry, 0.5f), dryk * 0.6f), vary);
    b.color_root = croot;
    b.color_tip = v3_mix(ctip, v3_scale(ctip, 1.15f), cr * (r0 - 0.5f));
    return b;
}

// A point of the blade at t (0 root .. 1 tip) and k (-1 .. 1 across), its normal (not facing anything: two-sided), the
// width scaled by wscale (the LOD's wider far blades).
KFN vec3 gk_point(GkBlade b, float t, float k, float tip_width, float wscale) {
    float u = 1.0f - t;
    vec3 c = v3_add(v3_add(v3_scale(b.p0, u * u), v3_scale(b.p1, 2.0f * u * t)), v3_scale(b.p2, t * t));
    float w = b.width * wscale * kmix(1.0f, tip_width, powf(t, 1.4f));
    return v3_add(c, v3_scale(b.side, 0.5f * w * k));
}
KFN vec3 gk_tangent(GkBlade b, float t) {
    vec3 d = v3_add(v3_scale(v3_sub(b.p1, b.p0), 2.0f * (1.0f - t)), v3_scale(v3_sub(b.p2, b.p1), 2.0f * t));
    return v3_len(d) > 1e-9f ? v3_norm(d) : v3(0.0f, 0.0f, 1.0f);
}
// The blade's normal at t, tilted across the width (k) so a flat blade shades rounded.
KFN vec3 gk_normal(GkBlade b, float t, float k) {
    vec3 n = v3_cross(b.side, gk_tangent(b, t));
    n = v3_len(n) > 1e-9f ? v3_norm(n) : v3(0.0f, 0.0f, 1.0f);
    return v3_norm(v3_add(n, v3_scale(b.side, 0.45f * k)));
}
// The level of detail of one blade: its width factor (0: not drawn) from the density kept at its distance and its
// rank u: the blades kept are wider (the field keeps its cover), the ones near the cut fade.
KFN float gk_lod_width(float keep, float u) {
    if (!(u < keep)) return 0.0f;
    float fade = ksaturate((keep - u) / fmaxf(0.15f * keep, 1e-4f));
    return fminf(1.0f / sqrtf(fmaxf(keep, 1e-4f)), 3.0f) * fade;
}
// Blades seen edge-on get wider (s: |dot(side, toward the eye)|), so they don't vanish.
KFN float gk_edge_widen(float s) { return 1.0f + 1.2f * s * s; }

KFN vec3 gk_color(GkBlade b, float t) {
    vec3 c = v3_mix(b.color_root, b.color_tip, powf(t, 0.8f));
    return v3_scale(c, kmix(0.45f, 1.0f, sqrtf(t))); // darker near the ground (the blades around shade it)
}

#endif

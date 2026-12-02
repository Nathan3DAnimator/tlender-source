// The World (Cycles' background), shared by the CPU and GPU renderers:
//   - a ray that leaves the scene sees the World's radiance: the constant KD_WORLD, or the surface program of the
//     World's material record (KD_WORLD_MAT, a Background's emission), which the integrator evaluates at its one shader
//     call site like a surface (shading_setup_background: P is the direction, as Cycles' shader_setup_from_background);
//   - a World that is not one color is also a light (KLIGHT_BACKGROUND, Cycles' background light), sampled by an
//     importance map made on the CPU (render.c): the radiance averaged over each cell of an equirectangular grid, the
//     rows' CDF (marginal) and each row's CDF (conditional), with the cells weighted by luminance times the solid angle
//     they cover. Light sampling takes the cell's average radiance (no shader call: the SVM interpreter is inlined at
//     every call site); rays that reach the World by BSDF sampling evaluate the shader, with MIS between the two.
// Map layout at KD_WORLD_MAP (W columns, H rows): marginal CDF (H + 1), conditional CDFs (H x (W + 1)), then the cells'
// radiance (H x W x 3, row-major, row 0 at -Z).
#ifndef KERNEL_WORLD_H
#define KERNEL_WORLD_H

#include "kernel_globals.h"

// Blender's equirectangular projection (Cycles' direction_to_equirectangular): u = 0.5 at +X, growing clockwise seen
// from above; v = 0 straight down, 1 straight up.
KFN float2 direction_to_equirectangular(vec3 d) {
    float u = -atan2f(d.y, d.x) * (0.5f * K_1_PI) + 0.5f;
    float v = atan2f(d.z, sqrtf(d.x * d.x + d.y * d.y)) * K_1_PI + 0.5f;
    return make_float2(u, v);
}

KFN vec3 equirectangular_to_direction(float u, float v) {
    float phi = K_PI * (1.0f - 2.0f * u), theta = K_PI * (v - 0.5f); // azimuth, elevation
    float c = cosf(theta);
    return v3(c * cosf(phi), c * sinf(phi), sinf(theta));
}

// Cycles' direction_to_mirrorball: a chrome ball photographed from -Y.
KFN float2 direction_to_mirrorball(vec3 d) {
    d.y -= 1.0f;
    float div = 2.0f * sqrtf(fmaxf(-0.5f * d.y, 0.0f));
    if (div > 0.0f) d = v3_scale(d, 1.0f / div);
    return make_float2(0.5f * (d.x + 1.0f), 0.5f * (d.z + 1.0f));
}

KFN bool world_has_program(KG_ARG) { return KERNEL_FEATURE_SVM != 0 && kd_int(kg, KD_WORLD_MAT) >= 0; }

// Shading data of the World seen along d (Cycles' shader_setup_from_background).
KFN ShadingData shading_setup_background(KG_ARG, vec3 d) {
    ShadingData sd;
    sd.P = d;
    sd.Po = d; // Generated and Object coordinates of the World: the direction, as Cycles
    sd.N = v3_neg(d);
    sd.Ng = sd.N;
    sd.wo = sd.N;
    sd.dPdu = v3(1.0f, 0.0f, 0.0f);
    sd.uv = make_float2(0.0f, 0.0f);
    sd.generated = d;
    sd.backfacing = false;
    sd.mat = kd_int(kg, KD_WORLD_MAT);
    sd.object = -1;
    sd.prim = -1;
    sd.light = -1;
    sd.info = -1;
    sd.kind = KPRIM_BACKGROUND;
    sd.ray_t = K_INF;
    sd.dudP = v3_zero();
    sd.dvdP = v3_zero();
    sd.footprint = 0.0f;
    sd.path_flag = 0;
    sd.ray_depth = sd.diffuse_depth = sd.glossy_depth = sd.transmission_depth = sd.transparent_depth = 0;
    return sd;
}

KFN int world_map_cell(KG_ARG, vec3 d, int W, int H) {
    float2 uv = direction_to_equirectangular(d);
    int x = kmini(kmaxi(KINT(floorf(uv.x * KFLOAT(W))), 0), W - 1);
    int y = kmini(kmaxi(KINT(floorf(uv.y * KFLOAT(H))), 0), H - 1);
    return y * W + x;
}

// The map's (cell-averaged) radiance along d: what light sampling and Render X's cache prepass use; the constant
// world without a map.
KFN vec3 world_map_radiance(KG_ARG, vec3 d) {
    int m = kd_int(kg, KD_WORLD_MAP);
    if (m < 0 || !world_has_program(kg)) return kd_vec3(kg, KD_WORLD);
    int W = kd_int(kg, KD_WORLD_MAP_W), H = kd_int(kg, KD_WORLD_MAP_H);
    return kfetch3(kg, m + (H + 1) + H * (W + 1) + 3 * world_map_cell(kg, d, W, H));
}

// Solid angle pdf of the background light sampling direction d (not including the light's selection probability).
KFN float world_light_pdf(KG_ARG, vec3 d) {
    int m = kd_int(kg, KD_WORLD_MAP);
    if (m < 0) return 0.0f;
    int W = kd_int(kg, KD_WORLD_MAP_W), H = kd_int(kg, KD_WORLD_MAP_H);
    int c = world_map_cell(kg, d, W, H), y = c / W, x = c - y * W;
    float py = kfetch(kg, m + y + 1) - kfetch(kg, m + y);
    int row = m + (H + 1) + y * (W + 1);
    float px = kfetch(kg, row + x + 1) - kfetch(kg, row + x);
    float cos_e = sqrtf(fmaxf(d.x * d.x + d.y * d.y, 0.0f)) / fmaxf(v3_len(d), 1e-20f);
    float denom = 2.0f * K_PI * K_PI * fmaxf(cos_e, 1e-6f);
    return py * px * KFLOAT(W) * KFLOAT(H) / denom;
}

// Index of the CDF interval [cdf[i], cdf[i + 1]) holding u, i in 0..n - 1 (binary search over n + 1 entries).
KFN int world_cdf_find(KG_ARG, int cdf, int n, float u) {
    int lo = 0, hi = n - 1;
    for (int k = 0; k < 32; k++) {
        if (lo >= hi) break;
        int mid = (lo + hi) / 2;
        if (kfetch(kg, cdf + mid + 1) <= u) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

KFN LightSample world_light_sample(KG_ARG, float2 u) {
    LightSample s;
    s.valid = false;
    s.wi = v3(0.0f, 0.0f, 1.0f);
    s.dist = K_INF;
    s.L = v3_zero();
    s.pdf = 0.0f;
    s.prim = -1;
    s.u = 0.0f;
    s.v = 0.0f;
    int m = kd_int(kg, KD_WORLD_MAP);
    if (m < 0) return s;
    int W = kd_int(kg, KD_WORLD_MAP_W), H = kd_int(kg, KD_WORLD_MAP_H);
    int y = world_cdf_find(kg, m, H, u.y);
    float c0 = kfetch(kg, m + y), c1 = kfetch(kg, m + y + 1);
    float fy = c1 > c0 ? (u.y - c0) / (c1 - c0) : 0.5f;
    int row = m + (H + 1) + y * (W + 1);
    int x = world_cdf_find(kg, row, W, u.x);
    float r0 = kfetch(kg, row + x), r1 = kfetch(kg, row + x + 1);
    float fx = r1 > r0 ? (u.x - r0) / (r1 - r0) : 0.5f;
    float uu = (KFLOAT(x) + ksaturate(fx)) / KFLOAT(W), vv = (KFLOAT(y) + ksaturate(fy)) / KFLOAT(H);
    s.wi = equirectangular_to_direction(uu, vv);
    float cos_e = cosf(K_PI * (vv - 0.5f));
    s.pdf = (c1 - c0) * (r1 - r0) * KFLOAT(W) * KFLOAT(H) / (2.0f * K_PI * K_PI * fmaxf(cos_e, 1e-6f));
    s.L = kfetch3(kg, m + (H + 1) + H * (W + 1) + 3 * (y * W + x));
    s.valid = s.pdf > 0.0f;
    return s;
}

#endif

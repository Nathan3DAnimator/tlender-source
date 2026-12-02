// The rain on the surfaces (rain.h), shared by the CPU and GPU renderers: whether the rain reaches a point (the height
// map seen along the rain, read by world position from the rain's block), how wet it is now (the wetness mask: since
// when the cell's first surface is what it is, and how wet it was then; a surface the rain no longer reaches drying),
// the puddles (filled depressions with their water level rising over time) with their ripples, the splashes of the
// drops hitting the ground, the water running down the slopes, and the drops on the walls and windows (Rain Drops:
// small drops staying, bigger ones running down by irregular paths and leaving a trail, always down in the world).
// Used by the Rain Info, Wet Surface and Rain Drops nodes and, with "wet every material", by SVM_OP_RAIN_WET: every
// surface's closure made wet at the end of its program (diffuse lobes darker, glossy lobes sharper, a water coat on
// top, glass seen through the drops).
#ifndef KERNEL_RAIN_H
#define KERNEL_RAIN_H

#include "kernel_closure.h"
#include "kernel_rain_types.h"
#include "kernel_svm_tex.h"

KSTRUCT(RainSurface)
struct RainSurface {
    float wet;     // 0..1: how wet (the reached surfaces, by the time since the rain or their change started)
    float puddle;  // 0..1: standing water
    float flow;    // 0..1: where the running water gathers
    float streak;  // 0..1: rivulets running down a slope
    float exposed; // 0..1: the rain reaches the point
    vec3 N;        // the normal with the ripples, the splashes and the rivulets
    // wave 0.11
    float snow;    // 0..1: the snow cover
    float drops;   // 0..1: water of a moving object's drops and trails here (rain_obj.c; 0 elsewhere)
    vec3 Nd;       // the normal through them
    bool moving;   // the point is on a moving object (its own wetness, no puddles)
};

KFN RainSurface rain_surface_none(vec3 N) {
    RainSurface r;
    r.wet = r.puddle = r.flow = r.streak = r.exposed = r.snow = r.drops = 0.0f;
    r.N = N;
    r.Nd = N;
    r.moving = false;
    return r;
}

KFN float rain_f(KG_ARG, int b, int i) { return kfetch(kg, b + i); }

KFN float2 rain_uv(KG_ARG, int b, vec3 P) {
    float size = fmaxf(rain_f(kg, b, RAIN_SIZE), 1e-6f);
    float x = P.x + rain_f(kg, b, RAIN_SHEAR) * P.z, y = P.y + rain_f(kg, b, RAIN_SHEAR + 1) * P.z;
    return make_float2((x - rain_f(kg, b, RAIN_X0)) / size, (y - rain_f(kg, b, RAIN_Y0)) / size);
}

// The cell of the map above P (-1 outside the map: the open sky).
KFN int rain_cell_at(KG_ARG, int b, vec3 P) {
    float2 uv = rain_uv(kg, b, P);
    if (uv.x < 0.0f || uv.y < 0.0f || uv.x >= 1.0f || uv.y >= 1.0f) return -1;
    int w = kfetch_int(kg, b + RAIN_MAP_W), h = kfetch_int(kg, b + RAIN_MAP_H);
    int cx = KINT(uv.x * KFLOAT(w)), cy = KINT(uv.y * KFLOAT(h));
    cx = cx < w - 1 ? cx : w - 1;
    cy = cy < h - 1 ? cy : h - 1;
    return cy * w + cx;
}

KFN int rain_cells(KG_ARG, int b) { return b + kfetch_int(kg, b + RAIN_CELLS_AT); }
KFN kuint rain_word(KG_ARG, int b, int cell, int k) { return kfloat_as_uint(kfetch(kg, rain_cells(kg, b) + cell * RAIN_CELL_WORDS + k)); }

KFN float rain_q16(KG_ARG, int b, kuint q) { return rain_f(kg, b, RAIN_Z0) + KFLOAT(q) * (1.0f / 65535.0f) * rain_f(kg, b, RAIN_ZRANGE); }

// Height of the first surface the rain meets above P (-1e30 outside the maps: the open sky): the static map's, or a
// moving object's (all: the higher of both).
KFN float rain_height_cell(KG_ARG, int b, int c, bool all) {
    if (c < 0) return -1e30f;
    float h = rain_q16(kg, b, rain_word(kg, b, c, 0) & 0xffffu);
    kuint dq = all ? rain_word(kg, b, c, 3) & 0xffffu : 0u;
    return dq != 0u ? fmaxf(h, rain_q16(kg, b, dq)) : h;
}
KFN float rain_height(KG_ARG, int b, vec3 P) { return rain_height_cell(kg, b, rain_cell_at(kg, b, P), true); }

// The puddle depth, flow and exposure at P, interpolated between the cells' centers.
KFN vec3 rain_cell_mix(KG_ARG, int b, vec3 P) {
    float2 uv = rain_uv(kg, b, P);
    int w = kfetch_int(kg, b + RAIN_MAP_W), h = kfetch_int(kg, b + RAIN_MAP_H);
    float fx = uv.x * KFLOAT(w) - 0.5f, fy = uv.y * KFLOAT(h) - 0.5f;
    float x0 = floorf(fx), y0 = floorf(fy);
    float tx = fx - x0, ty = fy - y0;
    vec3 r = v3_zero();
    for (int k = 0; k < 4; k++) {
        int cx = KINT(x0) + (k & 1), cy = KINT(y0) + (k >> 1);
        cx = cx < 0 ? 0 : cx > w - 1 ? w - 1 : cx;
        cy = cy < 0 ? 0 : cy > h - 1 ? h - 1 : cy;
        kuint m = rain_word(kg, b, cy * w + cx, 1);
        float wk = ((k & 1) != 0 ? tx : 1.0f - tx) * ((k >> 1) != 0 ? ty : 1.0f - ty);
        r = v3_add(r, v3_scale(v3(KFLOAT(m & 255u), KFLOAT((m >> 8u) & 255u), KFLOAT((m >> 16u) & 255u)), wk * (1.0f / 255.0f)));
    }
    return r;
}

KFN float rain_ramp(float t, float T) { return T <= 0.0f ? 1.0f : ksaturate(t / T); }

// Rings spreading from the drops that hit a puddle: the height's gradient (x, y per m) and the height (z), in a grid of
// cells where drops fall at random times (more often in heavier rain).
KFN vec3 rain_ripples(float px, float py, float t, float strength) {
    float scale = 3.5f; // cells per m
    float qx = px * scale, qy = py * scale;
    float cx = floorf(qx), cy = floorf(qy);
    vec3 r = v3_zero();
    float rate = fmaxf(strength, 0.05f);
    for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++) {
            for (int layer = 0; layer < 2; layer++) {
                kuint h = hash_uint3(KUINT(KINT(cx) + i + 32768), KUINT(KINT(cy) + j + 32768), KUINT(layer + 7));
                float rx = uint_to_float_incl(h), h1 = uint_to_float_incl(hash_uint1(h));
                float h2 = uint_to_float_incl(hash_uint1(hash_uint1(h)));
                float period = (0.6f + 1.4f * h2) / rate;
                float cyc = t / period + h1;
                float tt = (cyc - floorf(cyc)) * period; // seconds since this cell's last drop
                float ex = cx + KFLOAT(i) + 0.15f + 0.7f * rx, ey = cy + KFLOAT(j) + 0.15f + 0.7f * h1;
                float dx = qx - ex, dy = qy - ey;
                float d = sqrtf(dx * dx + dy * dy) + 1e-5f;
                float radius = tt * 1.6f;
                float x = (d - radius) * 7.0f;
                float env = expf(-tt * 2.2f) * ksaturate(1.0f - d / 1.6f);
                if (env < 1e-3f || fabsf(x) > 6.0f) continue;
                float g = expf(-x * x * 0.35f);
                float s = sinf(3.0f * x), c = cosf(3.0f * x);
                float dgdd = 7.0f * (3.0f * c - 0.7f * x * s) * g * env;
                r = v3_add(r, v3(dgdd * dx / d * scale, dgdd * dy / d * scale, s * g * env));
            }
        }
    return r;
}

// The splashes of the drops hitting a surface: in cells of 9 cm, a drop at a random time makes a crown that spreads for
// a tenth of a second and leaves a wet dot that fades in about a second. The crowns' gradient (x, y per m) and the
// dots' wetness (z). One cell per layer: the dot and the crown stay inside it.
KFN vec3 rain_impacts(float px, float py, float t, float rate) {
    float scale = 11.0f;
    vec3 r = v3_zero();
    for (int layer = 0; layer < 2; layer++) {
        float qx = px * scale + 0.5f * KFLOAT(layer), qy = py * scale + 0.31f * KFLOAT(layer);
        float cx = floorf(qx), cy = floorf(qy);
        kuint h = hash_uint3(KUINT(KINT(cx) + 32768), KUINT(KINT(cy) + 32768), KUINT(layer + 41));
        float r0 = uint_to_float_incl(h), r1 = uint_to_float_incl(hash_uint1(h)), r2 = uint_to_float_incl(hash_uint1(hash_uint1(h)));
        float period = (0.35f + 0.9f * r2) / fmaxf(rate, 0.05f);
        float cyc = t / period + r1;
        float tt = (cyc - floorf(cyc)) * period;
        float ex = cx + 0.3f + 0.4f * r0, ey = cy + 0.3f + 0.4f * r1;
        float dx = qx - ex, dy = qy - ey, d = sqrtf(dx * dx + dy * dy) + 1e-5f;
        float dot = (1.0f - ksmoothstep(0.06f, 0.1f + 0.05f * r2, d)) * expf(-tt * 1.5f);
        float x = (d - tt * 2.2f) * 18.0f;
        float env = expf(-tt * 14.0f) * (1.0f - ksmoothstep(0.15f, 0.25f, d));
        float g = expf(-x * x) * env;
        float dg = -36.0f * x * g;
        r = v3(r.x + dg * dx / d * scale, r.y + dg * dy / d * scale, fmaxf(r.z, dot));
    }
    return r;
}

// The splashes on any surface (wave 0.11): the drops come down along the rain's direction `dir`, so where they hit is a
// lattice of the plane across the rain projected onto the surface (fewer on a wall the rain grazes), and each crown
// takes the surface and the angle: round where the drop falls straight onto it, stretched and thrown forward along the
// way the drop was going where it falls slanted (onto a roof, a wall in the wind), bigger on water (`water`: a
// puddle) and by `size`. The crowns' gradient along the surface (world, per m) in g, the wet dots in dot (dots: false
// on a moving surface, where they would slide).
KSTRUCT(RainImpact)
struct RainImpact {
    vec3 g;
    float dot;
};

KFN RainImpact rain_impacts_on(vec3 P, vec3 N, vec3 dir, float t, float rate, float size, float water, bool dots) {
    RainImpact o;
    o.g = v3_zero();
    o.dot = 0.0f;
    float cn = v3_dot(dir, N);
    if (cn > -0.05f) return o; // the rain doesn't come onto this side
    // the plane across the rain
    vec3 e1 = v3_safe_normalize(v3_cross(dir, fabsf(dir.z) < 0.9f ? v3(0.0f, 0.0f, 1.0f) : v3(1.0f, 0.0f, 0.0f)));
    vec3 e2 = v3_cross(dir, e1);
    // the way the drop goes on along the surface, and how slanted it falls (0: straight onto it)
    vec3 tdir = v3_sub(dir, v3_scale(N, cn));
    float slant = v3_len(tdir);
    vec3 fw = slant > 1e-3f ? v3_scale(tdir, 1.0f / slant) : e1;
    vec3 side = v3_cross(N, fw);
    float sz = fmaxf(size, 0.05f) * (1.0f + 0.6f * water);
    float scale = 11.0f / sz;
    float qa = v3_dot(P, e1) * scale, qb = v3_dot(P, e2) * scale;
    for (int layer = 0; layer < 2; layer++) {
        float ua = qa + 0.5f * KFLOAT(layer), ub = qb + 0.31f * KFLOAT(layer);
        float cx = floorf(ua), cy = floorf(ub);
        kuint h = hash_uint3(KUINT(KINT(cx) + 32768), KUINT(KINT(cy) + 32768), KUINT(layer + 41));
        float r0 = uint_to_float_incl(h), r1 = uint_to_float_incl(hash_uint1(h)), r2 = uint_to_float_incl(hash_uint1(hash_uint1(h)));
        float period = (0.35f + 0.9f * r2) / fmaxf(rate * fmaxf(-cn, 0.1f), 0.05f);
        float cyc = t / period + r1;
        float tt = (cyc - floorf(cyc)) * period;
        // the impact on the surface: the lattice point moved along the rain onto the tangent plane
        vec3 o3 = v3_add(v3_scale(e1, (cx + 0.3f + 0.4f * r0 - ua) / scale), v3_scale(e2, (cy + 0.3f + 0.4f * r1 - ub) / scale));
        vec3 u = v3_sub(o3, v3_scale(dir, v3_dot(o3, N) / cn)); // impact - P, along the surface
        // in the crown's frame (m * scale): forward along the drop's way, across
        float fa = -v3_dot(u, fw) * scale, fc = -v3_dot(u, side) * scale;
        float stretch = 1.0f + 1.8f * slant;
        float ax = (fa - tt * 1.6f * slant) / stretch; // thrown forward as it spreads
        float d = sqrtf(ax * ax + fc * fc) + 1e-5f;
        float back = fa < 0.0f ? 1.0f - 0.75f * slant : 1.0f; // little goes back up the slope
        if (dots) o.dot = fmaxf(o.dot, (1.0f - ksmoothstep(0.06f, 0.1f + 0.05f * r2, d)) * expf(-tt * 1.5f));
        float x = (d - tt * 2.2f * (1.0f + 0.5f * water)) * 18.0f;
        float env = expf(-tt * 14.0f) * (1.0f - ksmoothstep(0.15f, 0.25f + 0.1f * water, d)) * back;
        float g = expf(-x * x) * env;
        float dg = -36.0f * x * g;
        // d(d)/d(P) along the surface: the crown's frame back to the world
        vec3 gd = v3_add(v3_scale(fw, ax / (d * stretch)), v3_scale(side, fc / d));
        o.g = v3_add(o.g, v3_scale(gd, dg * scale));
    }
    return o;
}

KFN float rain_vnoise(float x, float y) {
    float x0 = floorf(x), y0 = floorf(y), fx = x - x0, fy = y - y0;
    float u = fx * fx * (3.0f - 2.0f * fx), v = fy * fy * (3.0f - 2.0f * fy);
    kuint ix = KUINT(KINT(x0) + 65536), iy = KUINT(KINT(y0) + 65536);
    float a = uint_to_float_incl(hash_uint2(ix, iy)), b2 = uint_to_float_incl(hash_uint2(ix + 1u, iy));
    float c = uint_to_float_incl(hash_uint2(ix, iy + 1u)), d = uint_to_float_incl(hash_uint2(ix + 1u, iy + 1u));
    return a + (b2 - a) * u + (c - a) * v + (a - b2 - c + d) * u * v;
}

// --- Drops on a surface (Rain Drops) ---
// A drop: a cap of water on the surface (u across, v down the surface, in the texture's units).
KSTRUCT(RainCap)
struct RainCap {
    float h;      // the cap's height, 0..1
    float gu, gv; // the slope of the water's surface (height over distance)
    float c;      // coverage
};

KFN RainCap rain_cap_none(void) {
    RainCap o;
    o.h = o.gu = o.gv = o.c = 0.0f;
    return o;
}

// A cap of radius r at (cu, cv), stretched by `up` above its center (a running drop's tail) and a little flattened
// below, at strength amp: the contact angle of water on glass (the rim ~60°).
KFN RainCap rain_cap(float u, float v, float cu, float cv, float r, float up, float amp) {
    RainCap o = rain_cap_none();
    float du = u - cu, dv = v - cv;
    float sv = dv < 0.0f ? up : 0.85f;
    float ev = dv / sv;
    float q2 = (du * du + ev * ev) / (r * r);
    if (q2 >= 1.0f || amp <= 0.0f) return o;
    float s = sqrtf(1.0f - q2), sc = fmaxf(s, 0.2f);
    o.h = s * amp;
    o.gu = -0.6f * du / (r * sc) * amp;
    o.gv = -0.6f * ev / (sv * r * sc) * amp;
    o.c = ksaturate((1.0f - q2) * 10.0f) * amp;
    return o;
}

KFN RainCap rain_cap_max(RainCap a, RainCap b) {
    RainCap o = b.h > a.h ? b : a;
    o.c = fmaxf(a.c, b.c);
    return o;
}

// The drops that stay (a grid of `cell` units: a drop in some cells, landing and gone after a while).
KFN RainCap rain_static_drops(float u, float v, float t, float cell, float density, kuint seed) {
    float qu = u / cell, qv = v / cell;
    float cu = floorf(qu), cv = floorf(qv);
    kuint h = hash_uint3(KUINT(KINT(cu) + 32768), KUINT(KINT(cv) + 32768), seed);
    float r0 = uint_to_float_incl(h);
    h = hash_uint1(h);
    float r1 = uint_to_float_incl(h);
    h = hash_uint1(h);
    float r2 = uint_to_float_incl(h);
    h = hash_uint1(h);
    float r3 = uint_to_float_incl(h);
    h = hash_uint1(h);
    float r4 = uint_to_float_incl(h);
    if (r0 >= density) return rain_cap_none();
    float life = 6.0f + 18.0f * r4;
    float ph = t / life + r3;
    ph = ph - floorf(ph);
    float amp = ksmoothstep(0.0f, 0.03f, ph) * (1.0f - ksmoothstep(0.88f, 1.0f, ph));
    float rad = 0.1f + 0.25f * r2 * r2; // mostly small, a few big ones; inside the cell (no cut circles)
    return rain_cap(qu, qv, cu + rad + (1.0f - 2.0f * rad) * r1, cv + rad + (1.0f - 2.0f * rad) * r3, rad, 1.0f, amp);
}

// Where a running drop's path is across its column at v (units from the column's middle): a wandering line.
KFN float rain_path(float v, float col, float seg) {
    return (rain_vnoise(v * 0.23f + col * 7.31f, seg * 3.7f) - 0.5f) * 1.5f + (rain_vnoise(v * 0.9f + col * 1.3f, seg * 1.1f + 5.0f) - 0.5f) * 0.35f;
}

KSTRUCT(RainDrops)
struct RainDrops {
    float height; // 0..1: the water's height (the drops)
    float drops;  // coverage of the drops
    float trail;  // the wet trails the running drops leave
    float wet;    // water on the surface: drops and trails
    vec3 N;       // the normal through the water
};

// The drops on a surface at P (world, m) with normal N at time t: size is the cells' (m); density of the drops that
// stay, running of the ones that run down (in columns of 3.4 cells, one drop per 16 cells of a column at a time,
// holding and slipping), speed (1: ~5 cm/s), trail (how much water they leave), strength (of the normal). Down is the
// world's -Z projected on the surface: nothing runs on a flat one.
KFN RainDrops rain_drops(vec3 P, vec3 N, float t, float size, float density, float running, float speed, float trail, float strength) {
    RainDrops o;
    o.height = o.drops = o.trail = o.wet = 0.0f;
    o.N = N;
    vec3 down = v3(0.0f, 0.0f, -1.0f);
    vec3 g = v3_sub(down, v3_scale(N, v3_dot(down, N)));
    float gl = v3_len(g);
    vec3 gd = gl > 1e-3f ? v3_scale(g, 1.0f / gl) : v3_safe_normalize(v3_cross(N, fabsf(N.x) < 0.9f ? v3(1.0f, 0.0f, 0.0f) : v3(0.0f, 1.0f, 0.0f)));
    vec3 across = v3_safe_normalize(v3_cross(N, gd));
    float sz = fmaxf(size, 1e-4f);
    float u = v3_dot(P, across) / sz, v = v3_dot(P, gd) / sz;
    RainCap best = rain_static_drops(u, v, t, 1.0f, density, 1013u);
    best = rain_cap_max(best, rain_static_drops(u + 0.37f, v + 0.61f, t, 0.62f, density * 0.8f, 2029u));
    float run = running * ksaturate((gl - 0.25f) / 0.35f);
    float wipe = 0.0f, tr = 0.0f;
    RainCap rd = rain_cap_none(), drp = rain_cap_none();
    if (run > 0.0f) {
        float CW = 3.4f, CH = 16.0f;
        float col = floorf(u / CW), seg = floorf(v / CH);
        kuint hc = hash_uint3(KUINT(KINT(col) + 32768), KUINT(KINT(seg) + 32768), 3307u);
        float a0 = uint_to_float_incl(hc);
        hc = hash_uint1(hc);
        float a1 = uint_to_float_incl(hc);
        hc = hash_uint1(hc);
        float a2 = uint_to_float_incl(hc);
        hc = hash_uint1(hc);
        float a3 = uint_to_float_incl(hc);
        if (a0 < run) {
            float sp = fmaxf(speed, 0.0f) * (0.6f + 0.8f * a1) * 0.05f / sz; // units per second
            float period = 1.4f * CH / fmaxf(sp, 1e-3f); // running down the segment, then a while until the next drop
            float ph = t / period + a2;
            ph = ph - floorf(ph);
            float p = ph * 1.4f;
            bool moving = p < 1.0f;
            p = ksaturate(p);
            float f = p - 0.9f * sinf(p * 18.849556f) / 18.849556f; // holding, then slipping: three times a segment
            float vtop = seg * CH;
            float vd = vtop + (0.05f + 0.9f * f) * CH;
            float r = 0.38f + 0.18f * a3;
            float alive = moving ? ksmoothstep(0.0f, 0.06f, p) * (1.0f - ksmoothstep(0.94f, 1.0f, p)) : 0.0f;
            float ucol = (col + 0.5f) * CW;
            rd = rain_cap(u, v, ucol + rain_path(vd, col, seg), vd, r, 1.35f, alive);
            // the trail: above the drop, along the path it took, thinning with age and drying after it left
            if (v < vd && v > vtop) {
                float age = (vd - v) / CH;
                float dist = fabsf(u - ucol - rain_path(v, col, seg));
                float tw = r * (0.3f - 0.14f * age);
                float left = moving ? 1.0f : 1.0f - ksaturate((ph * 1.4f - 1.0f) / 0.4f);
                tr = (1.0f - ksmoothstep(tw * 0.5f, tw, dist)) * ksaturate(trail) * (1.0f - 0.7f * age) * left;
                wipe = (1.0f - ksmoothstep(r * 0.8f, r * 1.15f, dist)) * left;
                // small drops left along it
                float dq = 0.42f;
                float qu = u / dq, qv = v / dq, cu = floorf(qu), cv = floorf(qv);
                kuint ht = hash_uint3(KUINT(KINT(cu) + 32768), KUINT(KINT(cv) + 32768), 4409u);
                float b0 = uint_to_float_incl(ht);
                ht = hash_uint1(ht);
                float b1 = uint_to_float_incl(ht);
                ht = hash_uint1(ht);
                float b2 = uint_to_float_incl(ht);
                float rr = 0.12f + 0.28f * b0;
                if (b0 < 0.5f * ksaturate(trail) && dist < r * 0.75f)
                    drp = rain_cap(qu, qv, cu + rr + (1.0f - 2.0f * rr) * b1, cv + rr + (1.0f - 2.0f * rr) * b2, rr, 1.0f, left);
            }
        }
    }
    best.h *= 1.0f - wipe;
    best.c *= 1.0f - wipe;
    best.gu *= 1.0f - wipe;
    best.gv *= 1.0f - wipe;
    best = rain_cap_max(rain_cap_max(best, rd), drp);
    o.height = best.h;
    o.drops = ksaturate(best.c);
    o.trail = ksaturate(tr);
    o.wet = fmaxf(o.drops, 0.8f * o.trail);
    vec3 grad = v3_add(v3_scale(across, best.gu), v3_scale(gd, best.gv));
    o.N = v3_safe_normalize(v3_sub(N, v3_scale(grad, strength)));
    return o;
}

// --- The moving objects (rain_obj.c, wave 0.11) ---
// A point of a moving object: its reference shape (the drops and trails live there), its vertices' own wetness, snow
// and how much the rain reaches them now, and the triangle in both shapes (to turn the reference's directions into the
// world's). rec < 0: not a moving object (the map says how wet it is).
KSTRUCT(RainObjPoint)
struct RainObjPoint {
    int rec;
    vec3 ref;
    float wet, snow, reach;
    float scale;      // m per reference unit
    vec3 r0, r1, r2;  // the triangle in the reference shape
    vec3 p0, p1, p2;  // and in the world
};

KFN RainObjPoint rain_obj_point(KG_ARG, int b, ShadingData sd, int attr) {
    RainObjPoint o;
    o.rec = -1;
    o.ref = v3_zero();
    o.wet = o.snow = o.reach = 0.0f;
    o.scale = 1.0f;
    o.r0 = o.r1 = o.r2 = o.p0 = o.p1 = o.p2 = v3_zero();
    int objs = b > 0 ? kfetch_int(kg, b + RAIN_OBJS) : 0;
    if (objs <= 0 || attr < 0 || sd.prim < 0 || sd.prim >= kd_int(kg, KD_NUM_TRIS) || sd.kind != KPRIM_MESH) return o;
    int tab = kd_int(kg, KD_ATTR_OFFSET);
    int base = tab > 0 && attr < kfetch_int(kg, tab) ? kfetch_int(kg, tab + 1 + attr) : -1;
    if (base < 0) return o;
    int at = base + sd.prim * 12;
    kuint w0 = kfloat_as_uint(kfetch(kg, at + 3)), w1 = kfloat_as_uint(kfetch(kg, at + 7)), w2 = kfloat_as_uint(kfetch(kg, at + 11));
    int slot = KINT(w0 >> 24u) - 1;
    if (slot < 0 || slot >= kfetch_int(kg, b + objs)) return o;
    int rec = b + objs + 1 + slot * RAIN_OBJ_REC;
    KTriangle tri = fetch_triangle(kg, sd.prim);
    vec3 e1 = v3_sub(tri.p1, tri.p0), e2 = v3_sub(tri.p2, tri.p0), d = v3_sub(sd.P, tri.p0);
    float d11 = v3_dot(e1, e1), d12 = v3_dot(e1, e2), d22 = v3_dot(e2, e2);
    float d1 = v3_dot(d, e1), d2 = v3_dot(d, e2), den = d11 * d22 - d12 * d12;
    float b1 = den != 0.0f ? (d22 * d1 - d12 * d2) / den : 0.0f, b2 = den != 0.0f ? (d11 * d2 - d12 * d1) / den : 0.0f;
    b1 = ksaturate(b1);
    b2 = ksaturate(fminf(b2, 1.0f - b1));
    float b0 = 1.0f - b1 - b2;
    o.r0 = kfetch3(kg, at), o.r1 = kfetch3(kg, at + 4), o.r2 = kfetch3(kg, at + 8);
    o.p0 = tri.p0, o.p1 = tri.p1, o.p2 = tri.p2;
    o.ref = v3_add(v3_add(v3_scale(o.r0, b0), v3_scale(o.r1, b1)), v3_scale(o.r2, b2));
    int verts = b + kfetch_int(kg, rec + ROBJ_VERTS), nv = kfetch_int(kg, rec + ROBJ_NV);
    int i0 = KINT(w0 & 0xffffffu), i1 = KINT(w1 & 0xffffffu), i2 = KINT(w2 & 0xffffffu);
    kuint q0 = i0 < nv ? kfloat_as_uint(kfetch(kg, verts + i0)) : 0u;
    kuint q1 = i1 < nv ? kfloat_as_uint(kfetch(kg, verts + i1)) : 0u;
    kuint q2 = i2 < nv ? kfloat_as_uint(kfetch(kg, verts + i2)) : 0u;
    o.wet = (b0 * KFLOAT(q0 & 255u) + b1 * KFLOAT(q1 & 255u) + b2 * KFLOAT(q2 & 255u)) * (1.0f / 255.0f);
    o.snow = (b0 * KFLOAT((q0 >> 8u) & 255u) + b1 * KFLOAT((q1 >> 8u) & 255u) + b2 * KFLOAT((q2 >> 8u) & 255u)) * (1.0f / 255.0f);
    o.reach = (b0 * KFLOAT((q0 >> 16u) & 255u) + b1 * KFLOAT((q1 >> 16u) & 255u) + b2 * KFLOAT((q2 >> 16u) & 255u)) * (1.0f / 255.0f);
    o.scale = fmaxf(kfetch(kg, rec + ROBJ_SCALE), 1e-6f);
    o.rec = rec;
    return o;
}

// A direction in the reference shape as the world's, along the triangle (the deformation carried).
KFN vec3 rain_obj_to_world(RainObjPoint o, vec3 d) {
    vec3 e1 = v3_sub(o.r1, o.r0), e2 = v3_sub(o.r2, o.r0);
    float d11 = v3_dot(e1, e1), d12 = v3_dot(e1, e2), d22 = v3_dot(e2, e2), den = d11 * d22 - d12 * d12;
    if (fabsf(den) < 1e-30f) return v3_zero();
    float a = (d22 * v3_dot(d, e1) - d12 * v3_dot(d, e2)) / den, c = (d11 * v3_dot(d, e2) - d12 * v3_dot(d, e1)) / den;
    return v3_add(v3_scale(v3_sub(o.p1, o.p0), a), v3_scale(v3_sub(o.p2, o.p0), c));
}

// The water of a moving object's drops and trails at the point (the blobs of its record, rain_obj.c): the highest drop's
// cap (0..1) and its slope (a direction in the reference shape times the slope), the trails' wet film (0..1).
KSTRUCT(RainObjWater)
struct RainObjWater {
    float h, film;
    vec3 g;
};

KFN RainObjWater rain_obj_water(KG_ARG, int b, RainObjPoint o) {
    RainObjWater w;
    w.h = w.film = 0.0f;
    w.g = v3_zero();
    if (o.rec < 0) return w;
    float cell = kfetch(kg, o.rec + ROBJ_CELL);
    int nb = kfetch_int(kg, o.rec + ROBJ_NBLOBS);
    if (!(cell > 0.0f) || nb <= 0) return w;
    int nbk = kfetch_int(kg, o.rec + ROBJ_NBUCKETS);
    int grid = b + kfetch_int(kg, o.rec + ROBJ_GRID), blobs = b + kfetch_int(kg, o.rec + ROBJ_BLOBS);
    int cx = KINT(floorf(o.ref.x / cell)), cy = KINT(floorf(o.ref.y / cell)), cz = KINT(floorf(o.ref.z / cell));
    kuint hb = ((KUINT(cx) * 73856093u) ^ (KUINT(cy) * 19349663u) ^ (KUINT(cz) * 83492791u)) & KUINT(nbk - 1);
    kuint s = kfloat_as_uint(kfetch(kg, grid + KINT(hb))), e = kfloat_as_uint(kfetch(kg, grid + KINT(hb) + 1));
    for (kuint k = s; k < e && k < s + 40u; k++) {
        int bi = KINT(kfloat_as_uint(kfetch(kg, grid + nbk + 1 + KINT(k))));
        if (bi >= nb) continue;
        int q = blobs + bi * RAIN_BLOB_WORDS;
        vec3 A = kfetch3(kg, q), B = kfetch3(kg, q + 4);
        float r = kfetch(kg, q + 3), hh = kfetch(kg, q + 7);
        vec3 ab = v3_sub(B, A);
        float l2 = v3_dot(ab, ab);
        float t = l2 > 0.0f ? ksaturate(v3_dot(v3_sub(o.ref, A), ab) / l2) : 0.0f;
        vec3 dq = v3_sub(o.ref, v3_add(A, v3_scale(ab, t)));
        float d2 = v3_dot(dq, dq);
        if (d2 >= r * r) continue;
        float x2 = d2 / (r * r);
        if (hh > 0.0f) {
            float sc = sqrtf(1.0f - x2);
            if (sc > w.h) {
                w.h = sc;
                float dl = sqrtf(d2);
                w.g = dl > 0.0f ? v3_scale(dq, 0.6f * sqrtf(x2) / (fmaxf(sc, 0.2f) * dl)) : v3_zero();
            }
        } else {
            w.film = fmaxf(w.film, -hh * (1.0f - x2));
        }
    }
    return w;
}

// Small beads on a moving object that stay where they landed (the reference shape cut in cells of `cell` units: a
// bead in some, a sphere inside the cell, landing and drying over a while): the water like rain_obj_water's.
KFN RainObjWater rain_obj_beads(vec3 p, float t, float cell, float density) {
    RainObjWater w;
    w.h = w.film = 0.0f;
    w.g = v3_zero();
    vec3 q = v3_scale(p, 1.0f / fmaxf(cell, 1e-6f));
    float cx = floorf(q.x), cy = floorf(q.y), cz = floorf(q.z);
    kuint h = hash_uint3(KUINT(KINT(cx) + 32768), KUINT(KINT(cy) + 32768), KUINT(KINT(cz) + 32768));
    float r0 = uint_to_float_incl(h);
    h = hash_uint1(h);
    float r1 = uint_to_float_incl(h);
    h = hash_uint1(h);
    float r2 = uint_to_float_incl(h);
    h = hash_uint1(h);
    float r3 = uint_to_float_incl(h);
    h = hash_uint1(h);
    float r4 = uint_to_float_incl(h);
    if (r0 >= density) return w;
    float rad = 0.14f + 0.2f * r4 * r4;
    vec3 c = v3(cx + rad + (1.0f - 2.0f * rad) * r1, cy + rad + (1.0f - 2.0f * rad) * r2, cz + rad + (1.0f - 2.0f * rad) * r3);
    vec3 dq = v3_sub(q, c);
    float d2 = v3_dot(dq, dq);
    if (d2 >= rad * rad) return w;
    float life = 8.0f + 16.0f * r4;
    float ph = t / life + r3;
    ph = ph - floorf(ph);
    float amp = ksmoothstep(0.0f, 0.03f, ph) * (1.0f - ksmoothstep(0.9f, 1.0f, ph));
    float x2 = d2 / (rad * rad), sc = sqrtf(1.0f - x2), dl = sqrtf(d2);
    w.h = sc * amp;
    w.g = dl > 0.0f ? v3_scale(dq, 0.6f * amp * sqrtf(x2) / (fmaxf(sc, 0.2f) * dl)) : v3_zero();
    return w;
}

// The snow cover of a surface the snow reaches (exposed), facing up enough and high enough, growing from patches to
// a full cover over the cover time.
KFN float rain_snow_cover(KG_ARG, int b, vec3 P, vec3 N, float exposed, float T) {
    float full = rain_f(kg, b, RAIN_COVER);
    if (full <= 0.0f || T < 0.0f || exposed <= 0.0f) return 0.0f;
    float grow = rain_ramp(T, rain_f(kg, b, RAIN_COVER_TIME)) * full;
    float cs = rain_f(kg, b, RAIN_COVER_COS);
    float up = ksmoothstep(cs - 0.08f, cs + 0.12f, N.z);
    float high = ksmoothstep(rain_f(kg, b, RAIN_COVER_Z) - 0.1f, rain_f(kg, b, RAIN_COVER_Z) + 0.1f, P.z);
    float n = rain_vnoise(P.x * 2.3f, P.y * 2.3f) * 0.6f + rain_vnoise(P.x * 9.0f + 3.1f, P.y * 9.0f) * 0.4f;
    float patchy = ksmoothstep(1.05f - 1.3f * grow, 1.25f - 1.3f * grow, n * 0.7f + up * 0.3f);
    return ksaturate(patchy * up * high * exposed);
}

// The rain at a surface point, from the map (P, N in the world): extra_wet is the mesh's own wetness (the "wetness"
// attribute other simulations write). The wetness comes from what the static map reaches (a character standing on
// wet ground doesn't dry it); the splashes, ripples and rivulets from what the rain reaches now (the moving objects
// cover what is under them).
KFN RainSurface rain_surface(KG_ARG, vec3 P, vec3 N, float extra_wet) {
    int b = kd_int(kg, KD_RAIN_DATA);
    RainSurface r = rain_surface_none(N);
    r.wet = ksaturate(extra_wet);
    if (b <= 0 || (kfetch_int(kg, b + RAIN_FLAGS) & RAINF_ON) == 0) return r;
    float tol = rain_f(kg, b, RAIN_TOL), cell = rain_f(kg, b, RAIN_CELL);
    int ci = rain_cell_at(kg, b, P);
    float Hs = rain_height_cell(kg, b, ci, false), Ha = rain_height_cell(kg, b, ci, true);
    float top_s = ksmoothstep(Hs - tol - 0.5f * tol, Hs - tol, P.z), top = ksmoothstep(Ha - tol - 0.5f * tol, Ha - tol, P.z);
    vec3 dir = kfetch3(kg, b + RAIN_DIR);
    float up = N.z;
    // walls: a step outside the surface, facing the rain
    float side_s = 0.0f, side = 0.0f;
    int co = -1;
    if (up < 0.6f) {
        vec3 Po = v3_add(P, v3_scale(v3(N.x, N.y, 0.0f), 1.5f * cell / fmaxf(sqrtf(N.x * N.x + N.y * N.y), 1e-3f)));
        co = rain_cell_at(kg, b, Po);
        float Hos = rain_height_cell(kg, b, co, false), Hoa = rain_height_cell(kg, b, co, true);
        float facing = ksaturate(-v3_dot(N, dir) * 3.0f + 0.2f);
        side_s = ksmoothstep(Hos - 1.5f * tol, Hos - tol, P.z) * facing;
        side = ksmoothstep(Hoa - 1.5f * tol, Hoa - tol, P.z) * facing;
    }
    float top_es = up > -0.2f ? top_s : 0.0f, top_e = up > -0.2f ? top : 0.0f;
    float exposed_s = fmaxf(top_es, side_s);
    r.exposed = fmaxf(top_e, side);
    float T = rain_f(kg, b, RAIN_TIME), L = rain_f(kg, b, RAIN_WET);
    r.snow = rain_snow_cover(kg, b, P, N, exposed_s, T);
    if (T < 0.0f || L <= 0.0f) return r;
    // the wetness mask of the cell whose surface this is (the one outside, for a wall)
    int hc = side_s > top_es && co >= 0 ? co : ci;
    float since = 0.0f, w0 = 0.0f, cov = -1e30f;
    if (hc >= 0) {
        since = kfetch(kg, rain_cells(kg, b) + hc * RAIN_CELL_WORDS + 2);
        w0 = KFLOAT(rain_word(kg, b, hc, 1) >> 24u) * (1.0f / 255.0f);
        kuint cq = rain_word(kg, b, hc, 0) >> 16u;
        if (cq != 0u) cov = rain_q16(kg, b, cq);
    }
    float wf = since <= 0.0f ? rain_ramp(T, rain_f(kg, b, RAIN_WET_TIME))
                             : w0 + (1.0f - w0) * rain_ramp(T - since, rain_f(kg, b, RAIN_WET_TIME));
    float level = L * wf;
    r.wet = fmaxf(r.wet, level * exposed_s);
    // a surface covered while it rained (a roof moved over it): drying since then
    if (exposed_s < 1.0f && since > 0.0f && P.z <= cov + tol && P.z >= cov - 2.0f * tol)
        r.wet = fmaxf(r.wet, L * w0 * (1.0f - rain_ramp(T - since, rain_f(kg, b, RAIN_DRY_TIME))) * (1.0f - exposed_s));
    if (exposed_s <= 0.0f || level <= 0.0f) return r;
    vec3 m = rain_cell_mix(kg, b, P);
    r.flow = m.y * exposed_s;
    r.wet = fmaxf(r.wet, ksaturate(level * (0.85f + 0.4f * r.flow)) * exposed_s) * (0.75f + 0.25f * m.z);
    // puddles: the water level rises with the time since the rain (or the surface) started
    float fill = rain_f(kg, b, RAIN_PUDDLE) * rain_ramp(since <= 0.0f ? T : T - since, rain_f(kg, b, RAIN_PUDDLE_TIME));
    if (up > 0.85f && fill > 0.0f) {
        float full = m.x * 2.0f; // the depth when full over the puddle depth (0..2)
        float level_w = full - (1.0f - fill) * 1.2f;
        float pud = ksmoothstep(0.0f, 0.25f, level_w);
        pud = fmaxf(pud, ksmoothstep(0.55f, 0.95f, r.flow) * fill * 0.6f); // thin sheets where the water runs
        r.puddle = pud * exposed_s * ksmoothstep(0.85f, 0.95f, up);
        if (r.puddle > 0.0f && rain_f(kg, b, RAIN_RIPPLES) > 0.0f && r.exposed > 0.0f) {
            vec3 g = rain_ripples(P.x, P.y, T, rain_f(kg, b, RAIN_RIPPLES));
            float k = 0.012f * r.puddle * r.exposed;
            r.N = v3_safe_normalize(v3_sub(N, v3(g.x * k, g.y * k, 0.0f)));
        }
    }
    // (the splashes: rain_surface_sd, for this and the moving objects at once)
    // rivulets down the slopes and the walls
    float streaks = rain_f(kg, b, RAIN_STREAKS);
    if (streaks > 0.0f && up < 0.97f && up > -0.5f) {
        vec3 g = v3_sub(v3(0.0f, 0.0f, -1.0f), v3_scale(N, -N.z));
        float gl = v3_len(g);
        if (gl > 0.05f) {
            g = v3_scale(g, 1.0f / gl);
            vec3 across = v3_cross(N, g);
            float s = v3_dot(P, across), a = v3_dot(P, g);
            float speed = 0.6f + 0.8f * gl;
            float n = rain_vnoise(s * 22.0f, a * 1.3f - T * speed) * 0.7f + rain_vnoise(s * 55.0f, a * 3.0f - T * speed * 1.4f) * 0.3f;
            float riv = ksmoothstep(0.62f, 0.8f, n) * streaks * ksaturate(gl * 2.0f) * r.exposed * level;
            r.streak = riv;
            r.wet = fmaxf(r.wet, riv);
            float dn = rain_vnoise(s * 22.0f + 0.05f, a * 1.3f - T * speed) - rain_vnoise(s * 22.0f - 0.05f, a * 1.3f - T * speed);
            r.N = v3_safe_normalize(v3_add(r.N, v3_scale(across, dn * riv * 0.6f)));
        }
    }
    return r;
}

// The rain on a moving object: its wetness and snow kept per vertex, its simulated drops and trails.
KFN RainSurface rain_obj_surface(KG_ARG, int b, RainObjPoint op, vec3 N, float extra_wet) {
    RainSurface r = rain_surface_none(N);
    r.moving = true;
    r.wet = ksaturate(extra_wet);
    if ((kfetch_int(kg, b + RAIN_FLAGS) & RAINF_ON) == 0) return r;
    float T = rain_f(kg, b, RAIN_TIME), L = rain_f(kg, b, RAIN_WET);
    r.exposed = ksaturate(op.reach);
    r.wet = fmaxf(r.wet, op.wet * L);
    r.snow = ksaturate(op.snow * rain_f(kg, b, RAIN_COVER) * 1.15f);
    if (T < 0.0f) return r;
    // its drops: the simulated ones (running, with their trails) and small beads where it is wet
    RainObjWater w = rain_obj_water(kg, b, op);
    float dsz = rain_f(kg, b, RAIN_DROP_SIZE) / op.scale;
    RainObjWater bd = rain_obj_beads(op.ref, T, dsz * 0.6f, (0.25f + 0.45f * rain_f(kg, b, RAIN_DROPS)) * ksaturate(op.wet * 1.5f));
    if (bd.h > w.h) w.h = bd.h, w.g = bd.g;
    r.drops = fmaxf(ksaturate(w.h * 1.6f), w.film);
    r.wet = fmaxf(r.wet, r.drops * L);
    if (w.h > 0.0f) {
        vec3 gw = rain_obj_to_world(op, w.g);
        float gl = v3_len(gw), sl = v3_len(w.g);
        if (gl > 0.0f) r.Nd = v3_safe_normalize(v3_sub(N, v3_scale(gw, sl / gl)));
    }
    if (w.film > 0.0f) r.streak = w.film;
    return r;
}

// The rain at a shading point: a moving object's own (rain_obj_surface), else the map's (rain_surface); then the
// splashes of the drops hitting what the rain reaches now, shaped by the surface and the drop's angle (wet dots where
// the surface stays: on a moving one they would slide). attr: the "tl_rain" attribute's id (-1: none). One call per
// program (kernel_svm.h): the GPU inlines it.
KFN RainSurface rain_surface_sd(KG_ARG, ShadingData sd, vec3 P, vec3 N, float extra_wet, int attr) {
    int b = kd_int(kg, KD_RAIN_DATA);
    RainObjPoint op = rain_obj_point(kg, b, sd, attr);
    RainSurface r = op.rec < 0 ? rain_surface(kg, P, N, extra_wet) : rain_obj_surface(kg, b, op, N, extra_wet);
    if (b <= 0 || (kfetch_int(kg, b + RAIN_FLAGS) & RAINF_ON) == 0) return r;
    float T = rain_f(kg, b, RAIN_TIME), L = rain_f(kg, b, RAIN_WET), splash = rain_f(kg, b, RAIN_SPLASHES);
    if (T >= 0.0f && L > 0.0f && splash > 0.0f && r.exposed > 0.0f && r.puddle < 0.5f) {
        RainImpact sp = rain_impacts_on(P, N, kfetch3(kg, b + RAIN_DIR), T, splash,
                                        rain_f(kg, b, RAIN_SPLASH_SCALE) * (r.moving ? 0.7f : 1.0f), r.puddle, !r.moving);
        float k = r.exposed * ksaturate(splash) * (1.0f - 2.0f * r.puddle);
        r.wet = fmaxf(r.wet, sp.dot * k * L);
        r.N = v3_safe_normalize(v3_sub(r.N, v3_scale(sp.g, 0.004f * k)));
    }
    return r;
}
// Wet Surface: a dry material's color, roughness and normal made wet (as svm_sim_nodes' Wetness: darker by the
// porosity, smoother, a water coat), the puddles' still water on top.
KSTRUCT(WetResult)
struct WetResult {
    vec3 color;
    float roughness;
    float coat, coat_roughness;
    vec3 N, coat_N;
};

KFN WetResult rain_wet(vec3 color, float roughness, float porosity, RainSurface w, vec3 N) {
    WetResult o;
    float k = ksaturate(porosity) * w.wet;
    vec3 c = v3_saturate(color);
    o.color = v3_scale(v3(powf(c.x, 1.0f + 1.5f * k), powf(c.y, 1.0f + 1.5f * k), powf(c.z, 1.0f + 1.5f * k)), 1.0f - 0.35f * k);
    o.color = v3_scale(o.color, 1.0f - 0.55f * w.puddle);
    o.roughness = kmix(kmix(roughness, 0.08f, w.wet), 0.02f, w.puddle);
    o.coat = fmaxf(ksmoothstep(0.35f, 1.0f, w.wet) * 0.8f, w.puddle);
    o.coat_roughness = kmix(0.06f, 0.01f, w.puddle);
    o.N = w.puddle > 0.5f ? w.N : N; // still water hides the surface's bumps
    o.coat_N = w.N;
    return o;
}

// How a surface looks wet (wave 0.11: the Wet node's inputs, or the rain's "wet every material").
KSTRUCT(WetLook)
struct WetLook {
    float wet;       // 0..1: soaked
    float puddle;    // 0..1: standing water (flat ground)
    float drops;     // 0..1: the water of drops on it here
    float porosity;  // 0..1: how much darker the diffuse gets (water fills the pores)
    float rough;     // the glossy lobes' roughness once wet
    float film;      // 0..1: the water film's strength (the coat)
    vec3 Nw, Nd;     // the water's normal (ripples, splashes) and through the drops
};

// The wet look over the lobes [i0, c.n) of a closure (the ones the Wet node's Shader made, or all of them for "wet
// every material"): the diffuse lobes darker (Lagarde's porosity: the water fills the pores and the light scatters
// longer), the glossy ones sharper, glass seen through the drops, and a water coat on top with weight `weight`
// (the energy it reflects taken from the lobes under it).
KFN Closure rain_wet_lobes(KG_ARG, Closure c, ShadingData sd, int i0, WetLook p, float weight) {
    if (p.wet <= 1e-3f && p.puddle <= 1e-3f && p.drops <= 1e-3f) return c;
    float on = ksaturate(p.drops);
    float darkk = ksaturate(p.porosity) / 0.5f; // 0.5: the rain's (the look of "wet every material")
    float dark = (1.0f - 0.45f * darkk * p.wet) * (1.0f - 0.55f * p.puddle) * (1.0f - 0.15f * on);
    float sharp = fmaxf(fmaxf(p.wet * 0.8f, p.puddle), on);
    float ra = kmix(0.0025f, fmaxf(p.rough * p.rough, 1e-4f), 1.0f - fmaxf(p.puddle, on));
    float coat = fmaxf(fmaxf(ksmoothstep(0.35f, 1.0f, p.wet) * 0.8f, p.puddle), 0.9f * on) * ksaturate(p.film);
    vec3 Nw = on > p.puddle ? p.Nd : p.Nw;
    float cos_no = fmaxf(v3_dot(Nw, sd.wo), 1e-4f);
    Lobe water = dielectric_lobe(kg, v3_splat(coat * weight), Nw, sd.dPdu, kmix(kmix(0.06f, 0.01f, fmaxf(p.puddle, on)), p.rough, 0.3f),
                                 0.0f, 0.0f, sd.backfacing ? 1.0f / 1.33f : 1.33f, v3_one(), false, cos_no);
    float alb = v3_max_comp(dielectric_layer_albedo(kg, water, cos_no, false));
    float under = 1.0f - coat * ksaturate(alb);
    float before = 0.0f, after = 0.0f;
    for (int i = 0; i < KMAX_LOBES; i++) {
        if (i >= c.n) break;
        if (i < i0) continue;
        Lobe l = CLOSURE_LOBE(c, i);
        float f = under;
        if (l.type == LOBE_DIFFUSE || l.type == LOBE_SUBSURFACE || l.type == LOBE_SHEEN || l.type == LOBE_TRANSLUCENT) f *= dark;
        if (l.type == LOBE_GGX) {
            l.alpha_x = kmix(l.alpha_x, fminf(l.alpha_x, ra), sharp);
            l.alpha_y = kmix(l.alpha_y, fminf(l.alpha_y, ra), sharp);
        }
        if (l.type == LOBE_GLASS && on > 0.0f) l.N = v3_safe_normalize(v3_add(v3_scale(l.N, 1.0f - on), v3_scale(p.Nd, on))); // through the drops
        before += l.sample_weight;
        l.weight = v3_scale(l.weight, f);
        l.sample_weight *= f;
        after += l.sample_weight;
        CLOSURE_LOBE(c, i) = l;
    }
    // the albedo guide: the part of it these lobes make, scaled as they were
    float total = c.sum_sample_weight;
    float part = total > 0.0f ? ksaturate(before / total) : 1.0f;
    c.albedo = v3_scale(c.albedo, 1.0f - part + part * (before > 0.0f ? after / before : 1.0f));
    c.sum_sample_weight = total - before + after;
    return closure_push(c, water, v3_splat(ksaturate(alb)));
}

// The snow over the lobes [i0, c.n): they show where it doesn't cover, and a snow lobe (a bright, rough diffuse with a
// sheen for the crystals' glints) where it does, with weight `weight`.
KFN Closure rain_snow_lobes(KG_ARG, Closure c, ShadingData sd, int i0, float cover, vec3 color, float weight) {
    if (cover <= 1e-3f) return c;
    float keep = 1.0f - ksaturate(cover);
    float before = 0.0f, after = 0.0f;
    for (int i = 0; i < KMAX_LOBES; i++) {
        if (i >= c.n) break;
        if (i < i0) continue;
        Lobe l = CLOSURE_LOBE(c, i);
        before += l.sample_weight;
        l.weight = v3_scale(l.weight, keep);
        l.sample_weight *= keep;
        after += l.sample_weight;
        CLOSURE_LOBE(c, i) = l;
    }
    float total = c.sum_sample_weight;
    float part = total > 0.0f ? ksaturate(before / total) : 1.0f;
    c.albedo = v3_scale(c.albedo, 1.0f - part + part * keep);
    c.sum_sample_weight = total - before + after;
    float k = ksaturate(cover) * weight;
    c = closure_add_diffuse(kg, c, v3_splat(k * 0.94f), color, 1.0f, sd.N);
    c = closure_add_sheen(kg, c, v3_splat(k * 0.3f), 0.35f, sd.N, sd.wo);
    return c;
}

KFN float rain_wet_mask(WetLook p) { return ksaturate(fmaxf(fmaxf(p.wet, p.puddle), p.drops)); }

// The Snow node's cover without the scene's snow (the Material Preview, a scene of rain or none): Factor over the
// surfaces facing up within Angle, in patches growing with it.
KFN float rain_snow_fallback(vec3 P, vec3 N, float fac, float angle) {
    float cs = cosf(fminf(fmaxf(angle, 0.0f), 1.5707f));
    float n = rain_vnoise(P.x * 2.3f, P.y * 2.3f) * 0.6f + rain_vnoise(P.x * 9.0f + 3.1f, P.y * 9.0f) * 0.4f;
    float up = ksmoothstep(cs - 0.08f, cs + 0.12f, N.z);
    return ksaturate(up * ksmoothstep(1.05f - 1.3f * fac, 1.25f - 1.3f * fac, n * 0.7f + up * 0.3f));
}

#endif

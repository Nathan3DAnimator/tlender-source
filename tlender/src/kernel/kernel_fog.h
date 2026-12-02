// Volumetric fog and light volumes, shared by the path tracers (kernel_integrator.h), the CPU and the GPU, and by the
// Real-Time engine's froxels (shaders/rt_vol.comp), which fill the same structs from their own buffer.
//
// The fog is Unreal's exponential height fog made a participating medium: extinction
//   sigma_t(p) = density * exp(-falloff * (p.z - height)) * noise(p)
// with a gray extinction, an albedo (sigma_s = albedo * sigma_t), a Henyey-Greenstein phase, an emission, and a region:
// the shell between `start` and `distance` around a center (the scene camera when the render was built), so it is the
// same medium for every ray of a render. Along a ray the extinction is A * exp(-B t) (B = falloff * d.z): its optical
// depth is analytic, free flights are sampled by inverting it, and noise is handled by delta tracking against the
// majorant (1 + noise) * (that exponential) and ratio tracking for transmittance: unbiased, no ray marching.
//
// A lamp's volumetric record (KLV_*) holds Unreal's "volumetric scattering intensity" (what it sends into the fog) and,
// like Cinema 4D's visible / volumetric lights, a light volume of its own: a medium inside the lamp's sphere of range R
// (a spot: inside its cone too; an area light: in front of it) that only that lamp lights. It adds the light it scatters
// toward the camera (it doesn't darken what is behind), estimated per ray segment with one equiangular sample (Kulla and
// Fajardo 2012: the pdf follows 1 / distance^2 to the lamp) and one shadow ray.
#ifndef KERNEL_FOG_H
#define KERNEL_FOG_H

#include "kernel_types.h"
#include "kernel_random.h"

#define KFOG_DENSITY 0     // extinction at the base height (1/m)
#define KFOG_HEIGHT 1      // base height (m)
#define KFOG_FALLOFF 2     // 1/m, 0 = the same density at every height
#define KFOG_ALBEDO 3      // 3
#define KFOG_ANISO 6       // Henyey-Greenstein g
#define KFOG_EMISSION 7    // 3: emitted radiance per unit of extinction (Unreal's emissive)
#define KFOG_START 10      // inner radius of the region (m)
#define KFOG_DISTANCE 11   // outer radius (m)
#define KFOG_NOISE 12      // 0..1: how much the noise modulates the density
#define KFOG_NOISE_SCALE 13 // m
#define KFOG_WIND 14       // 3: m/s, the noise moves with it
#define KFOG_TIME 17       // seconds (the scene's frame / fps)
#define KFOG_CENTER 18     // 3: center of the region (the scene camera)
#define KFOG_SIZE 22

#define KLV_SCATTER 0      // what the lamp sends into the fog (1: its light)
#define KLV_DENSITY 1      // scattering coefficient of its light volume (1/m), 0 = none
#define KLV_RANGE 2        // radius of the light volume (m)
#define KLV_ANISO 3        // Henyey-Greenstein g of the light volume
#define KLV_NOISE 4        // 0..1
#define KLV_NOISE_SCALE 5  // m
#define KLV_SHADOWS 6      // int: 1 = shadow rays (objects cut the beams)
#define KLV_SOFT 7         // 0..1: the share of the radius over which the density fades at the edge
#define KLV_SIZE 8

#define RNG_FOG 0x28000000 // + 4 * vertex + k: x free flight, y light volume pick; then the equiangular t and the lamp point

KSTRUCT(KFog)
struct KFog {
    float density, height, falloff;
    vec3 albedo;
    float g;
    vec3 emission;
    float start, dist, noise, noise_scale;
    vec3 wind;
    float time;
    vec3 center;
};

KSTRUCT(KLightVol)
struct KLightVol {
    float scatter, density, range, g, noise, noise_scale, soft;
    bool shadows;
};

KFN KFog fog_empty() {
    KFog f;
    f.density = 0.0f;
    f.height = 0.0f;
    f.falloff = 0.0f;
    f.albedo = v3_one();
    f.g = 0.0f;
    f.emission = v3_zero();
    f.start = 0.0f;
    f.dist = K_INF;
    f.noise = 0.0f;
    f.noise_scale = 1.0f;
    f.wind = v3_zero();
    f.time = 0.0f;
    f.center = v3_zero();
    return f;
}

KFN KLightVol lvol_default() {
    KLightVol v;
    v.scatter = 1.0f;
    v.density = 0.0f;
    v.range = 1.0f;
    v.g = 0.0f;
    v.noise = 0.0f;
    v.noise_scale = 1.0f;
    v.soft = 0.25f;
    v.shadows = true;
    return v;
}

// --- Noise: value noise with a smooth fade, two octaves (0..1, mean ~0.5) -------------------------------------------

KFN float fog_lattice(int x, int y, int z) {
    kuint h = hash_u32(KUINT(x) * 73856093u ^ KUINT(y) * 19349663u ^ KUINT(z) * 83492791u);
    return u32_to_unit(h);
}

KFN float fog_value_noise(vec3 p) {
    float fx = floorf(p.x), fy = floorf(p.y), fz = floorf(p.z);
    int x = KINT(fx), y = KINT(fy), z = KINT(fz);
    float tx = p.x - fx, ty = p.y - fy, tz = p.z - fz;
    tx = tx * tx * (3.0f - 2.0f * tx);
    ty = ty * ty * (3.0f - 2.0f * ty);
    tz = tz * tz * (3.0f - 2.0f * tz);
    float a = kmix(fog_lattice(x, y, z), fog_lattice(x + 1, y, z), tx);
    float b = kmix(fog_lattice(x, y + 1, z), fog_lattice(x + 1, y + 1, z), tx);
    float c = kmix(fog_lattice(x, y, z + 1), fog_lattice(x + 1, y, z + 1), tx);
    float d = kmix(fog_lattice(x, y + 1, z + 1), fog_lattice(x + 1, y + 1, z + 1), tx);
    return kmix(kmix(a, b, ty), kmix(c, d, ty), tz);
}

KFN float fog_fbm(vec3 p) {
    return 0.62f * fog_value_noise(p) + 0.38f * fog_value_noise(v3_add(v3_scale(p, 2.17f), v3(17.3f, 5.1f, 31.7f)));
}

// The noise's factor on the density at p: 1 +- amount, never negative (its majorant: 1 + amount)
KFN float fog_noise_factor(float amount, float scale, vec3 wind, float time, vec3 p) {
    if (amount <= 0.0f) return 1.0f;
    vec3 q = v3_scale(v3_sub(p, v3_scale(wind, time)), 1.0f / fmaxf(scale, 1e-3f));
    float n = 1.0f + amount * (2.0f * fog_fbm(q) - 1.0f);
    return fmaxf(n, 0.0f);
}

// --- The fog medium --------------------------------------------------------------------------------------------------

KFN float fog_height_factor(KFog f, float z) { return expf(clampf(-f.falloff * (z - f.height), -80.0f, 60.0f)); }

KFN float fog_sigma(KFog f, vec3 p) {
    return f.density * fog_height_factor(f, p.z) * fog_noise_factor(f.noise, f.noise_scale, f.wind, f.time, p);
}

// Part k (0, 1) of the ray (o, d) inside the fog's region before tmax: the shell start <= |p - center| <= dist. The
// result's x >= y when there is none.
KFN float2 fog_interval(KFog f, vec3 o, vec3 d, float tmax, int k) {
    vec3 w = v3_sub(o, f.center);
    float b = v3_dot(w, d), c0 = v3_dot(w, w);
    float lo = 0.0f, hi = tmax;
    if (f.dist < 1e29f) {
        float disc = b * b - (c0 - f.dist * f.dist);
        if (disc <= 0.0f) return make_float2(1.0f, 0.0f);
        float s = sqrtf(disc);
        lo = fmaxf(lo, -b - s);
        hi = fminf(hi, -b + s);
    }
    if (lo >= hi) return make_float2(1.0f, 0.0f);
    if (f.start > 0.0f) { // the hole around the center
        float disc = b * b - (c0 - f.start * f.start);
        if (disc > 0.0f) {
            float s = sqrtf(disc), h0 = -b - s, h1 = -b + s;
            if (h1 > lo && h0 < hi) {
                if (k == 0) return h0 > lo ? make_float2(lo, h0) : make_float2(fmaxf(h1, lo), hi);
                return h0 > lo && h1 < hi ? make_float2(h1, hi) : make_float2(1.0f, 0.0f);
            }
        }
    }
    return k == 0 ? make_float2(lo, hi) : make_float2(1.0f, 0.0f);
}

// Optical depth of the fog's height profile (no noise) over [t0, t1] of a ray.
KFN float fog_tau_segment(KFog f, vec3 o, vec3 d, float t0, float t1) {
    if (t1 <= t0 || f.density <= 0.0f) return 0.0f;
    float c0 = f.density * fog_height_factor(f, o.z + d.z * t0);
    float B = f.falloff * d.z, L = t1 - t0;
    float x = fmaxf(B * L, -80.0f);
    if (fabsf(x) < 1e-4f) return c0 * L * (1.0f - 0.5f * x);
    return c0 * (1.0f - expf(-x)) / B;
}

KFN float fog_tau(KFog f, vec3 o, vec3 d, float tmax) {
    float tau = 0.0f;
    for (int k = 0; k < 2; k++) {
        float2 iv = fog_interval(f, o, d, tmax, k);
        if (iv.x < iv.y) tau += fog_tau_segment(f, o, d, iv.x, iv.y);
    }
    return tau;
}

// Where, after t0, the majorant m * (the height profile) reaches optical depth x along the ray; K_INF: never.
KFN float fog_majorant_step(KFog f, vec3 o, vec3 d, float t0, float m, float x) {
    float c0 = m * f.density * fog_height_factor(f, o.z + d.z * t0);
    if (c0 <= 0.0f) return K_INF;
    float B = f.falloff * d.z;
    if (fabsf(B) < 1e-7f) return t0 + x / c0;
    float a = x * B / c0; // 1 - exp(-B dt) = a
    if (a >= 1.0f) return K_INF;
    return t0 - logf(1.0f - a) / B;
}

KFN kuint fog_lcg(kuint s) { return s * 1664525u + 1013904223u; }

// A real collision with the fog along the ray before tmax (delta tracking against the majorant; one step without
// noise), K_INF: none. u: the first free flight's random number; rng: the stream of the rest.
KFN float fog_sample(KFog f, vec3 o, vec3 d, float tmax, float u, kuint rng) {
    if (f.density <= 0.0f) return K_INF;
    float m = 1.0f + fmaxf(f.noise, 0.0f);
    kuint s = rng;
    for (int k = 0; k < 2; k++) {
        float2 iv = fog_interval(f, o, d, tmax, k);
        if (!(iv.x < iv.y)) continue;
        float t = iv.x;
        for (int i = 0; i < 128; i++) {
            float x = -logf(fmaxf(1.0f - u, 1e-12f));
            t = fog_majorant_step(f, o, d, t, m, x);
            s = fog_lcg(s);
            u = u32_to_unit(s);
            if (t >= iv.y) break;
            if (f.noise <= 0.0f) return t;
            vec3 p = v3_madd(o, d, t);
            float n = fog_noise_factor(f.noise, f.noise_scale, f.wind, f.time, p);
            s = fog_lcg(s);
            if (u32_to_unit(s) * m < n) return t;
        }
    }
    return K_INF;
}

// Transmittance of the fog along the ray up to tmax (ratio tracking with noise).
KFN float fog_transmittance(KFog f, vec3 o, vec3 d, float tmax, kuint rng) {
    if (f.density <= 0.0f || tmax <= 0.0f) return 1.0f;
    if (f.noise <= 0.0f) return expf(-fog_tau(f, o, d, tmax));
    float m = 1.0f + f.noise, T = 1.0f;
    kuint s = rng;
    for (int k = 0; k < 2; k++) {
        float2 iv = fog_interval(f, o, d, tmax, k);
        if (!(iv.x < iv.y)) continue;
        float t = iv.x;
        for (int i = 0; i < 128; i++) {
            s = fog_lcg(s);
            float x = -logf(fmaxf(1.0f - u32_to_unit(s), 1e-12f));
            t = fog_majorant_step(f, o, d, t, m, x);
            if (t >= iv.y) break;
            vec3 p = v3_madd(o, d, t);
            T *= 1.0f - fog_noise_factor(f.noise, f.noise_scale, f.wind, f.time, p) / m;
            if (T < 1e-5f) return 0.0f;
        }
    }
    return T;
}

// --- Light volumes ---------------------------------------------------------------------------------------------------

// Interval of the ray inside a convex cone (apex a, axis v, cos of its half angle c > 0) within [lo, hi].
KFN float2 lvol_cone(vec3 o, vec3 d, vec3 a, vec3 v, float c, float lo, float hi) {
    vec3 w = v3_sub(o, a);
    float dv = v3_dot(d, v), wv = v3_dot(w, v), c2 = c * c;
    float qa = dv * dv - c2, qb = 2.0f * (dv * wv - c2 * v3_dot(d, w)), qc = wv * wv - c2 * v3_dot(w, w);
    // breakpoints: the quadric's roots inside [lo, hi]; the cone (one nappe, convex) holds one interval of the line
    float r0 = hi, r1 = hi;
    if (fabsf(qa) > 1e-9f) {
        float disc = qb * qb - 4.0f * qa * qc;
        if (disc > 0.0f) {
            float s = sqrtf(disc);
            float x0 = (-qb - s) / (2.0f * qa), x1 = (-qb + s) / (2.0f * qa);
            r0 = fminf(x0, x1);
            r1 = fmaxf(x0, x1);
        }
    } else if (fabsf(qb) > 1e-12f) {
        r0 = r1 = -qc / qb;
    }
    float br[4];
    br[0] = lo;
    br[1] = clampf(r0, lo, hi);
    br[2] = clampf(r1, lo, hi);
    br[3] = hi;
    float s0 = 1.0f, s1 = 0.0f;
    for (int i = 0; i < 3; i++) {
        float t0 = br[i], t1 = br[i + 1];
        if (t1 - t0 <= 1e-7f) continue;
        vec3 p = v3_sub(v3_madd(o, d, 0.5f * (t0 + t1)), a);
        bool inside = v3_dot(p, v) >= c * v3_len(p);
        if (!inside) continue;
        if (s0 > s1) {
            s0 = t0;
            s1 = t1;
        } else if (fabsf(t0 - s1) < 1e-6f) {
            s1 = t1;
        }
    }
    return make_float2(s0, s1);
}

// The ray inside lamp l's light volume of radius R before tmax (x >= y: it misses it).
KFN float2 lvol_interval(KLight l, KLightVol v, vec3 o, vec3 d, float tmax) {
    if (l.type == KLIGHT_SUN || l.type == KLIGHT_TRIANGLE || l.type == KLIGHT_BACKGROUND || v.density <= 0.0f || v.range <= 0.0f)
        return make_float2(1.0f, 0.0f);
    vec3 w = v3_sub(o, l.P);
    float b = v3_dot(w, d), disc = b * b - (v3_dot(w, w) - v.range * v.range);
    if (disc <= 0.0f) return make_float2(1.0f, 0.0f);
    float s = sqrtf(disc);
    float lo = fmaxf(-b - s, 0.0f), hi = fminf(-b + s, tmax);
    if (lo >= hi) return make_float2(1.0f, 0.0f);
    if (l.type == KLIGHT_SPOT && l.cos_half > 1e-3f) return lvol_cone(o, d, l.P, l.dir, l.cos_half, lo, hi);
    if (l.type == KLIGHT_AREA) { // the side it emits from: dot(p - P, dir) >= 0
        float dn = v3_dot(d, l.dir), wn = v3_dot(w, l.dir);
        if (fabsf(dn) < 1e-9f) return wn >= 0.0f ? make_float2(lo, hi) : make_float2(1.0f, 0.0f);
        float th = -wn / dn;
        if (dn > 0.0f) lo = fmaxf(lo, th);
        else hi = fminf(hi, th);
    }
    return make_float2(lo, hi);
}

// Is p inside lamp l's light volume (its sphere, a spot's cone, an area light's front)
KFN bool lvol_inside(KLight l, KLightVol v, vec3 p) {
    if (l.type == KLIGHT_SUN || l.type == KLIGHT_TRIANGLE || l.type == KLIGHT_BACKGROUND || v.density <= 0.0f) return false;
    vec3 w = v3_sub(p, l.P);
    float r = v3_len(w);
    if (r > v.range) return false;
    if (l.type == KLIGHT_SPOT && l.cos_half > 1e-3f) return v3_dot(w, l.dir) >= l.cos_half * r;
    if (l.type == KLIGHT_AREA) return v3_dot(w, l.dir) >= 0.0f;
    return true;
}

// The light volume's scattering coefficient at p (fades over the edge, noise)
KFN float lvol_sigma(KLight l, KLightVol v, vec3 p, float time) {
    float r = v3_len(v3_sub(p, l.P)) / fmaxf(v.range, 1e-6f);
    float soft = clampf(v.soft, 1e-3f, 1.0f);
    float edge = 1.0f - ksmoothstep(1.0f - soft, 1.0f, r);
    return v.density * edge * fog_noise_factor(v.noise, v.noise_scale, v3_zero(), time, p);
}

// Equiangular sample of t in [t0, t1] for a point light at c: the t and its pdf (y).
KFN float2 equiangular_sample(vec3 o, vec3 d, vec3 c, float t0, float t1, float u) {
    float delta = v3_dot(v3_sub(c, o), d);
    float D = fmaxf(v3_len(v3_sub(v3_sub(c, o), v3_scale(d, delta))), 1e-4f);
    float ta = atanf((t0 - delta) / D), tb = atanf((t1 - delta) / D);
    float th = kmix(ta, tb, u);
    float t = clampf(delta + D * tanf(th), t0, t1);
    float pdf = D / (fmaxf(tb - ta, 1e-12f) * (D * D + (t - delta) * (t - delta)));
    return make_float2(t, pdf);
}

#endif

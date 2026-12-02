// The hair strands' math, in the common C/GLSL dialect of the kernel (kernel/kernel_compat.h): compiled into hair.c
// (the CPU strands of the render, the exporters and the tests) and into shaders/hair.comp (the viewport), so both
// give the same points.
//
// A child's point at t (0 root .. 1 tip), relative to its rest root, in the surface's rest space:
//   1. length: t scaled by the LENGTH and TRIM modifiers (random per child);
//   2. interpolation: the guides' resampled shapes, each rotated from its root normal to the child's (Blender's
//      Interpolate Hair Curves), weighted;
//   3. the other modifiers in their order: clump (toward the first guide's curve), frizz, curl, noise, braid.
// Deformed: the root on the deformed triangle plus the offset turned by the change of the triangle's frame.
//
// Each side defines, before including this file:
//   HG_ARG          the parameter that carries the buffers (C: `const float* hg_guides, const float* hg_params`)
//   HG_PASS         the matching argument list (C: `hg_guides, hg_params`)
//   HG_GUIDE(g, i)  float i of guide g's record (HAIR_GUIDE_STRIDE floats: root, length, normal, pad, samples)
//   HG_PARAM(i)     float i of the modifier parameters (hair_gen_params: count, then 8 floats per modifier)
#ifndef HAIR_GEN_H
#define HAIR_GEN_H

#include "kernel/kernel_compat.h"

#define HG_SAMPLES 16          // HAIR_GUIDE_SAMPLES
#define HG_STRIDE (8 + 3 * HG_SAMPLES)
#define HG_K 4                 // HAIR_GUIDE_K
#define HG_NONE 0xffffffffu
#define HG_MOD_STRIDE 8        // type, 6 parameters, pad
#define HG_PARAMS_HEAD 4       // modifier count, pad

#define HG_LENGTH 0
#define HG_CLUMP 1
#define HG_FRIZZ 2
#define HG_CURL 3
#define HG_NOISE 4
#define HG_BRAID 5
#define HG_TRIM 6

// --- Packing (the HairChild record) ------------------------------------------------------------------------------

KFN float hg_unorm16(kuint x, int hi) { return KFLOAT(hi != 0 ? (x >> 16u) : (x & 0xffffu)) * (1.0f / 65535.0f); }
KFN float hg_snorm16(kuint x, int hi) {
    float v = KFLOAT(hi != 0 ? (x >> 16u) : (x & 0xffffu));
    if (v >= 32768.0f) v -= 65536.0f;
    return fmaxf(v * (1.0f / 32767.0f), -1.0f);
}
// Octahedral unit vector.
KFN vec3 hg_oct_decode(float a, float b) {
    vec3 n = v3(a, b, 1.0f - fabsf(a) - fabsf(b));
    if (n.z < 0.0f) {
        float x = (1.0f - fabsf(b)) * (a >= 0.0f ? 1.0f : -1.0f);
        float y = (1.0f - fabsf(a)) * (b >= 0.0f ? 1.0f : -1.0f);
        n = v3(x, y, n.z);
    }
    return v3_norm(n);
}
// Rotation by the unit quaternion (x, y, z, w) (qv = xyz).
KFN vec3 hg_quat_rotate(vec3 qv, float qw, vec3 v) {
    vec3 t = v3_scale(v3_cross(qv, v), 2.0f);
    return v3_add(v3_add(v, v3_scale(t, qw)), v3_cross(qv, t));
}
// v turned by the smallest rotation taking the unit vector a to the unit vector b (Rodrigues).
KFN vec3 hg_rot_between(vec3 a, vec3 b, vec3 v) {
    vec3 ax = v3_cross(a, b);
    float c = v3_dot(a, b);
    if (c > 0.999999f) return v;
    if (c < -0.999999f) { // half a turn around any axis perpendicular to a
        vec3 p = fabsf(a.x) < 0.9f ? v3(1.0f, 0.0f, 0.0f) : v3(0.0f, 1.0f, 0.0f);
        vec3 k = v3_norm(v3_cross(a, p));
        return v3_sub(v3_scale(k, 2.0f * v3_dot(k, v)), v);
    }
    float f = 1.0f / (1.0f + c);
    return v3_add(v3_add(v3_scale(v, c), v3_cross(ax, v)), v3_scale(ax, v3_dot(ax, v) * f));
}

// --- Random numbers and noise ---------------------------------------------------------------------------------------

KFN kuint hg_hash(kuint x) { // lowbias32
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}
KFN float hg_rand(kuint seed, kuint k) { return KFLOAT(hg_hash(seed ^ (k * 0x9e3779b9u)) >> 8u) * (1.0f / 16777216.0f); }
KFN float hg_lattice(kuint seed, int i) { return hg_rand(seed, KUINT(i) * 2654435761u + 1013904223u) * 2.0f - 1.0f; }
// Smooth 1D value noise, -1..1.
KFN float hg_vnoise(float x, kuint seed) {
    float fl = floorf(x);
    int i = KINT(fl);
    float f = x - fl;
    float s = f * f * (3.0f - 2.0f * f);
    return kmix(hg_lattice(seed, i), hg_lattice(seed, i + 1), s);
}
KFN float hg_cell(kuint seed, int x, int y, int z) {
    kuint h = hg_hash(KUINT(x) * 73856093u ^ KUINT(y) * 19349663u ^ KUINT(z) * 83492791u ^ seed);
    return KFLOAT(h >> 8u) * (1.0f / 8388608.0f) - 1.0f;
}
// Smooth 3D value noise, -1..1.
KFN float hg_noise3(vec3 p, kuint seed) {
    float fx = floorf(p.x), fy = floorf(p.y), fz = floorf(p.z);
    int ix = KINT(fx), iy = KINT(fy), iz = KINT(fz);
    float tx = p.x - fx, ty = p.y - fy, tz = p.z - fz;
    tx = tx * tx * (3.0f - 2.0f * tx);
    ty = ty * ty * (3.0f - 2.0f * ty);
    tz = tz * tz * (3.0f - 2.0f * tz);
    float a = kmix(hg_cell(seed, ix, iy, iz), hg_cell(seed, ix + 1, iy, iz), tx);
    float b = kmix(hg_cell(seed, ix, iy + 1, iz), hg_cell(seed, ix + 1, iy + 1, iz), tx);
    float c = kmix(hg_cell(seed, ix, iy, iz + 1), hg_cell(seed, ix + 1, iy, iz + 1), tx);
    float d = kmix(hg_cell(seed, ix, iy + 1, iz + 1), hg_cell(seed, ix + 1, iy + 1, iz + 1), tx);
    return kmix(kmix(a, b, ty), kmix(c, d, ty), tz);
}
KFN vec3 hg_noise3v(vec3 p, kuint seed) {
    return v3(hg_noise3(p, seed), hg_noise3(p, seed ^ 0x51ed270bu), hg_noise3(p, seed ^ 0xa3c59ac3u));
}

// Two unit vectors perpendicular to a and to each other.
KFN vec3 hg_perp(vec3 a) {
    vec3 p = fabsf(a.z) < 0.9f ? v3(0.0f, 0.0f, 1.0f) : v3(1.0f, 0.0f, 0.0f);
    return v3_norm(v3_cross(a, p));
}

// --- Guides ---------------------------------------------------------------------------------------------------------

KFN vec3 hg_guide_root(HG_ARG, kuint g) { return v3(HG_GUIDE(g, 0), HG_GUIDE(g, 1), HG_GUIDE(g, 2)); }
KFN vec3 hg_guide_normal(HG_ARG, kuint g) { return v3(HG_GUIDE(g, 4), HG_GUIDE(g, 5), HG_GUIDE(g, 6)); }
KFN vec3 hg_guide_sample(HG_ARG, kuint g, int i) {
    int o = 8 + 3 * i;
    return v3(HG_GUIDE(g, o), HG_GUIDE(g, o + 1), HG_GUIDE(g, o + 2));
}
// The guide's shape at s (0 root .. 1 tip, by arc length), relative to its root; beyond the tip it goes on straight.
KFN vec3 hg_guide_at(HG_ARG, kuint g, float s) {
    float x = fmaxf(s, 0.0f) * KFLOAT(HG_SAMPLES - 1);
    int i = kmini(KINT(floorf(x)), HG_SAMPLES - 2);
    float f = x - KFLOAT(i);
    vec3 a = hg_guide_sample(HG_PASS, g, i), b = hg_guide_sample(HG_PASS, g, i + 1);
    return v3_add(a, v3_scale(v3_sub(b, a), f));
}

// --- A child --------------------------------------------------------------------------------------------------------

KSTRUCT(HgChild)
struct HgChild {
    vec3 root;    // rest root (surface space)
    vec3 nrm;     // rest normal
    kuint g0, g1, g2, g3;
    float w0, w1, w2, w3;
    kuint seed;
};

KFN float hg_param(HG_ARG, int m, int k) { return HG_PARAM(HG_PARAMS_HEAD + m * HG_MOD_STRIDE + 1 + k); }
KFN int hg_mod_type(HG_ARG, int m) { return KINT(HG_PARAM(HG_PARAMS_HEAD + m * HG_MOD_STRIDE)); }
KFN int hg_mod_count(HG_ARG) { return KINT(HG_PARAM(0)); }
// The guides there are (a stroke that deletes guides keeps the children's table until it ends: their indices may be past it)
KFN kuint hg_guide_count(HG_ARG) { return KUINT(HG_PARAM(1)); }


// The length of the child (a share of its guides' length): LENGTH and TRIM.
KFN float hg_child_length(HG_ARG, kuint seed) {
    float len = 1.0f;
    int n = hg_mod_count(HG_PASS);
    for (int m = 0; m < n; m++) {
        int ty = hg_mod_type(HG_PASS, m);
        if (ty == HG_LENGTH) {
            len *= fmaxf(hg_param(HG_PASS, m, 0), 0.0f) * (1.0f - ksaturate(hg_param(HG_PASS, m, 1)) * hg_rand(seed, 11u + KUINT(m)));
        } else if (ty == HG_TRIM) {
            float keep = 1.0f - ksaturate(hg_param(HG_PASS, m, 0)) * hg_rand(seed, 23u + KUINT(m));
            len *= fmaxf(keep, ksaturate(hg_param(HG_PASS, m, 1)));
        }
    }
    return len;
}

// The smallest rotation taking the unit vector a to the unit vector b, as a quaternion (vector part, real part).
KFN vec3 hg_qb_v(vec3 a, vec3 b) {
    float w = 1.0f + v3_dot(a, b);
    if (w < 1e-6f) return hg_perp(a); // half a turn around any axis perpendicular to a
    vec3 v = v3_cross(a, b);
    float l = sqrtf(v3_dot(v, v) + w * w);
    return v3_scale(v, 1.0f / l);
}
KFN float hg_qb_w(vec3 a, vec3 b) {
    float w = 1.0f + v3_dot(a, b);
    if (w < 1e-6f) return 0.0f;
    vec3 v = v3_cross(a, b);
    return w / sqrtf(v3_dot(v, v) + w * w);
}

// What a child's points share, made once per child: its length, each guide's turn from its root normal to the
// child's (Blender's Interpolate Hair Curves) with the guide's weight (0: no guide, or one deleted in a stroke), the
// strand's overall direction (curl and braid turn around it) and the first guide's root (clump).
KSTRUCT(HgPrep)
struct HgPrep {
    float len;
    float w0, w1, w2, w3;
    vec3 q0v, q1v, q2v, q3v;
    float q0w, q1w, q2w, q3w;
    vec3 ax, u, v;
    vec3 groot;  // the first guide's rest root relative to the child's
    int clump;   // the first guide exists
};

KFN float hg_guide_weight(HG_ARG, kuint g, float w) { return g == HG_NONE || g >= hg_guide_count(HG_PASS) ? 0.0f : w; }

// The interpolated shape at s (relative to the root, rest space), or straight along the normal without guides.
KFN vec3 hg_shape_p(HG_ARG, HgChild c, HgPrep p, float s, float straight_len) {
    if (c.g0 == HG_NONE) return v3_scale(c.nrm, s * straight_len);
    vec3 r = v3_zero();
    if (p.w0 > 0.0f) r = v3_add(r, v3_scale(hg_quat_rotate(p.q0v, p.q0w, hg_guide_at(HG_PASS, c.g0, s)), p.w0));
    if (p.w1 > 0.0f) r = v3_add(r, v3_scale(hg_quat_rotate(p.q1v, p.q1w, hg_guide_at(HG_PASS, c.g1, s)), p.w1));
    if (p.w2 > 0.0f) r = v3_add(r, v3_scale(hg_quat_rotate(p.q2v, p.q2w, hg_guide_at(HG_PASS, c.g2, s)), p.w2));
    if (p.w3 > 0.0f) r = v3_add(r, v3_scale(hg_quat_rotate(p.q3v, p.q3w, hg_guide_at(HG_PASS, c.g3, s)), p.w3));
    return r;
}

KFN HgPrep hg_child_prepare(HG_ARG, HgChild c, float straight_len) {
    HgPrep p;
    p.len = hg_child_length(HG_PASS, c.seed);
    p.w0 = hg_guide_weight(HG_PASS, c.g0, c.w0);
    p.w1 = hg_guide_weight(HG_PASS, c.g1, c.w1);
    p.w2 = hg_guide_weight(HG_PASS, c.g2, c.w2);
    p.w3 = hg_guide_weight(HG_PASS, c.g3, c.w3);
    p.q0v = v3_zero(), p.q1v = v3_zero(), p.q2v = v3_zero(), p.q3v = v3_zero();
    p.q0w = 1.0f, p.q1w = 1.0f, p.q2w = 1.0f, p.q3w = 1.0f;
    if (p.w0 > 0.0f) {
        vec3 n = hg_guide_normal(HG_PASS, c.g0);
        p.q0v = hg_qb_v(n, c.nrm), p.q0w = hg_qb_w(n, c.nrm);
    }
    if (p.w1 > 0.0f) {
        vec3 n = hg_guide_normal(HG_PASS, c.g1);
        p.q1v = hg_qb_v(n, c.nrm), p.q1w = hg_qb_w(n, c.nrm);
    }
    if (p.w2 > 0.0f) {
        vec3 n = hg_guide_normal(HG_PASS, c.g2);
        p.q2v = hg_qb_v(n, c.nrm), p.q2w = hg_qb_w(n, c.nrm);
    }
    if (p.w3 > 0.0f) {
        vec3 n = hg_guide_normal(HG_PASS, c.g3);
        p.q3v = hg_qb_v(n, c.nrm), p.q3w = hg_qb_w(n, c.nrm);
    }
    p.clump = p.w0 > 0.0f || (c.g0 != HG_NONE && c.g0 < hg_guide_count(HG_PASS)) ? 1 : 0;
    p.groot = p.clump != 0 ? v3_sub(hg_guide_root(HG_PASS, c.g0), c.root) : v3_zero();
    bool turns = false;
    int n = hg_mod_count(HG_PASS);
    for (int m = 0; m < n; m++) {
        int ty = hg_mod_type(HG_PASS, m);
        turns = turns || ty == HG_CURL || ty == HG_BRAID;
    }
    vec3 ax = c.nrm;
    if (turns) {
        vec3 tip = hg_shape_p(HG_PASS, c, p, p.len, straight_len);
        if (v3_dot(tip, tip) > 1e-16f) ax = v3_norm(tip);
    }
    p.ax = ax;
    p.u = hg_perp(ax);
    p.v = v3_cross(ax, p.u);
    return p;
}

// Point t of a child, relative to its rest root (rest space). straight_len: the length of a child without guides.
KFN vec3 hg_child_point_p(HG_ARG, HgChild c, HgPrep pr, float t, float straight_len) {
    float s = t * pr.len;
    vec3 p = hg_shape_p(HG_PASS, c, pr, s, straight_len);
    int n = hg_mod_count(HG_PASS);
    vec3 u = pr.u, v = pr.v;
    for (int m = 0; m < n; m++) {
        int ty = hg_mod_type(HG_PASS, m);
        float a0 = hg_param(HG_PASS, m, 0), a1 = hg_param(HG_PASS, m, 1), a2 = hg_param(HG_PASS, m, 2);
        kuint ms = c.seed ^ (KUINT(m) * 0x68e31da4u);
        if (ty == HG_CLUMP && pr.clump != 0) {
            vec3 center = v3_add(pr.groot, hg_guide_at(HG_PASS, c.g0, s));
            float f = ksaturate(a0) * powf(ksaturate(t), fmaxf(a1, 0.01f)) * (1.0f - ksaturate(a2) * t);
            p = v3_add(p, v3_scale(v3_sub(center, p), f));
        } else if (ty == HG_FRIZZ) {
            float x = t * a1;
            vec3 d = v3(hg_vnoise(x, ms), hg_vnoise(x + 31.4f, ms ^ 0x2545f491u), hg_vnoise(x + 57.1f, ms ^ 0x9e3779b9u));
            p = v3_add(p, v3_scale(d, a0 * powf(ksaturate(t), fmaxf(a2, 0.01f))));
        } else if (ty == HG_CURL) {
            float ramp = ksmoothstep(a2, fminf(a2 + 0.1f, 1.0f) + 1e-4f, t);
            float ph = hg_param(HG_PASS, m, 3) > 0.5f ? hg_rand(c.seed, 41u + KUINT(m)) * K_2PI : 0.0f;
            float ang = K_2PI * a1 * t + ph;
            vec3 off = v3_sub(v3_add(v3_scale(u, cosf(ang)), v3_scale(v, sinf(ang))), v3_add(v3_scale(u, cosf(ph)), v3_scale(v, sinf(ph))));
            p = v3_add(p, v3_scale(off, a0 * ramp));
        } else if (ty == HG_NOISE) {
            vec3 q = v3_scale(v3_add(c.root, p), fmaxf(a1, 1e-4f));
            p = v3_add(p, v3_scale(hg_noise3v(q, 0x1234567u + KUINT(m)), a0 * powf(ksaturate(t), fmaxf(a2, 0.01f))));
        } else if (ty == HG_BRAID) {
            float strands = fmaxf(floorf(a2 + 0.5f), 2.0f);
            float k = floorf(hg_rand(c.seed, 53u + KUINT(m)) * strands);
            float ph = K_2PI * k / strands;
            float w = K_2PI * a1 * 0.5f * t + ph;
            float ramp = ksmoothstep(0.0f, 0.08f, t);
            vec3 off = v3_add(v3_scale(u, sinf(w)), v3_scale(v, 0.5f * sinf(2.0f * w)));
            p = v3_add(p, v3_scale(off, a0 * ramp));
        }
    }
    return p;
}

KFN vec3 hg_child_point(HG_ARG, HgChild c, float t, float straight_len) {
    return hg_child_point_p(HG_PASS, c, hg_child_prepare(HG_PASS, c, straight_len), t, straight_len);
}

// --- Deformation ----------------------------------------------------------------------------------------------------

// Rest offset p of a child whose triangle's rest frame is the quaternion (qv, qw), on the deformed triangle with frame
// (dx, dy, dz) and root droot.
KFN vec3 hg_deform(vec3 p, vec3 qv, float qw, vec3 dx, vec3 dy, vec3 dz, vec3 droot) {
    vec3 local = hg_quat_rotate(v3_neg(qv), qw, p); // into the triangle's frame
    return v3_add(droot, v3_add(v3_add(v3_scale(dx, local.x), v3_scale(dy, local.y)), v3_scale(dz, local.z)));
}

// A triangle's frame: x along p0->p1, z its normal.
KFN vec3 hg_frame_x(vec3 p0, vec3 p1, vec3 p2) {
    vec3 n = v3_cross(v3_sub(p1, p0), v3_sub(p2, p0));
    vec3 x = v3_sub(p1, p0);
    if (v3_dot(x, x) < 1e-30f) x = hg_perp(v3_norm(n));
    return v3_norm(x);
}
KFN vec3 hg_frame_z(vec3 p0, vec3 p1, vec3 p2) {
    vec3 n = v3_cross(v3_sub(p1, p0), v3_sub(p2, p0));
    if (v3_dot(n, n) < 1e-30f) return v3(0.0f, 0.0f, 1.0f);
    return v3_norm(n);
}

// --- Instances ------------------------------------------------------------------------------------------------------
// The instance's axes (scaled) for a child: Z the deformed normal (align) or the surface object's +Z, a random spin
// around it and a random tilt. Returns X, Y, Z through three calls (no out parameters in the dialect).
KFN vec3 hg_inst_z(vec3 dnrm, kuint seed, float tilt, int align) {
    vec3 z = align != 0 ? dnrm : v3(0.0f, 0.0f, 1.0f);
    if (tilt > 0.0f) {
        float a = hg_rand(seed, 71u) * K_2PI, amt = tilt * hg_rand(seed, 73u);
        vec3 p = hg_perp(z), q = v3_cross(z, p);
        vec3 k = v3_add(v3_scale(p, cosf(a)), v3_scale(q, sinf(a))); // tilt axis
        z = v3_add(v3_scale(z, cosf(amt)), v3_scale(v3_cross(k, z), sinf(amt)));
    }
    return v3_norm(z);
}
KFN vec3 hg_inst_x(vec3 z, vec3 dx, kuint seed, int spin) {
    vec3 x = v3_sub(dx, v3_scale(z, v3_dot(dx, z)));
    x = v3_dot(x, x) > 1e-12f ? v3_norm(x) : hg_perp(z);
    if (spin != 0) {
        float a = hg_rand(seed, 79u) * K_2PI;
        vec3 y = v3_cross(z, x);
        x = v3_add(v3_scale(x, cosf(a)), v3_scale(y, sinf(a)));
    }
    return x;
}
KFN float hg_inst_scale(kuint seed, float scale, float random) { return scale * (1.0f - ksaturate(random) * hg_rand(seed, 83u)); }

#endif

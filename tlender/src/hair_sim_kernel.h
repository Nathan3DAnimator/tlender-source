// The realistic hair solver's kernel, shared by the CPU reference (hair_physics.c, on the thread pool) and the GPU
// (shaders/hair_sim.comp): the same code in the C11/GLSL dialect of kernel_compat.h, one strand per thread.
//
// Method (the position based strands of AMD TressFX 4 and EA Frostbite's hair, with the hair-hair interaction of
// Petrovic et al. 2005 "Volumetric Methods for Simulation and Rendering of Hair" and McAdams et al. 2009):
//   - Verlet integration of the guide points (damped), gravity and the scene's force fields (particle_kernel.h);
//   - the root rides on the posed surface, interpolated over the substeps;
//   - global shape: a pull toward the rest shape carried by the root triangle (strong at the root, weaker to the tip);
//   - local shape (bend and twist): each segment's rest direction is kept in the frame of the segment before it, the
//     frames transported from the root triangle's frame by the minimal rotations of the segments (a discrete rod's
//     material frame: twist follows the root, curls keep their handedness);
//   - inextensibility: distance constraints, then a follow-the-leader pass that limits the stretch (Mueller et al. 2012)
//     with the damping of its correction (no energy gained);
//   - hair-hair interaction on a grid: the points' density and velocity splatted with fixed point atomics (the sums
//     are the same in any order, so the CPU and the GPU agree and repeat), friction pulls each point's velocity toward
//     the grid's, and the volume preservation pushes points down the density gradient where it is above the mean;
//   - collisions: the hair's own surface as a narrow band signed distance field built from the deformed triangles
//     every frame (pushed out to a margin, normal velocity removed, Coulomb friction), and the scene's colliders
//     (physics.h's triangles and BVH, swept from the last position).
// Positions are in world space (inertia), meters and seconds.
//
// Each side provides before including this file:
//   HS_ARG / hs                      handle of the buffers
//   float hs_par(HS_ARG, int i)      the frame's parameters (HSP_*)
//   kuint hs_start(HS_ARG, int c)    curve offsets (curves + 1)
//   float hs_rest(HS_ARG, int i)     per point HSR_SIZE floats (HSR_*)
//   float hs_tgt(HS_ARG, int i)      per point HST_SIZE floats: last frame's target, this frame's target (world)
//   float hs_root(HS_ARG, int i)     per curve 8 floats: the root frame (quaternion x y z w) last frame and now
//   vec3 hs_p(HS_ARG, int i) / void hs_set_p(HS_ARG, int i, vec3 v)   current positions
//   vec3 hs_q(HS_ARG, int i) / void hs_set_q(HS_ARG, int i, vec3 v)   previous positions (Verlet)
//   int hs_grid(HS_ARG, int i) / int hs_grid_add(HS_ARG, int i, int v) (returns the old value)
//   kuint hs_sdfu(HS_ARG, int i) / void hs_sdfu_min(HS_ARG, int i, kuint v)   the field's build (atomic min)
//   float hs_sdf(HS_ARG, int i) / void hs_set_sdf(HS_ARG, int i, float v)
//   vec3 hs_vert(HS_ARG, int i)      the surface's deformed vertices (object space)
//   kuint hs_tri(HS_ARG, int i)      its triangles' vertex indices
//   HS_PK                            the particle kernel's handle (pks / pkw: weights and the physics world)
#ifndef HAIR_SIM_KERNEL_H
#define HAIR_SIM_KERNEL_H

#include "hair_sim_kernel_layout.h"
#include "kernel/particle_kernel.h"


KSTRUCT(HsQuat)
struct HsQuat {
    vec3 v;
    float w;
};

KFN HsQuat hs_quat(vec3 v, float w) {
    HsQuat q;
    q.v = v;
    q.w = w;
    return q;
}
KFN vec3 hs_qrot(HsQuat q, vec3 p) {
    vec3 t = v3_scale(v3_cross(q.v, p), 2.0f);
    return v3_add(v3_add(p, v3_scale(t, q.w)), v3_cross(q.v, t));
}
KFN HsQuat hs_qconj(HsQuat q) { return hs_quat(v3_neg(q.v), q.w); }
KFN HsQuat hs_qmul(HsQuat a, HsQuat b) {
    return hs_quat(v3_add(v3_add(v3_scale(b.v, a.w), v3_scale(a.v, b.w)), v3_cross(a.v, b.v)), a.w * b.w - v3_dot(a.v, b.v));
}
KFN HsQuat hs_qnorm(HsQuat q) {
    float l = sqrtf(v3_dot(q.v, q.v) + q.w * q.w);
    if (l < 1e-20f) return hs_quat(v3_zero(), 1.0f);
    return hs_quat(v3_scale(q.v, 1.0f / l), q.w / l);
}
// The minimal rotation taking the unit vector a to the unit vector b.
KFN HsQuat hs_qbetween(vec3 a, vec3 b) {
    float d = v3_dot(a, b);
    if (d < -0.99999f) {
        vec3 k = fabsf(a.x) < 0.9f ? v3_cross(a, v3(1.0f, 0.0f, 0.0f)) : v3_cross(a, v3(0.0f, 1.0f, 0.0f));
        return hs_qnorm(hs_quat(k, 0.0f));
    }
    return hs_qnorm(hs_quat(v3_cross(a, b), 1.0f + d));
}
KFN HsQuat hs_qnlerp(HsQuat a, HsQuat b, float t) {
    float s = v3_dot(a.v, b.v) + a.w * b.w < 0.0f ? -1.0f : 1.0f;
    return hs_qnorm(hs_quat(v3_add(v3_scale(a.v, 1.0f - t), v3_scale(b.v, t * s)), a.w * (1.0f - t) + b.w * t * s));
}
KFN vec3 hs_unit(vec3 v) {
    float l = v3_len(v);
    return l > 1e-12f ? v3_scale(v, 1.0f / l) : v3(0.0f, 0.0f, 1.0f);
}

KFN vec3 hs_par3(HS_ARG, int i) { return v3(hs_par(hs, i), hs_par(hs, i + 1), hs_par(hs, i + 2)); }
KFN int hs_pari(HS_ARG, int i) { return KINT(hs_par(hs, i)); }
// A 3x4 matrix (rows) of the parameters on a point.
KFN vec3 hs_xform(HS_ARG, int off, vec3 p) {
    return v3(hs_par(hs, off) * p.x + hs_par(hs, off + 1) * p.y + hs_par(hs, off + 2) * p.z + hs_par(hs, off + 3),
              hs_par(hs, off + 4) * p.x + hs_par(hs, off + 5) * p.y + hs_par(hs, off + 6) * p.z + hs_par(hs, off + 7),
              hs_par(hs, off + 8) * p.x + hs_par(hs, off + 9) * p.y + hs_par(hs, off + 10) * p.z + hs_par(hs, off + 11));
}

KFN vec3 hs_target(HS_ARG, int i, float t) {
    vec3 a = v3(hs_tgt(hs, i * HST_SIZE), hs_tgt(hs, i * HST_SIZE + 1), hs_tgt(hs, i * HST_SIZE + 2));
    vec3 b = v3(hs_tgt(hs, i * HST_SIZE + 4), hs_tgt(hs, i * HST_SIZE + 5), hs_tgt(hs, i * HST_SIZE + 6));
    return v3_add(a, v3_scale(v3_sub(b, a), t));
}
KFN HsQuat hs_root_frame(HS_ARG, int c, float t) {
    HsQuat a = hs_quat(v3(hs_root(hs, c * 8), hs_root(hs, c * 8 + 1), hs_root(hs, c * 8 + 2)), hs_root(hs, c * 8 + 3));
    HsQuat b = hs_quat(v3(hs_root(hs, c * 8 + 4), hs_root(hs, c * 8 + 5), hs_root(hs, c * 8 + 6)), hs_root(hs, c * 8 + 7));
    return hs_qnlerp(a, b, t);
}

// --- The hair-hair grid -----------------------------------------------------------------------------------------------
// Cells: 4 ints (density, momentum xyz), then HS_GRID_HEAD ints. The point at a position: its 8 cells and weights.
KSTRUCT(HsCell)
struct HsCell {
    int ix, iy, iz;  // the lower corner (cell centers)
    vec3 f;          // the fractions to the upper corner
    bool ok;         // the 8 cells are in the grid
};
KFN HsCell hs_cell(HS_ARG, vec3 p) {
    HsCell c;
    vec3 g = v3_sub(v3_scale(v3_sub(p, hs_par3(hs, HSP_GRID_MIN)), 1.0f / hs_par(hs, HSP_GRID_CELL)), v3_splat(0.5f));
    c.ix = KINT(floorf(g.x)), c.iy = KINT(floorf(g.y)), c.iz = KINT(floorf(g.z));
    c.f = v3_sub(g, v3(floorf(g.x), floorf(g.y), floorf(g.z)));
    c.ok = c.ix >= 0 && c.iy >= 0 && c.iz >= 0 && c.ix + 1 < hs_pari(hs, HSP_GRID_RES) &&
           c.iy + 1 < hs_pari(hs, HSP_GRID_RES + 1) && c.iz + 1 < hs_pari(hs, HSP_GRID_RES + 2);
    return c;
}
KFN int hs_cell_index(HS_ARG, int x, int y, int z) {
    return x + hs_pari(hs, HSP_GRID_RES) * (y + hs_pari(hs, HSP_GRID_RES + 1) * z);
}
KFN int hs_grid_cells(HS_ARG) {
    return hs_pari(hs, HSP_GRID_RES) * hs_pari(hs, HSP_GRID_RES + 1) * hs_pari(hs, HSP_GRID_RES + 2);
}
KFN int hs_fix(float v, float scale) { return KINT(floorf(v * scale + 0.5f)); }

// A point's density and velocity (displacement per substep) into the grid.
KFN void hs_splat(HS_ARG, int i) {
    vec3 p = hs_p(hs, i);
    HsCell c = hs_cell(hs, p);
    if (!c.ok) return;
    vec3 v = v3_sub(p, hs_q(hs, i));
    float vl = v3_len(v);
    if (vl > 0.5f) v = v3_scale(v, 0.5f / vl);
    int cells = hs_grid_cells(hs);
    for (int k = 0; k < 8; k++) {
        int dx = k & 1, dy = (k >> 1) & 1, dz = (k >> 2) & 1;
        float w = (dx == 1 ? c.f.x : 1.0f - c.f.x) * (dy == 1 ? c.f.y : 1.0f - c.f.y) * (dz == 1 ? c.f.z : 1.0f - c.f.z);
        int wi = hs_fix(w, HS_FIX_W);
        if (wi == 0) continue;
        int b = 4 * hs_cell_index(hs, c.ix + dx, c.iy + dy, c.iz + dz);
        if (hs_grid_add(hs, b, wi) == 0) hs_grid_add(hs, 4 * cells, 1); // a cell newly occupied
        hs_grid_add(hs, b + 1, hs_fix(w * v.x, HS_FIX_V));
        hs_grid_add(hs, b + 2, hs_fix(w * v.y, HS_FIX_V));
        hs_grid_add(hs, b + 3, hs_fix(w * v.z, HS_FIX_V));
    }
}

KSTRUCT(HsGridSample)
struct HsGridSample {
    float rho;   // density (points per cell, interpolated)
    vec3 grad;   // its gradient (per meter)
    vec3 vel;    // the grid's velocity (displacement per substep)
    bool ok;
};
KFN HsGridSample hs_grid_sample(HS_ARG, vec3 p) {
    HsGridSample s;
    s.rho = 0.0f;
    s.grad = v3_zero();
    s.vel = v3_zero();
    HsCell c = hs_cell(hs, p);
    s.ok = c.ok;
    if (!c.ok) return s;
    float cell = hs_par(hs, HSP_GRID_CELL);
    vec3 mom = v3_zero();
    for (int k = 0; k < 8; k++) {
        int dx = k & 1, dy = (k >> 1) & 1, dz = (k >> 2) & 1;
        float wx = dx == 1 ? c.f.x : 1.0f - c.f.x, wy = dy == 1 ? c.f.y : 1.0f - c.f.y, wz = dz == 1 ? c.f.z : 1.0f - c.f.z;
        int b = 4 * hs_cell_index(hs, c.ix + dx, c.iy + dy, c.iz + dz);
        float d = KFLOAT(hs_grid(hs, b)) / HS_FIX_W;
        s.rho += wx * wy * wz * d;
        // d/dx of the trilinear weights: +-1 along the axis
        s.grad = v3_add(s.grad, v3_scale(v3((dx == 1 ? 1.0f : -1.0f) * wy * wz, (dy == 1 ? 1.0f : -1.0f) * wx * wz,
                                            (dz == 1 ? 1.0f : -1.0f) * wx * wy), d));
        mom = v3_add(mom, v3_scale(v3(KFLOAT(hs_grid(hs, b + 1)), KFLOAT(hs_grid(hs, b + 2)), KFLOAT(hs_grid(hs, b + 3))),
                                   wx * wy * wz / HS_FIX_V));
    }
    s.grad = v3_scale(s.grad, 1.0f / cell);
    if (s.rho > 1e-6f) s.vel = v3_scale(mom, 1.0f / s.rho);
    return s;
}

// --- The surface's signed distance field --------------------------------------------------------------------------------
KFN int hs_sdf_cells(HS_ARG) {
    return hs_pari(hs, HSP_SDF_RES) * hs_pari(hs, HSP_SDF_RES + 1) * hs_pari(hs, HSP_SDF_RES + 2);
}
KFN vec3 hs_voxel(HS_ARG, int x, int y, int z) {
    float cell = hs_par(hs, HSP_SDF_CELL);
    return v3_add(hs_par3(hs, HSP_SDF_MIN), v3_scale(v3(KFLOAT(x) + 0.5f, KFLOAT(y) + 0.5f, KFLOAT(z) + 0.5f), cell));
}
// The closest point of triangle abc to p (Ericson, Real-Time Collision Detection 5.1.5).
KFN vec3 hs_closest_tri(vec3 p, vec3 a, vec3 b, vec3 c) {
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return a;
    vec3 bp = v3_sub(p, b);
    float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return b;
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return v3_add(a, v3_scale(ab, d1 / (d1 - d3)));
    vec3 cp = v3_sub(p, c);
    float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return c;
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return v3_add(a, v3_scale(ac, d2 / (d2 - d6)));
    float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f)
        return v3_add(b, v3_scale(v3_sub(c, b), (d4 - d3) / ((d4 - d3) + (d5 - d6))));
    float denom = 1.0f / (va + vb + vc);
    return v3_add(a, v3_add(v3_scale(ab, vb * denom), v3_scale(ac, vc * denom)));
}

KSTRUCT(HsRange)
struct HsRange {
    int x0, y0, z0, x1, y1, z1;
};
// The voxels whose centers are within the band of the triangle's bounds.
KFN HsRange hs_tri_range(HS_ARG, vec3 a, vec3 b, vec3 c) {
    float cell = hs_par(hs, HSP_SDF_CELL), band = hs_par(hs, HSP_SDF_BAND) * cell;
    vec3 lo = v3_sub(v3_min(a, v3_min(b, c)), v3_splat(band)), hi = v3_add(v3_max(a, v3_max(b, c)), v3_splat(band));
    vec3 g0 = v3_sub(v3_scale(v3_sub(lo, hs_par3(hs, HSP_SDF_MIN)), 1.0f / cell), v3_splat(0.5f));
    vec3 g1 = v3_sub(v3_scale(v3_sub(hi, hs_par3(hs, HSP_SDF_MIN)), 1.0f / cell), v3_splat(0.5f));
    HsRange r;
    r.x0 = kmaxi(KINT(ceilf(g0.x)), 0), r.y0 = kmaxi(KINT(ceilf(g0.y)), 0), r.z0 = kmaxi(KINT(ceilf(g0.z)), 0);
    r.x1 = kmini(KINT(floorf(g1.x)), hs_pari(hs, HSP_SDF_RES) - 1);
    r.y1 = kmini(KINT(floorf(g1.y)), hs_pari(hs, HSP_SDF_RES + 1) - 1);
    r.z1 = kmini(KINT(floorf(g1.z)), hs_pari(hs, HSP_SDF_RES + 2) - 1);
    return r;
}
KFN vec3 hs_tri_vertex(HS_ARG, int t, int k) {
    return hs_xform(hs, HSP_SURF_M, hs_vert(hs, KINT(hs_tri(hs, 3 * t + k))));
}
// pass 0: the smallest distance of every voxel in the band (as the float's bits); pass 1: the smallest triangle index
// among the triangles at that distance (the same in any order).
KFN void hs_sdf_triangle(HS_ARG, int t, int pass) {
    vec3 a = hs_tri_vertex(hs, t, 0), b = hs_tri_vertex(hs, t, 1), c = hs_tri_vertex(hs, t, 2);
    HsRange r = hs_tri_range(hs, a, b, c);
    float band = hs_par(hs, HSP_SDF_BAND) * hs_par(hs, HSP_SDF_CELL);
    int n = hs_sdf_cells(hs);
    for (int z = r.z0; z <= r.z1; z++)
        for (int y = r.y0; y <= r.y1; y++)
            for (int x = r.x0; x <= r.x1; x++) {
                vec3 p = hs_voxel(hs, x, y, z);
                float d = v3_len(v3_sub(p, hs_closest_tri(p, a, b, c)));
                if (d > band) continue;
                int v = x + hs_pari(hs, HSP_SDF_RES) * (y + hs_pari(hs, HSP_SDF_RES + 1) * z);
                kuint bits = kfloat_as_uint(d);
                if (pass == 0) hs_sdfu_min(hs, v, bits);
                else if (hs_sdfu(hs, v) == bits) hs_sdfu_min(hs, n + v, KUINT(t));
            }
}
// The signed distance of a voxel from its closest triangle (outside: the side its normal points to). Sideways from an
// open edge counts as outside (a scalp patch does not catch what hangs past it).
KFN void hs_sdf_sign(HS_ARG, int v) {
    int n = hs_sdf_cells(hs);
    kuint t = hs_sdfu(hs, n + v);
    if (t == HS_NONE) {
        hs_set_sdf(hs, v, HS_FAR);
        return;
    }
    int rx = hs_pari(hs, HSP_SDF_RES), ry = hs_pari(hs, HSP_SDF_RES + 1);
    int x = v % rx, y = (v / rx) % ry, z = v / (rx * ry);
    vec3 p = hs_voxel(hs, x, y, z);
    vec3 a = hs_tri_vertex(hs, KINT(t), 0), b = hs_tri_vertex(hs, KINT(t), 1), c = hs_tri_vertex(hs, KINT(t), 2);
    vec3 q = hs_closest_tri(p, a, b, c), d = v3_sub(p, q);
    vec3 nrm = hs_unit(v3_cross(v3_sub(b, a), v3_sub(c, a)));
    float dist = v3_len(d), h = v3_dot(d, nrm);
    hs_set_sdf(hs, v, h < 0.0f && -h > 0.5f * dist ? -dist : dist);
}
// The field at p (HS_FAR outside its band) and its gradient.
KSTRUCT(HsSdfSample)
struct HsSdfSample {
    float d;
    vec3 grad;
};
KFN HsSdfSample hs_sdf_sample(HS_ARG, vec3 p) {
    HsSdfSample s;
    s.d = HS_FAR;
    s.grad = v3_zero();
    float cell = hs_par(hs, HSP_SDF_CELL);
    vec3 g = v3_sub(v3_scale(v3_sub(p, hs_par3(hs, HSP_SDF_MIN)), 1.0f / cell), v3_splat(0.5f));
    int ix = KINT(floorf(g.x)), iy = KINT(floorf(g.y)), iz = KINT(floorf(g.z));
    int rx = hs_pari(hs, HSP_SDF_RES), ry = hs_pari(hs, HSP_SDF_RES + 1), rz = hs_pari(hs, HSP_SDF_RES + 2);
    if (ix < 0 || iy < 0 || iz < 0 || ix + 1 >= rx || iy + 1 >= ry || iz + 1 >= rz) return s;
    vec3 f = v3_sub(g, v3(floorf(g.x), floorf(g.y), floorf(g.z)));
    float d = 0.0f;
    vec3 grad = v3_zero();
    for (int k = 0; k < 8; k++) {
        int dx = k & 1, dy = (k >> 1) & 1, dz = (k >> 2) & 1;
        float c = hs_sdf(hs, (ix + dx) + rx * ((iy + dy) + ry * (iz + dz)));
        if (c >= 0.5f * HS_FAR) return s;
        float wx = dx == 1 ? f.x : 1.0f - f.x, wy = dy == 1 ? f.y : 1.0f - f.y, wz = dz == 1 ? f.z : 1.0f - f.z;
        d += wx * wy * wz * c;
        grad = v3_add(grad, v3_scale(v3((dx == 1 ? 1.0f : -1.0f) * wy * wz, (dy == 1 ? 1.0f : -1.0f) * wx * wz,
                                        (dz == 1 ? 1.0f : -1.0f) * wx * wy), c));
    }
    s.d = d;
    s.grad = v3_scale(grad, 1.0f / cell);
    return s;
}

// --- A strand's substep -------------------------------------------------------------------------------------------------
// The position p (with previous q) moved by `push` out of something: the velocity into it taken away and the sliding one
// slowed by Coulomb friction (mu times the normal push).
KFN vec3 hs_contact_prev(vec3 p, vec3 q, vec3 push, float mu) {
    float pl = v3_len(push);
    if (pl < 1e-12f) return q;
    vec3 n = v3_scale(push, 1.0f / pl), v = v3_sub(p, q);
    float vn = v3_dot(v, n);
    if (vn < 0.0f) v = v3_sub(v, v3_scale(n, vn)); // no velocity into the surface
    vec3 vt = v3_sub(v, v3_scale(n, v3_dot(v, n)));
    float vtl = v3_len(vt);
    if (vtl > 1e-12f) v = v3_sub(v, v3_scale(vt, fminf(mu * pl / vtl, 1.0f)));
    return v3_sub(p, v);
}

// The push that takes p out of the surface's field to the margin (zero outside it).
KFN vec3 hs_sdf_push(HS_ARG, vec3 p, float margin) {
    HsSdfSample s = hs_sdf_sample(hs, p);
    float gl = v3_len(s.grad);
    if (s.d >= margin || gl < 1e-6f) return v3_zero();
    return v3_scale(s.grad, (margin - s.d) / gl);
}

KFN void hs_strand_substep(HS_ARG, int c, int k) {
    int a = KINT(hs_start(hs, c)), e = KINT(hs_start(hs, c + 1));
    if (e <= a) return;
    int flags = hs_pari(hs, HSP_FLAGS);
    float t = KFLOAT(k + 1) / hs_par(hs, HSP_SUBSTEPS), dt = hs_par(hs, HSP_DT), damp = hs_par(hs, HSP_DAMP);
    // The part of the object's rigid motion the strand follows (the first substep of a frame)
    if (k == 0 && (flags & HSF_FOLLOW) != 0) {
        float fol = hs_par(hs, HSP_FOLLOW);
        for (int i = a; i < e; i++) {
            vec3 p = hs_p(hs, i), q = hs_q(hs, i);
            hs_set_p(hs, i, v3_add(p, v3_scale(v3_sub(hs_xform(hs, HSP_MOTION, p), p), fol)));
            hs_set_q(hs, i, v3_add(q, v3_scale(v3_sub(hs_xform(hs, HSP_MOTION, q), q), fol)));
        }
    }
    // The root on the surface: its move is a velocity the strand gets through the constraints
    vec3 root = hs_target(hs, a, t);
    hs_set_q(hs, a, hs_p(hs, a));
    hs_set_p(hs, a, root);
    vec3 grav = hs_par3(hs, HSP_GRAVITY);
    float fric = hs_par(hs, HSP_FRICTION), vol = hs_par(hs, HSP_VOLUME), air = hs_par(hs, HSP_AIR);
    // Integrate
    for (int i = a + 1; i < e; i++) {
        vec3 p = hs_p(hs, i), q = hs_q(hs, i);
        vec3 v = v3_scale(v3_sub(p, q), damp), dx = v3_zero();
        if ((flags & HSF_GRID) != 0) {
            HsGridSample g = hs_grid_sample(hs, p);
            if (g.ok) {
                v = v3_add(v, v3_scale(v3_sub(g.vel, v), fric));
                // denser than at rest (10% of slack): pushed down the gradient
                float over = g.rho / fmaxf(hs_rest(hs, i * HSR_SIZE + HSR_RHO0), 0.25f) - 1.1f;
                float gl = v3_len(g.grad);
                if (vol > 0.0f && over > 0.0f && gl > 1e-9f)
                    dx = v3_scale(g.grad, -vol * 0.1f * hs_par(hs, HSP_GRID_CELL) * fminf(over, 3.0f) / gl); // a velocity
            }
        }
        vec3 acc = grav;
        if ((flags & HSF_FIELDS) != 0) {
            vec3 f = pk_effectors(HS_PK, p, v3_scale(v, 1.0f / dt), 0.0f, 0.0f, i, hs_pari(hs, HSP_STEP));
            acc = v3_add(acc, f);
        }
        if (air > 0.0f) acc = v3_sub(acc, v3_scale(v, air / dt)); // the air: drag on the velocity
        hs_set_q(hs, i, p); // the substep's start (the colliders sweep from it)
        hs_set_p(hs, i, v3_add(v3_add(v3_add(p, v), v3_scale(acc, dt * dt)), dx));
    }
    // Global shape: toward the rest shape on the posed surface
    for (int i = a + 1; i < e; i++) {
        float w = hs_rest(hs, i * HSR_SIZE + HSR_GLOBAL);
        if (w > 0.0f) hs_set_p(hs, i, v3_add(hs_p(hs, i), v3_scale(v3_sub(hs_target(hs, i, t), hs_p(hs, i)), w)));
    }
    float mu = hs_par(hs, HSP_SURF_FRICT), margin = hs_par(hs, HSP_MARGIN);
    HsQuat q0 = hs_root_frame(hs, c, t);
    int iters = kmaxi(hs_pari(hs, HSP_ITERS), 1);
    for (int it = 0; it < iters; it++) {
        // Local shape: each segment's rest direction in the frame transported from the root
        HsQuat fr = q0;
        for (int i = a + 1; i < e; i++) {
            float len = hs_rest(hs, i * HSR_SIZE + HSR_LEN), w = hs_rest(hs, i * HSR_SIZE + HSR_LOCAL);
            vec3 rd = hs_qrot(fr, v3(hs_rest(hs, i * HSR_SIZE), hs_rest(hs, i * HSR_SIZE + 1), hs_rest(hs, i * HSR_SIZE + 2)));
            vec3 p0 = hs_p(hs, i - 1), p1 = hs_p(hs, i);
            if (w > 0.0f) {
                vec3 corr = v3_scale(v3_sub(v3_add(p0, v3_scale(rd, len)), p1), w);
                if (i - 1 == a) {
                    p1 = v3_add(p1, corr);
                } else {
                    p1 = v3_add(p1, v3_scale(corr, 0.5f));
                    p0 = v3_sub(p0, v3_scale(corr, 0.5f));
                    hs_set_p(hs, i - 1, p0);
                }
                hs_set_p(hs, i, p1);
            }
            fr = hs_qmul(hs_qbetween(rd, hs_unit(v3_sub(p1, p0))), fr);
        }
        // Lengths (the root fixed)
        for (int i = a + 1; i < e; i++) {
            vec3 p0 = hs_p(hs, i - 1), p1 = hs_p(hs, i), d = v3_sub(p1, p0);
            float l = v3_len(d), r = hs_rest(hs, i * HSR_SIZE + HSR_LEN);
            if (l < 1e-12f) continue;
            vec3 corr = v3_scale(d, (l - r) / l);
            if (i - 1 == a) {
                hs_set_p(hs, i, v3_sub(p1, corr));
            } else {
                hs_set_p(hs, i, v3_sub(p1, v3_scale(corr, 0.5f)));
                hs_set_p(hs, i - 1, v3_add(p0, v3_scale(corr, 0.5f)));
            }
        }
        // Out of the surface (positions; the velocity is handled once, below): the constraints then see where the
        // points can be, so large steps do not end stretched or inside
        if ((flags & HSF_SDF) != 0)
            for (int i = a + 1; i < e; i++) {
                vec3 push = hs_sdf_push(hs, hs_p(hs, i), margin);
                hs_set_p(hs, i, v3_add(hs_p(hs, i), push));
                hs_set_q(hs, i, v3_add(hs_q(hs, i), push)); // no bounce: the velocity into it goes below
            }
#ifdef HS_GPU_COLLIDERS
        if ((flags & HSF_GPU_COLLIDERS) != 0) // S2: the same for the colliders' signed distance grids
            for (int i = a + 1; i < e; i++) {
                float sd, sfr, rad = hs_par(hs, HSP_RADIUS);
                vec3 sv, sn, p = hs_p(hs, i);
                if (!sdf_sample(p, sd, sv, sn, sfr) || sd >= rad) continue;
                vec3 push = v3_scale(sn, rad - sd);
                hs_set_p(hs, i, v3_add(p, push));
                hs_set_q(hs, i, v3_add(hs_q(hs, i), push));
            }
#endif
    }
    // Collisions: the own surface's field, then the scene's colliders
    for (int i = a + 1; i < e; i++) {
        vec3 p = hs_p(hs, i), q = hs_q(hs, i);
        if ((flags & HSF_SDF) != 0) {
            vec3 push = hs_sdf_push(hs, p, margin);
            if (v3_dot(push, push) > 0.0f) {
                vec3 np = v3_add(p, push);
                q = hs_contact_prev(np, v3_add(q, push), push, mu);
                p = np;
            } else if (hs_sdf_sample(hs, p).d < margin * 1.5f) { // resting on it (pushed in the iterations): friction
                vec3 g = hs_sdf_sample(hs, p).grad;
                float gl = v3_len(g);
                if (gl > 1e-6f) q = hs_contact_prev(p, q, v3_scale(g, 1e-4f / gl), mu);
            }
        }
        if ((flags & HSF_COLLIDERS) != 0) {
            PKHit h = pk_collide_segment(HS_PK, q, p, hs_par(hs, HSP_RADIUS), -1);
            if (h.hit) {
                vec3 at = v3_add(q, v3_scale(v3_sub(p, q), h.t));
                vec3 n = h.n, rest = v3_sub(p, at);
                rest = v3_sub(rest, v3_scale(n, v3_dot(rest, n))); // slides along it
                vec3 np = v3_add(v3_add(at, v3_scale(n, 1e-4f)), rest);
                q = hs_contact_prev(np, v3_add(q, v3_sub(np, p)), v3_scale(n, v3_len(v3_sub(np, p)) + 1e-6f), mu);
                p = np;
            }
        }
#ifdef HS_GPU_COLLIDERS
        if ((flags & HSF_GPU_COLLIDERS) != 0) { // S2: the colliders' signed distance grids (shaders/sdf_sample.glsl)
            float sd, sfr, rad = hs_par(hs, HSP_RADIUS);
            vec3 sv, sn;
            if (sdf_sample(p, sd, sv, sn, sfr) && sd < rad) {
                vec3 push = v3_scale(sn, rad - sd); // out to the radius along the gradient
                vec3 np = v3_add(p, push);
                q = hs_contact_prev(np, v3_add(q, push), push, mu);
                p = np;
            }
        }
#endif
        hs_set_p(hs, i, p);
        hs_set_q(hs, i, q);
    }
    // The stretch limit, from the root out (follow the leader), its correction mostly kept out of the velocity; after
    // the collisions, so it holds whatever they did (the points follow their parent, which is outside)
    float stretch = hs_par(hs, HSP_STRETCH);
    for (int i = a + 1; i < e; i++) {
        vec3 p0 = hs_p(hs, i - 1), p1 = hs_p(hs, i), d = v3_sub(p1, p0);
        float l = v3_len(d), lim = hs_rest(hs, i * HSR_SIZE + HSR_LEN) * (1.0f + stretch);
        if (l <= lim || l < 1e-12f) continue;
        vec3 np = v3_add(p0, v3_scale(d, lim / l));
        hs_set_q(hs, i, v3_add(hs_q(hs, i), v3_scale(v3_sub(np, p1), 0.9f)));
        hs_set_p(hs, i, np);
    }
}

#endif

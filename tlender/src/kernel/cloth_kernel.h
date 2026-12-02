// The cloth / soft body solver step of one vertex, shared by the CPU (cloth_solver.c) and the GPU (shaders/cloth.comp):
// Vertex Block Descent (Chen, Macklin, Yuksel et al. 2024, "Vertex Block Descent", SIGGRAPH): each substep minimizes the
// variational energy of implicit Euler (the inertia (m / 2h^2) |x - y|^2 plus the elastic, contact and pin energies)
// by Gauss-Seidel over vertices, the vertices of one graph color in parallel. A vertex's update is one Newton step on
// its own 3x3 block: x += H^-1 f, with f and H gathered from the elements around it.
//
// Elements (all read from the flat buffers below):
//   - membrane triangles: orthotropic Saint Venant-Kirchhoff on the Green strain in the rest frame aligned to the UV
//     map (warp along u, weft along v), with Blender's tension / compression split (the stiffness of a direction
//     depends on the sign of its strain) and a shear modulus; the Hessian is the Gauss-Newton one plus the positive
//     second-derivative terms (always positive semi-definite);
//   - bending hinges: the dihedral angle of the two triangles of an edge against its rest angle (Grinspun et al.
//     2003, "Discrete Shells"; the angle gradient of Bridson et al. 2003), Gauss-Newton Hessian;
//   - springs: rest length (internal springs) or zero (sewing: Marvelous Designer's seams, Blender's sewing springs),
//     with a force limit;
//   - targets: pins (a vertex group) and the goal springs of soft bodies, and the shape matching goals of the soft
//     body clusters (Mueller et al. 2005), each a spring to a point;
//   - collider contacts (vertex against a collider triangle, found by cloth_solver.c at the substep's start): a
//     quadratic penalty that keeps the vertex `radius` above the triangle's plane on the side it was on, with
//     lagged IPC friction (Li et al. 2020) relative to the collider's motion;
//   - self contacts (each vertex against the cloth's own triangles near it, found by the kernel at every substep's
//     start through a hash grid of the vertices): the same penalty, and the conservative bound of VBD (a vertex moves
//     at most a fraction of its distance to its contacts), so the layers of a fold do not cross.
// Damping is Rayleigh's on every element (kd / h times its stiffness Hessian, as VBD); air drag is implicit.
//
// Each side provides before including this file:
//   vec3 ck_x(CK_ARG, int i)      the current iterate of vertex i
//   vec4 ck_xt(CK_ARG, int i)     the substep's start (w: the mass, 0 = fixed)
//   vec4 ck_y(CK_ARG, int i)      the inertia target x + h v + h^2 a (w: the air drag coefficient)
//   vec4 ck_tgt(CK_ARG, int i)    the pin / goal target (w: its stiffness, 0 none)
//   vec4 ck_smg(CK_ARG, int i)    the shape matching goal (w: its stiffness, 0 none)
//   float ck_f(CK_ARG, int i)     the float data (parameters CKP_*, then the element records)
//   vec4 ck_f4(CK_ARG, int i)     four of them from i (a multiple of 4: the records are aligned)
//   kuint ck_u(CK_ARG, int i)     the index data (the per-vertex lists)
//   kuint ck_sg(CK_ARG, int b)    the self collision grid: bucket b's first entry (buckets + 1 of them)
//   kuint ck_sv(CK_ARG, int k)    its entries: the vertices, by bucket
#ifndef CLOTH_KERNEL_H
#define CLOTH_KERNEL_H

#include "cloth_layout.h"

// --- Symmetric 3x3 ---
KSTRUCT(CkSym)
struct CkSym {
    float xx, xy, xz, yy, yz, zz;
};
KFN CkSym ck_sym_diag(float d) {
    CkSym r;
    r.xx = d; r.yy = d; r.zz = d;
    r.xy = 0.0f; r.xz = 0.0f; r.yz = 0.0f;
    return r;
}
KFN CkSym ck_sym_add(CkSym a, CkSym b) {
    CkSym r;
    r.xx = a.xx + b.xx; r.xy = a.xy + b.xy; r.xz = a.xz + b.xz;
    r.yy = a.yy + b.yy; r.yz = a.yz + b.yz; r.zz = a.zz + b.zz;
    return r;
}
KFN CkSym ck_sym_scale(CkSym a, float s) {
    CkSym r;
    r.xx = a.xx * s; r.xy = a.xy * s; r.xz = a.xz * s;
    r.yy = a.yy * s; r.yz = a.yz * s; r.zz = a.zz * s;
    return r;
}
// a + s v v^T
KFN CkSym ck_sym_outer(CkSym a, vec3 v, float s) {
    CkSym r;
    r.xx = a.xx + s * v.x * v.x; r.xy = a.xy + s * v.x * v.y; r.xz = a.xz + s * v.x * v.z;
    r.yy = a.yy + s * v.y * v.y; r.yz = a.yz + s * v.y * v.z; r.zz = a.zz + s * v.z * v.z;
    return r;
}
KFN CkSym ck_sym_add_diag(CkSym a, float d) {
    CkSym r = a;
    r.xx += d; r.yy += d; r.zz += d;
    return r;
}
KFN vec3 ck_sym_mul(CkSym a, vec3 v) {
    return v3(a.xx * v.x + a.xy * v.y + a.xz * v.z, a.xy * v.x + a.yy * v.y + a.yz * v.z,
              a.xz * v.x + a.yz * v.y + a.zz * v.z);
}
// H^-1 b by the cofactors; zero when H is (nearly) singular.
KFN vec3 ck_sym_solve(CkSym a, vec3 b) {
    float c00 = a.yy * a.zz - a.yz * a.yz;
    float c01 = a.xz * a.yz - a.xy * a.zz;
    float c02 = a.xy * a.yz - a.xz * a.yy;
    float det = a.xx * c00 + a.xy * c01 + a.xz * c02;
    float tr = a.xx + a.yy + a.zz;
    if (!(fabsf(det) > 1e-20f * tr * tr * tr) || !(tr > 0.0f)) return v3(0.0f, 0.0f, 0.0f);
    float c11 = a.xx * a.zz - a.xz * a.xz;
    float c12 = a.xy * a.xz - a.xx * a.yz;
    float c22 = a.xx * a.yy - a.xy * a.xy;
    float id = 1.0f / det;
    return v3((c00 * b.x + c01 * b.y + c02 * b.z) * id, (c01 * b.x + c11 * b.y + c12 * b.z) * id,
              (c02 * b.x + c12 * b.y + c22 * b.z) * id);
}
// I - n n^T scaled
KFN CkSym ck_sym_tangent(vec3 n, float s) {
    CkSym r = ck_sym_diag(s);
    return ck_sym_outer(r, n, -s);
}

// A force (minus the energy gradient) and its Hessian block
KSTRUCT(CkFH)
struct CkFH {
    vec3 f;
    CkSym H;
};
KFN CkFH ck_fh_zero() {
    CkFH r;
    r.f = v3(0.0f, 0.0f, 0.0f);
    r.H = ck_sym_diag(0.0f);
    return r;
}

KFN int ck_fi(CK_ARG, int i) { return kfloat_as_int(ck_f(ck, i)); }
// A vertex's displacement over the substep so far
KFN vec3 ck_disp(CK_ARG, int i) {
    vec4 t = ck_xt(ck, i);
    return v3_sub(ck_x(ck, i), v3(t.x, t.y, t.z));
}

// Rayleigh damping of an element's block: the force -(kd/h) H dx and the Hessian (kd/h) H, dx the vertex's displacement
// relative to the element's mean one (VBD takes the absolute one: with the block alone it damps a free fall too, like a
// drag as strong as the stiffness)
KFN CkFH ck_damp(CkFH e, float kd, float h, vec3 dx) {
    CkFH r = e;
    if (kd > 0.0f) {
        float s = kd / h;
        r.f = v3_sub(r.f, v3_scale(ck_sym_mul(e.H, dx), s));
        r.H = ck_sym_add(e.H, ck_sym_scale(e.H, s));
    }
    return r;
}

// --- Membrane: corner `corner` of triangle t ---
KFN CkFH ck_tri(CK_ARG, int t, int corner) {
    int o = KINT(ck_f(ck, CKP_TRI)) + t * CKT_SIZE;
    vec4 r0 = ck_f4(ck, o), r1 = ck_f4(ck, o + 4), r2 = ck_f4(ck, o + 8), r3 = ck_f4(ck, o + 12);
    int a = kfloat_as_int(r0.x), b = kfloat_as_int(r0.y), c = kfloat_as_int(r0.z);
    vec3 x0 = ck_x(ck, a), x1 = ck_x(ck, b), x2 = ck_x(ck, c);
    float area = r0.w;
    float d00 = r1.x, d01 = r1.y, d10 = r1.z, d11 = r1.w;
    vec3 e1 = v3_sub(x1, x0), e2 = v3_sub(x2, x0);
    vec3 fu = v3_add(v3_scale(e1, d00), v3_scale(e2, d10));
    vec3 fv = v3_add(v3_scale(e1, d01), v3_scale(e2, d11));
    float bu = corner == 0 ? -(d00 + d10) : (corner == 1 ? d00 : d10);
    float bv = corner == 0 ? -(d01 + d11) : (corner == 1 ? d01 : d11);
    float euu = 0.5f * (v3_dot(fu, fu) - 1.0f);
    float evv = 0.5f * (v3_dot(fv, fv) - 1.0f);
    float euv = 0.5f * v3_dot(fu, fv);
    float yu = euu >= 0.0f ? r2.x : r2.y;
    float yv = evv >= 0.0f ? r2.z : r2.w;
    float g4 = 4.0f * r3.x;
    vec3 gu = v3_scale(fu, bu), gv = v3_scale(fv, bv);
    vec3 gs = v3_scale(v3_add(v3_scale(fv, bu), v3_scale(fu, bv)), 0.5f);
    vec3 grad = v3_scale(v3_add(v3_add(v3_scale(gu, yu * euu), v3_scale(gv, yv * evv)), v3_scale(gs, g4 * euv)), area);
    CkSym H = ck_sym_diag(area * (yu * fmaxf(euu, 0.0f) * bu * bu + yv * fmaxf(evv, 0.0f) * bv * bv +
                                  g4 * fmaxf(euv * bu * bv, 0.0f)));
    H = ck_sym_outer(H, gu, area * yu);
    H = ck_sym_outer(H, gv, area * yv);
    H = ck_sym_outer(H, gs, area * g4);
    CkFH r;
    r.f = v3_neg(grad);
    r.H = H;
    if (r3.y <= 0.0f) return r;
    int vi = corner == 0 ? a : (corner == 1 ? b : c);
    vec3 dm = v3_scale(v3_add(v3_add(ck_disp(ck, a), ck_disp(ck, b)), ck_disp(ck, c)), 1.0f / 3.0f);
    return ck_damp(r, r3.y, ck_f(ck, CKP_H), v3_sub(ck_disp(ck, vi), dm));
}

// --- Bending: the dihedral angle of hinge h and its gradient on the hinge's 4 vertices ---
// v0 v1: the shared edge; v2: the third vertex of the first triangle, v3 of the second. The angle grows when v2 moves
// along the first triangle's normal.
KSTRUCT(CkHinge)
struct CkHinge {
    float theta;
    vec3 g0, g1, g2, g3;
    bool ok;
};
KFN CkHinge ck_hinge_angle(vec3 xa, vec3 xb, vec3 p, vec3 q) {
    CkHinge r;
    r.ok = false;
    r.theta = 0.0f;
    r.g0 = v3(0.0f, 0.0f, 0.0f); r.g1 = r.g0; r.g2 = r.g0; r.g3 = r.g0;
    vec3 e = v3_sub(xb, xa);
    float el = v3_len(e);
    vec3 n1 = v3_cross(v3_sub(p, xa), v3_sub(p, xb));
    vec3 n2 = v3_cross(v3_sub(q, xb), v3_sub(q, xa));
    float l1 = v3_dot(n1, n1), l2 = v3_dot(n2, n2);
    if (el < 1e-12f || l1 < 1e-24f || l2 < 1e-24f) return r;
    vec3 ee = v3_scale(e, 1.0f / el);
    vec3 u1 = v3_scale(n1, 1.0f / l1), u2 = v3_scale(n2, 1.0f / l2);
    vec3 a1 = v3_scale(n1, 1.0f / sqrtf(l1)), a2 = v3_scale(n2, 1.0f / sqrtf(l2));
    r.theta = atan2f(v3_dot(v3_cross(a2, a1), ee), v3_dot(a1, a2));
    r.g2 = v3_scale(u1, el);
    r.g3 = v3_scale(u2, el);
    r.g0 = v3_add(v3_scale(u1, v3_dot(v3_sub(p, xb), ee)), v3_scale(u2, v3_dot(v3_sub(q, xb), ee)));
    r.g1 = v3_neg(v3_add(v3_scale(u1, v3_dot(v3_sub(p, xa), ee)), v3_scale(u2, v3_dot(v3_sub(q, xa), ee))));
    r.ok = true;
    return r;
}
// The angle and the gradient of one vertex only (the block solve needs no more): ck_hinge_angle's formulas.
KFN CkFH ck_hinge(CK_ARG, int hi, int local) {
    int o = KINT(ck_f(ck, CKP_HINGE)) + hi * CKH_SIZE;
    vec4 r0 = ck_f4(ck, o), r1 = ck_f4(ck, o + 4);
    int v0 = kfloat_as_int(r0.x), v1 = kfloat_as_int(r0.y), v2 = kfloat_as_int(r0.z), v3i = kfloat_as_int(r0.w);
    vec3 xa = ck_x(ck, v0), xb = ck_x(ck, v1), p = ck_x(ck, v2), q = ck_x(ck, v3i);
    CkFH r = ck_fh_zero();
    vec3 e = v3_sub(xb, xa);
    vec3 n1 = v3_cross(v3_sub(p, xa), v3_sub(p, xb));
    vec3 n2 = v3_cross(v3_sub(q, xb), v3_sub(q, xa));
    float el2 = v3_dot(e, e), l1 = v3_dot(n1, n1), l2 = v3_dot(n2, n2);
    if (el2 < 1e-24f || l1 < 1e-24f || l2 < 1e-24f) return r;
    float el = sqrtf(el2);
    // atan2 of the normalized sine and cosine is the same as of these (scaled by |n1| |n2| alike)
    float theta = atan2f(v3_dot(v3_cross(n2, n1), e) / el, v3_dot(n1, n2));
    float d = theta - r1.x;
    // the rest angle may be near +-pi (a fold): take the shortest way around
    if (d > K_PI) d -= K_2PI;
    if (d < -K_PI) d += K_2PI;
    vec3 gg;
    if (local == 2) gg = v3_scale(n1, el / l1);
    else if (local == 3) gg = v3_scale(n2, el / l2);
    else if (local == 0) gg = v3_add(v3_scale(n1, v3_dot(v3_sub(p, xb), e) / (el * l1)), v3_scale(n2, v3_dot(v3_sub(q, xb), e) / (el * l2)));
    else gg = v3_neg(v3_add(v3_scale(n1, v3_dot(v3_sub(p, xa), e) / (el * l1)), v3_scale(n2, v3_dot(v3_sub(q, xa), e) / (el * l2))));
    float k = r1.y;
    r.f = v3_scale(gg, -k * d);
    r.H = ck_sym_outer(ck_sym_diag(0.0f), gg, k);
    if (r1.z <= 0.0f) return r;
    int vi = local == 0 ? v0 : (local == 1 ? v1 : (local == 2 ? v2 : v3i));
    vec3 dm = v3_scale(v3_add(v3_add(ck_disp(ck, v0), ck_disp(ck, v1)), v3_add(ck_disp(ck, v2), ck_disp(ck, v3i))), 0.25f);
    return ck_damp(r, r1.z, ck_f(ck, CKP_H), v3_sub(ck_disp(ck, vi), dm));
}

// --- A rope's bending across two edges (i, m, j): L = x_i - 2 x_m + x_j split along the chord t = x_j - x_i and across
// it, E = k/2 ((|L_perp| - p0)^2 + (L.t - a0)^2) (p0, a0: the rest shape's). A straight rope resists bending at first
// order; the distance spring i-j it replaces did not (a straight hose had no bending stiffness: it swung like a
// string and never settled). The block Hessian is k c^2 I (c: 1 at the ends, -2 in the middle): exact at p0 = 0.
KSTRUCT(CkLineBend)
struct CkLineBend {
    vec3 g;       // dE/dL / k
    float dp, dt; // the across and along parts off their rest values
};
KFN CkLineBend ck_line_bend_parts(vec3 xi, vec3 xm, vec3 xj, float p0, float a0) {
    vec3 L = v3_add(v3_sub(xi, v3_scale(xm, 2.0f)), xj), ch = v3_sub(xj, xi);
    float cl = v3_len(ch);
    vec3 t = cl > 1e-9f ? v3_scale(ch, 1.0f / cl) : v3(0.0f, 0.0f, 1.0f);
    float lt = v3_dot(L, t);
    vec3 lp = v3_sub(L, v3_scale(t, lt));
    float pl = v3_len(lp);
    CkLineBend b;
    b.g = v3_scale(t, lt - a0);
    if (pl > 1e-9f) b.g = v3_add(b.g, v3_scale(lp, (pl - p0) / pl));
    b.dp = pl - p0;
    b.dt = lt - a0;
    return b;
}
KFN CkFH ck_line_bend(CK_ARG, int o, int side) {
    int i = ck_fi(ck, o), j = ck_fi(ck, o + 1), m = ck_fi(ck, o + 6);
    float k = ck_f(ck, o + 3), kd = ck_f(ck, o + 4);
    vec3 g = ck_line_bend_parts(ck_x(ck, i), ck_x(ck, m), ck_x(ck, j), ck_f(ck, o + 7), ck_f(ck, o + 8)).g;
    float c = side == 2 ? -2.0f : 1.0f;
    CkFH r = ck_fh_zero();
    r.f = v3_scale(g, -k * c);
    r.H = ck_sym_diag(k * c * c);
    if (kd > 0.0f) { // Rayleigh: on the change of L over the substep
        float s = kd / ck_f(ck, CKP_H);
        vec3 dl = v3_add(v3_sub(ck_disp(ck, i), v3_scale(ck_disp(ck, m), 2.0f)), ck_disp(ck, j));
        r.f = v3_sub(r.f, v3_scale(dl, k * c * s));
        r.H = ck_sym_add(r.H, ck_sym_diag(k * c * c * s));
    }
    return r;
}

// --- Springs (side 0: vertex i, 1: vertex j; 2: the middle one of a rope's bending, ck_line_bend) ---
KFN CkFH ck_spring(CK_ARG, int s, int side) {
    int o = KINT(ck_f(ck, CKP_SPRING)) + s * CKS_SIZE;
    if (ck_fi(ck, o + 6) >= 0) return ck_line_bend(ck, o, side);
    int i = ck_fi(ck, o), j = ck_fi(ck, o + 1);
    vec3 d = side == 0 ? v3_sub(ck_x(ck, i), ck_x(ck, j)) : v3_sub(ck_x(ck, j), ck_x(ck, i));
    float rest = ck_f(ck, o + 2), k = ck_f(ck, o + 3), lim = ck_f(ck, o + 5);
    float l = v3_len(d);
    CkFH r = ck_fh_zero();
    if (rest <= 0.0f) { // zero length: (k/2) |d|^2
        r.f = v3_scale(d, -k);
        r.H = ck_sym_diag(k);
    } else {
        if (l < 1e-9f) return r;
        vec3 n = v3_scale(d, 1.0f / l);
        r.f = v3_scale(n, -k * (l - rest));
        r.H = ck_sym_outer(ck_sym_diag(k * fmaxf(1.0f - rest / l, 0.0f)), n, k * fminf(rest / l, 1.0f));
    }
    float fl = v3_len(r.f);
    if (lim > 0.0f && fl > lim) { // the force limit (Blender's Max Sewing Force)
        r.f = v3_scale(r.f, lim / fl);
        r.H = ck_sym_scale(r.H, lim / fl);
    }
    vec3 rel = side == 0 ? v3_sub(ck_disp(ck, i), ck_disp(ck, j)) : v3_sub(ck_disp(ck, j), ck_disp(ck, i));
    return ck_damp(r, ck_f(ck, o + 4), ck_f(ck, CKP_H), v3_scale(rel, 0.5f));
}

// --- Friction (lagged IPC): the tangential displacement u (relative to the other side) under a normal force lambda
KFN CkFH ck_friction(vec3 u, vec3 n, float mu, float lambda, float eps) {
    CkFH r = ck_fh_zero();
    if (mu <= 0.0f || lambda <= 0.0f) return r;
    vec3 ut = v3_sub(u, v3_scale(n, v3_dot(u, n)));
    float ul = v3_len(ut);
    float s = mu * lambda / fmaxf(ul, eps);
    r.f = v3_scale(ut, -s);
    r.H = ck_sym_tangent(n, s);
    return r;
}

// --- Self contacts ---
KSTRUCT(CkClosest)
struct CkClosest {
    vec3 p;      // the closest point on the triangle / the second edge
    vec3 q;      // the closest point on the first edge (edge-edge)
    float w0, w1, w2, w3; // the weights of the record's vertices in the separation (q - p): roles 0..3
};
// The closest point of triangle (a, b, c) to x (Ericson, "Real-Time Collision Detection" 5.1.5), as barycentrics.
KFN vec3 ck_closest_tri(vec3 x, vec3 a, vec3 b, vec3 c) {
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(x, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return v3(1.0f, 0.0f, 0.0f);
    vec3 bp = v3_sub(x, b);
    float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return v3(0.0f, 1.0f, 0.0f);
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        float t = d1 / (d1 - d3);
        return v3(1.0f - t, t, 0.0f);
    }
    vec3 cp = v3_sub(x, c);
    float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return v3(0.0f, 0.0f, 1.0f);
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        float t = d2 / (d2 - d6);
        return v3(1.0f - t, 0.0f, t);
    }
    float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        float t = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return v3(0.0f, 1.0f - t, t);
    }
    float den = 1.0f / (va + vb + vc);
    float v = vb * den, w = vc * den;
    return v3(1.0f - v - w, v, w);
}
// Behind a triangle's plane (e = x - closest point, sd its part along the normal) but beside the triangle, not under it:
// its plane projection is off the triangle. Over a box's edge the vertex was taken as inside the side face (its plane
// distance) and pushed sideways off the top with the full penalty, against the cloth: edges at the corners of a table
// or a cube stretched 5 to 7 times. The point is outside the solid through that face (a convex solid: in front of the
// neighbour face, which pushes it), so the face leaves it alone (CK_FAR). Under a quad's diagonal the projection is on
// the edge (within the tolerance): still under the face.
#define CK_FAR 1e30f
KFN bool ck_beyond_edge(vec3 e, float sd, vec3 a, vec3 b, vec3 c) {
    if (sd >= 0.0f) return false;
    float lat2 = v3_dot(e, e) - sd * sd, tol = 1e-4f * (v3_len(v3_sub(b, a)) + v3_len(v3_sub(c, a)));
    return lat2 > tol * tol;
}
// The closest points of segments p1-q1 and p2-q2 (Ericson 5.1.9): (s, t) on each.
KFN float2 ck_closest_seg(vec3 p1, vec3 q1, vec3 p2, vec3 q2) {
    vec3 d1 = v3_sub(q1, p1), d2 = v3_sub(q2, p2), r = v3_sub(p1, p2);
    float a = v3_dot(d1, d1), e = v3_dot(d2, d2), f = v3_dot(d2, r);
    float s = 0.0f, t = 0.0f;
    if (a <= 1e-14f && e <= 1e-14f) return make_float2(0.0f, 0.0f);
    if (a <= 1e-14f) {
        t = clampf(f / e, 0.0f, 1.0f);
        return make_float2(0.0f, t);
    }
    float c = v3_dot(d1, r);
    if (e <= 1e-14f) {
        s = clampf(-c / a, 0.0f, 1.0f);
        return make_float2(s, 0.0f);
    }
    float b = v3_dot(d1, d2), den = a * e - b * b;
    s = den > 1e-14f * a * e ? clampf((b * f - c * e) / den, 0.0f, 1.0f) : 0.0f;
    t = (b * s + f) / e;
    if (t < 0.0f) {
        t = 0.0f;
        s = clampf(-c / a, 0.0f, 1.0f);
    } else if (t > 1.0f) {
        t = 1.0f;
        s = clampf((b - c) / a, 0.0f, 1.0f);
    }
    return make_float2(s, t);
}
// --- Collider contact c of a vertex: over the triangle's inside, the distance to its plane (on the side kept);
// beyond an edge or a corner, the distance to that feature (a vertex slides around convex edges without a bulge).
KFN vec3 ck_coll_corner(CK_ARG, int l, int corner, float t) {
    vec4 a = ck_f4(ck, l + corner * 4), b = ck_f4(ck, l + 12 + corner * 4);
    vec3 p0 = v3(a.x, a.y, a.z), p1 = v3(b.x, b.y, b.z);
    return v3_add(p0, v3_scale(v3_sub(p1, p0), t));
}
KFN CkFH ck_contact(CK_ARG, int o, vec3 x, vec3 xt) {
    vec4 r0 = ck_f4(ck, o);
    int l = KINT(ck_f(ck, CKP_COLL)) + kfloat_as_int(r0.x) * CKL_SIZE;
    float side = r0.y, rad = r0.z, mu = r0.w, k = ck_f(ck, o + 4);
    float t0 = ck_f(ck, CKP_T0), t1 = ck_f(ck, CKP_T1);
    vec3 a = ck_coll_corner(ck, l, 0, t1), b = ck_coll_corner(ck, l, 1, t1), cc = ck_coll_corner(ck, l, 2, t1);
    vec3 n = v3_scale(v3_norm(v3_cross(v3_sub(b, a), v3_sub(cc, a))), side);
    vec3 bc = ck_closest_tri(x, a, b, cc);
    vec3 cp = v3_add(v3_add(v3_scale(a, bc.x), v3_scale(b, bc.y)), v3_scale(cc, bc.z));
    // the collider's point under the vertex moved by this much over the substep (the friction is relative to it)
    vec3 c0 = v3_add(v3_add(v3_scale(ck_coll_corner(ck, l, 0, t0), bc.x), v3_scale(ck_coll_corner(ck, l, 1, t0), bc.y)),
                     v3_scale(ck_coll_corner(ck, l, 2, t0), bc.z));
    vec3 mot = v3_sub(cp, c0);
    vec3 e = v3_sub(x, cp);
    float dn = v3_dot(e, n);
    float d = dn;
    vec3 dir = n;
    bool inside = bc.x > 1e-6f && bc.y > 1e-6f && bc.z > 1e-6f;
    if (!inside && dn > 0.0f) {
        float el = v3_len(e);
        if (el > 1e-9f) {
            d = el;
            dir = v3_scale(e, 1.0f / el);
        }
    } else if (!inside && ck_beyond_edge(e, dn, a, b, cc)) d = CK_FAR; // beside it, behind its plane: not this face's
    CkFH r = ck_fh_zero();
    if (d >= rad) return r;
    float lambda = k * (rad - d);
    r.f = v3_scale(dir, lambda);
    r.H = ck_sym_outer(r.H, dir, k);
    CkFH fr = ck_friction(v3_sub(v3_sub(x, xt), mot), dir, mu, lambda, ck_f(ck, CKP_FRICTION_EPS));
    r.f = v3_add(r.f, fr.f);
    r.H = ck_sym_add(r.H, fr.H);
    return r;
}

// --- Collider detection of vertex i at the substep's start (the kernel's own pass: CPU and GPU find the same) ---
// The hash grid holds every collider triangle in the cells its swept box (over the frame) covers, grown by the largest
// reach (CKP_CREACH), so a vertex reads only its own cell. Kept: the CKC_SLOTS nearest triangles it may touch during the
// substep, with the side it is on at the substep's start (single sided: the normal's side, unless deeper than the inner
// thickness: Blender's).
KFN kuint ck_cell_hash(int x, int y, int z, kuint mask) {
    return (KUINT(x) * 73856093u ^ KUINT(y) * 19349663u ^ KUINT(z) * 83492791u) & mask;
}
KSTRUCT(CkDetect)
struct CkDetect {
    int t0, t1, t2;
    float s0, s1, s2;
    float d0, d1, d2;
    vec3 n0, n1, n2; // the triangles' normals (at the substep's start)
    float sd0;       // the nearest one's signed distance (< 0: the vertex is behind it)
};
KFN CkDetect ck_detect_vertex(CK_ARG, int i) {
    CkDetect r;
    r.t0 = -1; r.t1 = -1; r.t2 = -1;
    r.s0 = 1.0f; r.s1 = 1.0f; r.s2 = 1.0f;
    r.d0 = K_INF; r.d1 = K_INF; r.d2 = K_INF;
    r.n0 = v3(0.0f, 0.0f, 1.0f); r.n1 = r.n0; r.n2 = r.n0;
    r.sd0 = 0.0f;
    int go = KINT(ck_f(ck, CKP_CGRID));
    vec4 xt4 = ck_xt(ck, i);
    if (go <= 0 || xt4.w <= 0.0f) return r;
    if ((ck_fi(ck, KINT(ck_f(ck, CKP_VFLAG)) + i) & CVF_NO_OBJ) != 0) return r;
    vec3 p = v3(xt4.x, xt4.y, xt4.z);
    vec4 y4 = ck_y(ck, i);
    float move = v3_len(v3_sub(v3(y4.x, y4.y, y4.z), p));
    float cdist = ck_f(ck, CKP_CDIST), creach = ck_f(ck, CKP_CREACH);
    float t0 = ck_f(ck, CKP_T0), t1 = ck_f(ck, CKP_T1);
    vec4 g0 = ck_f4(ck, go), g1 = ck_f4(ck, go + 4);
    float cell = g0.w;
    kuint mask = kfloat_as_uint(g1.x);
    int starts = kfloat_as_int(g1.y), items = kfloat_as_int(g1.z);
    kuint hb = ck_cell_hash(KINT(floorf((p.x - g0.x) / cell)), KINT(floorf((p.y - g0.y) / cell)), KINT(floorf((p.z - g0.z) / cell)), mask);
    int k0 = KINT(ck_u(ck, starts + KINT(hb))), k1 = KINT(ck_u(ck, starts + KINT(hb) + 1));
    int lo = KINT(ck_f(ck, CKP_COLL));
    int prev = -1;
    for (int k = k0; k < k1; k++) {
        int t = KINT(ck_u(ck, items + k));
        if (t == prev) continue; // a triangle's cells hashing to one bucket come in a row
        prev = t;
        int l = lo + t * CKL_SIZE;
        vec4 tp = ck_f4(ck, l + 24); // outer, inner, friction, single
        vec3 a0 = ck_coll_corner(ck, l, 0, t0), b0 = ck_coll_corner(ck, l, 1, t0), c0 = ck_coll_corner(ck, l, 2, t0);
        vec3 nn = v3_cross(v3_sub(b0, a0), v3_sub(c0, a0));
        if (v3_dot(nn, nn) < 1e-24f) continue;
        nn = v3_norm(nn);
        vec3 bc = ck_closest_tri(p, a0, b0, c0);
        vec3 cp0 = v3_add(v3_add(v3_scale(a0, bc.x), v3_scale(b0, bc.y)), v3_scale(c0, bc.z));
        float sd = v3_dot(v3_sub(p, cp0), nn);
        // beside it, behind its plane: outside through this face (ck_coll_geo leaves it alone until it is in front)
        if (tp.w > 0.5f && ck_beyond_edge(v3_sub(p, cp0), sd, a0, b0, c0)) sd = v3_len(v3_sub(p, cp0));
        float side = sd >= 0.0f ? 1.0f : -1.0f;
        if (tp.w > 0.5f) {
            if (sd < -tp.y) continue; // deeper than the inner thickness: left alone
            side = 1.0f;
        }
        vec3 a1 = ck_coll_corner(ck, l, 0, t1), b1 = ck_coll_corner(ck, l, 1, t1), c1 = ck_coll_corner(ck, l, 2, t1);
        vec3 bc1 = ck_closest_tri(p, a1, b1, c1);
        vec3 cp1 = v3_add(v3_add(v3_scale(a1, bc1.x), v3_scale(b1, bc1.y)), v3_scale(c1, bc1.z));
        float d = fminf(v3_len(v3_sub(p, cp0)), v3_len(v3_sub(p, cp1)));
        float reach = fminf(cdist + tp.x + move + v3_len(v3_sub(cp1, cp0)) + 0.002f, creach);
        if (d > reach) continue;
        if (d < r.d0) {
            r.t2 = r.t1; r.s2 = r.s1; r.d2 = r.d1; r.n2 = r.n1;
            r.t1 = r.t0; r.s1 = r.s0; r.d1 = r.d0; r.n1 = r.n0;
            r.t0 = t; r.s0 = side; r.d0 = d; r.n0 = nn; r.sd0 = tp.w > 0.5f ? sd : 0.0f; // (two sided: no inside)
        } else if (d < r.d1) {
            r.t2 = r.t1; r.s2 = r.s1; r.d2 = r.d1; r.n2 = r.n1;
            r.t1 = t; r.s1 = side; r.d1 = d; r.n1 = nn;
        } else if (d < r.d2) {
            r.t2 = t; r.s2 = side; r.d2 = d; r.n2 = nn;
        }
    }
    // Behind the nearest triangle of a closed (single sided) collider: the slots facing the other way are the far wall
    // of a thin part (an arm, a leg); each pushed out through its own side, the pushes cancelled and the vertex stayed
    // inside. Only the near wall pushes then.
    if (r.t0 >= 0 && r.sd0 < 0.0f) {
        if (r.t2 >= 0 && v3_dot(r.n2, r.n0) < 0.0f) r.t2 = -1;
        if (r.t1 >= 0 && v3_dot(r.n1, r.n0) < 0.0f) {
            r.t1 = r.t2; r.s1 = r.s2; r.d1 = r.d2; r.n1 = r.n2;
            r.t2 = -1;
        }
    }
    return r;
}

// The distance of x to the slot's triangle at time t (along its normal on the slot's side over the inside, to the
// nearest feature beyond an edge on the outer side), the push direction and the closest point.
KSTRUCT(CkCollGeo)
struct CkCollGeo {
    float d;
    vec3 dir, cp, bc;
};
KFN CkCollGeo ck_coll_geo(CK_ARG, int l, float side, vec3 x, float t) {
    CkCollGeo g;
    vec3 a = ck_coll_corner(ck, l, 0, t), b = ck_coll_corner(ck, l, 1, t), cc = ck_coll_corner(ck, l, 2, t);
    vec3 n = v3_scale(v3_norm(v3_cross(v3_sub(b, a), v3_sub(cc, a))), side);
    g.bc = ck_closest_tri(x, a, b, cc);
    g.cp = v3_add(v3_add(v3_scale(a, g.bc.x), v3_scale(b, g.bc.y)), v3_scale(cc, g.bc.z));
    vec3 e = v3_sub(x, g.cp);
    g.d = v3_dot(e, n);
    g.dir = n;
    bool inside = g.bc.x > 1e-6f && g.bc.y > 1e-6f && g.bc.z > 1e-6f;
    if (!inside && g.d > 0.0f) {
        float el = v3_len(e);
        if (el > 1e-9f) {
            g.d = el;
            g.dir = v3_scale(e, 1.0f / el);
        }
    } else if (!inside && ck_beyond_edge(e, g.d, a, b, cc)) g.d = CK_FAR; // beside it, behind its plane: not this face's
    return g;
}

// The velocity after the substep against its collider contacts. The penalty pushes a vertex out of a collider within
// the substep; that push must not become speed (a vertex starting inside left at 13 m/s, the cloth exploded), but the
// vertex must still be free to leave (a cloth under a moving ball, pulled away by gravity, stuck to it and was dragged
// along, stretched 8 times). So, relative to the collider along the contact's normal: in contact at the end (closer
// than the radius plus a margin) the vertex leaves no faster than it would have without the contact (vpred: its speed
// at the start plus the external accelerations: gravity, wind), an approach loses the collision damping's share; a
// vertex that started the substep inside the radius and ended out of it leaves no faster than that plus a recovery of
// 0.5 m/s (inelastic, as Blender's cloth).
#define CK_PUSH_SPEED 0.5f
KFN vec3 ck_contact_velocity(CK_ARG, int i, vec3 x, vec3 v, vec3 vpred, float h, float damping) {
    int co = KINT(ck_f(ck, CKP_CONTACT)) + i * CKC_SLOTS * CKC_SIZE;
    vec4 xt4 = ck_xt(ck, i);
    vec3 xs = v3(xt4.x, xt4.y, xt4.z);
    for (int k = 0; k < CKC_SLOTS; k++) {
        int o = co + k * CKC_SIZE;
        vec4 r0 = ck_f4(ck, o);
        int t = kfloat_as_int(r0.x);
        if (t < 0) break;
        int l = KINT(ck_f(ck, CKP_COLL)) + t * CKL_SIZE;
        float t0 = ck_f(ck, CKP_T0), t1 = ck_f(ck, CKP_T1);
        CkCollGeo g = ck_coll_geo(ck, l, r0.y, x, t1);
        bool touching = g.d <= r0.z * 1.05f + 1e-4f;
        bool was_in = false;
        if (!touching) {
            CkCollGeo g0 = ck_coll_geo(ck, l, r0.y, xs, t0);
            was_in = g0.d < r0.z;
            if (!was_in) continue;
        }
        vec3 c0 = v3_add(v3_add(v3_scale(ck_coll_corner(ck, l, 0, t0), g.bc.x), v3_scale(ck_coll_corner(ck, l, 1, t0), g.bc.y)),
                         v3_scale(ck_coll_corner(ck, l, 2, t0), g.bc.z));
        vec3 vc = v3_scale(v3_sub(g.cp, c0), 1.0f / h);
        float vn = v3_dot(v3_sub(v, vc), g.dir);
        float free_vn = fmaxf(v3_dot(v3_sub(vpred, vc), g.dir), 0.0f) + (was_in ? CK_PUSH_SPEED : 0.0f);
        if (vn > free_vn) v = v3_sub(v, v3_scale(g.dir, vn - free_vn));
        else if (vn < 0.0f && touching) v = v3_sub(v, v3_scale(g.dir, vn * damping));
    }
    return v;
}

// --- Pressure (closed meshes: balloons, cushions, the soft bodies keeping their volume) ---
// The pressure of a substep from the volume at its start: the uniform one plus the gain times (rest / volume - 1); the
// force on each vertex is the pressure times the volume's gradient there, evaluated where the vertex is.
KFN float ck_pressure_dp(float vol, float p0, float gain, float v0) {
    float av = fabsf(vol);
    float dp = p0;
    if (gain > 0.0f && v0 > 1e-9f && av > 1e-9f) dp += gain * fminf(v0 / av - 1.0f, 20.0f);
    return vol < 0.0f ? -dp : dp; // the normals point in: the inside is the other side
}
KFN float ck_tri_volume(vec3 a, vec3 b, vec3 c) { return v3_dot(a, v3_cross(b, c)) / 6.0f; }
// The gradient of the enclosed volume with respect to vertex i placed at x (the sum over its triangles)
KFN vec3 ck_volume_grad(CK_ARG, int i) {
    int vt = KINT(ck_f(ck, CKP_VT)), n = KINT(ck_f(ck, CKP_N)), to = KINT(ck_f(ck, CKP_TRI));
    int k0 = KINT(ck_u(ck, vt + i)), k1 = KINT(ck_u(ck, vt + i + 1));
    vec3 g = v3(0.0f, 0.0f, 0.0f);
    for (int k = k0; k < k1; k++) {
        kuint it = ck_u(ck, vt + n + 1 + k);
        int t = KINT(it >> 2), corner = KINT(it & 3u);
        vec3 p0 = ck_x(ck, ck_fi(ck, to + t * CKT_SIZE)), p1 = ck_x(ck, ck_fi(ck, to + t * CKT_SIZE + 1));
        vec3 p2 = ck_x(ck, ck_fi(ck, to + t * CKT_SIZE + 2));
        // the other two corners in cyclic order after this one
        vec3 u = corner == 0 ? p1 : (corner == 1 ? p2 : p0), w = corner == 0 ? p2 : (corner == 1 ? p0 : p1);
        g = v3_add(g, v3_scale(v3_cross(u, w), 1.0f / 6.0f));
    }
    return g;
}
// The volume of vertex i's triangles with it placed at x (the line search's pressure energy: -p V)
KFN float ck_volume_local(CK_ARG, int i, vec3 x) {
    int vt = KINT(ck_f(ck, CKP_VT)), n = KINT(ck_f(ck, CKP_N)), to = KINT(ck_f(ck, CKP_TRI));
    int k0 = KINT(ck_u(ck, vt + i)), k1 = KINT(ck_u(ck, vt + i + 1));
    float v = 0.0f;
    for (int k = k0; k < k1; k++) {
        int t = KINT(ck_u(ck, vt + n + 1 + k) >> 2);
        int a = ck_fi(ck, to + t * CKT_SIZE), b = ck_fi(ck, to + t * CKT_SIZE + 1), c = ck_fi(ck, to + t * CKT_SIZE + 2);
        v += ck_tri_volume(a == i ? x : ck_x(ck, a), b == i ? x : ck_x(ck, b), c == i ? x : ck_x(ck, c));
    }
    return v;
}

// --- Self contacts: each vertex against the cloth's own triangles near it, found at every substep's start ---
// The vertices sit in a hashed grid of cells as large as the search radius (the contact reach plus the longest edge:
// a triangle within reach has a corner within it), filled at the substep's start from xt (ck_sg: the buckets' starts,
// ck_sv: the vertices by bucket). A vertex keeps its CKV_SLOTS nearest triangles that are not its neighbors in the rest
// shape (far there, or folded onto it: much closer now than at rest), with the side it is on. The contact moves the
// vertex only; in a fold each layer's vertices are pushed by the other layer's triangles, so both separate. VBD's
// conservative bound (a vertex moves at most a fraction of its distance to its contacts) keeps them from crossing.
KFN vec3 ck_rest(CK_ARG, int i) {
    vec4 r = ck_f4(ck, KINT(ck_f(ck, CKP_REST)) + i * 4);
    return v3(r.x, r.y, r.z);
}
KFN vec3 ck_xt3(CK_ARG, int i) {
    vec4 t = ck_xt(ck, i);
    return v3(t.x, t.y, t.z);
}
KFN kuint ck_self_bucket(CK_ARG, vec3 p) {
    float cell = ck_f(ck, CKP_SCELL);
    return ck_cell_hash(KINT(floorf(p.x / cell)), KINT(floorf(p.y / cell)), KINT(floorf(p.z / cell)),
                        kfloat_as_uint(ck_f(ck, CKP_SMASK)));
}
// A corner may bring its triangles into a vertex's contacts when it is within the search radius, unless it is a
// neighbor of the vertex at rest that did not fold onto it (in the cloth's own plane nothing is a contact)
KFN bool ck_self_corner_ok(CK_ARG, int c, vec3 p, vec3 rp, float search, float rad) {
    float dnow = v3_len(v3_sub(ck_xt3(ck, c), p));
    if (dnow >= search) return false;
    float drest = v3_len(v3_sub(ck_rest(ck, c), rp));
    return !(drest <= 2.5f * rad && dnow >= 0.5f * drest);
}
KSTRUCT(CkSelfDetect)
struct CkSelfDetect { // the CKV_SLOTS (4) nearest, in order (scalars: arrays indexed at run time spill on the GPU)
    int t0, t1, t2, t3;
    float d0, d1, d2, d3;
    float s0, s1, s2, s3;
};
KFN CkSelfDetect ck_detect_self(CK_ARG, int i) {
    CkSelfDetect r;
    r.t0 = -1; r.t1 = -1; r.t2 = -1; r.t3 = -1;
    r.d0 = K_INF; r.d1 = K_INF; r.d2 = K_INF; r.d3 = K_INF;
    r.s0 = 1.0f; r.s1 = 1.0f; r.s2 = 1.0f; r.s3 = 1.0f;
    float cell = ck_f(ck, CKP_SCELL);
    vec4 xt4 = ck_xt(ck, i);
    if (cell <= 0.0f || xt4.w <= 0.0f) return r;
    int vf = KINT(ck_f(ck, CKP_VFLAG));
    if ((ck_fi(ck, vf + i) & CVF_NO_SELF) != 0) return r;
    vec3 p = v3(xt4.x, xt4.y, xt4.z);
    vec4 y4 = ck_y(ck, i);
    float move = v3_len(v3_sub(v3(y4.x, y4.y, y4.z), p)) * fmaxf(ck_f(ck, CKP_SMOVE), 1.0f);
    float rad = ck_f(ck, CKP_SRAD);
    float reach = 1.25f * rad + fminf(2.0f * move, 2.0f * rad);
    float search = reach + (cell - 3.25f * rad); // the reach plus the longest edge
    vec3 rp = ck_rest(ck, i);
    int n = KINT(ck_f(ck, CKP_N)), vt = KINT(ck_f(ck, CKP_VT)), to = KINT(ck_f(ck, CKP_TRI));
    kuint mask = kfloat_as_uint(ck_f(ck, CKP_SMASK));
    // the cells the search sphere's box touches (the search is at most a cell: 2 per axis, 3 at most); two of them may
    // hash to one bucket: a triangle met twice is kept once (the insertion skips it)
    int x0 = KINT(floorf((p.x - search) / cell)), x1 = KINT(floorf((p.x + search) / cell));
    int y0 = KINT(floorf((p.y - search) / cell)), y1 = KINT(floorf((p.y + search) / cell));
    int z0 = KINT(floorf((p.z - search) / cell)), z1 = KINT(floorf((p.z + search) / cell));
    for (int cz = z0; cz <= z1; cz++)
        for (int cy = y0; cy <= y1; cy++)
            for (int cx = x0; cx <= x1; cx++) {
                kuint hb = ck_cell_hash(cx, cy, cz, mask);
                int b0 = KINT(ck_sg(ck, KINT(hb))), b1 = KINT(ck_sg(ck, KINT(hb) + 1));
                for (int b = b0; b < b1; b++) {
                    int j = KINT(ck_sv(ck, b));
                    if (!ck_self_corner_ok(ck, j, p, rp, search, rad)) continue;
                    int k0 = KINT(ck_u(ck, vt + j)), k1 = KINT(ck_u(ck, vt + j + 1));
                    for (int k = k0; k < k1; k++) {
                        int t = KINT(ck_u(ck, vt + n + 1 + k) >> 2);
                        int ta = ck_fi(ck, to + t * CKT_SIZE), tb = ck_fi(ck, to + t * CKT_SIZE + 1), tc = ck_fi(ck, to + t * CKT_SIZE + 2);
                        if (ta == i || tb == i || tc == i) continue;
                        // each triangle once: through its first corner that may bring it (the others are skipped)
                        if (ta != j && ck_self_corner_ok(ck, ta, p, rp, search, rad)) continue;
                        if (tb != j && ta != j && ck_self_corner_ok(ck, tb, p, rp, search, rad)) continue;
                        vec3 a = ck_xt3(ck, ta), bb = ck_xt3(ck, tb), c = ck_xt3(ck, tc);
                        if ((ck_fi(ck, vf + ta) & ck_fi(ck, vf + tb) & ck_fi(ck, vf + tc) & CVF_NO_SELF) != 0) continue;
                        vec3 bc = ck_closest_tri(p, a, bb, c);
                        vec3 q = v3_add(v3_add(v3_scale(a, bc.x), v3_scale(bb, bc.y)), v3_scale(c, bc.z));
                        float dn = v3_len(v3_sub(p, q));
                        if (dn >= reach) continue;
                        if (!(dn < r.d3 || (dn == r.d3 && t < r.t3))) continue;
                        if (t == r.t0 || t == r.t1 || t == r.t2 || t == r.t3) continue;
                        // neighbors at rest: the rest distance is at most the one to the nearest corner
                        vec3 ra = ck_rest(ck, ta), rb = ck_rest(ck, tb), rc = ck_rest(ck, tc);
                        float dc = fminf(v3_len(v3_sub(rp, ra)), fminf(v3_len(v3_sub(rp, rb)), v3_len(v3_sub(rp, rc))));
                        if (dc <= 2.5f * rad && dn >= 0.5f * dc) continue;
                        vec3 bcr = ck_closest_tri(rp, ra, rb, rc);
                        float dr = v3_len(v3_sub(rp, v3_add(v3_add(v3_scale(ra, bcr.x), v3_scale(rb, bcr.y)), v3_scale(rc, bcr.z))));
                        if (!(dr > 2.5f * rad || dn < 0.5f * dr)) continue;
                        vec3 nn = v3_cross(v3_sub(bb, a), v3_sub(c, a));
                        float side = v3_dot(v3_sub(p, q), nn) >= 0.0f ? 1.0f : -1.0f;
                        // insertion by (distance, triangle)
                        bool g2 = dn < r.d2 || (dn == r.d2 && t < r.t2);
                        bool g1 = dn < r.d1 || (dn == r.d1 && t < r.t1);
                        bool g0 = dn < r.d0 || (dn == r.d0 && t < r.t0);
                        r.t3 = g2 ? r.t2 : t; r.d3 = g2 ? r.d2 : dn; r.s3 = g2 ? r.s2 : side;
                        if (g2) { r.t2 = g1 ? r.t1 : t; r.d2 = g1 ? r.d1 : dn; r.s2 = g1 ? r.s1 : side; }
                        if (g1) { r.t1 = g0 ? r.t0 : t; r.d1 = g0 ? r.d0 : dn; r.s1 = g0 ? r.s0 : side; }
                        if (g0) { r.t0 = t; r.d0 = dn; r.s0 = side; }
                    }
                }
            }
    return r;
}

// The distance of the vertex at x to its slot's triangle (now): along the normal on the side it was found when its
// closest point is inside the triangle (a vertex that went a little through is pushed back), else the plain distance.
KSTRUCT(CkSelfGeo)
struct CkSelfGeo {
    float d;
    vec3 dir;   // the push's direction
    vec3 bc;    // the closest point's barycentric coordinates
    int a, b, c;
};
KFN CkSelfGeo ck_self_geo(CK_ARG, int o, int self, vec3 x) {
    CkSelfGeo g;
    vec4 s0 = ck_f4(ck, o);
    int t = kfloat_as_int(s0.x), to = KINT(ck_f(ck, CKP_TRI));
    g.a = ck_fi(ck, to + t * CKT_SIZE);
    g.b = ck_fi(ck, to + t * CKT_SIZE + 1);
    g.c = ck_fi(ck, to + t * CKT_SIZE + 2);
    vec3 a = g.a == self ? x : ck_x(ck, g.a), b = g.b == self ? x : ck_x(ck, g.b), c = g.c == self ? x : ck_x(ck, g.c);
    g.bc = ck_closest_tri(x, a, b, c);
    vec3 q = v3_add(v3_add(v3_scale(a, g.bc.x), v3_scale(b, g.bc.y)), v3_scale(c, g.bc.z));
    vec3 e = v3_sub(x, q);
    vec3 nn = v3_cross(v3_sub(b, a), v3_sub(c, a));
    float nl = v3_len(nn);
    bool inside = g.bc.x > 1e-6f && g.bc.y > 1e-6f && g.bc.z > 1e-6f;
    if (inside && nl > 1e-12f) {
        g.dir = v3_scale(nn, s0.z / nl);
        g.d = v3_dot(e, g.dir);
    } else {
        g.d = v3_len(e);
        g.dir = g.d > 1e-9f ? v3_scale(e, 1.0f / g.d) : v3(0.0f, 0.0f, 0.0f);
    }
    return g;
}
KFN CkFH ck_self_slot(CK_ARG, int i, int o, vec3 x, vec3 xt) {
    CkFH r = ck_fh_zero();
    CkSelfGeo g = ck_self_geo(ck, o, i, x);
    float rad = ck_f(ck, CKP_SRAD), k = ck_f(ck, o + 1);
    if (g.d >= rad || v3_dot(g.dir, g.dir) < 0.5f) return r;
    float lambda = k * (rad - g.d);
    r.f = v3_scale(g.dir, lambda);
    r.H = ck_sym_outer(r.H, g.dir, k);
    // friction relative to the triangle's point under the vertex
    vec3 db = v3_add(v3_add(v3_scale(v3_sub(ck_x(ck, g.a), ck_xt3(ck, g.a)), g.bc.x), v3_scale(v3_sub(ck_x(ck, g.b), ck_xt3(ck, g.b)), g.bc.y)),
                     v3_scale(v3_sub(ck_x(ck, g.c), ck_xt3(ck, g.c)), g.bc.z));
    CkFH fr = ck_friction(v3_sub(v3_sub(x, xt), db), g.dir, ck_f(ck, CKP_SFRIC), lambda, ck_f(ck, CKP_FRICTION_EPS));
    r.f = v3_add(r.f, fr.f);
    r.H = ck_sym_add(r.H, fr.H);
    return r;
}

// VBD's conservative bound of vertex i at the substep's start: 0.4 of its distance (then) to its nearest self contact (a
// floor of a quarter of the contact radius lets overlapping parts separate); 0: no bound.
KFN float ck_vertex_bound(CK_ARG, int i) {
    int so = KINT(ck_f(ck, CKP_SSLOT));
    if (so <= 0) return 0.0f;
    so += i * CKV_SLOTS * CKV_SIZE;
    int to = KINT(ck_f(ck, CKP_TRI));
    vec3 p = ck_xt3(ck, i);
    float d = K_INF;
    for (int k = 0; k < CKV_SLOTS; k++) {
        int t = ck_fi(ck, so + k * CKV_SIZE);
        if (t < 0) break;
        vec3 a = ck_xt3(ck, ck_fi(ck, to + t * CKT_SIZE)), b = ck_xt3(ck, ck_fi(ck, to + t * CKT_SIZE + 1));
        vec3 c = ck_xt3(ck, ck_fi(ck, to + t * CKT_SIZE + 2));
        vec3 bc = ck_closest_tri(p, a, b, c);
        d = fminf(d, v3_len(v3_sub(p, v3_add(v3_add(v3_scale(a, bc.x), v3_scale(b, bc.y)), v3_scale(c, bc.z)))));
    }
    if (d >= K_INF) return 0.0f;
    return 0.4f * fmaxf(d, 0.25f * ck_f(ck, CKP_SRAD));
}

// --- The strain limit (Provot 1995): after a substep's iterations, no limited edge (the triangles' edges, a rope's
// stretch springs) longer than its limit (CLOTH_STRAIN_MAX of its rest length); a position projection, Gauss-Seidel
// over the vertex colors (each vertex moves by its share of every edge too long, averaged). A cloth wrapped around a
// collider and held by its friction stretched without end (7 times, an explosion to the eye); the projection is
// stronger than the friction, so the cloth slides instead. Pinned vertices (no mass in xt) do not move. The edges at a
// hinge near the substep's stable maximum are not limited (cloth_solver.c strain_limits_for: the projection fought the
// hinges of a stiff strip, which swung wider each substep until it flew apart). Tested and dropped: a stiff penalty in
// the block solve (weaker than the contacts and the friction: nothing changed), the projection inside each block solve
// (free, but cloth hit by a ball flew at 32 m/s and a single iteration let it through the ball).
KFN vec3 ck_strain_vertex(CK_ARG, int i) {
    vec3 x = ck_x(ck, i);
    vec4 xt4 = ck_xt(ck, i);
    int so = KINT(ck_f(ck, CKP_STRAIN));
    if (so <= 0 || xt4.w <= 0.0f) return x;
    int n = KINT(ck_f(ck, CKP_N)), lo = KINT(ck_f(ck, CKP_STRAINLEN));
    int k0 = KINT(ck_u(ck, so + i)), k1 = KINT(ck_u(ck, so + i + 1));
    float wi = 1.0f / xt4.w;
    vec3 acc = v3(0.0f, 0.0f, 0.0f);
    int viol = 0;
    for (int k = k0; k < k1; k++) {
        int j = KINT(ck_u(ck, so + n + 1 + k));
        vec3 d = v3_sub(x, ck_x(ck, j));
        float l = v3_len(d), lmax = ck_f(ck, lo + k);
        if (l <= lmax || l < 1e-9f) continue;
        float mj = ck_xt(ck, j).w;
        float wj = mj > 0.0f ? 1.0f / mj : 0.0f;
        acc = v3_sub(acc, v3_scale(d, (l - lmax) * wi / ((wi + wj) * l)));
        viol++;
    }
    if (viol == 0) return x;
    return v3_add(x, v3_scale(acc, 1.0f / KFLOAT(viol)));
}
// Vertex i has an edge longer than its limit (the passes are skipped when no vertex has: cloth_gpu.c M_SCHECK)
KFN bool ck_strain_violated(CK_ARG, int i) {
    int so = KINT(ck_f(ck, CKP_STRAIN));
    if (so <= 0) return false;
    vec3 x = ck_x(ck, i);
    int n = KINT(ck_f(ck, CKP_N)), lo = KINT(ck_f(ck, CKP_STRAINLEN));
    int k0 = KINT(ck_u(ck, so + i)), k1 = KINT(ck_u(ck, so + i + 1));
    for (int k = k0; k < k1; k++)
        if (v3_len(v3_sub(x, ck_x(ck, KINT(ck_u(ck, so + n + 1 + k))))) > ck_f(ck, lo + k)) return true;
    return false;
}

// --- The local energy of vertex `self` placed at xs (the others where they are): the line search of the block step
KFN vec3 ck_xs(CK_ARG, int j, int self, vec3 xs) { return j == self ? xs : ck_x(ck, j); }
KFN float ck_tri_energy(CK_ARG, int t, int self, vec3 xs) {
    int o = KINT(ck_f(ck, CKP_TRI)) + t * CKT_SIZE;
    vec3 x0 = ck_xs(ck, ck_fi(ck, o), self, xs), x1 = ck_xs(ck, ck_fi(ck, o + 1), self, xs), x2 = ck_xs(ck, ck_fi(ck, o + 2), self, xs);
    float d00 = ck_f(ck, o + 4), d01 = ck_f(ck, o + 5), d10 = ck_f(ck, o + 6), d11 = ck_f(ck, o + 7);
    vec3 e1 = v3_sub(x1, x0), e2 = v3_sub(x2, x0);
    vec3 fu = v3_add(v3_scale(e1, d00), v3_scale(e2, d10));
    vec3 fv = v3_add(v3_scale(e1, d01), v3_scale(e2, d11));
    float euu = 0.5f * (v3_dot(fu, fu) - 1.0f), evv = 0.5f * (v3_dot(fv, fv) - 1.0f), euv = 0.5f * v3_dot(fu, fv);
    float yu = euu >= 0.0f ? ck_f(ck, o + 8) : ck_f(ck, o + 9);
    float yv = evv >= 0.0f ? ck_f(ck, o + 10) : ck_f(ck, o + 11);
    return ck_f(ck, o + 3) * (0.5f * yu * euu * euu + 0.5f * yv * evv * evv + 2.0f * ck_f(ck, o + 12) * euv * euv);
}
KFN float ck_hinge_energy(CK_ARG, int hi, int self, vec3 xs) {
    int o = KINT(ck_f(ck, CKP_HINGE)) + hi * CKH_SIZE;
    CkHinge g = ck_hinge_angle(ck_xs(ck, ck_fi(ck, o), self, xs), ck_xs(ck, ck_fi(ck, o + 1), self, xs),
                               ck_xs(ck, ck_fi(ck, o + 2), self, xs), ck_xs(ck, ck_fi(ck, o + 3), self, xs));
    if (!g.ok) return 0.0f;
    float d = g.theta - ck_f(ck, o + 4);
    if (d > K_PI) d -= K_2PI;
    if (d < -K_PI) d += K_2PI;
    return 0.5f * ck_f(ck, o + 5) * d * d;
}
KFN float ck_spring_energy(CK_ARG, int s, int self, vec3 xs) {
    int o = KINT(ck_f(ck, CKP_SPRING)) + s * CKS_SIZE;
    if (ck_fi(ck, o + 6) >= 0) {
        CkLineBend b = ck_line_bend_parts(ck_xs(ck, ck_fi(ck, o), self, xs), ck_xs(ck, ck_fi(ck, o + 6), self, xs),
                                          ck_xs(ck, ck_fi(ck, o + 1), self, xs), ck_f(ck, o + 7), ck_f(ck, o + 8));
        return 0.5f * ck_f(ck, o + 3) * (b.dp * b.dp + b.dt * b.dt);
    }
    vec3 d = v3_sub(ck_xs(ck, ck_fi(ck, o), self, xs), ck_xs(ck, ck_fi(ck, o + 1), self, xs));
    float rest = ck_f(ck, o + 2), k = ck_f(ck, o + 3);
    if (rest <= 0.0f) return 0.5f * k * v3_dot(d, d);
    float l = v3_len(d) - rest;
    return 0.5f * k * l * l;
}
KFN float ck_contact_energy(CK_ARG, int o, vec3 x) {
    int l = KINT(ck_f(ck, CKP_COLL)) + ck_fi(ck, o) * CKL_SIZE;
    float side = ck_f(ck, o + 1), rad = ck_f(ck, o + 2), k = ck_f(ck, o + 4);
    float t1 = ck_f(ck, CKP_T1);
    vec3 a = ck_coll_corner(ck, l, 0, t1), b = ck_coll_corner(ck, l, 1, t1), cc = ck_coll_corner(ck, l, 2, t1);
    vec3 n = v3_scale(v3_norm(v3_cross(v3_sub(b, a), v3_sub(cc, a))), side);
    vec3 bc = ck_closest_tri(x, a, b, cc);
    vec3 e = v3_sub(x, v3_add(v3_add(v3_scale(a, bc.x), v3_scale(b, bc.y)), v3_scale(cc, bc.z)));
    float d = v3_dot(e, n);
    bool inside = bc.x > 1e-6f && bc.y > 1e-6f && bc.z > 1e-6f;
    if (!inside && d > 0.0f) d = v3_len(e);
    else if (!inside && ck_beyond_edge(e, d, a, b, cc)) d = CK_FAR;
    return d < rad ? 0.5f * k * (rad - d) * (rad - d) : 0.0f;
}
KFN float ck_self_slot_energy(CK_ARG, int i, int o, vec3 xs) {
    CkSelfGeo g = ck_self_geo(ck, o, i, xs);
    float rad = ck_f(ck, CKP_SRAD), k = ck_f(ck, o + 1);
    return g.d < rad ? 0.5f * k * (rad - g.d) * (rad - g.d) : 0.0f;
}
KFN float ck_vertex_energy(CK_ARG, int i, vec3 xs) {
    vec4 xt4 = ck_xt(ck, i);
    float m = xt4.w, h = ck_f(ck, CKP_H);
    vec4 y4 = ck_y(ck, i);
    vec3 dy = v3_sub(xs, v3(y4.x, y4.y, y4.z)), dt = v3_sub(xs, v3(xt4.x, xt4.y, xt4.z));
    float e = 0.5f * m / (h * h) * v3_dot(dy, dy) + 0.5f * y4.w / h * v3_dot(dt, dt);
    int vt = KINT(ck_f(ck, CKP_VT)), vh = KINT(ck_f(ck, CKP_VH)), vs = KINT(ck_f(ck, CKP_VS));
    int n = KINT(ck_f(ck, CKP_N));
    int k0 = KINT(ck_u(ck, vt + i)), k1 = KINT(ck_u(ck, vt + i + 1));
    for (int k = k0; k < k1; k++) e += ck_tri_energy(ck, KINT(ck_u(ck, vt + n + 1 + k) >> 2), i, xs);
    k0 = KINT(ck_u(ck, vh + i));
    k1 = KINT(ck_u(ck, vh + i + 1));
    for (int k = k0; k < k1; k++) e += ck_hinge_energy(ck, KINT(ck_u(ck, vh + n + 1 + k) >> 2), i, xs);
    k0 = KINT(ck_u(ck, vs + i));
    k1 = KINT(ck_u(ck, vs + i + 1));
    for (int k = k0; k < k1; k++) e += ck_spring_energy(ck, KINT(ck_u(ck, vs + n + 1 + k) >> 2), i, xs);
    vec4 tg = ck_tgt(ck, i);
    if (tg.w > 0.0f) {
        vec3 d = v3_sub(xs, v3(tg.x, tg.y, tg.z));
        e += 0.5f * tg.w * v3_dot(d, d);
    }
    if (ck_f(ck, CKP_PON) > 0.5f) e -= ck_f(ck, CKP_PRESS) * ck_volume_local(ck, i, xs);
    vec4 sg = ck_smg(ck, i);
    if (sg.w > 0.0f) {
        vec3 d = v3_sub(xs, v3(sg.x, sg.y, sg.z));
        e += 0.5f * sg.w * v3_dot(d, d);
    }
    int to = KINT(ck_f(ck, CKP_TETHER));
    if (to > 0) {
        int an = ck_fi(ck, to + i * 2);
        if (an >= 0) {
            float dl = v3_len(v3_sub(xs, ck_x(ck, an))) - ck_f(ck, to + i * 2 + 1);
            if (dl > 0.0f) e += 0.5f * ck_f(ck, CKP_TETHER_K) * m * dl * dl;
        }
    }
    int co = KINT(ck_f(ck, CKP_CONTACT)) + i * CKC_SLOTS * CKC_SIZE;
    for (int k = 0; k < CKC_SLOTS; k++) {
        if (ck_fi(ck, co + k * CKC_SIZE) < 0) break;
        e += ck_contact_energy(ck, co + k * CKC_SIZE, xs);
    }
    int sso = (ck_fi(ck, CKP_FLAGS) & CKF_NO_SELF) != 0 ? 0 : KINT(ck_f(ck, CKP_SSLOT));
    if (sso > 0) {
        int so = sso + i * CKV_SLOTS * CKV_SIZE;
        for (int k = 0; k < CKV_SLOTS; k++) {
            if (ck_fi(ck, so + k * CKV_SIZE) < 0) break;
            e += ck_self_slot_energy(ck, i, so + k * CKV_SIZE, xs);
        }
    }
    return e;
}

// --- The block of vertex i: its new position ---
KFN vec3 ck_solve_vertex(CK_ARG, int i) {
    vec4 xt4 = ck_xt(ck, i);
    vec3 xt = v3(xt4.x, xt4.y, xt4.z);
    vec3 x = ck_x(ck, i);
    float m = xt4.w;
    if (m <= 0.0f) return x;
    float h = ck_f(ck, CKP_H);
    float mh = m / (h * h);
    vec4 y4 = ck_y(ck, i);
    vec3 f = v3_scale(v3_sub(v3(y4.x, y4.y, y4.z), x), mh);
    CkSym H = ck_sym_diag(mh);
    // air drag (implicit): -c (x - xt) / h
    if (y4.w > 0.0f) {
        f = v3_sub(f, v3_scale(v3_sub(x, xt), y4.w / h));
        H = ck_sym_add_diag(H, y4.w / h);
    }
    int vt = KINT(ck_f(ck, CKP_VT)), vh = KINT(ck_f(ck, CKP_VH)), vs = KINT(ck_f(ck, CKP_VS));
    int n = KINT(ck_f(ck, CKP_N));
    int k0 = KINT(ck_u(ck, vt + i)), k1 = KINT(ck_u(ck, vt + i + 1));
    for (int k = k0; k < k1; k++) {
        kuint it = ck_u(ck, vt + n + 1 + k);
        CkFH e = ck_tri(ck, KINT(it >> 2), KINT(it & 3u));
        f = v3_add(f, e.f);
        H = ck_sym_add(H, e.H);
    }
    k0 = KINT(ck_u(ck, vh + i));
    k1 = (ck_fi(ck, CKP_FLAGS) & CKF_NO_BEND) != 0 ? k0 : KINT(ck_u(ck, vh + i + 1));
    for (int k = k0; k < k1; k++) {
        kuint it = ck_u(ck, vh + n + 1 + k);
        CkFH e = ck_hinge(ck, KINT(it >> 2), KINT(it & 3u));
        f = v3_add(f, e.f);
        H = ck_sym_add(H, e.H);
    }
    k0 = KINT(ck_u(ck, vs + i));
    k1 = KINT(ck_u(ck, vs + i + 1));
    for (int k = k0; k < k1; k++) {
        kuint it = ck_u(ck, vs + n + 1 + k);
        CkFH e = ck_spring(ck, KINT(it >> 2), KINT(it & 3u));
        f = v3_add(f, e.f);
        H = ck_sym_add(H, e.H);
    }
    vec4 tg = ck_tgt(ck, i);
    if (tg.w > 0.0f) {
        f = v3_add(f, v3_scale(v3_sub(v3(tg.x, tg.y, tg.z), x), tg.w));
        H = ck_sym_add_diag(H, tg.w);
    }
    // the long range attachment (Kim et al. 2012): no farther from its pinned anchor than the rest geodesic distance
    int to = KINT(ck_f(ck, CKP_TETHER));
    if (to > 0) {
        int an = ck_fi(ck, to + i * 2);
        if (an >= 0) {
            vec3 d = v3_sub(x, ck_x(ck, an));
            float dl = v3_len(d), L = ck_f(ck, to + i * 2 + 1);
            if (dl > L && dl > 1e-9f) {
                vec3 nn = v3_scale(d, 1.0f / dl);
                float kt = ck_f(ck, CKP_TETHER_K) * m;
                f = v3_sub(f, v3_scale(nn, kt * (dl - L)));
                H = ck_sym_outer(H, nn, kt);
            }
        }
    }
    if (ck_f(ck, CKP_PON) > 0.5f) f = v3_add(f, v3_scale(ck_volume_grad(ck, i), ck_f(ck, CKP_PRESS))); // pressure
    vec4 sg = ck_smg(ck, i);
    if (sg.w > 0.0f) {
        f = v3_add(f, v3_scale(v3_sub(v3(sg.x, sg.y, sg.z), x), sg.w));
        H = ck_sym_add_diag(H, sg.w);
    }
    int co = KINT(ck_f(ck, CKP_CONTACT)) + i * CKC_SLOTS * CKC_SIZE;
    for (int k = 0; k < CKC_SLOTS; k++) {
        if (ck_fi(ck, co + k * CKC_SIZE) < 0) break;
        CkFH e = ck_contact(ck, co + k * CKC_SIZE, x, xt);
        f = v3_add(f, e.f);
        H = ck_sym_add(H, e.H);
    }
    int sso = (ck_fi(ck, CKP_FLAGS) & CKF_NO_SELF) != 0 ? 0 : KINT(ck_f(ck, CKP_SSLOT));
    if (sso > 0) {
        int sv = sso + i * CKV_SLOTS * CKV_SIZE;
        for (int k = 0; k < CKV_SLOTS; k++) {
            if (ck_fi(ck, sv + k * CKV_SIZE) < 0) break;
            CkFH e = ck_self_slot(ck, i, sv + k * CKV_SIZE, x, xt);
            f = v3_add(f, e.f);
            H = ck_sym_add(H, e.H);
        }
    }
    vec3 dx = ck_sym_solve(H, f);
    // the trust region: a vertex far from its elements' rest (a hinge folded 90 degrees, a deep contact) moves at most a
    // fraction of its edges per iteration (the Gauss-Newton blocks would overshoot and invert triangles)
    int so = KINT(ck_f(ck, CKP_STEP));
    if (so > 0) {
        float lim = ck_f(ck, so + i), dl = v3_len(dx);
        if (dl > lim) dx = v3_scale(dx, lim / dl);
    }
    // a large step is checked on the vertex's local energy (backtracking: Gauss-Newton blocks of stiff bending or contacts
    // can overshoot; every accepted step lowers the energy, so the iterations cannot blow up)
    if (so > 0 && (ck_fi(ck, CKP_FLAGS) & CKF_LINE_SEARCH) != 0 && v3_len(dx) > 0.5f * ck_f(ck, so + i)) {
        float e0 = ck_vertex_energy(ck, i, x);
        bool ok = false;
        for (int ls = 0; ls < 5 && !ok; ls++) {
            if (ck_vertex_energy(ck, i, v3_add(x, dx)) <= e0) ok = true;
            else dx = v3_scale(dx, 0.5f);
        }
        if (!ok) dx = v3(0.0f, 0.0f, 0.0f);
    }
    vec3 nx = v3_add(x, dx);
    // the conservative bound of self collision: the displacement over the substep stays under it
    int bo = KINT(ck_f(ck, CKP_BOUND));
    float bound = bo > 0 ? ck_f(ck, bo + i) : 0.0f;
    if (bound > 0.0f) {
        vec3 dd = v3_sub(nx, xt);
        float dl = v3_len(dd);
        if (dl > bound) nx = v3_add(xt, v3_scale(dd, bound / dl));
    }
    if (!(nx.x == nx.x && nx.y == nx.y && nx.z == nx.z)) return x;
    return nx;
}

#endif

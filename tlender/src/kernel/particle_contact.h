// Collisions between particles, shared by the CPU (particles_collide.c) and the GPU (shaders/particles_contact.comp):
// position-based contacts (Müller et al. 2007, "Position Based Dynamics"; Macklin et al. 2014, "Unified Particle
// Physics for Real-Time Applications" — NVIDIA FleX: Jacobi iterations with constraint averaging and over-relaxation)
// over a hashed uniform grid sorted by cell (Green 2010, "Particle Simulation using CUDA"; the counting sort of
// Hoetzlein 2014, "Fast Fixed-Radius Nearest Neighbors"), then a velocity pass for the restitution, the friction, the
// damping and the stickiness (the velocity solve of Müller et al. 2020, "Detailed Rigid Body Simulation with Extended
// Position Based Dynamics").
//
// After a substep moved the particles (pk_step), the alive ones are put in a grid of cells twice the largest collision
// radius, hashed into PKS_COL_HASH buckets; each bucket keeps its particles in index order, so every side visits the
// neighbors in the same order and the sums come out the same (CPU and GPU within float rounding, any thread count
// bit for bit). Then PKS_COL_ITER times: every particle reads the positions of the last iteration (a snapshot) and moves
// by the average of its contacts' corrections times 1.5 (FleX's over-relaxation), shared by the inverse masses. Its
// velocity takes the move (v += dx / dt); the velocity pass sets the approaching normal velocity of each contact to
// -restitution times what it was before the contacts (zero when slow: resting contacts don't bounce), takes the
// tangential velocity down by Coulomb friction on that impulse, damps the relative velocity and removes up to
// `stickiness` m/s of a separating one.
//
// A particle is a sphere (its size times a factor, or a custom radius) or the shape of an object (PKCF_SHAPE): a set of
// spheres made from its mesh (shape_spheres.c) at the particle's size and rotation; two shapes touch where their
// deepest pair of spheres overlaps, and with rotations (PKCF_ROT) the contact turns them too (an inertia of a solid
// sphere of the shape's bounding radius).
//
// Each side provides, before including this file (k: a slot of the sorted grid, its items in bucket order; the GPU
// keeps copies of the data in that order, so a bucket's neighbors are read from contiguous memory):
//   vec3 pkc_x(PK_ARG, int k);       the snapshot position
//   float pkc_size(PK_ARG, int k);   the particle size (velocity buffer's w)
//   PQuat pkc_q(PK_ARG, int k);      the snapshot rotation (identity without rotations)
//   vec3 pkc_vpre(PK_ARG, int k);    the velocity before the contacts (velocity pass)
//   vec3 pkc_v(PK_ARG, int k);       the velocity snapshot (velocity pass)
//   int pkc_start(PK_ARG, int h);    bucket h's first slot (h in 0..PKS_COL_HASH)
//   int pkc_item(PK_ARG, int k);     the particle in slot k
//   int pkc_cell(PK_ARG, int k, int axis); the cell it was put in
#ifndef PARTICLE_CONTACT_H
#define PARTICLE_CONTACT_H

// The object shapes: PKC_SHAPES_ON(pk) tells (the GPU makes it a specialization constant: a pipeline without the
// shapes' loops runs the spheres faster), PKC_SHAPE_CODE 0 leaves their code out.
#ifndef PKC_SHAPES_ON
#define PKC_SHAPES_ON(pk) ((pks_int(pk, PKS_COL_FLAGS) & PKCF_SHAPE) != 0)
#endif
#ifndef PKC_SHAPE_CODE
#define PKC_SHAPE_CODE 1
#endif
#define PKC_SOR 1.5f       // over-relaxation of the averaged corrections (FleX)
#define PKC_SLOP 0.0005f   // penetration left alone (fraction of the radii): no jitter at rest

// The bucket of a cell: blocks of 4x4x4 cells are hashed (even use of the table) and the 64 cells of a block take 64
// buckets in Morton order. The grid sorted by bucket is then coherent in space: a GPU warp (32 particles) works on one
// neighborhood and shares its buckets and particles in the cache (with a hash per cell, 2.1x slower at 1 M).
// The table has at least 1024 buckets (particles_collide_build).
KFN kuint pkc_hash(int x, int y, int z, kuint mask) {
    kuint b = hash_combine(hash_combine(KUINT(x >> 2), KUINT(y >> 2)), KUINT(z >> 2));
    kuint m = KUINT((x & 1) | ((y & 1) << 1) | ((z & 1) << 2) | ((x & 2) << 2) | ((y & 2) << 3) | ((z & 2) << 4));
    return ((b << 6) | m) & mask;
}
KFN int pkc_cell_of(float x, float cell) { return KINT(floorf(x / cell)); }

// The collision radius of a sphere particle of size s
KFN float pkc_radius(PK_ARG, float s) {
    float r = pks(pk, PKS_COL_RADIUS);
    return r > 0.0f ? r : s * pks(pk, PKS_COL_RFAC);
}
// The bounding radius of particle j (its shape's at its size, or its sphere)
KFN float pkc_bound(PK_ARG, int shape, float s) {
    if ((pks_int(pk, PKS_COL_FLAGS) & PKCF_SHAPE) == 0) return pkc_radius(pk, s);
    int e = pks_int(pk, PKS_COL_SHAPE_OFF) + shape * PKCS_SIZE;
    return pks(pk, e + 2) * s;
}
KFN float pkc_inv_mass(PK_ARG, float s) {
    float m = (pks_int(pk, PKS_FLAGS) & PKF_SIZE_MASS) != 0 ? pks(pk, PKS_MASS) * s : pks(pk, PKS_MASS);
    return 1.0f / fmaxf(m, 1e-6f);
}

KSTRUCT(PKPair)
struct PKPair {
    bool hit;
    vec3 n;      // from j to i
    float d;     // penetration (> 0 overlapping)
    vec3 ai;     // the contact point relative to i's center (rotations)
    vec3 aj;
};

// The deepest contact of particles i and j (positions xi, xj; rotations; sizes; shapes); margin widens the test (the
// velocity pass also takes touching pairs).
KFN PKPair pkc_pair(PK_ARG, vec3 xi, PQuat qi, float si, int ki, vec3 xj, PQuat qj, float sj, int kj, float margin) {
    PKPair r;
    r.hit = false;
    r.n = v3(0.0f, 0.0f, 1.0f);
    r.d = -1e30f;
    r.ai = v3_zero();
    r.aj = v3_zero();
    vec3 dx = v3_sub(xi, xj);
    float dist = v3_len(dx);
    if (!PKC_SHAPES_ON(pk)) {
        float rr = pkc_radius(pk, si) + pkc_radius(pk, sj);
        if (dist >= rr + margin) return r;
        r.hit = true;
        // coincident centers: apart along the index order (deterministic)
        r.n = dist > 1e-9f ? v3_scale(dx, 1.0f / dist) : v3(0.0f, 0.0f, 1.0f);
        r.d = rr - dist;
        r.ai = v3_scale(r.n, -pkc_radius(pk, si));
        r.aj = v3_scale(r.n, pkc_radius(pk, sj));
        return r;
    }
#if PKC_SHAPE_CODE
    if (dist >= pkc_bound(pk, ki, si) + pkc_bound(pk, kj, sj) + margin) return r;
    int ei = pks_int(pk, PKS_COL_SHAPE_OFF) + ki * PKCS_SIZE, ej = pks_int(pk, PKS_COL_SHAPE_OFF) + kj * PKCS_SIZE;
    int fi = pks_int(pk, ei), ni = pks_int(pk, ei + 1), fj = pks_int(pk, ej), nj = pks_int(pk, ej + 1);
    for (int a = 0; a < 64; a++) {
        if (a >= ni) break;
        int sa = fi + a * 4;
        vec3 ca = pq_rotate(qi, v3_scale(pks3(pk, sa), si));
        float ra = pks(pk, sa + 3) * si;
        vec3 pa = v3_add(xi, ca);
        for (int b = 0; b < 64; b++) {
            if (b >= nj) break;
            int sb = fj + b * 4;
            vec3 cb = pq_rotate(qj, v3_scale(pks3(pk, sb), sj));
            float rb = pks(pk, sb + 3) * sj;
            vec3 dd = v3_sub(pa, v3_add(xj, cb));
            float l = v3_len(dd);
            float pen = ra + rb - l;
            if (pen + margin <= 0.0f || pen <= r.d) continue;
            r.hit = true;
            r.d = pen;
            r.n = l > 1e-9f ? v3_scale(dd, 1.0f / l) : v3_norm(dx);
            if (v3_dot(r.n, r.n) < 0.5f) r.n = v3(0.0f, 0.0f, 1.0f);
            r.ai = v3_sub(ca, v3_scale(r.n, ra));  // the deepest points, relative to the centers
            r.aj = v3_add(cb, v3_scale(r.n, rb));
        }
    }
    return r;
#else
    return r;
#endif
}

KSTRUCT(PKDelta)
struct PKDelta {
    vec3 dx;    // position correction
    vec3 dth;   // rotation correction (axis * angle), PKCF_ROT
    float n;    // contacts
};

// The rotation of the particle in slot k at the snapshot
KFN PQuat pkc_qi(PK_ARG, int k) { return (pks_int(pk, PKS_COL_FLAGS) & PKCF_ROT) != 0 ? pkc_q(pk, k) : pq(1.0f, v3_zero()); }

// One Jacobi iteration of the particle in slot ks (its place in the sorted grid): the averaged corrections from every
// contact with its neighbors.
KFN PKDelta pkc_solve_position(PK_ARG, int ks) {
    int i = pkc_item(pk, ks);
    PKDelta res;
    res.dx = v3_zero();
    res.dth = v3_zero();
    res.n = 0.0f;
    vec3 xi = pkc_x(pk, ks);
    float si = pkc_size(pk, ks);
    int ki = pkc_shape(pk, i);
    PQuat qi = pkc_qi(pk, ks);
    float wi = pkc_inv_mass(pk, si);
    bool rot = (pks_int(pk, PKS_COL_FLAGS) & PKCF_ROT) != 0;
    float bi = pkc_bound(pk, ki, si);
    // inverse inertia of a solid sphere of the bounding radius (isotropic)
    float iwi = rot ? wi / fmaxf(0.4f * bi * bi, 1e-12f) : 0.0f;
    kuint mask = KUINT(pks_int(pk, PKS_COL_HASH) - 1);
    int cx = pkc_cell(pk, ks, 0), cy = pkc_cell(pk, ks, 1), cz = pkc_cell(pk, ks, 2);
    for (int dz = -1; dz <= 1; dz++)
        for (int dy = -1; dy <= 1; dy++)
            for (int dxc = -1; dxc <= 1; dxc++) {
                int nx = cx + dxc, ny = cy + dy, nz = cz + dz;
                int h = KINT(pkc_hash(nx, ny, nz, mask));
                int k1 = pkc_start(pk, h + 1);
                for (int k = pkc_start(pk, h); k < k1; k++) {
                    int j = pkc_item(pk, k);
                    if (k == ks || pkc_cell(pk, k, 0) != nx || pkc_cell(pk, k, 1) != ny || pkc_cell(pk, k, 2) != nz) continue;
                    float sj = pkc_size(pk, k);
                    int kj = pkc_shape(pk, j);
                    PQuat qj = pkc_qi(pk, k);
                    PKPair c = pkc_pair(pk, xi, qi, si, ki, pkc_x(pk, k), qj, sj, kj, 0.0f);
                    float slop = PKC_SLOP * (bi + pkc_bound(pk, kj, sj));
                    if (!c.hit || c.d <= slop) continue;
                    float wj = pkc_inv_mass(pk, sj);
                    float bj = pkc_bound(pk, kj, sj);
                    float iwj = rot ? wj / fmaxf(0.4f * bj * bj, 1e-12f) : 0.0f;
                    vec3 ri = v3_cross(c.ai, c.n), rj = v3_cross(c.aj, c.n);
                    float wsum = wi + wj + iwi * v3_dot(ri, ri) + iwj * v3_dot(rj, rj);
                    if (wsum <= 0.0f) continue;
                    float lambda = (c.d - slop) / wsum;
                    res.dx = v3_madd(res.dx, c.n, lambda * wi);
                    if (rot) res.dth = v3_madd(res.dth, ri, lambda * iwi);
                    res.n += 1.0f;
                }
            }
    if (res.n > 0.0f) {
        float f = PKC_SOR / res.n;
        res.dx = v3_scale(res.dx, f);
        res.dth = v3_scale(res.dth, f);
    }
    return res;
}

// The velocity pass of the particle in slot ks (after the iterations): restitution, friction, damping, stickiness against every
// touching neighbor, averaged. dt: the substep's seconds. Returns the velocity change.
KFN vec3 pkc_solve_velocity(PK_ARG, int ks, float dt) {
    int i = pkc_item(pk, ks);
    vec3 dv = v3_zero();
    float n = 0.0f;
    vec3 xi = pkc_x(pk, ks);
    float si = pkc_size(pk, ks);
    int ki = pkc_shape(pk, i);
    PQuat qi = pkc_qi(pk, ks);
    float wi = pkc_inv_mass(pk, si);
    vec3 vi = pkc_v(pk, ks), vpi = pkc_vpre(pk, ks);
    float e = pks(pk, PKS_COL_REST), mu = pks(pk, PKS_COL_FRICT), damp = pks(pk, PKS_COL_DAMP), stick = pks(pk, PKS_COL_STICK);
    // slower than what gravity gives in two steps: a resting contact (no bounce: Müller et al. 2020)
    float rest_speed = 2.0f * v3_len(pks3(pk, PKS_GRAVITY)) * dt;
    float bi = pkc_bound(pk, ki, si);
    kuint mask = KUINT(pks_int(pk, PKS_COL_HASH) - 1);
    int cx = pkc_cell(pk, ks, 0), cy = pkc_cell(pk, ks, 1), cz = pkc_cell(pk, ks, 2);
    for (int dz = -1; dz <= 1; dz++)
        for (int dy = -1; dy <= 1; dy++)
            for (int dxc = -1; dxc <= 1; dxc++) {
                int nx = cx + dxc, ny = cy + dy, nz = cz + dz;
                int h = KINT(pkc_hash(nx, ny, nz, mask));
                int k1 = pkc_start(pk, h + 1);
                for (int k = pkc_start(pk, h); k < k1; k++) {
                    int j = pkc_item(pk, k);
                    if (k == ks || pkc_cell(pk, k, 0) != nx || pkc_cell(pk, k, 1) != ny || pkc_cell(pk, k, 2) != nz) continue;
                    float sj = pkc_size(pk, k);
                    int kj = pkc_shape(pk, j);
                    float bj = pkc_bound(pk, kj, sj);
                    PKPair c = pkc_pair(pk, xi, qi, si, ki, pkc_x(pk, k), pkc_qi(pk, k), sj, kj, 0.02f * (bi + bj));
                    if (!c.hit) continue;
                    float wj = pkc_inv_mass(pk, sj);
                    float share = wi / fmaxf(wi + wj, 1e-12f);
                    vec3 vrel = v3_sub(vi, pkc_v(pk, k));
                    float vn = v3_dot(vrel, c.n);
                    float vn_pre = v3_dot(v3_sub(vpi, pkc_vpre(pk, k)), c.n);
                    // the normal velocity: what the restitution leaves of the approach (only for approaching pairs)
                    float target = vn;
                    if (vn_pre < 0.0f) target = fabsf(vn_pre) > rest_speed ? -e * vn_pre : 0.0f;
                    else if (vn < 0.0f) target = 0.0f;
                    if (stick > 0.0f && target > 0.0f) target = fmaxf(target - stick, 0.0f); // clinging
                    float dvn = target - vn;
                    vec3 vt = v3_sub(vrel, v3_scale(c.n, vn));
                    float vtl = v3_len(vt);
                    vec3 d = v3_scale(c.n, dvn);
                    if (vtl > 1e-9f && mu > 0.0f) d = v3_madd(d, vt, -fminf(1.0f, mu * fabsf(dvn) / vtl)); // Coulomb
                    if (damp > 0.0f) d = v3_madd(d, v3_add(vt, v3_scale(c.n, target)), -damp);
                    dv = v3_madd(dv, d, share);
                    n += 1.0f;
                }
            }
    return n > 0.0f ? v3_scale(dv, 1.0f / n) : dv;
}

#endif

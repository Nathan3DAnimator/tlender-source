// Granular media by MLS-MPM (Hu et al. 2018, "A Moving Least Squares Material Point Method"), shared by the CPU
// solver (granular_mpm.c) and the compute shader (shaders/granular.comp) in the kernel's C / GLSL dialect
// (kernel_compat.h). Materials:
//   - sand, earth, gravel: Drucker-Prager elastoplasticity in Hencky strain (Klar et al. 2016), cohesion as a shift of
//     the log strain (wet sand, earth);
//   - snow: fixed corotated elasticity with clamped singular values and hardening (Stomakhin et al. 2013);
//   - mud: Bingham viscoplasticity of the deviatoric Hencky strain (the n = 1 case of Yue et al. 2015's
//     Herschel-Bulkley return mapping) with no tension beyond the cohesion.
// The grid is sparse (blocks of 4x4x4 nodes in a hash table) and the transfer to it (P2G) adds fixed-point integers:
// the sums don't depend on the order the particles arrive in, so a frame is the same whether stepped once, again from
// the cache or on another thread count (and the GPU's atomics are deterministic too).
//
// Units: meters, seconds. Every particle has the mass factor mf (1, or the density of compacted snow it was spawned
// from); the grid holds mass and momentum divided by the reference particle mass (no density in the sums).
// The drivers provide (before including this file):
//   GK_ARG / gk     the handle to the frame's world buffer (floats: GKW_* below)
//   gkw(gk, i)      a float of it
#ifndef GRANULAR_KERNEL_H
#define GRANULAR_KERNEL_H

#include "kernel_compat.h"

// --- Constants ------------------------------------------------------------------------------------------------------
#define GK_FIX_M 1048576.0f // fixed-point scale of the grid's mass (2^20)
#define GK_FIX_P 65536.0f   // and of its momentum (2^16: |m v| up to 30 particles at 150 m/s fits an int)
#ifndef GK_SVD_SWEEPS
#define GK_SVD_SWEEPS 4     // Jacobi sweeps of the SVD (4: below 1e-6 for the deformations of a substep)
#endif
#define GK_BLOCK 4          // nodes per side of a grid block
#define GK_BLOCK_NODES 64
#define GK_KEY_EMPTY 0xFFFFFFFFu
#define GK_PARTICLE_VEC4 9  // a particle's record (GKP_*): 9 vec4

// Materials (GranularModel in granular.h)
#define GK_MODEL_SAND 0 // Drucker-Prager (sand, earth, gravel)
#define GK_MODEL_SNOW 1
#define GK_MODEL_MUD 2

// The world buffer of a frame (the same floats on the CPU and the GPU). Offsets in floats.
#define GKW_DX 0
#define GKW_INV_DX 1
#define GKW_ORIGIN 2       // 2..4: world position of grid node (0, 0, 0)
#define GKW_GRAVITY 5      // 5..7 (m/s^2, with the scene's use_gravity)
#define GKW_MODEL 8
#define GKW_MU 9           // Lame parameters (Pa)
#define GKW_LAMBDA 10
#define GKW_ALPHA 11       // Drucker-Prager: sqrt(2/3) 2 sin(phi) / (3 - sin(phi))
#define GKW_COHESION 12    // log-strain shift (sand) / tension allowed (mud)
#define GKW_THETA_C 13     // snow: critical compression / stretch, hardening
#define GKW_THETA_S 14
#define GKW_XI 15
#define GKW_YIELD 16       // mud: yield stress (Pa), viscosity (Pa s)
#define GKW_VISCOSITY 17
#define GKW_INV_RHO 18     // 1 / rest density (V / m of every particle)
#define GKW_VCAP 19        // speed limit (keeps the CFL)
#define GKW_BED_NX 20      // the bed: a height per terrain column (ints as floats)
#define GKW_BED_NY 21
#define GKW_BED_X0 22      // world xy of column (0, 0)'s corner
#define GKW_BED_Y0 23
#define GKW_BED_OFF 24     // offset of the heights in this buffer
#define GKW_BED_FRICTION 25 // Coulomb coefficient of the bed (tan of the friction angle)
#define GKW_KILL_Z 26      // particles below this z are removed (fell off the terrain)
#define GKW_COLLIDERS 27   // count
#define GKW_COLLIDER_OFF 28 // offset of the first collider record (GKC_*)
#define GKW_FIELD_N 29     // field acceleration grid: nx, ny, nz (0: none), origin, cell
#define GKW_FIELD_ORIGIN 32
#define GKW_FIELD_CELL 35
#define GKW_FIELD_OFF 36
#define GKW_FRAME_DT 37    // seconds of the frame (collider velocities)
#define GKW_DAMPING 38     // velocity kept per second (1: none)
#define GKW_ADHESION 39    // m/s^2: within a cell of a collider the material clings to it (mud, wet earth; 0: none)
#define GKW_SPLASH 40      // m/s thrown per m/s of an impact into the material, sideways and up (0: none; S4)
#define GKW_SPLASH_MIN 41  // impact speed below which nothing splashes (m/s)
#define GKW_HEADER 42

// A collider record (offset from GKW_COLLIDER_OFF, chained by GKC_NEXT): a signed distance grid in its own space.
#define GKC_NEXT 0         // offset of the next record
#define GKC_N 1            // nx, ny, nz
#define GKC_ORIGIN 4       // local position of sample (0, 0, 0)
#define GKC_CELL 7
#define GKC_W0 8           // local -> world at the frame's start (3x4 rows), 8..19
#define GKC_W1 20          // ... at its end, 20..31
#define GKC_L0 32          // world -> local at the start, 32..43
#define GKC_L1 44          // ... at the end, 44..55
#define GKC_FRICTION 56
#define GKC_VEL_MODE 57    // 0: rigid (from the matrices), 1: a velocity per sample (world, after the distances)
#define GKC_THICKNESS 58   // distances below this count as contact (m)
#define GKC_DATA 59        // offset of the distances (nx ny nz floats, then 3 per sample with VEL_MODE 1)
#define GKC_BOX 60         // world box of the frame (lo xyz, hi xyz), grown by a cell: points outside skip the grid
#define GKC_FEEDBACK 66    // slot of the two-way coupling (the momentum it takes from the grains: GK_FB_*), -1: none
#define GKC_HEADER 67
// Two-way coupling: per feedback slot 6 sums (impulse xyz, its moment about the grid origin xyz) in grid mass units x
// m/s, fixed point by GK_FIX_FB, as 64-bit integers (lo, hi uint pairs on the GPU: sums independent of the order)
#define GK_FB_MAX 8
#define GK_FB_SUMS 6
#define GK_FIX_FB 4096.0f

// A particle's record: 9 vec4 (the drivers index floats p * 36 + GKP_*).
#define GKP_X 0      // x y z, mass factor
#define GKP_V 4      // vx vy vz, Jp: the plastic volume ratio (current volume = spacing^3 * mf * det(F) * Jp)
#define GKP_F 8      // F row major, 9 floats (8..16)
#define GKP_C 17     // C row major, 9 floats (17..25)
#define GKP_TAU 26   // Kirchhoff stress: xx yy zz xy xz yz (26..31)
#define GKP_SEED 32  // a random seed (bits), frames calm, spawn frame, flags
#define GKP_FLOATS 36

// --- 3x3 matrices (rows) --------------------------------------------------------------------------------------------
KSTRUCT(GMat3)
struct GMat3 {
    vec3 r0, r1, r2;
};
KFN GMat3 gm3(vec3 r0, vec3 r1, vec3 r2) {
    GMat3 m;
    m.r0 = r0;
    m.r1 = r1;
    m.r2 = r2;
    return m;
}
KFN GMat3 gm3_identity() { return gm3(v3(1.0f, 0.0f, 0.0f), v3(0.0f, 1.0f, 0.0f), v3(0.0f, 0.0f, 1.0f)); }
KFN GMat3 gm3_zero() { return gm3(v3_zero(), v3_zero(), v3_zero()); }
KFN GMat3 gm3_diag(vec3 d) { return gm3(v3(d.x, 0.0f, 0.0f), v3(0.0f, d.y, 0.0f), v3(0.0f, 0.0f, d.z)); }
KFN vec3 gm3_col(GMat3 m, int c) { return c == 0 ? v3(m.r0.x, m.r1.x, m.r2.x) : (c == 1 ? v3(m.r0.y, m.r1.y, m.r2.y) : v3(m.r0.z, m.r1.z, m.r2.z)); }
KFN GMat3 gm3_transpose(GMat3 m) { return gm3(gm3_col(m, 0), gm3_col(m, 1), gm3_col(m, 2)); }
KFN vec3 gm3_mulv(GMat3 m, vec3 v) { return v3(v3_dot(m.r0, v), v3_dot(m.r1, v), v3_dot(m.r2, v)); }
KFN GMat3 gm3_mul(GMat3 a, GMat3 b) {
    GMat3 bt = gm3_transpose(b);
    return gm3(v3(v3_dot(a.r0, bt.r0), v3_dot(a.r0, bt.r1), v3_dot(a.r0, bt.r2)),
               v3(v3_dot(a.r1, bt.r0), v3_dot(a.r1, bt.r1), v3_dot(a.r1, bt.r2)),
               v3(v3_dot(a.r2, bt.r0), v3_dot(a.r2, bt.r1), v3_dot(a.r2, bt.r2)));
}
KFN GMat3 gm3_add(GMat3 a, GMat3 b) { return gm3(v3_add(a.r0, b.r0), v3_add(a.r1, b.r1), v3_add(a.r2, b.r2)); }
KFN GMat3 gm3_scale(GMat3 a, float s) { return gm3(v3_scale(a.r0, s), v3_scale(a.r1, s), v3_scale(a.r2, s)); }
KFN GMat3 gm3_outer(vec3 a, vec3 b) { return gm3(v3_scale(b, a.x), v3_scale(b, a.y), v3_scale(b, a.z)); }
KFN float gm3_det(GMat3 m) { return v3_dot(m.r0, v3_cross(m.r1, m.r2)); }
// U diag(d) U^T (a symmetric matrix from its eigen-decomposition)
KFN GMat3 gm3_sym_from(GMat3 u, vec3 d) {
    GMat3 ud = gm3(v3_mul(u.r0, d), v3_mul(u.r1, d), v3_mul(u.r2, d));
    return gm3_mul(ud, gm3_transpose(u));
}

// --- Singular value decomposition (Jacobi on F^T F, then Givens QR for U: McAdams et al. 2011's scheme) ------------
// F = U diag(sig) V^T with U, V rotations; sig sorted from the largest, the last one negative when det F < 0. A fixed
// number of sweeps: the same instructions every time (deterministic, no data-dependent loop count).
KSTRUCT(GSvd)
struct GSvd {
    GMat3 u;
    vec3 sig;
    GMat3 v;
};

KFN GSvd gk_svd(GMat3 f) {
    float A[9];
    A[0] = f.r0.x; A[1] = f.r0.y; A[2] = f.r0.z;
    A[3] = f.r1.x; A[4] = f.r1.y; A[5] = f.r1.z;
    A[6] = f.r2.x; A[7] = f.r2.y; A[8] = f.r2.z;
    float S[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) S[i * 3 + j] = A[i] * A[j] + A[3 + i] * A[3 + j] + A[6 + i] * A[6 + j]; // F^T F
    float V[9];
    for (int i = 0; i < 9; i++) V[i] = (i == 0 || i == 4 || i == 8) ? 1.0f : 0.0f;
    for (int sweep = 0; sweep < GK_SVD_SWEEPS; sweep++) {
        for (int pair = 0; pair < 3; pair++) {
            int p = pair == 2 ? 1 : 0;
            int q = pair == 0 ? 1 : 2;
            float spq = S[p * 3 + q];
            if (fabsf(spq) < 1e-30f) continue;
            float theta = (S[q * 3 + q] - S[p * 3 + p]) / (2.0f * spq);
            float t = (theta >= 0.0f ? 1.0f : -1.0f) / (fabsf(theta) + sqrtf(theta * theta + 1.0f));
            float c = 1.0f / sqrtf(t * t + 1.0f);
            float s = t * c;
            // S' = J^T S J with J the rotation in the (p, q) plane
            for (int k = 0; k < 3; k++) {
                float skp = S[k * 3 + p], skq = S[k * 3 + q];
                S[k * 3 + p] = c * skp - s * skq;
                S[k * 3 + q] = s * skp + c * skq;
            }
            for (int k = 0; k < 3; k++) {
                float spk = S[p * 3 + k], sqk = S[q * 3 + k];
                S[p * 3 + k] = c * spk - s * sqk;
                S[q * 3 + k] = s * spk + c * sqk;
            }
            for (int k = 0; k < 3; k++) {
                float vkp = V[k * 3 + p], vkq = V[k * 3 + q];
                V[k * 3 + p] = c * vkp - s * vkq;
                V[k * 3 + q] = s * vkp + c * vkq;
            }
        }
    }
    // B = A V, columns sorted by length (largest first); swapping two columns negates one (V stays a rotation)
    float B[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) B[i * 3 + j] = A[i * 3] * V[j] + A[i * 3 + 1] * V[3 + j] + A[i * 3 + 2] * V[6 + j];
    for (int pass = 0; pass < 3; pass++) {
        int a = pass == 1 ? 1 : 0;
        int b = pass == 0 ? 1 : 2;
        if (pass == 2) {
            a = 0;
            b = 1;
        }
        float la = B[a] * B[a] + B[3 + a] * B[3 + a] + B[6 + a] * B[6 + a];
        float lb = B[b] * B[b] + B[3 + b] * B[3 + b] + B[6 + b] * B[6 + b];
        if (lb > la) {
            for (int k = 0; k < 3; k++) {
                float tb = B[k * 3 + a];
                B[k * 3 + a] = B[k * 3 + b];
                B[k * 3 + b] = -tb;
                float tv = V[k * 3 + a];
                V[k * 3 + a] = V[k * 3 + b];
                V[k * 3 + b] = -tv;
            }
        }
    }
    // QR of B by Givens rotations: B = Q R, U = Q, sig = diag(R)
    float Q[9];
    for (int i = 0; i < 9; i++) Q[i] = (i == 0 || i == 4 || i == 8) ? 1.0f : 0.0f;
    for (int g = 0; g < 3; g++) {
        int c = g == 2 ? 1 : 0; // zero B[r][c] against B[c][c]: (1, 0), (2, 0), (2, 1)
        int r = g == 0 ? 1 : 2;
        float x = B[c * 3 + c], y = B[r * 3 + c];
        float h = sqrtf(x * x + y * y);
        float cs = 1.0f, sn = 0.0f;
        if (h > 1e-30f) {
            cs = x / h;
            sn = y / h;
        }
        for (int k = 0; k < 3; k++) { // rows c and r of B rotated
            float bc = B[c * 3 + k], br = B[r * 3 + k];
            B[c * 3 + k] = cs * bc + sn * br;
            B[r * 3 + k] = -sn * bc + cs * br;
        }
        for (int k = 0; k < 3; k++) { // Q = Q G^T: columns c and r
            float qc = Q[k * 3 + c], qr = Q[k * 3 + r];
            Q[k * 3 + c] = cs * qc + sn * qr;
            Q[k * 3 + r] = -sn * qc + cs * qr;
        }
    }
    // R's diagonal may be negative in the first two: flip those columns of U (and rows of R) so only sig.z can be
    for (int k = 0; k < 2; k++) {
        if (B[k * 3 + k] < 0.0f) {
            B[k * 3 + k] = -B[k * 3 + k];
            for (int i = 0; i < 3; i++) Q[i * 3 + k] = -Q[i * 3 + k];
            // keep U a rotation: the sign goes to the last singular value
            B[8] = -B[8];
            for (int i = 0; i < 3; i++) Q[i * 3 + 2] = -Q[i * 3 + 2];
        }
    }
    GSvd r;
    r.u = gm3(v3(Q[0], Q[1], Q[2]), v3(Q[3], Q[4], Q[5]), v3(Q[6], Q[7], Q[8]));
    r.sig = v3(B[0], B[4], B[8]);
    r.v = gm3(v3(V[0], V[1], V[2]), v3(V[3], V[4], V[5]), v3(V[6], V[7], V[8]));
    return r;
}

// --- Materials ------------------------------------------------------------------------------------------------------
KSTRUCT(GKMat)
struct GKMat {
    int model;
    float mu, lambda, alpha, cohesion, theta_c, theta_s, xi, yield_stress, viscosity;
};

// The plastic projection of a trial deformation gradient and the stress it leaves (one SVD for both).
KSTRUCT(GKPlastic)
struct GKPlastic {
    GMat3 f;      // the elastic part after the projection
    float plastic; // Jp: the volume the plastic flow took or gave (snow: also its hardening)
    vec3 tau_d;   // Kirchhoff stress = U diag(tau_d) U^T
    GMat3 u;
};

KFN vec3 gk_log3(vec3 s) { return v3(logf(fmaxf(s.x, 1e-4f)), logf(fmaxf(s.y, 1e-4f)), logf(fmaxf(s.z, 1e-4f))); }

KFN GKPlastic gk_plasticity(GKMat m, GMat3 ftrial, float plastic, float dt) {
    GSvd d = gk_svd(ftrial);
    vec3 sig = d.sig;
    GKPlastic r;
    r.plastic = plastic;
    float mu = m.mu, la = m.lambda;
    if (m.model == GK_MODEL_SNOW) {
        // Stomakhin: clamp the singular values, the removed part goes to Jp; Lame parameters harden with Jp
        vec3 s0 = sig;
        sig = v3(clampf(sig.x, 1.0f - m.theta_c, 1.0f + m.theta_s), clampf(sig.y, 1.0f - m.theta_c, 1.0f + m.theta_s),
                 clampf(sig.z, 1.0f - m.theta_c, 1.0f + m.theta_s));
        float jp = plastic * (s0.x * s0.y * s0.z) / (sig.x * sig.y * sig.z);
        r.plastic = clampf(jp, 0.05f, 20.0f);
        float h = expf(clampf(m.xi * (1.0f - r.plastic), -6.0f, 4.0f));
        mu *= h;
        la *= h;
        float j = sig.x * sig.y * sig.z;
        // fixed corotated: tau = U (2 mu (sig^2 - sig) + lambda (J - 1) J) U^T
        r.tau_d = v3_add(v3_scale(v3_sub(v3_mul(sig, sig), sig), 2.0f * mu), v3_splat(la * (j - 1.0f) * j));
    } else {
        vec3 eps = gk_log3(v3(fabsf(sig.x), fabsf(sig.y), sig.z > 1e-4f ? sig.z : 1e-4f));
        float lj_trial = eps.x + eps.y + eps.z;
        if (m.model == GK_MODEL_SAND) {
            // Drucker-Prager (Klar 2016) on the strain shifted by the cohesion
            vec3 e = v3_sub(eps, v3_splat(m.cohesion));
            float tr = e.x + e.y + e.z;
            vec3 dev = v3_sub(e, v3_splat(tr / 3.0f));
            float dn = v3_len(dev);
            if (tr > 0.0f) {
                // expansion: the tip of the cone (no stress beyond the cohesion)
                e = v3_zero();
            } else if (dn > 1e-12f) {
                float dg = dn + (3.0f * la + 2.0f * mu) / (2.0f * mu) * tr * m.alpha;
                if (dg > 0.0f) {
                    e = v3_sub(e, v3_scale(dev, dg / dn));
                }
            }
            eps = v3_add(e, v3_splat(m.cohesion));
        } else {
            // mud: Bingham viscoplastic deviatoric part, no tension beyond the cohesion
            float tr = eps.x + eps.y + eps.z;
            if (tr > m.cohesion) tr = m.cohesion;
            vec3 dev = v3_sub(eps, v3_splat((eps.x + eps.y + eps.z) / 3.0f));
            float sn = 2.0f * mu * v3_len(dev);
            float k = 0.81649658f * m.yield_stress; // sqrt(2/3) tau_y
            if (sn > k && sn > 1e-12f) {
                float a = 2.0f * mu * dt / fmaxf(m.viscosity, 1e-6f);
                float snew = (sn + a * k) / (1.0f + a);
                dev = v3_scale(dev, snew / sn);
            }
            eps = v3_add(dev, v3_splat(tr / 3.0f));
        }
        // the volume the projection took or gave goes to Jp (the particle's rest volume: its share of the surface)
        r.plastic = clampf(plastic * expf(lj_trial - (eps.x + eps.y + eps.z)), 0.05f, 20.0f);
        sig = v3_exp(eps);
        // Hencky: tau = U (2 mu eps + lambda tr(eps)) U^T
        r.tau_d = v3_add(v3_scale(eps, 2.0f * mu), v3_splat(la * (eps.x + eps.y + eps.z)));
    }
    r.u = d.u;
    // F_E = U diag(sig) V^T
    GMat3 us = gm3(v3_mul(d.u.r0, sig), v3_mul(d.u.r1, sig), v3_mul(d.u.r2, sig));
    r.f = gm3_mul(us, gm3_transpose(d.v));
    return r;
}

// --- Quadratic B-spline weights ---------------------------------------------------------------------------------------
KSTRUCT(GKWeights)
struct GKWeights {
    vec3 w0, w1, w2; // per axis, for the nodes base + 0, 1, 2
    vec3 fx;         // particle position - base (in cells)
};
KFN GKWeights gk_weights(vec3 xg) { // xg: position in grid units
    vec3 base = v3(floorf(xg.x - 0.5f), floorf(xg.y - 0.5f), floorf(xg.z - 0.5f));
    vec3 fx = v3_sub(xg, base);
    GKWeights w;
    vec3 a = v3_sub(v3_splat(1.5f), fx);
    vec3 b = v3_sub(fx, v3_splat(1.0f));
    vec3 c = v3_sub(fx, v3_splat(0.5f));
    w.w0 = v3_scale(v3_mul(a, a), 0.5f);
    w.w1 = v3_sub(v3_splat(0.75f), v3_mul(b, b));
    w.w2 = v3_scale(v3_mul(c, c), 0.5f);
    w.fx = fx;
    return w;
}
KFN float gk_w(GKWeights w, int i, int j, int k) {
    float wx = i == 0 ? w.w0.x : (i == 1 ? w.w1.x : w.w2.x);
    float wy = j == 0 ? w.w0.y : (j == 1 ? w.w1.y : w.w2.y);
    float wz = k == 0 ? w.w0.z : (k == 1 ? w.w1.z : w.w2.z);
    return wx * wy * wz;
}

// The affine matrix of MLS-MPM divided by the particle's mass: C - dt 4 / dx^2 (V / m) tau (the stress term of the
// transfer); a node at offset dpos (meters) gets w mf (v + A dpos).
KFN GMat3 gk_affine(GMat3 c, GMat3 tau, float dt, float inv_dx, float inv_rho) {
    return gm3_add(c, gm3_scale(tau, -dt * 4.0f * inv_dx * inv_dx * inv_rho));
}
KFN GMat3 gk_tau(vec3 d, vec3 o) { // symmetric from xx yy zz xy xz yz
    return gm3(v3(d.x, o.x, o.y), v3(o.x, d.y, o.z), v3(o.y, o.z, d.z));
}

// Fixed point of a transfer
KFN int gk_fix(float v, float scale) { return KINT(floorf(v * scale + 0.5f)); }

// A float as an unsigned that orders like it (atomic max of heights); 0 is below every float
KFN kuint gk_ordered(float f) {
    kuint b = kfloat_as_uint(f);
    return (b & 0x80000000u) != 0u ? ~b : (b | 0x80000000u);
}
KFN float gk_unordered(kuint u) {
    kuint b = (u & 0x80000000u) != 0u ? (u & 0x7FFFFFFFu) : ~u;
    return kint_as_float(KINT(b));
}

// --- Hashing ----------------------------------------------------------------------------------------------------------
// A grid block's key: 11 bits x, 11 bits y, 10 bits z (block coordinates from the grid's origin)
KFN kuint gk_block_key(int bx, int by, int bz) {
    return (KUINT(bx) & 2047u) | ((KUINT(by) & 2047u) << 11u) | ((KUINT(bz) & 1023u) << 22u);
}
KFN bool gk_block_valid(int bx, int by, int bz) { return bx >= 0 && by >= 0 && bz >= 0 && bx < 2048 && by < 2048 && bz < 1024; }
KFN kuint gk_hash(kuint key) {
    kuint x = key * 0x9E3779B1u;
    x ^= x >> 15u;
    x *= 0x85EBCA77u;
    x ^= x >> 13u;
    return x;
}

// --- Fields of the world buffer -------------------------------------------------------------------------------------
KFN GKMat gk_material(GK_ARG) {
    GKMat m;
    m.model = KINT(gkw(gk, GKW_MODEL));
    m.mu = gkw(gk, GKW_MU);
    m.lambda = gkw(gk, GKW_LAMBDA);
    m.alpha = gkw(gk, GKW_ALPHA);
    m.cohesion = gkw(gk, GKW_COHESION);
    m.theta_c = gkw(gk, GKW_THETA_C);
    m.theta_s = gkw(gk, GKW_THETA_S);
    m.xi = gkw(gk, GKW_XI);
    m.yield_stress = gkw(gk, GKW_YIELD);
    m.viscosity = gkw(gk, GKW_VISCOSITY);
    return m;
}
KFN vec3 gkw3(GK_ARG, int i) { return v3(gkw(gk, i), gkw(gk, i + 1), gkw(gk, i + 2)); }

// The bed under the particles (the static terrain) at a world xy: bilinear between the columns' centers, and its
// gradient (dz/dx, dz/dy).
KFN float gk_bed_col(GK_ARG, int i, int j) {
    int nx = KINT(gkw(gk, GKW_BED_NX)), ny = KINT(gkw(gk, GKW_BED_NY));
    i = kmini(kmaxi(i, 0), nx - 1);
    j = kmini(kmaxi(j, 0), ny - 1);
    return gkw(gk, KINT(gkw(gk, GKW_BED_OFF)) + j * nx + i);
}
KFN vec3 gk_bed(GK_ARG, float x, float y) { // (height, dz/dx, dz/dy)
    float inv = gkw(gk, GKW_INV_DX);
    float u = (x - gkw(gk, GKW_BED_X0)) * inv - 0.5f, v = (y - gkw(gk, GKW_BED_Y0)) * inv - 0.5f;
    float fu = floorf(u), fv = floorf(v);
    int i = KINT(fu), j = KINT(fv);
    float tu = u - fu, tv = v - fv;
    float h00 = gk_bed_col(gk, i, j), h10 = gk_bed_col(gk, i + 1, j), h01 = gk_bed_col(gk, i, j + 1), h11 = gk_bed_col(gk, i + 1, j + 1);
    float h = kmix(kmix(h00, h10, tu), kmix(h01, h11, tu), tv);
    float dx = (kmix(h10 - h00, h11 - h01, tv)) * inv;
    float dy = (kmix(h01 - h00, h11 - h10, tu)) * inv;
    return v3(h, dx, dy);
}

// 3x4 matrix rows at off
KFN vec3 gk_xform(GK_ARG, int off, vec3 p) {
    return v3(gkw(gk, off) * p.x + gkw(gk, off + 1) * p.y + gkw(gk, off + 2) * p.z + gkw(gk, off + 3),
              gkw(gk, off + 4) * p.x + gkw(gk, off + 5) * p.y + gkw(gk, off + 6) * p.z + gkw(gk, off + 7),
              gkw(gk, off + 8) * p.x + gkw(gk, off + 9) * p.y + gkw(gk, off + 10) * p.z + gkw(gk, off + 11));
}
KFN vec3 gk_xform_dir(GK_ARG, int off, vec3 d) {
    return v3(gkw(gk, off) * d.x + gkw(gk, off + 1) * d.y + gkw(gk, off + 2) * d.z,
              gkw(gk, off + 4) * d.x + gkw(gk, off + 5) * d.y + gkw(gk, off + 6) * d.z,
              gkw(gk, off + 8) * d.x + gkw(gk, off + 9) * d.y + gkw(gk, off + 10) * d.z);
}
KFN vec3 gk_xform_lerp(GK_ARG, int off0, int off1, float t, vec3 p) {
    return v3_mix(gk_xform(gk, off0, p), gk_xform(gk, off1, p), t);
}

// A collider's signed distance at a local point (trilinear; far outside the grid: large)
KFN float gk_sdf_at(GK_ARG, int c, int ix, int iy, int iz) {
    int nx = KINT(gkw(gk, c + GKC_N)), ny = KINT(gkw(gk, c + GKC_N + 1)), nz = KINT(gkw(gk, c + GKC_N + 2));
    ix = kmini(kmaxi(ix, 0), nx - 1);
    iy = kmini(kmaxi(iy, 0), ny - 1);
    iz = kmini(kmaxi(iz, 0), nz - 1);
    return gkw(gk, KINT(gkw(gk, c + GKC_DATA)) + (iz * ny + iy) * nx + ix);
}
KSTRUCT(GKContact)
struct GKContact {
    float phi;   // signed distance (m), > 0 outside
    vec3 n;      // world normal (outward)
    vec3 v;      // the collider's velocity there
    float friction;
};
KFN GKContact gk_collider_contact(GK_ARG, int c, vec3 pw, float t) {
    GKContact r;
    r.phi = 1e30f;
    r.n = v3(0.0f, 0.0f, 1.0f);
    r.v = v3_zero();
    r.friction = gkw(gk, c + GKC_FRICTION);
    if (pw.x < gkw(gk, c + GKC_BOX) || pw.y < gkw(gk, c + GKC_BOX + 1) || pw.z < gkw(gk, c + GKC_BOX + 2) ||
        pw.x > gkw(gk, c + GKC_BOX + 3) || pw.y > gkw(gk, c + GKC_BOX + 4) || pw.z > gkw(gk, c + GKC_BOX + 5))
        return r;
    vec3 pl = gk_xform_lerp(gk, c + GKC_L0, c + GKC_L1, t, pw);
    vec3 o = gkw3(gk, c + GKC_ORIGIN);
    float cell = gkw(gk, c + GKC_CELL);
    vec3 g = v3_scale(v3_sub(pl, o), 1.0f / cell);
    int nx = KINT(gkw(gk, c + GKC_N)), ny = KINT(gkw(gk, c + GKC_N + 1)), nz = KINT(gkw(gk, c + GKC_N + 2));
    if (g.x < -1.0f || g.y < -1.0f || g.z < -1.0f || g.x > KFLOAT(nx) || g.y > KFLOAT(ny) || g.z > KFLOAT(nz)) return r;
    float fx = floorf(g.x), fy = floorf(g.y), fz = floorf(g.z);
    int ix = KINT(fx), iy = KINT(fy), iz = KINT(fz);
    float tx = g.x - fx, ty = g.y - fy, tz = g.z - fz;
    float d000 = gk_sdf_at(gk, c, ix, iy, iz), d100 = gk_sdf_at(gk, c, ix + 1, iy, iz);
    float d010 = gk_sdf_at(gk, c, ix, iy + 1, iz), d110 = gk_sdf_at(gk, c, ix + 1, iy + 1, iz);
    float d001 = gk_sdf_at(gk, c, ix, iy, iz + 1), d101 = gk_sdf_at(gk, c, ix + 1, iy, iz + 1);
    float d011 = gk_sdf_at(gk, c, ix, iy + 1, iz + 1), d111 = gk_sdf_at(gk, c, ix + 1, iy + 1, iz + 1);
    float a0 = kmix(d000, d100, tx), a1 = kmix(d010, d110, tx), a2 = kmix(d001, d101, tx), a3 = kmix(d011, d111, tx);
    float b0 = kmix(a0, a1, ty), b1 = kmix(a2, a3, ty);
    r.phi = kmix(b0, b1, tz);
    vec3 grad = v3(kmix(kmix(d100 - d000, d110 - d010, ty), kmix(d101 - d001, d111 - d011, ty), tz),
                   kmix(kmix(d010 - d000, d110 - d100, tx), kmix(d011 - d001, d111 - d101, tx), tz),
                   kmix(kmix(d001 - d000, d101 - d100, tx), kmix(d011 - d010, d111 - d110, tx), ty));
    // the gradient is in the local frame: to world by L^T (L = world -> local, its rows weighted by the gradient)
    vec3 l0 = gkw3(gk, c + GKC_L1);
    vec3 l1 = gkw3(gk, c + GKC_L1 + 4);
    vec3 l2 = gkw3(gk, c + GKC_L1 + 8);
    r.n = v3_norm(v3_add(v3_add(v3_scale(l0, grad.x), v3_scale(l1, grad.y)), v3_scale(l2, grad.z)));
    if (v3_dot(r.n, r.n) < 0.5f) r.n = v3(0.0f, 0.0f, 1.0f);
    if (KINT(gkw(gk, c + GKC_VEL_MODE)) == 1) {
        int vo = KINT(gkw(gk, c + GKC_DATA)) + nx * ny * nz;
        int cx = kmini(kmaxi(KINT(floorf(g.x + 0.5f)), 0), nx - 1);
        int cy = kmini(kmaxi(KINT(floorf(g.y + 0.5f)), 0), ny - 1);
        int cz = kmini(kmaxi(KINT(floorf(g.z + 0.5f)), 0), nz - 1);
        int k = ((cz * ny + cy) * nx + cx) * 3;
        r.v = v3(gkw(gk, vo + k), gkw(gk, vo + k + 1), gkw(gk, vo + k + 2));
    } else {
        // a point fixed to the collider: where it is at the frame's start and end
        vec3 q = gk_xform_lerp(gk, c + GKC_L0, c + GKC_L1, t, pw);
        float fdt = gkw(gk, GKW_FRAME_DT);
        r.v = v3_scale(v3_sub(gk_xform(gk, c + GKC_W1, q), gk_xform(gk, c + GKC_W0, q)), 1.0f / fmaxf(fdt, 1e-6f));
    }
    return r;
}

// Coulomb boundary on a grid node: velocity v against a surface with normal n moving at vb. Separating motion is
// left alone; approaching motion loses its normal part and the tangential part loses friction times it.
KFN vec3 gk_boundary(vec3 v, vec3 vb, vec3 n, float friction) {
    vec3 rel = v3_sub(v, vb);
    float vn = v3_dot(rel, n);
    if (vn >= 0.0f) return v;
    vec3 vt = v3_sub(rel, v3_scale(n, vn));
    float lt = v3_len(vt);
    if (lt <= -friction * vn) vt = v3_zero();
    else vt = v3_scale(vt, 1.0f + friction * vn / lt);
    return v3_add(vb, vt);
}

// Adhesion on a grid node near a collider (mud, wet earth): the motion away from the surface and along it, relative to
// the collider, loses up to `pull` (the adhesion times the substep) each substep. A clinging layer goes along with what
// it sticks to; where gravity (or the motion) asks for more than the adhesion gives it slides and drips off, slowly.
KFN vec3 gk_adhesion(vec3 v, vec3 vb, vec3 n, float pull) {
    vec3 rel = v3_sub(v, vb);
    float vn = v3_dot(rel, n);
    vec3 vt = v3_sub(rel, v3_scale(n, vn));
    if (vn > 0.0f) vn = fmaxf(vn - pull, 0.0f);
    float lt = v3_len(vt);
    vt = lt > pull ? v3_scale(vt, 1.0f - pull / lt) : v3_zero();
    return v3_add(vb, v3_add(v3_scale(n, vn), vt));
}

// Field acceleration at a world point (a coarse grid made on the CPU from physics.h's fields)
KFN vec3 gk_field_acc(GK_ARG, vec3 p) {
    int nx = KINT(gkw(gk, GKW_FIELD_N)), ny = KINT(gkw(gk, GKW_FIELD_N + 1)), nz = KINT(gkw(gk, GKW_FIELD_N + 2));
    if (nx <= 0) return v3_zero();
    vec3 g = v3_scale(v3_sub(p, gkw3(gk, GKW_FIELD_ORIGIN)), 1.0f / gkw(gk, GKW_FIELD_CELL));
    int ix = kmini(kmaxi(KINT(floorf(g.x + 0.5f)), 0), nx - 1);
    int iy = kmini(kmaxi(KINT(floorf(g.y + 0.5f)), 0), ny - 1);
    int iz = kmini(kmaxi(KINT(floorf(g.z + 0.5f)), 0), nz - 1);
    int k = KINT(gkw(gk, GKW_FIELD_OFF)) + ((iz * ny + iy) * nx + ix) * 3;
    return v3(gkw(gk, k), gkw(gk, k + 1), gkw(gk, k + 2));
}

// The grid update of one node: velocity from momentum / mass, gravity and fields, damping, then the bed and the
// colliders. pw: the node's world position; t: the substep's time within the frame (0..1). fb / dv: the last collider
// with a feedback slot that changed the velocity (-1: none) and the change it made (the grains' momentum it took is
// mass times dv; the body gets the opposite).
KSTRUCT(GKNode)
struct GKNode {
    vec3 v;
    int fb;
    vec3 dv;
};
KFN GKNode gk_node_update(GK_ARG, vec3 mom, float mass, vec3 pw, float dt, float t) {
    GKNode r;
    r.fb = -1;
    r.dv = v3_zero();
    vec3 v = v3_scale(mom, 1.0f / mass);
    v = v3_add(v, v3_scale(v3_add(gkw3(gk, GKW_GRAVITY), gk_field_acc(gk, pw)), dt));
    float damp = gkw(gk, GKW_DAMPING);
    if (damp < 1.0f) v = v3_scale(v, powf(fmaxf(damp, 0.0f), dt));
    float vcap = gkw(gk, GKW_VCAP);
    // the static bed (a heightfield): Coulomb friction of the material on itself
    vec3 bed = gk_bed(gk, pw.x, pw.y);
    if (pw.z < bed.x + 0.5f * gkw(gk, GKW_DX)) {
        vec3 n = v3_norm(v3(-bed.y, -bed.z, 1.0f));
        v = gk_boundary(v, v3_zero(), n, gkw(gk, GKW_BED_FRICTION));
    }
    // the terrain's sides are walls (the material doesn't run off its edges)
    float dx = gkw(gk, GKW_DX), x0 = gkw(gk, GKW_BED_X0), y0 = gkw(gk, GKW_BED_Y0);
    float x1 = x0 + gkw(gk, GKW_BED_NX) * dx, y1 = y0 + gkw(gk, GKW_BED_NY) * dx;
    float mu = gkw(gk, GKW_BED_FRICTION);
    if (pw.x < x0 + 0.5f * dx) v = gk_boundary(v, v3_zero(), v3(1.0f, 0.0f, 0.0f), mu);
    if (pw.x > x1 - 0.5f * dx) v = gk_boundary(v, v3_zero(), v3(-1.0f, 0.0f, 0.0f), mu);
    if (pw.y < y0 + 0.5f * dx) v = gk_boundary(v, v3_zero(), v3(0.0f, 1.0f, 0.0f), mu);
    if (pw.y > y1 - 0.5f * dx) v = gk_boundary(v, v3_zero(), v3(0.0f, -1.0f, 0.0f), mu);
    int nc = KINT(gkw(gk, GKW_COLLIDERS));
    int c = KINT(gkw(gk, GKW_COLLIDER_OFF));
    for (int k = 0; k < nc; k++) {
        GKContact ct = gk_collider_contact(gk, c, pw, t);
        float thick = gkw(gk, c + GKC_THICKNESS);
        float adh = gkw(gk, GKW_ADHESION);
        if (ct.phi < thick || (adh > 0.0f && ct.phi < thick + dx)) {
            vec3 v0 = v;
            if (ct.phi < thick) v = gk_boundary(v, ct.v, ct.n, ct.friction);
            if (adh > 0.0f) v = gk_adhesion(v, ct.v, ct.n, adh * dt);
            // a splash: where the collider drives into the material its side throws the grains outward and up (the
            // crater's ejecta; under it nothing, the horizontal part of the normal weighs it). Not cumulative: the
            // velocity along the throw is raised to the splash speed, never past it.
            float spl = gkw(gk, GKW_SPLASH);
            float imp = v3_dot(ct.v, ct.n);
            if (spl > 0.0f && imp > gkw(gk, GKW_SPLASH_MIN)) {
                vec3 nh = v3(ct.n.x, ct.n.y, 0.0f);
                float lh = v3_len(nh);
                if (lh > 0.05f) {
                    vec3 dir = v3_norm(v3_add(v3_scale(nh, 0.8f / lh), v3(0.0f, 0.0f, 1.2f)));
                    float want = spl * (imp - gkw(gk, GKW_SPLASH_MIN)) * lh;
                    float vd = v3_dot(v, dir);
                    if (vd < want) v = v3_add(v, v3_scale(dir, want - vd));
                }
            }
            int slot = KINT(gkw(gk, c + GKC_FEEDBACK));
            if (slot >= 0) {
                r.fb = slot;
                r.dv = v3_sub(v, v0);
            }
        }
        c = KINT(gkw(gk, c + GKC_NEXT));
    }
    float l = v3_len(v);
    if (l > vcap) v = v3_scale(v, vcap / l);
    r.v = v;
    return r;
}
KFN vec3 gk_node_velocity(GK_ARG, vec3 mom, float mass, vec3 pw, float dt, float t) {
    return gk_node_update(gk, mom, mass, pw, dt, t).v;
}
// The 6 fixed-point sums of one node's feedback (an int each: a node takes at most ~100 grid units x 20 m/s)
KFN int gk_fb_value(GK_ARG, vec3 pw, float mass, vec3 dv, int i) {
    vec3 j = v3_scale(dv, -mass); // the impulse on the body: what the grains gained, the other way
    vec3 r = v3_sub(pw, gkw3(gk, GKW_ORIGIN));
    vec3 m = v3_cross(r, j);
    float x = i == 0 ? j.x : (i == 1 ? j.y : (i == 2 ? j.z : (i == 3 ? m.x : (i == 4 ? m.y : m.z))));
    return KINT(fminf(fmaxf(floorf(x * GK_FIX_FB + 0.5f), -2.0e9f), 2.0e9f));
}

// After the transfer back: a particle that ended inside the bed or a collider is put back on its surface and loses the
// velocity into it (the grid handles the motion; this keeps fast colliders and coarse substeps from leaving grains
// inside)
KSTRUCT(GKPV)
struct GKPV {
    vec3 x;
    vec3 v;
};
KFN GKPV gk_particle_project(GK_ARG, vec3 x, vec3 v, float t) {
    GKPV r;
    r.x = x;
    r.v = v;
    vec3 bed = gk_bed(gk, x.x, x.y);
    if (r.x.z < bed.x) {
        r.x.z = bed.x;
        if (r.v.z < 0.0f) r.v.z = 0.0f;
    }
    float dx = gkw(gk, GKW_DX), x0 = gkw(gk, GKW_BED_X0), y0 = gkw(gk, GKW_BED_Y0);
    float x1 = x0 + gkw(gk, GKW_BED_NX) * dx, y1 = y0 + gkw(gk, GKW_BED_NY) * dx;
    float eps = 0.05f * dx;
    r.x.x = clampf(r.x.x, x0 + eps, x1 - eps);
    r.x.y = clampf(r.x.y, y0 + eps, y1 - eps);
    int nc = KINT(gkw(gk, GKW_COLLIDERS));
    int c = KINT(gkw(gk, GKW_COLLIDER_OFF));
    for (int k = 0; k < nc; k++) {
        GKContact ct = gk_collider_contact(gk, c, r.x, t);
        if (ct.phi < 0.0f) {
            r.x = v3_add(r.x, v3_scale(ct.n, -ct.phi));
            float vn = v3_dot(v3_sub(r.v, ct.v), ct.n);
            if (vn < 0.0f) r.v = v3_sub(r.v, v3_scale(ct.n, vn));
        }
        c = KINT(gkw(gk, c + GKC_NEXT));
    }
    return r;
}

#endif

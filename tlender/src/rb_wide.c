// The contact solver of rb_solver.c eight contacts at a time (AVX2, as Box2D v3's contact_solver.c): the same soft
// step math as contact_run, lane by lane. The bodies of a bundle are gathered into registers once per stage and
// scattered back (a colour has no dynamic body twice, so the lanes never write the same body). Compiled with
// /arch:AVX2; rb_solver.c calls it only when the CPU has AVX2.
#include "rb_solver_internal.h"
#if !(defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86))
// ARM (Tlender Mobile): no AVX2; rb_solver.c never calls this (cpu_avx2() is false), the scalar solver runs.
void rb_wide_run(const RbWideCtx* x, RbWideBundle* b, int count, int stage) { (void)x; (void)b; (void)count; (void)stage; }
#else
#include <immintrin.h>
#include <string.h>

#include "rb_solver_internal.h"

typedef __m256 F8;

#define L8(p) _mm256_loadu_ps(p)
#define S8(p, v) _mm256_storeu_ps(p, v)
#define ADD _mm256_add_ps
#define SUB _mm256_sub_ps
#define MUL _mm256_mul_ps
#define MAX _mm256_max_ps
#define SPLAT _mm256_set1_ps

typedef struct V3 { F8 x, y, z; } V3;

static inline V3 v3w(F8 x, F8 y, F8 z) { V3 r = { x, y, z }; return r; }
static inline V3 vadd(V3 a, V3 b) { return v3w(ADD(a.x, b.x), ADD(a.y, b.y), ADD(a.z, b.z)); }
static inline V3 vsub(V3 a, V3 b) { return v3w(SUB(a.x, b.x), SUB(a.y, b.y), SUB(a.z, b.z)); }
static inline V3 vscale(V3 a, F8 s) { return v3w(MUL(a.x, s), MUL(a.y, s), MUL(a.z, s)); }
static inline F8 vdot(V3 a, V3 b) { return ADD(ADD(MUL(a.x, b.x), MUL(a.y, b.y)), MUL(a.z, b.z)); }
static inline V3 vcross(V3 a, V3 b) {
    return v3w(SUB(MUL(a.y, b.z), MUL(a.z, b.y)), SUB(MUL(a.z, b.x), MUL(a.x, b.z)), SUB(MUL(a.x, b.y), MUL(a.y, b.x)));
}

// A body of the 8 lanes: velocities (updated), the step's motion and inverse masses (read).
typedef struct WBody {
    V3 v, w, dp;
    F8 qx, qy, qz, qw;
    F8 im;
    F8 ixx, iyy, izz, ixy, ixz, iyz;
} WBody;

static inline V3 isym(const WBody* b, V3 v) {
    return v3w(ADD(ADD(MUL(b->ixx, v.x), MUL(b->ixy, v.y)), MUL(b->ixz, v.z)),
               ADD(ADD(MUL(b->ixy, v.x), MUL(b->iyy, v.y)), MUL(b->iyz, v.z)),
               ADD(ADD(MUL(b->ixz, v.x), MUL(b->iyz, v.y)), MUL(b->izz, v.z)));
}

// q v q* (rbq_rot)
static inline V3 qrot(const WBody* b, V3 v) {
    V3 u = v3w(b->qx, b->qy, b->qz);
    V3 c = vcross(u, v);
    V3 t = v3w(ADD(c.x, c.x), ADD(c.y, c.y), ADD(c.z, c.z));
    return vadd(vadd(v, vscale(t, b->qw)), vcross(u, t));
}

static void gather(const RbWideCtx* x, const int* idx, WBody* b, bool motion) {
    __declspec(align(32)) float f[20][RBW_LANES];
    for (int l = 0; l < RBW_LANES; l++) {
        int i = idx[l];
        if (i < 0) {
            for (int k = 0; k < 20; k++) f[k][l] = 0.0f;
            f[12][l] = 1.0f; // dq w
            continue;
        }
        const SState* s = &x->ss[i];
        const SConst* k = &x->sk[i];
        f[0][l] = s->v.x, f[1][l] = s->v.y, f[2][l] = s->v.z;
        f[3][l] = s->w.x, f[4][l] = s->w.y, f[5][l] = s->w.z;
        f[6][l] = s->dp.x, f[7][l] = s->dp.y, f[8][l] = s->dp.z;
        f[9][l] = s->dq.x, f[10][l] = s->dq.y, f[11][l] = s->dq.z, f[12][l] = s->dq.w;
        bool dyn = k->dyn;
        f[13][l] = dyn ? k->im : 0.0f;
        f[14][l] = dyn ? k->ii.xx : 0.0f, f[15][l] = dyn ? k->ii.yy : 0.0f, f[16][l] = dyn ? k->ii.zz : 0.0f;
        f[17][l] = dyn ? k->ii.xy : 0.0f, f[18][l] = dyn ? k->ii.xz : 0.0f, f[19][l] = dyn ? k->ii.yz : 0.0f;
    }
    b->v = v3w(L8(f[0]), L8(f[1]), L8(f[2]));
    b->w = v3w(L8(f[3]), L8(f[4]), L8(f[5]));
    if (motion) {
        b->dp = v3w(L8(f[6]), L8(f[7]), L8(f[8]));
        b->qx = L8(f[9]), b->qy = L8(f[10]), b->qz = L8(f[11]), b->qw = L8(f[12]);
    }
    b->im = L8(f[13]);
    b->ixx = L8(f[14]), b->iyy = L8(f[15]), b->izz = L8(f[16]);
    b->ixy = L8(f[17]), b->ixz = L8(f[18]), b->iyz = L8(f[19]);
}

static void scatter(const RbWideCtx* x, const int* idx, const WBody* b) {
    __declspec(align(32)) float f[6][RBW_LANES];
    S8(f[0], b->v.x), S8(f[1], b->v.y), S8(f[2], b->v.z);
    S8(f[3], b->w.x), S8(f[4], b->w.y), S8(f[5], b->w.z);
    for (int l = 0; l < RBW_LANES; l++) {
        int i = idx[l];
        if (i < 0 || !x->sk[i].dyn) continue;
        SState* s = &x->ss[i];
        s->v.x = f[0][l], s->v.y = f[1][l], s->v.z = f[2][l];
        s->w.x = f[3][l], s->w.y = f[4][l], s->w.z = f[5][l];
    }
}

// Impulse P on B at rb and -P on A at ra (masses are 0 for still lanes and bodies).
static inline void apply(WBody* A, WBody* B, V3 ra, V3 rb, V3 P) {
    A->v = vsub(A->v, vscale(P, A->im));
    A->w = vsub(A->w, isym(A, vcross(ra, P)));
    B->v = vadd(B->v, vscale(P, B->im));
    B->w = vadd(B->w, isym(B, vcross(rb, P)));
}

static inline V3 relv(const WBody* A, const WBody* B, V3 ra, V3 rb) {
    return vsub(vadd(B->v, vcross(B->w, rb)), vadd(A->v, vcross(A->w, ra)));
}

#define PV(j, f) (b->p[j][f])
#define LV3(j, f) v3w(L8(PV(j, f)), L8(PV(j, f + 1)), L8(PV(j, f + 2)))

static void bundle_run(const RbWideCtx* x, RbWideBundle* b, int stage) {
    if (stage == 3 && !b->restitution) return;
    WBody A, B;
    gather(x, b->sa, &A, stage == 1 || stage == 2);
    gather(x, b->sb, &B, stage == 1 || stage == 2);
    F8 zero = _mm256_setzero_ps();
    int n = b->npts;
    if (stage == 0) {
        for (int j = 0; j < n; j++) {
            V3 nrm = LV3(j, WF_NX), t1 = LV3(j, WF_T1X), t2 = vcross(nrm, t1);
            V3 P = vadd(vscale(nrm, L8(PV(j, WF_NI))), vadd(vscale(t1, L8(PV(j, WF_TI1))), vscale(t2, L8(PV(j, WF_TI2)))));
            apply(&A, &B, LV3(j, WF_RAX), LV3(j, WF_RBX), P);
        }
    } else if (stage == 3) {
        F8 e = L8(b->e), th = SPLAT(-x->restitution_threshold);
        for (int j = 0; j < n; j++) {
            F8 rel = L8(PV(j, WF_REL)), maxni = L8(PV(j, WF_MAXNI)), ni = L8(PV(j, WF_NI));
            F8 on = _mm256_and_ps(_mm256_and_ps(_mm256_cmp_ps(rel, th, _CMP_LE_OQ), _mm256_cmp_ps(maxni, zero, _CMP_GT_OQ)),
                                  _mm256_cmp_ps(e, zero, _CMP_GT_OQ));
            V3 ra = LV3(j, WF_RAX), rb = LV3(j, WF_RBX), nrm = LV3(j, WF_NX);
            F8 vn = vdot(relv(&A, &B, ra, rb), nrm);
            F8 imp = MUL(SUB(zero, L8(PV(j, WF_NM))), ADD(vn, MUL(e, rel)));
            F8 nni = MAX(ADD(ni, imp), zero);
            nni = _mm256_blendv_ps(ni, nni, on);
            imp = SUB(nni, ni);
            S8(PV(j, WF_NI), nni);
            S8(PV(j, WF_TOTAL), ADD(L8(PV(j, WF_TOTAL)), imp));
            S8(PV(j, WF_MAXNI), MAX(maxni, nni));
            apply(&A, &B, ra, rb, vscale(nrm, imp));
        }
    } else {
        bool use_bias = stage == 1;
        V3 dpd = vsub(B.dp, A.dp);
        F8 inv_h = SPLAT(x->inv_h), neg_push = SPLAT(-x->max_push), rate = SPLAT(x->soft.bias_rate);
        F8 mscale = SPLAT(x->soft.mass_scale), iscale = SPLAT(x->soft.impulse_scale), one = SPLAT(1.0f);
        for (int j = 0; j < n; j++) {
            V3 ra = LV3(j, WF_RAX), rb = LV3(j, WF_RBX), nrm = LV3(j, WF_NX);
            V3 d = vadd(dpd, vsub(qrot(&B, rb), qrot(&A, ra)));
            F8 sep = ADD(vdot(d, nrm), L8(PV(j, WF_ADJ)));
            F8 spec = _mm256_cmp_ps(sep, zero, _CMP_GT_OQ);
            F8 bias, ms, is;
            if (use_bias) {
                bias = _mm256_blendv_ps(MAX(MUL(rate, sep), neg_push), MUL(sep, inv_h), spec);
                ms = _mm256_blendv_ps(mscale, one, spec);
                is = _mm256_blendv_ps(iscale, zero, spec);
            } else {
                bias = _mm256_and_ps(MUL(sep, inv_h), spec);
                ms = one;
                is = zero;
            }
            F8 ni = L8(PV(j, WF_NI));
            F8 vn = vdot(relv(&A, &B, ra, rb), nrm);
            F8 imp = SUB(MUL(SUB(zero, MUL(L8(PV(j, WF_NM)), ms)), ADD(vn, bias)), MUL(is, ni));
            F8 nni = MAX(ADD(ni, imp), zero);
            imp = SUB(nni, ni);
            S8(PV(j, WF_NI), nni);
            S8(PV(j, WF_MAXNI), MAX(L8(PV(j, WF_MAXNI)), nni));
            if (!use_bias) S8(PV(j, WF_TOTAL), ADD(L8(PV(j, WF_TOTAL)), nni));
            apply(&A, &B, ra, rb, vscale(nrm, imp));
        }
        F8 mu = L8(b->mu), tiny = SPLAT(1e-30f);
        for (int j = 0; j < n; j++) {
            V3 ra = LV3(j, WF_RAX), rb = LV3(j, WF_RBX), nrm = LV3(j, WF_NX), t1 = LV3(j, WF_T1X);
            V3 t2 = vcross(nrm, t1);
            V3 dv = relv(&A, &B, ra, rb);
            F8 ti1 = L8(PV(j, WF_TI1)), ti2 = L8(PV(j, WF_TI2));
            F8 i1 = SUB(ti1, MUL(L8(PV(j, WF_TM1)), vdot(dv, t1)));
            F8 i2 = SUB(ti2, MUL(L8(PV(j, WF_TM2)), vdot(dv, t2)));
            F8 lim = MUL(mu, L8(PV(j, WF_NI))), l2 = ADD(MUL(i1, i1), MUL(i2, i2));
            F8 over = _mm256_cmp_ps(l2, MUL(lim, lim), _CMP_GT_OQ);
            F8 sc = _mm256_and_ps(_mm256_div_ps(lim, _mm256_sqrt_ps(MAX(l2, tiny))), _mm256_cmp_ps(l2, tiny, _CMP_GT_OQ));
            F8 s = _mm256_blendv_ps(one, sc, over);
            i1 = MUL(i1, s);
            i2 = MUL(i2, s);
            F8 d1 = SUB(i1, ti1), d2 = SUB(i2, ti2);
            S8(PV(j, WF_TI1), i1);
            S8(PV(j, WF_TI2), i2);
            apply(&A, &B, ra, rb, vadd(vscale(t1, d1), vscale(t2, d2)));
        }
    }
    scatter(x, b->sa, &A);
    scatter(x, b->sb, &B);
}

void rb_wide_run(const RbWideCtx* x, RbWideBundle* b, int count, int stage) {
    for (int k = 0; k < count; k++) bundle_run(x, &b[k], stage);
    _mm256_zeroupper();
}
#endif

// The rigid body world and its step (rb_engine.h): broadphase (sort and sweep on X, in parallel), narrowphase in
// parallel with persistent contact points (warm starting), islands and sleeping, graph colouring, and Box2D v3's
// soft step in 3D with substeps and relaxation; joints as up to six 1D rows (Bullet's 6DOF axes: three linear along
// the joint frame of A, three angular along the Euler XYZ rates) that can be locked, limited, sprung or motorised.
//
// Memory is what limits a solver like this (each substep reads every contact three times), so the layout follows
// Box2D v3: the bodies' hot state (velocities and the motion of the step) in 64 bytes, what stays constant over the
// step apart, and the contact constraints rebuilt each step in colour order, so a block of a colour is contiguous.
#include <float.h>
#if defined(_MSC_VER)
#include <intrin.h>
#elif defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#include <immintrin.h>
#endif
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "rb_engine.h"
#include "rb_solver_internal.h"

#define RB_COLORS 64
#define PAR_BLOCK 32
#define PAR_MIN 64


typedef struct SPoint {
    vec3 ra;
    float adj;
    vec3 rb;
    float nm;
    vec3 n;
    float tm1;
    vec3 t1;       // t2 = n x t1
    float tm2;
    float ni, ti1, ti2, max_ni;
    float rel, total;
} SPoint;

typedef struct SContact {
    int sa, sb;    // solver bodies (-1: infinite mass, still)
    float mu, e;
    int count, first; // points in w->sp
    int contact;
} SContact;


typedef struct PairBuf {
    uint64_t* p;
    int n, cap;
} PairBuf;

#define MAX_BUFS 128

// The step's worker scheme (Box2D v3's): one tl_parallel_for per frame; the first item to start drives the frame and
// publishes the parallel stages, the others help by claiming blocks through a ticket (stage number << 20 | next
// block). The driver can finish any stage alone, so helpers that start late (or never) only cost speed.
typedef struct Exec {
    volatile int32_t role, done, ticket, finished;
    volatile int32_t helpers, helper_blocks;
    void (*fn)(void*, int);
    void* arg;
    int nblocks;
    int seq;
    int driver_blocks;
    bool active;
} Exec;

struct RbWorld {
    RbBody* b;
    int nb, cb;
    RbJoint* j;
    int nj, cj;
    RbContact* c;  // one per broadphase pair (count 0: not touching), sorted by key
    int nc, cc;
    RbContact* c2;
    int cc2;
    uint64_t* pairs;
    int npairs, cpairs;
    // broadphase
    uint32_t *keys, *keys2;
    int *idx, *idx2;
    int csort;
    PairBuf bufs[MAX_BUFS];
    // solver
    SState* ss;
    SConst* sk;
    int nsb, csb, csk;
    SContact* sc;  // touching contacts in colour order
    int nsc, csc;
    SPoint* sp;
    int nsp, csp;
    int* jact;     // joints in the solve, in colour order after the contacts
    int njact, cjact;
    int* jorder;
    int cjorder;
    int cstart[RB_COLORS + 2]; // contacts of colour c: sc[cstart[c] .. cstart[c + 1])
    int jstart[RB_COLORS + 2]; // joints of colour c: jorder[...]
    // AVX2 (rb_wide.c): the contacts of each colour in bundles of 8, wb[wstart[c] .. wstart[c + 1])
    RbWideBundle* wb;
    int nwb, cwb;
    int wstart[RB_COLORS + 2];
    bool wide;
    RbWideCtx wctx;
    uint64_t* cbits;
    int ccbits;
    int* ccol;     // colour of each touching contact (scratch)
    int cccol;
    int* uf;
    uint8_t* island_flags;
    int cuf, cflags;
    uint64_t* nocoll; // sorted keys of joint pairs that do not collide
    int nnocoll, cnocoll;
    bool nocoll_dirty;
    RbEventContact* evc;
    int nevc, cevc;
    RbEventBreak* evb;
    int nevb, cevb;
    RbStats stats;
    // step context
    const RbSettings* set;
    float h, inv_h, step_dt;
    Soft csoft, jsoft;
    vec3 gravity;
    Exec exec;
};

static SState g_still_state = { { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0, 1 }, { 0, 0, 0 } };
static const SConst g_still_const = { { 0, 0, 0 }, { 0, 0, 0, 1 }, 0.0f, { 0, 0, 0, 0, 0, 0 }, -1, false };

static bool grow(void** p, int* cap, int need, size_t elem) {
    if (need <= *cap) return true;
    int nc = *cap ? *cap : 64;
    while (nc < need) nc *= 2;
    void* n = realloc(*p, elem * (size_t)nc);
    if (!n) return false;
    *p = n;
    *cap = nc;
    return true;
}
#define GROW(arr, cap, need) grow((void**)&(arr), &(cap), (need), sizeof *(arr))

// --- Parallel stages ---------------------------------------------------------------------------------------------------
static int exec_claim(Exec* e, int seq, int nblocks) {
    for (;;) {
        int32_t t = tl_atomic_load(&e->ticket);
        if (((t >> 20) & 0x7ff) != seq) return -1;
        int b = t & 0xfffff;
        if (b >= nblocks) return -1;
        if (tl_atomic_cas(&e->ticket, t, t + 1)) return b;
    }
}

// Runs fn(arg, block) for every block: on the helpers too while the frame runs in parallel.
static void rb_par(RbWorld* w, int nblocks, void (*fn)(void*, int), void* arg) {
    Exec* e = &w->exec;
    if (!e->active || nblocks < 2) {
        for (int b = 0; b < nblocks; b++) fn(arg, b);
        return;
    }
    // The previous stage is closed first: a late helper holding its number can not claim with the new fields
    tl_atomic_store(&e->ticket, (e->seq << 20) | 0xfffff);
    e->fn = fn;
    e->arg = arg;
    e->nblocks = nblocks;
    tl_atomic_store(&e->finished, 0);
    e->seq = (e->seq + 1) & 0x7ff;
    if (e->seq == 0) e->seq = 1;
    tl_atomic_store(&e->ticket, e->seq << 20); // publishes the stage
    int b;
    while ((b = exec_claim(e, e->seq, nblocks)) >= 0) {
        fn(arg, b);
        tl_atomic_add(&e->finished, 1);
        e->driver_blocks++;
    }
    while (tl_atomic_load(&e->finished) < nblocks) tl_cpu_relax();
}

static void exec_help(Exec* e) {
    int last = 0;
    tl_atomic_add(&e->helpers, 1);
    while (!tl_atomic_load(&e->done)) {
        int32_t t = tl_atomic_load(&e->ticket);
        int seq = (t >> 20) & 0x7ff;
        if (seq == last) {
            tl_cpu_relax();
            continue;
        }
        void (*fn)(void*, int) = e->fn;
        void* arg = e->arg;
        int nb = e->nblocks;
        int b;
        while ((b = exec_claim(e, seq, nb)) >= 0) {
            fn(arg, b);
            tl_atomic_add(&e->finished, 1);
            tl_atomic_add(&e->helper_blocks, 1);
        }
        last = seq;
    }
}

// --- World -------------------------------------------------------------------------------------------------------------
void rb_settings_defaults(RbSettings* s) {
    memset(s, 0, sizeof *s);
    s->gravity = v3(0, 0, -9.81f);
    s->steps = 2;
    s->substeps = 5;
    s->ref_dt = 1.0f / 240.0f;
    s->contact_hertz = 60.0f; // capped at a quarter of the substep rate (Box2D)
    s->contact_damping = 10.0f;
    s->joint_hertz = 60.0f;
    s->joint_damping = 2.0f;
    s->max_push = 3.0f;
    s->restitution_threshold = 1.0f;
    s->speculative = 0.02f;
    s->parallel = true;
}

RbWorld* rb_world_create(void) { return calloc(1, sizeof(RbWorld)); }

void rb_world_free(RbWorld* w) {
    if (!w) return;
    free(w->b);
    free(w->j);
    free(w->c);
    free(w->c2);
    free(w->pairs);
    free(w->keys);
    free(w->idx);
    free(w->keys2);
    free(w->idx2);
    for (int i = 0; i < MAX_BUFS; i++) free(w->bufs[i].p);
    free(w->ss);
    free(w->wb);
    free(w->sk);
    free(w->sc);
    free(w->sp);
    free(w->jact);
    free(w->jorder);
    free(w->cbits);
    free(w->ccol);
    free(w->uf);
    free(w->island_flags);
    free(w->nocoll);
    free(w->evc);
    free(w->evb);
    free(w);
}

void rb_world_clear(RbWorld* w) {
    w->nb = w->nj = w->nc = 0;
    w->nevc = w->nevb = 0;
    w->nnocoll = 0;
    w->nocoll_dirty = true;
}

static void body_update_inertia(RbBody* b) { b->inv_iw = rbsym_rotate_diag(b->xf.q, b->inv_inertia); }

static float shape_ext(const RbShape* s) {
    vec3 e = v3_scale(v3_sub(s->hi, s->lo), 0.5f);
    return rb_minf(e.x, rb_minf(e.y, e.z));
}

int rb_body_add(RbWorld* w, const RbBodyDesc* d) {
    if (!GROW(w->b, w->cb, w->nb + 1)) return -1;
    RbBody* b = &w->b[w->nb];
    memset(b, 0, sizeof *b);
    b->kind = d->kind;
    b->shape = d->shape;
    b->xf = d->xf;
    b->xf.q = rbq_norm(b->xf.q);
    b->xf0 = b->xf;
    b->kin_from = b->kin_to = b->xf;
    b->v = d->kind == RBB_DYNAMIC ? d->v : v3(0, 0, 0);
    b->w = d->kind == RBB_DYNAMIC ? d->w : v3(0, 0, 0);
    b->friction = d->friction;
    b->restitution = d->restitution;
    b->lin_damping = d->lin_damping;
    b->ang_damping = d->ang_damping;
    b->mask = d->collision_mask;
    b->can_sleep = d->can_sleep;
    b->asleep = d->start_asleep && d->kind == RBB_DYNAMIC;
    b->sleep_lin = d->sleep_lin;
    b->sleep_ang = d->sleep_ang;
    b->sleep_time = d->sleep_time > 0.0f ? d->sleep_time : 0.5f;
    b->bullet = d->bullet;
    b->user = d->user;
    b->island = -1;
    b->solver = -1;
    b->enabled = true;
    b->ext = d->shape ? shape_ext(d->shape) : 0.0f;
    w->nb++;
    rb_body_set_mass(w, w->nb - 1, d->mass);
    return w->nb - 1;
}

void rb_body_set_mass(RbWorld* w, int i, float mass) {
    RbBody* b = &w->b[i];
    if (b->kind == RBB_DYNAMIC && mass > 0.0f && b->shape) {
        b->inv_mass = 1.0f / mass;
        vec3 in = v3_scale(b->shape->inertia, mass);
        b->inv_inertia = v3(in.x > 1e-12f ? 1.0f / in.x : 0.0f, in.y > 1e-12f ? 1.0f / in.y : 0.0f, in.z > 1e-12f ? 1.0f / in.z : 0.0f);
    } else {
        b->inv_mass = 0.0f;
        b->inv_inertia = v3(0, 0, 0);
    }
    body_update_inertia(b);
}

RbBody* rb_body(RbWorld* w, int i) { return i >= 0 && i < w->nb ? &w->b[i] : NULL; }
int rb_body_count(const RbWorld* w) { return w->nb; }

void rb_body_set_pose(RbWorld* w, int i, rbx xf) {
    if (i < 0 || i >= w->nb) return;
    RbBody* b = &w->b[i];
    b->xf = b->xf0 = xf;
    body_update_inertia(b);
}

void rb_body_wake(RbWorld* w, int i) {
    if (i < 0 || i >= w->nb) return;
    w->b[i].asleep = false;
    w->b[i].sleep_timer = 0.0f;
}

void rb_body_set_kinematic_target(RbWorld* w, int i, rbx to) {
    if (i < 0 || i >= w->nb) return;
    RbBody* b = &w->b[i];
    b->kin_from = b->xf;
    b->kin_to = to;
    b->kin_to.q = rbq_norm(to.q);
}

int rb_joint_add(RbWorld* w, const RbJointDesc* d) {
    if (!GROW(w->j, w->cj, w->nj + 1)) return -1;
    RbJoint* j = &w->j[w->nj];
    memset(j, 0, sizeof *j);
    j->d = *d;
    j->enabled = true;
    w->nocoll_dirty = true;
    return w->nj++;
}

RbJoint* rb_joint(RbWorld* w, int i) { return i >= 0 && i < w->nj ? &w->j[i] : NULL; }
int rb_joint_count(const RbWorld* w) { return w->nj; }
int rb_world_contact_events(const RbWorld* w, const RbEventContact** out) {
    *out = w->evc;
    return w->nevc;
}
int rb_world_break_events(const RbWorld* w, const RbEventBreak** out) {
    *out = w->evb;
    return w->nevb;
}
const RbStats* rb_world_stats(const RbWorld* w) { return &w->stats; }
int rb_world_contacts(const RbWorld* w, const RbContact** out) {
    *out = w->c;
    return w->nc;
}
void rb_world_reset_contacts(RbWorld* w) { w->nc = 0; }

size_t rb_world_memory(const RbWorld* w) {
    size_t m = sizeof *w;
    m += (size_t)w->cb * sizeof(RbBody) + (size_t)w->cj * sizeof(RbJoint) + (size_t)(w->cc + w->cc2) * sizeof(RbContact);
    m += (size_t)w->cpairs * 8 + (size_t)w->csort * 16 + (size_t)w->csb * sizeof(SState) + (size_t)w->csk * sizeof(SConst);
    m += (size_t)w->csc * sizeof(SContact) + (size_t)w->csp * sizeof(SPoint) + (size_t)w->ccbits * 8 + (size_t)w->cuf * 5;
    for (int i = 0; i < MAX_BUFS; i++) m += (size_t)w->bufs[i].cap * 8;
    return m;
}

// --- Sorting ---------------------------------------------------------------------------------------------------------
static uint32_t float_key(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return (u & 0x80000000u) ? ~u : (u | 0x80000000u);
}

// Stable LSD radix sort of (keys, idx), n items, 4 passes of 8 bits (trivial passes skipped).
static void radix32(uint32_t* k, int* v, uint32_t* k2, int* v2, int n) {
    for (int pass = 0; pass < 4; pass++) {
        int sh = pass * 8, cnt[256] = { 0 };
        for (int i = 0; i < n; i++) cnt[(k[i] >> sh) & 255]++;
        bool trivial = false;
        for (int d = 0; d < 256; d++) trivial |= cnt[d] == n;
        if (trivial) continue;
        int sum = 0;
        for (int d = 0; d < 256; d++) {
            int c = cnt[d];
            cnt[d] = sum;
            sum += c;
        }
        for (int i = 0; i < n; i++) {
            int o = cnt[(k[i] >> sh) & 255]++;
            k2[o] = k[i];
            v2[o] = v[i];
        }
        memcpy(k, k2, sizeof(uint32_t) * (size_t)n);
        memcpy(v, v2, sizeof(int) * (size_t)n);
    }
}

static void radix64(uint64_t* k, uint64_t* tmp, int n) {
    for (int pass = 0; pass < 8; pass++) {
        int sh = pass * 8, cnt[256] = { 0 };
        for (int i = 0; i < n; i++) cnt[(k[i] >> sh) & 255]++;
        bool trivial = false;
        for (int d = 0; d < 256; d++) trivial |= cnt[d] == n;
        if (trivial) continue;
        int sum = 0;
        for (int d = 0; d < 256; d++) {
            int c = cnt[d];
            cnt[d] = sum;
            sum += c;
        }
        for (int i = 0; i < n; i++) tmp[cnt[(k[i] >> sh) & 255]++] = k[i];
        memcpy(k, tmp, sizeof(uint64_t) * (size_t)n);
    }
}

static int find_contact(const RbContact* c, int n, uint64_t key) {
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int m = (lo + hi) >> 1;
        if (c[m].key == key) return m;
        if (c[m].key < key) lo = m + 1;
        else hi = m - 1;
    }
    return -1;
}

static int cmp_u64(const void* a, const void* b) {
    uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b;
    return x < y ? -1 : x > y;
}

static void rebuild_nocoll(RbWorld* w) {
    w->nnocoll = 0;
    for (int i = 0; i < w->nj; i++) {
        const RbJoint* j = &w->j[i];
        if (j->d.collide || j->broken || !j->enabled || j->d.a < 0 || j->d.b < 0 || j->d.a == j->d.b) continue;
        if (!GROW(w->nocoll, w->cnocoll, w->nnocoll + 1)) break;
        int a = j->d.a < j->d.b ? j->d.a : j->d.b, b = j->d.a < j->d.b ? j->d.b : j->d.a;
        w->nocoll[w->nnocoll++] = (uint64_t)a << 32 | (uint64_t)b;
    }
    qsort(w->nocoll, (size_t)w->nnocoll, 8, cmp_u64);
    w->nocoll_dirty = false;
}

static bool is_nocoll(const RbWorld* w, uint64_t key) {
    int lo = 0, hi = w->nnocoll - 1;
    while (lo <= hi) {
        int m = (lo + hi) >> 1;
        if (w->nocoll[m] == key) return true;
        if (w->nocoll[m] < key) lo = m + 1;
        else hi = m - 1;
    }
    return false;
}

// --- Broadphase --------------------------------------------------------------------------------------------------------
static bool body_moving(const RbBody* b) {
    return b->enabled && ((b->kind == RBB_DYNAMIC && !b->asleep) || b->kind == RBB_KINEMATIC);
}

static float body_motion(const RbBody* b, float dt) {
    if (!body_moving(b)) return 0.0f;
    vec3 e = v3_scale(v3_sub(b->shape->hi, b->shape->lo), 0.5f);
    return (v3_len(b->v) + v3_len(b->w) * v3_len(e)) * dt;
}

typedef struct BoundsCtx {
    RbWorld* w;
    float dt, spec, g;
} BoundsCtx;

static void bounds_job(void* arg, int blk) {
    BoundsCtx* x = arg;
    RbWorld* w = x->w;
    int i0 = blk * 256, i1 = i0 + 256 < w->nb ? i0 + 256 : w->nb;
    for (int i = i0; i < i1; i++) {
        RbBody* b = &w->b[i];
        if (!b->enabled || !b->shape) continue;
        const RbShape* s = b->shape;
        vec3 c = v3_scale(v3_add(s->lo, s->hi), 0.5f), e = v3_scale(v3_sub(s->hi, s->lo), 0.5f);
        rbm3 r = rbm3_from_q(b->xf.q);
        vec3 wc = rbx_point(b->xf, c);
        vec3 we = v3(fabsf(r.m[0][0]) * e.x + fabsf(r.m[0][1]) * e.y + fabsf(r.m[0][2]) * e.z,
                     fabsf(r.m[1][0]) * e.x + fabsf(r.m[1][1]) * e.y + fabsf(r.m[1][2]) * e.z,
                     fabsf(r.m[2][0]) * e.x + fabsf(r.m[2][1]) * e.y + fabsf(r.m[2][2]) * e.z);
        float g = x->spec + body_motion(b, x->dt);
        if (b->kind == RBB_DYNAMIC && !b->asleep) g += x->g * x->dt * x->dt;
        we = v3_add(we, v3(g, g, g));
        b->lo = v3_sub(wc, we);
        b->hi = v3_add(wc, we);
    }
}

typedef struct ScanCtx {
    RbWorld* w;
    int n, per;
} ScanCtx;

static void scan_job(void* arg, int chunk) {
    ScanCtx* x = arg;
    RbWorld* w = x->w;
    PairBuf* buf = &w->bufs[chunk];
    buf->n = 0;
    int i0 = chunk * x->per, i1 = i0 + x->per < x->n ? i0 + x->per : x->n;
    for (int s = i0; s < i1; s++) {
        int ia = w->idx[s];
        const RbBody* a = &w->b[ia];
        bool dyn_a = a->kind == RBB_DYNAMIC;
        for (int t = s + 1; t < x->n; t++) {
            int ib = w->idx[t];
            const RbBody* b = &w->b[ib];
            if (b->lo.x > a->hi.x) break;
            if (b->lo.y > a->hi.y || b->hi.y < a->lo.y || b->lo.z > a->hi.z || b->hi.z < a->lo.z) continue;
            if (!dyn_a && b->kind != RBB_DYNAMIC) continue; // a dynamic body (awake or asleep) and anything
            if (!(a->mask & b->mask)) continue;
            uint64_t key = ia < ib ? ((uint64_t)ia << 32 | (uint64_t)ib) : ((uint64_t)ib << 32 | (uint64_t)ia);
            if (w->nnocoll && is_nocoll(w, key)) continue;
            if (buf->n == buf->cap) {
                int cap = buf->cap ? buf->cap * 2 : 256;
                uint64_t* np = realloc(buf->p, 8 * (size_t)cap);
                if (!np) return;
                buf->p = np;
                buf->cap = cap;
            }
            buf->p[buf->n++] = key;
        }
    }
}

static void broadphase(RbWorld* w) {
    double t0 = tl_time_seconds();
    BoundsCtx bx = { w, w->step_dt, w->set->speculative, v3_len(w->gravity) };
    int nblk = (w->nb + 255) / 256;
    if (w->set->parallel && w->nb > 512) rb_par(w, nblk, bounds_job, &bx);
    else
        for (int k = 0; k < nblk; k++) bounds_job(&bx, k);
    if (w->nb > w->csort) {
        int cap = w->nb * 2;
        uint32_t* k1 = realloc(w->keys, sizeof(uint32_t) * (size_t)cap);
        if (k1) w->keys = k1;
        int* i1 = realloc(w->idx, sizeof(int) * (size_t)cap);
        if (i1) w->idx = i1;
        uint32_t* k2 = realloc(w->keys2, sizeof(uint32_t) * (size_t)cap);
        if (k2) w->keys2 = k2;
        int* i2 = realloc(w->idx2, sizeof(int) * (size_t)cap);
        if (i2) w->idx2 = i2;
        if (!k1 || !i1 || !k2 || !i2) return;
        w->csort = cap;
    }
    int n = 0;
    for (int i = 0; i < w->nb; i++) {
        if (!w->b[i].enabled || !w->b[i].shape) continue;
        w->keys[n] = float_key(w->b[i].lo.x);
        w->idx[n++] = i;
    }
    radix32(w->keys, w->idx, w->keys2, w->idx2, n);
    int nchunks = 1;
    if (w->set->parallel && n > 4096) nchunks = tl_pool_threads() * 4;
    if (nchunks > MAX_BUFS) nchunks = MAX_BUFS;
    ScanCtx sx = { w, n, (n + nchunks - 1) / nchunks };
    if (nchunks > 1) rb_par(w, nchunks, scan_job, &sx);
    else scan_job(&sx, 0);
    int total = 0;
    for (int k = 0; k < nchunks; k++) total += w->bufs[k].n;
    if (!GROW(w->pairs, w->cpairs, 2 * total + 1)) return;
    w->npairs = 0;
    for (int k = 0; k < nchunks; k++) {
        memcpy(w->pairs + w->npairs, w->bufs[k].p, 8 * (size_t)w->bufs[k].n);
        w->npairs += w->bufs[k].n;
    }
    radix64(w->pairs, w->pairs + w->npairs, w->npairs);
    w->stats.ms_broad += (tl_time_seconds() - t0) * 1000.0;
}

// --- Narrowphase -----------------------------------------------------------------------------------------------------
static float pair_margin(const RbWorld* w, const RbBody* a, const RbBody* b) {
    float m = w->set->speculative + body_motion(a, w->step_dt) + body_motion(b, w->step_dt);
    float g = v3_len(w->gravity) * w->step_dt * w->step_dt;
    if (a->kind == RBB_DYNAMIC && !a->asleep) m += g;
    if (b->kind == RBB_DYNAMIC && !b->asleep) m += g;
    float cap = 4.0f * rb_maxf(a->ext, b->ext) + 1.0f; // the whole closing distance of a step (thin fast parts too)
    return m < cap ? m : cap;
}

static void narrow_one(RbWorld* w, int k) {
    uint64_t key = w->pairs[k];
    int ia = (int)(key >> 32), ib = (int)(key & 0xffffffffu);
    const RbBody* a = &w->b[ia];
    const RbBody* b = &w->b[ib];
    RbContact* c = &w->c2[k];
    int old = find_contact(w->c, w->nc, key);
    const RbContact* oc = old >= 0 && w->c[old].count ? &w->c[old] : NULL;
    if (!body_moving(a) && !body_moving(b)) {
        // Nothing moved (asleep against asleep or static): the old contact stands
        if (oc) {
            *c = *oc;
            c->fresh = false;
            c->first_speed = 0.0f;
        } else {
            c->key = key;
            c->a = ia;
            c->b = ib;
            c->count = 0;
        }
        return;
    }
    c->key = key;
    c->a = ia;
    c->b = ib;
    c->count = 0;
    c->fresh = false;
    c->first_speed = 0.0f;
    RbManifoldOut mo;
    int n = rb_collide(a->shape, a->xf, b->shape, b->xf, pair_margin(w, a, b), &mo);
    if (n == 0) return;
    c->friction = a->friction * b->friction; // Bullet's combination
    c->restitution = a->restitution * b->restitution;
    c->fresh = oc == NULL;
    for (int i = 0; i < n; i++) {
        RbCPoint* p = &c->p[i];
        vec3 mid = v3_scale(v3_add(mo.p[i].pa, mo.p[i].pb), 0.5f);
        p->ra = v3_sub(mid, a->xf.p);
        p->rb = v3_sub(mid, b->xf.p);
        p->la = rbq_irot(a->xf.q, p->ra);
        p->n = mo.p[i].n;
        p->adjusted_sep = mo.p[i].sep - v3_dot(v3_sub(p->rb, p->ra), p->n);
        p->id = mo.p[i].id;
        p->ni = 0.0f;
        p->tw = v3(0, 0, 0);
        p->total_ni = 0.0f;
        if (!oc) continue;
        // Warm start: the old point with the same feature, else the nearest within 2 cm
        int best = -1;
        for (int q = 0; q < oc->count; q++)
            if (oc->p[q].id == p->id) best = q;
        if (best < 0) {
            float bd = 0.02f * 0.02f;
            for (int q = 0; q < oc->count; q++) {
                float d = rb_len2(v3_sub(oc->p[q].la, p->la));
                if (d < bd) bd = d, best = q;
            }
        }
        if (best >= 0) {
            p->ni = oc->p[best].ni;
            vec3 tw = oc->p[best].tw;
            p->tw = v3_sub(tw, v3_scale(p->n, v3_dot(tw, p->n))); // onto the new tangent plane
        }
    }
    c->count = (uint8_t)n;
}

typedef struct NarrowCtx {
    RbWorld* w;
} NarrowCtx;

static void narrow_job(void* arg, int blk) {
    NarrowCtx* x = arg;
    int k0 = blk * 64, k1 = k0 + 64 < x->w->npairs ? k0 + 64 : x->w->npairs;
    for (int k = k0; k < k1; k++) narrow_one(x->w, k);
}

static void narrowphase(RbWorld* w) {
    double t0 = tl_time_seconds();
    if (!GROW(w->c2, w->cc2, w->npairs + 1)) return;
    NarrowCtx nx = { w };
    int nblk = (w->npairs + 63) / 64;
    if (w->set->parallel && w->npairs > 256) rb_par(w, nblk, narrow_job, &nx);
    else
        for (int k = 0; k < nblk; k++) narrow_job(&nx, k);
    RbContact* t = w->c;
    int tc = w->cc;
    w->c = w->c2;
    w->cc = w->cc2;
    w->c2 = t;
    w->cc2 = tc;
    w->nc = w->npairs;
    w->stats.ms_narrow += (tl_time_seconds() - t0) * 1000.0;
}

// --- Islands ---------------------------------------------------------------------------------------------------------
static int uf_find(int* p, int i) {
    while (p[i] != i) {
        p[i] = p[p[i]];
        i = p[i];
    }
    return i;
}

static void uf_union(int* p, int a, int b) {
    a = uf_find(p, a);
    b = uf_find(p, b);
    if (a == b) return;
    if (a < b) p[b] = a;
    else p[a] = b;
}

static bool joint_live(const RbWorld* w, const RbJoint* j) {
    if (!j->enabled || j->broken) return false;
    if (j->d.a >= 0 && !w->b[j->d.a].enabled) return false;
    if (j->d.b >= 0 && !w->b[j->d.b].enabled) return false;
    return true;
}

static bool is_dyn(const RbWorld* w, int i) { return i >= 0 && w->b[i].enabled && w->b[i].kind == RBB_DYNAMIC; }

static bool kin_moving(const RbBody* b) { return b->kind == RBB_KINEMATIC && (rb_len2(b->v) > 1e-10f || rb_len2(b->w) > 1e-10f); }

// Unions of the dynamic bodies through contacts and joints; wakes islands that hold an awake body.
static void islands_wake(RbWorld* w) {
    if (!GROW(w->uf, w->cuf, w->nb + 1) || !GROW(w->island_flags, w->cflags, w->nb + 1)) return;
    for (int i = 0; i < w->nb; i++) {
        w->uf[i] = i;
        w->island_flags[i] = 0;
    }
    for (int i = 0; i < w->nc; i++) {
        const RbContact* c = &w->c[i];
        if (!c->count) continue;
        bool da = is_dyn(w, c->a), db = is_dyn(w, c->b);
        if (da && db) uf_union(w->uf, c->a, c->b);
        // A moving kinematic body wakes what it touches
        if (da && kin_moving(&w->b[c->b])) w->b[c->a].asleep = false, w->b[c->a].sleep_timer = 0.0f;
        if (db && kin_moving(&w->b[c->a])) w->b[c->b].asleep = false, w->b[c->b].sleep_timer = 0.0f;
    }
    for (int i = 0; i < w->nj; i++) {
        const RbJoint* j = &w->j[i];
        if (joint_live(w, j) && is_dyn(w, j->d.a) && is_dyn(w, j->d.b)) uf_union(w->uf, j->d.a, j->d.b);
    }
    for (int i = 0; i < w->nb; i++)
        if (is_dyn(w, i) && !w->b[i].asleep) w->island_flags[uf_find(w->uf, i)] = 1;
    int islands = 0;
    for (int i = 0; i < w->nb; i++) {
        if (!is_dyn(w, i)) continue;
        int r = uf_find(w->uf, i);
        if (r == i) islands++;
        w->b[i].island = r;
        if (w->island_flags[r] && w->b[i].asleep) {
            w->b[i].asleep = false;
            w->b[i].sleep_timer = 0.0f;
        }
    }
    w->stats.islands = islands;
}

// After the step: islands whose bodies all rested long enough fall asleep.
static void islands_sleep(RbWorld* w, float dt) {
    for (int i = 0; i < w->nb; i++) {
        RbBody* b = &w->b[i];
        if (!is_dyn(w, i)) continue;
        w->island_flags[i] = 1; // ready (as a root)
        if (b->asleep) continue;
        if (b->can_sleep && v3_len(b->v) < b->sleep_lin && v3_len(b->w) < b->sleep_ang) b->sleep_timer += dt;
        else b->sleep_timer = 0.0f;
    }
    for (int i = 0; i < w->nb; i++) {
        const RbBody* b = &w->b[i];
        if (!is_dyn(w, i) || b->asleep) continue;
        if (!(b->can_sleep && b->sleep_timer >= b->sleep_time)) w->island_flags[uf_find(w->uf, i)] = 0;
    }
    // A joint to a moving kinematic body keeps its island awake
    for (int i = 0; i < w->nj; i++) {
        const RbJoint* j = &w->j[i];
        if (!joint_live(w, j)) continue;
        if (j->d.a >= 0 && kin_moving(&w->b[j->d.a]) && is_dyn(w, j->d.b)) w->island_flags[uf_find(w->uf, j->d.b)] = 0;
        if (j->d.b >= 0 && kin_moving(&w->b[j->d.b]) && is_dyn(w, j->d.a)) w->island_flags[uf_find(w->uf, j->d.a)] = 0;
    }
    int awake = 0;
    for (int i = 0; i < w->nb; i++) {
        RbBody* b = &w->b[i];
        if (!is_dyn(w, i) || b->asleep) continue;
        if (w->island_flags[uf_find(w->uf, i)]) {
            b->asleep = true;
            b->v = b->w = v3(0, 0, 0);
        } else {
            awake++;
        }
    }
    w->stats.awake = awake;
}

// --- Solver bodies -------------------------------------------------------------------------------------------------------
static Soft make_soft(float hertz, float zeta, float h) {
    Soft s = { 0.0f, 1.0f, 0.0f };
    if (hertz <= 0.0f) return s;
    float omega = 2.0f * TL_PI * hertz;
    float a1 = 2.0f * zeta + h * omega, a2 = h * omega * a1, a3 = 1.0f / (1.0f + a2);
    s.bias_rate = omega / a1;
    s.mass_scale = a2 * a3;
    s.impulse_scale = a3;
    return s;
}

static void build_solver(RbWorld* w) {
    int n = 0;
    for (int i = 0; i < w->nb; i++) {
        RbBody* b = &w->b[i];
        b->solver = -1;
        b->xf0 = b->xf;
        if (body_moving(b)) n++;
    }
    if (!GROW(w->ss, w->csb, n + 1) || !GROW(w->sk, w->csk, n + 1)) return;
    w->nsb = 0;
    for (int i = 0; i < w->nb; i++) {
        RbBody* b = &w->b[i];
        if (!body_moving(b)) continue;
        SState* s = &w->ss[w->nsb];
        SConst* k = &w->sk[w->nsb];
        memset(s, 0, sizeof *s);
        s->v = b->v;
        s->w = b->w;
        s->dq = rbq_identity();
        k->p0 = b->xf.p;
        k->q0 = b->xf.q;
        k->dyn = b->kind == RBB_DYNAMIC;
        k->im = k->dyn ? b->inv_mass : 0.0f;
        k->ii = rbsym_rotate_diag(b->xf.q, k->dyn ? b->inv_inertia : v3(0, 0, 0));
        k->body = i;
        b->solver = w->nsb++;
    }
}

// --- Contact constraints -----------------------------------------------------------------------------------------------
// Colours: no two constraints of a colour share a dynamic body (bit c of cbits[body]); the static, kinematic and
// sleeping ones do not count. Contacts are coloured first, then the joints, each with its own colour lists.
static int pick_colour(RbWorld* w, int sa, int sb) {
    bool da = sa >= 0 && w->sk[sa].dyn, db = sb >= 0 && w->sk[sb].dyn;
    if (!da && !db) return -1;
    uint64_t used = (da ? w->cbits[sa] : 0) | (db ? w->cbits[sb] : 0);
    if (!~used) return RB_COLORS; // overflow: solved serially after the colours
    int c = 0;
    uint64_t f = ~used;
    while (!(f & 1ull)) {
        f >>= 1;
        c++;
    }
    if (da) w->cbits[sa] |= 1ull << c;
    if (db) w->cbits[sb] |= 1ull << c;
    return c;
}

typedef struct PrepCtx {
    RbWorld* w;
} PrepCtx;

// Solver contact k (in colour order) from its persistent contact.
static void prep_job(void* arg, int blk) {
    PrepCtx* x = arg;
    RbWorld* w = x->w;
    int k0 = blk * 128, k1 = k0 + 128 < w->nsc ? k0 + 128 : w->nsc;
    for (int k = k0; k < k1; k++) {
        SContact* s = &w->sc[k];
        RbContact* c = &w->c[s->contact];
        const SConst* A = s->sa >= 0 ? &w->sk[s->sa] : &g_still_const;
        const SConst* B = s->sb >= 0 ? &w->sk[s->sb] : &g_still_const;
        const SState* As = s->sa >= 0 ? &w->ss[s->sa] : &g_still_state;
        const SState* Bs = s->sb >= 0 ? &w->ss[s->sb] : &g_still_state;
        float m = A->im + B->im, max_rel = 0.0f;
        for (int i = 0; i < s->count; i++) {
            const RbCPoint* cp = &c->p[i];
            SPoint* p = &w->sp[s->first + i];
            p->ra = cp->ra;
            p->rb = cp->rb;
            p->n = cp->n;
            p->adj = cp->adjusted_sep;
            vec3 t2;
            rb_basis(p->n, &p->t1, &t2);
            vec3 dirs[3] = { p->n, p->t1, t2 };
            float km[3];
            for (int d = 0; d < 3; d++) {
                vec3 rna = v3_cross(p->ra, dirs[d]), rnb = v3_cross(p->rb, dirs[d]);
                float kk = m + v3_dot(rna, rbsym_mul(&A->ii, rna)) + v3_dot(rnb, rbsym_mul(&B->ii, rnb));
                km[d] = kk > 0.0f ? 1.0f / kk : 0.0f;
            }
            p->nm = km[0];
            p->tm1 = km[1];
            p->tm2 = km[2];
            p->ni = cp->ni;
            p->ti1 = v3_dot(cp->tw, p->t1);
            p->ti2 = v3_dot(cp->tw, t2);
            p->max_ni = 0.0f;
            p->total = 0.0f;
            vec3 dv = v3_sub(v3_add(Bs->v, v3_cross(Bs->w, p->rb)), v3_add(As->v, v3_cross(As->w, p->ra)));
            p->rel = v3_dot(dv, p->n);
            max_rel = rb_maxf(max_rel, -p->rel);
        }
        if (c->fresh) c->first_speed = rb_maxf(c->first_speed, max_rel);
    }
}

// Impulse P on B at rb and -P on A at ra.
static inline void cimp(SState* A, const SConst* Ak, SState* B, const SConst* Bk, vec3 ra, vec3 rb, vec3 P) {
    if (Ak->dyn) {
        A->v = v3_sub(A->v, v3_scale(P, Ak->im));
        A->w = v3_sub(A->w, rbsym_mul(&Ak->ii, v3_cross(ra, P)));
    }
    if (Bk->dyn) {
        B->v = v3_add(B->v, v3_scale(P, Bk->im));
        B->w = v3_add(B->w, rbsym_mul(&Bk->ii, v3_cross(rb, P)));
    }
}
#define cpush(A, Ak, B, Bk, ra, rb, dir, l) cimp(A, Ak, B, Bk, ra, rb, v3_scale(dir, l))

static inline vec3 rel_vel(const SState* A, const SState* B, vec3 ra, vec3 rb) {
    return v3_sub(v3_add(B->v, v3_cross(B->w, rb)), v3_add(A->v, v3_cross(A->w, ra)));
}

enum { ST_WARM = 0, ST_SOLVE, ST_RELAX, ST_RESTITUTION };

// The velocities of both bodies stay in locals over the contact (written back once): the compiler can not keep
// them in registers through the pointers.
typedef struct Vel {
    vec3 v, w;
} Vel;

static inline vec3 vrel(const Vel* a, const Vel* b, vec3 ra, vec3 rb) {
    return v3_sub(v3_add(b->v, v3_cross(b->w, rb)), v3_add(a->v, v3_cross(a->w, ra)));
}

static inline void vimp(Vel* a, const SConst* ak, Vel* b, const SConst* bk, vec3 ra, vec3 rb, vec3 P) {
    a->v = v3_sub(a->v, v3_scale(P, ak->im));
    a->w = v3_sub(a->w, rbsym_mul(&ak->ii, v3_cross(ra, P)));
    b->v = v3_add(b->v, v3_scale(P, bk->im));
    b->w = v3_add(b->w, rbsym_mul(&bk->ii, v3_cross(rb, P)));
}

static void contact_run(RbWorld* w, int k, int stage) {
    SContact* s = &w->sc[k];
    SState* A = s->sa >= 0 ? &w->ss[s->sa] : &g_still_state;
    SState* B = s->sb >= 0 ? &w->ss[s->sb] : &g_still_state;
    const SConst* Ak = s->sa >= 0 ? &w->sk[s->sa] : &g_still_const;
    const SConst* Bk = s->sb >= 0 ? &w->sk[s->sb] : &g_still_const;
    SPoint* pts = &w->sp[s->first];
    int n = s->count;
    Vel a = { A->v, A->w }, b = { B->v, B->w };
    if (stage == ST_WARM) {
        for (int i = 0; i < n; i++) {
            const SPoint* p = &pts[i];
            vec3 t2 = v3_cross(p->n, p->t1);
            vec3 P = v3_add(v3_scale(p->n, p->ni), v3_add(v3_scale(p->t1, p->ti1), v3_scale(t2, p->ti2)));
            vimp(&a, Ak, &b, Bk, p->ra, p->rb, P);
        }
    } else if (stage == ST_RESTITUTION) {
        if (s->e <= 0.0f) return;
        float th = w->set->restitution_threshold;
        for (int i = 0; i < n; i++) {
            SPoint* p = &pts[i];
            if (p->rel > -th || p->max_ni <= 0.0f) continue;
            float vn = v3_dot(vrel(&a, &b, p->ra, p->rb), p->n);
            float imp = -p->nm * (vn + s->e * p->rel);
            float ni = rb_maxf(p->ni + imp, 0.0f);
            imp = ni - p->ni;
            p->ni = ni;
            p->total += imp;
            p->max_ni = rb_maxf(p->max_ni, ni);
            vimp(&a, Ak, &b, Bk, p->ra, p->rb, v3_scale(p->n, imp));
        }
    } else {
        bool use_bias = stage == ST_SOLVE;
        vec3 dpd = v3_sub(B->dp, A->dp);
        rbm3 RA = rbm3_from_q(A->dq), RB = rbm3_from_q(B->dq);
        const Soft* soft = &w->csoft;
        float inv_h = w->inv_h, max_push = w->set->max_push;
        for (int i = 0; i < n; i++) {
            SPoint* p = &pts[i];
            vec3 d = v3_add(dpd, v3_sub(rbm3_mul(&RB, p->rb), rbm3_mul(&RA, p->ra)));
            float sep = v3_dot(d, p->n) + p->adj;
            float bias = 0.0f, ms = 1.0f, is = 0.0f;
            if (sep > 0.0f) {
                bias = sep * inv_h; // speculative
            } else if (use_bias) {
                bias = rb_maxf(soft->bias_rate * sep, -max_push);
                ms = soft->mass_scale;
                is = soft->impulse_scale;
            }
            float vn = v3_dot(vrel(&a, &b, p->ra, p->rb), p->n);
            float imp = -p->nm * ms * (vn + bias) - is * p->ni;
            float ni = rb_maxf(p->ni + imp, 0.0f);
            imp = ni - p->ni;
            p->ni = ni;
            p->max_ni = rb_maxf(p->max_ni, ni);
            if (!use_bias) p->total += ni; // this substep's impulse (warm start and corrections)
            vimp(&a, Ak, &b, Bk, p->ra, p->rb, v3_scale(p->n, imp));
        }
        float mu = s->mu;
        for (int i = 0; i < n; i++) {
            SPoint* p = &pts[i];
            vec3 t2 = v3_cross(p->n, p->t1);
            vec3 dv = vrel(&a, &b, p->ra, p->rb);
            float i1 = p->ti1 - p->tm1 * v3_dot(dv, p->t1), i2 = p->ti2 - p->tm2 * v3_dot(dv, t2);
            float lim = mu * p->ni, l2 = i1 * i1 + i2 * i2;
            if (l2 > lim * lim) {
                float sc = l2 > 1e-30f ? lim / sqrtf(l2) : 0.0f;
                i1 *= sc;
                i2 *= sc;
            }
            float d1 = i1 - p->ti1, d2 = i2 - p->ti2;
            p->ti1 = i1;
            p->ti2 = i2;
            vimp(&a, Ak, &b, Bk, p->ra, p->rb, v3_add(v3_scale(p->t1, d1), v3_scale(t2, d2)));
        }
    }
    if (Ak->dyn) A->v = a.v, A->w = a.w;
    if (Bk->dyn) B->v = b.v, B->w = b.w;
}

// --- Joints ------------------------------------------------------------------------------------------------------------
enum { AXIS_FREE = 0, AXIS_LOCK, AXIS_LIMIT, AXIS_SPRING };

static int axis_mode(const RbJointDesc* d, int a) {
    switch (d->type) {
    case RBJ_FIXED: return AXIS_LOCK;
    case RBJ_POINT: return a < 3 ? AXIS_LOCK : AXIS_FREE;
    case RBJ_HINGE: return a == 5 ? (d->use_limit[5] ? AXIS_LIMIT : AXIS_FREE) : AXIS_LOCK;
    case RBJ_SLIDER: return a == 0 ? (d->use_limit[0] ? AXIS_LIMIT : AXIS_FREE) : AXIS_LOCK;
    case RBJ_PISTON:
        if (a == 0 || a == 3) return d->use_limit[a] ? AXIS_LIMIT : AXIS_FREE;
        return AXIS_LOCK;
    case RBJ_GENERIC:
    case RBJ_GENERIC_SPRING:
        if (d->type == RBJ_GENERIC_SPRING && d->use_spring[a] && !(d->use_limit[a] && d->lo[a] == d->hi[a]))
            return d->use_limit[a] ? AXIS_LIMIT : AXIS_SPRING;
        if (!d->use_limit[a] || d->lo[a] > d->hi[a]) return AXIS_FREE;
        return AXIS_LIMIT;
    case RBJ_MOTOR: return AXIS_FREE;
    }
    return AXIS_FREE;
}

// A joint's body as the rows see it: its state (or a still one), mass, inertia and pose now.
typedef struct JB {
    SState* s;
    float im;
    rbsym ii;
    vec3 p;
    rbq q;
    bool dyn;
} JB;

static JB joint_body(RbWorld* w, int body) {
    JB j;
    memset(&j, 0, sizeof j);
    j.s = &g_still_state;
    j.q = rbq_identity();
    if (body < 0) return j;
    const RbBody* b = &w->b[body];
    if (b->solver < 0) {
        j.p = b->xf.p;
        j.q = b->xf.q;
        return j;
    }
    const SConst* k = &w->sk[b->solver];
    j.s = &w->ss[b->solver];
    j.im = k->im;
    j.ii = k->ii;
    j.dyn = k->dyn;
    j.p = v3_add(k->p0, j.s->dp);
    j.q = rbq_norm(rbq_mul(j.s->dq, k->q0));
    return j;
}

typedef struct JFrame {
    vec3 ra, rb, d;         // anchors from the centres, pb - pa
    vec3 ax[3];             // linear axes (A's frame)
    vec3 ang[3];            // angular rows (dual of the Euler XYZ rate axes)
    float lin[3], euler[3]; // positions
} JFrame;

static void joint_frame(const RbJoint* j, const JB* A, const JB* B, JFrame* f) {
    rbq fa = rbq_mul(A->q, j->d.frame_a.q), fb = rbq_mul(B->q, j->d.frame_b.q);
    f->ra = rbq_rot(A->q, j->d.frame_a.p);
    f->rb = rbq_rot(B->q, j->d.frame_b.p);
    f->d = v3_sub(v3_add(B->p, f->rb), v3_add(A->p, f->ra));
    rbm3 ma = rbm3_from_q(fa), mb = rbm3_from_q(fb);
    for (int i = 0; i < 3; i++) {
        f->ax[i] = rbm3_col(&ma, i);
        f->lin[i] = v3_dot(f->d, f->ax[i]);
    }
    // Bullet's 6DOF angles: the Euler XYZ angles of A's frame relative to B's, R = Rb^T Ra = Rx(x) Ry(y) Rz(z) (its
    // matrixToEulerXYZ reads the matrix transposed). Measured in Blender: a hinge falling about its +Z reaches the upper
    // limit when its angle (B about A) decreases.
    rbm3 mt = rbm3_transpose(&mb), rel = rbm3_mulm(&mt, &ma);
    float sy = rb_clampf(rel.m[0][2], -1.0f, 1.0f);
    f->euler[1] = asinf(sy);
    if (fabsf(sy) < 0.99999f) {
        f->euler[0] = atan2f(-rel.m[1][2], rel.m[2][2]);
        f->euler[2] = atan2f(-rel.m[0][1], rel.m[0][0]);
    } else {
        f->euler[0] = atan2f(rel.m[2][1], rel.m[1][1]);
        f->euler[2] = 0.0f;
    }
    // Rate axes (A relative to B): a0 = B's x, a2 = A's z, a1 = a2 x a0 (Bullet's calculateAngleInfo); the rows are
    // their dual basis, so each row's velocity is the rate of one angle: dot(dual, wA - wB)
    vec3 a0 = rbm3_col(&mb, 0), a2 = rbm3_col(&ma, 2), a1 = v3_norm(v3_cross(a2, a0));
    if (v3_dot(a1, a1) < 0.5f) a1 = rbm3_col(&mb, 1);
    vec3 c12 = v3_cross(a1, a2), c20 = v3_cross(a2, a0), c01 = v3_cross(a0, a1);
    float det = v3_dot(a0, c12);
    if (fabsf(det) < 1e-3f) det = det < 0.0f ? -1e-3f : 1e-3f;
    f->ang[0] = v3_scale(c12, 1.0f / det);
    f->ang[1] = v3_scale(c20, 1.0f / det);
    f->ang[2] = v3_scale(c01, 1.0f / det);
}

typedef struct JRow {
    vec3 lin;       // linear direction (B gets +, A gets -)
    vec3 ja, jb;    // angular parts
    float m;        // effective mass
} JRow;

static JRow make_row(const JB* A, const JB* B, const JFrame* f, int axis) {
    JRow r;
    if (axis < 3) {
        vec3 ax = f->ax[axis];
        r.lin = ax;
        r.ja = v3_scale(v3_cross(v3_add(f->ra, f->d), ax), -1.0f);
        r.jb = v3_cross(f->rb, ax);
        float k = A->im + B->im + v3_dot(r.ja, rbsym_mul(&A->ii, r.ja)) + v3_dot(r.jb, rbsym_mul(&B->ii, r.jb));
        r.m = k > 0.0f ? 1.0f / k : 0.0f;
    } else {
        vec3 ax = f->ang[axis - 3]; // the angle's rate is dot(ax, wA - wB)
        r.lin = v3(0, 0, 0);
        r.ja = ax;
        r.jb = v3_scale(ax, -1.0f);
        float k = v3_dot(ax, rbsym_mul(&A->ii, ax)) + v3_dot(ax, rbsym_mul(&B->ii, ax));
        r.m = k > 0.0f ? 1.0f / k : 0.0f;
    }
    return r;
}

static inline float row_vel(const JB* A, const JB* B, const JRow* r) {
    return v3_dot(r->lin, v3_sub(B->s->v, A->s->v)) + v3_dot(r->ja, A->s->w) + v3_dot(r->jb, B->s->w);
}

static inline void row_apply(JB* A, JB* B, const JRow* r, float l) {
    if (A->dyn) {
        A->s->v = v3_sub(A->s->v, v3_scale(r->lin, l * A->im));
        A->s->w = v3_add(A->s->w, rbsym_mul(&A->ii, v3_scale(r->ja, l)));
    }
    if (B->dyn) {
        B->s->v = v3_add(B->s->v, v3_scale(r->lin, l * B->im));
        B->s->w = v3_add(B->s->w, rbsym_mul(&B->ii, v3_scale(r->jb, l)));
    }
}


// --- Interlocked chain links (rigidbody_ops.c): each link's tip (the middle of its end wire, chain_tip_* on its Z)
// stays inside the other's hole, the capsule of radius chain_hole around its centre segment (Z from -chain_st to
// +chain_st). The pulled tip rests at the bottom of the round end (a pulled chain), slides around it (a bend about either
// wire) and along the hole (the links slide into each other), but never past the other's wire: what the collision of
// the thin wires could not hold when the contacts lagged a step (the links came apart and spun). The twist about the
// chain is limited (the wire through the hole stops it) and the bend stays within a cone (the straight sides).
// Rows: lambda[0][1] and [1][1] the two tips, [3][1] the cone, [5][0..1] the twist.
typedef struct CtRow {
    vec3 ax;   // angular rows: the angle's rate is dot(ax, wB - wA)
    JRow lin;  // tip rows: between a point on Y (first) and one on X (second)
    bool on_a; // tip rows: the tip is on A (Y = B)
    float m;   // effective mass (angular)
    float pos; // the angle / the distance
    bool ok;
} CtRow;

static vec3 ch_point(const JB* b, float z) { return v3_add(b->p, rbq_rot(b->q, v3(0, 0, z))); }

// which: 0 A's tip in B's hole, 1 B's tip in A's hole, 2 the cone, 3 the twist
static CtRow ct_row(const RbJoint* j, const JB* A, const JB* B, int which) {
    CtRow r;
    memset(&r, 0, sizeof r);
    if (which < 2) {
        const JB* X = which == 0 ? A : B; // has the tip
        const JB* Y = which == 0 ? B : A; // has the hole
        vec3 p = ch_point(X, which == 0 ? j->d.chain_tip_a : j->d.chain_tip_b);
        vec3 s0 = ch_point(Y, -j->d.chain_st), s1 = ch_point(Y, j->d.chain_st), sd = v3_sub(s1, s0);
        float L2 = v3_dot(sd, sd), t = L2 > 1e-12f ? rb_clampf(v3_dot(v3_sub(p, s0), sd) / L2, 0.0f, 1.0f) : 0.5f;
        vec3 c = v3_add(s0, v3_scale(sd, t)), e = v3_sub(p, c);
        float d = v3_len(e);
        if (d < 1e-7f) return r;
        vec3 n = v3_scale(e, 1.0f / d);
        // the distance's rate: n . (v_X(p) - v_Y(c)); as a row with Y first ("A") and X second ("B")
        r.lin.lin = n;
        r.lin.ja = v3_scale(v3_cross(v3_sub(c, Y->p), n), -1.0f);
        r.lin.jb = v3_cross(v3_sub(p, X->p), n);
        float k = X->im + Y->im + v3_dot(r.lin.ja, rbsym_mul(&Y->ii, r.lin.ja)) + v3_dot(r.lin.jb, rbsym_mul(&X->ii, r.lin.jb));
        r.lin.m = k > 0.0f ? 1.0f / k : 0.0f;
        r.on_a = which == 0;
        r.pos = d;
        r.ok = r.lin.m > 0.0f;
        return r;
    }
    rbq fa = rbq_mul(A->q, j->d.frame_a.q), fb = rbq_mul(B->q, j->d.frame_b.q);
    vec3 za = rbq_rot(fa, v3(0, 0, 1)), zb = rbq_rot(fb, v3(0, 0, 1));
    if (which == 2) { // the bend
        vec3 c = v3_cross(za, zb);
        float s = v3_len(c);
        if (s < 1e-6f) return r;
        r.ax = v3_scale(c, 1.0f / s);
        r.pos = atan2f(s, v3_dot(za, zb));
    } else { // the twist of B relative to A about the mean axis (the swing twist split)
        rbq rel = rbq_mul(rbq_conj(fa), fb);
        float tw = 2.0f * atan2f(rel.z, rel.w);
        if (tw > TL_PI) tw -= 2.0f * TL_PI;
        if (tw < -TL_PI) tw += 2.0f * TL_PI;
        vec3 m = v3_add(za, zb);
        float ml = v3_len(m);
        if (ml < 1e-6f) return r;
        r.ax = v3_scale(m, 1.0f / ml);
        r.pos = tw;
    }
    float k = v3_dot(r.ax, rbsym_mul(&A->ii, r.ax)) + v3_dot(r.ax, rbsym_mul(&B->ii, r.ax));
    r.m = k > 0.0f ? 1.0f / k : 0.0f;
    r.ok = r.m > 0.0f;
    return r;
}

static inline float ct_vel(const JB* A, const JB* B, const CtRow* r) {
    if (r->lin.m > 0.0f) return r->on_a ? row_vel(B, A, &r->lin) : row_vel(A, B, &r->lin);
    return v3_dot(r->ax, v3_sub(B->s->w, A->s->w));
}

static inline void ct_apply(JB* A, JB* B, const CtRow* r, float l) { // l: the impulse along the row's measure
    if (r->lin.m > 0.0f) {
        if (r->on_a) row_apply(B, A, &r->lin, l);
        else row_apply(A, B, &r->lin, l);
        return;
    }
    if (A->dyn) A->s->w = v3_sub(A->s->w, rbsym_mul(&A->ii, v3_scale(r->ax, l)));
    if (B->dyn) B->s->w = v3_add(B->s->w, rbsym_mul(&B->ii, v3_scale(r->ax, l)));
}

static const int CT_SLOT[4] = { 0, 1, 3, 5 };

static void ct_warm(RbJoint* j, JB* A, JB* B) {
    for (int w = 0; w < 4; w++) {
        float l = j->lambda[CT_SLOT[w]][0] - j->lambda[CT_SLOT[w]][1];
        if (l == 0.0f) continue;
        CtRow r = ct_row(j, A, B, w);
        if (r.ok) ct_apply(A, B, &r, l);
    }
}

// The wires grind where they hook: a friction torque on the bodies' relative turn, at most mu times the pull there
// times the wire's radius (a chain at rest settles; without it a catenary kept swaying, the end links whirling)
static void hook_friction(JB* A, JB* B, float pull, float wire) {
    float maxi = 0.4f * pull * wire;
    vec3 dw = v3_sub(B->s->w, A->s->w);
    float dl = v3_len(dw);
    if (!(maxi > 0.0f) || dl < 1e-6f) return;
    CtRow r;
    memset(&r, 0, sizeof r);
    r.ax = v3_scale(dw, 1.0f / dl);
    float k = v3_dot(r.ax, rbsym_mul(&A->ii, r.ax)) + v3_dot(r.ax, rbsym_mul(&B->ii, r.ax));
    if (k > 0.0f) ct_apply(A, B, &r, -rb_minf(dl / k, maxi));
}

// lo <= measure <= hi as one-sided rows, soft like the other limits, speculative before they are reached
static void ct_solve(RbWorld* w, RbJoint* j, JB* A, JB* B, bool use_bias) {
    for (int which = 0; which < 4; which++) {
        int a = CT_SLOT[which];
        CtRow r = ct_row(j, A, B, which);
        if (!r.ok) continue;
        float lo = which == 3 ? j->d.lo[5] : -1e30f;
        float hi = which < 2 ? j->d.chain_hole : (which == 2 ? j->d.hi[3] : j->d.hi[5]);
        for (int side = 0; side < 2; side++) {
            if (side == 0 && lo < -1e29f) continue;
            float C = side == 0 ? r.pos - lo : hi - r.pos;
            float sign = side == 0 ? 1.0f : -1.0f;
            float bias = 0.0f, ms = 1.0f, is = 0.0f;
            if (C > 0.0f) {
                bias = C * w->inv_h;
            } else if (use_bias) {
                bias = w->jsoft.bias_rate * C;
                ms = w->jsoft.mass_scale;
                is = w->jsoft.impulse_scale;
            }
            float m = r.lin.m > 0.0f ? r.lin.m : r.m;
            float old = j->lambda[a][side];
            float imp = -ms * m * (sign * ct_vel(A, B, &r) + bias) - is * old;
            float nl = rb_maxf(old + imp, 0.0f);
            imp = nl - old;
            j->lambda[a][side] = nl;
            ct_apply(A, B, &r, sign * imp);
        }
    }
    hook_friction(A, B, j->lambda[0][1] + j->lambda[1][1], j->d.chain_wire);
}

static void joint_warm(RbWorld* w, RbJoint* j) {
    JB A = joint_body(w, j->d.a), B = joint_body(w, j->d.b);
    JFrame f;
    joint_frame(j, &A, &B, &f);
    int na = j->d.chain ? 0 : 6;
    if (j->d.chain) ct_warm(j, &A, &B);
    for (int a = 0; a < na; a++) {
        float l = j->lambda[a][0] - j->lambda[a][1] + j->spring_lambda[a];
        if (a == 0 || a == 3) l += j->motor_lambda[a == 3];
        if (l == 0.0f) continue;
        JRow r = make_row(&A, &B, &f, a);
        row_apply(&A, &B, &r, l);
    }
}

static void joint_solve(RbWorld* w, RbJoint* j, bool use_bias) {
    JB A = joint_body(w, j->d.a), B = joint_body(w, j->d.b);
    const RbJointDesc* d = &j->d;
    JFrame f;
    joint_frame(j, &A, &B, &f);
    float h = w->h, inv_h = w->inv_h;
    float ref = w->set->ref_dt > 0.0f ? w->set->ref_dt : h;
    if (d->type == RBJ_MOTOR) {
        for (int k = 0; k < 2; k++) {
            if (!(k ? d->motor_ang : d->motor_lin)) continue;
            JRow r = make_row(&A, &B, &f, k ? 3 : 0);
            float target = k ? d->motor_ang_v : d->motor_lin_v;
            float maxi = (k ? d->motor_ang_max : d->motor_lin_max) * (h / ref); // max impulse per reference step
            float imp = -r.m * (row_vel(&A, &B, &r) - target);
            float old = j->motor_lambda[k];
            float nl = rb_clampf(old + imp, -maxi, maxi);
            j->motor_lambda[k] = nl;
            row_apply(&A, &B, &r, nl - old);
        }
    }
    if (d->chain) ct_solve(w, j, &A, &B, use_bias);
    for (int a = 0; a < (d->chain ? 0 : 6); a++) {
        int mode = axis_mode(d, a);
        float pos = a < 3 ? f.lin[a] : f.euler[a - 3];
        bool spring = d->type == RBJ_GENERIC_SPRING && d->use_spring[a] && mode != AXIS_LOCK;
        if (mode == AXIS_FREE && !spring) continue;
        JRow r = make_row(&A, &B, &f, a);
        if (r.m <= 0.0f) continue;
        if (spring) {
            // Spring toward 0 (stiffness k in N/m or N m/rad, damping c): an explicit force once per substep, energy
            // conserving like Bullet's SPRING2 (measured: no decay); stiff ones (h w > 0.5) as a soft constraint
            float k = d->stiffness[a], c = d->damping[a];
            if (d->spring_type == 0) c = (1.0f - rb_clampf(c, 0.0f, 1.0f)) * 2.0f * sqrtf(k * r.m); // old: damping 1 = none
            float omega = sqrtf(rb_maxf(k / r.m, 0.0f));
            if (omega > 0.0f && h * omega <= 0.5f) {
                if (use_bias) {
                    float imp = -(k * pos + c * row_vel(&A, &B, &r)) * h;
                    row_apply(&A, &B, &r, imp);
                }
            } else if (omega > 0.0f) {
                float zeta = c / (2.0f * r.m * omega);
                Soft s = make_soft(omega / (2.0f * TL_PI), zeta, h);
                float imp = -s.mass_scale * r.m * (row_vel(&A, &B, &r) + s.bias_rate * pos) - s.impulse_scale * j->spring_lambda[a];
                j->spring_lambda[a] += imp;
                row_apply(&A, &B, &r, imp);
            }
            if (mode == AXIS_SPRING) continue;
        }
        if (mode == AXIS_LOCK || (mode == AXIS_LIMIT && d->lo[a] == d->hi[a])) {
            float C = pos - (mode == AXIS_LIMIT ? d->lo[a] : 0.0f);
            float bias = 0.0f, ms = 1.0f, is = 0.0f;
            if (use_bias) {
                bias = w->jsoft.bias_rate * C;
                ms = w->jsoft.mass_scale;
                is = w->jsoft.impulse_scale;
            }
            float lam = j->lambda[a][0] - j->lambda[a][1];
            float imp = -ms * r.m * (row_vel(&A, &B, &r) + bias) - is * lam;
            j->lambda[a][0] += imp;
            row_apply(&A, &B, &r, imp);
            continue;
        }
        // Limits: lower (pos >= lo) and upper (pos <= hi) as one-sided rows, speculative when not reached yet
        for (int side = 0; side < 2; side++) {
            float C = side == 0 ? pos - d->lo[a] : d->hi[a] - pos;
            float sign = side == 0 ? 1.0f : -1.0f;
            float bias = 0.0f, ms = 1.0f, is = 0.0f;
            if (C > 0.0f) {
                bias = C * inv_h;
            } else if (use_bias) {
                bias = w->jsoft.bias_rate * C;
                ms = w->jsoft.mass_scale;
                is = w->jsoft.impulse_scale;
            }
            float old = j->lambda[a][side];
            float imp = -ms * r.m * (sign * row_vel(&A, &B, &r) + bias) - is * old;
            float nl = rb_maxf(old + imp, 0.0f);
            imp = nl - old;
            j->lambda[a][side] = nl;
            row_apply(&A, &B, &r, sign * imp);
        }
    }
    if (d->type == RBJ_POINT && d->chain_wire > 0.0f) { // a chain's end pin: the hook's friction too
        float l0 = j->lambda[0][0], l1 = j->lambda[1][0], l2 = j->lambda[2][0];
        hook_friction(&A, &B, sqrtf(l0 * l0 + l1 * l1 + l2 * l2), d->chain_wire);
    }
    // Breaking: the whole impulse each row applied in this substep (warm start included, as Bullet's
    // m_appliedImpulse; with the increments alone a glue under a steady load never broke)
    if (!use_bias)
        for (int a = 0; a < 6; a++) {
            float l = fabsf(j->lambda[a][0] - j->lambda[a][1]);
            if (a == 0 || a == 3) l += fabsf(j->motor_lambda[a == 3]);
            j->step_impulse[a] += l;
        }
}

// --- Stages ------------------------------------------------------------------------------------------------------------
typedef struct StageCtx {
    RbWorld* w;
    int stage, first, count;
    bool joints;
} StageCtx;

static void stage_job(void* arg, int blk) {
    StageCtx* x = arg;
    RbWorld* w = x->w;
    int i0 = blk * PAR_BLOCK, i1 = i0 + PAR_BLOCK < x->count ? i0 + PAR_BLOCK : x->count;
    for (int i = i0; i < i1; i++) {
        if (!x->joints) {
            contact_run(w, x->first + i, x->stage);
        } else {
            RbJoint* j = &w->j[w->jorder[x->first + i]];
            if (x->stage == ST_WARM) joint_warm(w, j);
            else if (x->stage != ST_RESTITUTION) joint_solve(w, j, x->stage == ST_SOLVE);
        }
    }
}

static void run_list(RbWorld* w, int stage, int first, int count, bool joints, bool serial) {
    if (!count) return;
    StageCtx x = { w, stage, first, count, joints };
    int nblk = (count + PAR_BLOCK - 1) / PAR_BLOCK;
    if (!serial && w->set->parallel && count >= PAR_MIN) rb_par(w, nblk, stage_job, &x);
    else
        for (int b = 0; b < nblk; b++) stage_job(&x, b);
}

// --- AVX2 bundles (rb_wide.c) ------------------------------------------------------------------------------------------
// The CPU and the OS have AVX2 (TLENDER_RB_SCALAR forces the scalar contact solver, for comparisons).
static bool cpu_avx2(void) {
    static int known = -1;
    if (known >= 0) return known != 0;
    bool ok = false;
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    int r[4];
    __cpuid(r, 0);
    if (r[0] >= 7) {
        __cpuid(r, 1);
        bool osxsave = (r[2] & (1 << 27)) != 0, avx = (r[2] & (1 << 28)) != 0;
        if (osxsave && avx && (_xgetbv(0) & 6) == 6) {
            __cpuidex(r, 7, 0);
            ok = (r[1] & (1 << 5)) != 0;
        }
    }
#elif defined(__x86_64__) || defined(__i386__)
    __builtin_cpu_init();
    ok = __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
#endif // ARM (Tlender Mobile): the scalar contact solver
    known = ok && !getenv("TLENDER_RB_SCALAR") ? 1 : 0;
    return known != 0;
}

// Bundles of each colour (after build_constraints): the overflow colour stays scalar.
static void wide_layout(RbWorld* w) {
    w->wide = cpu_avx2();
    w->nwb = 0;
    if (!w->wide) return;
    int n = 0;
    for (int c = 0; c < RB_COLORS; c++) {
        w->wstart[c] = n;
        n += (w->cstart[c + 1] - w->cstart[c] + RBW_LANES - 1) / RBW_LANES;
    }
    w->wstart[RB_COLORS] = n;
    if (!GROW(w->wb, w->cwb, n + 1)) {
        w->wide = false;
        return;
    }
    w->nwb = n;
}

#define WIDE_PACK_BLOCK 16

static void pack_job(void* arg, int blk) {
    RbWorld* w = ((PrepCtx*)arg)->w;
    int g0 = blk * WIDE_PACK_BLOCK, g1 = g0 + WIDE_PACK_BLOCK < w->nwb ? g0 + WIDE_PACK_BLOCK : w->nwb;
    int c = 0;
    for (int g = g0; g < g1; g++) {
        while (g >= w->wstart[c + 1]) c++;
        RbWideBundle* b = &w->wb[g];
        memset(b, 0, sizeof *b);
        for (int l = 0; l < RBW_LANES; l++) b->sa[l] = b->sb[l] = -1;
        int k0 = w->cstart[c] + (g - w->wstart[c]) * RBW_LANES;
        int k1 = k0 + RBW_LANES < w->cstart[c + 1] ? k0 + RBW_LANES : w->cstart[c + 1];
        for (int k = k0; k < k1; k++) {
            const SContact* s = &w->sc[k];
            int l = k - k0;
            b->sa[l] = s->sa;
            b->sb[l] = s->sb;
            b->mu[l] = s->mu;
            b->e[l] = s->e;
            b->restitution |= s->e > 0.0f;
            if (s->count > b->npts) b->npts = s->count;
            for (int i = 0; i < s->count && i < RBW_POINTS; i++) {
                const SPoint* p = &w->sp[s->first + i];
                float(*f)[RBW_LANES] = b->p[i];
                f[WF_RAX][l] = p->ra.x, f[WF_RAY][l] = p->ra.y, f[WF_RAZ][l] = p->ra.z;
                f[WF_RBX][l] = p->rb.x, f[WF_RBY][l] = p->rb.y, f[WF_RBZ][l] = p->rb.z;
                f[WF_NX][l] = p->n.x, f[WF_NY][l] = p->n.y, f[WF_NZ][l] = p->n.z;
                f[WF_T1X][l] = p->t1.x, f[WF_T1Y][l] = p->t1.y, f[WF_T1Z][l] = p->t1.z;
                f[WF_ADJ][l] = p->adj, f[WF_NM][l] = p->nm, f[WF_TM1][l] = p->tm1, f[WF_TM2][l] = p->tm2;
                f[WF_NI][l] = p->ni, f[WF_TI1][l] = p->ti1, f[WF_TI2][l] = p->ti2;
                f[WF_MAXNI][l] = p->max_ni, f[WF_REL][l] = p->rel, f[WF_TOTAL][l] = p->total;
            }
        }
    }
}

// The impulses back into the solver points (for store_job).
static void unpack_job(void* arg, int blk) {
    RbWorld* w = ((PrepCtx*)arg)->w;
    int g0 = blk * WIDE_PACK_BLOCK, g1 = g0 + WIDE_PACK_BLOCK < w->nwb ? g0 + WIDE_PACK_BLOCK : w->nwb;
    int c = 0;
    for (int g = g0; g < g1; g++) {
        while (g >= w->wstart[c + 1]) c++;
        const RbWideBundle* b = &w->wb[g];
        int k0 = w->cstart[c] + (g - w->wstart[c]) * RBW_LANES;
        int k1 = k0 + RBW_LANES < w->cstart[c + 1] ? k0 + RBW_LANES : w->cstart[c + 1];
        for (int k = k0; k < k1; k++) {
            const SContact* s = &w->sc[k];
            int l = k - k0;
            for (int i = 0; i < s->count && i < RBW_POINTS; i++) {
                SPoint* p = &w->sp[s->first + i];
                const float(*f)[RBW_LANES] = b->p[i];
                p->ni = f[WF_NI][l], p->ti1 = f[WF_TI1][l], p->ti2 = f[WF_TI2][l];
                p->max_ni = f[WF_MAXNI][l], p->total = f[WF_TOTAL][l];
            }
        }
    }
}

static void wide_jobs(RbWorld* w, void (*fn)(void*, int)) {
    PrepCtx px = { w };
    int nblk = (w->nwb + WIDE_PACK_BLOCK - 1) / WIDE_PACK_BLOCK;
    if (w->set->parallel && w->nwb > 32) rb_par(w, nblk, fn, &px);
    else
        for (int k = 0; k < nblk; k++) fn(&px, k);
}

typedef struct WideStage {
    RbWorld* w;
    int stage, first, count;
} WideStage;

#define WIDE_BLOCK 4

static void wide_job(void* arg, int blk) {
    WideStage* x = arg;
    int g0 = blk * WIDE_BLOCK, n = x->count - g0 < WIDE_BLOCK ? x->count - g0 : WIDE_BLOCK;
    rb_wide_run(&x->w->wctx, &x->w->wb[x->first + g0], n, x->stage);
}

static void run_wide(RbWorld* w, int stage, int first, int count) {
    if (!count) return;
    WideStage x = { w, stage, first, count };
    int nblk = (count + WIDE_BLOCK - 1) / WIDE_BLOCK;
    if (w->set->parallel && count * RBW_LANES >= PAR_MIN) rb_par(w, nblk, wide_job, &x);
    else
        for (int b = 0; b < nblk; b++) wide_job(&x, b);
}

static void run_stage(RbWorld* w, int stage) {
    // Joints first in each colour (Box2D), then the contacts
    for (int c = 0; c <= RB_COLORS; c++) {
        bool ovf = c == RB_COLORS;
        if (stage != ST_RESTITUTION) run_list(w, stage, w->jstart[c], w->jstart[c + 1] - w->jstart[c], true, ovf);
        if (w->wide && !ovf) run_wide(w, stage, w->wstart[c], w->wstart[c + 1] - w->wstart[c]);
        else run_list(w, stage, w->cstart[c], w->cstart[c + 1] - w->cstart[c], false, ovf);
    }
}

typedef struct BodyCtx {
    RbWorld* w;
    int stage;
} BodyCtx;

static void body_job(void* arg, int blk) {
    BodyCtx* x = arg;
    RbWorld* w = x->w;
    int i0 = blk * 256, i1 = i0 + 256 < w->nsb ? i0 + 256 : w->nsb;
    float h = w->h;
    for (int i = i0; i < i1; i++) {
        SState* s = &w->ss[i];
        const SConst* k = &w->sk[i];
        if (x->stage == 0) { // velocities
            if (!k->dyn) continue;
            const RbBody* b = &w->b[k->body];
            vec3 v = v3_add(s->v, v3_scale(v3_add(w->gravity, v3_scale(b->force, k->im)), h));
            vec3 om = v3_add(s->w, v3_scale(rbsym_mul(&k->ii, b->torque), h));
            // Bullet's damping: v *= (1 - d)^h
            float ld = b->lin_damping > 0.0f ? powf(1.0f - rb_clampf(b->lin_damping, 0.0f, 1.0f), h) : 1.0f;
            float ad = b->ang_damping > 0.0f ? powf(1.0f - rb_clampf(b->ang_damping, 0.0f, 1.0f), h) : 1.0f;
            s->v = v3_scale(v, ld);
            s->w = v3_scale(om, ad);
        } else { // positions
            vec3 v = s->v, om = s->w;
            float vl = v3_len(v), max_v = 2000.0f;
            if (vl > max_v) v = v3_scale(v, max_v / vl);
            float wl = v3_len(om), max_w = 0.25f * TL_PI * w->inv_h;
            if (wl > max_w) om = v3_scale(om, max_w / wl);
            s->v = v;
            s->w = om;
            s->dp = v3_add(s->dp, v3_scale(v, h));
            s->dq = rbq_integrate(s->dq, om, h);
        }
    }
}

static void run_bodies(RbWorld* w, int stage) {
    BodyCtx x = { w, stage };
    int nblk = (w->nsb + 255) / 256;
    if (w->set->parallel && w->nsb >= 512) rb_par(w, nblk, body_job, &x);
    else
        for (int k = 0; k < nblk; k++) body_job(&x, k);
}

// Colours the touching contacts and the joints, lays the solver contacts out in colour order.
static void build_constraints(RbWorld* w) {
    if (!GROW(w->cbits, w->ccbits, w->nsb + 1) || !GROW(w->ccol, w->cccol, w->nc + 1)) return;
    memset(w->cbits, 0, sizeof(uint64_t) * (size_t)w->nsb);
    int count[RB_COLORS + 1] = { 0 }, pts[RB_COLORS + 1] = { 0 };
    for (int i = 0; i < w->nc; i++) {
        const RbContact* c = &w->c[i];
        w->ccol[i] = -1;
        if (!c->count) continue;
        int col = pick_colour(w, w->b[c->a].solver, w->b[c->b].solver);
        w->ccol[i] = col;
        if (col < 0) continue;
        count[col]++;
        pts[col] += c->count;
    }
    int nsc = 0, nsp = 0;
    int cfill[RB_COLORS + 1], pfill[RB_COLORS + 1];
    for (int c = 0; c <= RB_COLORS; c++) {
        w->cstart[c] = nsc;
        cfill[c] = nsc;
        pfill[c] = nsp;
        nsc += count[c];
        nsp += pts[c];
    }
    w->cstart[RB_COLORS + 1] = nsc;
    if (!GROW(w->sc, w->csc, nsc + 1) || !GROW(w->sp, w->csp, nsp + 1)) return;
    w->nsc = nsc;
    w->nsp = nsp;
    for (int i = 0; i < w->nc; i++) {
        int col = w->ccol[i];
        if (col < 0) continue;
        const RbContact* c = &w->c[i];
        SContact* s = &w->sc[cfill[col]++];
        s->sa = w->b[c->a].solver;
        s->sb = w->b[c->b].solver;
        s->mu = c->friction;
        s->e = c->restitution;
        s->count = c->count;
        s->first = pfill[col];
        s->contact = i;
        pfill[col] += c->count;
    }
    // Joints in the solve: live, touching a moving dynamic body
    w->njact = 0;
    if (!GROW(w->jact, w->cjact, w->nj + 1) || !GROW(w->jorder, w->cjorder, w->nj + 1)) return;
    int jcount[RB_COLORS + 1] = { 0 };
    for (int i = 0; i < w->nj; i++) {
        RbJoint* j = &w->j[i];
        memset(j->step_impulse, 0, sizeof j->step_impulse);
        if (!joint_live(w, j)) continue;
        int sa = j->d.a >= 0 ? w->b[j->d.a].solver : -1, sb = j->d.b >= 0 ? w->b[j->d.b].solver : -1;
        int col = pick_colour(w, sa, sb);
        if (col < 0) continue;
        w->jact[w->njact++] = i;
        jcount[col]++;
        w->jorder[w->njact - 1] = col; // the colour for now, the order below
    }
    int jfill[RB_COLORS + 1], sum = 0;
    for (int c = 0; c <= RB_COLORS; c++) {
        w->jstart[c] = sum;
        jfill[c] = sum;
        sum += jcount[c];
    }
    w->jstart[RB_COLORS + 1] = sum;
    // jorder held the colours of jact: lay the joints out by colour
    int* tmp = malloc(sizeof(int) * (size_t)(w->njact + 1));
    if (tmp) {
        for (int k = 0; k < w->njact; k++) tmp[jfill[w->jorder[k]]++] = w->jact[k];
        memcpy(w->jorder, tmp, sizeof(int) * (size_t)w->njact);
        free(tmp);
    }
    int used = 0;
    for (int c = 0; c < RB_COLORS; c++) used += count[c] > 0 || jcount[c] > 0;
    w->stats.colors = used;
    w->stats.overflow = count[RB_COLORS] + jcount[RB_COLORS];
}

// After the substeps: impulses back into the persistent contacts (warm start and events).
static void store_job(void* arg, int blk) {
    PrepCtx* x = arg;
    RbWorld* w = x->w;
    int k0 = blk * 128, k1 = k0 + 128 < w->nsc ? k0 + 128 : w->nsc;
    for (int k = k0; k < k1; k++) {
        const SContact* s = &w->sc[k];
        RbContact* c = &w->c[s->contact];
        for (int i = 0; i < s->count; i++) {
            const SPoint* p = &w->sp[s->first + i];
            vec3 t2 = v3_cross(p->n, p->t1);
            c->p[i].ni = p->ni;
            c->p[i].tw = v3_add(v3_scale(p->t1, p->ti1), v3_scale(t2, p->ti2));
            c->p[i].total_ni = p->total;
        }
    }
}

// --- Step ----------------------------------------------------------------------------------------------------------------
static void solve_step(RbWorld* w, const RbSettings* set, float dt) {
    w->step_dt = dt;
    int sub = set->substeps > 0 ? set->substeps : 1;
    w->h = dt / (float)sub;
    w->inv_h = w->h > 0.0f ? 1.0f / w->h : 0.0f;
    w->csoft = make_soft(rb_minf(set->contact_hertz, 0.25f * w->inv_h), set->contact_damping, w->h);
    w->jsoft = make_soft(rb_minf(set->joint_hertz, 0.5f * w->inv_h), set->joint_damping, w->h);
    if (w->nocoll_dirty) rebuild_nocoll(w);
    broadphase(w);
    narrowphase(w);
    double tq0 = tl_time_seconds();
    islands_wake(w);
    double tq1 = tl_time_seconds();
    build_solver(w);
    double tq2 = tl_time_seconds();
    build_constraints(w);
    wide_layout(w);
    double tq3 = tl_time_seconds();
    PrepCtx px = { w };
    int pblk = (w->nsc + 127) / 128;
    if (set->parallel && w->nsc > 256) rb_par(w, pblk, prep_job, &px);
    else
        for (int k = 0; k < pblk; k++) prep_job(&px, k);
    if (w->wide) {
        w->wctx = (RbWideCtx){ w->ss, w->sk, w->csoft, w->inv_h, set->max_push, set->restitution_threshold };
        wide_jobs(w, pack_job);
    }
    double tq4 = tl_time_seconds();
    for (int s = 0; s < sub; s++) {
        run_bodies(w, 0);
        run_stage(w, ST_WARM);
        run_stage(w, ST_SOLVE);
        run_bodies(w, 1);
        run_stage(w, ST_RELAX);
    }
    run_stage(w, ST_RESTITUTION);
    if (w->wide) wide_jobs(w, unpack_job);
    double tq5 = tl_time_seconds();
    if (set->parallel && w->nsc > 256) rb_par(w, pblk, store_job, &px);
    else
        for (int k = 0; k < pblk; k++) store_job(&px, k);
    for (int i = 0; i < w->nsb; i++) {
        const SState* s = &w->ss[i];
        const SConst* k = &w->sk[i];
        RbBody* b = &w->b[k->body];
        b->v = s->v;
        b->w = s->w;
        b->xf.p = v3_add(k->p0, s->dp);
        b->xf.q = rbq_norm(rbq_mul(s->dq, k->q0));
        body_update_inertia(b);
    }
    // Breaking: per row, the impulse per reference step (Bullet's internal step) against the threshold
    float ref = set->ref_dt > 0.0f ? set->ref_dt : dt;
    for (int k = 0; k < w->njact; k++) {
        RbJoint* j = &w->j[w->jact[k]];
        float mx = 0.0f;
        for (int a = 0; a < 6; a++) mx = rb_maxf(mx, j->step_impulse[a] * (ref / dt));
        j->max_break = rb_maxf(j->max_break, mx);
        if (!j->d.breakable || mx < j->d.break_impulse) continue;
        j->broken = true;
        w->nocoll_dirty = true;
        memset(j->lambda, 0, sizeof j->lambda);
        memset(j->spring_lambda, 0, sizeof j->spring_lambda);
        j->motor_lambda[0] = j->motor_lambda[1] = 0.0f;
        JB A = joint_body(w, j->d.a), B = joint_body(w, j->d.b);
        JFrame f;
        joint_frame(j, &A, &B, &f);
        j->break_point = v3_add(A.p, f.ra);
        if (GROW(w->evb, w->cevb, w->nevb + 1)) w->evb[w->nevb++] = (RbEventBreak){ w->jact[k], j->break_point, mx };
    }
    double tq6 = tl_time_seconds();
    islands_sleep(w, dt);
    double tq7 = tl_time_seconds();
    w->stats.ms_part[0] += (tq1 - tq0) * 1000.0;
    w->stats.ms_part[1] += (tq2 - tq1) * 1000.0;
    w->stats.ms_part[2] += (tq4 - tq3) * 1000.0;
    w->stats.ms_part[3] += (tq3 - tq2) * 1000.0;
    w->stats.ms_part[4] += (tq5 - tq4) * 1000.0;
    w->stats.ms_part[5] += (tq6 - tq5) * 1000.0;
    w->stats.ms_part[6] += (tq7 - tq6) * 1000.0;
    w->stats.ms_solve += (tq7 - tq0) * 1000.0;
}

// Frame accumulator of the contact events (sorted by key like the contacts).
typedef struct EvAcc {
    uint64_t key;
    float impulse, speed, best;
    vec3 point, n;
} EvAcc;

static bool anything_moves(const RbWorld* w) {
    for (int i = 0; i < w->nb; i++) {
        const RbBody* b = &w->b[i];
        if (!b->enabled) continue;
        if (b->kind == RBB_DYNAMIC && !b->asleep) return true;
        if (b->kind == RBB_KINEMATIC && (rb_len2(v3_sub(b->kin_to.p, b->xf.p)) > 0.0f || b->kin_to.q.x != b->xf.q.x ||
                                         b->kin_to.q.y != b->xf.q.y || b->kin_to.q.z != b->xf.q.z || b->kin_to.q.w != b->xf.q.w))
            return true;
    }
    return false;
}

static void step_frame(RbWorld* w, const RbSettings* set, float dt) {
    double t0 = tl_time_seconds();
    w->set = set;
    w->gravity = set->gravity;
    w->nevc = w->nevb = 0;
    w->stats.ms_broad = w->stats.ms_narrow = w->stats.ms_solve = 0.0;
    memset(w->stats.ms_part, 0, sizeof w->stats.ms_part);
    for (int i = 0; i < w->nj; i++) w->j[i].max_break = 0.0f;
    if (!anything_moves(w)) { // all asleep and still: the world stands
        w->stats.awake = 0;
        w->stats.ms_total = (tl_time_seconds() - t0) * 1000.0;
        return;
    }
    int steps = set->steps > 0 ? set->steps : 1;
    float h = dt / (float)steps;
    // Kinematic bodies: velocities from their targets over the frame
    for (int i = 0; i < w->nb; i++) {
        RbBody* b = &w->b[i];
        if (b->kind != RBB_KINEMATIC || !b->enabled || dt <= 0.0f) continue;
        b->v = v3_scale(v3_sub(b->kin_to.p, b->xf.p), 1.0f / dt);
        b->w = v3_scale(rbq_log(rbq_mul(b->kin_to.q, rbq_conj(b->xf.q))), 1.0f / dt);
    }
    EvAcc* acc = NULL;
    int nacc = 0;
    for (int s = 0; s < steps; s++) {
        solve_step(w, set, h);
        double te = tl_time_seconds();
        // This step's impulses into the frame's (both lists sorted by key)
        int touching = 0;
        for (int k = 0; k < w->nc; k++) touching += w->c[k].count > 0;
        EvAcc* next = malloc(sizeof(EvAcc) * (size_t)(touching + nacc + 1));
        if (!next) break;
        int i = 0, k = 0, m = 0;
        while (i < nacc || k < w->nc) {
            const RbContact* c = k < w->nc ? &w->c[k] : NULL;
            if (c && !c->count) {
                k++;
                continue;
            }
            if (c && (i >= nacc || c->key <= acc[i].key)) {
                EvAcc a = { c->key, 0.0f, 0.0f, -1.0f, v3(0, 0, 0), v3(0, 0, 1) };
                if (i < nacc && c->key == acc[i].key) a = acc[i++];
                for (int q = 0; q < c->count; q++) {
                    const RbCPoint* p = &c->p[q];
                    a.impulse += p->total_ni;
                    if (p->total_ni > a.best) {
                        a.best = p->total_ni;
                        a.point = v3_add(w->b[c->a].xf0.p, p->ra);
                        a.n = v3_scale(p->n, -1.0f); // from b to a
                    }
                }
                a.speed = rb_maxf(a.speed, c->first_speed);
                if (a.impulse > 0.0f || a.speed > 0.0f) next[m++] = a;
                k++;
            } else {
                next[m++] = acc[i++];
            }
        }
        free(acc);
        acc = next;
        nacc = m;
        w->stats.ms_part[7] += (tl_time_seconds() - te) * 1000.0;
    }
    // Kinematic bodies end exactly on their targets
    for (int i = 0; i < w->nb; i++) {
        RbBody* b = &w->b[i];
        b->force = b->torque = v3(0, 0, 0);
        if (b->kind != RBB_KINEMATIC || !b->enabled) continue;
        b->xf = b->kin_to;
        b->kin_from = b->kin_to;
        body_update_inertia(b);
    }
    w->nevc = 0;
    if (nacc && GROW(w->evc, w->cevc, nacc))
        for (int i = 0; i < nacc; i++) {
            const EvAcc* a = &acc[i];
            w->evc[w->nevc++] = (RbEventContact){ (int)(a->key >> 32), (int)(a->key & 0xffffffffu), a->point, a->n, a->impulse, a->speed };
        }
    free(acc);
    w->stats.bodies = w->nb;
    int touching = 0, pts = 0;
    for (int i = 0; i < w->nc; i++) touching += w->c[i].count > 0, pts += w->c[i].count;
    w->stats.contacts = touching;
    w->stats.points = pts;
    w->stats.joints = w->njact;
    w->stats.ms_total = (tl_time_seconds() - t0) * 1000.0;
}

typedef struct FrameArgs {
    RbWorld* w;
    const RbSettings* set;
    float dt;
} FrameArgs;

static void frame_item(void* arg, int i) {
    (void)i;
    FrameArgs* a = arg;
    Exec* e = &a->w->exec;
    if (tl_atomic_cas(&e->role, 0, 1)) {
        step_frame(a->w, a->set, a->dt);
        tl_atomic_store(&e->done, 1);
    } else {
        exec_help(e);
    }
}

void rb_world_step(RbWorld* w, const RbSettings* set, float dt) {
    Exec* e = &w->exec;
    int threads = tl_pool_threads();
    if (!set->parallel || threads < 2 || w->nb < 256) {
        e->active = false;
        step_frame(w, set, dt);
        return;
    }
    e->active = true;
    e->role = e->done = e->finished = e->ticket = 0;
    e->seq = 0;
    e->helpers = e->helper_blocks = e->driver_blocks = 0;
    FrameArgs a = { w, set, dt };
    tl_parallel_for(threads, frame_item, &a);
    e->active = false;
    w->stats.par_helpers = e->helpers;
    w->stats.par_helper_blocks = e->helper_blocks;
    w->stats.par_driver_blocks = e->driver_blocks;
}

// --- Warm start state ----------------------------------------------------------------------------------------------------
typedef struct WarmHeader {
    uint32_t magic;
    int nc, nj;
} WarmHeader;

#define JOINT_WARM_FLOATS 20 // lambda 12, motor 2, spring 6

size_t rb_world_warm_size(const RbWorld* w) {
    return sizeof(WarmHeader) + (size_t)w->nc * sizeof(RbContact) + (size_t)w->nj * (sizeof(float) * JOINT_WARM_FLOATS + 2);
}

void rb_world_warm_save(const RbWorld* w, void* out) {
    uint8_t* p = out;
    WarmHeader h = { 0x52425742u, w->nc, w->nj };
    memcpy(p, &h, sizeof h);
    p += sizeof h;
    memcpy(p, w->c, (size_t)w->nc * sizeof(RbContact));
    p += (size_t)w->nc * sizeof(RbContact);
    for (int i = 0; i < w->nj; i++) {
        memcpy(p, w->j[i].lambda, sizeof(float) * 12);
        memcpy(p + 48, w->j[i].motor_lambda, sizeof(float) * 2);
        memcpy(p + 56, w->j[i].spring_lambda, sizeof(float) * 6);
        p += sizeof(float) * JOINT_WARM_FLOATS;
        *p++ = (uint8_t)w->j[i].broken;
        *p++ = (uint8_t)w->j[i].enabled;
    }
}

bool rb_world_warm_load(RbWorld* w, const void* in, size_t size) {
    const uint8_t* p = in;
    WarmHeader h;
    if (size < sizeof h) return false;
    memcpy(&h, p, sizeof h);
    if (h.magic != 0x52425742u || h.nj != w->nj) return false;
    if (size < sizeof h + (size_t)h.nc * sizeof(RbContact) + (size_t)h.nj * (sizeof(float) * JOINT_WARM_FLOATS + 2)) return false;
    p += sizeof h;
    if (!GROW(w->c, w->cc, h.nc + 1)) return false;
    memcpy(w->c, p, (size_t)h.nc * sizeof(RbContact));
    w->nc = h.nc;
    p += (size_t)h.nc * sizeof(RbContact);
    for (int i = 0; i < w->nj; i++) {
        memcpy(w->j[i].lambda, p, sizeof(float) * 12);
        memcpy(w->j[i].motor_lambda, p + 48, sizeof(float) * 2);
        memcpy(w->j[i].spring_lambda, p + 56, sizeof(float) * 6);
        p += sizeof(float) * JOINT_WARM_FLOATS;
        w->j[i].broken = *p++ != 0;
        w->j[i].enabled = *p++ != 0;
    }
    w->nocoll_dirty = true;
    return true;
}

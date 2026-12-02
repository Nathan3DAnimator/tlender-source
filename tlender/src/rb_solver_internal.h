// Shared by the rigid body solver (rb_solver.c) and its AVX2 contact kernel (rb_wide.c, compiled with /arch:AVX2 and
// only called when the CPU has it): the solver bodies' layout and the 8-wide contact bundles.
#pragma once
#include <stdbool.h>

#include "rb_math.h"

// Hot state of a solver body: written by the constraints and the integration.
typedef struct SState {
    vec3 v, w;
    vec3 dp;       // motion since the step's start
    rbq dq;        // rotation since the step's start (q = dq q0)
    float pad[3];
} SState;

// Constant over the step.
typedef struct SConst {
    vec3 p0;
    rbq q0;
    float im;
    rbsym ii;      // world inverse inertia at the step's start (kept for the step, as Box2D and Jolt)
    int body;
    bool dyn;
} SConst;

typedef struct Soft {
    float bias_rate, mass_scale, impulse_scale;
} Soft;

// Eight contacts of one colour (no dynamic body twice), point by point in lanes: point slot j of lane l is the j-th
// point of the lane's contact (lanes with fewer points, and unused lanes, have zero masses and impulses).
#define RBW_LANES 8
#define RBW_POINTS 4
enum {
    WF_RAX, WF_RAY, WF_RAZ, WF_RBX, WF_RBY, WF_RBZ, WF_NX, WF_NY, WF_NZ, WF_T1X, WF_T1Y, WF_T1Z,
    WF_ADJ, WF_NM, WF_TM1, WF_TM2, WF_NI, WF_TI1, WF_TI2, WF_MAXNI, WF_REL, WF_TOTAL, WF_COUNT
};
typedef struct RbWideBundle {
    float p[RBW_POINTS][WF_COUNT][RBW_LANES];
    float mu[RBW_LANES], e[RBW_LANES];
    int sa[RBW_LANES], sb[RBW_LANES]; // solver bodies (-1: still, or an unused lane)
    int npts;                         // the most points of a lane
    bool restitution;                 // a lane bounces
} RbWideBundle;

typedef struct RbWideCtx {
    SState* ss;
    const SConst* sk;
    Soft soft;
    float inv_h, max_push, restitution_threshold;
} RbWideCtx;

// stage: 0 warm start, 1 solve (soft bias), 2 relax, 3 restitution (as rb_solver.c's ST_*).
void rb_wide_run(const RbWideCtx* x, RbWideBundle* b, int count, int stage);

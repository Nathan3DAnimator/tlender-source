// Full-body IK (fbik.h, plan item AM4). A solver of its own: it shares no code with ik_solver.c and nothing in the
// evaluation of an armature calls it.
#include "fbik.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// --- Small math, doubles ----------------------------------------------------------------------------------------------------

static void q_identity(double q[4]) { q[0] = 1.0, q[1] = q[2] = q[3] = 0.0; }

static void q_normalize(double q[4]) {
    double l = sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (l < 1e-300) {
        q_identity(q);
        return;
    }
    for (int k = 0; k < 4; k++) q[k] /= l;
}

static void q_mul(const double a[4], const double b[4], double out[4]) {
    double r[4];
    r[0] = a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3];
    r[1] = a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2];
    r[2] = a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1];
    r[3] = a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0];
    memcpy(out, r, sizeof r);
}

static void q_conj(const double q[4], double out[4]) { out[0] = q[0], out[1] = -q[1], out[2] = -q[2], out[3] = -q[3]; }

// Rows of the rotation matrix of q: m[r][c], so that (m v)_r = sum_c m[r][c] v_c.
static void q_to_mat(const double q[4], double m[3][3]) {
    double w = q[0], x = q[1], y = q[2], z = q[3];
    m[0][0] = 1.0 - 2.0 * (y * y + z * z), m[0][1] = 2.0 * (x * y - w * z), m[0][2] = 2.0 * (x * z + w * y);
    m[1][0] = 2.0 * (x * y + w * z), m[1][1] = 1.0 - 2.0 * (x * x + z * z), m[1][2] = 2.0 * (y * z - w * x);
    m[2][0] = 2.0 * (x * z - w * y), m[2][1] = 2.0 * (y * z + w * x), m[2][2] = 1.0 - 2.0 * (x * x + y * y);
}

static void m_mul_v(const double m[3][3], const double v[3], double out[3]) {
    double r[3];
    for (int k = 0; k < 3; k++) r[k] = m[k][0] * v[0] + m[k][1] * v[1] + m[k][2] * v[2];
    memcpy(out, r, sizeof r);
}

static void mt_mul_v(const double m[3][3], const double v[3], double out[3]) { // the transpose's
    double r[3];
    for (int k = 0; k < 3; k++) r[k] = m[0][k] * v[0] + m[1][k] * v[1] + m[2][k] * v[2];
    memcpy(out, r, sizeof r);
}

static void q_rotate(const double q[4], const double v[3], double out[3]) {
    double m[3][3];
    q_to_mat(q, m);
    m_mul_v(m, v, out);
}

static void cross(const double a[3], const double b[3], double out[3]) {
    double r[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
    memcpy(out, r, sizeof r);
}

static double dot(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static double len(const double a[3]) { return sqrt(dot(a, a)); }

// The rotation vector (axis times angle, the short way) of a quaternion, and back.
static void q_to_rotvec(const double q_in[4], double out[3]) {
    double q[4];
    memcpy(q, q_in, sizeof q);
    if (q[0] < 0.0)
        for (int k = 0; k < 4; k++) q[k] = -q[k];
    double s = sqrt(q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (s < 1e-12) {
        out[0] = 2.0 * q[1], out[1] = 2.0 * q[2], out[2] = 2.0 * q[3];
        return;
    }
    double angle = 2.0 * atan2(s, q[0]);
    for (int k = 0; k < 3; k++) out[k] = q[k + 1] * angle / s;
}

static void rotvec_to_q(const double v[3], double q[4]) {
    double angle = len(v);
    if (angle < 1e-12) {
        q[0] = 1.0, q[1] = 0.5 * v[0], q[2] = 0.5 * v[1], q[3] = 0.5 * v[2];
        q_normalize(q);
        return;
    }
    double s = sin(0.5 * angle) / angle;
    q[0] = cos(0.5 * angle), q[1] = v[0] * s, q[2] = v[1] * s, q[3] = v[2] * s;
}

static double clampd(double x, double lo, double hi) { return x < lo ? lo : x > hi ? hi : x; }

static double wrap_pi(double x) {
    const double pi = 3.14159265358979323846;
    while (x > pi) x -= 2.0 * pi;
    while (x < -pi) x += 2.0 * pi;
    return x;
}

// --- The limits of a joint -------------------------------------------------------------------------------------------------
// The joint's rotation is what the bone turned relative to its parent's since the canonical pose, in the armature's
// axes: q = parent_ref * local * ref^-1, with local = parent_rot^-1 * rot. It splits in a twist about the bone's line
// (axis_d) and a swing, whose rotation vector's parts along axis_a and axis_b are the flexion and the abduction.

static void limit_quat(const FbikJoint* j, const double local[4], double q[4]) {
    double inv_ref[4], t[4];
    q_conj(j->ref, inv_ref);
    q_mul(j->parent_ref, local, t);
    q_mul(t, inv_ref, q);
    q_normalize(q);
    if (q[0] < 0.0)
        for (int k = 0; k < 4; k++) q[k] = -q[k];
}

static void limit_split(const FbikJoint* j, const double q[4], double out[3]) {
    double along = q[1] * j->axis_d[0] + q[2] * j->axis_d[1] + q[3] * j->axis_d[2];
    double twist[4] = { q[0], j->axis_d[0] * along, j->axis_d[1] * along, j->axis_d[2] * along };
    double tl = sqrt(twist[0] * twist[0] + along * along);
    if (tl < 1e-9) q_identity(twist); // a half turn of pure swing
    else
        for (int k = 0; k < 4; k++) twist[k] /= tl;
    double inv[4], swing[4], rv[3];
    q_conj(twist, inv);
    q_mul(q, inv, swing);
    q_to_rotvec(swing, rv);
    out[0] = dot(rv, j->axis_a);
    out[1] = dot(rv, j->axis_b);
    out[2] = wrap_pi(2.0 * atan2(twist[1] * j->axis_d[0] + twist[2] * j->axis_d[1] + twist[3] * j->axis_d[2], twist[0]));
}

static void limit_join(const FbikJoint* j, const double ang[3], double q[4]) {
    double rv[3], tv[3], swing[4], twist[4];
    for (int k = 0; k < 3; k++) {
        rv[k] = j->axis_a[k] * ang[0] + j->axis_b[k] * ang[1];
        tv[k] = j->axis_d[k] * ang[2];
    }
    rotvec_to_q(rv, swing);
    rotvec_to_q(tv, twist);
    q_mul(swing, twist, q);
    q_normalize(q);
}

void fbik_limit_angles(const FbikJoint* j, const double parent_rot[4], double out[3]) {
    double inv[4], local[4], q[4];
    q_conj(parent_rot, inv);
    q_mul(inv, j->rot, local);
    limit_quat(j, local, q);
    limit_split(j, q, out);
}

void fbik_joint_init(FbikJoint* j) {
    memset(j, 0, sizeof *j);
    j->parent = -1;
    j->stiffness = 1.0;
    q_identity(j->rot);
    q_identity(j->ref);
    q_identity(j->parent_ref);
    j->axis_d[1] = 1.0, j->axis_a[0] = 1.0, j->axis_b[2] = 1.0;
}

bool fbik_center_of_mass(const FbikJoint* joints, int n, double com[3]) {
    double sum[3] = { 0, 0, 0 }, mass = 0.0;
    for (int i = 0; i < n; i++) {
        if (!(joints[i].mass > 0.0)) continue;
        double c[3];
        q_rotate(joints[i].rot, joints[i].mass_center, c);
        for (int k = 0; k < 3; k++) sum[k] += joints[i].mass * (joints[i].pos[k] + c[k]);
        mass += joints[i].mass;
    }
    if (!(mass > 0.0)) return false;
    for (int k = 0; k < 3; k++) com[k] = sum[k] / mass;
    return true;
}

// --- The solver -------------------------------------------------------------------------------------------------------------

enum { ROW_POS = 0, ROW_ROT, ROW_FLOOR, ROW_BALANCE };

typedef struct Row {
    int eff;      // the effector (-1: the balance)
    int kind, axis;
    bool hard;
    double scale; // what the row and its error are multiplied by
    double err;
} Row;

typedef struct Work {
    int n, ncol, max_rows;
    // per joint
    double (*local)[4];  // the rotation relative to the parent's (the root: its own)
    double (*start)[4];  // local at the start of the solve (the home pose)
    double (*off)[3];    // the head in the parent's frame
    double (*R)[3][3];   // world rotation, rows
    double (*P)[3];      // world place
    double (*lim_min)[3], (*lim_max)[3];
    int (*lock)[3];      // iterations a limit's axis still stays locked
    double (*give)[3];   // per joint: how freely each axis (flexion, abduction, twist) turns this iteration, 0..1
    double twist_give;   // the twist axis' compliance relative to a bend (1 / twist_stiffness)
    double soft_limit;
    double* compliance;
    double (*sub_m), (*sub_c)[3]; // the mass of the subtree and mass times its center
    unsigned char* anc;  // anc[e * n + j]: joint j is the effector e's joint or above it
    bool* floor_on;      // per effector: the floor is holding the point
    // per row
    Row* rows;
    double *J, *JC;      // max_rows x ncol
    double *G, *A, *X, *S, *T; // max_rows x max_rows
    double *y1, *y2, *z, *z2, *r2, *delta, *delta2, *d0;
    double root_start[3];
} Work;

static void* walloc(size_t count, size_t size) { return calloc(count ? count : 1, size); }

static bool work_alloc(Work* w, int n, int max_rows, int effs) {
    memset(w, 0, sizeof *w);
    w->n = n;
    w->ncol = 3 * n + 3;
    w->max_rows = max_rows;
    size_t rc = (size_t)max_rows * (size_t)w->ncol, rr = (size_t)max_rows * (size_t)max_rows;
    w->local = walloc((size_t)n, sizeof *w->local);
    w->start = walloc((size_t)n, sizeof *w->start);
    w->off = walloc((size_t)n, sizeof *w->off);
    w->R = walloc((size_t)n, sizeof *w->R);
    w->P = walloc((size_t)n, sizeof *w->P);
    w->lim_min = walloc((size_t)n, sizeof *w->lim_min);
    w->lim_max = walloc((size_t)n, sizeof *w->lim_max);
    w->lock = walloc((size_t)n, sizeof *w->lock);
    w->give = walloc((size_t)n, sizeof *w->give);
    w->compliance = walloc((size_t)n, sizeof(double));
    w->sub_m = walloc((size_t)n, sizeof(double));
    w->sub_c = walloc((size_t)n, sizeof *w->sub_c);
    w->anc = walloc((size_t)effs * (size_t)n, 1);
    w->floor_on = walloc((size_t)effs, sizeof(bool));
    w->rows = walloc((size_t)max_rows, sizeof(Row));
    w->J = walloc(rc, sizeof(double));
    w->JC = walloc(rc, sizeof(double));
    w->G = walloc(rr, sizeof(double));
    w->A = walloc(rr, sizeof(double));
    w->X = walloc(rr, sizeof(double));
    w->S = walloc(rr, sizeof(double));
    w->T = walloc(rr, sizeof(double));
    w->y1 = walloc((size_t)max_rows, sizeof(double));
    w->y2 = walloc((size_t)max_rows, sizeof(double));
    w->z = walloc((size_t)max_rows, sizeof(double));
    w->z2 = walloc((size_t)max_rows, sizeof(double));
    w->r2 = walloc((size_t)max_rows, sizeof(double));
    w->delta = walloc((size_t)w->ncol, sizeof(double));
    w->delta2 = walloc((size_t)w->ncol, sizeof(double));
    w->d0 = walloc((size_t)w->ncol, sizeof(double));
    return w->local && w->start && w->off && w->R && w->P && w->lim_min && w->lim_max && w->lock && w->compliance && w->sub_m && w->sub_c && w->anc &&
           w->floor_on && w->rows && w->J && w->JC && w->G && w->A && w->X && w->S && w->T && w->y1 && w->y2 && w->z && w->z2 && w->r2 && w->delta && w->delta2 && w->d0;
}

static void work_free(Work* w) {
    free(w->local), free(w->start), free(w->off), free(w->R), free(w->P), free(w->lim_min), free(w->lim_max), free(w->lock);
    free(w->give), free(w->compliance), free(w->sub_m), free(w->sub_c), free(w->anc), free(w->floor_on), free(w->rows), free(w->J), free(w->JC);
    free(w->G), free(w->A), free(w->X), free(w->S), free(w->T), free(w->y1), free(w->y2), free(w->z), free(w->z2), free(w->r2), free(w->delta), free(w->delta2), free(w->d0);
}

// World places and rotations from the local rotations, the offsets and the root's place.
static void forward(Work* w, const FbikJoint* joints, const double root[3]) {
    for (int i = 0; i < w->n; i++) {
        int p = joints[i].parent;
        double lm[3][3];
        q_to_mat(w->local[i], lm);
        if (p < 0) {
            memcpy(w->R[i], lm, sizeof lm);
            memcpy(w->P[i], root, 3 * sizeof(double));
            continue;
        }
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) w->R[i][r][c] = w->R[p][r][0] * lm[0][c] + w->R[p][r][1] * lm[1][c] + w->R[p][r][2] * lm[2][c];
        double o[3];
        m_mul_v(w->R[p], w->off[i], o);
        for (int k = 0; k < 3; k++) w->P[i][k] = w->P[p][k] + o[k];
    }
}

static void mat_to_q(const double m[3][3], double q[4]) {
    double tr = m[0][0] + m[1][1] + m[2][2];
    if (tr > 0.0) {
        double s = sqrt(tr + 1.0) * 2.0;
        q[0] = 0.25 * s, q[1] = (m[2][1] - m[1][2]) / s, q[2] = (m[0][2] - m[2][0]) / s, q[3] = (m[1][0] - m[0][1]) / s;
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        double s = sqrt(1.0 + m[0][0] - m[1][1] - m[2][2]) * 2.0;
        q[0] = (m[2][1] - m[1][2]) / s, q[1] = 0.25 * s, q[2] = (m[0][1] + m[1][0]) / s, q[3] = (m[0][2] + m[2][0]) / s;
    } else if (m[1][1] > m[2][2]) {
        double s = sqrt(1.0 + m[1][1] - m[0][0] - m[2][2]) * 2.0;
        q[0] = (m[0][2] - m[2][0]) / s, q[1] = (m[0][1] + m[1][0]) / s, q[2] = 0.25 * s, q[3] = (m[1][2] + m[2][1]) / s;
    } else {
        double s = sqrt(1.0 + m[2][2] - m[0][0] - m[1][1]) * 2.0;
        q[0] = (m[1][0] - m[0][1]) / s, q[1] = (m[0][2] + m[2][0]) / s, q[2] = (m[1][2] + m[2][1]) / s, q[3] = 0.25 * s;
    }
    q_normalize(q);
}

static void effector_point(const Work* w, const FbikEffector* e, double x[3]) {
    double o[3];
    m_mul_v(w->R[e->joint], e->local, o);
    for (int k = 0; k < 3; k++) x[k] = w->P[e->joint][k] + o[k];
}

// The orientation error of an effector as a rotation vector in the armature's axes: target * current^-1.
static void effector_rot_error(const Work* w, const FbikEffector* e, double out[3]) {
    double cur[4], inv[4], d[4];
    mat_to_q(w->R[e->joint], cur);
    q_conj(cur, inv);
    q_mul(e->rot, inv, d);
    q_to_rotvec(d, out);
}

// Cholesky of the n x n matrix a (row major, its lower triangle is replaced by L). False when it is not positive.
static bool cholesky(double* a, int n) {
    for (int i = 0; i < n; i++) {
        for (int j = 0; j <= i; j++) {
            double s = a[i * n + j];
            for (int k = 0; k < j; k++) s -= a[i * n + k] * a[j * n + k];
            if (i == j) {
                if (!(s > 1e-300)) return false;
                a[i * n + i] = sqrt(s);
            } else a[i * n + j] = s / a[j * n + j];
        }
    }
    return true;
}

static void cholesky_solve(const double* l, int n, double* b) {
    for (int i = 0; i < n; i++) {
        double s = b[i];
        for (int k = 0; k < i; k++) s -= l[i * n + k] * b[k];
        b[i] = s / l[i * n + i];
    }
    for (int i = n - 1; i >= 0; i--) {
        double s = b[i];
        for (int k = i + 1; k < n; k++) s -= l[k * n + i] * b[k];
        b[i] = s / l[i * n + i];
    }
}

// a (n x n, from src) + damping on the diagonal, factored; the damping grows until it factors.
static bool factor_damped(const double* src, double* a, int n, double rel) {
    double tr = 0.0;
    for (int i = 0; i < n; i++) tr += src[i * n + i];
    double lambda = rel * (n ? tr / n : 0.0) + 1e-14;
    for (int tries = 0; tries < 12; tries++, lambda *= 100.0) {
        memcpy(a, src, (size_t)n * (size_t)n * sizeof(double));
        for (int i = 0; i < n; i++) a[i * n + i] += lambda;
        if (cholesky(a, n)) return true;
    }
    return false;
}

typedef struct Errors {
    double pin, pin_rot, goal;
    double goal_sum; // the goals' squared errors, weighted, before any clamping (how far the goals are, as one number)
} Errors;

// The rows of this iteration (the hard ones first) and the errors as they are. Returns the number of rows; *hard gets
// how many of them are hard.
static int build_rows(Work* w, const FbikJoint* joints, const FbikEffector* effs, int count, const FbikParams* p, double max_step, double rot_length,
                      int* hard, Errors* err) {
    int m = 0;
    err->pin = err->pin_rot = err->goal = err->goal_sum = 0.0;
    for (int pass = 0; pass < 2; pass++) { // 0: the hard rows, 1: the goals
        for (int e = 0; e < count; e++) {
            const FbikEffector* ef = &effs[e];
            double x[3];
            effector_point(w, ef, x);
            if (ef->floor) {
                if (pass) continue;
                double below = ef->pos[2] - x[2];
                if (below > err->pin) err->pin = below;
                if (below > 1e-7) w->floor_on[e] = true;
                else if (below < -1e-6) w->floor_on[e] = false; // above the floor: nothing holds it
                if (!w->floor_on[e]) continue;
                w->rows[m++] = (Row){ e, ROW_FLOOR, 2, true, 1.0, clampd(below, -max_step, max_step) };
                continue;
            }
            if ((ef->pin ? 0 : 1) != pass) continue;
            double weight = ef->pin ? 1.0 : (ef->weight > 0.0 ? ef->weight : 1.0);
            if (ef->use_pos) {
                double d[3] = { ef->pos[0] - x[0], ef->pos[1] - x[1], ef->pos[2] - x[2] };
                double l = len(d);
                if (ef->pin && l > err->pin) err->pin = l;
                if (!ef->pin && weight >= 1.0 && l > err->goal) err->goal = l; // a hint (less weight) is not expected to arrive
                if (!ef->pin) err->goal_sum += weight * weight * l * l;
                double s = l > max_step ? max_step / l : 1.0;
                for (int k = 0; k < 3; k++) w->rows[m++] = (Row){ e, ROW_POS, k, ef->pin, weight, d[k] * s * weight };
            }
            if (ef->use_rot) {
                double rv[3];
                effector_rot_error(w, ef, rv);
                double l = len(rv);
                if (ef->pin && l > err->pin_rot) err->pin_rot = l;
                if (!ef->pin) err->goal_sum += weight * weight * rot_length * rot_length * l * l;
                double s = l > 0.5 ? 0.5 / l : 1.0;
                for (int k = 0; k < 3; k++) w->rows[m++] = (Row){ e, ROW_ROT, k, ef->pin, weight * rot_length, rv[k] * s * weight * rot_length };
            }
        }
        if (!pass) *hard = m;
    }
    if (p->balance && w->sub_m[0] > 0.0) {
        double com[2] = { w->sub_c[0][0] / w->sub_m[0], w->sub_c[0][1] / w->sub_m[0] };
        double bw = p->balance_weight > 0.0 ? p->balance_weight : 1.0;
        for (int k = 0; k < 2; k++) {
            double want = clampd(com[k], p->support_min[k], p->support_max[k]);
            err->goal_sum += bw * bw * (want - com[k]) * (want - com[k]);
            w->rows[m++] = (Row){ -1, ROW_BALANCE, k, false, bw, clampd(want - com[k], -max_step, max_step) * bw };
        }
    }
    (void)joints;
    return m;
}

// The mass of every joint's subtree and mass times its center (parents first: summed from the leaves up).
static void subtree_mass(Work* w, const FbikJoint* joints) {
    for (int i = 0; i < w->n; i++) {
        double c[3];
        m_mul_v(w->R[i], joints[i].mass_center, c);
        double mass = joints[i].mass > 0.0 ? joints[i].mass : 0.0;
        w->sub_m[i] = mass;
        for (int k = 0; k < 3; k++) w->sub_c[i][k] = mass * (w->P[i][k] + c[k]);
    }
    for (int i = w->n - 1; i > 0; i--) {
        int p = joints[i].parent;
        w->sub_m[p] += w->sub_m[i];
        for (int k = 0; k < 3; k++) w->sub_c[p][k] += w->sub_c[i][k];
    }
}

// The 3 x 3 compliance of joint j this iteration: its compliance with the locked axes of its limit projected out.
// The world axis a (0 flexion, 1 abduction, 2 the bone's own line) of joint j now.
static void joint_axis(const Work* w, const FbikJoint* joints, int j, int a, double ax[3]) {
    double t[3], inv[4];
    int p = joints[j].parent;
    if (a == 2) {
        q_conj(joints[j].ref, inv);
        q_rotate(inv, joints[j].axis_d, t);
        m_mul_v(w->R[j], t, ax);
    } else {
        q_conj(joints[j].parent_ref, inv);
        q_rotate(inv, a == 0 ? joints[j].axis_a : joints[j].axis_b, t);
        if (p >= 0) m_mul_v(w->R[p], t, ax);
        else memcpy(ax, t, sizeof t);
    }
}

static void joint_compliance(const Work* w, const FbikJoint* joints, int j, double c[3][3]) {
    double k = w->compliance[j];
    memset(c, 0, 9 * sizeof(double));
    c[0][0] = c[1][1] = c[2][2] = k;
    if (k == 0.0) return;
    // comfort: the axes that give less (the twist, an axis near its end) scaled down, C = k A A^T with
    // A = S_flex S_abd S_twist and S = I - (1 - sqrt(give)) ax ax^T (symmetric and positive whatever the axes' angles)
    if (w->give[j][0] < 1.0 || w->give[j][1] < 1.0 || w->give[j][2] < 1.0) {
        double A[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
        for (int a = 0; a < 3; a++) {
            if (w->give[j][a] >= 1.0) continue;
            if (a < 2 && !joints[j].has_limit) continue;
            double ax[3], s = 1.0 - sqrt(w->give[j][a] > 0.0 ? w->give[j][a] : 0.0), S[3][3], T[3][3];
            joint_axis(w, joints, j, a, ax);
            for (int r = 0; r < 3; r++)
                for (int cc = 0; cc < 3; cc++) S[r][cc] = (r == cc ? 1.0 : 0.0) - s * ax[r] * ax[cc];
            for (int r = 0; r < 3; r++)
                for (int cc = 0; cc < 3; cc++) T[r][cc] = A[r][0] * S[0][cc] + A[r][1] * S[1][cc] + A[r][2] * S[2][cc];
            memcpy(A, T, sizeof A);
        }
        for (int r = 0; r < 3; r++)
            for (int cc = 0; cc < 3; cc++) c[r][cc] = k * (A[r][0] * A[cc][0] + A[r][1] * A[cc][1] + A[r][2] * A[cc][2]);
    }
    if (!joints[j].has_limit) return;
    int p = joints[j].parent;
    (void)p;
    for (int a = 0; a < 3; a++) {
        if (w->lock[j][a] <= 0) continue;
        // the axis in the armature's space now: the flexion and the abduction axes turn with the parent, the twist
        // axis is the bone's own line
        double ax[3];
        joint_axis(w, joints, j, a, ax);
        // c = (I - ax ax^T) c (I - ax ax^T)
        double pm[3][3], tmp[3][3];
        for (int r = 0; r < 3; r++)
            for (int cc = 0; cc < 3; cc++) pm[r][cc] = (r == cc ? 1.0 : 0.0) - ax[r] * ax[cc];
        for (int r = 0; r < 3; r++)
            for (int cc = 0; cc < 3; cc++) tmp[r][cc] = pm[r][0] * c[0][cc] + pm[r][1] * c[1][cc] + pm[r][2] * c[2][cc];
        for (int r = 0; r < 3; r++)
            for (int cc = 0; cc < 3; cc++) c[r][cc] = tmp[r][0] * pm[0][cc] + tmp[r][1] * pm[1][cc] + tmp[r][2] * pm[2][cc];
    }
}

// Fills J (rows x columns), JC = J C and G = J C J^T for the m rows.
static void build_matrices(Work* w, const FbikJoint* joints, const FbikEffector* effs, int m, double root_compliance) {
    int n = w->n, nc = w->ncol;
    memset(w->J, 0, (size_t)m * (size_t)nc * sizeof(double));
    memset(w->JC, 0, (size_t)m * (size_t)nc * sizeof(double));
    memset(w->G, 0, (size_t)m * (size_t)m * sizeof(double));
    double total = w->sub_m[0] > 0.0 ? w->sub_m[0] : 1.0;
    int active[FBIK_MAX_EFFECTORS * 6 + 2];
    static const double unit[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
    for (int j = 0; j <= n; j++) { // j == n: the root's translation
        int na = 0;
        double c[3][3] = { { root_compliance, 0, 0 }, { 0, root_compliance, 0 }, { 0, 0, root_compliance } };
        if (j < n) {
            if (w->compliance[j] == 0.0) continue;
            joint_compliance(w, joints, j, c);
        }
        for (int r = 0; r < m; r++) {
            const Row* row = &w->rows[r];
            double* jr = &w->J[(size_t)r * nc + 3 * j];
            double v[3] = { 0, 0, 0 };
            if (row->kind == ROW_BALANCE) {
                if (j == n) memcpy(v, unit[row->axis], sizeof v);
                else if (w->sub_m[j] > 0.0) {
                    // d(center of mass)/d(turn of j) = turn x (subtree's mass / total) (subtree's center - joint)
                    double d[3];
                    for (int k = 0; k < 3; k++) d[k] = (w->sub_c[j][k] - w->sub_m[j] * w->P[j][k]) / total;
                    cross(d, unit[row->axis], v);
                } else continue;
            } else {
                const FbikEffector* ef = &effs[row->eff];
                if (j < n && !w->anc[(size_t)row->eff * n + j]) continue;
                if (row->kind == ROW_ROT) {
                    if (j == n) continue;
                    memcpy(v, unit[row->axis], sizeof v);
                } else if (j == n) memcpy(v, unit[row->axis], sizeof v);
                else {
                    // d(point)/d(turn of j) = turn x (point - joint): its component along the axis is turn . (d x axis)
                    double x[3], d[3];
                    effector_point(w, ef, x);
                    for (int k = 0; k < 3; k++) d[k] = x[k] - w->P[j][k];
                    cross(d, unit[row->axis], v);
                }
            }
            for (int k = 0; k < 3; k++) jr[k] = v[k] * row->scale;
            double* jc = &w->JC[(size_t)r * nc + 3 * j];
            for (int k = 0; k < 3; k++) jc[k] = c[k][0] * jr[0] + c[k][1] * jr[1] + c[k][2] * jr[2];
            active[na++] = r;
        }
        for (int a = 0; a < na; a++) {
            const double* jc = &w->JC[(size_t)active[a] * nc + 3 * j];
            for (int b = 0; b <= a; b++) {
                const double* jr = &w->J[(size_t)active[b] * nc + 3 * j];
                w->G[(size_t)active[a] * m + active[b]] += jc[0] * jr[0] + jc[1] * jr[1] + jc[2] * jr[2];
            }
        }
    }
    for (int a = 0; a < m; a++)
        for (int b = a + 1; b < m; b++) w->G[(size_t)a * m + b] = w->G[(size_t)b * m + a];
}

// delta = C J^T z over the m rows.
static void apply_rows(const Work* w, int m, const double* z, double* delta) {
    int nc = w->ncol;
    memset(delta, 0, (size_t)nc * sizeof(double));
    for (int r = 0; r < m; r++) {
        if (z[r] == 0.0) continue;
        const double* jc = &w->JC[(size_t)r * nc];
        for (int c = 0; c < nc; c++) delta[c] += jc[c] * z[r];
    }
}

// One step: the hard rows exactly (least change, weighted by the stiffness), the goals in what they leave free.
// z gets the multipliers of the hard step alone (its first `hard` entries; the rest 0) and z2 those of the goals'
// step (which does not move the hard rows). False when the matrices could not be factored.
static bool solve_step(Work* w, int m, int hard, double soft_damping, double* z2) {
    int soft = m - hard;
    double* G = w->G;
    for (int r = 0; r < m; r++) w->z[r] = z2[r] = 0.0;
    if (hard > 0) {
        for (int a = 0; a < hard; a++)
            for (int b = 0; b < hard; b++) w->T[a * hard + b] = G[(size_t)a * m + b];
        if (!factor_damped(w->T, w->A, hard, 1e-9)) return false;
        for (int a = 0; a < hard; a++) w->y1[a] = w->rows[a].err;
        cholesky_solve(w->A, hard, w->y1);
    }
    if (soft > 0) {
        // X = A11^-1 G12 (hard x soft), by columns
        for (int c = 0; c < soft; c++) {
            double col[FBIK_MAX_EFFECTORS * 6 + 2];
            for (int a = 0; a < hard; a++) col[a] = G[(size_t)a * m + hard + c];
            if (hard > 0) cholesky_solve(w->A, hard, col);
            for (int a = 0; a < hard; a++) w->X[a * soft + c] = col[a];
        }
        // the Schur complement and the goals' residual after the hard step
        for (int a = 0; a < soft; a++) {
            double r = w->rows[hard + a].err;
            for (int b = 0; b < hard; b++) r -= G[(size_t)(hard + a) * m + b] * w->y1[b];
            w->r2[a] = r;
            for (int b = 0; b < soft; b++) {
                double s = G[(size_t)(hard + a) * m + hard + b];
                for (int k = 0; k < hard; k++) s -= G[(size_t)(hard + a) * m + k] * w->X[k * soft + b];
                w->T[a * soft + b] = s;
            }
        }
        for (int a = 0; a < soft; a++) // the complement is symmetric up to rounding
            for (int b = a + 1; b < soft; b++) w->T[a * soft + b] = w->T[b * soft + a] = 0.5 * (w->T[a * soft + b] + w->T[b * soft + a]);
        if (!factor_damped(w->T, w->S, soft, soft_damping)) return false;
        memcpy(w->y2, w->r2, (size_t)soft * sizeof(double));
        cholesky_solve(w->S, soft, w->y2);
        for (int a = 0; a < soft; a++) z2[hard + a] = w->y2[a];
    }
    for (int a = 0; a < hard; a++) {
        double v = 0.0;
        for (int b = 0; b < soft; b++) v -= w->X[a * soft + b] * w->y2[b];
        w->z[a] = w->y1[a];
        z2[a] = v;
    }
    return true;
}

// d0 (a step toward the home pose) with what would move the rows taken out: d0 - C J^T (G + damping)^-1 J d0.
static void project_free(Work* w, int m, double* d0) {
    if (m <= 0) return;
    int nc = w->ncol;
    if (!factor_damped(w->G, w->A, m, 1e-6)) {
        memset(d0, 0, (size_t)nc * sizeof(double));
        return;
    }
    for (int r = 0; r < m; r++) {
        const double* jr = &w->J[(size_t)r * nc];
        double s = 0.0;
        for (int c = 0; c < nc; c++) s += jr[c] * d0[c];
        w->y1[r] = s;
    }
    cholesky_solve(w->A, m, w->y1);
    for (int r = 0; r < m; r++) {
        const double* jc = &w->JC[(size_t)r * nc];
        for (int c = 0; c < nc; c++) d0[c] -= jc[c] * w->y1[r];
    }
}

bool fbik_solve(FbikJoint* joints, int n, const FbikEffector* effs, int count, const FbikParams* params, FbikResult* result) {
    static const FbikParams defaults = { 0 };
    const FbikParams* p = params ? params : &defaults;
    if (result) memset(result, 0, sizeof *result);
    if (n <= 0 || n > FBIK_MAX_JOINTS || count <= 0 || count > FBIK_MAX_EFFECTORS || joints[0].parent >= 0) return false;
    for (int i = 1; i < n; i++)
        if (joints[i].parent < 0 || joints[i].parent >= i) return false;
    for (int e = 0; e < count; e++)
        if (effs[e].joint < 0 || effs[e].joint >= n) return false;

    int max_iter = p->max_iterations > 0 ? p->max_iterations : 60;
    double tol = p->tolerance > 0.0 ? p->tolerance : 1e-5;
    double max_step = p->max_step > 0.0 ? p->max_step : 0.1;
    double rot_length = p->rot_length > 0.0 ? p->rot_length : 0.2;
    double root_compliance = 1.0 / (p->root_stiffness > 0.0 ? p->root_stiffness : 1.0);
    double twist_give = p->twist_stiffness > 1.0 ? 1.0 / p->twist_stiffness : 1.0;

    Work w;
    int max_rows = count * 6 + 2;
    if (!work_alloc(&w, n, max_rows, count)) {
        work_free(&w);
        return false;
    }
    // the tree as local rotations and offsets
    for (int i = 0; i < n; i++) {
        q_normalize(joints[i].rot);
        int par = joints[i].parent;
        if (par < 0) {
            memcpy(w.local[i], joints[i].rot, sizeof w.local[i]);
            memcpy(w.root_start, joints[i].pos, sizeof w.root_start);
        } else {
            double inv[4], d[3];
            q_conj(joints[par].rot, inv);
            q_mul(inv, joints[i].rot, w.local[i]);
            for (int k = 0; k < 3; k++) d[k] = joints[i].pos[k] - joints[par].pos[k];
            q_rotate(inv, d, w.off[i]);
        }
        memcpy(w.start[i], w.local[i], sizeof w.local[i]);
        w.compliance[i] = joints[i].locked ? 0.0 : 1.0 / (joints[i].stiffness > 0.0 ? joints[i].stiffness : 1.0);
        if (joints[i].has_limit) { // a joint that starts outside its range keeps where it starts
            double q[4], ang[3];
            limit_quat(&joints[i], w.local[i], q);
            limit_split(&joints[i], q, ang);
            for (int k = 0; k < 3; k++) {
                w.lim_min[i][k] = ang[k] < joints[i].lim_min[k] ? ang[k] : joints[i].lim_min[k];
                w.lim_max[i][k] = ang[k] > joints[i].lim_max[k] ? ang[k] : joints[i].lim_max[k];
            }
        }
    }
    for (int e = 0; e < count; e++)
        for (int j = effs[e].joint; j >= 0; j = joints[j].parent) w.anc[(size_t)e * n + j] = 1;

    double root[3];
    memcpy(root, w.root_start, sizeof root);
    int it = 0, limited_total = 0;
    double last_step = 1.0, soft_damping = 1e-3, prev_goal = -1.0;
    int stalled = 0; // iterations in a row in which the goals got no nearer
    Errors err = { 0 };
    bool polish = false; // the last iterations: the pins alone, when the goals kept them from being met
    for (; it < max_iter + 24; it++) {
        if (it >= max_iter && !polish) {
            polish = true;
            last_step = 1.0;
        }
        forward(&w, joints, root);
        subtree_mass(&w, joints);
        int hard = 0;
        int m = build_rows(&w, joints, effs, count, p, max_step, rot_length, &hard, &err);
        bool pins_met = err.pin < tol && err.pin_rot < 1e-5;
        if (polish && pins_met) break;
        if (it > 0 && pins_met && (last_step < 1e-6 || stalled >= 4 || err.goal_sum < 1e-14)) break;
        if (polish) m = hard;
        if (m == 0) break;
        // goals that stopped getting nearer (out of reach, a chain stretched out): more damping, a calmer step
        double goal_now = err.goal_sum;
        if (prev_goal >= 0.0) {
            bool no_nearer = goal_now > prev_goal * 0.999;
            soft_damping = no_nearer ? fmin(soft_damping * 4.0, 1.0) : fmax(soft_damping * 0.5, 1e-3);
            stalled = no_nearer ? stalled + 1 : 0;
        }
        prev_goal = goal_now;
        // comfort: the twist gives less than a bend; an axis inside the soft band at an end of its range stiffens
        // toward it (smoothly: the give falls with the square of how deep in the band it is, to 0.1 at the end)
        for (int j = 0; j < n; j++) {
            w.give[j][0] = w.give[j][1] = 1.0;
            w.give[j][2] = twist_give;
            if (!(p->soft_limit > 0.0) || !p->use_limits || !joints[j].has_limit) continue;
            double q[4], ang[3];
            limit_quat(&joints[j], w.local[j], q);
            limit_split(&joints[j], q, ang);
            for (int k = 0; k < 3; k++) {
                double range = w.lim_max[j][k] - w.lim_min[j][k];
                if (!(range > 1e-6)) continue;
                double band = p->soft_limit * range, d = fmin(ang[k] - w.lim_min[j][k], w.lim_max[j][k] - ang[k]);
                if (d >= band) continue;
                double f = d <= 0.0 ? 0.0 : d / band;
                w.give[j][k] *= 0.1 + 0.9 * f * f;
            }
        }
        build_matrices(&w, joints, effs, m, root_compliance);
        if (!solve_step(&w, m, hard, soft_damping, w.z2)) break;
        apply_rows(&w, m, w.z, w.delta);   // the pins' step
        apply_rows(&w, m, w.z2, w.delta2); // the goals' step, in what the pins leave free
        // a floor that is pulling the point down (the goals want it up) lets go
        for (int r = 0; r < hard; r++)
            if (w.rows[r].kind == ROW_FLOOR && w.rows[r].err <= 1e-7 && w.z[r] + w.z2[r] < 0.0) w.floor_on[w.rows[r].eff] = false;
        if (p->home_pull > 0.0 && !polish) {
            for (int j = 0; j < n; j++) {
                double inv[4], d[4], rv[3], c[3][3], t[3];
                q_conj(w.local[j], inv);
                q_mul(w.start[j], inv, d);
                q_to_rotvec(d, rv);
                int par = joints[j].parent;
                if (par >= 0) m_mul_v(w.R[par], rv, rv);
                // only what the joint may turn (locked joints and locked axes stay)
                double k = w.compliance[j] > 0.0 ? 1.0 : 0.0;
                joint_compliance(&w, joints, j, c);
                if (w.compliance[j] > 0.0)
                    for (int a = 0; a < 3; a++)
                        for (int b = 0; b < 3; b++) c[a][b] /= w.compliance[j];
                m_mul_v(c, rv, t);
                for (int a = 0; a < 3; a++) w.d0[3 * j + a] = p->home_pull * k * t[a];
            }
            for (int a = 0; a < 3; a++) w.d0[3 * n + a] = p->home_pull * (w.root_start[a] - root[a]);
            project_free(&w, m, w.d0);
            for (int c = 0; c < w.ncol; c++) w.delta2[c] += w.d0[c];
        }
        // The steps are first-order: a big turn for a goal bends the pins' places by its square. So no joint turns more
        // than half a radian for the pins, and the goals' step is kept small enough not to undo them (0.2 rad; the
        // root no more than the step of a goal).
        double big1 = 0.0, big2 = 0.0;
        for (int j = 0; j < n; j++) {
            double l1 = len(&w.delta[3 * j]), l2 = len(&w.delta2[3 * j]);
            if (l1 > big1) big1 = l1;
            if (l2 > big2) big2 = l2;
        }
        double s1 = big1 > 0.5 ? 0.5 / big1 : 1.0, s2 = big2 > 0.2 ? 0.2 / big2 : 1.0;
        double root2 = len(&w.delta2[3 * n]);
        if (root2 * s2 > max_step) s2 = max_step / root2;
        for (int c = 0; c < w.ncol; c++) w.delta[c] = w.delta[c] * s1 + w.delta2[c] * s2;
        double scale = 1.0;
        last_step = 0.0;
        for (int j = 0; j < n; j++) {
            double dv[3] = { w.delta[3 * j] * scale, w.delta[3 * j + 1] * scale, w.delta[3 * j + 2] * scale };
            double l = len(dv);
            if (l > last_step) last_step = l;
            if (l == 0.0) continue;
            // the turn is in the armature's axes: in the parent's frame it is R_parent^T dv
            int par = joints[j].parent;
            if (par >= 0) mt_mul_v(w.R[par], dv, dv);
            double dq[4];
            rotvec_to_q(dv, dq);
            q_mul(dq, w.local[j], w.local[j]);
            q_normalize(w.local[j]);
        }
        for (int k = 0; k < 3; k++) {
            double d = w.delta[3 * n + k] * scale;
            root[k] += d;
            if (fabs(d) > last_step) last_step = fabs(d);
        }
        // the limits: each joint's angles back inside, and the axis that hit its end stays locked for a few steps
        for (int j = 0; j < n; j++) {
            for (int k = 0; k < 3; k++)
                if (w.lock[j][k] > 0) w.lock[j][k]--;
            if (!p->use_limits || !joints[j].has_limit || w.compliance[j] == 0.0) continue;
            double q[4], ang[3];
            limit_quat(&joints[j], w.local[j], q);
            limit_split(&joints[j], q, ang);
            bool changed = false;
            for (int k = 0; k < 3; k++) {
                double c = clampd(ang[k], w.lim_min[j][k], w.lim_max[j][k]);
                if (c != ang[k]) {
                    ang[k] = c;
                    w.lock[j][k] = 4;
                    changed = true;
                }
            }
            if (!changed) continue;
            double inv_pref[4], t[4];
            limit_join(&joints[j], ang, q);
            q_conj(joints[j].parent_ref, inv_pref);
            q_mul(inv_pref, q, t);
            q_mul(t, joints[j].ref, w.local[j]);
            q_normalize(w.local[j]);
            limited_total++;
        }
    }
    forward(&w, joints, root);
    subtree_mass(&w, joints);
    int hard = 0;
    build_rows(&w, joints, effs, count, p, max_step, rot_length, &hard, &err);
    for (int i = 0; i < n; i++) {
        memcpy(joints[i].pos, w.P[i], sizeof joints[i].pos);
        mat_to_q(w.R[i], joints[i].rot);
    }
    if (result) {
        result->iterations = it;
        result->pin_error = err.pin;
        result->pin_rot_error = err.pin_rot;
        result->goal_error = err.goal;
        result->limited = limited_total;
        if (w.sub_m[0] > 0.0)
            for (int k = 0; k < 3; k++) result->com[k] = w.sub_c[0][k] / w.sub_m[0];
    }
    work_free(&w);
    return true;
}

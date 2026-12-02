// B5: the planes, the depth maps' cameras and the light of an ARCore take in the scene (artake_scene.h).
#include "artake_scene.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "colormgmt.h"
#include "i18n.h"
#include "image_hdr.h"
#include "mesh.h"
#include "nodes.h"
#include "platform.h"
#include "scene.h"
#include "track_scene.h"
#include "world.h"

#define AS_PI 3.14159265358979323846

// --- 3x3 helpers (row-major, double) ----------------------------------------------------------------------------------

static void m3_mul(const double* A, const double* B, double* C) {
    double r[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r[i * 3 + j] = A[i * 3] * B[j] + A[i * 3 + 1] * B[3 + j] + A[i * 3 + 2] * B[6 + j];
    memcpy(C, r, sizeof r);
}
static void m3_tmul(const double* A, const double* B, double* C) { // A^T B
    double r[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) r[i * 3 + j] = A[i] * B[j] + A[3 + i] * B[3 + j] + A[6 + i] * B[6 + j];
    memcpy(C, r, sizeof r);
}
static void m3_mult(const double* A, const double* B, double* C) { // A B^T
    double r[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            r[i * 3 + j] = A[i * 3] * B[j * 3] + A[i * 3 + 1] * B[j * 3 + 1] + A[i * 3 + 2] * B[j * 3 + 2];
    memcpy(C, r, sizeof r);
}
static void m3_v(const double* A, const double* v, double* o) {
    double r[3];
    for (int i = 0; i < 3; i++) r[i] = A[i * 3] * v[0] + A[i * 3 + 1] * v[1] + A[i * 3 + 2] * v[2];
    memcpy(o, r, sizeof r);
}
static void m3t_v(const double* A, const double* v, double* o) {
    double r[3];
    for (int i = 0; i < 3; i++) r[i] = A[i] * v[0] + A[3 + i] * v[1] + A[6 + i] * v[2];
    memcpy(o, r, sizeof r);
}
static double v_dot(const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static double v_norm(double* a) {
    double l = sqrt(v_dot(a, a));
    if (l > 1e-300)
        for (int k = 0; k < 3; k++) a[k] /= l;
    return l;
}
static void v_cross(const double* a, const double* b, double* o) {
    double r[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
    memcpy(o, r, sizeof r);
}

static void quat_of(const double* R, double q[4]) { // w x y z
    double tr = R[0] + R[4] + R[8];
    if (tr > 0) {
        double s = sqrt(tr + 1.0) * 2;
        q[0] = 0.25 * s, q[1] = (R[7] - R[5]) / s, q[2] = (R[2] - R[6]) / s, q[3] = (R[3] - R[1]) / s;
    } else if (R[0] > R[4] && R[0] > R[8]) {
        double s = sqrt(1.0 + R[0] - R[4] - R[8]) * 2;
        q[0] = (R[7] - R[5]) / s, q[1] = 0.25 * s, q[2] = (R[1] + R[3]) / s, q[3] = (R[2] + R[6]) / s;
    } else if (R[4] > R[8]) {
        double s = sqrt(1.0 + R[4] - R[0] - R[8]) * 2;
        q[0] = (R[2] - R[6]) / s, q[1] = (R[1] + R[3]) / s, q[2] = 0.25 * s, q[3] = (R[5] + R[7]) / s;
    } else {
        double s = sqrt(1.0 + R[8] - R[0] - R[4]) * 2;
        q[0] = (R[3] - R[1]) / s, q[1] = (R[2] + R[6]) / s, q[2] = (R[5] + R[7]) / s, q[3] = 0.25 * s;
    }
}
static void mat_of_quat(const double q[4], double* R) {
    double w = q[0], x = q[1], y = q[2], z = q[3];
    R[0] = 1 - 2 * (y * y + z * z), R[1] = 2 * (x * y - w * z), R[2] = 2 * (x * z + w * y);
    R[3] = 2 * (x * y + w * z), R[4] = 1 - 2 * (x * x + z * z), R[5] = 2 * (y * z - w * x);
    R[6] = 2 * (x * z - w * y), R[7] = 2 * (y * z + w * x), R[8] = 1 - 2 * (x * x + y * y);
}

// A column-major 4x4 (ARCore's view, a plane's pose) as row-major R and t
static void split_cm(const float* m, double* R, double* t) {
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) R[r * 3 + c] = m[c * 4 + r];
        t[r] = m[12 + r];
    }
}

// --- Alignment ----------------------------------------------------------------------------------------------------------

typedef struct AlPair {
    double Q[9];         // R_r^T R_a
    double Ca[3], Cr[3]; // the centers
    bool in;
} AlPair;

// The solved camera of each clip frame (index into cams, -1)
static int* cam_lookup(const TrackObject* o, int frames) {
    int* m = malloc(sizeof(int) * (size_t)(frames + 2));
    if (!m) return NULL;
    for (int i = 0; i < frames + 2; i++) m[i] = -1;
    for (int k = 0; k < o->cam_count; k++)
        if (o->cams[k].frame >= 0 && o->cams[k].frame < frames + 2) m[o->cams[k].frame] = k;
    return m;
}

static void solve_similarity(AlPair* p, int n, ArTakeAlign* a) {
    // the rotation: the mean quaternion (signs with the first)
    double acc[4] = { 0, 0, 0, 0 }, q0[4] = { 0, 0, 0, 0 };
    bool first = true;
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (!p[i].in) continue;
        double q[4];
        quat_of(p[i].Q, q);
        if (first) memcpy(q0, q, sizeof q), first = false;
        double sg = q[0] * q0[0] + q[1] * q0[1] + q[2] * q0[2] + q[3] * q0[3] < 0 ? -1 : 1;
        for (int k = 0; k < 4; k++) acc[k] += sg * q[k];
        m++;
    }
    double l = sqrt(acc[0] * acc[0] + acc[1] * acc[1] + acc[2] * acc[2] + acc[3] * acc[3]);
    if (l < 1e-12) acc[0] = 1, l = 1;
    for (int k = 0; k < 4; k++) acc[k] /= l;
    mat_of_quat(acc, a->Q);
    // the scale and the translation on the centers: C_r = s Q C_a + T
    double ma[3] = { 0, 0, 0 }, mr[3] = { 0, 0, 0 };
    for (int i = 0; i < n; i++)
        if (p[i].in)
            for (int k = 0; k < 3; k++) ma[k] += p[i].Ca[k] / m, mr[k] += p[i].Cr[k] / m;
    double num = 0, den = 0;
    for (int i = 0; i < n; i++) {
        if (!p[i].in) continue;
        double da[3] = { p[i].Ca[0] - ma[0], p[i].Ca[1] - ma[1], p[i].Ca[2] - ma[2] }, qa[3];
        m3_v(a->Q, da, qa);
        double dr[3] = { p[i].Cr[0] - mr[0], p[i].Cr[1] - mr[1], p[i].Cr[2] - mr[2] };
        num += v_dot(dr, qa), den += v_dot(da, da);
    }
    // 5 cm of spread at least to measure the scale
    a->scale_known = m >= 3 && den / m > 0.05 * 0.05 && num > 0;
    a->s = a->scale_known ? num / den : 1.0;
    double qm[3];
    m3_v(a->Q, ma, qm);
    for (int k = 0; k < 3; k++) a->T[k] = mr[k] - a->s * qm[k];
    a->frames = m;
}

static double pair_residual(const AlPair* p, const ArTakeAlign* a) {
    double x[3];
    artake_align_point(a, p->Ca, x);
    double d[3] = { x[0] - p->Cr[0], x[1] - p->Cr[1], x[2] - p->Cr[2] };
    return sqrt(v_dot(d, d));
}

static int dcmp(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y;
}

bool artake_align(const ArTake* t, const MovieClip* c, ArTakeAlign* a) {
    memset(a, 0, sizeof *a);
    a->s = 1;
    a->Q[0] = a->Q[4] = a->Q[8] = 1;
    const TrackObject* o = &c->objects[0];
    if (!t || !t->frame_count || o->cam_count < 1) return false;
    int frames = c->frames > t->frame_count ? c->frames : t->frame_count;
    int* look = cam_lookup(o, frames);
    AlPair* p = calloc((size_t)t->frame_count, sizeof *p);
    int n = 0;
    for (int i = 0; look && p && i < t->frame_count; i++) {
        int f = (int)t->frames[i].index + 1;
        if (f < 0 || f >= frames + 2 || look[f] < 0) continue;
        double Ra[9], ta[3], Ca[3];
        if (!artake_frame_camera(t, i, Ra, ta, Ca)) continue;
        const ReconCamera* rc = &o->cams[look[f]];
        double Rr[9], tr[3] = { rc->t.x, rc->t.y, rc->t.z };
        for (int k = 0; k < 9; k++) Rr[k] = rc->R[k];
        AlPair* q = &p[n++];
        m3_tmul(Rr, Ra, q->Q);
        memcpy(q->Ca, Ca, sizeof Ca);
        m3t_v(Rr, tr, q->Cr);
        for (int k = 0; k < 3; k++) q->Cr[k] = -q->Cr[k];
        q->in = true;
    }
    free(look);
    if (n < 2) {
        free(p);
        return false;
    }
    solve_similarity(p, n, a);
    // twice without the outliers (ARCore's jumps, a bad camera of the solve): beyond 3 medians of the residual
    double* r = malloc(sizeof(double) * (size_t)n);
    for (int it = 0; r && it < 2 && n >= 4; it++) {
        for (int i = 0; i < n; i++) r[i] = pair_residual(&p[i], a);
        double* s = malloc(sizeof(double) * (size_t)n);
        if (!s) break;
        memcpy(s, r, sizeof(double) * (size_t)n);
        qsort(s, (size_t)n, sizeof(double), dcmp);
        double lim = 3 * s[n / 2] + 1e-9 * (a->s > 0 ? a->s : 1);
        free(s);
        int kept = 0;
        for (int i = 0; i < n; i++) kept += r[i] <= lim;
        if (kept < 3 || kept == n) break;
        for (int i = 0; i < n; i++) p[i].in = r[i] <= lim;
        solve_similarity(p, n, a);
    }
    double ss = 0;
    int m = 0;
    for (int i = 0; i < n; i++)
        if (p[i].in) {
            double e = pair_residual(&p[i], a);
            ss += e * e, m++;
        }
    a->rms = m ? sqrt(ss / m) : 0;
    free(r);
    free(p);
    return true;
}

void artake_align_point(const ArTakeAlign* a, const double Xa[3], double Xr[3]) {
    double q[3];
    m3_v(a->Q, Xa, q);
    for (int k = 0; k < 3; k++) Xr[k] = a->s * q[k] + a->T[k];
}

void artake_align_dir(const ArTakeAlign* a, const double da[3], double dr[3]) { m3_v(a->Q, da, dr); }

vec3 artake_world_point(const MovieClip* c, const ArTakeAlign* a, const double Xa[3]) {
    double x[3];
    artake_align_point(a, Xa, x);
    return mat4_mul_point(c->objects[0].orient, v3((float)x[0], (float)x[1], (float)x[2]));
}

vec3 artake_world_dir(const MovieClip* c, const ArTakeAlign* a, const double da[3]) {
    double x[3];
    artake_align_dir(a, da, x);
    return v3_norm(mat4_mul_dir(c->objects[0].orient, v3((float)x[0], (float)x[1], (float)x[2])));
}

void artake_depth_camera(const ArTake* t, const MovieClip* c, const ArTakeAlign* a, const ArTakeDepth* d, double R[9],
                         double tr[3]) {
    double Rad[9], tad[3];
    split_cm(d->view, Rad, tad);
    const TrackObject* o = &c->objects[0];
    int fi = (int)d->frame;
    const ReconCamera* rc = NULL;
    if (fi >= 0 && fi < t->frame_count && (t->frames[fi].flags & ARTAKE_TRACKING)) {
        int f = (int)t->frames[fi].index + 1;
        for (int k = 0; k < o->cam_count && !rc; k++)
            if (o->cams[k].frame == f) rc = &o->cams[k];
    }
    if (rc) {
        // ARCore's motion from the frame to the map (sensor cameras), on the solved camera of the frame
        double Raf[9], taf[3], Rdl[9], tdl[3], M[9], Rrv[9], trv[3] = { rc->t.x, rc->t.y, rc->t.z }, Rrs[9], trs[3];
        split_cm(t->frames[fi].view, Raf, taf);
        m3_mult(Rad, Raf, Rdl);
        m3_v(Rdl, taf, tdl);
        for (int k = 0; k < 3; k++) tdl[k] = tad[k] - tdl[k];
        artake_rot_cam(t->info.rotation, M);
        for (int k = 0; k < 9; k++) Rrv[k] = rc->R[k];
        m3_tmul(M, Rrv, Rrs); // the sensor's camera = M^T the video's
        m3t_v(M, trv, trs);
        m3_mul(Rdl, Rrs, R);
        m3_v(Rdl, trs, tr);
        for (int k = 0; k < 3; k++) tr[k] += a->s * tdl[k];
        return;
    }
    // ARCore's pose through the alignment: R = Rad Q^T, t = s tad - R T
    m3_mult(Rad, a->Q, R);
    double rt[3];
    m3_v(R, a->T, rt);
    for (int k = 0; k < 3; k++) tr[k] = a->s * tad[k] - rt[k];
}

// --- Floor and planes ---------------------------------------------------------------------------------------------------

static double plane_area(const ArTakePlane* p) {
    double a = 0;
    if (p->poly_n >= 3) {
        for (int i = 0; i < p->poly_n; i++) {
            int j = (i + 1) % p->poly_n;
            a += (double)p->poly[i * 2] * p->poly[j * 2 + 1] - (double)p->poly[j * 2] * p->poly[i * 2 + 1];
        }
        a = fabs(a) * 0.5;
    }
    if (a <= 0) a = (double)p->ext[0] * p->ext[1];
    return a > 1e-4 ? a : 1e-4;
}

bool artake_floor(const ArTakePlane* p, int n, double nrm[3], double pt[3]) {
    int best = -1;
    double ba = 0;
    for (int i = 0; i < n; i++)
        if (p[i].kind == ARTAKE_PLANE_FLOOR && plane_area(&p[i]) > ba) ba = plane_area(&p[i]), best = i;
    if (best < 0) return false;
    double R[9], P[3], nb[3];
    split_cm(p[best].pose, R, P);
    nb[0] = R[1], nb[1] = R[4], nb[2] = R[7]; // the plane's Y axis
    if (v_norm(nb) < 1e-9) return false;
    double ns[3] = { 0, 0, 0 }, hs = 0, ws = 0;
    for (int i = 0; i < n; i++) {
        if (p[i].kind != ARTAKE_PLANE_FLOOR) continue;
        double Ri[9], Pi[3], ni[3];
        split_cm(p[i].pose, Ri, Pi);
        ni[0] = Ri[1], ni[1] = Ri[4], ni[2] = Ri[7];
        if (v_norm(ni) < 1e-9 || v_dot(ni, nb) < 0.98) continue; // another slope (a ramp)
        double dp[3] = { Pi[0] - P[0], Pi[1] - P[1], Pi[2] - P[2] };
        if (fabs(v_dot(nb, dp)) > 0.10) continue; // another height (a step)
        double w = plane_area(&p[i]);
        for (int k = 0; k < 3; k++) ns[k] += w * ni[k];
        ws += w;
    }
    if (v_norm(ns) < 1e-9) memcpy(ns, nb, sizeof ns);
    for (int i = 0; i < n; i++) { // the heights along the mean normal
        if (p[i].kind != ARTAKE_PLANE_FLOOR) continue;
        double Ri[9], Pi[3], ni[3];
        split_cm(p[i].pose, Ri, Pi);
        ni[0] = Ri[1], ni[1] = Ri[4], ni[2] = Ri[7];
        double dp[3] = { Pi[0] - P[0], Pi[1] - P[1], Pi[2] - P[2] };
        if (v_norm(ni) < 1e-9 || v_dot(ni, nb) < 0.98 || fabs(v_dot(nb, dp)) > 0.10) continue;
        hs += plane_area(&p[i]) * v_dot(ns, Pi);
    }
    double h = ws > 0 ? hs / ws : v_dot(ns, P);
    double off = h - v_dot(ns, P);
    for (int k = 0; k < 3; k++) nrm[k] = ns[k], pt[k] = P[k] + ns[k] * off;
    return true;
}

bool artake_orient_floor(MovieClip* c, const ArTakePlane* p, int n, const ArTakeAlign* a) {
    TrackObject* o = &c->objects[0];
    double na[3], pa[3];
    if (!o->cam_count || !artake_floor(p, n, na, pa)) return false;
    double nr[3], pr[3];
    artake_align_dir(a, na, nr);
    artake_align_point(a, pa, pr);
    v_norm(nr);
    // the cameras above it
    const ReconCamera* rc = &o->cams[0];
    double Rr[9], tr[3] = { rc->t.x, rc->t.y, rc->t.z }, C[3];
    for (int k = 0; k < 9; k++) Rr[k] = rc->R[k];
    m3t_v(Rr, tr, C);
    for (int k = 0; k < 3; k++) C[k] = -C[k];
    double dc[3] = { C[0] - pr[0], C[1] - pr[1], C[2] - pr[2] };
    if (v_dot(dc, nr) < 0)
        for (int k = 0; k < 3; k++) nr[k] = -nr[k];
    // X along the first camera's right, on the floor
    double x[3] = { Rr[0], Rr[1], Rr[2] };
    double dn = v_dot(x, nr);
    for (int k = 0; k < 3; k++) x[k] -= dn * nr[k];
    if (v_norm(x) < 1e-6) {
        double e[3] = { fabs(nr[0]) < 0.9 ? 1.0 : 0.0, fabs(nr[0]) < 0.9 ? 0.0 : 1.0, 0 };
        v_cross(e, nr, x);
        v_norm(x);
    }
    double y[3];
    v_cross(nr, x, y);
    double k = a->s > 1e-12 ? 1.0 / a->s : 1.0;
    mat4 m = mat4_identity();
    for (int col = 0; col < 3; col++) {
        m.m[col * 4 + 0] = (float)(k * x[col]);
        m.m[col * 4 + 1] = (float)(k * y[col]);
        m.m[col * 4 + 2] = (float)(k * nr[col]);
    }
    m.m[12] = (float)(-k * v_dot(x, pr));
    m.m[13] = (float)(-k * v_dot(y, pr));
    m.m[14] = (float)(-k * v_dot(nr, pr));
    o->orient = m;
    return true;
}

// A point of a plane's frame (x, 0, z) in ARCore's world
static void plane_point(const ArTakePlane* p, double x, double z, double out[3]) {
    const float* m = p->pose;
    for (int r = 0; r < 3; r++) out[r] = m[r] * x + m[8 + r] * z + m[12 + r];
}

static void add_polygon(Mesh* m, const MovieClip* c, const ArTakeAlign* a, const ArTakePlane* p) {
    double pts[64][2];
    int n = 0;
    if (p->poly_n >= 3) {
        // at most 64 points (ARCore's are a few dozen): every k-th
        int step = (p->poly_n + 63) / 64;
        for (int i = 0; i < p->poly_n && n < 64; i += step) pts[n][0] = p->poly[i * 2], pts[n][1] = p->poly[i * 2 + 1], n++;
    } else {
        double hx = p->ext[0] > 0 ? p->ext[0] * 0.5 : 0.5, hz = p->ext[1] > 0 ? p->ext[1] * 0.5 : 0.5;
        double r[4][2] = { { -hx, -hz }, { hx, -hz }, { hx, hz }, { -hx, hz } };
        memcpy(pts, r, sizeof r);
        n = 4;
    }
    uint32_t base = (uint32_t)m->vert_count;
    double cx = 0, cz = 0;
    for (int i = 0; i < n; i++) cx += pts[i][0] / n, cz += pts[i][1] / n;
    double X[3];
    plane_point(p, cx, cz, X);
    mesh_add_vert(m, artake_world_point(c, a, X));
    for (int i = 0; i < n; i++) {
        plane_point(p, pts[i][0], pts[i][1], X);
        mesh_add_vert(m, artake_world_point(c, a, X));
    }
    // a fan from the center (the polygon is convex), facing the plane's normal
    double nw[3] = { p->pose[4], p->pose[5], p->pose[6] };
    vec3 nv = artake_world_dir(c, a, nw);
    for (int i = 0; i < n; i++) {
        uint32_t f[3] = { base, base + 1 + (uint32_t)i, base + 1 + (uint32_t)((i + 1) % n) };
        vec3 e1 = v3_sub(m->co[f[1]], m->co[f[0]]), e2 = v3_sub(m->co[f[2]], m->co[f[0]]);
        if (v3_dot(v3_cross(e1, e2), nv) < 0) {
            uint32_t s = f[1];
            f[1] = f[2], f[2] = s;
        }
        mesh_add_face(m, f, 3);
    }
}

int artake_plane_meshes(const MovieClip* c, const ArTakePlane* p, int n, const ArTakeAlign* a, Mesh* out) {
    for (int g = 0; g < 4; g++) mesh_reset(&out[g]);
    int made = 0;
    // the floor: a grid on the floor plane over its polygons, the bundles and the cameras
    double na[3], pa[3];
    if (artake_floor(p, n, na, pa)) {
        vec3 nw = artake_world_dir(c, a, na), ow = artake_world_point(c, a, pa);
        vec3 u = v3_cross(fabsf(nw.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0), nw);
        if (fabsf(nw.z) >= 0.9f) u = v3_cross(nw, v3(0, 1, 0)); // a level floor: u along the world's X
        u = v3_norm(u);
        vec3 v = v3_norm(v3_cross(nw, u));
        float lo[2] = { FLT_MAX, FLT_MAX }, hi[2] = { -FLT_MAX, -FLT_MAX };
#define FLOOR_ADD(P)                                                                                                    \
    do {                                                                                                               \
        vec3 d_ = v3_sub((P), ow);                                                                                     \
        float s_ = v3_dot(d_, u), t_ = v3_dot(d_, v);                                                                  \
        lo[0] = fminf(lo[0], s_), lo[1] = fminf(lo[1], t_), hi[0] = fmaxf(hi[0], s_), hi[1] = fmaxf(hi[1], t_);       \
    } while (0)
        for (int i = 0; i < n; i++) {
            if (p[i].kind != ARTAKE_PLANE_FLOOR) continue;
            made++;
            double X[3];
            if (p[i].poly_n >= 3)
                for (int k = 0; k < p[i].poly_n; k++) {
                    plane_point(&p[i], p[i].poly[k * 2], p[i].poly[k * 2 + 1], X);
                    FLOOR_ADD(artake_world_point(c, a, X));
                }
            else
                for (int k = 0; k < 4; k++) {
                    plane_point(&p[i], (k & 1 ? 0.5 : -0.5) * p[i].ext[0], (k & 2 ? 0.5 : -0.5) * p[i].ext[1], X);
                    FLOOR_ADD(artake_world_point(c, a, X));
                }
        }
        for (int i = 0; i < c->track_count; i++)
            if (c->tracks[i].object == 0 && (c->tracks[i].flags & TRACK_HAS_BUNDLE))
                FLOOR_ADD(mat4_mul_point(c->objects[0].orient, c->tracks[i].bundle));
        for (int i = 0; i < c->objects[0].cam_count; i += 4) {
            mat4 cm;
            if (track_camera_world(c, (float)c->objects[0].cams[i].frame, &cm)) FLOOR_ADD(v3(cm.m[12], cm.m[13], cm.m[14]));
        }
#undef FLOOR_ADD
        float span = fmaxf(hi[0] - lo[0], hi[1] - lo[1]);
        float pad = 0.15f * span;
        lo[0] -= pad, lo[1] -= pad, hi[0] += pad, hi[1] += pad;
        const int N = 16;
        Mesh* m = &out[0];
        for (int j = 0; j <= N; j++)
            for (int i = 0; i <= N; i++) {
                float s = lo[0] + (hi[0] - lo[0]) * i / N, t = lo[1] + (hi[1] - lo[1]) * j / N;
                mesh_add_vert(m, v3_add(ow, v3_add(v3_scale(u, s), v3_scale(v, t))));
            }
        for (int j = 0; j < N; j++)
            for (int i = 0; i < N; i++) {
                uint32_t f[4] = { (uint32_t)(j * (N + 1) + i), (uint32_t)(j * (N + 1) + i + 1),
                                  (uint32_t)((j + 1) * (N + 1) + i + 1), (uint32_t)((j + 1) * (N + 1) + i) };
                mesh_add_face(m, f, 4);
            }
        mesh_rebuild(m);
    }
    for (int i = 0; i < n; i++) {
        int g = p[i].kind == ARTAKE_PLANE_WALL ? 1 : p[i].kind == ARTAKE_PLANE_TABLE ? 2 : p[i].kind == ARTAKE_PLANE_CEILING ? 3 : -1;
        if (g < 0) continue;
        add_polygon(&out[g], c, a, &p[i]);
        made++;
    }
    for (int g = 1; g < 4; g++)
        if (out[g].face_count) mesh_rebuild(&out[g]);
    return made;
}

// --- Light --------------------------------------------------------------------------------------------------------------

void artake_sh_radiance(const float sh[27], const double d[3], float out[3]) {
    double x = d[0], y = d[1], z = d[2];
    // ARCore's basis (HelloAR's kSphericalHarmonicFactors over the cosine lobe: pi, 2pi/3, pi/4)
    double b[9] = { 0.282095, -0.488603 * y, 0.488603 * z, -0.488603 * x, 1.092548 * x * y, -1.092548 * y * z,
                    0.315392 * (3 * z * z - 1), -1.092548 * x * z, 0.546274 * (x * x - y * y) };
    for (int k = 0; k < 3; k++) {
        double s = 0;
        for (int i = 0; i < 9; i++) s += b[i] * sh[i * 3 + k];
        out[k] = s > 0 ? (float)s : 0.0f;
    }
}

static float half_f(uint16_t h) {
    uint32_t s = (uint32_t)(h & 0x8000) << 16, e = (h >> 10) & 0x1f, m = h & 0x3ff, bits;
    if (e == 0) {
        if (!m) bits = s;
        else { // subnormal
            e = 127 - 15 + 1;
            while (!(m & 0x400)) m <<= 1, e--;
            bits = s | (e << 23) | ((m & 0x3ff) << 13);
        }
    } else if (e == 31) bits = s | 0x7f800000u | (m << 13);
    else bits = s | ((e + 127 - 15) << 23) | (m << 13);
    float f;
    memcpy(&f, &bits, sizeof f);
    return f;
}

void artake_cube_radiance(const uint16_t* cube, int n, const double d[3], float out[3]) {
    // OpenGL's cubemap faces (the RealScan's cube_sample)
    double ax = fabs(d[0]), ay = fabs(d[1]), az = fabs(d[2]), sc, tc, ma;
    int face;
    if (ax >= ay && ax >= az) face = d[0] > 0 ? 0 : 1, ma = ax, sc = d[0] > 0 ? -d[2] : d[2], tc = -d[1];
    else if (ay >= az) face = d[1] > 0 ? 2 : 3, ma = ay, sc = d[0], tc = d[1] > 0 ? d[2] : -d[2];
    else face = d[2] > 0 ? 4 : 5, ma = az, sc = d[2] > 0 ? d[0] : -d[0], tc = -d[1];
    if (ma <= 0) ma = 1;
    int x = (int)((sc / ma + 1) * 0.5 * n), y = (int)((tc / ma + 1) * 0.5 * n);
    x = x < 0 ? 0 : x >= n ? n - 1 : x;
    y = y < 0 ? 0 : y >= n ? n - 1 : y;
    const uint16_t* p = cube + ((size_t)face * n * n + (size_t)y * n + x) * 4;
    for (int k = 0; k < 3; k++) {
        float v = half_f(p[k]);
        out[k] = v > 0 && v < 65504.0f ? v : 0.0f;
    }
}

void artake_light_sun(const MovieClip* c, const ArTakeAlign* a, const ArTakeLight* L, ArTakeSun* out) {
    memset(out, 0, sizeof *out);
    double d[3] = { L->main_dir[0], L->main_dir[1], L->main_dir[2] };
    if (v_norm(d) > 1e-9) out->dir = artake_world_dir(c, a, d);
    float mx = fmaxf(L->main_rgb[0], fmaxf(L->main_rgb[1], L->main_rgb[2]));
    out->strength = mx > 0 ? mx : 0;
    for (int k = 0; k < 3; k++) out->color[k] = mx > 1e-9f ? L->main_rgb[k] / mx : 1.0f;
    for (int k = 0; k < 3; k++) out->ambient[k] = fmaxf(0.0f, 0.282095f * L->sh[k]); // the mean radiance
}

void artake_light_hdri(const MovieClip* c, const ArTakeAlign* a, const ArTakeLight* L, const uint16_t* cube, int W,
                       int H, float* rgba) {
    // the world -> ARCore's world rotation: the inverse of (orientation x alignment)'s
    double M[9];
    for (int col = 0; col < 3; col++) {
        double e[3] = { col == 0, col == 1, col == 2 };
        vec3 w = artake_world_dir(c, a, e);
        M[0 * 3 + col] = w.x, M[1 * 3 + col] = w.y, M[2 * 3 + col] = w.z; // ARCore -> world (columns)
    }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            double u = (x + 0.5) / W, v = 1 - (y + 0.5) / H;
            double phi = -(u - 0.5) * 2 * AS_PI, th = (v - 0.5) * AS_PI;
            double dw[3] = { cos(th) * cos(phi), cos(th) * sin(phi), sin(th) }, da[3];
            m3t_v(M, dw, da);
            float* o = rgba + ((size_t)y * W + x) * 4;
            if (cube && L->cube_size) artake_cube_radiance(cube, (int)L->cube_size, da, o);
            else artake_sh_radiance(L->sh, da, o);
            o[3] = 1;
        }
}

// --- The scene ---------------------------------------------------------------------------------------------------------

static int add_object(Scene* s, const char* name, Mesh* m) {
    if (!scene_reserve_objects(s, s->object_count + 1)) {
        mesh_free(m);
        return -1;
    }
    int mi = scene_alloc_mesh(s);
    if (mi < 0) {
        mesh_free(m);
        return -1;
    }
    s->meshes[mi] = *m;
    s->meshes[mi].used = true;
    s->meshes[mi].refcount = 1;
    memset(m, 0, sizeof *m);
    Object* o = scene_new_object(s, OBJ_MESH, name, v3(0, 0, 0));
    if (!o) return -1;
    o->mesh = mi;
    o->is_shadow_catcher = true;
    return (int)(o - s->objects);
}

static void path_join(char* out, size_t cap, const char* dir, const char* name) {
    size_t n = strlen(dir);
    bool sep = n && (dir[n - 1] == '/' || dir[n - 1] == '\\');
    snprintf(out, cap, "%s%s%s", dir, sep ? "" : "/", name);
}

bool artake_setup_scene(Scene* s, int clip_index, int what, const char* hdri_dir, ArSceneReport* r) {
    ArSceneReport local;
    if (!r) r = &local;
    memset(r, 0, sizeof *r);
    TrackingData* td = s->tracking;
    if (!td || clip_index < 0 || clip_index >= td->clip_count) {
        snprintf(r->message, sizeof r->message, "%s", TR("Abra um clipe antes."));
        return false;
    }
    MovieClip* c = &td->clips[clip_index];
    ArTake t;
    if (!artake_of_clip(c, &t)) {
        snprintf(r->message, sizeof r->message, "%s", TR("O clipe não veio de uma tomada do ARCore."));
        return false;
    }
    if (!artake_align(&t, c, &r->align)) {
        artake_free(&t);
        snprintf(r->message, sizeof r->message, "%s", TR("Resolva a câmera antes."));
        return false;
    }
    ArTakePlane* pl = NULL;
    int np = artake_read_planes(t.dir, &pl);
    if ((what & ARSCENE_ORIENT) && artake_orient_floor(c, pl, np, &r->align)) {
        r->oriented = true;
        track_update_keys(s, clip_index); // the scene camera's keys in the new world
    }
    if ((what & ARSCENE_PLANES) && np > 0) {
        Mesh m[4];
        memset(m, 0, sizeof m);
        r->planes = artake_plane_meshes(c, pl, np, &r->align, m);
        const char* names[4] = { TR("Chão do ARCore"), TR("Paredes do ARCore"), TR("Mesas do ARCore"), TR("Teto do ARCore") };
        for (int g = 0; g < 4; g++) {
            if (m[g].face_count && add_object(s, names[g], &m[g]) >= 0) r->objects++;
            else mesh_free(&m[g]);
        }
    }
    artake_planes_free(pl, np);
    ArTakeLight L;
    uint16_t* cube = NULL;
    if ((what & ARSCENE_LIGHT) && artake_read_light(t.dir, &L, &cube)) {
        r->light = true;
        artake_light_sun(c, &r->align, &L, &r->sun);
        s->render.view_transform = VIEW_STANDARD; // the plate is display-referred sRGB (as track_apply_light)
        s->render.exposure = 0;
        if (r->sun.strength > 0 && v3_len(r->sun.dir) > 0.5f) {
            int li = -1;
            for (int i = 0; i < s->object_count; i++)
                if (s->objects[i].type == OBJ_LIGHT && strcmp(s->objects[i].name, TR("Sol do ARCore")) == 0) li = i;
            if (li < 0) {
                li = scene_add_light_type(s, v3(0, 0, 5), LIGHT_SUN);
                if (li >= 0) scene_rename_object(s, li, TR("Sol do ARCore"));
            }
            if (li >= 0) {
                Object* o = &s->objects[li];
                o->light_type = LIGHT_SUN;
                o->light_power_w = r->sun.strength;
                memcpy(o->light_color, r->sun.color, sizeof o->light_color);
                o->light_angle = 0.0262f; // 1.5 degrees, as the video's sun
                float q[4];
                quat_between(v3(0, 0, 1), r->sun.dir, q); // a sun shines along its -Z
                o->rot = mat4_to_euler_xyz(mat4_from_quat(q));
            }
        }
        // the World: the HDRI (the cubemap, else the harmonics), or the ambient color without a file
        int W = L.cube_size >= 64 ? 512 : 256, H = W / 2;
        float* img = malloc(sizeof(float) * 4 * (size_t)W * H);
        if (img) {
            artake_light_hdri(c, &r->align, &L, cube, W, H, img);
            path_join(r->hdri_path, sizeof r->hdri_path, hdri_dir && hdri_dir[0] ? hdri_dir : t.dir, "luz_arcore.hdr");
            r->hdri = hdr_write_radiance(r->hdri_path, img, W, H);
            if (!r->hdri) r->hdri_path[0] = 0;
            free(img);
        }
        if (world_ensure_tree(&s->world, &s->render)) {
            NodeTree* nt = s->world.tree;
            int bg = world_background_node(nt);
            if (bg >= 0) {
                if (r->hdri) {
                    int env = -1;
                    for (int i = 0; i < nt->node_count; i++)
                        if (nt->nodes[i].type == NODE_TEX_ENVIRONMENT) env = i;
                    if (env < 0) env = nodetree_add_node(nt, NODE_TEX_ENVIRONMENT, nt->nodes[bg].x - 260, nt->nodes[bg].y);
                    if (env >= 0) {
                        snprintf(nt->nodes[env].image, sizeof nt->nodes[env].image, "%s", r->hdri_path);
                        nodetree_link(nt, env, 0, bg, 0);
                    }
                } else {
                    for (int k = 0; k < 3; k++) nt->nodes[bg].in[0][k] = r->sun.ambient[k];
                }
                nt->nodes[bg].in[1][0] = 1.0f;
            }
        }
    }
    free(cube);
    artake_free(&t);
    bool did = r->oriented || r->objects > 0 || r->light;
    char part[3][96] = { "", "", "" };
    if (r->oriented) snprintf(part[0], sizeof part[0], "%s", TR("chão, origem e metros do ARCore"));
    if (r->objects) snprintf(part[1], sizeof part[1], TR("%d planos"), r->planes);
    if (r->light) snprintf(part[2], sizeof part[2], "%s", r->hdri ? TR("sol e HDRI do ARCore") : TR("sol do ARCore"));
    if (did)
        snprintf(r->message, sizeof r->message, TR("Cena do ARCore: %s%s%s%s%s (alinhamento: %d quadros)."), part[0],
                 part[0][0] && (part[1][0] || part[2][0]) ? ", " : "", part[1], part[1][0] && part[2][0] ? ", " : "",
                 part[2], r->align.frames);
    else
        snprintf(r->message, sizeof r->message, "%s", TR("A tomada não tem planos nem luz do ARCore."));
    return did;
}

// Crowds: ORCA, optimal reciprocal collision avoidance (crowd_internal.h). The algorithm of van den Berg, Guy, Lin and
// Manocha ("Reciprocal n-Body Collision Avoidance", 2011; the RVO2 library), written again: every neighbor gives a
// half-plane of permitted velocities (the agent takes half the change needed to leave their velocity obstacle over the
// time horizon; a static obstacle all of it), and the new velocity is the one nearest the preferred velocity inside
// every half-plane and the speed circle — a 2D linear program solved incrementally (linear_program2). When the
// half-planes leave nothing (a dense crowd), linear_program3 finds the velocity that violates them the least.
#include "crowd_internal.h"

#include <math.h>

#define ORCA_MAX 64
#define ORCA_EPS 1e-5f

typedef struct Line {
    float px, py; // a point on the line
    float dx, dy; // its direction (unit): the permitted side is on its left
} Line;

static float det2(float ax, float ay, float bx, float by) { return ax * by - ay * bx; }

// The best velocity on line `no` within the circle of `radius` and the lines before it. False when none.
static bool linear_program1(const Line* lines, int no, float radius, float optx, float opty, bool dir_opt, float* rx, float* ry) {
    const Line* L = &lines[no];
    float dot = L->px * L->dx + L->py * L->dy;
    float disc = dot * dot + radius * radius - (L->px * L->px + L->py * L->py);
    if (disc < 0.0f) return false; // the speed circle misses the line
    float sq = sqrtf(disc);
    float tl = -dot - sq, tr = -dot + sq;
    for (int i = 0; i < no; i++) {
        float den = det2(L->dx, L->dy, lines[i].dx, lines[i].dy);
        float num = det2(lines[i].dx, lines[i].dy, L->px - lines[i].px, L->py - lines[i].py);
        if (fabsf(den) <= ORCA_EPS) { // parallel
            if (num < 0.0f) return false;
            continue;
        }
        float t = num / den;
        if (den >= 0.0f) tr = fminf(tr, t); // line i bounds the right
        else tl = fmaxf(tl, t);
        if (tl > tr) return false;
    }
    float t;
    if (dir_opt) t = optx * L->dx + opty * L->dy > 0.0f ? tr : tl;
    else {
        t = L->dx * (optx - L->px) + L->dy * (opty - L->py);
        if (t < tl) t = tl;
        if (t > tr) t = tr;
    }
    *rx = L->px + t * L->dx;
    *ry = L->py + t * L->dy;
    return true;
}

// The velocity nearest opt (or farthest along it with dir_opt) inside the circle and every line: returns n when it
// found one, else the line that failed (the result then holds the best before it).
static int linear_program2(const Line* lines, int n, float radius, float optx, float opty, bool dir_opt, float* rx, float* ry) {
    if (dir_opt) { // opt is a unit direction
        *rx = optx * radius;
        *ry = opty * radius;
    } else if (optx * optx + opty * opty > radius * radius) {
        float l = sqrtf(optx * optx + opty * opty);
        *rx = optx / l * radius;
        *ry = opty / l * radius;
    } else {
        *rx = optx;
        *ry = opty;
    }
    for (int i = 0; i < n; i++) {
        if (det2(lines[i].dx, lines[i].dy, lines[i].px - *rx, lines[i].py - *ry) > 0.0f) { // outside line i
            float tx = *rx, ty = *ry;
            if (!linear_program1(lines, i, radius, optx, opty, dir_opt, rx, ry)) {
                *rx = tx, *ry = ty;
                return i;
            }
        }
    }
    return n;
}

// Infeasible: the velocity that keeps the largest violation of the lines from `begin` on as small as it can (the
// first `obst` lines, static obstacles, stay hard).
static void linear_program3(const Line* lines, int n, int obst, int begin, float radius, float* rx, float* ry) {
    float distance = 0.0f;
    Line proj[ORCA_MAX];
    for (int i = begin; i < n; i++) {
        if (det2(lines[i].dx, lines[i].dy, lines[i].px - *rx, lines[i].py - *ry) <= distance) continue;
        int np = 0;
        for (int k = 0; k < obst && np < ORCA_MAX; k++) proj[np++] = lines[k];
        for (int j = obst; j < i && np < ORCA_MAX; j++) {
            Line l;
            float d = det2(lines[i].dx, lines[i].dy, lines[j].dx, lines[j].dy);
            if (fabsf(d) <= ORCA_EPS) {
                if (lines[i].dx * lines[j].dx + lines[i].dy * lines[j].dy > 0.0f) continue; // same direction
                l.px = 0.5f * (lines[i].px + lines[j].px);
                l.py = 0.5f * (lines[i].py + lines[j].py);
            } else {
                float t = det2(lines[j].dx, lines[j].dy, lines[i].px - lines[j].px, lines[i].py - lines[j].py) / d;
                l.px = lines[i].px + t * lines[i].dx;
                l.py = lines[i].py + t * lines[i].dy;
            }
            float ddx = lines[j].dx - lines[i].dx, ddy = lines[j].dy - lines[i].dy, dl = sqrtf(ddx * ddx + ddy * ddy);
            if (dl < 1e-12f) continue;
            l.dx = ddx / dl;
            l.dy = ddy / dl;
            proj[np++] = l;
        }
        float tx = *rx, ty = *ry;
        // the direction perpendicular to line i, into its permitted side
        if (linear_program2(proj, np, radius, -lines[i].dy, lines[i].dx, true, rx, ry) < np) *rx = tx, *ry = ty;
        distance = det2(lines[i].dx, lines[i].dy, lines[i].px - *rx, lines[i].py - *ry);
    }
}

int crowd_orca_velocity(float px, float py, float vx, float vy, float radius, float vmax, float prefx, float prefy,
                        const CrowdOrcaNb* nb, int n, float horizon, float dt, float* outx, float* outy) {
    Line lines[ORCA_MAX];
    int nl = 0, nobst = 0;
    float inv_h = 1.0f / fmaxf(horizon, 1e-3f), inv_dt = 1.0f / fmaxf(dt, 1e-4f);
    // the static obstacles first (their lines stay hard in linear_program3), then the agents
    for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < n && nl < ORCA_MAX; k++) {
            const CrowdOrcaNb* o = &nb[k];
            if (o->obstacle != (pass == 0)) continue;
            float rpx = o->px - px, rpy = o->py - py;            // relative position
            float rvx = vx - o->vx, rvy = vy - o->vy;            // relative velocity
            float dist2 = rpx * rpx + rpy * rpy;
            float r = radius + o->radius, r2 = r * r;
            float ux, uy, dx, dy;
            if (dist2 > r2) {
                // w: from the cut-off circle's center to the relative velocity
                float wx = rvx - inv_h * rpx, wy = rvy - inv_h * rpy;
                float wl2 = wx * wx + wy * wy;
                float dot1 = wx * rpx + wy * rpy;
                if (dot1 < 0.0f && dot1 * dot1 > r2 * wl2) { // onto the cut-off circle
                    float wl = sqrtf(wl2);
                    float nx = wx / wl, ny = wy / wl;
                    dx = ny, dy = -nx;
                    ux = (r * inv_h - wl) * nx;
                    uy = (r * inv_h - wl) * ny;
                } else { // onto a leg of the cone
                    float leg = sqrtf(dist2 - r2);
                    if (det2(rpx, rpy, wx, wy) > 0.0f) { // the left leg
                        dx = (rpx * leg - rpy * r) / dist2;
                        dy = (rpx * r + rpy * leg) / dist2;
                    } else { // the right one
                        dx = -(rpx * leg + rpy * r) / dist2;
                        dy = -(-rpx * r + rpy * leg) / dist2;
                    }
                    float dot2 = rvx * dx + rvy * dy;
                    ux = dot2 * dx - rvx;
                    uy = dot2 * dy - rvy;
                }
            } else { // already touching: apart within this step
                float wx = rvx - inv_dt * rpx, wy = rvy - inv_dt * rpy;
                float wl = sqrtf(wx * wx + wy * wy);
                float nx = wl > 1e-9f ? wx / wl : 1.0f, ny = wl > 1e-9f ? wy / wl : 0.0f;
                dx = ny, dy = -nx;
                ux = (r * inv_dt - wl) * nx;
                uy = (r * inv_dt - wl) * ny;
            }
            float share = o->obstacle || o->moving ? 1.0f : 0.5f; // reciprocal: each agent takes half
            lines[nl].px = vx + share * ux;
            lines[nl].py = vy + share * uy;
            lines[nl].dx = dx;
            lines[nl].dy = dy;
            nl++;
            if (o->obstacle) nobst++;
        }
    float rx, ry;
    int fail = linear_program2(lines, nl, vmax, prefx, prefy, false, &rx, &ry);
    if (fail < nl) linear_program3(lines, nl, nobst, fail, vmax, &rx, &ry);
    *outx = rx;
    *outy = ry;
    return nl;
}

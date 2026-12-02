// The Grease Pencil stroke's screen-space filters (gpencil_stroke.h).
#include "gpencil_stroke.h"

#include <math.h>
#include <string.h>

void gp_stabilizer_reset(GpStabilizer* st) { memset(st, 0, sizeof *st); }

bool gp_stabilizer_step(GpStabilizer* st, float radius_px, float factor, const GpInputSample* in, GpInputSample* out) {
    GpInputSample s = *in;
    if (st->started && radius_px > 0.0f) {
        float dx = s.x - st->last.x, dy = s.y - st->last.y;
        if (dx * dx + dy * dy < radius_px * radius_px) return false;
        s.x += (st->last.x - s.x) * factor;
        s.y += (st->last.y - s.y) * factor;
        s.pressure += (st->last.pressure - s.pressure) * factor;
    }
    st->started = true;
    st->last = s;
    *out = s;
    return true;
}

// One Jacobi pass over [lo, hi] (the neighbors' values from before the pass); the first index that moved, none: hi + 1
static int smooth_pass(GpInputSample* p, int lo, int hi, float factor) {
    int first = hi + 1;
    if (lo > hi) return first;
    GpInputSample before = p[lo - 1];
    for (int i = lo; i <= hi; i++) {
        GpInputSample was = p[i];
        const GpInputSample* after = &p[i + 1];
        p[i].x += factor * ((before.x + after->x) * 0.5f - was.x);
        p[i].y += factor * ((before.y + after->y) * 0.5f - was.y);
        float pr = was.pressure + factor * ((before.pressure + after->pressure) * 0.5f - was.pressure);
        p[i].pressure = pr < 0.0f ? 0.0f : pr > 1.0f ? 1.0f : pr;
        if (i < first && (p[i].x != was.x || p[i].y != was.y || p[i].pressure != was.pressure)) first = i;
        before = was;
    }
    return first;
}

int gp_active_smooth(GpInputSample* p, int n, int from, float factor) {
    if (!(factor > 0.0f) || n < 3) return n;
    int lo = from > 1 ? from : 1;
    int first = smooth_pass(p, lo, n - 2, factor);
    return first <= n - 2 ? first : n;
}

void gp_smooth_stroke(GpInputSample* p, int n, float factor, int steps) {
    if (!(factor > 0.0f)) return;
    for (int k = 0; k < steps; k++) smooth_pass(p, 1, n - 2, factor);
}

int gp_simplify(const GpInputSample* p, int n, float tol_px, float radius_px, bool pressure_radius, bool pressure_strength,
                uint8_t* keep, int* work) {
    if (n <= 0) return 0;
    if (!(tol_px > 0.0f) || n < 3) {
        memset(keep, 1, (size_t)n);
        return n;
    }
    memset(keep, 0, (size_t)n);
    keep[0] = keep[n - 1] = 1;
    int kept = 2, depth = 0, a = 0;
    work[depth++] = n - 1; // the ends of the chords still open, the nearest on top; the current one starts at a
    float inv_tol = 1.0f / tol_px, r_tol = pressure_radius ? radius_px * inv_tol : 0.0f;
    float o_tol = pressure_strength ? 1.0f / GP_SIMPLIFY_OPACITY_TOL : 0.0f;
    while (depth) {
        int b = work[depth - 1];
        float ax = p[a].x, ay = p[a].y, dx = p[b].x - ax, dy = p[b].y - ay, len2 = dx * dx + dy * dy;
        float inv = len2 > 1e-12f ? 1.0f / len2 : 0.0f;
        float pa = p[a].pressure, dp = p[b].pressure - pa;
        float worst = 1.0f; // the errors in units of their tolerances: above 1 a point cannot go
        int at = -1;
        for (int i = a + 1; i < b; i++) {
            float u = ((p[i].x - ax) * dx + (p[i].y - ay) * dy) * inv;
            u = u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;
            float ex = ax + dx * u - p[i].x, ey = ay + dy * u - p[i].y;
            float e = (ex * ex + ey * ey) * inv_tol * inv_tol;
            e = e > worst * worst ? sqrtf(e) : 0.0f;
            float off = fabsf(pa + dp * u - p[i].pressure);
            float er = off * r_tol, eo = off * o_tol;
            if (er > e) e = er;
            if (eo > e) e = eo;
            if (e > worst) worst = e, at = i;
        }
        if (at >= 0) {
            keep[at] = 1;
            kept++;
            work[depth++] = at;
        } else {
            a = b;
            depth--;
        }
    }
    return kept;
}

int gp_compact(GpInputSample* p, int n, const uint8_t* keep) {
    int out = 0;
    for (int i = 0; i < n; i++)
        if (keep[i]) p[out++] = p[i];
    return out;
}

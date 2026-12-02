// Spline Wrap (plan item I28; Cinema 4D's deformer, Blender's Curve modifier): the object is bent along a curve. One of
// the object's axes is laid along the curve; the other two stay across it, carried by a frame that follows the curve
// without twisting (each step turns the frame only as much as the curve turns).
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mod_deform.h"
#include "mod_mesh.h"
#include "mod_ops.h"

static float axis_of(vec3 p, int a) { return a == 0 ? p.x : a == 1 ? p.y : p.z; }

bool mod_splinewrap(const Mesh* in, Mesh* out, const SplineWrapSettings* ss, const vec3* pts, uint32_t count, bool closed, bool keep_groups) {
    (void)keep_groups; // the copy carries everything
    memset(out, 0, sizeof *out);
    if (!in->vert_count || !pts || count < 2 || ss->envelope == 0.0f) return false;
    int g = dfm_group(in, ss->vgroup);
    if (g == -2) return false;
    int ax = ss->axis < 0 || ss->axis > 2 ? 0 : ss->axis, a1 = (ax + 1) % 3, a2 = (ax + 2) % 3;
    // the curve: lengths and a frame at each point
    float* len = malloc(sizeof *len * count);
    vec3* tan = malloc(sizeof *tan * count);
    vec3* nor = malloc(sizeof *nor * count);
    if (!len || !tan || !nor) {
        free(len), free(tan), free(nor);
        return false;
    }
    len[0] = 0.0f;
    for (uint32_t i = 1; i < count; i++) len[i] = len[i - 1] + v3_len(v3_sub(pts[i], pts[i - 1]));
    float total = len[count - 1];
    if (total <= 1e-9f) {
        free(len), free(tan), free(nor);
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        vec3 a = pts[i > 0 ? i - 1 : (closed ? count - 2 : 0)], b = pts[i + 1 < count ? i + 1 : (closed ? 1 : count - 1)];
        tan[i] = v3_norm(v3_sub(b, a));
        if (v3_len(tan[i]) < 0.5f) tan[i] = i ? tan[i - 1] : v3(1, 0, 0);
    }
    // the first frame: the object's second axis, made square to the curve; then carried along
    vec3 up = a1 == 0 ? v3(1, 0, 0) : a1 == 1 ? v3(0, 1, 0) : v3(0, 0, 1);
    vec3 n0 = v3_sub(up, v3_scale(tan[0], v3_dot(up, tan[0])));
    if (v3_len(n0) < 1e-4f) {
        up = a2 == 0 ? v3(1, 0, 0) : a2 == 1 ? v3(0, 1, 0) : v3(0, 0, 1);
        n0 = v3_sub(up, v3_scale(tan[0], v3_dot(up, tan[0])));
    }
    nor[0] = v3_norm(n0);
    for (uint32_t i = 1; i < count; i++) {
        vec3 n = v3_sub(nor[i - 1], v3_scale(tan[i], v3_dot(nor[i - 1], tan[i])));
        nor[i] = v3_len(n) > 1e-6f ? v3_norm(n) : nor[i - 1];
    }
    // the object's extent along its axis
    float lo = FLT_MAX, hi = -FLT_MAX;
    for (uint32_t v = 0; v < in->vert_count; v++) {
        float c = axis_of(in->co[v], ax);
        lo = fminf(lo, c), hi = fmaxf(hi, c);
    }
    float span = hi - lo;
    if (!mod_deform_begin(out, in)) {
        free(len), free(tan), free(nor);
        return false;
    }
    float from = ss->from, to = ss->to;
    if (to <= from) from = 0.0f, to = 1.0f;
    for (uint32_t v = 0; v < in->vert_count; v++) {
        float w = ss->envelope * dfm_weight(in, g, ss->invert_vgroup, v);
        if (w == 0.0f) continue;
        vec3 p = in->co[v];
        float c = axis_of(p, ax);
        // where along the curve: the object's length kept, or the object stretched over the chosen part of the curve
        float s = ss->keep_length ? (c - lo) + ss->offset * total : total * (from + (to - from) * (span > 1e-9f ? (c - lo) / span : 0.0f) + ss->offset);
        if (closed) {
            s = fmodf(s, total);
            if (s < 0.0f) s += total;
        }
        vec3 pos, t, n;
        if (s <= 0.0f) { // before the start: straight on along the first tangent
            pos = v3_add(pts[0], v3_scale(tan[0], s)), t = tan[0], n = nor[0];
        } else if (s >= total) {
            pos = v3_add(pts[count - 1], v3_scale(tan[count - 1], s - total)), t = tan[count - 1], n = nor[count - 1];
        } else {
            uint32_t a = 0, b = count - 1;
            while (b - a > 1) {
                uint32_t m = (a + b) / 2;
                if (len[m] <= s) a = m;
                else b = m;
            }
            float seg = len[b] - len[a], f = seg > 1e-12f ? (s - len[a]) / seg : 0.0f;
            pos = v3_add(pts[a], v3_scale(v3_sub(pts[b], pts[a]), f));
            t = v3_norm(v3_add(v3_scale(tan[a], 1.0f - f), v3_scale(tan[b], f)));
            vec3 nn = v3_add(v3_scale(nor[a], 1.0f - f), v3_scale(nor[b], f));
            nn = v3_sub(nn, v3_scale(t, v3_dot(nn, t)));
            n = v3_len(nn) > 1e-6f ? v3_norm(nn) : nor[a];
        }
        vec3 bi = v3_cross(t, n);
        vec3 q = v3_add(pos, v3_add(v3_scale(n, axis_of(p, a1)), v3_scale(bi, axis_of(p, a2))));
        out->co[v] = v3_add(p, v3_scale(v3_sub(q, p), w));
    }
    free(len), free(tan), free(nor);
    return mod_deform_end(out, true); // the normals follow the bent positions
}

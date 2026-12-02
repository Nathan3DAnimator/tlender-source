// Wire deformer (plan item I21), after the published idea of wires (Singh and Fiume, "Wires: a geometric deformation
// technique", 1998): a curve pulls the mesh near it. Two curves of the same layout take part: the base wire (the
// curve's shape at rest) and the wire (the curve as it is now). Each vertex finds the nearest point of the base wire;
// within the Dropoff Distance of it, the vertex takes the motion of that point of the curve: it is carried to the same
// place along the wire, its offset from the curve turned by the rotation that takes the base's tangent there to the
// wire's (times Rotation) and scaled by Scale; the strength falls from 1 on the curve to 0 at the dropoff distance by
// the falloff curve.
// The curves arrive as polylines in the object's space (the evaluated points of each spline, a closed spline with its
// first point again at the end), the same number of points in both.
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mod_deform.h"
#include "mod_mesh.h"
#include "mod_ops.h"

// The polyline's direction at point j of a spline [a, b) (the chord between its neighbors; a closed one wraps).
static vec3 wire_tangent(const vec3* p, uint32_t a, uint32_t b, bool closed, uint32_t j) {
    uint32_t prev = j > a ? j - 1 : (closed && b - a > 2 ? b - 2 : j);
    uint32_t next = j + 1 < b ? j + 1 : (closed && b - a > 2 ? a + 1 : j);
    vec3 t = v3_sub(p[next], p[prev]);
    float l = v3_len(t);
    return l > 1e-12f ? v3_scale(t, 1.0f / l) : v3(0, 0, 0);
}

// v turned around `axis` (unit) by the angle whose sine and cosine are given (Rodrigues' formula).
static vec3 wire_rotate(vec3 v, vec3 axis, float sn, float cs) {
    return v3_add(v3_add(v3_scale(v, cs), v3_scale(v3_cross(axis, v), sn)), v3_scale(axis, v3_dot(axis, v) * (1.0f - cs)));
}

bool mod_wire(const Mesh* in, Mesh* out, const WireSettings* ws, const vec3* base, const vec3* wire, const uint32_t* spline_start,
              uint32_t spline_count, const uint8_t* spline_closed, bool keep_groups) {
    (void)keep_groups; // the copy carries everything
    memset(out, 0, sizeof *out);
    if (!in->vert_count || !base || !wire || !spline_count || ws->envelope == 0.0f || ws->dropoff <= 0.0f) return false;
    int g = dfm_group(in, ws->vgroup);
    if (g == -2) return false;
    uint32_t total = spline_start[spline_count];
    vec3 bmin = v3(FLT_MAX, FLT_MAX, FLT_MAX), bmax = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (uint32_t i = 0; i < total; i++) bmin = v3_min(bmin, base[i]), bmax = v3_max(bmax, base[i]);
    if (!mod_deform_begin(out, in)) return false;
    bool moved = false;
    float r = ws->dropoff;
    for (uint32_t v = 0; v < in->vert_count; v++) {
        float w = ws->envelope * dfm_weight(in, g, ws->invert_vgroup, v);
        if (w == 0.0f) continue;
        vec3 p = in->co[v];
        if (p.x < bmin.x - r || p.y < bmin.y - r || p.z < bmin.z - r || p.x > bmax.x + r || p.y > bmax.y + r || p.z > bmax.z + r) continue;
        // the nearest point of the base wire: spline, segment and place along it
        float best = FLT_MAX, bt = 0.0f;
        uint32_t bs = 0, bj = 0;
        for (uint32_t s = 0; s < spline_count; s++)
            for (uint32_t j = spline_start[s]; j + 1 < spline_start[s + 1]; j++) {
                vec3 e = v3_sub(base[j + 1], base[j]);
                float ee = v3_dot(e, e), t = ee > 1e-20f ? v3_dot(v3_sub(p, base[j]), e) / ee : 0.0f;
                t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
                vec3 q = v3_add(base[j], v3_scale(e, t));
                float d = v3_dot(v3_sub(p, q), v3_sub(p, q));
                if (d < best) best = d, bs = s, bj = j, bt = t;
            }
        if (best == FLT_MAX) continue;
        float dist = sqrtf(best);
        if (dist > r) continue;
        w *= dfm_falloff(ws->falloff, dist / r);
        if (w == 0.0f) continue;
        uint32_t a = spline_start[bs], b = spline_start[bs + 1];
        bool closed = spline_closed && spline_closed[bs];
        vec3 on_base = v3_add(base[bj], v3_scale(v3_sub(base[bj + 1], base[bj]), bt));
        vec3 on_wire = v3_add(wire[bj], v3_scale(v3_sub(wire[bj + 1], wire[bj]), bt));
        vec3 off0 = v3_sub(p, on_base), off = off0;
        if (ws->rotation != 0.0f) { // the turn from the base's direction there to the wire's
            vec3 tb = v3_add(v3_scale(wire_tangent(base, a, b, closed, bj), 1.0f - bt), v3_scale(wire_tangent(base, a, b, closed, bj + 1), bt));
            vec3 tw = v3_add(v3_scale(wire_tangent(wire, a, b, closed, bj), 1.0f - bt), v3_scale(wire_tangent(wire, a, b, closed, bj + 1), bt));
            float lb = v3_len(tb), lw = v3_len(tw);
            if (lb > 1e-6f && lw > 1e-6f) {
                tb = v3_scale(tb, 1.0f / lb), tw = v3_scale(tw, 1.0f / lw);
                vec3 axis = v3_cross(tb, tw);
                float sn = v3_len(axis), cs = v3_dot(tb, tw);
                if (sn > 1e-7f) {
                    float ang = atan2f(sn, cs) * ws->rotation;
                    off = wire_rotate(off, v3_scale(axis, 1.0f / sn), sinf(ang), cosf(ang));
                }
            }
        }
        // how far the point of the curve went, plus how the offset changed (both exactly zero for a wire at rest)
        vec3 d = v3_add(v3_sub(on_wire, on_base), v3_sub(v3_scale(off, ws->scale), off0));
        if (d.x == 0.0f && d.y == 0.0f && d.z == 0.0f) continue;
        out->co[v] = v3_add(p, v3_scale(d, w));
        moved = true;
    }
    return mod_deform_end(out, moved);
}

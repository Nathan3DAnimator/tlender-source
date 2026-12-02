// Nonlinear deformer (plan item I21): Bend, Twist, Flare, Squash, Sine and Wave, the six of the studio packages, as
// one modifier with a mode. The deformation runs in the space of a handle (another object's frame, or the object's own
// axes): `a` is the coordinate along the deformer's axis and (b, c) the two across it, in cyclic order (axis Z: a = z,
// b = x, c = y). The Low and High bounds limit it along the axis; outside them the mesh follows rigidly what happens
// at the bound.
//  - Bend: the axis becomes an arc of circle in the (a, b) plane. Curvature is the angle between the two bounds; the
//    arc keeps the length of the axis and passes through the handle's origin, where it stays tangent to the axis.
//  - Twist: a rotation around the axis that goes from Start Angle at the low bound to End Angle at the high bound.
//  - Flare: the cross-section is scaled, from Start Flare at the low bound to End Flare at the high bound, plus Curve
//    times a half sine between them (a bulge or a waist).
//  - Squash: the length between the bounds is scaled about the handle's origin by 1 + Factor (Factor < 0: divided by
//    1 - Factor), and the cross-section by the inverse square root of that (the volume of the middle is kept) where
//    Max Expand Position says, falling to no change at the two bounds; Expand scales that swelling.
//  - Sine: a sine wave along the axis moves the points along b.
//  - Wave: a circular ripple around the axis moves the points along the axis; the bounds are the radii where it acts.
#include <math.h>
#include <string.h>

#include "mod_deform.h"
#include "mod_mesh.h"
#include "mod_ops.h"

int dfm_group(const Mesh* in, const char* vgroup) {
    if (!vgroup || !vgroup[0]) return -1;
    int g = mesh_vgroup_find(in, vgroup);
    return g >= 0 ? g : -2;
}

// The amplitude along the bounds (Sine) or the radius (Wave). e: 0 where the wave is whole, 1 where Dropoff 1 ends it.
static float nl_dropoff(float dropoff, float e) {
    if (dropoff >= 0.0f) return 1.0f - dropoff * e;
    return 1.0f + dropoff * (1.0f - e);
}

// One point in the handle's axes: a along the deformer's axis, b and c across.
static void nl_point(const NonlinearSettings* ns, float lo, float hi, float* pa, float* pb, float* pc) {
    float a = *pa, b = *pb, c = *pc;
    float tc = a < lo ? lo : a > hi ? hi : a;
    float u = (tc - lo) / (hi - lo);
    switch (ns->mode) {
    case NONLIN_BEND: {
        float k = ns->curvature / (hi - lo); // radians per unit of the axis
        if (fabsf(k) < 1e-6f) return;
        float th = k * tc, r = 1.0f / k, sn = sinf(th), cs = cosf(th), rest = a - tc;
        *pa = (r - b) * sn + rest * cs;
        *pb = r - (r - b) * cs + rest * sn;
        return;
    }
    case NONLIN_TWIST: {
        float ang = ns->start_angle + (ns->end_angle - ns->start_angle) * u, sn = sinf(ang), cs = cosf(ang);
        *pb = b * cs - c * sn;
        *pc = b * sn + c * cs;
        return;
    }
    case NONLIN_FLARE: {
        float bulge = ns->curve * sinf(TL_PI * u);
        *pb = b * (ns->start_flare_b + (ns->end_flare_b - ns->start_flare_b) * u + bulge);
        *pc = c * (ns->start_flare_c + (ns->end_flare_c - ns->start_flare_c) * u + bulge);
        return;
    }
    case NONLIN_SQUASH: {
        float sa = ns->factor >= 0.0f ? 1.0f + ns->factor : 1.0f / (1.0f - ns->factor);
        float m = ns->max_expand_pos < 0.01f ? 0.01f : ns->max_expand_pos > 0.99f ? 0.99f : ns->max_expand_pos;
        float d = u < m ? (u - m) / m : (u - m) / (1.0f - m);
        float sc = 1.0f + ns->expand * (1.0f - d * d) * (1.0f / sqrtf(sa) - 1.0f);
        *pa = tc * sa + (a - tc);
        *pb = b * sc;
        *pc = c * sc;
        return;
    }
    case NONLIN_SINE: {
        float wl = fabsf(ns->wavelength) < 1e-6f ? 1e-6f : ns->wavelength;
        *pb = b + ns->amplitude * nl_dropoff(ns->dropoff, fabsf(2.0f * u - 1.0f)) * sinf(2.0f * TL_PI * (tc / wl + ns->offset));
        return;
    }
    default: { // Wave
        float rlo = lo > 0.0f ? lo : 0.0f, r = sqrtf(b * b + c * c);
        if (hi - rlo < 1e-6f) return;
        float rc = r < rlo ? rlo : r > hi ? hi : r;
        float wl = fabsf(ns->wavelength) < 1e-6f ? 1e-6f : ns->wavelength;
        *pa = a + ns->amplitude * nl_dropoff(ns->dropoff, (rc - rlo) / (hi - rlo)) * sinf(2.0f * TL_PI * (rc / wl + ns->offset));
        return;
    }
    }
}

bool mod_nonlinear(const Mesh* in, Mesh* out, const NonlinearSettings* ns, mat4 handle_frame, bool keep_groups) {
    (void)keep_groups; // the copy carries everything
    memset(out, 0, sizeof *out);
    if (!in->vert_count || ns->envelope == 0.0f || ns->mode > NONLIN_WAVE) return false;
    if (ns->mode != NONLIN_WAVE && ns->high - ns->low < 1e-6f) return false;
    int g = dfm_group(in, ns->vgroup);
    if (g == -2) return false;
    mat4 to_handle;
    if (!mat4_inverse(handle_frame, &to_handle)) return false;
    if (!mod_deform_begin(out, in)) return false;
    int ia = ns->axis % 3, ib = (ia + 1) % 3, ic = (ia + 2) % 3;
    bool moved = false;
    for (uint32_t v = 0; v < in->vert_count; v++) {
        float w = ns->envelope * dfm_weight(in, g, ns->invert_vgroup, v);
        if (w == 0.0f) continue;
        vec3 q = mat4_mul_point(to_handle, in->co[v]);
        float x[3] = { q.x, q.y, q.z };
        nl_point(ns, ns->low, ns->high, &x[ia], &x[ib], &x[ic]);
        vec3 d = v3_sub(mat4_mul_point(handle_frame, v3(x[0], x[1], x[2])), in->co[v]);
        if (d.x == 0.0f && d.y == 0.0f && d.z == 0.0f) continue;
        out->co[v] = v3_add(in->co[v], v3_scale(d, w));
        moved = true;
    }
    return mod_deform_end(out, moved);
}

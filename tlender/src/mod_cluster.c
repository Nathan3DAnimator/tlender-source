// Cluster and Soft Mod deformers (plan item I21): both move the vertices by the motion of a handle (another object)
// since it was bound. The handle's frame in the object's space was `bind` then and is `handle_frame` now; the motion is
// handle_frame * inverse(bind), so moving, rotating or scaling the handle carries the vertices with it and a handle
// that has not moved since the bind changes nothing.
//  - Cluster: every vertex takes the motion times its weight (the vertex group) times the envelope.
//  - Soft Mod: the motion fades with the distance to the falloff center, down to nothing at the falloff radius, by one
//    of the falloff curves; no vertex group is needed.
// The blend is of the positions (where the vertex is, where the motion takes it), not of the transform: a half weight
// on a rotated handle is halfway along the chord, not along the arc.
#include <math.h>
#include <string.h>

#include "mod_deform.h"
#include "mod_mesh.h"
#include "mod_ops.h"

float dfm_falloff(int curve, float x) {
    if (x <= 0.0f) return 1.0f;
    if (x >= 1.0f) return curve == DFALL_CONSTANT && x == 1.0f ? 1.0f : 0.0f;
    float t = 1.0f - x;
    switch (curve) {
    case DFALL_LINEAR: return t;
    case DFALL_SPHERE: return sqrtf(1.0f - x * x);
    case DFALL_ROOT: return sqrtf(t);
    case DFALL_SHARP: return t * t;
    case DFALL_CONSTANT: return 1.0f;
    default: return t * t * (3.0f - 2.0f * t); // Smooth
    }
}

// The handle's motion since the bind; false when there is none to speak of (or the bind can't be inverted).
static bool handle_motion(mat4 bind, mat4 now, mat4* out) {
    mat4 inv;
    if (!mat4_inverse(bind, &inv)) return false;
    *out = mat4_mul(now, inv);
    return true;
}

bool mod_cluster(const Mesh* in, Mesh* out, const ClusterSettings* cs, mat4 handle_frame, bool keep_groups) {
    (void)keep_groups; // the copy carries everything
    memset(out, 0, sizeof *out);
    if (!in->vert_count || !cs->bound || cs->envelope == 0.0f) return false;
    int g = dfm_group(in, cs->vgroup);
    mat4 motion;
    if (g == -2 || !handle_motion(cs->bind, handle_frame, &motion)) return false;
    if (!mod_deform_begin(out, in)) return false;
    bool moved = false;
    for (uint32_t v = 0; v < in->vert_count; v++) {
        float w = cs->envelope * dfm_weight(in, g, cs->invert_vgroup, v);
        if (w == 0.0f) continue;
        vec3 d = v3_sub(mat4_mul_point(motion, in->co[v]), in->co[v]);
        if (d.x == 0.0f && d.y == 0.0f && d.z == 0.0f) continue;
        out->co[v] = v3_add(in->co[v], v3_scale(d, w));
        moved = true;
    }
    return mod_deform_end(out, moved);
}

bool mod_softmod(const Mesh* in, Mesh* out, const SoftModSettings* ss, mat4 handle_frame, bool keep_groups) {
    (void)keep_groups;
    memset(out, 0, sizeof *out);
    if (!in->vert_count || !ss->bound || ss->envelope == 0.0f || ss->radius <= 0.0f) return false;
    int g = dfm_group(in, ss->vgroup);
    mat4 motion;
    if (g == -2 || !handle_motion(ss->bind, handle_frame, &motion)) return false;
    if (!mod_deform_begin(out, in)) return false;
    bool moved = false;
    for (uint32_t v = 0; v < in->vert_count; v++) {
        float dist = v3_len(v3_sub(in->co[v], ss->center));
        if (dist > ss->radius) continue;
        float w = ss->envelope * dfm_weight(in, g, ss->invert_vgroup, v) * dfm_falloff(ss->falloff, dist / ss->radius);
        if (w == 0.0f) continue;
        vec3 d = v3_sub(mat4_mul_point(motion, in->co[v]), in->co[v]);
        if (d.x == 0.0f && d.y == 0.0f && d.z == 0.0f) continue;
        out->co[v] = v3_add(in->co[v], v3_scale(d, w));
        moved = true;
    }
    return mod_deform_end(out, moved);
}

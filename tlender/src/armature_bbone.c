// Bendy Bones (Blender's B-Bones): the bone bends along a cubic Bézier from its head to its tail, split into
// segments. Like Blender's BKE_pchan_bbone_spline_setup: the handles come from the neighbour bones (or custom
// handle bones) and the shape values (curve, roll, ease, scale) of the rest pose plus the pose channel's, the curve is
// sampled at points equally spaced along it, and every joint between segments gets a matrix (bone space). The
// Armature modifier blends the two joints around each vertex (armature_deform).
#include <stdlib.h>
#include <string.h>

#include "armature.h"

#define TEMP_SEGMENTS TL_BBONE_MAX_SEGMENTS // the first pass of the arc length (Blender: MAX_BBONE_SUBDIV)

// Blender's BBoneSplineParameters
typedef struct BBParams {
    int segments;
    float length;
    bool do_scale;       // non-uniform pose scale: the curve is built unscaled, the matrices corrected
    vec3 scale;
    bool use_prev, prev_bbone, use_next, next_bbone;
    vec3 prev_h, next_h; // handle points in bone space
    mat4 prev_mat, next_mat;
    float ease1, ease2, roll1, roll2;
    vec3 scale_in, scale_out;
    float curve_in_x, curve_in_z, curve_out_x, curve_out_z;
} BBParams;

static vec3 mat_col(mat4 m, int c) { return v3(m.m[c * 4], m.m[c * 4 + 1], m.m[c * 4 + 2]); }
static vec3 mat_pos(mat4 m) { return v3(m.m[12], m.m[13], m.m[14]); }
static vec3 mat_size(mat4 m) { return v3(v3_len(mat_col(m, 0)), v3_len(mat_col(m, 1)), v3_len(mat_col(m, 2))); }

static mat4 mat_inv(mat4 m) {
    mat4 r;
    return mat4_inverse(m, &r) ? r : mat4_identity();
}

static mat4 normalized_axes(mat4 m) {
    for (int c = 0; c < 3; c++) {
        vec3 v = mat_col(m, c);
        float l = v3_len(v);
        if (l > 1e-20f)
            for (int r = 0; r < 3; r++) m.m[c * 4 + r] /= l;
    }
    return m;
}

// Blender's vec_roll_to_mat3 as a mat4 without translation.
static mat4 vec_roll(vec3 axis, float roll) { return bone_rest_matrix(v3(0, 0, 0), axis, roll); }

// Blender's mat3_vec_to_roll: the twist about vec that turns the zero-roll frame of vec into mat.
static float mat_vec_to_roll(mat4 mat, vec3 vec) {
    mat4 vm = vec_roll(vec, 0.0f);
    mat4 m3 = mat;
    m3.m[12] = m3.m[13] = m3.m[14] = 0.0f;
    mat4 rm = normalized_axes(mat4_mul(mat_inv(vm), m3));
    float q[4];
    quat_from_mat4(rm, q);
    return 2.0f * atan2f(q[2], q[0]);
}

static float interpf(float target, float origin, float fac) { return fac * target + (1.0f - fac) * origin; }

// Blender's cubic_tangent_factor_circle_v3: the handle length that makes a Bézier close to a circular arc.
static float circle_factor(vec3 l, vec3 r) {
    const float eps = 1e-5f;
    float d = v3_dot(l, r);
    if (d > 1.0f - eps) return (1.0f / 3.0f) * 0.75f;
    if (d < -1.0f + eps) return 0.5f;
    float angle = acosf(d) / 2.0f, s = sinf(angle), c = cosf(angle);
    return ((1.0f - c) / (s * 2.0f)) / s;
}

// The pose bone's local channel matrix (Blender's BKE_armature_mat_pose_to_bone of its pose matrix).
static mat4 bone_local(const Armature* a, int b) { return armature_pose_to_local(a, b, a->bones[b].pose); }

// Blender's BKE_pchan_bbone_spline_params_get (rest: the Edit Mode shape, else the pose).
static void bbone_params(const Armature* a, int bi, bool rest, BBParams* p) {
    const Bone* b = &a->bones[bi];
    memset(p, 0, sizeof *p);
    p->segments = b->bbone_segments;
    p->length = b->length;
    if (!rest) {
        vec3 s = mat_size(b->pose);
        if (fabsf(s.x - s.y) > 1e-6f || fabsf(s.y - s.z) > 1e-6f) {
            p->do_scale = true;
            p->scale = s;
        }
    }
    int prev = b->bbone_prev, next = b->bbone_next;
    mat4 imat = mat_inv(rest ? b->rest : (p->do_scale ? normalized_axes(b->pose) : b->pose));
    vec3 head = rest ? b->head : bone_pose_head(b), tail = rest ? b->tail : bone_pose_tail(b);
    vec3 prev_scale = v3(1, 1, 1), next_scale = v3(1, 1, 1);
    if (prev >= 0) {
        const Bone* h = &a->bones[prev];
        int type = b->bbone_handle_type[0];
        p->use_prev = true;
        vec3 h1;
        bool done = false;
        if (type == BBHANDLE_RELATIVE) {
            if (rest) {
                p->prev_h = v3(0, 0, 0);
                done = true;
            } else {
                h1 = v3_sub(head, v3_sub(bone_pose_head(h), h->head));
            }
        } else if (type == BBHANDLE_TANGENT) {
            h1 = rest ? v3_sub(b->head, v3_sub(h->tail, h->head)) : v3_sub(head, v3_sub(bone_pose_tail(h), bone_pose_head(h)));
        } else {
            p->prev_bbone = h->bbone_segments > 1;
            h1 = rest ? h->head : bone_pose_head(h);
        }
        if (!done) p->prev_h = mat4_mul_point(imat, h1);
        // Blender reads the handle's roll and local scale only when it is not a B-Bone joined smoothly (the end handle
        // always: checked against Blender 5.3)
        if (!p->prev_bbone) p->prev_mat = mat4_mul(imat, rest ? h->rest : h->pose);
        if ((b->bbone_handle_scale[0] | b->bbone_handle_ease[0]) && !rest && !p->prev_bbone) prev_scale = mat_size(bone_local(a, prev));
    }
    if (next >= 0) {
        const Bone* h = &a->bones[next];
        int type = b->bbone_handle_type[1];
        p->use_next = true;
        vec3 h2;
        bool done = false;
        if (type == BBHANDLE_RELATIVE) {
            if (rest) {
                p->next_h = v3(0, p->length, 0);
                done = true;
            } else {
                h2 = v3_add(tail, v3_sub(bone_pose_head(h), h->head));
            }
        } else if (type == BBHANDLE_TANGENT) {
            h2 = rest ? v3_add(b->tail, v3_sub(h->tail, h->head)) : v3_add(tail, v3_sub(bone_pose_tail(h), bone_pose_head(h)));
        } else {
            p->next_bbone = h->bbone_segments > 1;
            h2 = rest ? h->tail : bone_pose_tail(h);
        }
        if (!done) p->next_h = mat4_mul_point(imat, h2);
        p->next_mat = mat4_mul(imat, rest ? h->rest : h->pose);
        if ((b->bbone_handle_scale[1] | b->bbone_handle_ease[1]) && !rest) next_scale = mat_size(bone_local(a, next));
    }
    const BBoneCurve* r = &b->bbone_rest;
    const BBoneCurve* q = &b->bbone_pose;
    p->ease1 = r->ease_in + (rest ? 0.0f : q->ease_in);
    p->ease2 = r->ease_out + (rest ? 0.0f : q->ease_out);
    p->roll1 = r->roll_in + (rest ? 0.0f : q->roll_in);
    p->roll2 = r->roll_out + (rest ? 0.0f : q->roll_out);
    if (b->bbone_inherit_end_roll && prev >= 0) {
        p->roll1 += a->bones[prev].bbone_rest.roll_out;
        if (!rest) p->roll1 += a->bones[prev].bbone_pose.roll_out;
    }
    p->scale_in = rest ? r->scale_in : v3_mul(r->scale_in, q->scale_in);
    p->scale_out = rest ? r->scale_out : v3_mul(r->scale_out, q->scale_out);
    p->curve_in_x = r->curve_in_x + (rest ? 0.0f : q->curve_in_x);
    p->curve_in_z = r->curve_in_z + (rest ? 0.0f : q->curve_in_z);
    p->curve_out_x = r->curve_out_x + (rest ? 0.0f : q->curve_out_x);
    p->curve_out_z = r->curve_out_z + (rest ? 0.0f : q->curve_out_z);
    if (b->bbone_scale_easing) {
        p->ease1 *= p->scale_in.y;
        p->curve_in_x *= p->scale_in.y;
        p->curve_in_z *= p->scale_in.y;
        p->ease2 *= p->scale_out.y;
        p->curve_out_x *= p->scale_out.y;
        p->curve_out_z *= p->scale_out.y;
    }
    // The custom handles' local scale, after the scale easing
    uint8_t hs = b->bbone_handle_scale[0];
    if (hs & 1) p->scale_in.x *= prev_scale.x;
    if (hs & 2) p->scale_in.y *= prev_scale.y;
    if (hs & 4) p->scale_in.z *= prev_scale.z;
    if (b->bbone_handle_ease[0]) {
        p->ease1 *= prev_scale.y;
        p->curve_in_x *= prev_scale.y;
        p->curve_in_z *= prev_scale.y;
    }
    hs = b->bbone_handle_scale[1];
    if (hs & 1) p->scale_out.x *= next_scale.x;
    if (hs & 2) p->scale_out.y *= next_scale.y;
    if (hs & 4) p->scale_out.z *= next_scale.z;
    if (b->bbone_handle_ease[1]) {
        p->ease2 *= next_scale.y;
        p->curve_out_x *= next_scale.y;
        p->curve_out_z *= next_scale.y;
    }
}

// Blender's BKE_pchan_bbone_handles_compute (with ease and offsets): handle vectors and the end rolls.
static void bbone_handles(const BBParams* p, vec3* h1, float* roll1, vec3* h2, float* roll2) {
    float length = p->length, eps = 1e-5f * p->length;
    if (p->do_scale) length *= p->scale.y;
    *roll1 = *roll2 = 0.0f;
    if (p->use_prev) {
        *h1 = p->prev_h;
        if (p->prev_bbone) h1->y -= length; // a B-Bone before: the average direction
        float l = v3_len(*h1);
        *h1 = l < eps ? v3(0, -1, 0) : v3_scale(*h1, 1.0f / l);
        *h1 = v3_scale(*h1, -1.0f);
        if (!p->prev_bbone) *roll1 = mat_vec_to_roll(p->prev_mat, *h1);
    } else {
        *h1 = v3(0, 1, 0);
    }
    if (p->use_next) {
        *h2 = p->next_h;
        if (!p->next_bbone) h2->y -= length;
        float l = v3_len(*h2);
        *h2 = l < eps ? v3(0, 1, 0) : v3_scale(*h2, 1.0f / l);
        *roll2 = mat_vec_to_roll(p->next_mat, *h2);
    } else {
        *h2 = v3(0, 1, 0);
    }
    float cf = length * (circle_factor(*h1, *h2) / 0.75f);
    *h1 = v3_scale(*h1, p->ease1 * cf);
    *h2 = v3_scale(*h2, -p->ease2 * cf);
    *roll1 += p->roll1;
    *roll2 += p->roll2;
    float xs = p->do_scale ? p->scale.x : 1.0f, zs = p->do_scale ? p->scale.z : 1.0f;
    h1->x += p->curve_in_x * xs;
    h1->z += p->curve_in_z * zs;
    h2->x += p->curve_out_x * xs;
    h2->z += p->curve_out_z * zs;
}

static void bezier_eval(const vec3 c[4], float t, vec3* pos, vec3* tangent) {
    vec3 l1[3], l2[2];
    for (int i = 0; i < 3; i++) l1[i] = v3_add(c[i], v3_scale(v3_sub(c[i + 1], c[i]), t));
    for (int i = 0; i < 2; i++) l2[i] = v3_add(l1[i], v3_scale(v3_sub(l1[i + 1], l1[i]), t));
    *tangent = v3_sub(l2[1], l2[0]);
    *pos = v3_add(l2[0], v3_scale(*tangent, t));
}

// Blender's equalize_cubic_bezier: curve parameters of points spaced along the arc by the segment scales.
static void bezier_equalize(const vec3 c[4], int segments, const float* seg_scale, float* t_out) {
    vec3 co[TEMP_SEGMENTS + 1];
    float pd[TEMP_SEGMENTS + 1];
    for (int k = 0; k < 3; k++) { // BKE_curve_forward_diff_bezier, one axis at a time
        float q0 = v3_get(c[0], k), q1 = v3_get(c[1], k), q2 = v3_get(c[2], k), q3 = v3_get(c[3], k);
        float f = (float)TEMP_SEGMENTS;
        float rt0 = q0, rt1 = 3.0f * (q1 - q0) / f;
        f *= f;
        float rt2 = 3.0f * (q0 - 2.0f * q1 + q2) / f;
        f *= TEMP_SEGMENTS;
        float rt3 = (q3 - q0 + 3.0f * (q1 - q2)) / f;
        q0 = rt0;
        q1 = rt1 + rt2 + rt3;
        q2 = 2 * rt2 + 6 * rt3;
        q3 = 6 * rt3;
        for (int a = 0; a <= TEMP_SEGMENTS; a++) {
            v3_set(&co[a], k, q0);
            q0 += q1;
            q1 += q2;
            q2 += q3;
        }
    }
    pd[0] = 0.0f;
    for (int i = 0; i < TEMP_SEGMENTS; i++) pd[i + 1] = pd[i] + v3_len(v3_sub(co[i], co[i + 1]));
    float step = pd[TEMP_SEGMENTS], dist = 0.0f, sum = 0.0f;
    for (int i = 0; i < segments; i++) sum += seg_scale[i];
    step /= sum;
    t_out[0] = 0.0f;
    for (int i = 1, nr = 1; i <= segments; i++) {
        dist += seg_scale[i - 1] * step;
        while (nr < TEMP_SEGMENTS && dist >= pd[nr]) nr++;
        float fac = (pd[nr] - dist) / (pd[nr] - pd[nr - 1]);
        t_out[i] = (nr - fac) / TEMP_SEGMENTS;
    }
    t_out[segments] = 1.0f;
}

// Blender's ease_handle_axis: the end direction of a handle of (almost) zero length.
static vec3 ease_axis(vec3 d1, vec3 d2) {
    const float gap = 0.1f;
    float l1 = v3_dot(d1, d1), l2 = v3_dot(d2, d2);
    float ratio = l2 > 0.0f ? l1 / l2 : 1.0f;
    return ratio < gap * gap ? v3_add(d1, v3_scale(d2, gap - sqrtf(ratio))) : d1;
}

// Blender's make_bbone_spline_matrix
static mat4 spline_matrix(const BBParams* p, const mat4 sm[2], vec3 pos, vec3 axis, float roll, float sx, float sz) {
    mat4 r = vec_roll(axis, roll);
    r.m[12] = pos.x;
    r.m[13] = pos.y;
    r.m[14] = pos.z;
    if (p->do_scale) r = mat4_mul(sm[0], mat4_mul(r, sm[1]));
    for (int k = 0; k < 3; k++) {
        r.m[k] *= sx;
        r.m[8 + k] *= sz;
    }
    return r;
}

// Blender's BKE_pchan_bbone_spline_compute, both ways at once: joints (segments + 1 matrices between the segments,
// for the deformation) and display (a matrix per segment, its Y axis running the whole segment: a unit box from
// y = 0 to 1 covers it). Either may be NULL.
static void bbone_compute(BBParams* p, mat4* joints, mat4* display) {
    mat4 sm[2] = { mat4_identity(), mat4_identity() };
    float length = p->length;
    if (p->do_scale) {
        sm[1] = mat4_scale(p->scale);
        sm[0] = mat_inv(sm[1]);
        length *= p->scale.y;
    }
    vec3 h1, h2;
    float roll1, roll2;
    bbone_handles(p, &h1, &roll1, &h2, &roll2);
    int n = p->segments > TL_BBONE_MAX_SEGMENTS ? TL_BBONE_MAX_SEGMENTS : p->segments;
    vec3 c[4] = { v3(0, 0, 0), h1, v3_add(v3(0, length, 0), h2), v3(0, length, 0) };
    // Segment lengths by the Y scales (interpolated in log space from Scale In to Scale Out)
    float seg_scale[TL_BBONE_MAX_SEGMENTS], t[TL_BBONE_MAX_SEGMENTS + 1];
    float lin = logf(p->scale_in.y), lout = logf(p->scale_out.y);
    for (int i = 0; i < n; i++) seg_scale[i] = expf(interpf(lout, lin, n > 1 ? (float)i / (float)(n - 1) : 0.0f));
    bezier_equalize(c, n, seg_scale, t);
    if (joints) {
        vec3 d1[3], d2[2], pos, axis;
        for (int i = 0; i < 3; i++) d1[i] = v3_sub(c[i + 1], c[i]);
        for (int i = 0; i < 2; i++) d2[i] = v3_sub(d1[i + 1], d1[i]);
        joints[0] = spline_matrix(p, sm, c[0], ease_axis(d1[0], d2[0]), roll1, p->scale_in.x, p->scale_in.z);
        for (int a = 1; a < n; a++) {
            bezier_eval(c, t[a], &pos, &axis);
            float fac = (float)a / (float)n;
            joints[a] = spline_matrix(p, sm, pos, axis, interpf(roll2, roll1, fac), interpf(p->scale_out.x, p->scale_in.x, fac),
                                      interpf(p->scale_out.z, p->scale_in.z, fac));
        }
        joints[n] = spline_matrix(p, sm, c[3], ease_axis(d1[2], v3_scale(d2[1], -1.0f)), roll2, p->scale_out.x, p->scale_out.z);
    }
    if (display) {
        vec3 prev = v3(0, 0, 0), cur, axis;
        for (int a = 0; a < n; a++) {
            bezier_eval(c, t[a + 1], &cur, &axis);
            axis = v3_sub(cur, prev);
            float fac = ((float)a + 0.5f) / (float)n;
            mat4 m = spline_matrix(p, sm, prev, axis, interpf(roll2, roll1, fac), interpf(p->scale_out.x, p->scale_in.x, fac),
                                   interpf(p->scale_out.z, p->scale_in.z, fac));
            vec3 y = mat4_mul_dir(sm[0], axis); // the segment itself, in the space of the matrix
            m.m[4] = y.x;
            m.m[5] = y.y;
            m.m[6] = y.z;
            display[a] = m;
            prev = cur;
        }
    }
}

// ---------------------------------------------------------------------------
// The per-armature block of matrices
// ---------------------------------------------------------------------------

// Layout of a B-Bone of n segments from Bone.bbone_offset: rest joints, pose joints (n + 1 each, bone space), deform
// matrices (n + 1, armature space), rest display, pose display (n each, bone space).
#define BB_REST_J(n) 0
#define BB_POSE_J(n) ((n) + 1)
#define BB_DEFORM(n) (2 * ((n) + 1))
#define BB_REST_D(n) (3 * ((n) + 1))
#define BB_POSE_D(n) (3 * ((n) + 1) + (n))
#define BB_SIZE(n) (3 * ((n) + 1) + 2 * (n))

static int bbone_segs(const Bone* b) {
    return b->bbone_segments > TL_BBONE_MAX_SEGMENTS ? TL_BBONE_MAX_SEGMENTS : b->bbone_segments;
}

const mat4* armature_bbone_joints(const Armature* a, int bone, bool rest) {
    if (bone < 0 || bone >= a->bone_count || a->bones[bone].bbone_offset < 0 || !a->bbone_mats) return NULL;
    const Bone* b = &a->bones[bone];
    int n = bbone_segs(b);
    return a->bbone_mats + b->bbone_offset + (rest ? BB_REST_J(n) : BB_POSE_J(n));
}

const mat4* armature_bbone_deform_mats(const Armature* a, int bone) {
    if (bone < 0 || bone >= a->bone_count || a->bones[bone].bbone_offset < 0 || !a->bbone_mats) return NULL;
    const Bone* b = &a->bones[bone];
    return a->bbone_mats + b->bbone_offset + BB_DEFORM(bbone_segs(b));
}

const mat4* armature_bbone_display(const Armature* a, int bone, bool rest) {
    if (bone < 0 || bone >= a->bone_count || a->bones[bone].bbone_offset < 0 || !a->bbone_mats) return NULL;
    const Bone* b = &a->bones[bone];
    int n = bbone_segs(b);
    return a->bbone_mats + b->bbone_offset + (rest || a->rest_position ? BB_REST_D(n) : BB_POSE_D(n));
}

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

// The custom handle bone `side` of b by name (the index is kept from the last lookup while the name still matches).
static int resolve_handle(const Armature* a, Bone* b, int side) {
    const char* name = b->bbone_handle[side];
    if (!name[0]) return -1;
    int i = b->bbone_handle_index[side];
    if (i >= 0 && i < a->bone_count && strcmp(a->bones[i].name, name) == 0) return i;
    b->bbone_handle_index[side] = i = armature_find_bone(a, name);
    return i;
}

// What the rest shape depends on: the bone's rest data and settings and its handles' rest data.
static uint64_t rest_key(const Armature* a, const Bone* b) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &b->head, sizeof b->head);
    h = fnv(h, &b->tail, sizeof b->tail);
    h = fnv(h, &b->roll, sizeof b->roll);
    h = fnv(h, &b->bbone_segments, sizeof b->bbone_segments);
    h = fnv(h, &b->bbone_rest, sizeof b->bbone_rest);
    h = fnv(h, b->bbone_handle_type, sizeof b->bbone_handle_type);
    uint8_t flags[2] = { (uint8_t)b->bbone_inherit_end_roll, (uint8_t)b->bbone_scale_easing };
    h = fnv(h, flags, sizeof flags);
    int hb[2] = { b->bbone_prev, b->bbone_next };
    h = fnv(h, hb, sizeof hb);
    for (int s = 0; s < 2; s++) {
        if (hb[s] < 0) continue;
        const Bone* o = &a->bones[hb[s]];
        h = fnv(h, &o->head, sizeof o->head);
        h = fnv(h, &o->tail, sizeof o->tail);
        h = fnv(h, &o->roll, sizeof o->roll);
        h = fnv(h, &o->bbone_segments, sizeof o->bbone_segments);
        h = fnv(h, &o->bbone_rest.roll_out, sizeof o->bbone_rest.roll_out);
    }
    return h | 1; // 0: never computed
}

void armature_bbone_update(Armature* a) {
    int n = a->bone_count, total = 0;
    for (int i = 0; i < n; i++) {
        Bone* b = &a->bones[i];
        b->bbone_next_auto = -1;
        if (b->bbone_segments > TL_BBONE_MAX_SEGMENTS) b->bbone_segments = TL_BBONE_MAX_SEGMENTS;
        if (b->bbone_segments > 1) {
            b->bbone_offset = total;
            total += BB_SIZE(bbone_segs(b));
        } else {
            b->bbone_offset = -1;
        }
    }
    uint64_t layout = 1469598103934665603ull;
    for (int i = 0; i < n; i++) layout = fnv(layout, &a->bones[i].bbone_offset, sizeof a->bones[i].bbone_offset);
    layout = fnv(layout, &n, sizeof n);
    if (layout != a->bbone_layout) {
        for (int i = 0; i < n; i++) a->bones[i].bbone_rest_key = 0;
        a->bbone_layout = layout;
    }
    a->bbone_mat_count = 0;
    if (total == 0) return;
    if (total > a->bbone_mat_cap) {
        int cap = total + total / 2;
        mat4* m = realloc(a->bbone_mats, sizeof *m * (size_t)cap);
        if (!m) {
            for (int i = 0; i < n; i++) a->bones[i].bbone_offset = -1;
            return;
        }
        a->bbone_mats = m;
        a->bbone_mat_cap = cap;
        for (int i = 0; i < n; i++) a->bones[i].bbone_rest_key = 0; // the block moved: recompute the rest shapes
    }
    a->bbone_mat_count = total;
    // Handles: the connected parent and the last connected child (Blender's pchan->child) unless custom.
    for (int i = 0; i < n; i++) {
        const Bone* b = &a->bones[i];
        if (b->connected && b->parent >= 0) a->bones[b->parent].bbone_next_auto = i;
    }
    for (int i = 0; i < n; i++) {
        Bone* b = &a->bones[i];
        if (b->bbone_offset < 0) continue;
        b->bbone_prev = b->bbone_handle_type[0] == BBHANDLE_AUTO ? (b->connected ? b->parent : -1) : resolve_handle(a, b, 0);
        b->bbone_next = b->bbone_handle_type[1] == BBHANDLE_AUTO ? b->bbone_next_auto : resolve_handle(a, b, 1);
        if (b->bbone_prev == i) b->bbone_prev = -1;
        if (b->bbone_next == i) b->bbone_next = -1;
    }
    for (int i = 0; i < n; i++) {
        Bone* b = &a->bones[i];
        if (b->bbone_offset < 0) continue;
        int segs = bbone_segs(b);
        mat4* blk = a->bbone_mats + b->bbone_offset;
        BBParams p;
        uint64_t key = rest_key(a, b);
        if (key != b->bbone_rest_key) {
            bbone_params(a, i, true, &p);
            bbone_compute(&p, blk + BB_REST_J(segs), blk + BB_REST_D(segs));
            b->bbone_rest_key = key;
        }
        mat4* pj = blk + BB_POSE_J(segs);
        mat4* def = blk + BB_DEFORM(segs);
        if (a->rest_position) { // the pose is ignored: the rest shape, no deformation
            memcpy(pj, blk + BB_REST_J(segs), sizeof *pj * (size_t)(segs + 1));
            for (int k = 0; k <= segs; k++) def[k] = mat4_identity();
            continue;
        }
        bbone_params(a, i, false, &p);
        bbone_compute(&p, pj, blk + BB_POSE_D(segs));
        // Blender's bbone_deform_mats: armature space at rest -> rest joint space -> pose joint -> armature space
        mat4 rest_inv = mat_inv(b->rest);
        const mat4* rj = blk + BB_REST_J(segs);
        for (int k = 0; k <= segs; k++)
            def[k] = mat4_mul(b->pose, mat4_mul(pj[k], mat4_mul(mat_inv(rj[k]), rest_inv)));
    }
}

// ---------------------------------------------------------------------------
// Vertex mapping: which two joints a vertex blends (Blender's BKE_pchan_bbone_deform_segment_index)
// ---------------------------------------------------------------------------

static void clamp_index(int segments, float head_tail, int* index, float* blend) {
    head_tail = clampf(head_tail, 0.0f, 1.0f);
    float pre = head_tail * (float)segments;
    int i = (int)floorf(pre);
    if (i > segments - 1) i = segments - 1;
    if (i < 0) i = 0;
    *index = i;
    *blend = clampf(pre - (float)i, 0.0f, 1.0f);
}

// The curved mapping's boundaries: the planes through the rest joints, normal to the curve.
typedef struct BBBoundary {
    vec3 point, normal;
    float offset, depth_scale;
} BBBoundary;

typedef struct BBMapping {
    int segments;
    bool curved;
    mat4 rest_inv;       // armature space -> bone space (straight)
    float length;
    BBBoundary bound[TL_BBONE_MAX_SEGMENTS + 1];
    float arc_inv;
} BBMapping;

// Depth of every boundary in the binary search of bbone_curved_index (the root is 0).
static void bsp_depths(int start, int end, int bias, int depth, int* out) {
    if (end - start <= 1) return;
    int mid = (start + end + bias) / 2;
    out[mid] = depth;
    bsp_depths(start, mid, 1, depth + 1, out);
    bsp_depths(mid, end, 0, depth + 1, out);
}

static void bbone_mapping_init(const Armature* a, int bone, BBMapping* m) {
    const Bone* b = &a->bones[bone];
    memset(m, 0, sizeof *m);
    m->segments = bbone_segs(b);
    m->length = b->length;
    m->rest_inv = mat_inv(b->rest);
    m->curved = b->bbone_mapping == BBMAP_CURVED;
    if (!m->curved) return;
    const mat4* rj = armature_bbone_joints(a, bone, true);
    int n = m->segments;
    for (int i = 0; i <= n; i++) {
        m->bound[i].point = mat4_mul_point(b->rest, mat_pos(rj[i]));
        m->bound[i].normal = v3_norm(mat4_mul_dir(b->rest, mat_col(rj[i], 1)));
        m->bound[i].offset = v3_dot(m->bound[i].point, m->bound[i].normal);
    }
    float arc = 0.0f;
    for (int i = 0; i < n; i++) arc += v3_len(v3_sub(m->bound[i + 1].point, m->bound[i].point));
    m->arc_inv = arc > 0.0f ? 1.0f / arc : 0.0f;
    // Smoothing band: its half-width shrinks exponentially from the root plane of the search (a share of the end
    // points' distance) to 1 segment at the leaves. Fitted to Blender 5.3 (PoseBone.bbone_segment_index): exact on
    // 18 000 points of curved bones of 2 to 32 segments.
    int depth[TL_BBONE_MAX_SEGMENTS + 1] = { 0 };
    bsp_depths(-1, n + 1, 0, 0, depth);
    int max_depth = 0;
    for (int i = 0; i <= n; i++) max_depth = depth[i] > max_depth ? depth[i] : max_depth;
    const float tuning = 0.222f;
    float straight = v3_len(v3_sub(m->bound[0].point, m->bound[n].point));
    float max_width = (float)n * straight * m->arc_inv * tuning; // in segments
    for (int i = 0; i <= n; i++) {
        float f = max_depth > 0 ? (float)(max_depth - depth[i]) / (float)max_depth : 0.0f;
        float width = max_width < 1.0f ? max_width : powf(max_width, f); // a narrow root band: the same everywhere
        m->bound[i].depth_scale = (float)n / width;
    }
}

static void bbone_map_point(const BBMapping* m, vec3 co, int* index, float* blend) {
    int n = m->segments;
    if (!m->curved) {
        float y = m->rest_inv.m[1] * co.x + m->rest_inv.m[5] * co.y + m->rest_inv.m[9] * co.z + m->rest_inv.m[13];
        clamp_index(n, m->length > 0.0f ? y / m->length : 0.0f, index, blend);
        return;
    }
    float bdist[TL_BBONE_MAX_SEGMENTS + 1];
    int stack[TL_BBONE_MAX_SEGMENTS + 1], sp = 0;
    int start = -1, end = n + 1, bias = 0;
    while (end - start > 1) {
        int mid = (start + end + bias) / 2;
        float d = v3_dot(co, m->bound[mid].normal) - m->bound[mid].offset;
        stack[sp++] = mid;
        bdist[mid] = d;
        if (d < 0) {
            end = mid;
            bias = 1;
        } else {
            start = mid;
            bias = 0;
        }
    }
    float seg = 1.0f / (float)n, ht;
    if (end <= 0) ht = 0.0f;
    else if (start >= n) ht = 1.0f;
    else {
        float d1 = fabsf(bdist[start]), d2 = fabsf(bdist[end]);
        ht = seg * ((float)start + d1 / (d1 + d2));
    }
    // Smoothing up the search stack: pulls the mapped position toward the ideal slope near each plane.
    for (int i = sp - 1; i >= 0; i--) {
        int bi = stack[i];
        float bpos = (float)bi * seg;
        float pdist = bdist[bi] * m->arc_inv, pabs = fabsf(pdist);
        float mapped = fabsf(ht - bpos);
        float gap = mapped - pabs;
        if (gap <= 0.0f) continue;
        float dc = 1.0f - pabs * m->bound[bi].depth_scale;
        if (dc <= 0.0f) continue;
        float sg = gap * 3.0f;
        float slope = sg / (sg + pabs);
        float dcs = dc * dc * 8.0f / (7.0f * dc + 1.0f);
        ht = interpf(bpos + pdist, ht, slope * dcs);
    }
    clamp_index(n, ht, index, blend);
}

void armature_bbone_segment_index(const Armature* a, int bone, vec3 co, int* index, float* blend) {
    *index = 0;
    *blend = 0.0f;
    if (bone < 0 || bone >= a->bone_count || a->bones[bone].bbone_offset < 0) return;
    BBMapping m;
    bbone_mapping_init(a, bone, &m);
    bbone_map_point(&m, co, index, blend);
}

// ---------------------------------------------------------------------------
// Deformation tables (armature_deform)
// ---------------------------------------------------------------------------

uint64_t armature_bbone_mapping_key(const Armature* a, int bone) {
    if (bone < 0 || bone >= a->bone_count || a->bones[bone].bbone_offset < 0) return 0;
    const Bone* b = &a->bones[bone];
    uint64_t h = fnv(1469598103934665603ull, &b->bbone_rest_key, sizeof b->bbone_rest_key);
    h = fnv(h, &b->bbone_mapping, sizeof b->bbone_mapping);
    return h;
}

void armature_bbone_map_vertices(const Armature* a, int bone, mat4 to_arm, const vec3* co, const uint32_t* verts,
                                 uint32_t count, uint8_t* seg, float* blend) {
    BBMapping m;
    bbone_mapping_init(a, bone, &m);
    for (uint32_t k = 0; k < count; k++) {
        int i;
        float f;
        bbone_map_point(&m, mat4_mul_point(to_arm, co[verts[k]]), &i, &f);
        seg[k] = (uint8_t)i;
        blend[k] = f;
    }
}

vec3 armature_bbone_bend_point(const Armature* a, int bone, vec3 p, bool rest) {
    const mat4* d = armature_bbone_display(a, bone, rest);
    if (!d) return p;
    const Bone* b = &a->bones[bone];
    int n = bbone_segs(b);
    float u = b->length > 0.0f ? p.y / b->length * (float)n : 0.0f;
    int s = (int)floorf(u);
    s = s < 0 ? 0 : (s > n - 1 ? n - 1 : s);
    return mat4_mul_point(d[s], v3(p.x, u - (float)s, p.z));
}

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------

const char* const bbone_prop_names[TL_BBONE_PROPS] = {
    "bbone_curveinx", "bbone_curveinz", "bbone_curveoutx", "bbone_curveoutz", "bbone_rollin", "bbone_rollout",
    "bbone_easein", "bbone_easeout", "bbone_scalein[0]", "bbone_scalein[1]", "bbone_scalein[2]", "bbone_scaleout[0]",
    "bbone_scaleout[1]", "bbone_scaleout[2]",
};

float* bbone_curve_value(BBoneCurve* c, int i) {
    float* f[TL_BBONE_PROPS] = { &c->curve_in_x, &c->curve_in_z, &c->curve_out_x, &c->curve_out_z, &c->roll_in, &c->roll_out,
                                 &c->ease_in, &c->ease_out, &c->scale_in.x, &c->scale_in.y, &c->scale_in.z, &c->scale_out.x,
                                 &c->scale_out.y, &c->scale_out.z };
    return i >= 0 && i < TL_BBONE_PROPS ? f[i] : NULL;
}

int bbone_prop_index(const char* prop) {
    if (!prop || strncmp(prop, "bbone_", 6) != 0) return -1;
    for (int i = 0; i < TL_BBONE_PROPS; i++)
        if (strcmp(prop, bbone_prop_names[i]) == 0) return i;
    return -1;
}

static void curve_defaults(BBoneCurve* c, float ease) {
    memset(c, 0, sizeof *c);
    c->ease_in = c->ease_out = ease;
    c->scale_in = c->scale_out = v3(1, 1, 1);
}

void bone_bbone_defaults(Bone* b) {
    b->bbone_segments = 1;
    b->bbone_mapping = BBMAP_STRAIGHT;
    b->bbone_x = b->bbone_z = 0.1f;
    curve_defaults(&b->bbone_rest, 1.0f);
    curve_defaults(&b->bbone_pose, 0.0f);
    memset(b->bbone_handle_type, 0, sizeof b->bbone_handle_type);
    memset(b->bbone_handle, 0, sizeof b->bbone_handle);
    memset(b->bbone_handle_scale, 0, sizeof b->bbone_handle_scale);
    memset(b->bbone_handle_ease, 0, sizeof b->bbone_handle_ease);
    b->bbone_inherit_end_roll = b->bbone_scale_easing = false;
    b->bbone_offset = b->bbone_prev = b->bbone_next = b->bbone_next_auto = -1;
    b->bbone_handle_index[0] = b->bbone_handle_index[1] = -1;
    b->bbone_rest_key = 0;
}

void bone_bbone_copy_settings(Bone* dst, const Bone* src) {
    dst->bbone_segments = src->bbone_segments;
    dst->bbone_mapping = src->bbone_mapping;
    dst->bbone_x = src->bbone_x;
    dst->bbone_z = src->bbone_z;
    dst->bbone_rest = src->bbone_rest;
    memcpy(dst->bbone_handle_type, src->bbone_handle_type, sizeof dst->bbone_handle_type);
    memcpy(dst->bbone_handle, src->bbone_handle, sizeof dst->bbone_handle);
    memcpy(dst->bbone_handle_scale, src->bbone_handle_scale, sizeof dst->bbone_handle_scale);
    memcpy(dst->bbone_handle_ease, src->bbone_handle_ease, sizeof dst->bbone_handle_ease);
    dst->bbone_inherit_end_roll = src->bbone_inherit_end_roll;
    dst->bbone_scale_easing = src->bbone_scale_easing;
}

void armature_bbone_handles(const Armature* a, int bone, bool rest, vec3* h1, float* roll1, vec3* h2, float* roll2) {
    BBParams p;
    bbone_params(a, bone, rest, &p);
    bbone_handles(&p, h1, roll1, h2, roll2);
}

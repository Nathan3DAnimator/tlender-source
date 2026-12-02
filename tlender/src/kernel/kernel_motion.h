// Motion blur: every camera ray gets a time in the shutter (0 = shutter opens, 1 = closes), drawn through the shutter
// curve (Cycles' inverse CDF table) and shifted by the rolling shutter; the camera and the moving triangles are placed
// at that time.
//
// The scene is evaluated at KD_MB_STEPS evenly spaced times of the shutter (render.c). Moving triangles are triangles
// [KD_MB_FIRST, KD_MB_FIRST + KD_MB_COUNT): each has a record (KMT_*) with its corner positions and normals in its
// object's space, once (the object only moves) or at every step (it deforms), and its object's transform at every step
// (KMO_*: translation, rotation quaternion and a scale / shear matrix, interpolated linearly, by slerp and linearly as
// Cycles' decomposed transforms: a spinning wheel keeps its radius). Between two steps the positions are interpolated
// linearly. Their world positions at the frame's time stay in the triangle buffers (lights' areas, anything else that
// reads them), but they are left out of the static acceleration structures. A ray only visits the time segment of its
// time: on the CPU one BVH with linear bounds per segment (render.c), on the GPU box levels whose TLAS instances have a
// mask bit per segment (pt.comp). A deforming object's triangles each have a box there (intersected at the ray's time,
// mb_intersect); a rigid object (KMO_COUNT > 0) has one, and a ray entering it is taken into the object's space at its
// time (mb_object_ray) and traced against the object's own triangles, which don't change there (a BVH per object on
// the CPU, a second level on the GPU): Cycles' object motion, without one box per triangle swept along the motion.
//
// Each side defines ktime(kg) / kset_time(kg, t), the current path's time (pt.comp: a private global; render.c: a field
// of the thread's KernelGlobals), before including this file.
#ifndef KERNEL_MOTION_H
#define KERNEL_MOTION_H

#include "kernel_globals.h"

// Time of a sample (random number u in [0, 1)) on image row y (0 at the top, fractional, of height h).
KFN float mb_sample_time(KG_ARG, float u, float y, float h) {
    int table = kd_int(kg, KD_MB_SHUTTER_OFFSET);
    float t = table >= 0 ? lut_1d(kg, table, SHUTTER_TABLE_SIZE, u) : u;
    float duration = kd_float(kg, KD_MB_ROLLING);
    if (duration >= 0.0f) { // Cycles' rolling shutter: rows from the top are read first
        float row = y / h;
        t = duration != 0.0f ? (t - 0.5f) * duration + (row - 0.5f) * (1.0f - duration) + 0.5f : row;
    }
    return clampf(t, 0.0f, 1.0f);
}

// S35: seconds from the frame at the path's time, for what moves by a velocity (KD_MB_VEL_*; 0 without the option).
#ifndef KERNEL_MB_VEL_SECONDS
#define KERNEL_MB_VEL_SECONDS
KFN float mb_vel_seconds(KG_ARG) {
    float span = kd_float(kg, KD_MB_VEL_SPAN);
    return kd_float(kg, KD_MB_VEL_BASE) + (span != 0.0f ? ktime(kg) * span : 0.0f);
}
#endif
// A particle sphere's center at the path's time: its record's center (the frame's) moved along its velocity.
KFN vec3 mb_sphere_center(KG_ARG, vec3 c, vec3 vel) { return v3_madd(c, vel, mb_vel_seconds(kg)); }

KSTRUCT(MbSeg)
struct MbSeg {
    int s;   // segment: between positions s and s + 1
    float a; // where in it
};

KFN MbSeg mb_segment(KG_ARG, float t) {
    int K = kd_int(kg, KD_MB_STEPS);
    float x = clampf(t, 0.0f, 1.0f) * KFLOAT(K - 1);
    MbSeg g;
    g.s = kmini(kmaxi(KINT(floorf(x)), 0), K - 2);
    g.a = x - KFLOAT(g.s);
    return g;
}

KSTRUCT(KQuat)
struct KQuat {
    float w, x, y, z;
};

KFN KQuat kquat_fetch(KG_ARG, int b) {
    KQuat q;
    q.w = kfetch(kg, b);
    q.x = kfetch(kg, b + 1);
    q.y = kfetch(kg, b + 2);
    q.z = kfetch(kg, b + 3);
    return q;
}

// Shortest path between unit quaternions (Cycles' quat_interpolate).
KFN KQuat kquat_slerp(KQuat a, KQuat b, float t) {
    float c = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    if (c < 0.0f) {
        b.w = -b.w;
        b.x = -b.x;
        b.y = -b.y;
        b.z = -b.z;
        c = -c;
    }
    float ka = 1.0f - t, kb = t;
    if (c < 0.9995f) {
        float th = acosf(c), s = 1.0f / sinf(th);
        ka = sinf((1.0f - t) * th) * s;
        kb = sinf(t * th) * s;
    }
    KQuat q;
    q.w = a.w * ka + b.w * kb;
    q.x = a.x * ka + b.x * kb;
    q.y = a.y * ka + b.y * kb;
    q.z = a.z * ka + b.z * kb;
    float l = sqrtf(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    float il = l > 0.0f ? 1.0f / l : 1.0f;
    q.w *= il;
    q.x *= il;
    q.y *= il;
    q.z *= il;
    return q;
}

// An affine transform: columns c0..c2 and the translation.
KSTRUCT(MbXform)
struct MbXform {
    vec3 c0, c1, c2, t;
};

KFN MbXform mb_xform_from(KQuat q, vec3 T, vec3 s0, vec3 s1, vec3 s2) {
    // rotation matrix columns
    vec3 r0 = v3(1.0f - 2.0f * (q.y * q.y + q.z * q.z), 2.0f * (q.x * q.y + q.w * q.z), 2.0f * (q.x * q.z - q.w * q.y));
    vec3 r1 = v3(2.0f * (q.x * q.y - q.w * q.z), 1.0f - 2.0f * (q.x * q.x + q.z * q.z), 2.0f * (q.y * q.z + q.w * q.x));
    vec3 r2 = v3(2.0f * (q.x * q.z + q.w * q.y), 2.0f * (q.y * q.z - q.w * q.x), 1.0f - 2.0f * (q.x * q.x + q.y * q.y));
    MbXform x; // R * S, S given by its columns
    x.c0 = v3_add(v3_add(v3_scale(r0, s0.x), v3_scale(r1, s0.y)), v3_scale(r2, s0.z));
    x.c1 = v3_add(v3_add(v3_scale(r0, s1.x), v3_scale(r1, s1.y)), v3_scale(r2, s1.z));
    x.c2 = v3_add(v3_add(v3_scale(r0, s2.x), v3_scale(r1, s2.y)), v3_scale(r2, s2.z));
    x.t = T;
    return x;
}

// Object mo's transform at time t.
KFN MbXform mb_object_xform(KG_ARG, int mo, MbSeg g) {
    int K = kd_int(kg, KD_MB_STEPS);
    int b0 = kd_int(kg, KD_MB_OBJ_OFFSET) + (mo * K + g.s) * KMO_SIZE, b1 = b0 + KMO_SIZE;
    float a = g.a;
    KQuat q = kquat_slerp(kquat_fetch(kg, b0 + KMO_ROT), kquat_fetch(kg, b1 + KMO_ROT), a);
    vec3 T = v3_mix(kfetch3(kg, b0 + KMO_POS), kfetch3(kg, b1 + KMO_POS), a);
    vec3 s0 = v3_mix(kfetch3(kg, b0 + KMO_SCALE), kfetch3(kg, b1 + KMO_SCALE), a);
    vec3 s1 = v3_mix(kfetch3(kg, b0 + KMO_SCALE + 3), kfetch3(kg, b1 + KMO_SCALE + 3), a);
    vec3 s2 = v3_mix(kfetch3(kg, b0 + KMO_SCALE + 6), kfetch3(kg, b1 + KMO_SCALE + 6), a);
    return mb_xform_from(q, T, s0, s1, s2);
}

KFN vec3 mb_point(MbXform x, vec3 p) {
    return v3_add(v3_add(v3_add(v3_scale(x.c0, p.x), v3_scale(x.c1, p.y)), v3_scale(x.c2, p.z)), x.t);
}

// Normals: the inverse transpose, up to a positive scale (cofactors, with the determinant's sign).
KFN vec3 mb_normal(MbXform x, vec3 n) {
    vec3 a = v3_cross(x.c1, x.c2), b = v3_cross(x.c2, x.c0), c = v3_cross(x.c0, x.c1);
    vec3 r = v3_add(v3_add(v3_scale(a, n.x), v3_scale(b, n.y)), v3_scale(c, n.z));
    if (v3_dot(x.c0, a) < 0.0f) r = v3_neg(r);
    return v3_norm(r);
}

KFN int mb_object_base(KG_ARG, int mo) { return kd_int(kg, KD_MB_OBJ_OFFSET) + mo * kd_int(kg, KD_MB_STEPS) * KMO_SIZE; }

// A rigid motion object (KMO_COUNT > 0) is traced as Cycles traces object motion: a box over each time segment, then the
// ray taken into the object's space at its time and traced against the object's triangles there (they don't change).
// The ray keeps its parameter (the direction isn't normalized), and [tn, tf] is the part of it inside the object's
// bounds, before tmax (tn > tf: it misses them).
KSTRUCT(MbObjRay)
struct MbObjRay {
    vec3 o, d;
    float tn, tf;
};

KFN MbObjRay mb_object_ray(KG_ARG, int mo, float t, vec3 o, vec3 d, float tmax) {
    MbXform x = mb_object_xform(kg, mo, mb_segment(kg, t));
    vec3 a = v3_cross(x.c1, x.c2), b = v3_cross(x.c2, x.c0), c = v3_cross(x.c0, x.c1); // the inverse's rows, times det
    float det = v3_dot(x.c0, a);
    float id = fabsf(det) > 1e-30f ? 1.0f / det : 0.0f;
    vec3 po = v3_sub(o, x.t);
    MbObjRay r;
    r.o = v3_scale(v3(v3_dot(a, po), v3_dot(b, po), v3_dot(c, po)), id);
    r.d = v3_scale(v3(v3_dot(a, d), v3_dot(b, d), v3_dot(c, d)), id);
    int base = mb_object_base(kg, mo);
    vec3 lo = kfetch3(kg, base + KMO_BMIN), hi = kfetch3(kg, base + KMO_BMAX);
    vec3 inv = v3(fabsf(r.d.x) > 1e-30f ? 1.0f / r.d.x : 1e30f, fabsf(r.d.y) > 1e-30f ? 1.0f / r.d.y : 1e30f,
                  fabsf(r.d.z) > 1e-30f ? 1.0f / r.d.z : 1e30f);
    vec3 t0 = v3_mul(v3_sub(lo, r.o), inv), t1 = v3_mul(v3_sub(hi, r.o), inv);
    r.tn = fmaxf(fmaxf(fminf(t0.x, t1.x), fminf(t0.y, t1.y)), fmaxf(fminf(t0.z, t1.z), 0.0f));
    r.tf = fminf(fminf(fmaxf(t0.x, t1.x), fmaxf(t0.y, t1.y)), fminf(fmaxf(t0.z, t1.z), tmax));
    return r;
}

// The image is motion blurred (else the motion only feeds the Vector pass).
KFN bool mb_blur(KG_ARG) { return (kd_int(kg, KD_MB_FLAGS) & KD_MB_BLUR) != 0; }

// prim has a moving triangle record (blurred or not).
KFN bool mb_has_record(KG_ARG, int prim) {
    int first = kd_int(kg, KD_MB_FIRST);
    return prim >= first && prim < first + kd_int(kg, KD_MB_COUNT);
}

// prim moves in this image: it is placed at the path's time.
KFN bool mb_moving(KG_ARG, int prim) { return mb_blur(kg) && mb_has_record(kg, prim); }

KFN int mb_record(KG_ARG, int prim) {
    return kd_int(kg, KD_MB_TRI_OFFSET) + (prim - kd_int(kg, KD_MB_FIRST)) * kd_int(kg, KD_MB_TRI_STRIDE);
}

KSTRUCT(KTriPos)
struct KTriPos {
    vec3 p0, p1, p2;
    vec3 o0, o1, o2; // in the object's space
};

// Corner positions of moving triangle prim at the time of segment position g, x its object's transform then.
KFN KTriPos mb_positions_at(KG_ARG, int prim, MbSeg g, MbXform x) {
    int r = mb_record(kg, prim);
    int p = r + KMT_POS;
    KTriPos tp;
    if (kfetch_int(kg, r + KMT_DEFORM) != 0) {
        int p1 = p + (g.s + 1) * 9;
        p += g.s * 9;
        tp.o0 = v3_mix(kfetch3(kg, p), kfetch3(kg, p1), g.a);
        tp.o1 = v3_mix(kfetch3(kg, p + 3), kfetch3(kg, p1 + 3), g.a);
        tp.o2 = v3_mix(kfetch3(kg, p + 6), kfetch3(kg, p1 + 6), g.a);
    } else {
        tp.o0 = kfetch3(kg, p);
        tp.o1 = kfetch3(kg, p + 3);
        tp.o2 = kfetch3(kg, p + 6);
    }
    tp.p0 = mb_point(x, tp.o0);
    tp.p1 = mb_point(x, tp.o1);
    tp.p2 = mb_point(x, tp.o2);
    return tp;
}

// Corner positions of moving triangle prim at time t.
KFN KTriPos mb_positions(KG_ARG, int prim, float t) {
    MbSeg g = mb_segment(kg, t);
    return mb_positions_at(kg, prim, g, mb_object_xform(kg, kfetch_int(kg, mb_record(kg, prim) + KMT_OBJECT), g));
}

// A triangle as fetch_triangle reads it, placed at time t when it moves.
KFN KTriangle mb_triangle(KG_ARG, KTriangle tri, int prim, float t) {
    int r = mb_record(kg, prim);
    MbSeg g = mb_segment(kg, t);
    MbXform x = mb_object_xform(kg, kfetch_int(kg, r + KMT_OBJECT), g);
    KTriPos tp = mb_positions_at(kg, prim, g, x);
    tri.p0 = tp.p0;
    tri.p1 = tp.p1;
    tri.p2 = tp.p2;
    tri.n0 = mb_normal(x, kfetch3(kg, r + KMT_NORMALS));
    tri.n1 = mb_normal(x, kfetch3(kg, r + KMT_NORMALS + 3));
    tri.n2 = mb_normal(x, kfetch3(kg, r + KMT_NORMALS + 6));
    return tri;
}

// Where a point of moving triangle prim (barycentrics u, v at time t) is at the frame's time: the object and generated
// texture coordinates move with the object.
KFN vec3 mb_rest_point(KG_ARG, int prim, int object, float t, float u, float v) {
    KTriPos tp = mb_positions(kg, prim, t);
    vec3 o = v3_add(v3_add(v3_scale(tp.o0, 1.0f - u - v), v3_scale(tp.o1, u)), v3_scale(tp.o2, v));
    int b = kd_int(kg, KD_OBJ_OFFSET) + object * KOBJ_SIZE + KOBJ_TFM;
    return v3(kfetch(kg, b) * o.x + kfetch(kg, b + 1) * o.y + kfetch(kg, b + 2) * o.z + kfetch(kg, b + 3),
              kfetch(kg, b + 4) * o.x + kfetch(kg, b + 5) * o.y + kfetch(kg, b + 6) * o.z + kfetch(kg, b + 7),
              kfetch(kg, b + 8) * o.x + kfetch(kg, b + 9) * o.y + kfetch(kg, b + 10) * o.z + kfetch(kg, b + 11));
}

// Ray against moving triangle prim at time t (Moller-Trumbore, both faces), hits in (0, tmax).
KSTRUCT(MbHit)
struct MbHit {
    bool hit;
    float t, u, v;
};

KFN MbHit mb_intersect(KG_ARG, int prim, float time, vec3 o, vec3 d, float tmax) {
    KTriPos tp = mb_positions(kg, prim, time);
    MbHit h;
    h.hit = false;
    h.t = h.u = h.v = 0.0f;
    vec3 e1 = v3_sub(tp.p1, tp.p0), e2 = v3_sub(tp.p2, tp.p0);
    vec3 pv = v3_cross(d, e2);
    float det = v3_dot(e1, pv);
    if (fabsf(det) < 1e-20f) return h;
    float inv = 1.0f / det;
    vec3 tv = v3_sub(o, tp.p0);
    float u = v3_dot(tv, pv) * inv;
    if (u < 0.0f || u > 1.0f) return h;
    vec3 q = v3_cross(tv, e1);
    float v = v3_dot(d, q) * inv;
    if (v < 0.0f || u + v > 1.0f) return h;
    float tt = v3_dot(e2, q) * inv;
    if (tt <= 0.0f || tt >= tmax) return h;
    h.hit = true;
    h.t = tt;
    h.u = u;
    h.v = v;
    return h;
}

// The camera at time t (KD_MB_CAM_OFFSET: its position, rotation and field of view at every step).
KSTRUCT(MbCamera)
struct MbCamera {
    vec3 pos, fwd, right, up;
    float half_w, half_h;
};

KFN MbCamera mb_camera(KG_ARG, float t) {
    MbCamera c;
    int off = kd_int(kg, KD_MB_CAM_OFFSET);
    if (off < 0) {
        c.pos = kd_vec3(kg, KD_CAM_POS);
        c.fwd = kd_vec3(kg, KD_CAM_FWD);
        c.right = kd_vec3(kg, KD_CAM_RIGHT);
        c.up = kd_vec3(kg, KD_CAM_UP);
        c.half_w = kd_float(kg, KD_CAM_HALF_W);
        c.half_h = kd_float(kg, KD_CAM_HALF_H);
        return c;
    }
    MbSeg g = mb_segment(kg, t);
    int b0 = off + g.s * KMC_SIZE, b1 = b0 + KMC_SIZE;
    KQuat q = kquat_slerp(kquat_fetch(kg, b0 + KMC_ROT), kquat_fetch(kg, b1 + KMC_ROT), g.a);
    MbXform x = mb_xform_from(q, v3_zero(), v3(1.0f, 0.0f, 0.0f), v3(0.0f, 1.0f, 0.0f), v3(0.0f, 0.0f, 1.0f));
    c.pos = v3_mix(kfetch3(kg, b0 + KMC_POS), kfetch3(kg, b1 + KMC_POS), g.a);
    c.right = x.c0;
    c.up = x.c1;
    c.fwd = v3_neg(x.c2);
    c.half_w = kmix(kfetch(kg, b0 + KMC_HALF), kfetch(kg, b1 + KMC_HALF), g.a);
    c.half_h = kmix(kfetch(kg, b0 + KMC_HALF + 1), kfetch(kg, b1 + KMC_HALF + 1), g.a);
    return c;
}


// Image position (pixels, x right, y down) of world point P seen by camera c.
KFN float2 mb_project(KG_ARG, MbCamera c, vec3 P) {
    float w = KFLOAT(kd_int(kg, KD_WIDTH)), h = KFLOAT(kd_int(kg, KD_HEIGHT));
    vec3 v = v3_sub(P, c.pos);
    float z = v3_dot(v, c.fwd);
    float x = v3_dot(v, c.right), y = v3_dot(v, c.up);
    if (kd_int(kg, KD_CAM_ORTHO) != 1) {
        if (z <= 1e-8f) return make_float2(0.0f, 0.0f);
        x /= z;
        y /= z;
    }
    // the shift (KD_CAM_OFF_*, kernel_camera.h) scales with an animated field of view
    float hw0 = kd_float(kg, KD_CAM_HALF_W), hh0 = kd_float(kg, KD_CAM_HALF_H);
    float ox = kd_float(kg, KD_CAM_OFF_X) * (hw0 != 0.0f ? c.half_w / hw0 : 1.0f);
    float oy = kd_float(kg, KD_CAM_OFF_Y) * (hh0 != 0.0f ? c.half_h / hh0 : 1.0f);
    return make_float2(((x - ox) / c.half_w + 1.0f) * 0.5f * w, (1.0f - (y - oy) / c.half_h) * 0.5f * h);
}

// The Vector pass: how far the first hit moves on the image (pixels, x right, y down) from the start of the motion
// interval (t = 0) to its end (t = 1); the host scales it to pixels per frame. Point h of the ray (o, d).
KFN float2 mb_pixel_motion(KG_ARG, Hit h, vec3 o, vec3 d) {
    vec3 P = v3_madd(o, d, h.t), P0 = P, P1 = P;
    if (h.hit && mb_has_record(kg, h.prim)) {
        KTriPos a = mb_positions(kg, h.prim, 0.0f), b = mb_positions(kg, h.prim, 1.0f);
        float w = 1.0f - h.u - h.v;
        P0 = v3_add(v3_add(v3_scale(a.p0, w), v3_scale(a.p1, h.u)), v3_scale(a.p2, h.v));
        P1 = v3_add(v3_add(v3_scale(b.p0, w), v3_scale(b.p1, h.u)), v3_scale(b.p2, h.v));
    }
    float2 p0 = mb_project(kg, mb_camera(kg, 0.0f), P0), p1 = mb_project(kg, mb_camera(kg, 1.0f), P1);
    return make_float2(p1.x - p0.x, p1.y - p0.y);
}

#endif

// RETARGET_MODE_RGBMOCAP (retarget.h, plan item RG7): the retarget of the RGB MoCap app (MIT, its mocap/retarget:
// solver.py, calibration.py, foot_calibration.py, pipeline.py) ported to the roles of a character definition, so that
// any human rig (not only its 22 fixed bones) and the fingers go through it.
//
// What is the same as theirs, piece by piece:
//   - solver.baseline: a limb bone's offset turns its rest direction (to the next joint) onto the source's,
//     desired_world = source_world @ offset (the source's turn from its rest, on top of the offset rest);
//   - solver.characterize: the hips, the spine, the neck and the head take the source's turn from rest as it is (no
//     offset), the hips' joint moved so that the point between the thighs stays where the offset would have put it;
//   - calibration.desired: the thighs and the shins through a common reference, each segment straight down with the
//     front kept (frame()), on both sides;
//   - foot_calibration.corrected_world: the feet and the toes through their soles (forward along the ground, up);
//     theirs fits the sole's vertices, here the ankle-to-toe line on the ground and the vertical stand for it;
//   - pipeline._run: the root is the source's root times the ratio of the legs' lengths (hip to knee plus knee to
//     ankle), its height from the target's rest hips;
//   - solver.two_bone: a leg by two joints of fixed length toward its goal, clipped to its reach (in contact never
//     straighter than the source's knee less 6 degrees, at most 30: source_safe_reach), the knee's pole from the
//     thigh's front turned toward where the knee already points as far as it is bent; the foot keeps its turn;
//   - solver.root_plan: the hips go up or down only as much as the held feet need, keeping the knees bent as they
//     were (the least-squares terms of the knee angles and of the shift, inside the reach of every held leg), and
//     reachable_root_xz moves them sideways only when a foot is still out of reach;
//   - solver.release_to_fk: a foot that lifts goes back to its plain rotations in 0.2 s (smoothstep);
//   - solver.free_clearance: a free foot under the floor is raised (at most 8 cm).
// What is different: theirs solves the whole clip at once (least squares over every frame, Gaussian smoothing); this
// is causal, frame by frame (the bake and the live capture call it the same way), with the root's smoothing as a cost
// on its change from the last frame. The sole's pins on the skin (polish_feet, the palms' contacts) are left out: a
// rig here need not have a mesh; the feet are held by their ankle and toe joints.
#include "retarget_priv.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "pose_ref.h"

static const vec3 RGB_DOWN = { 0.0f, 0.0f, -1.0f };
static const vec3 RGB_UP = { 0.0f, 0.0f, 1.0f };
static const vec3 RGB_FRONT = { 0.0f, -1.0f, 0.0f }; // the character faces -Y
#define RGB_DEG 0.017453292519943295f

static vec3 qrot(const float q[4], vec3 v) { return mat4_mul_dir(mat4_from_quat(q), v); }
static void qcopy(float o[4], const float q[4]) { memcpy(o, q, 4 * sizeof(float)); }
static void qmul(const float a[4], const float b[4], float o[4]) {
    quat_mul(a, b, o);
    quat_normalize(o);
}
// a * inverse(b)
static void qdiv(const float a[4], const float b[4], float o[4]) {
    float inv[4];
    quat_conjugate(b, inv);
    qmul(a, inv, o);
}
static bool q_known(const float q[4]) { return q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3] > 0.5f; }
static float clamp01(float x) { return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x; }
static float smooth01(float x) {
    x = clamp01(x);
    return x * x * (3.0f - 2.0f * x);
}
static vec3 lerp3(vec3 a, vec3 b, float t) { return v3_add(a, v3_scale(v3_sub(b, a), t)); }

// calibration.frame(): Y along d, Z toward f (made perpendicular), X = Y x Z.
static void frame_quat(vec3 d, vec3 f, float q[4]) {
    vec3 y = v3_norm(d);
    vec3 z = v3_sub(f, v3_scale(y, v3_dot(y, f)));
    if (v3_len(z) < 1e-6f) {
        vec3 alt = fabsf(y.z) < 0.9f ? RGB_UP : v3(1, 0, 0);
        z = v3_sub(alt, v3_scale(y, v3_dot(y, alt)));
    }
    z = v3_norm(z);
    vec3 x = v3_cross(y, z);
    mat4 m = mat4_identity();
    m.m[0] = x.x, m.m[1] = x.y, m.m[2] = x.z;
    m.m[4] = y.x, m.m[5] = y.y, m.m[6] = y.z;
    m.m[8] = z.x, m.m[9] = z.y, m.m[10] = z.z;
    quat_from_mat4(m, q);
}

static bool is_trunk(int r) { return r >= CR_ROOT && r < CR_SIDE_FIRST; }
static int side_index(int r) { return r < CR_SIDE_FIRST ? -1 : (r - CR_SIDE_FIRST) % CR_SIDE_COUNT; }

// The next role's joint a role's bone points to (solver.baseline's `child`), mapped on both sides; -1: none.
// Mapped on both sides, and a segment of some length on both (a control at the same place as the next joint, as a
// rig's hips on its first spine bone, has no direction).
static bool rgb_segment(const Retarget* rt, int r, int c) {
    return rt->src.has[c] && rt->dst_has[c] && v3_len(v3_sub(rt->src.rest_pos[c], rt->src.rest_pos[r])) > 1e-5f &&
           v3_len(v3_sub(rt->dst_rest_pos[c], rt->dst_rest_pos[r])) > 1e-5f;
}

static int rgb_child(const Retarget* rt, int r) {
#define RGB_BOTH(c) rgb_segment(rt, r, c)
    if (r >= CR_HIPS && r <= CR_NECK2) {
        for (int c = r + 1; c <= CR_HEAD; c++)
            if (RGB_BOTH(c)) return c;
        return -1;
    }
    int k = side_index(r);
    if (k < 0) return -1;
    int base = r - k, next = -1;
    if (k <= 2 || k == 19 || k == 20 || k == 21) next = k + 1; // clavicle, upper arm, forearm; thigh, shin, foot
    else if (k >= 4 && k <= 18 && (k - 4) % 3 < 2) next = k + 1;  // a finger's first two segments
    if (next < 0 || !RGB_BOTH(base + next)) return -1;
    return base + next;
#undef RGB_BOTH
}

// The source's orientation of a role at rest (its reference when the source did not say).
static const float* src_rest(const Retarget* rt, int r) { return q_known(rt->src.rest_rot[r]) ? rt->src.rest_rot[r] : rt->src.ref[r]; }

// A foot's forward along the ground at rest: ankle to toe, else the foot bone's own direction.
static vec3 sole_forward(vec3 ankle, vec3 toe, bool has_toe, const float rest[4]) {
    vec3 f = has_toe ? v3_sub(toe, ankle) : qrot(rest, v3(0, 1, 0));
    f.z = 0.0f;
    return v3_len(f) > 1e-6f ? v3_norm(f) : RGB_FRONT;
}

void retarget_rgb_bind(Retarget* rt) {
    const RetargetSourceRef* s = &rt->src;
    float A[CR_COUNT][4];
    bool set[CR_COUNT];
    memset(set, 0, sizeof set);
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        quat_identity(A[r]);
        qcopy(rt->sref[r], src_rest(rt, r));
        qcopy(rt->dref[r], rt->dst_rest_rot[r]);
    }
    // the limbs' offsets (roles come after the roles they hang from: the parents are set first)
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        if (!rt->dst_has[r] || !s->has[r] || is_trunk(r)) continue;
        int c = rgb_child(rt, r);
        if (c > 0) quat_between(v3_sub(rt->dst_rest_pos[c], rt->dst_rest_pos[r]), v3_sub(s->rest_pos[c], s->rest_pos[r]), A[r]);
        else
            for (int p = charrole_parent(r); p != CR_NONE; p = charrole_parent(p))
                if (set[p]) {
                    qcopy(A[r], A[p]);
                    break;
                }
        set[r] = true;
        qmul(A[r], rt->dst_rest_rot[r], rt->dref[r]);
    }
    // the legs through the common reference: the segments straight down, the front kept (calibration.desired:
    // source_world @ neutral^T @ common). Theirs takes the source's registered neutral (fbx_bind.py) as the source's
    // common reference: with source_rest_neutral the source's rest is that (an RGB MoCap FBX's rest is its neutral);
    // else the source's rest legs are straightened as the target's are
    float canon[4];
    frame_quat(RGB_DOWN, RGB_FRONT, canon);
    for (int side = 0; side < 2; side++) {
        int d = side ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
        for (int r = CR_THIGH_L + d; r <= CR_SHIN_L + d; r++) {
            int c = rgb_child(rt, r);
            if (c < 0) continue;
            float fd[4], Dd[4], fs[4], Ds[4];
            frame_quat(v3_sub(rt->dst_rest_pos[c], rt->dst_rest_pos[r]), RGB_FRONT, fd);
            qdiv(canon, fd, Dd);
            if (rt->p.source_rest_neutral) qcopy(rt->sref[r], src_rest(rt, r));
            else {
                frame_quat(v3_sub(s->rest_pos[c], s->rest_pos[r]), RGB_FRONT, fs);
                qdiv(canon, fs, Ds);
                qmul(Ds, src_rest(rt, r), rt->sref[r]);
            }
            qmul(Dd, rt->dst_rest_rot[r], rt->dref[r]);
        }
        // the feet and the toes through their soles
        int foot = CR_FOOT_L + d, toe = CR_TOE_L + d;
        if (rt->dst_has[foot] && s->has[foot]) {
            float ss[4], sd[4], C[4];
            frame_quat(RGB_UP, sole_forward(s->rest_pos[foot], s->rest_pos[toe], s->has[toe], src_rest(rt, foot)), ss);
            frame_quat(RGB_UP, sole_forward(rt->dst_rest_pos[foot], rt->dst_rest_pos[toe], rt->dst_has[toe], rt->dst_rest_rot[foot]), sd);
            qdiv(ss, sd, C);
            for (int r = foot; r <= toe; r++)
                if (rt->dst_has[r] && s->has[r]) {
                    qcopy(rt->sref[r], src_rest(rt, r));
                    qmul(C, rt->dst_rest_rot[r], rt->dref[r]);
                }
        }
        rt->dst_toe[side] = rt->dst_has[toe] ? rt->dst_rest_pos[toe].z - rt->dst_floor : 0.0f;
        rt->foot_len[side] = rt->dst_has[toe] && rt->dst_has[foot] ? v3_len(v3_sub(rt->dst_rest_pos[toe], rt->dst_rest_pos[foot])) : 0.0f;
    }
    // a source that did not give its rest orientations (not an armature: RetargetSourceRef.rest_rot zero) has nothing
    // its rest directions could be measured against: those roles are compared through the canonical T pose
    for (int r = CR_NONE + 1; r < CR_COUNT; r++)
        if (!q_known(s->rest_rot[r])) qcopy(rt->sref[r], s->ref[r]), qcopy(rt->dref[r], rt->dst_ref[r]);
    // the hips' pivot: between the thighs, and how the hips' rest direction would have turned it
    quat_identity(rt->hip_align);
    int c = rgb_child(rt, CR_HIPS);
    if (c > 0)
        quat_between(v3_sub(rt->dst_rest_pos[c], rt->dst_rest_pos[CR_HIPS]), v3_sub(s->rest_pos[c], s->rest_pos[CR_HIPS]), rt->hip_align);
    // theirs is a pelvis leaning a little more or less (22 degrees on a Mixamo character); over 45 degrees the two hips
    // bones are not the same thing (a rig's hips control pointing down, a meta-rig's up) and the pivot would throw the
    // whole body at rest
    if (2.0f * acosf(fminf(fabsf(rt->hip_align[0]), 1.0f)) > 45.0f * RGB_DEG) quat_identity(rt->hip_align);
    rt->hip_pivot = v3(0, 0, 0);
    if (rt->dst_has[CR_THIGH_L] && rt->dst_has[CR_THIGH_R])
        rt->hip_pivot = v3_sub(v3_scale(v3_add(rt->dst_rest_pos[CR_THIGH_L], rt->dst_rest_pos[CR_THIGH_R]), 0.5f), rt->dst_rest_pos[CR_HIPS]);
    float lo = 1e9f, hi = -1e9f;
    for (int r = CR_HIPS; r < CR_COUNT; r++)
        if (rt->dst_has[r]) lo = fminf(lo, rt->dst_rest_pos[r].z), hi = fmaxf(hi, rt->dst_rest_pos[r].z);
    rt->span = hi > lo ? hi - lo : 1.0f;
}

vec3 retarget_rgb_hips(const Retarget* rt, const RetargetSourcePose* sp) {
    vec3 p = retarget_map_point(rt, sp->pos[CR_HIPS]);
    float d[4], moved[4];
    qdiv(sp->quat[CR_HIPS], rt->sref[CR_HIPS], d);
    qmul(d, rt->hip_align, moved);
    return v3_add(p, v3_sub(qrot(moved, rt->hip_pivot), qrot(d, rt->hip_pivot)));
}

// Turns the joint j and everything below it about a point (the tree is parents first).
static void rotate_subtree(Retarget* rt, int j, vec3 pivot, const float g[4]) {
    CharIk* ik = &rt->ik;
    bool in[FBIK_MAX_JOINTS];
    memset(in, 0, sizeof in);
    for (int i = j; i < ik->n; i++) {
        int p = ik->joints[i].parent;
        in[i] = i == j || (p >= j && in[p]);
        if (!in[i]) continue;
        rt->pos[i] = v3_add(pivot, qrot(g, v3_sub(rt->pos[i], pivot)));
        float r[4];
        qmul(g, rt->rot[i], r);
        qcopy(rt->rot[i], r);
    }
}

static void shift_all(Retarget* rt, vec3 d) {
    for (int i = 0; i < rt->ik.n; i++) rt->pos[i] = v3_add(rt->pos[i], d);
}

// The bend of a two-segment limb whose ends are `dist` apart (0: straight).
static float flex_of(float u, float v, float dist) {
    float c = (dist * dist - u * u - v * v) / (2.0f * u * v);
    return acosf(c < -1.0f ? -1.0f : c > 1.0f ? 1.0f : c);
}
static float reach_of(float u, float v, float flex) { return sqrtf(fmaxf(u * u + v * v + 2.0f * u * v * cosf(flex), 1e-12f)); }

// solver.two_bone on one limb: joints a (hip, shoulder), b (knee, elbow), c (ankle, wrist); the end keeps its turn.
// prior: where the middle joint points when the limb is straight (a direction, any length). Returns how far the end
// ended from the goal.
static float two_bone(Retarget* rt, int a, int b, int c, vec3 goal, float max_reach, vec3 prior) {
    vec3* pos = rt->pos;
    float u = v3_len(v3_sub(pos[b], pos[a])), v = v3_len(v3_sub(pos[c], pos[b]));
    vec3 start = pos[a], delta = v3_sub(goal, start);
    float dist = v3_len(delta);
    if (u < 1e-7f || v < 1e-7f || dist < 1e-9f) return dist;
    vec3 axis = v3_scale(delta, 1.0f / dist);
    float lo = fabsf(u - v) + 1e-7f, cl = dist < lo ? lo : dist > max_reach ? max_reach : dist;
    vec3 end = v3_add(start, v3_scale(axis, cl));
    vec3 k = v3_sub(pos[b], start);
    vec3 observed = v3_sub(k, v3_scale(axis, v3_dot(k, axis)));
    float conf = clamp01((v3_len(observed) / u - 0.02f) / 0.08f);
    prior = v3_sub(prior, v3_scale(axis, v3_dot(prior, axis)));
    if (v3_len(prior) < 1e-6f) prior = v3_cross(axis, v3(1, 0, 0));
    prior = v3_norm(prior);
    observed = v3_len(observed) > 1e-9f ? v3_norm(observed) : prior;
    float ang = atan2f(v3_dot(axis, v3_cross(prior, observed)), v3_dot(prior, observed));
    float turn[4];
    quat_from_axis_angle(axis, ang * conf, turn);
    vec3 hint = qrot(turn, prior);
    float along = (u * u - v * v + cl * cl) / (2.0f * cl), height = sqrtf(fmaxf(0.0f, u * u - along * along));
    vec3 middle = v3_add(v3_add(start, v3_scale(axis, along)), v3_scale(hint, height));
    float keep[4], g[4];
    qcopy(keep, rt->rot[c]);
    quat_between(v3_sub(pos[b], start), v3_sub(middle, start), g);
    rotate_subtree(rt, a, start, g);
    quat_between(v3_sub(pos[c], pos[b]), v3_sub(end, pos[b]), g);
    rotate_subtree(rt, b, pos[b], g);
    qdiv(keep, rt->rot[c], g);
    rotate_subtree(rt, c, pos[c], g);
    return v3_len(v3_sub(pos[c], goal));
}

// A joint's turn from its rest, applied to a direction.
static vec3 rest_turned(const Retarget* rt, int joint, int role, vec3 dir) {
    float d[4];
    qdiv(rt->rot[joint], rt->dst_rest_rot[role], d);
    return qrot(d, dir);
}

// One foot after pass 1 (rt->pos): its ankle and toe, how far its sole is above the floor (the lower of the heel, the
// ankle over its standing height, and the toe over its own), and which of the two it stands on (support_weights: 0
// the heel, 1 the toe, a half when flat, a deadband of 5 mm and 2 cm to go all the way).
static bool foot_state(const Retarget* rt, int s, vec3* ankle, vec3* toe, float* w, float* ground) {
    const CharIk* ik = &rt->ik;
    int d = s ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
    int jf = ik->joint_of_role[CR_FOOT_L + d], jt = ik->joint_of_role[CR_TOE_L + d];
    if (jf < 0) return false;
    *ankle = rt->pos[jf];
    bool toe_on = jt >= 0 && rt->foot_len[s] > 1e-6f;
    *toe = toe_on ? rt->pos[jt] : *ankle;
    float over_a = ankle->z - (rt->dst_floor + rt->dst_ankle[s]);
    float over_t = toe_on ? toe->z - (rt->dst_floor + rt->dst_toe[s]) : over_a;
    *ground = fminf(over_a, over_t);
    float unit = rt->span / 1.75f, delta = over_a - over_t;
    *w = toe_on ? 0.5f + 0.5f * (delta < 0.0f ? -1.0f : 1.0f) * smooth01((fabsf(delta) - 0.005f * unit) / (0.02f * unit)) : 0.0f;
    return true;
}

bool retarget_rgb_sample(const Retarget* rt, RetargetFootSample out[2]) {
    bool any = false;
    for (int s = 0; s < 2; s++) {
        memset(&out[s], 0, sizeof out[s]);
        out[s].ok = foot_state(rt, s, &out[s].ankle, &out[s].toe, &out[s].weight, &out[s].ground);
        any = any || out[s].ok;
    }
    return any;
}

typedef struct RgbLeg {
    bool ok, held, on; // the leg is in the tree; the foot is held; it has a goal this frame
    int t, k, f;       // thigh, shin, foot joints
    float u, v, flex;  // segment lengths and the bend the rotations gave
    float reach, reach_min;
    vec3 goal;
} RgbLeg;

void retarget_rgb_solve(Retarget* rt, const RetargetSourcePose* sp, const bool contact[2], float dt, RetargetResult* res) {
    CharIk* ik = &rt->ik;
    if (!rt->p.ik_feet) { // the plain rotations only
        for (int s = 0; s < 2; s++) rt->locked[s] = false, rt->fade_left[s] = 0;
        return;
    }
    vec3* pos = rt->pos;
    float fps = dt > 1e-6f ? 1.0f / dt : 30.0f;
    int radius = (int)lroundf(0.2f * fps);
    if (radius < 3) radius = 3;
    float lift_max = 0.08f * rt->span / 1.75f, lift_min = 0.002f * rt->span / 1.75f; // free_clearance: up to 8 cm, from 2 mm under (theirs 0.2 mm on the skin; joints are coarser)
    RgbLeg leg[2];
    memset(leg, 0, sizeof leg);
    for (int s = 0; s < 2; s++) {
        RgbLeg* L = &leg[s];
        int d = s ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
        L->t = ik->joint_of_role[CR_THIGH_L + d], L->k = ik->joint_of_role[CR_SHIN_L + d], L->f = ik->joint_of_role[CR_FOOT_L + d];
        int jtoe = ik->joint_of_role[CR_TOE_L + d];
        if (L->t < 0 || L->k < 0 || L->f < 0) {
            rt->locked[s] = false, rt->fade_left[s] = 0;
            continue;
        }
        vec3 hip = pos[L->t], knee = pos[L->k], ankle = pos[L->f];
        L->u = v3_len(v3_sub(knee, hip)), L->v = v3_len(v3_sub(ankle, knee));
        if (L->u < 1e-7f || L->v < 1e-7f) continue;
        L->ok = true;
        L->flex = flex_of(L->u, L->v, v3_len(v3_sub(ankle, hip)));
        L->reach = reach_of(L->u, L->v, fminf(30.0f * RGB_DEG, fmaxf(L->flex - 6.0f * RGB_DEG, 0.0f))) - 1e-6f;
        L->reach_min = reach_of(L->u, L->v, fminf(L->flex + 5.0f * RGB_DEG, 175.0f * RGB_DEG));
        (void)jtoe;
        vec3 toe;
        float w, ground;
        foot_state(rt, s, &ankle, &toe, &w, &ground);
        vec3 pivot = lerp3(ankle, toe, w);
        float fade = rt->fade_left[s] > 0 ? smooth01((float)rt->fade_left[s] / (float)(rt->fade_total[s] + 1)) : 0.0f;
        if (sp->has_plan) {
            // the clip's plan (retarget_plan_feet): held where the stance's anchor is, easing in and out around it
            L->goal = v3_add(ankle, sp->plan_offset[s]);
            L->held = contact[s];
            L->on = contact[s] || sp->planned[s];
            if (!contact[s] && rt->p.floor_clamp) {
                float under = ground + (L->goal.z - ankle.z);
                if (under < -lift_min) L->goal.z += fminf(-under, lift_max), L->on = true;
            }
        } else if (contact[s]) {
            if (!rt->locked[s]) { // lands where the plain rotations put it (what was still fading from the last hold, too)
                vec3 carry = v3(rt->fade_off[s].x * fade, rt->fade_off[s].y * fade, 0.0f);
                rt->anchor_heel[s] = v3_add(ankle, carry), rt->anchor_toe[s] = v3_add(toe, carry);
                rt->locked[s] = true, rt->fade_left[s] = 0;
            }
            vec3 pg = lerp3(rt->anchor_heel[s], rt->anchor_toe[s], w);
            L->goal = v3(ankle.x + pg.x - pivot.x, ankle.y + pg.y - pivot.y, ankle.z - ground);
            L->held = L->on = true;
            rt->last_goal[s] = L->goal;
        } else {
            if (rt->locked[s]) {
                rt->locked[s] = false;
                rt->fade_off[s] = v3_sub(rt->last_goal[s], ankle);
                rt->fade_left[s] = rt->fade_total[s] = radius;
                fade = smooth01((float)radius / (float)(radius + 1));
            }
            L->goal = ankle;
            if (rt->fade_left[s] > 0) {
                L->goal = v3_add(L->goal, v3_scale(rt->fade_off[s], fade));
                rt->fade_left[s]--;
                L->on = true;
            }
            if (rt->p.floor_clamp) {
                float under = ground + (L->goal.z - ankle.z);
                if (under < -lift_min) L->goal.z += fminf(-under, lift_max), L->on = true;
            }
        }
        res->contact[s] = L->held;
    }
    // the hips' height: inside every held leg's reach, keeping the knees bent as the rotations bent them
    float Lm = 0.0f;
    int nl = 0;
    for (int s = 0; s < 2; s++)
        if (leg[s].ok) Lm += leg[s].u + leg[s].v, nl++;
    Lm = nl ? Lm / (float)nl : 1.0f;
    float limit = 0.2f * rt->span, lo = -limit, hi = limit;
    float sig = 0.04f * fmaxf(0.4f * rt->span / 1.75f, Lm), sig_t = 0.01f * Lm * 30.0f / fps;
    float prev = rt->have_shift ? rt->shift_prev : 0.0f;
    bool any = false;
    float hh[2] = { 0 }, dz[2] = { 0 };
    for (int s = 0; s < 2; s++) {
        RgbLeg* L = &leg[s];
        if (!L->ok || !L->held) continue;
        vec3 d = v3_sub(pos[L->t], L->goal);
        hh[s] = d.x * d.x + d.y * d.y, dz[s] = d.z;
        hi = fminf(hi, -d.z + sqrtf(fmaxf(L->reach * L->reach - hh[s], 0.0f)));
        lo = fmaxf(lo, -d.z + sqrtf(fmaxf(L->reach_min * L->reach_min - hh[s], 0.0f)));
        any = true;
    }
    float x;
    if (!any) x = prev * sig * sig / (sig * sig + sig_t * sig_t); // nothing held: back toward the ratio's height
    else if (hi <= lo + 1e-9f) x = fmaxf(-limit, fminf(fminf(hi, 0.0f), limit));
    else {
        // the cost along x (one unknown): golden section inside the bounds
        float a = lo, b = hi;
        const float gr = 0.6180339887f;
        float c = b - gr * (b - a), e = a + gr * (b - a), fc = 0.0f, fe = 0.0f;
        for (int pass = 0; pass < 2; pass++) {
            float xx = pass ? e : c, f = (xx / sig) * (xx / sig) + ((xx - prev) / sig_t) * ((xx - prev) / sig_t);
            for (int s = 0; s < 2; s++)
                if (leg[s].ok && leg[s].held) {
                    float t = 4.0f * (flex_of(leg[s].u, leg[s].v, sqrtf(hh[s] + (dz[s] + xx) * (dz[s] + xx))) - leg[s].flex);
                    f += t * t;
                }
            if (pass) fe = f;
            else fc = f;
        }
        for (int it = 0; it < 40 && b - a > 1e-6f * Lm; it++) {
            bool left = fc < fe;
            if (left) b = e, e = c, fe = fc, c = b - gr * (b - a);
            else a = c, c = e, fc = fe, e = a + gr * (b - a);
            float xx = left ? c : e, f = (xx / sig) * (xx / sig) + ((xx - prev) / sig_t) * ((xx - prev) / sig_t);
            for (int s = 0; s < 2; s++)
                if (leg[s].ok && leg[s].held) {
                    float t = 4.0f * (flex_of(leg[s].u, leg[s].v, sqrtf(hh[s] + (dz[s] + xx) * (dz[s] + xx))) - leg[s].flex);
                    f += t * t;
                }
            if (left) fc = f;
            else fe = f;
        }
        x = 0.5f * (a + b);
    }
    rt->shift_prev = x, rt->have_shift = true;
    shift_all(rt, v3(0, 0, x));
    res->hip_shift = v3(0, 0, x);
    // sideways only when a held foot is still out of reach (reachable_root_xz)
    if (any) {
        vec3 dxy = v3(0, 0, 0);
        float hl = 0.12f * rt->span;
        for (int it = 0; it < 12; it++)
            for (int s = 0; s < 2; s++) {
                RgbLeg* L = &leg[s];
                if (!L->ok || !L->held) continue;
                vec3 vv = v3_sub(L->goal, v3_add(pos[L->t], dxy));
                float hor = sqrtf(vv.x * vv.x + vv.y * vv.y);
                if (hor < 1e-9f) continue;
                float rad = sqrtf(fmaxf(L->reach * L->reach - vv.z * vv.z, 0.0f));
                float mn = fabsf(L->u - L->v) + 1e-5f, inner = sqrtf(fmaxf(mn * mn - vv.z * vv.z, 0.0f));
                float move = fmaxf(hor - rad, 0.0f) - fmaxf(inner - hor, 0.0f);
                dxy.x += vv.x / hor * move, dxy.y += vv.y / hor * move;
                float n = sqrtf(dxy.x * dxy.x + dxy.y * dxy.y);
                if (n > hl) dxy = v3_scale(dxy, hl / n);
            }
        if (dxy.x != 0.0f || dxy.y != 0.0f) shift_all(rt, dxy);
        res->hip_shift.x = dxy.x, res->hip_shift.y = dxy.y;
    }
    // the legs by two joints
    int hips = ik->joint_of_role[CR_HIPS];
    for (int s = 0; s < 2; s++) {
        RgbLeg* L = &leg[s];
        if (!L->ok || !L->on) continue;
        int d = s ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
        vec3 prior = rest_turned(rt, L->t, CR_THIGH_L + d, RGB_FRONT);
        vec3 axis = v3_norm(v3_sub(L->goal, pos[L->t]));
        if (v3_len(v3_sub(prior, v3_scale(axis, v3_dot(prior, axis)))) < 1e-6f && hips >= 0)
            prior = v3_cross(axis, rest_turned(rt, hips, CR_HIPS, v3(1, 0, 0)));
        float err = two_bone(rt, L->t, L->k, L->f, L->goal, L->held ? L->reach : L->u + L->v - 1e-7f, prior);
        if (L->held) res->foot_error[s] = err;
        res->ik_legs++;
    }
    res->solved = res->ik_legs > 0;
}

void retarget_rgb_arms(Retarget* rt, const vec3 goal[2], const bool has[2], RetargetResult* res) {
    CharIk* ik = &rt->ik;
    for (int s = 0; s < 2; s++) {
        if (!has[s]) continue;
        int d = s ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
        int a = ik->joint_of_role[CR_UPPER_ARM_L + d], b = ik->joint_of_role[CR_FOREARM_L + d], c = ik->joint_of_role[CR_HAND_L + d];
        if (a < 0 || b < 0 || c < 0) continue;
        float u = v3_len(v3_sub(rt->pos[b], rt->pos[a])), v = v3_len(v3_sub(rt->pos[c], rt->pos[b]));
        // a straight arm's elbow points back
        vec3 prior = rest_turned(rt, a, CR_UPPER_ARM_L + d, v3(0, 1, 0));
        res->hand_error[s] = two_bone(rt, a, b, c, goal[s], u + v - 1e-7f, prior);
        res->solved = true;
    }
}

// --- The feet's plan of a whole clip (contact_trajectory.py: rolling_anchor, contact_offsets) ---------------------------------

static int cmp_float(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

static float median_of(float* v, int n) {
    qsort(v, (size_t)n, sizeof *v, cmp_float);
    return n % 2 ? v[n / 2] : 0.5f * (v[n / 2 - 1] + v[n / 2]);
}

// _hermite: the sample k (1..count) of a cubic from a (velocity va per frame) to b (vb) over count + 1 steps.
static vec3 hermite(vec3 a, vec3 va, vec3 b, vec3 vb, int count, int k) {
    float dur = (float)(count + 1), t = (float)k / dur, t2 = t * t, t3 = t2 * t;
    float h00 = 2 * t3 - 3 * t2 + 1, h10 = (t3 - 2 * t2 + t) * dur, h01 = -2 * t3 + 3 * t2, h11 = (t3 - t2) * dur;
    return v3_add(v3_add(v3_scale(a, h00), v3_scale(va, h10)), v3_add(v3_scale(b, h01), v3_scale(vb, h11)));
}

void retarget_plan_feet(const RetargetFootSample* samples, const unsigned char* contact, const unsigned char* flight, int frames, float fps,
                        unsigned char* planned, vec3* offset) {
    if (frames <= 0) return;
    memset(planned, 0, (size_t)frames * 2);
    for (int i = 0; i < 2 * frames; i++) offset[i] = v3(0, 0, 0);
    if (fps <= 0.0f) fps = 30.0f;
    int most = (int)lroundf(fps * 0.5f), least = (int)lroundf(fps * 0.12f);
    if (most < 2) most = 2;
    if (least < 2) least = 2;
    float* tmp = malloc(sizeof(float) * (size_t)frames * 2);
    vec3* path = malloc(sizeof(vec3) * (size_t)frames);
    if (!tmp || !path) {
        free(tmp), free(path);
        return;
    }
#define ON(f, s) (contact[2 * (f) + (s)] && samples[2 * (f) + (s)].ok)
    for (int s = 0; s < 2; s++) {
        // the stances: the anchor rolls with the support point and sits on the median of where pass 1 put it
        for (int a = 0; a < frames;) {
            if (!ON(a, s)) {
                a++;
                continue;
            }
            int b = a;
            while (b < frames && ON(b, s)) b++;
            const RetargetFootSample* S = samples + s;
            path[a] = v3(0, 0, 0);
            for (int t = a + 1; t < b; t++) {
                vec3 s0 = v3_sub(S[2 * (t - 1)].toe, S[2 * (t - 1)].ankle), s1 = v3_sub(S[2 * t].toe, S[2 * t].ankle);
                float dw = S[2 * t].weight - S[2 * (t - 1)].weight;
                path[t] = v3_add(path[t - 1], v3_scale(v3_add(s0, s1), 0.5f * dw));
            }
            int n = b - a;
            for (int axis = 0; axis < 2; axis++) {
                for (int t = a; t < b; t++) {
                    vec3 obs = lerp3(S[2 * t].ankle, S[2 * t].toe, S[2 * t].weight);
                    tmp[t - a] = axis ? obs.y - path[t].y : obs.x - path[t].x;
                }
                float c = median_of(tmp, n);
                for (int t = a; t < b; t++) {
                    if (axis) path[t].y += c;
                    else path[t].x += c;
                }
            }
            for (int t = a; t < b; t++) {
                vec3 obs = lerp3(S[2 * t].ankle, S[2 * t].toe, S[2 * t].weight);
                offset[2 * t + s] = v3(path[t].x - obs.x, path[t].y - obs.y, -S[2 * t].ground);
                planned[2 * t + s] = 1;
            }
            a = b;
        }
        // around them: the correction eases in and out (never into a jump)
        for (int first = 0; first < frames;) {
            bool free_here = !ON(first, s) && !(flight && flight[first]);
            if (!free_here) {
                first++;
                continue;
            }
            int end = first;
            while (end < frames && !ON(end, s) && !(flight && flight[end])) end++;
            bool left = first > 0 && ON(first - 1, s), right = end < frames && ON(end, s);
            int count = end - first;
            if (left || right) {
                vec3 zero = v3(0, 0, 0);
                vec3 lval = left ? offset[2 * (first - 1) + s] : zero, rval = right ? offset[2 * end + s] : zero;
                int lext = 0, rext = 0;
                if (left) lext = (int)ceilf(v3_len(lval) * fps / 0.8f), lext = lext < least ? least : lext > most ? most : lext;
                if (right) rext = (int)ceilf(v3_len(rval) * fps / 0.8f), rext = rext < least ? least : rext > most ? most : rext;
                int lcount = count < lext ? count : lext, rcount = count < rext ? count : rext;
                vec3 lv = zero, rv = zero;
                if (left && first >= 2 && ON(first - 2, s)) lv = v3_sub(offset[2 * (first - 1) + s], offset[2 * (first - 2) + s]);
                if (right && end + 1 < frames && ON(end + 1, s)) rv = v3_sub(offset[2 * (end + 1) + s], offset[2 * end + s]);
                if (left && right && lcount + rcount >= count) {
                    for (int k = 1; k <= count; k++) offset[2 * (first + k - 1) + s] = hermite(lval, lv, rval, rv, count, k), planned[2 * (first + k - 1) + s] = 1;
                } else {
                    if (left) {
                        int dur = end == frames ? lext : lcount;
                        for (int k = 1; k <= lcount; k++) offset[2 * (first + k - 1) + s] = hermite(lval, lv, zero, zero, dur, k), planned[2 * (first + k - 1) + s] = 1;
                    }
                    if (right) {
                        int dur = first == 0 ? rext : rcount;
                        for (int k = 1; k <= rcount; k++) {
                            int at = end - rcount + k - 1;
                            offset[2 * at + s] = hermite(zero, zero, rval, rv, dur, dur - rcount + k);
                            planned[2 * at + s] = 1;
                        }
                    }
                }
            }
            first = end;
        }
    }
#undef ON
    free(tmp), free(path);
}

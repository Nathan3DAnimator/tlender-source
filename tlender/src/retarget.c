// Retarget by roles and chains (retarget.h, plan item AM11): the pure part.
#include "pose_limits.h"
#include "retarget_priv.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "pose_ref.h"

static const char* const HANDS_NAME[RTH_COUNT] = { N_("Como a rotação deixar"), N_("Alcance a partir do ombro"), N_("Lugar no espaço") };
const char* retarget_hands_name(int mode) { return mode >= 0 && mode < RTH_COUNT ? HANDS_NAME[mode] : HANDS_NAME[0]; }
static const char* const MODE_NAME[RETARGET_MODE_COUNT] = { N_("Papéis (pose T)"), N_("RGB MoCap") };
const char* retarget_mode_name(int mode) { return mode >= 0 && mode < RETARGET_MODE_COUNT ? MODE_NAME[mode] : MODE_NAME[0]; }

void retarget_params_default(RetargetParams* p) {
    memset(p, 0, sizeof *p);
    p->mode = RETARGET_MODE_RGBMOCAP; // RG7: measured closer to the RGB MoCap's own retarget than the roles' (notas-dev/pose-e-movimento.md)
    p->ik_feet = true;
    p->hands = RTH_FK; // as the RGB MoCap: the arms as the rotations leave them
    p->foot_contact = true;
    p->floor_clamp = true;
    p->fingers = true;
}

void retarget_params_roles(RetargetParams* p) {
    retarget_params_default(p);
    p->mode = RETARGET_MODE_ROLES;
    p->hands = RTH_REACH;
}

Retarget* retarget_new(void) { return calloc(1, sizeof(Retarget)); }
void retarget_free(Retarget* rt) { free(rt); }

static vec3 q_rot(const float q[4], vec3 v) { return mat4_mul_dir(mat4_from_quat(q), v); }
static void q_copy(float out[4], const float q[4]) { memcpy(out, q, 4 * sizeof(float)); }
static void q_from_d(const double q[4], float out[4]) {
    for (int k = 0; k < 4; k++) out[k] = (float)q[k];
}
static void q_to_d(const float q[4], double out[4]) {
    for (int k = 0; k < 4; k++) out[k] = q[k];
}
static vec3 v_from_d(const double p[3]) { return v3((float)p[0], (float)p[1], (float)p[2]); }
static void v_to_d(vec3 v, double out[3]) { out[0] = v.x, out[1] = v.y, out[2] = v.z; }
// a * inverse(b)
static void q_delta(const float a[4], const float b[4], float out[4]) {
    float inv[4];
    quat_conjugate(b, inv);
    quat_mul(a, inv, out);
    quat_normalize(out);
}
// The angle between two orientations (from the vector part of the turn between them: exact near zero).
static float q_angle(const float a[4], const float b[4]) {
    float d[4];
    q_delta(a, b, d);
    return 2.0f * atan2f(sqrtf(d[1] * d[1] + d[2] * d[2] + d[3] * d[3]), fabsf(d[0]));
}

static int role_list(const bool* has, int first, int last, int* out) {
    int n = 0;
    for (int r = first; r <= last; r++)
        if (has[r]) out[n++] = r;
    return n;
}

static float limb_rest_length(const vec3* pos, const bool* has, int r0, int r1, int r2) {
    if (!has[r0] || !has[r1] || !has[r2]) return 0.0f;
    return v3_len(v3_sub(pos[r1], pos[r0])) + v3_len(v3_sub(pos[r2], pos[r1]));
}

void retarget_source_ref(const Armature* src, const CharMap* sm, RetargetSourceRef* out) {
    memset(out, 0, sizeof *out);
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        int b = charmap_bone(src, sm, r);
        quat_identity(out->ref[r]);
        if (b < 0) continue;
        out->has[r] = charpose_role_target(src, sm, r, 0.0f, out->ref[r]);
        out->rest_pos[r] = src->bones[b].head;
        charpose_bone_rotation(&src->bones[b], true, out->rest_rot[r]);
    }
    out->floor = posedrag_rest_floor(src, sm);
}

static void bind_source(Retarget* rt, const RetargetSourceRef* src) {
    rt->src = *src;
    rt->src_hip_height = src->rest_pos[CR_HIPS].z - src->floor;
    for (int s = 0; s < 2; s++) {
        int d = s ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
        rt->src_ankle[s] = src->has[CR_FOOT_L + d] ? src->rest_pos[CR_FOOT_L + d].z - src->floor : 0.0f;
        rt->src_arm[s] = limb_rest_length(src->rest_pos, src->has, CR_UPPER_ARM_L + d, CR_FOREARM_L + d, CR_HAND_L + d);
    }
    rt->src_spine_n = role_list(src->has, CR_SPINE1, CR_CHEST, rt->src_spine);
    rt->src_neck_n = role_list(src->has, CR_NECK1, CR_NECK2, rt->src_neck);
}

static bool bind_target(Retarget* rt, const Armature* dst, const CharMap* dm, const RetargetParams* p) {
    if (p) rt->p = *p;
    else retarget_params_default(&rt->p);
    if (rt->p.contact_height <= 0.0f) rt->p.contact_height = 0.06f;
    if (rt->p.contact_speed <= 0.0f) rt->p.contact_speed = 0.25f;
    if (rt->p.release_frames <= 0) rt->p.release_frames = 4;
    vec3 rest[CR_COUNT];
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        int b = charmap_bone(dst, dm, r);
        quat_identity(rt->dst_ref[r]);
        rt->dst_has[r] = b >= 0 && charpose_role_target(dst, dm, r, 0.0f, rt->dst_ref[r]);
        rest[r] = b >= 0 ? dst->bones[b].head : v3(0, 0, 0);
        quat_identity(rt->dst_rest_rot[r]);
        if (b >= 0) charpose_bone_rotation(&dst->bones[b], true, rt->dst_rest_rot[r]);
        rt->dst_rest_pos[r] = rest[r];
        q_copy(rt->sref[r], rt->src.ref[r]);
        q_copy(rt->dref[r], rt->dst_ref[r]);
    }
    if (!rt->dst_has[CR_HIPS] || !rt->src.has[CR_HIPS]) return false;
    rt->dst_rest_hips = rest[CR_HIPS];
    rt->dst_floor = posedrag_rest_floor(dst, dm);
    for (int s = 0; s < 2; s++) {
        int d = s ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
        rt->dst_ankle[s] = rt->dst_has[CR_FOOT_L + d] ? rest[CR_FOOT_L + d].z - rt->dst_floor : 0.0f;
        rt->dst_arm[s] = limb_rest_length(rest, rt->dst_has, CR_UPPER_ARM_L + d, CR_FOREARM_L + d, CR_HAND_L + d);
    }
    float dst_hip_height = rt->dst_rest_hips.z - rt->dst_floor;
    rt->scale = rt->p.scale > 0.0f ? rt->p.scale : rt->src_hip_height > 1e-6f && dst_hip_height > 1e-6f ? dst_hip_height / rt->src_hip_height : 1.0f;
    if (rt->p.mode == RETARGET_MODE_RGBMOCAP) {
        // the ratio of the legs' lengths (hip to knee plus knee to ankle, both sides), as the RGB MoCap scales the root
        float ls = 0.0f, ld = 0.0f;
        int n = 0;
        for (int s = 0; s < 2; s++) {
            int d = s ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
            float a = limb_rest_length(rt->src.rest_pos, rt->src.has, CR_THIGH_L + d, CR_SHIN_L + d, CR_FOOT_L + d);
            float b = limb_rest_length(rest, rt->dst_has, CR_THIGH_L + d, CR_SHIN_L + d, CR_FOOT_L + d);
            if (a > 1e-6f && b > 1e-6f) ls += a, ld += b, n++;
        }
        if (rt->p.scale <= 0.0f && n > 0) rt->scale = ld / ls;
        retarget_rgb_bind(rt);
    }
    rt->dst_spine_n = role_list(rt->dst_has, CR_SPINE1, CR_CHEST, rt->dst_spine);
    rt->dst_neck_n = role_list(rt->dst_has, CR_NECK1, CR_NECK2, rt->dst_neck);
    retarget_reset(rt);
    rt->bound = true;
    return true;
}

bool retarget_bind_source(Retarget* rt, const RetargetSourceRef* src, const Armature* dst, const CharMap* dm, const RetargetParams* p) {
    if (!rt || !src || !dst || !dm) return false;
    rt->bound = false;
    rt->chain_count = 0;
    bind_source(rt, src);
    return bind_target(rt, dst, dm, p);
}

// The generic chains of the two maps that go together: the same name; else the same kind and side, in order.
static void bind_chains(Retarget* rt, const Armature* src, const CharMap* sm, const Armature* dst, const CharMap* dm) {
    bool used[TL_CHARMAP_CHAINS] = { false };
    rt->chain_count = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < sm->chain_count && rt->chain_count < RT_CHAINS; i++) {
            const CharChain* sc = &sm->chains[i];
            bool done = false;
            for (int c = 0; c < rt->chain_count; c++) done = done || rt->chains[c].src_bone[0] == armature_find_bone(src, sc->first);
            if (done) continue;
            for (int j = 0; j < dm->chain_count; j++) {
                const CharChain* dc = &dm->chains[j];
                if (used[j]) continue;
                bool match = pass == 0 ? strcmp(sc->name, dc->name) == 0 : sc->kind == dc->kind && sc->side == dc->side && sc->kind != CCK_GENERIC;
                if (!match) continue;
                RtChain* ch = &rt->chains[rt->chain_count];
                ch->src_n = charmap_chain_bones(src, sc, ch->src_bone, RT_CHAIN_BONES);
                ch->dst_n = charmap_chain_bones(dst, dc, ch->dst_bone, RT_CHAIN_BONES);
                if (ch->src_n > RT_CHAIN_BONES) ch->src_n = RT_CHAIN_BONES;
                if (ch->dst_n > RT_CHAIN_BONES) ch->dst_n = RT_CHAIN_BONES;
                if (ch->src_n <= 0 || ch->dst_n <= 0) continue;
                for (int k = 0; k < ch->src_n; k++) charpose_bone_rotation(&src->bones[ch->src_bone[k]], true, ch->src_rest[k]);
                for (int k = 0; k < ch->dst_n; k++) charpose_bone_rotation(&dst->bones[ch->dst_bone[k]], true, ch->dst_rest[k]);
                used[j] = true;
                rt->chain_count++;
                break;
            }
        }
}

bool retarget_bind(Retarget* rt, const Armature* src, const CharMap* sm, const Armature* dst, const CharMap* dm, const RetargetParams* p) {
    if (!rt || !src || !sm || !dst || !dm) return false;
    rt->bound = false;
    RetargetSourceRef ref;
    retarget_source_ref(src, sm, &ref);
    bind_source(rt, &ref);
    bind_chains(rt, src, sm, dst, dm);
    return bind_target(rt, dst, dm, p);
}

void retarget_set_hooks(Retarget* rt, const PoseDragHooks* hooks) {
    if (hooks) rt->hooks = *hooks;
    else memset(&rt->hooks, 0, sizeof rt->hooks);
}

void retarget_set_role_offsets(Retarget* rt, const RetargetParams* p) {
    if (rt && p) memcpy(rt->p.role_offset, p->role_offset, sizeof rt->p.role_offset);
}

void retarget_reset(Retarget* rt) {
    rt->have_prev = false;
    rt->have_shift = false, rt->shift_prev = 0.0f;
    for (int s = 0; s < 2; s++) {
        rt->locked[s] = false, rt->release_left[s] = 0, rt->release[s] = v3(0, 0, 0);
        rt->fade_left[s] = rt->fade_total[s] = 0, rt->fade_off[s] = v3(0, 0, 0);
    }
}

void retarget_source_pose(const Retarget* rt, const Armature* src, const CharMap* sm, RetargetSourcePose* out) {
    memset(out, 0, sizeof *out);
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        int b = charmap_bone(src, sm, r);
        quat_identity(out->quat[r]);
        if (b < 0) continue;
        out->has[r] = true;
        charpose_bone_rotation(&src->bones[b], false, out->quat[r]);
        out->pos[r] = bone_pose_head(&src->bones[b]);
        if (rt) out->pos[r].z -= rt->src_lift; // the clip on the floor (retarget_set_source_lift)
    }
    for (int c = 0; rt && c < rt->chain_count; c++) {
        const RtChain* ch = &rt->chains[c];
        out->chain_len[c] = ch->src_n;
        for (int k = 0; k < ch->src_n; k++) {
            float now[4];
            charpose_bone_rotation(&src->bones[ch->src_bone[k]], false, now);
            q_delta(now, ch->src_rest[k], out->chain_delta[c][k]);
        }
    }
}

float retarget_scale(const Retarget* rt) { return rt ? rt->scale : 1.0f; }

vec3 retarget_map_point(const Retarget* rt, vec3 p) {
    vec3 o = rt->src.rest_pos[CR_HIPS];
    if (rt->p.mode == RETARGET_MODE_RGBMOCAP) // from the rest hips, the height too (pipeline._run's root)
        return v3_add(rt->dst_rest_hips, v3_scale(v3_sub(p, o), rt->scale));
    return v3(rt->dst_rest_hips.x + rt->scale * (p.x - o.x), rt->dst_rest_hips.y + rt->scale * (p.y - o.y), rt->dst_floor + rt->scale * (p.z - rt->src.floor));
}

// An ankle: its height above its standing height scales, on top of the target's own standing height (feet of other
// sizes still stand flat when the source's do).
static vec3 map_foot(const Retarget* rt, vec3 p, int side) {
    vec3 t = retarget_map_point(rt, p);
    float over = p.z - rt->src.floor - rt->src_ankle[side];
    t.z = rt->dst_floor + rt->dst_ankle[side] + rt->scale * over;
    if (rt->p.floor_clamp && t.z < rt->dst_floor + rt->dst_ankle[side]) t.z = rt->dst_floor + rt->dst_ankle[side];
    return t;
}

// The source's turn from its reference orientation, for a role it has.
static bool source_delta(const Retarget* rt, const RetargetSourcePose* sp, int role, float out[4]) {
    if (!sp->has[role] || !rt->src.has[role]) return false;
    q_delta(sp->quat[role], rt->sref[role], out);
    return true;
}

// A chain with another number of bones: the turn at the same place along it. base: the turn of what the chain hangs
// from (its value at the chain's start); src[k]: the turn of the source's bone k; the target's bone i of n takes the
// turn at (i + 1) / n of the way.
static void resample(const float base[4], const float (*src)[4], int ns, int i, int nt, float out[4]) {
    float s = (float)(i + 1) / (float)nt * (float)ns;
    int k = (int)floorf(s + 1e-5f);
    if (k >= ns) {
        q_copy(out, src[ns - 1]);
        return;
    }
    float f = s - (float)k;
    if (f < 1e-5f) f = 0.0f;
    const float* a = k == 0 ? base : src[k - 1];
    quat_slerp(a, src[k], f, out);
    quat_normalize(out);
}

// RetargetParams.in_place: the source as if its hips stayed over their rest place on the floor (the height and the
// turns kept); its feet slide back under it, so no foot counts as held.
static const RetargetSourcePose* source_in_place(Retarget* rt, const RetargetSourcePose* sp) {
    RetargetSourcePose* o = &rt->sp_in_place;
    if (o != sp) memcpy(o, sp, sizeof *o);
    vec3 d = v3_sub(sp->pos[CR_HIPS], rt->src.rest_pos[CR_HIPS]);
    d.z = 0.0f;
    for (int r = 0; r < CR_COUNT; r++)
        if (o->has[r]) o->pos[r] = v3_sub(o->pos[r], d);
    o->has_contact = true;
    o->contact[0] = o->contact[1] = false;
    o->has_plan = false;
    return o;
}

// RetargetParams.role_offset of a role as a turn about the bone's own axes (Blender's XYZ Euler: Z * Y * X); false
// when it is none.
static bool role_offset_quat(const RetargetParams* p, int role, float out[4]) {
    if (role <= CR_NONE || role >= CR_COUNT) return false;
    const float* e = p->role_offset[role];
    if (fabsf(e[0]) < 1e-4f && fabsf(e[1]) < 1e-4f && fabsf(e[2]) < 1e-4f) return false;
    float qx[4], qy[4], qz[4], t[4];
    quat_from_axis_angle(v3(1, 0, 0), e[0] * TL_PI / 180.0f, qx);
    quat_from_axis_angle(v3(0, 1, 0), e[1] * TL_PI / 180.0f, qy);
    quat_from_axis_angle(v3(0, 0, 1), e[2] * TL_PI / 180.0f, qz);
    quat_mul(qz, qy, t);
    quat_mul(t, qx, out);
    quat_normalize(out);
    return true;
}

// What the target's file left posed between its joints goes back to rest: a bone without a role between a joint and
// the joint above it (Foxy's "Hip" between the pelvis and the thighs, turned in the saved pose), and a limb or spine
// joint's own location and scale (an old action's keys moved Delight's thighs 12 cm off the hips). The tree reads the
// joints at their rest distances (RETARGET_MODE_RGBMOCAP) and the rig's IK starts the leg wherever the thigh is: kept,
// the leg started away from where it was solved and the knee bent to the wrong side. Only where the bones hang from
// each other (a control rig's deforming bones that follow controls are not touched).
static bool chan_rest(Bone* b, bool turn) {
    bool was = v3_len(b->loc) > 1e-7f || fabsf(b->scale.x - 1.0f) + fabsf(b->scale.y - 1.0f) + fabsf(b->scale.z - 1.0f) > 1e-6f ||
               (turn && fabsf(b->quat[0]) < 1.0f - 1e-7f);
    b->loc = v3(0, 0, 0), b->scale = v3(1, 1, 1);
    if (turn) quat_identity(b->quat);
    return was;
}
int retarget_rest_between_joints(Armature* a, const CharMap* m, unsigned char* mask) {
    int changed = 0;
    unsigned char* role_bone = a && m ? calloc((size_t)a->bone_count + 1, 1) : NULL;
    if (!role_bone) return 0;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        int b = charmap_bone(a, m, r);
        if (b >= 0) role_bone[b] = 1;
    }
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        int b = charmap_bone(a, m, r);
        // the fingers too: a curl control between the hand and the first joint (the user's Policial Suzana: FingerRoll,
        // the parent of the whole finger and added by the middle joint) kept the turn an old action left on it, 41 degrees
        if (b < 0 || r == CR_ROOT || r == CR_HIPS) continue;
        int pb = -1;
        for (int pr = charmap_parent_role(m, r); pr != CR_NONE && pb < 0; pr = charmap_parent_role(m, pr)) pb = charmap_bone(a, m, pr);
        if (pb < 0) continue;
        int between[8], n = 0;
        bool reaches = false;
        for (int x = a->bones[b].parent; x >= 0 && n < 8; x = a->bones[x].parent) {
            if (x == pb) {
                reaches = true;
                break;
            }
            if (role_bone[x]) break;
            between[n++] = x;
        }
        if (!reaches) continue;
        for (int k = 0; k <= n; k++) {
            int x = k < n ? between[k] : b;
            if (chan_rest(&a->bones[x], k < n)) {
                changed++;
                if (mask) mask[x] = 1;
            }
        }
    }
    free(role_bone);
    return changed;
}

bool retarget_apply(Retarget* rt, const RetargetSourcePose* sp, Armature* dst, const CharMap* dm, float dt, RetargetResult* res) {
    RetargetResult local;
    if (!res) res = &local;
    memset(res, 0, sizeof *res);
    if (!rt || !rt->bound || !sp || !dst || !dm || !sp->has[CR_HIPS]) return false;
    if (rt->p.in_place) sp = source_in_place(rt, sp);
    retarget_rest_between_joints(dst, dm, NULL);
    if (rt->hooks.evaluate) rt->hooks.evaluate(rt->hooks.user, dst);
    else armature_update(dst);
    CharIk* ik = &rt->ik;
    unsigned flags = (rt->p.fingers ? CHARIK_FINGERS : 0u) | (rt->p.limits ? 0u : CHARIK_NO_LIMITS);
    if (!charik_build(dst, dm, flags, ik)) return false;
    if (rt->hooks.tree) rt->hooks.tree(rt->hooks.user, dst, dm, ik);
    int n = ik->n;
    // the tree as it is: each joint's place and turn in its parent's frame (what a joint that is not driven keeps)
    vec3* off = rt->off;
    vec3* pos = rt->pos;
    float (*local_rot)[4] = rt->local_rot;
    float (*rot)[4] = rt->rot;
    for (int i = 0; i < n; i++) {
        const FbikJoint* j = &ik->joints[i];
        float q[4];
        q_from_d(j->rot, q);
        if (j->parent < 0) {
            off[i] = v3(0, 0, 0);
            q_copy(local_rot[i], q);
            continue;
        }
        float pq[4], inv[4];
        q_from_d(ik->joints[j->parent].rot, pq);
        quat_conjugate(pq, inv);
        off[i] = q_rot(inv, v3_sub(v_from_d(j->pos), v_from_d(ik->joints[j->parent].pos)));
        quat_mul(inv, q, local_rot[i]);
        if (rt->p.mode == RETARGET_MODE_RGBMOCAP) {
            // the joints as far apart as at rest (bones never stretch: a rig that stretches its own bones, by Stretch To
            // or a stretching IK, would otherwise feed the stretch of the last frame into this one)
            const Bone* bp = &dst->bones[ik->bone[j->parent]];
            float rq[4], rinv[4];
            charpose_bone_rotation(bp, true, rq);
            quat_conjugate(rq, rinv);
            off[i] = q_rot(rinv, v3_sub(dst->bones[ik->bone[i]].head, bp->head));
        }
    }
    // the source's turns along its spine and its neck
    float hips_d[4], spine_d[5][4], neck_d[2][4], top_d[4];
    quat_identity(hips_d);
    source_delta(rt, sp, CR_HIPS, hips_d);
    int ns = 0, nn = 0;
    for (int k = 0; k < rt->src_spine_n; k++)
        if (source_delta(rt, sp, rt->src_spine[k], spine_d[ns])) ns++;
    q_copy(top_d, ns ? spine_d[ns - 1] : hips_d);
    for (int k = 0; k < rt->src_neck_n; k++)
        if (source_delta(rt, sp, rt->src_neck[k], neck_d[nn])) nn++;
    // pass 1: the turns by role, the bones above first (the tree is parents first)
    bool offsets = false;
    for (int r = CR_NONE + 1; r < CR_COUNT && !offsets; r++) {
        float q[4];
        offsets = role_offset_quat(&rt->p, r, q);
    }
    float (*wacc)[4] = rt->wacc;
    for (int i = 0; i < n; i++) {
        const FbikJoint* j = &ik->joints[i];
        int role = ik->role[i];
        float d[4];
        bool driven = false;
        if (!j->locked && rt->dst_has[role]) {
            if (role >= CR_SPINE1 && role <= CR_CHEST) {
                int at = -1;
                for (int k = 0; k < rt->dst_spine_n; k++)
                    if (rt->dst_spine[k] == role) at = k;
                if (ns > 0 && at >= 0) resample(hips_d, spine_d, ns, at, rt->dst_spine_n, d), driven = true;
            } else if (role == CR_NECK1 || role == CR_NECK2) {
                int at = -1;
                for (int k = 0; k < rt->dst_neck_n; k++)
                    if (rt->dst_neck[k] == role) at = k;
                if (nn > 0 && at >= 0) resample(top_d, neck_d, nn, at, rt->dst_neck_n, d), driven = true;
            } else driven = source_delta(rt, sp, role, d);
        }
        if (driven) {
            quat_mul(d, rt->dref[role], rot[i]);
            quat_normalize(rot[i]);
            res->roles++;
        } else if (j->parent >= 0) {
            quat_mul(rot[j->parent], local_rot[i], rot[i]);
            quat_normalize(rot[i]);
        } else q_copy(rot[i], local_rot[i]);
        if (offsets) {
            // the adjustments per bone: a driven joint takes the turns the adjustments above it added (its turn is
            // absolute); a joint that follows its parent already has them. Its own adjustment turns it about its axes.
            float o[4], t[4];
            if (j->parent >= 0) q_copy(wacc[i], wacc[j->parent]);
            else quat_identity(wacc[i]);
            if (driven && j->parent >= 0) {
                quat_mul(wacc[i], rot[i], t);
                quat_normalize(t);
                q_copy(rot[i], t);
            }
            if (role_offset_quat(&rt->p, role, o)) {
                float after[4], inv[4], w[4];
                quat_mul(rot[i], o, after);
                quat_normalize(after);
                quat_conjugate(rot[i], inv);
                quat_mul(after, inv, w); // the same turn in armature space
                quat_mul(w, wacc[i], t);
                quat_normalize(t);
                q_copy(wacc[i], t);
                q_copy(rot[i], after);
            }
        }
        if (j->parent < 0) pos[i] = rt->p.mode == RETARGET_MODE_RGBMOCAP ? retarget_rgb_hips(rt, sp) : retarget_map_point(rt, sp->pos[CR_HIPS]);
        else pos[i] = v3_add(pos[j->parent], q_rot(rot[j->parent], off[i]));
    }
    // the feet on the floor: given by the source, or detected (low and slow)
    bool contacts[2] = { false, false };
    for (int s = 0; s < 2; s++) {
        int foot = s ? CR_FOOT_R : CR_FOOT_L;
        if (!sp->has[foot] || !rt->p.foot_contact) continue;
        if (sp->has_contact) contacts[s] = sp->contact[s];
        else if (rt->have_prev) contacts[s] = retarget_detect_contact(rt, s, sp->pos[foot], rt->prev_foot[s], dt);
    }
    if (rt->p.mode == RETARGET_MODE_RGBMOCAP) {
        retarget_rgb_solve(rt, sp, contacts, dt, res);
        vec3 goal[2];
        bool has[2] = { false, false };
        for (int s = 0; s < 2; s++) {
            int d = s ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
            int hand = CR_HAND_L + d, arm = CR_UPPER_ARM_L + d, ja = ik->joint_of_role[arm];
            if (sp->has[CR_FOOT_L + d]) rt->prev_foot[s] = sp->pos[CR_FOOT_L + d];
            if (rt->p.hands == RTH_FK || !sp->has[hand] || ja < 0) continue;
            if (rt->p.hands == RTH_WORLD) goal[s] = retarget_map_point(rt, sp->pos[hand]), has[s] = true;
            else if (sp->has[arm] && rt->src_arm[s] > 1e-6f && rt->dst_arm[s] > 1e-6f)
                goal[s] = v3_add(pos[ja], v3_scale(v3_sub(sp->pos[hand], sp->pos[arm]), rt->dst_arm[s] / rt->src_arm[s])), has[s] = true;
        }
        if (has[0] || has[1]) retarget_rgb_arms(rt, goal, has, res);
        rt->have_prev = true;
    }
    for (int i = 0; i < n; i++) {
        v_to_d(pos[i], ik->joints[i].pos);
        q_to_d(rot[i], ik->joints[i].rot);
    }
    // pass 2: where the feet and the hands go
    FbikEffector eff[8]; // 2 feet, 2 hands, the hips, the chest and the head kept
    int ne = 0, eff_foot[2] = { -1, -1 }, eff_hand[2] = { -1, -1 };
    float need = 0.0f; // how far pass 1 left the effectors from their targets
    for (int s = 0; s < 2 && rt->p.mode == RETARGET_MODE_ROLES; s++) {
        int d = s ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
        int foot = CR_FOOT_L + d, jf = ik->joint_of_role[foot];
        if (sp->has[foot] && jf >= 0) {
            vec3 src_p = sp->pos[foot], tgt = map_foot(rt, src_p, s);
            bool contact = contacts[s];
            if (contact) {
                if (!rt->locked[s]) {
                    // what was still fading from the last hold goes into the new one: no jump
                    float f = rt->release_left[s] > 0 ? (float)rt->release_left[s] / (float)(rt->p.release_frames + 1) : 0.0f;
                    rt->lock_pos[s] = v3(tgt.x + rt->release[s].x * f, tgt.y + rt->release[s].y * f, tgt.z);
                    rt->locked[s] = true;
                    rt->release_left[s] = 0;
                }
                tgt.x = rt->lock_pos[s].x, tgt.y = rt->lock_pos[s].y;
            } else {
                if (rt->locked[s]) {
                    rt->locked[s] = false;
                    rt->release[s] = v3(rt->lock_pos[s].x - tgt.x, rt->lock_pos[s].y - tgt.y, 0.0f);
                    rt->release_left[s] = rt->p.release_frames;
                }
                if (rt->release_left[s] > 0) {
                    float f = (float)rt->release_left[s] / (float)(rt->p.release_frames + 1);
                    tgt.x += rt->release[s].x * f, tgt.y += rt->release[s].y * f;
                    rt->release_left[s]--;
                }
            }
            rt->prev_foot[s] = src_p;
            res->contact[s] = contact;
            if (rt->p.ik_feet) {
                FbikEffector* e = &eff[ne];
                memset(e, 0, sizeof *e);
                e->joint = jf;
                e->use_pos = e->use_rot = true;
                e->pin = true;
                e->weight = 1.0;
                v_to_d(tgt, e->pos);
                q_to_d(rot[jf], e->rot);
                need = fmaxf(need, v3_len(v3_sub(tgt, pos[jf])));
                eff_foot[s] = ne++;
            }
        }
        int hand = CR_HAND_L + d, arm = CR_UPPER_ARM_L + d, jh = ik->joint_of_role[hand], ja = ik->joint_of_role[arm];
        if (rt->p.hands != RTH_FK && sp->has[hand] && jh >= 0) {
            vec3 tgt;
            bool ok = true;
            if (rt->p.hands == RTH_WORLD) tgt = retarget_map_point(rt, sp->pos[hand]);
            else if (sp->has[arm] && ja >= 0 && rt->src_arm[s] > 1e-6f && rt->dst_arm[s] > 1e-6f)
                tgt = v3_add(pos[ja], v3_scale(v3_sub(sp->pos[hand], sp->pos[arm]), rt->dst_arm[s] / rt->src_arm[s]));
            else ok = false;
            if (ok) {
                FbikEffector* e = &eff[ne];
                memset(e, 0, sizeof *e);
                e->joint = jh;
                e->use_pos = e->use_rot = true;
                e->weight = 1.0;
                v_to_d(tgt, e->pos);
                q_to_d(rot[jh], e->rot);
                need = fmaxf(need, v3_len(v3_sub(tgt, pos[jh])));
                eff_hand[s] = ne++;
            }
        }
    }
    if (rt->p.mode == RETARGET_MODE_ROLES) rt->have_prev = true;
    if (ne > 0 && need > 2e-5f * (1.0f + ik->height)) {
        // what pass 1 gave stays where the feet and the hands leave it free: the hips in their place and turn (the
        // legs give way before the hips do), the chest's and the head's turns (a hand out of reach bends the arm, not the
        // spine: a video mocap's hands, off in depth, folded a 5-bone spine over by 100 degrees)
        static const int keep[3] = { CR_HIPS, CR_CHEST, CR_HEAD };
        for (int k = 0; k < 3; k++) {
            int j = ik->joint_of_role[keep[k]];
            if (j < 0) continue;
            FbikEffector* e = &eff[ne++];
            memset(e, 0, sizeof *e);
            e->joint = j;
            e->use_pos = k == 0;
            e->use_rot = true;
            e->weight = k == 0 ? 4.0 : 1.0;
            v_to_d(pos[j], e->pos);
            q_to_d(rot[j], e->rot);
        }
        FbikParams fp;
        charik_params(ik, &fp);
        fp.use_limits = rt->p.limits;
        fp.root_stiffness = 8.0; // the hips stay where the source's are unless a leg cannot reach
        FbikResult fr;
        memset(&fr, 0, sizeof fr);
        res->solved = charik_solve(ik, eff, ne, &fp, &fr);
        res->iterations = fr.iterations;
    }
    for (int s = 0; s < 2; s++) {
        if (eff_foot[s] >= 0) res->foot_error[s] = v3_len(v3_sub(v_from_d(ik->joints[eff[eff_foot[s]].joint].pos), v_from_d(eff[eff_foot[s]].pos)));
        if (eff_hand[s] >= 0) res->hand_error[s] = v3_len(v3_sub(v_from_d(ik->joints[eff[eff_hand[s]].joint].pos), v_from_d(eff[eff_hand[s]].pos)));
    }
    if (rt->hooks.write) {
        rt->hooks.write(rt->hooks.user, dst, dm, ik);
        // a control rig may not take the pose in one go (a control written before the one it follows): the same pose
        // is written again when the skeleton is not there yet
        for (int pass = 0; pass < 2; pass++) {
            float worst_rot = 0.0f, worst_pos = 0.0f;
            for (int i = 0; i < n; i++) {
                if (ik->joints[i].locked) continue;
                float shown[4], want[4];
                charpose_bone_rotation(&dst->bones[ik->bone[i]], false, shown);
                q_from_d(ik->joints[i].rot, want);
                worst_rot = fmaxf(worst_rot, q_angle(shown, want));
                worst_pos = fmaxf(worst_pos, v3_len(v3_sub(bone_pose_head(&dst->bones[ik->bone[i]]), v_from_d(ik->joints[i].pos))));
            }
            if (worst_rot < 2e-3f && worst_pos < 2e-4f * (1.0f + ik->height)) break;
            rt->hooks.write(rt->hooks.user, dst, dm, ik);
        }
    } else charik_write_pose(dst, dm, ik);
    // the generic chains: each bone turns from its rest orientation by the source chain's turn at the same place
    for (int c = 0; c < rt->chain_count; c++) {
        const RtChain* ch = &rt->chains[c];
        int len = sp->chain_len[c];
        if (len <= 0) continue;
        float base[4];
        quat_identity(base);
        // what the chain hangs from: the turn of the source's first bone's start is the first bone's own
        q_copy(base, sp->chain_delta[c][0]);
        for (int k = 0; k < ch->dst_n; k++) {
            int b = ch->dst_bone[k];
            if (pose_bone_rig_driven(&dst->bones[b])) continue; // a bone the rig drives (its limits alone: it is posed, then kept in them)
            float d[4], want[4];
            resample(base, sp->chain_delta[c], len, k, ch->dst_n, d);
            quat_mul(d, ch->dst_rest[k], want);
            quat_normalize(want);
            if (rt->hooks.evaluate) rt->hooks.evaluate(rt->hooks.user, dst);
            else armature_update(dst);
            vec3 loc, scale, old_loc = dst->bones[b].loc, old_scale = dst->bones[b].scale;
            mat4 r;
            mat4_decompose(dst->bones[b].pose, &loc, &r, &scale);
            armature_set_pose_matrix(dst, b, mat4_mul(mat4_translate(loc), mat4_mul(mat4_from_quat(want), mat4_scale(scale))));
            dst->bones[b].loc = old_loc, dst->bones[b].scale = old_scale;
            res->chain_bones++;
        }
    }
    if (rt->chain_count) {
        if (rt->hooks.evaluate) rt->hooks.evaluate(rt->hooks.user, dst);
        else armature_update(dst);
    }
    // the rig's own limits (Limit Rotation / Location in Local Space): the channels kept inside them, the bones under a
    // clamped one making up for it, so the keys never go past what the rig allows
    res->limited_bones = pose_limits_apply(dst);
    if (res->limited_bones > 0 && rt->hooks.evaluate) rt->hooks.evaluate(rt->hooks.user, dst);
    return true;
}

bool retarget_pose(Retarget* rt, const Armature* src, const CharMap* sm, Armature* dst, const CharMap* dm, float dt, RetargetResult* res) {
    if (!rt || !src || !sm) return false;
    retarget_source_pose(rt, src, sm, &rt->sp);
    return retarget_apply(rt, &rt->sp, dst, dm, dt, res);
}

float retarget_position_error(const Retarget* rt, const RetargetSourcePose* sp, const Armature* dst, const CharMap* dm, int* worst_role, float* mean) {
    float worst = 0.0f, sum = 0.0f;
    int n = 0, wr = CR_NONE;
    for (int r = CR_HIPS; r < CR_COUNT; r++) {
        if (!sp->has[r] || !rt->dst_has[r] || charrole_is_twist(r)) continue;
        int b = charmap_bone(dst, dm, r);
        if (b < 0) continue;
        float e = v3_len(v3_sub(bone_pose_head(&dst->bones[b]), retarget_map_point(rt, sp->pos[r])));
        sum += e, n++;
        if (e > worst) worst = e, wr = r;
    }
    if (worst_role) *worst_role = wr;
    if (mean) *mean = n ? sum / (float)n : 0.0f;
    return worst;
}

float retarget_rotation_error(const Retarget* rt, const RetargetSourcePose* sp, const Armature* dst, const CharMap* dm, bool outside_ik, int* worst_role) {
    float worst = 0.0f;
    int wr = CR_NONE;
    for (int r = CR_HIPS; r < CR_COUNT; r++) {
        if (!sp->has[r] || !rt->src.has[r] || !rt->dst_has[r] || charrole_is_twist(r)) continue;
        if (r >= CR_SPINE1 && r <= CR_NECK2 && (rt->src_spine_n != rt->dst_spine_n || rt->src_neck_n != rt->dst_neck_n)) continue; // resampled
        if (outside_ik) {
            int k = r < CR_SIDE_FIRST ? -1 : (r - CR_SIDE_FIRST) % CR_SIDE_COUNT;
            if (r <= CR_CHEST || (k >= 0 && k <= 3) || (k >= 19 && k <= 22)) continue; // hips, spine, clavicle and arm, leg, foot and toe
        }
        int b = charmap_bone(dst, dm, r);
        if (b < 0) continue;
        float sd[4], now[4], dd[4];
        q_delta(sp->quat[r], rt->sref[r], sd);
        charpose_bone_rotation(&dst->bones[b], false, now);
        q_delta(now, rt->dref[r], dd);
        float e = q_angle(sd, dd);
        if (e > worst) worst = e, wr = r;
    }
    if (worst_role) *worst_role = wr;
    return worst;
}

float retarget_role_rotation_error(const Retarget* rt, const RetargetSourcePose* sp, const Armature* dst, const CharMap* dm, int r) {
    if (!rt || r <= CR_NONE || r >= CR_COUNT || !sp->has[r] || !rt->src.has[r] || !rt->dst_has[r]) return 0.0f;
    int b = charmap_bone(dst, dm, r);
    if (b < 0) return 0.0f;
    float sd[4], now[4], dd[4];
    q_delta(sp->quat[r], rt->sref[r], sd);
    charpose_bone_rotation(&dst->bones[b], false, now);
    q_delta(now, rt->dref[r], dd);
    return q_angle(sd, dd);
}

bool retarget_solved_joint(const Retarget* rt, int r, vec3* pos) {
    if (!rt || r <= CR_NONE || r >= CR_COUNT || rt->ik.n <= 0) return false;
    int j = rt->ik.joint_of_role[r];
    if (j < 0) return false;
    *pos = v_from_d(rt->ik.joints[j].pos);
    return true;
}

float retarget_source_floor(const Retarget* rt) { return rt ? rt->src.floor : 0.0f; }
float retarget_source_ankle(const Retarget* rt, int side) { return rt && side >= 0 && side < 2 ? rt->src_ankle[side] : 0.0f; }

void retarget_set_source_lift(Retarget* rt, float lift) {
    if (rt) rt->src_lift = lift;
}

bool retarget_detect_contact_ex(const Retarget* rt, int s, vec3 now, vec3 prev, float dt, float height_k, float speed_k) {
    if (!rt || dt <= 1e-6f || rt->src_hip_height <= 1e-6f) return false;
    float over = now.z - rt->src.floor - rt->src_ankle[s];
    float speed = v3_len(v3_sub(now, prev)) / dt;
    return over < height_k * rt->p.contact_height * rt->src_hip_height && speed < speed_k * rt->p.contact_speed * rt->src_hip_height;
}

bool retarget_detect_contact(const Retarget* rt, int s, vec3 now, vec3 prev, float dt) {
    return retarget_detect_contact_ex(rt, s, now, prev, dt, 1.0f, 1.0f);
}

float retarget_source_hip_height(const Retarget* rt) { return rt ? rt->src_hip_height : 0.0f; }

bool retarget_foot_sample(Retarget* rt, const RetargetSourcePose* sp, Armature* dst, const CharMap* dm, RetargetFootSample out[2]) {
    if (!rt || !rt->bound || !out) return false;
    Retarget* keep = malloc(sizeof *keep);
    if (!keep) return false;
    memcpy(keep, rt, sizeof *keep);
    rt->p.ik_feet = false, rt->p.hands = RTH_FK, rt->p.foot_contact = false;
    RetargetSourcePose* plain = malloc(sizeof *plain);
    bool ok = false;
    if (plain) {
        memcpy(plain, sp, sizeof *plain);
        plain->has_plan = false;
        RetargetResult res;
        ok = retarget_apply(rt, plain, dst, dm, 0.0f, &res) && retarget_rgb_sample(rt, out);
        free(plain);
    }
    memcpy(rt, keep, sizeof *keep);
    free(keep);
    return ok;
}

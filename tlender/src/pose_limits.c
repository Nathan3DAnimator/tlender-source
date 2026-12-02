// The rig's own local limits applied to the pose channels (pose_limits.h).
#include "pose_limits.h"
#include "rig_euler.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static bool local_limit(const BoneConstraint* c) {
    return c->enabled && c->influence > 1e-4f && c->owner_space == CON_SPACE_LOCAL &&
           (c->type == CON_LIMIT_LOCATION || c->type == CON_LIMIT_ROTATION) && (c->axis[0] || c->axis[1] || c->axis[2]);
}

bool pose_limit_has(const Armature* a, int bone) {
    if (!a || bone < 0 || bone >= a->bone_count) return false;
    const Bone* b = &a->bones[bone];
    for (int k = 0; k < b->con_count; k++)
        if (local_limit(&b->cons[k])) return true;
    return false;
}

static float clampv(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static float wrap_angle(float a) {
    float b = a + 3.14159265f;
    return b - floorf(b / 6.28318531f) * 6.28318531f - 3.14159265f;
}
// Blender 4.2+'s clamp_angle: inside the range on the circle it stays, else the angularly nearer bound
static float limit_angle(float a, float lo, float hi) {
    if (hi - lo >= 6.28318531f) return a;
    if (hi <= lo) return lo;
    float min_w = wrap_angle(lo - a), max_w = wrap_angle(hi - a);
    if (min_w <= 0.0f && max_w >= 0.0f) return a;
    return fabsf(min_w) < fabsf(max_w) ? a + min_w : a + max_w;
}

// The constraints a clamp takes: transform: Affect Transform's (Location, Rotation and Scale at full strength, as
// Blender's transform does), else the rig's local Location and Rotation limits at their influence.
// (the bones': in Local Space; the objects' space is xform.c's)
bool limit_transform_takes(const BoneConstraint* c) {
    return c->enabled && c->influence > 0.0f && c->limit_transform &&
           (c->type == CON_LIMIT_LOCATION || c->type == CON_LIMIT_ROTATION || c->type == CON_LIMIT_SCALE) &&
           (c->axis[0] || c->axis[1] || c->axis[2]);
}

static bool takes(const BoneConstraint* c, bool transform) {
    return transform ? limit_transform_takes(c) && c->owner_space == CON_SPACE_LOCAL : local_limit(c);
}

// One limit on the channels (loc, the rotation as a quaternion, scale) by f of the way: the location and the scale
// clamped per axis (the scale as the axis' length, Blender's sizelimit: its sign kept, a zero axis left), the rotation
// as Euler angles in the constraint's order (else `order`), Blender 4.2's wrapped angles when the constraint says so.
static bool limit_one(const BoneConstraint* c, float f, vec3* loc, float q[4], vec3* scale, int order) {
    bool changed = false;
    if (c->type == CON_LIMIT_LOCATION || c->type == CON_LIMIT_SCALE) {
        bool sc = c->type == CON_LIMIT_SCALE;
        vec3* ch = sc ? scale : loc;
        float v[3] = { ch->x, ch->y, ch->z };
        for (int i = 0; i < 3; i++) {
            if (!c->axis[i]) continue;
            float m = sc ? fabsf(v[i]) : v[i];
            if (sc && m == 0.0f) continue;
            float w = clampv(m, c->min[i], c->max[i]);
            if (sc && v[i] < 0.0f) w = -w;
            w = v[i] + f * (w - v[i]);
            if (fabsf(w - v[i]) > 1e-7f) v[i] = w, changed = true;
        }
        *ch = v3(v[0], v[1], v[2]);
        return changed;
    }
    if (c->type != CON_LIMIT_ROTATION) return false;
    if (c->euler_order) order = c->euler_order;
    float q0[4];
    memcpy(q0, q, sizeof q0);
    quat_normalize(q0);
    vec3 e = euler_order_from_mat(mat4_from_quat(q0), order), e0 = e;
    float* ev = &e.x;
    for (int i = 0; i < 3; i++) {
        if (!c->axis[i]) continue;
        float w = c->wrap_limit ? limit_angle(ev[i], c->min[i], c->max[i]) : clampv(ev[i], c->min[i], c->max[i]);
        ev[i] += f * (w - ev[i]);
    }
    if (fabsf(e.x - e0.x) + fabsf(e.y - e0.y) + fabsf(e.z - e0.z) < 1e-6f) return false;
    float nq[4];
    quat_from_mat4(euler_order_to_mat(e, order), nq);
    if (nq[0] * q0[0] + nq[1] * q0[1] + nq[2] * q0[2] + nq[3] * q0[3] < 0.0f) // the same side as before (keys turn the short way)
        for (int i = 0; i < 4; i++) nq[i] = -nq[i];
    memcpy(q, nq, sizeof nq);
    return true;
}

bool limit_transform_channels(const BoneConstraint* c, vec3* loc, float q[4], vec3* scale, int order) {
    return limit_transform_takes(c) && limit_one(c, 1.0f, loc, q, scale, order ? order : ROT_ORDER_XYZ);
}

static bool limit_channels(Armature* a, int bone, bool transform) {
    if (!a || bone < 0 || bone >= a->bone_count) return false;
    Bone* b = &a->bones[bone];
    bool changed = false;
    int order = b->rot_order ? b->rot_order : ROT_ORDER_XYZ;
    for (int k = 0; k < b->con_count; k++) {
        const BoneConstraint* c = &b->cons[k];
        if (!takes(c, transform)) continue;
        float f = transform || c->influence > 1.0f ? 1.0f : c->influence;
        changed |= limit_one(c, f, &b->loc, b->quat, &b->scale, order);
    }
    return changed;
}

bool pose_limit_bone(Armature* a, int bone) { return limit_channels(a, bone, false); }
bool pose_limit_transform(Armature* a, int bone) { return limit_channels(a, bone, true); }

bool pose_bone_rig_driven(const Bone* b) { // constraints other than limits set this bone's pose
    for (int k = 0; k < b->con_count; k++) {
        const BoneConstraint* c = &b->cons[k];
        if (c->enabled && c->influence > 1e-4f && c->type != CON_LIMIT_LOCATION && c->type != CON_LIMIT_ROTATION &&
            c->type != CON_LIMIT_SCALE)
            return true;
    }
    return false;
}

int pose_limits_apply(Armature* a) {
    if (!a || a->bone_count <= 0) return 0;
    int n = a->bone_count, any = 0;
    for (int i = 0; i < n && !any; i++) any = pose_limit_has(a, i);
    if (!any) return 0;
    mat4* want = malloc(sizeof(mat4) * (size_t)n);
    int* depth = malloc(sizeof(int) * (size_t)n);
    bool* moved = calloc((size_t)n, sizeof(bool)); // the bone's place or turn changed (its children follow it)
    if (!want || !depth || !moved) {
        free(want), free(depth), free(moved);
        return 0;
    }
    // what the pose asks for: its channels alone (the rig's constraints would already clamp the children's parents)
    armature_update_fk(a, want);
    armature_update_fk(a, NULL);
    int maxd = 0;
    for (int i = 0; i < n; i++) {
        int d = 0;
        for (int p = a->bones[i].parent; p >= 0 && d < 1024; p = a->bones[p].parent) d++;
        depth[i] = d;
        if (d > maxd) maxd = d;
    }
    // level by level, parents first: one update of the armature per level
    int clamped = 0;
    for (int d = 0; d <= maxd; d++) {
        bool level = false;
        for (int i = 0; i < n; i++) {
            if (depth[i] != d) continue;
            Bone* b = &a->bones[i];
            int p = b->parent;
            bool under = p >= 0 && moved[p];
            bool lim = pose_limit_has(a, i);
            if (!under && !lim) continue;
            if (under && !pose_bone_rig_driven(b)) {
                // the orientation it had, at the place its parent now puts it (its own location channel kept)
                mat4 m = want[i];
                vec3 h = bone_pose_head(b);
                m.m[12] = h.x, m.m[13] = h.y, m.m[14] = h.z;
                armature_set_pose_matrix(a, i, m);
                moved[i] = true;
            }
            if (lim && pose_limit_bone(a, i)) clamped++, moved[i] = true;
            level = level || moved[i];
        }
        if (level) armature_update_fk(a, NULL);
    }
    armature_update(a);
    free(want), free(depth), free(moved);
    return clamped;
}

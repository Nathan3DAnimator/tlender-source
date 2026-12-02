// The reference pose of a character (pose_ref.h, plan item AM2).
#include "pose_ref.h"

#include <math.h>
#include <string.h>

#include "i18n.h"

static const char* const POSE_NAME[CRP_COUNT] = { N_("Desconhecida"), N_("Pose T"), N_("Pose A"), N_("Outra pose") };
const char* charpose_name(int p) { return p >= 0 && p < CRP_COUNT ? POSE_NAME[p] : POSE_NAME[0]; }

static vec3 quat_rotate(const float q[4], vec3 v) { return mat4_mul_dir(mat4_from_quat(q), v); }

static void mat_rotation(mat4 m, float out[4]) {
    vec3 loc, scale;
    mat4 rot;
    mat4_decompose(m, &loc, &rot, &scale);
    quat_from_mat4(rot, out);
    quat_normalize(out);
}

void charpose_bone_rotation(const Bone* b, bool rest, float out[4]) {
    // the rest matrix from the bone's own head, tail and roll: it does not depend on the armature being evaluated
    mat_rotation(rest ? bone_rest_matrix(b->head, b->tail, b->roll) : b->pose, out);
}

// The side block's index of a role (-1 for a center role) and its side sign (+1 left, -1 right).
static int side_index(int role) { return role < CR_SIDE_FIRST || role >= CR_COUNT ? -1 : (role - CR_SIDE_FIRST) % CR_SIDE_COUNT; }
static int side_base(int role) { return role - side_index(role); }
static float side_sign(int role) { return charrole_side(role) == 2 ? -1.0f : 1.0f; }

enum { SI_CLAVICLE = 0, SI_UPPER_ARM, SI_FOREARM, SI_HAND, SI_THIGH = 19, SI_SHIN, SI_FOOT, SI_TOE, SI_UA_TWIST, SI_FA_TWIST, SI_THIGH_TWIST, SI_SHIN_TWIST };

// The direction of a limb bone in the rest pose: from its joint to the next joint of the limb (the next role's
// head), so twist bones and the bone's own tail don't matter; its own head to tail when the next role has no bone.
static vec3 limb_dir(const Armature* a, const CharMap* m, int role) {
    int b = charmap_bone(a, m, role);
    if (b < 0) return v3(0, 0, 0);
    int k = side_index(role), next = -1;
    if (k == SI_UPPER_ARM || k == SI_FOREARM || k == SI_THIGH || k == SI_SHIN) next = charmap_bone(a, m, role + 1);
    vec3 d = next >= 0 ? v3_sub(a->bones[next].head, a->bones[b].head) : v3_sub(a->bones[b].tail, a->bones[b].head);
    if (v3_len(d) < 1e-6f) d = v3_sub(a->bones[b].tail, a->bones[b].head);
    return v3_norm(d);
}

// The rotation (armature space) that takes a role's bone from the rest pose to the canonical pose: the arm's bones
// swing to the arm's line (along X, `down` radians below the horizontal), each after the turn of the one above it;
// the thigh and the shin swing straight down; fingers go with the hand, twist bones with their limb bone; the rest of
// the body stays as it rests.
static void role_delta(const Armature* a, const CharMap* m, int role, float down, float out[4]) {
    quat_identity(out);
    int k = side_index(role);
    if (k < 0) return;
    int base = side_base(role);
    if (k >= 4 && k <= 18) { // a finger: the hand's turn
        role_delta(a, m, base + SI_HAND, down, out);
        return;
    }
    if (k >= SI_UA_TWIST) {
        static const int limb[4] = { SI_UPPER_ARM, SI_FOREARM, SI_THIGH, SI_SHIN };
        role_delta(a, m, base + limb[k - SI_UA_TWIST], down, out);
        return;
    }
    bool arm = k == SI_UPPER_ARM || k == SI_FOREARM || k == SI_HAND, leg = k == SI_THIGH || k == SI_SHIN;
    if (!arm && !leg) return;
    float parent[4];
    quat_identity(parent);
    if (k == SI_FOREARM || k == SI_HAND || k == SI_SHIN) role_delta(a, m, role - 1, down, parent);
    if (charmap_bone(a, m, role) < 0) { // no bone: what hangs from it still takes the turn of the bone above
        memcpy(out, parent, sizeof parent);
        return;
    }
    vec3 target = arm ? v3(side_sign(role) * cosf(down), 0.0f, -sinf(down)) : v3(0, 0, -1);
    vec3 dir = quat_rotate(parent, limb_dir(a, m, role));
    float swing[4];
    quat_between(dir, target, swing);
    quat_mul(swing, parent, out);
    quat_normalize(out);
}

int charpose_detect(const Armature* a, const CharMap* m, float angle_deg[2]) {
    float sum = 0.0f;
    int n = 0;
    bool forward = false;
    for (int s = 0; s < 2; s++) {
        int role = s ? CR_UPPER_ARM_R : CR_UPPER_ARM_L;
        if (angle_deg) angle_deg[s] = 0.0f;
        if (charmap_bone(a, m, role) < 0) continue;
        vec3 d = limb_dir(a, m, role);
        float ang = atan2f(-d.z, sqrtf(d.x * d.x + d.y * d.y)) * 180.0f / TL_PI;
        if (angle_deg) angle_deg[s] = ang;
        // an arm that points forward or back more than to its side is neither a T nor an A
        if (fabsf(d.y) > fabsf(d.x) && fabsf(ang) < 65.0f) forward = true;
        sum += ang;
        n++;
    }
    if (!n) return CRP_UNKNOWN;
    float ang = sum / (float)n;
    if (forward) return CRP_OTHER;
    if (fabsf(ang) <= 20.0f) return CRP_T;
    if (ang > 20.0f && ang <= 65.0f) return CRP_A;
    return CRP_OTHER;
}

bool charpose_role_target(const Armature* a, const CharMap* m, int role, float arm_down_deg, float out[4]) {
    int b = charmap_bone(a, m, role);
    if (b < 0) return false;
    float delta[4], rest[4];
    role_delta(a, m, role, arm_down_deg * TL_PI / 180.0f, delta);
    charpose_bone_rotation(&a->bones[b], true, rest);
    quat_mul(delta, rest, out);
    quat_normalize(out);
    return true;
}

int charpose_update(const Armature* a, CharMap* m) {
    m->rest_pose = (uint8_t)charpose_detect(a, m, m->rest_arm_angle);
    int n = 0;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        CharRoleMap* rm = &m->roles[r];
        rm->has_ref = charpose_role_target(a, m, r, 0.0f, rm->ref_quat);
        if (!rm->has_ref) quat_identity(rm->ref_quat);
        n += rm->has_ref;
    }
    return n;
}

int charpose_roles_by_depth(const Armature* a, const CharMap* m, int* out) {
    int n = 0, depth[CR_COUNT];
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        int b = charmap_control(a, m, r);
        if (b < 0) continue;
        int d = 0;
        for (int p = a->bones[b].parent; p >= 0 && d < a->bone_count; p = a->bones[p].parent) d++;
        int at = n++;
        for (; at > 0 && depth[at - 1] > d; at--) {
            depth[at] = depth[at - 1];
            out[at] = out[at - 1];
        }
        depth[at] = d;
        out[at] = r;
    }
    return n;
}

void charpose_set_role_rotation(Armature* a, const CharMap* m, int role, const float q[4]) {
    int bone = charmap_bone(a, m, role), posed = charmap_control(a, m, role);
    if (bone < 0 || posed < 0) return;
    float want[4];
    memcpy(want, q, sizeof want);
    if (posed != bone) {
        // the control turns by what the skeleton bone still has to turn (armature space)
        float cur[4], inv[4], delta[4], ctrl[4];
        charpose_bone_rotation(&a->bones[bone], false, cur);
        quat_conjugate(cur, inv);
        quat_mul(q, inv, delta);
        charpose_bone_rotation(&a->bones[posed], false, ctrl);
        quat_mul(delta, ctrl, want);
        quat_normalize(want);
    }
    vec3 loc, scale;
    mat4 rot;
    mat4_decompose(a->bones[posed].pose, &loc, &rot, &scale);
    mat4 pose = mat4_mul(mat4_translate(loc), mat4_mul(mat4_from_quat(want), mat4_scale(scale)));
    armature_set_pose_matrix(a, posed, pose);
}

int charpose_apply(Armature* a, const CharMap* m, float arm_down_deg) {
    int order[CR_COUNT], n = charpose_roles_by_depth(a, m, order);
    for (int i = 0; i < n; i++) {
        float q[4];
        if (!charpose_role_target(a, m, order[i], arm_down_deg, q)) continue;
        armature_update(a); // the bones above are in place before this one is set
        charpose_set_role_rotation(a, m, order[i], q);
    }
    armature_update(a);
    return n;
}

// The full-body solver on a character (fbik_char.h, plan item AM4).
#include "fbik_char.h"

#include <math.h>
#include <string.h>

#include "joint_limits.h"
#include "pose_ref.h"

static int side_index(int role) { return role < CR_SIDE_FIRST || role >= CR_COUNT ? -1 : (role - CR_SIDE_FIRST) % CR_SIDE_COUNT; }
enum { SI_CLAVICLE = 0, SI_UPPER_ARM, SI_FOREARM, SI_HAND, SI_THIGH = 19, SI_SHIN, SI_FOOT, SI_TOE };

float charik_role_stiffness(int role) {
    int k = side_index(role);
    if (role == CR_HIPS) return 3.0f;
    if (role >= CR_SPINE1 && role <= CR_CHEST) return 4.0f;
    if (role == CR_NECK1 || role == CR_NECK2 || role == CR_HEAD) return 6.0f;
    if (k == SI_CLAVICLE) return 8.0f;
    if (k == SI_HAND || k == SI_FOOT) return 3.0f;
    if (k == SI_TOE) return 10.0f;
    if (charrole_is_finger(role)) return 6.0f;
    return 1.0f; // upper arm, forearm, thigh, shin
}

static bool role_in_tree(int role, unsigned flags) {
    if (role == CR_ROOT || role == CR_JAW || role == CR_EYE_L || role == CR_EYE_R || charrole_is_twist(role)) return false;
    if (charrole_is_finger(role)) return (flags & CHARIK_FINGERS) != 0;
    return true;
}

static void to_d3(vec3 v, double out[3]) { out[0] = v.x, out[1] = v.y, out[2] = v.z; }
static void to_d4(const float q[4], double out[4]) {
    for (int k = 0; k < 4; k++) out[k] = q[k];
}

bool charik_build(const Armature* a, const CharMap* m, unsigned flags, CharIk* ik) {
    memset(ik, 0, sizeof *ik);
    for (int r = 0; r < CR_COUNT; r++) ik->joint_of_role[r] = -1;
    if (charmap_bone(a, m, CR_HIPS) < 0) return false;
    float zmin = 1e30f, zmax = -1e30f;
    ik->plain = !a->rest_position;
    for (int b = 0; b < a->bone_count; b++)
        if (a->bones[b].con_count > 0) ik->plain = false;
    // the roles in the order of the enum: a role's parent always comes before it
    for (int role = CR_HIPS; role < CR_COUNT && ik->n < FBIK_MAX_JOINTS; role++) {
        if (!role_in_tree(role, flags)) continue;
        int bone = charmap_bone(a, m, role);
        if (bone < 0) continue;
        int parent = -1;
        if (role != CR_HIPS) {
            // the nearest role above that is in the tree
            for (int pr = charmap_parent_role(m, role); pr != CR_NONE; pr = charmap_parent_role(m, pr))
                if (ik->joint_of_role[pr] >= 0) {
                    parent = ik->joint_of_role[pr];
                    break;
                }
            if (parent < 0) continue; // hangs from nothing the tree has
        }
        int i = ik->n++;
        FbikJoint* j = &ik->joints[i];
        fbik_joint_init(j);
        ik->role[i] = role;
        ik->bone[i] = bone;
        ik->posed[i] = charmap_control(a, m, role);
        if (ik->posed[i] != bone) ik->plain = false;
        ik->joint_of_role[role] = i;
        j->parent = parent;
        const Bone* b = &a->bones[bone];
        vec3 head = bone_pose_head(b);
        // the limb turns at its real joint: a side bone whose FK control lies along it and starts above it (Auto-Rig
        // Pro's "thigh_stretch" covers only the lower part of the thigh, its control "c_thigh_fk" runs from the hip)
        // pivots at the control's head, where the animator's rotation turns it; turning about the middle of the thigh
        // made the solver splay and twist the legs to lower the hips
        int ctl = charmap_control(a, m, role);
        if (role >= CR_SIDE_FIRST && ctl >= 0 && ctl != bone) {
            vec3 ch = bone_pose_head(&a->bones[ctl]), ct = bone_pose_tail(&a->bones[ctl]), cd = v3_sub(ct, ch);
            vec3 bd = v3_sub(bone_pose_tail(b), head);
            float lc = v3_len(cd), lb = v3_len(bd);
            if (lc > 1e-6f && lb > 1e-6f && v3_dot(cd, bd) > 0.95f * lc * lb) {
                // the bone's head lies on the control's line, between its head and tail
                vec3 hp = v3_sub(head, ch);
                float along = v3_dot(hp, cd) / lc;
                vec3 off = v3_sub(hp, v3_scale(cd, along / lc));
                if (along > 0.02f * lc && along < lc && v3_len(off) < 0.06f * lc) head = ch;
            }
        }
        float q[4];
        charpose_bone_rotation(b, false, q);
        to_d3(head, j->pos);
        to_d4(q, j->rot);
        j->stiffness = charik_role_stiffness(role);
        zmin = fminf(zmin, head.z), zmax = fmaxf(zmax, head.z);
        const CharRoleMap* rm = &m->roles[role];
        CharJointFrame f;
        if (!(flags & CHARIK_NO_LIMITS) && rm->has_limit && parent >= 0 && charlimit_joint_frame(a, m, role, &f) && f.parent_role == ik->role[parent]) {
            j->has_limit = true;
            to_d4(f.ref, j->ref);
            to_d4(f.parent_ref, j->parent_ref);
            to_d3(f.d, j->axis_d);
            to_d3(f.a, j->axis_a);
            to_d3(f.b, j->axis_b);
            for (int k = 0; k < 3; k++) j->lim_min[k] = rm->lim_min[k], j->lim_max[k] = rm->lim_max[k];
        }
        if (rm->mass > 0.0f) {
            // the segment runs from the joint to the next joint of the limb (the bone's tail elsewhere), as in
            // charmap_center_of_mass
            int k = side_index(role), next = -1;
            if (k == SI_UPPER_ARM || k == SI_FOREARM || k == SI_THIGH || k == SI_SHIN) next = charmap_bone(a, m, role + 1);
            vec3 p1 = next >= 0 ? bone_pose_head(&a->bones[next]) : bone_pose_tail(b);
            vec3 c = v3_scale(v3_sub(p1, head), rm->mass_center);
            float inv[4];
            quat_conjugate(q, inv);
            to_d3(mat4_mul_dir(mat4_from_quat(inv), c), j->mass_center);
            j->mass = rm->mass;
        }
    }
    ik->height = zmax > zmin ? zmax - zmin : 1.0f;
    return ik->n > 0;
}

bool charik_effector(const CharIk* ik, int role, FbikEffector* out) {
    memset(out, 0, sizeof *out);
    if (role <= CR_NONE || role >= CR_COUNT || ik->joint_of_role[role] < 0) return false;
    out->joint = ik->joint_of_role[role];
    memcpy(out->pos, ik->joints[out->joint].pos, sizeof out->pos);
    memcpy(out->rot, ik->joints[out->joint].rot, sizeof out->rot);
    out->weight = 1.0;
    return true;
}

void charik_params(const CharIk* ik, FbikParams* out) {
    memset(out, 0, sizeof *out);
    out->max_iterations = 60;
    out->tolerance = 1e-5;
    out->root_stiffness = 2.0;
    out->max_step = 0.08 * (double)ik->height;
    out->rot_length = 0.15 * (double)ik->height;
    out->use_limits = true;
    // the comfort terms of the solver (twist_stiffness, soft_limit, home_pull) stay off: measured on the rigs of the
    // drag tool's reports they did not help (the twists came from the limbs' pivot and the feet, fixed elsewhere)
}

bool charik_solve(CharIk* ik, const FbikEffector* effectors, int count, const FbikParams* params, FbikResult* result) {
    return fbik_solve(ik->joints, ik->n, effectors, count, params, result);
}

static mat4 joint_pose_matrix(const FbikJoint* j, vec3 loc, vec3 scale) {
    float q[4] = { (float)j->rot[0], (float)j->rot[1], (float)j->rot[2], (float)j->rot[3] };
    return mat4_mul(mat4_translate(loc), mat4_mul(mat4_from_quat(q), mat4_scale(scale)));
}

static int bone_depth(const Armature* a, int bone) {
    int d = 0;
    for (int p = a->bones[bone].parent; p >= 0 && d < a->bone_count; p = a->bones[p].parent) d++;
    return d;
}

// A plain skeleton: one pass down the armature. A joint's bone takes the solver's rotation (the hips its place too)
// and its channels are set from it; every other bone keeps its channels and follows.
// A role's bone that does not hang below the bone of the role above it (a foot parented to the root, as an IK control
// of a rig whose constraints did not come with its FBX; a deforming bone parented to the rig's trajectory): turning it
// does not bring it to its place, so its place is written too.
static bool detached_joint(const Armature* a, const CharIk* ik, int i) {
    int p = ik->joints[i].parent;
    if (p < 0) return false;
    for (int b = a->bones[ik->bone[i]].parent; b >= 0; b = a->bones[b].parent)
        if (b == ik->bone[p]) return false;
    return true;
}

static int write_plain(Armature* a, const CharIk* ik) {
    int n = a->bone_count;
    int joint_of_bone[1024], order[1024], depth[1024];
    if (n > 1024) return 0;
    for (int b = 0; b < n; b++) joint_of_bone[b] = -1, order[b] = b, depth[b] = bone_depth(a, b);
    for (int i = 0; i < ik->n; i++) joint_of_bone[ik->bone[i]] = i;
    for (int i = 1; i < n; i++) { // by depth, stable (armatures are nearly always parents first already)
        int b = order[i], at = i;
        for (; at > 0 && depth[order[at - 1]] > depth[b]; at--) order[at] = order[at - 1];
        order[at] = b;
    }
    // a detached joint connected to a bone without a role (Auto-Rig Pro's arm_twist on the tail of its c_shoulder control,
    // the foot on the tail of its FK leg, in an FBX without the constraints): its place cannot be written, so that bone
    // turns its tail onto the joint when it is written itself (before any bone below it)
    // (the bones without a role above such a joint, up to the role above, each turn their tail onto the joint their tail
    // rests on: a helper chain that carries the joint, as Auto-Rig Pro's arm.l and forearm.l under the hand, follows)
    int aim[1024];
    for (int k = 0; k < n; k++) aim[k] = -1;
    for (int i = 0; i < ik->n; i++) {
        int bi = ik->bone[i], p = a->bones[bi].parent;
        if (p < 0 || !a->bones[bi].connected || joint_of_bone[p] >= 0 || !detached_joint(a, ik, i)) continue;
        aim[p] = i;
        for (int q = a->bones[p].parent, guard = 0; q >= 0 && joint_of_bone[q] < 0 && guard < 16; q = a->bones[q].parent, guard++)
            for (int jj = 0; jj < ik->n; jj++)
                if (v3_len(v3_sub(a->bones[ik->bone[jj]].head, a->bones[q].tail)) < 1e-4f * (1.0f + ik->height)) {
                    aim[q] = jj;
                    break;
                }
    }
    int posed = 0;
    for (int k = 0; k < n; k++) {
        int bi = order[k];
        Bone* b = &a->bones[bi];
        mat4 chan = mat4_mul(mat4_translate(b->loc), mat4_mul(mat4_from_quat(b->quat), mat4_scale(b->scale)));
        mat4 natural = armature_local_to_pose(a, bi, chan);
        int j = joint_of_bone[bi];
        if (j < 0) {
            b->pose = natural;
            if (aim[bi] >= 0) {
                const FbikJoint* cj = &ik->joints[aim[bi]];
                vec3 h = v3(natural.m[12], natural.m[13], natural.m[14]), t = mat4_mul_point(natural, v3(0, b->length, 0));
                vec3 want = v3((float)cj->pos[0], (float)cj->pos[1], (float)cj->pos[2]);
                if (v3_len(v3_sub(t, h)) > 1e-7f && v3_len(v3_sub(want, h)) > 1e-7f) {
                    float q[4];
                    quat_between(v3_sub(t, h), v3_sub(want, h), q);
                    mat4 pose = mat4_mul(mat4_mul(mat4_translate(h), mat4_mul(mat4_from_quat(q), mat4_translate(v3_scale(h, -1.0f)))), natural);
                    // too short or too long to reach from where it starts (a helper chain the turns did not move): it
                    // moves too, when it is free to
                    vec3 tip = mat4_mul_point(pose, v3(0, b->length, 0));
                    bool moved = !b->connected && v3_len(v3_sub(want, tip)) > 1e-6f;
                    if (moved) pose = mat4_mul(mat4_translate(v3_sub(want, tip)), pose);
                    vec3 old_loc = b->loc, old_scale = b->scale;
                    armature_set_pose_matrix(a, bi, pose);
                    if (!moved) b->loc = old_loc;
                    b->scale = old_scale;
                    b->pose = pose;
                }
            }
            continue;
        }
        vec3 loc, scale;
        mat4 rot;
        mat4_decompose(natural, &loc, &rot, &scale);
        const FbikJoint* fj = &ik->joints[j];
        bool detached = detached_joint(a, ik, j);
        if (fj->parent < 0 || detached) loc = v3((float)fj->pos[0], (float)fj->pos[1], (float)fj->pos[2]);
        mat4 pose = joint_pose_matrix(fj, loc, scale);
        vec3 old_loc = b->loc, old_scale = b->scale;
        armature_set_pose_matrix(a, bi, pose);
        b->scale = old_scale;                  // only the rotation changes (and the hips' place): the other channels
        if (fj->parent >= 0 && !detached) b->loc = old_loc; // keep their exact values, not a rounded copy
        b->pose = pose;
        posed++;
    }
    armature_update(a);
    return posed;
}

void charik_set_role_rotation(Armature* a, const CharMap* m, int role, const float q[4]) {
    int posed = charmap_control(a, m, role);
    if (posed < 0) return;
    vec3 loc = a->bones[posed].loc, scale = a->bones[posed].scale;
    charpose_set_role_rotation(a, m, role, q);
    a->bones[posed].loc = loc;
    a->bones[posed].scale = scale;
}

// Any rig: role by role, the bones above first, the armature evaluated before each one so that the control turns
// by what its skeleton bone still has to turn (charpose_set_role_rotation).
static int write_general(Armature* a, const CharMap* m, const CharIk* ik) {
    int order[FBIK_MAX_JOINTS], depth[FBIK_MAX_JOINTS], n = 0;
    for (int i = 0; i < ik->n; i++) {
        if (ik->posed[i] < 0) continue;
        int d = bone_depth(a, ik->posed[i]), at = n++;
        for (; at > 0 && depth[at - 1] > d; at--) depth[at] = depth[at - 1], order[at] = order[at - 1];
        depth[at] = d, order[at] = i;
    }
    for (int k = 0; k < n; k++) {
        int i = order[k];
        const FbikJoint* fj = &ik->joints[i];
        float q[4] = { (float)fj->rot[0], (float)fj->rot[1], (float)fj->rot[2], (float)fj->rot[3] };
        armature_update(a);
        charik_set_role_rotation(a, m, ik->role[i], q);
        if (fj->parent < 0 || detached_joint(a, ik, i)) {
            // the hips (and a detached bone) also move: the control by what the skeleton bone still has to move
            armature_update(a);
            vec3 want = v3((float)fj->pos[0], (float)fj->pos[1], (float)fj->pos[2]);
            vec3 delta = v3_sub(want, bone_pose_head(&a->bones[ik->bone[i]]));
            // a control rig's deforming bones that are not parented to each other (Rigify's) get there by their controls'
            // turns: a detached bone that is already in its place keeps its location channel as it was
            if (fj->parent >= 0 && v3_len(delta) < 1e-4f * (1.0f + ik->height)) continue;
            vec3 old_scale = a->bones[ik->posed[i]].scale;
            float old_quat[4];
            memcpy(old_quat, a->bones[ik->posed[i]].quat, sizeof old_quat);
            armature_set_pose_matrix(a, ik->posed[i], mat4_mul(mat4_translate(delta), a->bones[ik->posed[i]].pose));
            a->bones[ik->posed[i]].scale = old_scale;
            memcpy(a->bones[ik->posed[i]].quat, old_quat, sizeof old_quat);
        }
    }
    armature_update(a);
    return n;
}

int charik_write_pose(Armature* a, const CharMap* m, const CharIk* ik) { return ik->plain ? write_plain(a, ik) : write_general(a, m, ik); }

float charik_pose_error(const Armature* a, const CharIk* ik) {
    float worst = 0.0f;
    for (int i = 0; i < ik->n; i++) {
        vec3 h = bone_pose_head(&a->bones[ik->bone[i]]);
        vec3 p = v3((float)ik->joints[i].pos[0], (float)ik->joints[i].pos[1], (float)ik->joints[i].pos[2]);
        worst = fmaxf(worst, v3_len(v3_sub(h, p)));
    }
    return worst;
}

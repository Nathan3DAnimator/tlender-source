// Joint limits and masses of a character (joint_limits.h, plan item AM3).
#include "joint_limits.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "pose_ref.h"

#define DEG (TL_PI / 180.0f)

static int side_index(int role) { return role < CR_SIDE_FIRST || role >= CR_COUNT ? -1 : (role - CR_SIDE_FIRST) % CR_SIDE_COUNT; }
static float side_sign(int role) { return charrole_side(role) == 2 ? -1.0f : 1.0f; }
enum { SI_CLAVICLE = 0, SI_UPPER_ARM, SI_FOREARM, SI_HAND, SI_THUMB1, SI_PINKY3 = 18, SI_THIGH, SI_SHIN, SI_FOOT, SI_TOE, SI_TWIST };

static vec3 quat_rotate(const float q[4], vec3 v) { return mat4_mul_dir(mat4_from_quat(q), v); }

// --- Limits -----------------------------------------------------------------------------------------------------------------

typedef struct Range {
    float fmin, fmax, amin, amax, tmin, tmax; // degrees
} Range;

bool charlimit_preset(int role, float mn[3], float mx[3]) {
    static const Range spine = { -15, 25, -15, 15, -15, 15 }, neck = { -25, 30, -20, 20, -35, 35 }, head = { -30, 35, -25, 25, -50, 50 };
    static const Range clavicle = { -20, 20, -10, 35, -5, 5 }, upper_arm = { -60, 150, -90, 100, -90, 90 };
    static const Range forearm = { 0, 150, -3, 3, -90, 90 }, hand = { -70, 80, -30, 30, -10, 10 };
    static const Range thumb1 = { -30, 60, -40, 40, -20, 20 }, thumb23 = { -20, 80, -10, 10, -5, 5 };
    static const Range finger1 = { -20, 90, -15, 15, -5, 5 }, finger23 = { -5, 100, -3, 3, -3, 3 };
    static const Range thigh = { -30, 120, -30, 50, -45, 45 }, shin = { 0, 150, -3, 3, -10, 10 };
    static const Range foot = { -45, 25, -20, 20, -15, 15 }, toe = { -30, 60, -5, 5, -3, 3 };
    const Range* r = NULL;
    int k = side_index(role);
    if (role >= CR_SPINE1 && role <= CR_CHEST) r = &spine;
    else if (role == CR_NECK1 || role == CR_NECK2) r = &neck;
    else if (role == CR_HEAD) r = &head;
    else if (k == SI_CLAVICLE) r = &clavicle;
    else if (k == SI_UPPER_ARM) r = &upper_arm;
    else if (k == SI_FOREARM) r = &forearm;
    else if (k == SI_HAND) r = &hand;
    else if (k == SI_THUMB1) r = &thumb1;
    else if (k == SI_THUMB1 + 1 || k == SI_THUMB1 + 2) r = &thumb23;
    else if (k > SI_THUMB1 + 2 && k <= SI_PINKY3) r = (k - SI_THUMB1) % 3 == 0 ? &finger1 : &finger23;
    else if (k == SI_THIGH) r = &thigh;
    else if (k == SI_SHIN) r = &shin;
    else if (k == SI_FOOT) r = &foot;
    else if (k == SI_TOE) r = &toe;
    if (!r) return false;
    mn[0] = r->fmin * DEG, mx[0] = r->fmax * DEG;
    mn[1] = r->amin * DEG, mx[1] = r->amax * DEG;
    mn[2] = r->tmin * DEG, mx[2] = r->tmax * DEG;
    return true;
}

int charlimit_preset_human(CharMap* m) {
    int n = 0;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        CharRoleMap* rm = &m->roles[r];
        rm->has_limit = rm->bone[0] && charlimit_preset(r, rm->lim_min, rm->lim_max);
        n += rm->has_limit;
    }
    return n;
}

// The bend and the side axes of a role's joint in the canonical T pose (armature space): a positive turn about the
// first is the flexion (elbow and knee closing, arm and thigh forward, spine and head forward, wrist and fingers to
// the palm, toes up), about the second the abduction (arm and leg away from the body, upward for the arm).
static void joint_axes(int role, vec3* flex, vec3* abduct) {
    float s = side_sign(role);
    int k = side_index(role);
    if (k < 0) {
        *flex = v3(1, 0, 0);
        *abduct = v3(0, 1, 0);
    } else if (k <= SI_FOREARM) {
        *flex = v3(0, 0, -s);
        *abduct = v3(0, -s, 0);
    } else if (k <= SI_PINKY3) { // hand and fingers
        *flex = v3(0, s, 0);
        *abduct = v3(0, 0, -s);
    } else if (k == SI_THIGH) {
        *flex = v3(-1, 0, 0);
        *abduct = v3(0, -s, 0);
    } else if (k == SI_SHIN) {
        *flex = v3(1, 0, 0);
        *abduct = v3(0, -s, 0);
    } else { // foot, toe
        *flex = v3(-1, 0, 0);
        *abduct = v3(0, 0, s);
    }
}

typedef struct Joint {
    int role, parent;
    float child_ref[4], parent_ref[4]; // the canonical orientations
    float parent_pose[4];              // the parent's current rotation
    vec3 d, a, b;                      // the bone's axis in the T pose, the bend axis and the side axis (orthonormal)
} Joint;

static bool joint_setup(const Armature* a, const CharMap* m, int role, Joint* j) {
    int bone = charmap_bone(a, m, role);
    j->role = role;
    j->parent = charmap_parent_role(m, role);
    if (bone < 0 || j->parent == CR_NONE || j->parent == CR_ROOT) return false;
    int pbone = charmap_bone(a, m, j->parent);
    if (pbone < 0) return false;
    if (!charpose_role_target(a, m, role, 0.0f, j->child_ref) || !charpose_role_target(a, m, j->parent, 0.0f, j->parent_ref)) return false;
    charpose_bone_rotation(&a->bones[pbone], false, j->parent_pose);
    j->d = v3_norm(quat_rotate(j->child_ref, v3(0, 1, 0)));
    vec3 fa, fb;
    joint_axes(role, &fa, &fb);
    vec3 ap = v3_sub(fa, v3_scale(j->d, v3_dot(fa, j->d)));
    if (v3_len(ap) < 0.1f) { // the bone lies along its nominal bend axis: bend about the side axis instead
        ap = v3_sub(fb, v3_scale(j->d, v3_dot(fb, j->d)));
        fb = v3_cross(j->d, ap);
    }
    j->a = v3_norm(ap);
    j->b = v3_cross(j->d, j->a);
    if (v3_dot(j->b, fb) < 0.0f) j->b = v3_scale(j->b, -1.0f);
    return true;
}

// The joint's rotation: what the bone turned relative to the bone above it, since the T pose, in armature axes.
static void joint_rotation(const Armature* a, const CharMap* m, const Joint* j, float q[4]) {
    float child[4], inv_parent[4], inv_ref[4], t0[4], t1[4];
    charpose_bone_rotation(&a->bones[charmap_bone(a, m, j->role)], false, child);
    quat_conjugate(j->parent_pose, inv_parent);
    quat_conjugate(j->child_ref, inv_ref);
    quat_mul(j->parent_ref, inv_parent, t0);
    quat_mul(t0, child, t1);
    quat_mul(t1, inv_ref, q);
    quat_normalize(q);
    if (q[0] < 0.0f)
        for (int k = 0; k < 4; k++) q[k] = -q[k];
}

static float wrap_pi(float x) {
    while (x > TL_PI) x -= 2.0f * TL_PI;
    while (x < -TL_PI) x += 2.0f * TL_PI;
    return x;
}

// Swing and twist about the bone's axis: the twist's angle, and the swing as its rotation vector's parts along the
// bend and the side axes.
static void joint_split(const Joint* j, const float q[4], float out[3]) {
    vec3 v = v3(q[1], q[2], q[3]);
    float along = v3_dot(v, j->d);
    float twist[4] = { q[0], j->d.x * along, j->d.y * along, j->d.z * along };
    float tl = sqrtf(twist[0] * twist[0] + along * along);
    if (tl < 1e-6f) quat_identity(twist); // a half turn of pure swing
    else
        for (int k = 0; k < 4; k++) twist[k] /= tl;
    float inv[4], swing[4];
    quat_conjugate(twist, inv);
    quat_mul(q, inv, swing);
    if (swing[0] < 0.0f)
        for (int k = 0; k < 4; k++) swing[k] = -swing[k];
    vec3 sv = v3(swing[1], swing[2], swing[3]);
    float sl = v3_len(sv), angle = 2.0f * atan2f(sl, swing[0]);
    vec3 rv = sl > 1e-9f ? v3_scale(sv, angle / sl) : v3(0, 0, 0);
    out[CLIM_FLEX] = v3_dot(rv, j->a);
    out[CLIM_ABDUCT] = v3_dot(rv, j->b);
    out[CLIM_TWIST] = wrap_pi(2.0f * atan2f(twist[1] * j->d.x + twist[2] * j->d.y + twist[3] * j->d.z, twist[0]));
}

static void joint_join(const Joint* j, const float ang[3], float q[4]) {
    vec3 rv = v3_add(v3_scale(j->a, ang[CLIM_FLEX]), v3_scale(j->b, ang[CLIM_ABDUCT]));
    float angle = v3_len(rv), swing[4], twist[4];
    if (angle > 1e-9f) quat_from_axis_angle(v3_scale(rv, 1.0f / angle), angle, swing);
    else quat_identity(swing);
    quat_from_axis_angle(j->d, ang[CLIM_TWIST], twist);
    quat_mul(swing, twist, q);
    quat_normalize(q);
}

bool charlimit_angles(const Armature* a, const CharMap* m, int role, float out[3]) {
    Joint j;
    if (!joint_setup(a, m, role, &j)) return false;
    float q[4];
    joint_rotation(a, m, &j, q);
    joint_split(&j, q, out);
    return true;
}

#define LIMIT_EPS 1e-5f

static bool outside(const CharRoleMap* rm, const float ang[3], float excess[3]) {
    bool out = false;
    for (int k = 0; k < 3; k++) {
        excess[k] = ang[k] < rm->lim_min[k] - LIMIT_EPS ? ang[k] - rm->lim_min[k] : ang[k] > rm->lim_max[k] + LIMIT_EPS ? ang[k] - rm->lim_max[k] : 0.0f;
        out = out || excess[k] != 0.0f;
    }
    return out;
}

int charlimit_check(const Armature* a, const CharMap* m, int* roles, float (*excess)[3], int cap) {
    int n = 0;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        const CharRoleMap* rm = &m->roles[r];
        float ang[3], ex[3];
        if (!rm->has_limit || !charlimit_angles(a, m, r, ang) || !outside(rm, ang, ex)) continue;
        if (n < cap) {
            if (roles) roles[n] = r;
            if (excess) memcpy(excess[n], ex, sizeof ex);
        }
        n++;
    }
    return n;
}

int charlimit_clamp(Armature* a, const CharMap* m) {
    int order[CR_COUNT], n = charpose_roles_by_depth(a, m, order), changed = 0;
    bool dirty = true;
    for (int i = 0; i < n; i++) {
        int role = order[i];
        const CharRoleMap* rm = &m->roles[role];
        if (!rm->has_limit) continue;
        if (dirty) { // the bones above are where the last change left them
            armature_update(a);
            dirty = false;
        }
        Joint j;
        float q[4], ang[3], ex[3];
        if (!joint_setup(a, m, role, &j)) continue;
        joint_rotation(a, m, &j, q);
        joint_split(&j, q, ang);
        if (!outside(rm, ang, ex)) continue;
        for (int k = 0; k < 3; k++) ang[k] = clampf(ang[k], rm->lim_min[k], rm->lim_max[k]);
        // the bone's rotation with the joint inside its range: parent * parent_ref^-1 * joint * child_ref
        float inv_pref[4], t0[4], t1[4], want[4];
        joint_join(&j, ang, q);
        quat_conjugate(j.parent_ref, inv_pref);
        quat_mul(j.parent_pose, inv_pref, t0);
        quat_mul(t0, q, t1);
        quat_mul(t1, j.child_ref, want);
        quat_normalize(want);
        charpose_set_role_rotation(a, m, role, want);
        dirty = true;
        changed++;
    }
    if (dirty) armature_update(a);
    return changed;
}

// --- Masses -----------------------------------------------------------------------------------------------------------------

int charmass_segment(int role) {
    if (role <= CR_ROOT || role >= CR_COUNT) return CR_NONE;
    if (role <= CR_CHEST) return role; // hips, spine, chest
    if (role <= CR_EYE_R) return CR_HEAD; // necks, head, jaw, eyes
    int k = side_index(role), base = role - k;
    if (k == SI_CLAVICLE) return CR_CHEST;
    if (k <= SI_HAND) return role;
    if (k <= SI_PINKY3) return base + SI_HAND;
    if (k <= SI_FOOT) return role;
    if (k == SI_TOE) return base + SI_FOOT;
    static const int limb[4] = { SI_UPPER_ARM, SI_FOREARM, SI_THIGH, SI_SHIN };
    return base + limb[k - SI_TWIST];
}

// The mapped segment that takes a segment's mass: itself, else the nearest mapped segment up the body.
static int mapped_segment(const CharMap* m, int seg) {
    for (int r = seg; r != CR_NONE; r = charrole_parent(r)) {
        int s = charmass_segment(r);
        if (s != CR_NONE && s == r && m->roles[s].bone[0]) return s;
    }
    return CR_NONE;
}

// Shares of the body mass and the place of each segment's center along it (from its upper joint): the segment table
// of D. A. Winter, "Biomechanics and Motor Control of Human Movement" (pelvis 0.142, abdomen 0.139, thorax 0.216,
// head and neck 0.081, upper arm 0.028, forearm 0.016, hand 0.006, thigh 0.100, leg 0.0465, foot 0.0145).
int charmass_preset_human(CharMap* m) {
    float mass[CR_COUNT], com[CR_COUNT];
    memset(mass, 0, sizeof mass);
    for (int r = 0; r < CR_COUNT; r++) com[r] = 0.5f;
    mass[CR_HIPS] = 0.142f;
    mass[CR_CHEST] = 0.216f;
    mass[CR_HEAD] = 0.081f;
    int spines = 0;
    for (int r = CR_SPINE1; r <= CR_SPINE4; r++) spines += m->roles[r].bone[0] != 0;
    for (int r = CR_SPINE1; r <= CR_SPINE4; r++)
        if (m->roles[r].bone[0]) mass[r] = 0.139f / (float)spines;
    if (!spines) mass[CR_CHEST] += 0.139f;
    for (int s = 0; s < 2; s++) {
        int base = CR_SIDE_FIRST + s * CR_SIDE_COUNT;
        mass[base + SI_UPPER_ARM] = 0.028f, com[base + SI_UPPER_ARM] = 0.436f;
        mass[base + SI_FOREARM] = 0.016f, com[base + SI_FOREARM] = 0.430f;
        mass[base + SI_HAND] = 0.006f, com[base + SI_HAND] = 0.506f;
        mass[base + SI_THIGH] = 0.100f, com[base + SI_THIGH] = 0.433f;
        mass[base + SI_SHIN] = 0.0465f, com[base + SI_SHIN] = 0.433f;
        mass[base + SI_FOOT] = 0.0145f, com[base + SI_FOOT] = 0.5f;
    }
    float got[CR_COUNT];
    memset(got, 0, sizeof got);
    float total = 0.0f;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        if (mass[r] <= 0.0f) continue;
        int to = mapped_segment(m, r);
        if (to == CR_NONE) continue;
        got[to] += mass[r];
        total += mass[r];
    }
    int n = 0;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        m->roles[r].mass = total > 0.0f ? got[r] / total : 0.0f;
        m->roles[r].mass_center = com[r];
        n += m->roles[r].mass > 0.0f;
    }
    m->mass_source = n ? CMS_PRESET : CMS_NONE;
    return n;
}

void charmass_mesh_volumes(const Armature* a, const CharMap* m, const Mesh* mesh, double* vol) {
    if (!mesh || !mesh->vgroup_count || !mesh->face_count) return;
    // the segment each vertex group counts for: its bone's role, else the role of the nearest bone above with one
    int* seg = malloc(sizeof *seg * (size_t)mesh->vgroup_count);
    if (!seg) return;
    for (int g = 0; g < mesh->vgroup_count; g++) {
        seg[g] = CR_NONE;
        int b = armature_find_bone(a, mesh->vgroups[g].name), role = CR_NONE;
        for (int guard = 0; b >= 0 && role == CR_NONE && guard < a->bone_count; guard++) {
            role = charmap_role_of_bone(m, a->bones[b].name);
            b = a->bones[b].parent;
        }
        if (role != CR_NONE) seg[g] = mapped_segment(m, charmass_segment(role));
    }
    double local[CR_COUNT];
    memset(local, 0, sizeof local);
    double total = 0.0;
    for (uint32_t f = 0; f < mesh->face_count; f++) {
        uint32_t s = mesh->face_start[f], n = mesh->face_size[f];
        for (uint32_t i = 1; i + 1 < n; i++) {
            uint32_t tri[3] = { mesh->loops[s], mesh->loops[s + i], mesh->loops[s + i + 1] };
            vec3 p0 = mesh->co[tri[0]], p1 = mesh->co[tri[1]], p2 = mesh->co[tri[2]];
            double v = (double)v3_dot(p0, v3_cross(p1, p2)) / 6.0;
            total += v;
            for (int c = 0; c < 3; c++) {
                double sum = 0.0;
                for (int g = 0; g < mesh->vgroup_count; g++)
                    if (seg[g] != CR_NONE) sum += mesh->vgroups[g].w[tri[c]];
                if (sum <= 0.0) continue;
                for (int g = 0; g < mesh->vgroup_count; g++)
                    if (seg[g] != CR_NONE && mesh->vgroups[g].w[tri[c]] > 0.0f) local[seg[g]] += v / 3.0 * mesh->vgroups[g].w[tri[c]] / sum;
            }
        }
    }
    double sign = total < 0.0 ? -1.0 : 1.0; // a mesh with its faces inward
    for (int r = 0; r < CR_COUNT; r++) vol[r] += sign * local[r];
    free(seg);
}

bool charmass_from_volumes(CharMap* m, const double* vol) {
    double total = 0.0;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++)
        if (vol[r] > 0.0) total += vol[r];
    if (!(total > 0.0)) return false;
    bool had_centers = m->mass_source != CMS_NONE;
    if (!had_centers) charmass_preset_human(m); // the centers along the bones
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) m->roles[r].mass = vol[r] > 0.0 ? (float)(vol[r] / total) : 0.0f;
    m->mass_source = CMS_MESH;
    return true;
}

bool charmap_center_of_mass(const Armature* a, const CharMap* m, vec3* com, float* total) {
    vec3 sum = v3(0, 0, 0);
    float mass = 0.0f;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        const CharRoleMap* rm = &m->roles[r];
        int b = rm->mass > 0.0f ? charmap_bone(a, m, r) : -1;
        if (b < 0) continue;
        // the segment runs from the bone's joint to the next joint of the limb (its own tail elsewhere)
        int k = side_index(r), next = -1;
        if (k == SI_UPPER_ARM || k == SI_FOREARM || k == SI_THIGH || k == SI_SHIN) next = charmap_bone(a, m, r + 1);
        vec3 p0 = bone_pose_head(&a->bones[b]), p1 = next >= 0 ? bone_pose_head(&a->bones[next]) : bone_pose_tail(&a->bones[b]);
        sum = v3_add(sum, v3_scale(v3_add(p0, v3_scale(v3_sub(p1, p0), rm->mass_center)), rm->mass));
        mass += rm->mass;
    }
    if (total) *total = mass;
    if (!(mass > 0.0f)) return false;
    if (com) *com = v3_scale(sum, 1.0f / mass);
    return true;
}

// --- For a solver ------------------------------------------------------------------------------------------------------------

bool charlimit_joint_frame(const Armature* a, const CharMap* m, int role, CharJointFrame* out) {
    Joint j;
    if (!joint_setup(a, m, role, &j)) return false;
    out->parent_role = j.parent;
    memcpy(out->ref, j.child_ref, sizeof out->ref);
    memcpy(out->parent_ref, j.parent_ref, sizeof out->parent_ref);
    out->d = j.d;
    out->a = j.a;
    out->b = j.b;
    return true;
}

bool charlimit_set_angles(Armature* a, const CharMap* m, int role, const float ang[3]) {
    Joint j;
    if (!joint_setup(a, m, role, &j)) return false;
    // the bone's rotation for those angles: parent * parent_ref^-1 * joint * child_ref (as charlimit_clamp)
    float q[4], inv_pref[4], t0[4], t1[4], want[4];
    joint_join(&j, ang, q);
    quat_conjugate(j.parent_ref, inv_pref);
    quat_mul(j.parent_pose, inv_pref, t0);
    quat_mul(t0, q, t1);
    quat_mul(t1, j.child_ref, want);
    quat_normalize(want);
    charpose_set_role_rotation(a, m, role, want);
    return true;
}

// Pose by dragging without the interface (pose_drag.h, plan item AM5).
#include "pose_drag.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "fbik_char.h"
#include "i18n.h"
#include "joint_limits.h"
#include "pose_ref.h"

static int side_index(int role) { return role < CR_SIDE_FIRST || role >= CR_COUNT ? -1 : (role - CR_SIDE_FIRST) % CR_SIDE_COUNT; }
enum { SI_CLAVICLE = 0, SI_UPPER_ARM, SI_FOREARM, SI_HAND, SI_THUMB1, SI_PINKY3 = 18, SI_THIGH, SI_SHIN, SI_FOOT, SI_TOE, SI_TWIST };

// --- Handles -----------------------------------------------------------------------------------------------------------------

static const char* const HANDLE_NAME[PH_COUNT] = { N_("Quadril"),      N_("Peito"),        N_("Cabeça"),        N_("Mão esquerda"),
                                                   N_("Mão direita"),  N_("Pé esquerdo"),  N_("Pé direito"),    N_("Cotovelo esquerdo"),
                                                   N_("Cotovelo direito"), N_("Joelho esquerdo"), N_("Joelho direito") };
const char* posehandle_name(int h) { return h >= 0 && h < PH_COUNT ? HANDLE_NAME[h] : ""; }

int posehandle_role(const CharMap* m, int h) {
    static const int role[PH_COUNT] = { CR_HIPS,   CR_CHEST,     CR_HEAD,      CR_HAND_L, CR_HAND_R, CR_FOOT_L,
                                        CR_FOOT_R, CR_FOREARM_L, CR_FOREARM_R, CR_SHIN_L, CR_SHIN_R };
    if (h < 0 || h >= PH_COUNT) return CR_NONE;
    if (h == PH_CHEST) { // the highest bone of the spine the map has
        for (int r = CR_CHEST; r >= CR_SPINE1; r--)
            if (m->roles[r].bone[0]) return r;
        return CR_NONE;
    }
    return m->roles[role[h]].bone[0] ? role[h] : CR_NONE;
}

int posehandle_mirror(int h) {
    switch (h) {
    case PH_HAND_L: return PH_HAND_R;
    case PH_HAND_R: return PH_HAND_L;
    case PH_FOOT_L: return PH_FOOT_R;
    case PH_FOOT_R: return PH_FOOT_L;
    case PH_ELBOW_L: return PH_ELBOW_R;
    case PH_ELBOW_R: return PH_ELBOW_L;
    case PH_KNEE_L: return PH_KNEE_R;
    case PH_KNEE_R: return PH_KNEE_L;
    default: return h;
    }
}

bool posehandle_is_hint(int h) { return h >= PH_ELBOW_L && h <= PH_KNEE_R; }
bool posehandle_pins_rotation(int h) { return h == PH_HEAD || (h >= PH_HAND_L && h <= PH_FOOT_R); }

int posehandle_of_role(int role) {
    if (role == CR_HIPS) return PH_HIPS;
    if (role >= CR_SPINE1 && role <= CR_CHEST) return PH_CHEST;
    if (role == CR_NECK1 || role == CR_NECK2 || role == CR_HEAD) return PH_HEAD;
    int k = side_index(role), right = charrole_side(role) == 2;
    if (k < 0) return -1;
    if (k == SI_HAND || charrole_is_finger(role)) return PH_HAND_L + right;
    if (k == SI_FOREARM || k == SI_UPPER_ARM) return PH_ELBOW_L + right;
    if (k == SI_FOOT || k == SI_TOE) return PH_FOOT_L + right;
    if (k == SI_SHIN || k == SI_THIGH) return PH_KNEE_L + right;
    return -1;
}

// --- Snapshots ---------------------------------------------------------------------------------------------------------------

void posesnap_free(PoseSnap* s) {
    free(s->loc), free(s->quat), free(s->scale);
    memset(s, 0, sizeof *s);
}

bool posesnap_take(PoseSnap* s, const Armature* a) {
    posesnap_free(s);
    int n = a->bone_count;
    s->loc = malloc((size_t)(n ? n : 1) * sizeof *s->loc);
    s->quat = malloc((size_t)(n ? n : 1) * sizeof *s->quat);
    s->scale = malloc((size_t)(n ? n : 1) * sizeof *s->scale);
    if (!s->loc || !s->quat || !s->scale) {
        posesnap_free(s);
        return false;
    }
    s->count = n;
    for (int b = 0; b < n; b++) {
        s->loc[b] = a->bones[b].loc;
        memcpy(s->quat[b], a->bones[b].quat, sizeof s->quat[b]);
        s->scale[b] = a->bones[b].scale;
    }
    return true;
}

void posesnap_restore(const PoseSnap* s, Armature* a) {
    for (int b = 0; b < s->count && b < a->bone_count; b++) {
        a->bones[b].loc = s->loc[b];
        memcpy(a->bones[b].quat, s->quat[b], sizeof s->quat[b]);
        a->bones[b].scale = s->scale[b];
    }
}

int posesnap_changed(const PoseSnap* s, const Armature* a, int* out, bool* moved, int cap) {
    int n = 0;
    for (int b = 0; b < s->count && b < a->bone_count; b++) {
        const Bone* bn = &a->bones[b];
        bool loc = memcmp(&bn->loc, &s->loc[b], sizeof bn->loc) != 0;
        if (!loc && memcmp(bn->quat, s->quat[b], sizeof bn->quat) == 0 && memcmp(&bn->scale, &s->scale[b], sizeof bn->scale) == 0) continue;
        if (n < cap) {
            if (out) out[n] = b;
            if (moved) moved[n] = loc;
        }
        n++;
    }
    return n;
}

// --- The tool's state --------------------------------------------------------------------------------------------------------

// The largest turn of a joint between two solved trees of the same rig (radians).
static double ik_max_turn(const CharIk* x, const CharIk* y) {
    double worst = 0.0;
    for (int i = 0; i < x->n && i < y->n; i++) {
        const double* p = x->joints[i].rot;
        const double* q = y->joints[i].rot;
        double dt = fabs(p[0] * q[0] + p[1] * q[1] + p[2] * q[2] + p[3] * q[3]);
        double ang = 2.0 * acos(dt > 1.0 ? 1.0 : dt);
        if (ang > worst) worst = ang;
    }
    return worst;
}

void posedrag_init(PoseDrag* d) {
    memset(d, 0, sizeof *d);
    d->opt.feet_on_floor = true;
    d->opt.limits = true;
    d->opt.steady_torso = true;
    d->handle = -1;
}

void posedrag_free(PoseDrag* d) {
    posesnap_free(&d->start);
    d->dragging = false;
}

bool posedrag_handle_place(const Armature* a, const CharMap* m, int handle, vec3* pos, float rot[4]) {
    int role = posehandle_role(m, handle);
    int b = role != CR_NONE ? charmap_bone(a, m, role) : -1;
    if (b < 0) return false;
    if (pos) *pos = bone_pose_head(&a->bones[b]);
    if (rot) charpose_bone_rotation(&a->bones[b], false, rot);
    return true;
}

float posedrag_rest_floor(const Armature* a, const CharMap* m) {
    static const int roles[4] = { CR_FOOT_L, CR_FOOT_R, CR_TOE_L, CR_TOE_R };
    float z = 1e30f;
    for (int i = 0; i < 4; i++) {
        int b = charmap_bone(a, m, roles[i]);
        if (b < 0) continue;
        z = fminf(z, fminf(a->bones[b].head.z, a->bones[b].tail.z));
    }
    return z < 1e29f ? z : 0.0f;
}

// How high a role's joint is above the rest floor in the rest pose.
static float rest_height(const Armature* a, const CharMap* m, int role) {
    int b = charmap_bone(a, m, role);
    return b >= 0 ? a->bones[b].head.z - posedrag_rest_floor(a, m) : 0.0f;
}

float posedrag_ankle_height(const Armature* a, const CharMap* m, int side) { return rest_height(a, m, side ? CR_FOOT_R : CR_FOOT_L); }

// The height of the rig at rest: from its lowest to its highest mapped bone.
static float rest_size(const Armature* a, const CharMap* m) {
    float lo = 1e30f, hi = -1e30f;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        int b = charmap_bone(a, m, r);
        if (b < 0) continue;
        lo = fminf(lo, fminf(a->bones[b].head.z, a->bones[b].tail.z));
        hi = fmaxf(hi, fmaxf(a->bones[b].head.z, a->bones[b].tail.z));
    }
    return hi > lo ? hi - lo : 1.0f;
}

bool posedrag_foot_planted(const PoseDrag* d, const Armature* a, const CharMap* m, int side) {
    int b = charmap_bone(a, m, side ? CR_FOOT_R : CR_FOOT_L);
    if (b < 0) return false;
    return bone_pose_head(&a->bones[b]).z <= d->opt.floor_z + posedrag_ankle_height(a, m, side) + 0.02f * rest_size(a, m);
}

bool posedrag_set_pin(PoseDrag* d, const Armature* a, const CharMap* m, int handle, bool on) {
    if (handle < 0 || handle >= PH_COUNT) return false;
    if (!on) {
        d->pin[handle] = false;
        return true;
    }
    if (!posedrag_handle_place(a, m, handle, &d->pin_pos[handle], d->pin_rot[handle])) return false;
    d->pin[handle] = true;
    return true;
}

int posedrag_pin_feet(PoseDrag* d, const Armature* a, const CharMap* m) {
    return (int)posedrag_set_pin(d, a, m, PH_FOOT_L, true) + (int)posedrag_set_pin(d, a, m, PH_FOOT_R, true);
}

void posedrag_unpin_all(PoseDrag* d) { memset(d->pin, 0, sizeof d->pin); }

int posedrag_pin_count(const PoseDrag* d) {
    int n = 0;
    for (int h = 0; h < PH_COUNT; h++) n += d->pin[h];
    return n;
}

// --- The drag ----------------------------------------------------------------------------------------------------------------

bool posedrag_begin(PoseDrag* d, Armature* a, const CharMap* m, int handle, bool rotate) {
    if (d->dragging || handle < 0 || handle >= PH_COUNT || posehandle_role(m, handle) == CR_NONE) return false;
    if (!posesnap_take(&d->start, a)) return false;
    for (int h = 0; h < PH_COUNT; h++) d->start_has[h] = posedrag_handle_place(a, m, h, &d->start_pos[h], d->start_rot[h]);
    for (int s = 0; s < 2; s++) d->planted[s] = posedrag_foot_planted(d, a, m, s);
    d->dragging = true;
    d->has_last = false;
    d->handle = handle;
    d->rotate = rotate;
    memset(&d->result, 0, sizeof d->result);
    return true;
}

static void set_pos(FbikEffector* e, vec3 p) { e->pos[0] = p.x, e->pos[1] = p.y, e->pos[2] = p.z; }
static void set_rot(FbikEffector* e, const float q[4]) {
    for (int k = 0; k < 4; k++) e->rot[k] = q[k];
}

// The orientation the other side takes when this side turned from `from` to `to`: the turn mirrored in X on top of
// where the other side was (a turn mirrors as w x -y -z).
static void mirror_rotation(const float from[4], const float to[4], const float other_start[4], float out[4]) {
    float inv[4], delta[4], md[4];
    quat_conjugate(from, inv);
    quat_mul(to, inv, delta);
    md[0] = delta[0], md[1] = delta[1], md[2] = -delta[2], md[3] = -delta[3];
    quat_mul(md, other_start, out);
    quat_normalize(out);
}

bool posedrag_update(PoseDrag* d, Armature* a, const CharMap* m, vec3 target, const float rot[4]) {
    if (!d->dragging) return false;
    static CharIk ik;
    // every update starts from the pose the drag began with: the result depends on where the handle is, not on the
    // path the mouse took
    posesnap_restore(&d->start, a);
    if (d->hooks.evaluate) d->hooks.evaluate(d->hooks.user, a);
    else armature_update(a);
    unsigned flags = (d->opt.fingers ? CHARIK_FINGERS : 0) | (d->opt.limits ? 0 : CHARIK_NO_LIMITS);
    if (!charik_build(a, m, flags, &ik)) return false;
    if (d->hooks.tree) d->hooks.tree(d->hooks.user, a, m, &ik);
    d->joints = ik.n;
    FbikEffector e[FBIK_MAX_EFFECTORS];
    int ne = 0;
    int handle = d->handle, mh = d->opt.mirror ? posehandle_mirror(handle) : handle;
    if (mh != handle && (d->pin[mh] || !d->start_has[mh])) mh = handle; // a pinned handle does not follow the mirror
    float floor = d->opt.floor_z;
    bool taken[PH_COUNT] = { false }; // handles that already have an effector
    taken[handle] = taken[mh] = true;

    // the handle dragged (and its mirror)
    for (int k = 0; k < (mh != handle ? 2 : 1); k++) {
        int h = k ? mh : handle;
        int role = posehandle_role(m, h);
        if (!charik_effector(&ik, role, &e[ne])) continue;
        FbikEffector* ef = &e[ne++];
        vec3 t = k ? v3(-target.x, target.y, target.z) : target;
        float q[4];
        if (rot && k) mirror_rotation(d->start_rot[handle], rot, d->start_rot[h], q);
        else if (rot) memcpy(q, rot, sizeof q);
        bool foot = h == PH_FOOT_L || h == PH_FOOT_R;
        if (d->rotate) {
            ef->use_pos = true; // it turns where it is
            set_pos(ef, d->start_pos[h]);
            if (rot) {
                ef->use_rot = true;
                set_rot(ef, q);
            }
        } else {
            if (foot && d->opt.feet_on_floor) t.z = fmaxf(t.z, floor + posedrag_ankle_height(a, m, h == PH_FOOT_R));
            ef->use_pos = true;
            set_pos(ef, t);
            if (foot && ne < FBIK_MAX_EFFECTORS) { // a dragged foot keeps the orientation it had, as a light wish: lifted
                FbikEffector* er = &e[ne];       // high, the ankle runs out of range and the foot tilts (a full-weight
                *er = *ef;                       // orientation made the solver turn the whole pelvis to keep it flat)
                er->use_pos = false, er->use_rot = true, er->weight = 0.25;
                set_rot(er, d->start_rot[h]);
                ne++;
            }
        }
        // a hint: the end of its limb stays where it is while the elbow or the knee swings
        if (posehandle_is_hint(h)) {
            int end = h == PH_ELBOW_L ? PH_HAND_L : h == PH_ELBOW_R ? PH_HAND_R : h == PH_KNEE_L ? PH_FOOT_L : PH_FOOT_R;
            if (!taken[end] && !d->pin[end] && d->start_has[end] && charik_effector(&ik, posehandle_role(m, end), &e[ne])) {
                e[ne].use_pos = e[ne].use_rot = true, e[ne].pin = true;
                set_pos(&e[ne], d->start_pos[end]);
                set_rot(&e[ne], d->start_rot[end]);
                taken[end] = true;
                ne++;
            }
        }
    }
    // the pins
    for (int h = 0; h < PH_COUNT; h++) {
        if (!d->pin[h] || taken[h] || !charik_effector(&ik, posehandle_role(m, h), &e[ne])) continue;
        e[ne].use_pos = true, e[ne].pin = true;
        set_pos(&e[ne], d->pin_pos[h]);
        if (posehandle_pins_rotation(h)) {
            e[ne].use_rot = true;
            set_rot(&e[ne], d->pin_rot[h]);
        }
        taken[h] = true;
        ne++;
    }
    // the feet on the floor: a foot that stood on it stays planted; no foot (dragged or in the air) goes below it
    double support_min[2] = { 1e30, 1e30 }, support_max[2] = { -1e30, -1e30 };
    bool support = false;
    for (int s = 0; s < 2; s++) {
        int fh = PH_FOOT_L + s, foot_role = s ? CR_FOOT_R : CR_FOOT_L, toe_role = s ? CR_TOE_R : CR_TOE_L;
        bool dragged = fh == handle || fh == mh;
        if (d->opt.feet_on_floor && !taken[fh] && d->planted[s] && d->start_has[fh] && charik_effector(&ik, foot_role, &e[ne])) {
            // the planted foot's place is exact; its orientation a strong wish: when the ankle runs out of range (a deep
            // squat) the heel lifts instead of the legs twisting and splaying to keep the foot flat
            e[ne].use_pos = true, e[ne].use_rot = false, e[ne].pin = true;
            set_pos(&e[ne], d->start_pos[fh]);
            ne++;
            if (ne < FBIK_MAX_EFFECTORS && charik_effector(&ik, foot_role, &e[ne])) {
                e[ne].use_pos = false, e[ne].use_rot = true, e[ne].pin = false, e[ne].weight = 1.0;
                set_rot(&e[ne], d->start_rot[fh]);
                ne++;
            }
            taken[fh] = true;
        } else if (d->opt.feet_on_floor && (dragged || !taken[fh]) && ne + 2 <= FBIK_MAX_EFFECTORS) {
            if (!dragged && charik_effector(&ik, foot_role, &e[ne])) {
                e[ne].floor = true;
                e[ne].pos[2] = floor + posedrag_ankle_height(a, m, s);
                ne++;
            }
            if (charik_effector(&ik, toe_role, &e[ne])) {
                e[ne].floor = true;
                e[ne].pos[2] = floor + rest_height(a, m, toe_role);
                ne++;
            }
        }
        // a foot that is held (pinned or planted) is part of what the body stands on
        if (taken[fh] && !dragged) {
            static const int pts[2][2] = { { CR_FOOT_L, CR_TOE_L }, { CR_FOOT_R, CR_TOE_R } };
            for (int k = 0; k < 2; k++) {
                int j = ik.joint_of_role[pts[s][k]];
                if (j < 0) continue;
                for (int c = 0; c < 2; c++) {
                    if (ik.joints[j].pos[c] < support_min[c]) support_min[c] = ik.joints[j].pos[c];
                    if (ik.joints[j].pos[c] > support_max[c]) support_max[c] = ik.joints[j].pos[c];
                }
                support = true;
            }
        }
    }
    // the torso holds its posture softly: the hips (and a little the chest) keep their orientation with a small weight
    // when they are not dragged, pinned or planted, so a dragged foot or hand bends its own limb before the whole body
    // turns (the solver would rather turn the pelvis about the planted foot otherwise)
    int torso_goals = 0;
    static const int TORSO[2] = { PH_HIPS, PH_CHEST };
    static const double TORSO_W[2] = { 0.3, 0.1 };
    bool torso_dragged = handle == PH_HIPS || handle == PH_CHEST || handle == PH_HEAD; // the body itself moves
    for (int k = 0; d->opt.steady_torso && !torso_dragged && k < 2 && ne < FBIK_MAX_EFFECTORS; k++) {
        int h = TORSO[k];
        if (taken[h] || !d->start_has[h] || !charik_effector(&ik, posehandle_role(m, h), &e[ne])) continue;
        e[ne].use_pos = false, e[ne].use_rot = true, e[ne].pin = false;
        // dragging a foot, the hips hold as firmly as the foot is pulled: a leg moves under a still pelvis
        bool foot_handle = handle == PH_FOOT_L || handle == PH_FOOT_R || handle == PH_KNEE_L || handle == PH_KNEE_R;
        e[ne].weight = foot_handle && h == PH_HIPS ? 1.0 : TORSO_W[k];
        set_rot(&e[ne], d->start_rot[h]);
        ne++;
        torso_goals++;
    }
    int wish_from = ne; // the torso drag's wishes (its holds and knee pulls) are the entries from here on
    // the torso itself dragged (moved, not turned): the hips dragged keep their direction (with the dragged point's
    // weight) and the chest stays upright, so the knees bend under a pelvis that goes down instead of the body turning
    // over; the head or the chest dragged keep the hips' direction lightly, so the spine bends above them
    if (d->opt.steady_torso && torso_dragged && !d->rotate) {
        static const struct { int dragged, held; double w; } HOLD[] = {
            { PH_HIPS, PH_HIPS, 1.0 }, { PH_HIPS, PH_CHEST, 0.3 }, { PH_HEAD, PH_HIPS, 0.3 }, { PH_CHEST, PH_HIPS, 0.3 },
        };
        for (size_t k = 0; k < sizeof HOLD / sizeof HOLD[0] && ne < FBIK_MAX_EFFECTORS; k++) {
            if (HOLD[k].dragged != handle) continue;
            int h = HOLD[k].held;
            if ((h != handle && taken[h]) || !d->start_has[h] || !charik_effector(&ik, posehandle_role(m, h), &e[ne])) continue;
            e[ne].use_pos = false, e[ne].use_rot = true, e[ne].pin = false;
            e[ne].weight = HOLD[k].w;
            set_rot(&e[ne], d->start_rot[h]);
            ne++;
        }
    }
    // a straight leg gives the solver no direction to bend in (the singular straight knee): with the torso dragged, a knee
    // that is almost straight gets a light pull forward (the character looks along -Y; a knee bends to the front), so
    // the knees fold under a pelvis that goes down instead of bending backward and flipping over
    if (torso_dragged && !d->rotate) {
        for (int s = 0; s < 2 && ne < FBIK_MAX_EFFECTORS; s++) {
            int th = ik.joint_of_role[s ? CR_THIGH_R : CR_THIGH_L], sh = ik.joint_of_role[s ? CR_SHIN_R : CR_SHIN_L];
            int ft = ik.joint_of_role[s ? CR_FOOT_R : CR_FOOT_L];
            if (th < 0 || sh < 0 || ft < 0 || taken[s ? PH_KNEE_R : PH_KNEE_L]) continue;
            double u[3], v[3], lu = 0.0, lv = 0.0, dt = 0.0;
            for (int k = 0; k < 3; k++) {
                u[k] = ik.joints[sh].pos[k] - ik.joints[th].pos[k];
                v[k] = ik.joints[ft].pos[k] - ik.joints[sh].pos[k];
                lu += u[k] * u[k], lv += v[k] * v[k], dt += u[k] * v[k];
            }
            lu = sqrt(lu), lv = sqrt(lv);
            if (lu < 1e-6 || lv < 1e-6 || dt / (lu * lv) < cos(25.0 * 3.14159265358979 / 180.0)) continue; // already bent
            if (!charik_effector(&ik, s ? CR_SHIN_R : CR_SHIN_L, &e[ne])) continue;
            e[ne].use_pos = true, e[ne].use_rot = false, e[ne].pin = false;
            e[ne].weight = 0.15;
            double knee[3] = { ik.joints[sh].pos[0], ik.joints[sh].pos[1] - 0.25 * (lu + lv), ik.joints[sh].pos[2] - 0.1 * (lu + lv) };
            memcpy(e[ne].pos, knee, sizeof knee);
            ne++;
        }
    }
    if (!ne) return false;
    FbikParams p;
    charik_params(&ik, &p);
    p.use_limits = d->opt.limits;
    if (d->opt.balance && support) {
        double margin = 0.03 * (double)ik.height;
        p.balance = true;
        p.balance_weight = 2.0;
        for (int c = 0; c < 2; c++) p.support_min[c] = support_min[c] - margin, p.support_max[c] = support_max[c] + margin;
    }
    static CharIk ik0; // the tree as the drag began: the fallback below starts again from it
    if (torso_goals) ik0 = ik;
    if (!charik_solve(&ik, e, ne, &p, &d->result)) return false;
    // what the handle still misses with the torso held is reached by everything, from the pose found: the torso turns
    // only as much as the handle needs (and smoothly: nothing when the limb alone reaches)
    if (torso_goals) {
        bool foot_drag = handle == PH_FOOT_L || handle == PH_FOOT_R || handle == PH_KNEE_L || handle == PH_KNEE_R;
        // a hand may still turn the chest a little to arrive; a foot out of reach stops at the leg's range instead of
        // spinning the pelvis after it
        if (!foot_drag && d->result.goal_error > 1e-4) { // the torso goals ten times lighter: the handle gets closer, the body still
            for (int k = ne - torso_goals; k < ne; k++) e[k].weight *= 0.1; // does not spin after a target out of reach
            FbikResult again;
            if (charik_solve(&ik, e, ne, &p, &again)) d->result = again;
            if (d->result.goal_error > 1e-3) { // still short (a hand down to the shin): solved again from the start without
                ne -= torso_goals;              // them, the torso bending as it must (from the pose found above the solver
                torso_goals = 0;                // stayed stuck short of the target)
                ik = ik0;
                if (charik_solve(&ik, e, ne, &p, &again)) d->result = again;
            }
        }
        // the refinement below keeps them (at the weight they ended with): without them it turned the body again
    } else if (torso_dragged && ne > wish_from && d->result.goal_error > 1e-4) {
        // the torso dragged and short of its target: its holds and knee pulls ten times lighter, from the pose found
        int hips_joint = ik.joint_of_role[CR_HIPS];
        for (int k = wish_from; k < ne; k++)
            if (!(e[k].use_rot && e[k].joint == hips_joint)) e[k].weight *= 0.1; // the hips keep their direction (no spin)
        FbikResult again;
        if (charik_solve(&ik, e, ne, &p, &again)) d->result = again;
        if (d->result.goal_error > 5e-3) { // still 5 mm short (down and back with the feet held): the pelvis may tilt
            for (int k = wish_from; k < ne; k++)
                if (e[k].use_rot && e[k].joint == hips_joint) e[k].weight *= 0.25;
            if (charik_solve(&ik, e, ne, &p, &again)) d->result = again;
            if (d->result.goal_error > 5e-3) { // and still: the pelvis turns as the target needs
                for (int k = wish_from; k < ne; k++)
                    if (e[k].use_rot && e[k].joint == hips_joint) e[k].weight *= 0.01;
                if (charik_solve(&ik, e, ne, &p, &again)) d->result = again;
            }
        }
    }
    // a solve that did not settle (it ran out of iterations against the limits) jumps to a strange pose for one update:
    // the same goals solved from the last good update's pose, and the better of the two kept
    static CharIk last, alt;
    // a solve that did not settle, or that jumped (some joint turned more than 45 degrees since the last update: a
    // wild solution for one update, the "model breaks" of the reports), is solved again from the last good update's
    // pose; the one nearer to that pose wins unless it misses by 5 mm more
    double jump = d->has_last && last.n == ik.n ? ik_max_turn(&ik, &last) : 0.0;
    bool unsettled = d->result.iterations >= p.max_iterations || d->result.goal_error > 2e-3 * (double)ik.height || jump > 0.785;
    if (unsettled && d->has_last && last.n == ik.n) {
        alt = ik;
        for (int i = 0; i < alt.n; i++) {
            memcpy(alt.joints[i].pos, last.joints[i].pos, sizeof alt.joints[i].pos);
            memcpy(alt.joints[i].rot, last.joints[i].rot, sizeof alt.joints[i].rot);
        }
        FbikResult r2;
        if (charik_solve(&alt, e, ne, &p, &r2)) {
            double e1 = d->result.goal_error + d->result.pin_error, e2 = r2.goal_error + r2.pin_error;
            double j2 = ik_max_turn(&alt, &last);
            if (e2 < e1 || (j2 < jump && e2 < e1 + 0.005)) {
                ik = alt;
                d->result = r2;
                jump = j2;
            }
        }
    }
    if (d->result.iterations < p.max_iterations && jump <= 0.785) {
        last = ik;
        d->has_last = true;
    }
    if (!d->hooks.write) {
        charik_write_pose(a, m, &ik);
        return true;
    }
    d->hooks.write(d->hooks.user, a, m, &ik);
    // A control rig may not take the pose exactly (bones that stretch between controls, twist spread over segments):
    // the same goals are solved again from the pose the rig shows and the difference goes to the controls.
    static CharIk shown;
    double prev_worst = 1e30;
    for (int pass = 0; d->hooks.refine && pass < 3; pass++) {
        if (!charik_build(a, m, flags, &shown)) break;
        if (d->hooks.tree) d->hooks.tree(d->hooks.user, a, m, &shown);
        double worst = 0.0;
        for (int i = 0; i < shown.n && i < ik.n; i++) {
            if (ik.joints[i].locked) continue;
            double dx = shown.joints[i].pos[0] - ik.joints[i].pos[0], dy = shown.joints[i].pos[1] - ik.joints[i].pos[1], dz = shown.joints[i].pos[2] - ik.joints[i].pos[2];
            double dist = sqrt(dx * dx + dy * dy + dz * dz);
            if (dist > worst) worst = dist;
        }
        // close enough, or a rig that does not get closer (a pass costs a whole write): what it shows stays
        if (worst < 2e-4 || worst > 0.9 * prev_worst) break;
        prev_worst = worst;
        ik = shown;
        FbikResult again;
        if (!charik_solve(&ik, e, ne, &p, &again)) break;
        d->result = again;
        d->hooks.refine(d->hooks.user, a, m, &ik);
    }
    return true;
}

void posedrag_end(PoseDrag* d, Armature* a, const CharMap* m, bool keep) {
    if (!d->dragging) return;
    d->dragging = false;
    if (!keep) {
        posesnap_restore(&d->start, a);
        if (d->hooks.evaluate) d->hooks.evaluate(d->hooks.user, a);
        else armature_update(a);
        return;
    }
    // a pinned handle that was dragged stays pinned where it was left
    if (d->pin[d->handle]) posedrag_set_pin(d, a, m, d->handle, true);
}

// --- Mirror the pose ---------------------------------------------------------------------------------------------------------

static bool role_in_pose_tools(int role) {
    return role != CR_ROOT && role != CR_JAW && role != CR_EYE_L && role != CR_EYE_R; // the face stays out
}

// The roles in the order their posed bones sit in the armature (the bones above first); returns how many.
static int roles_by_depth(const Armature* a, const CharMap* m, int* out) { return charpose_roles_by_depth(a, m, out); }

int posedrag_mirror_pose(Armature* a, const CharMap* m, int mode) {
    static float want[CR_COUNT][4];
    bool has[CR_COUNT] = { false };
    armature_update(a);
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        if (!role_in_pose_tools(r) || charmap_bone(a, m, r) < 0) continue;
        int side = charrole_side(r), src = r;
        if (mode == PMIR_FLIP) src = charrole_mirror(r);
        else if (side == 0) continue; // a copy leaves the middle alone
        else if ((mode == PMIR_LEFT_TO_RIGHT) == (side == 1)) continue; // the side copied from stays
        else src = charrole_mirror(r);
        int sb = charmap_bone(a, m, src);
        float sref[4], dref[4], cur[4], inv[4], delta[4], md[4];
        if (sb < 0 || !charpose_role_target(a, m, src, 0.0f, sref) || !charpose_role_target(a, m, r, 0.0f, dref)) continue;
        // what the source turned since the reference pose, mirrored in X, on top of this role's reference
        charpose_bone_rotation(&a->bones[sb], false, cur);
        quat_conjugate(sref, inv);
        quat_mul(cur, inv, delta);
        md[0] = delta[0], md[1] = delta[1], md[2] = -delta[2], md[3] = -delta[3];
        quat_mul(md, dref, want[r]);
        quat_normalize(want[r]);
        has[r] = true;
    }
    // a flip also takes the hips to the other side of the middle
    int hips = charmap_bone(a, m, CR_HIPS);
    vec3 hips_want = v3(0, 0, 0);
    bool move_hips = mode == PMIR_FLIP && hips >= 0;
    if (move_hips) {
        vec3 h = bone_pose_head(&a->bones[hips]);
        hips_want = v3(2.0f * a->bones[hips].head.x - h.x, h.y, h.z);
    }
    int order[CR_COUNT], n = roles_by_depth(a, m, order), posed = 0;
    for (int i = 0; i < n; i++) {
        int r = order[i];
        if (!has[r]) continue;
        armature_update(a);
        charik_set_role_rotation(a, m, r, want[r]);
        if (r == CR_HIPS && move_hips) {
            armature_update(a);
            int pb = charmap_control(a, m, CR_HIPS);
            vec3 delta = v3_sub(hips_want, bone_pose_head(&a->bones[hips]));
            vec3 scale = a->bones[pb].scale;
            float quat[4];
            memcpy(quat, a->bones[pb].quat, sizeof quat);
            armature_set_pose_matrix(a, pb, mat4_mul(mat4_translate(delta), a->bones[pb].pose)); // only its place changes
            a->bones[pb].scale = scale;
            memcpy(a->bones[pb].quat, quat, sizeof quat);
        }
        posed++;
    }
    armature_update(a);
    return posed;
}

// --- Reset a region ----------------------------------------------------------------------------------------------------------

static const char* const REGION_NAME[PRG_COUNT] = { N_("Corpo todo"),     N_("Braço esquerdo"), N_("Braço direito"),
                                                    N_("Perna esquerda"), N_("Perna direita"),  N_("Coluna"),
                                                    N_("Pescoço e cabeça"), N_("Dedos da mão esquerda"), N_("Dedos da mão direita") };
const char* poseregion_name(int region) { return region >= 0 && region < PRG_COUNT ? REGION_NAME[region] : ""; }

int poseregion_of_role(int role) {
    if (role >= CR_SPINE1 && role <= CR_CHEST) return PRG_SPINE;
    if (role == CR_NECK1 || role == CR_NECK2 || role == CR_HEAD) return PRG_HEAD;
    int k = side_index(role), right = charrole_side(role) == 2;
    if (k < 0) return PRG_ALL;
    if (charrole_is_finger(role)) return PRG_FINGERS_L + right;
    if (k <= SI_HAND || k == SI_TWIST || k == SI_TWIST + 1) return PRG_ARM_L + right;
    return PRG_LEG_L + right;
}

bool poseregion_has_role(int region, int role) {
    if (role <= CR_NONE || role >= CR_COUNT || !role_in_pose_tools(role)) return false;
    if (region == PRG_ALL) return true;
    return role != CR_HIPS && poseregion_of_role(role) == region;
}

int posedrag_reset(Armature* a, const CharMap* m, int region, int kind) {
    int posed = 0;
    if (kind == PRS_REST) {
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
            int b = poseregion_has_role(region, r) ? charmap_control(a, m, r) : -1;
            if (b < 0) continue;
            a->bones[b].loc = v3(0, 0, 0);
            quat_identity(a->bones[b].quat);
            posed++;
        }
        armature_update(a);
        return posed;
    }
    int order[CR_COUNT], n = roles_by_depth(a, m, order);
    for (int i = 0; i < n; i++) {
        float q[4];
        if (!poseregion_has_role(region, order[i]) || !charpose_role_target(a, m, order[i], 0.0f, q)) continue;
        armature_update(a); // the bones above are in place before this one is set
        charik_set_role_rotation(a, m, order[i], q);
        posed++;
    }
    armature_update(a);
    return posed;
}

// --- Finger presets ----------------------------------------------------------------------------------------------------------

static const char* const FINGER_NAME[FGP_COUNT] = { N_("Mão aberta"), N_("Relaxada"), N_("Punho"), N_("Apontar"), N_("Pinça"), N_("Agarrar") };
const char* fingerpreset_name(int p) { return p >= 0 && p < FGP_COUNT ? FINGER_NAME[p] : ""; }

// The flexion of each joint (1 the knuckle .. 3 the tip) of each finger (thumb, index, middle, ring, pinky), degrees
// from the open hand. Round numbers of a hand's range of motion, chosen here.
static const float FINGER_FLEX[FGP_COUNT][5][3] = {
    { { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 } },                           // open
    { { 10, 10, 10 }, { 14, 22, 14 }, { 17, 25, 16 }, { 20, 28, 18 }, { 23, 31, 20 } },            // relaxed
    { { 25, 35, 45 }, { 80, 95, 70 }, { 82, 95, 72 }, { 84, 95, 74 }, { 86, 95, 76 } },            // fist
    { { 30, 40, 45 }, { 0, 5, 0 }, { 82, 95, 72 }, { 84, 95, 74 }, { 86, 95, 76 } },               // point: the index straight
    { { 30, 25, 25 }, { 45, 50, 30 }, { 17, 25, 16 }, { 20, 28, 18 }, { 23, 31, 20 } },            // pinch: thumb and index meet
    { { 20, 20, 25 }, { 45, 55, 35 }, { 47, 55, 36 }, { 49, 55, 37 }, { 51, 55, 38 } },            // grip
};

int posedrag_fingers(Armature* a, const CharMap* m, int side, int preset, float weight) {
    if (preset < 0 || preset >= FGP_COUNT) return 0;
    weight = clampf(weight, 0.0f, 1.0f);
    int posed = 0;
    for (int joint = 0; joint < 3; joint++) { // knuckles first: each joint is set on top of the one above it
        armature_update(a);
        for (int s = 1; s <= 2; s++) {
            if (side && side != s) continue;
            int base = s == 1 ? CR_SIDE_FIRST : CR_SIDE_FIRST + CR_SIDE_COUNT;
            for (int f = 0; f < 5; f++) {
                int role = base + SI_THUMB1 + f * 3 + joint;
                float ang[3] = { FINGER_FLEX[preset][f][joint] * weight * TL_PI / 180.0f, 0.0f, 0.0f };
                int pb = charmap_control(a, m, role);
                if (pb < 0 || charmap_bone(a, m, role) < 0) continue;
                vec3 loc = a->bones[pb].loc, scale = a->bones[pb].scale;
                if (charlimit_set_angles(a, m, role, ang)) posed++;
                a->bones[pb].loc = loc; // only the rotation changes
                a->bones[pb].scale = scale;
            }
        }
    }
    armature_update(a);
    return posed;
}

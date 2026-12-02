// Editing a character definition by hand (plan item AM7, charmap.h): what the correspondence screen does to a map
// (give a bone to a role, mirror a side), where each role sits on the screen's silhouettes, and the maps remembered
// for rigs with the same bone names. Pure (no ImGui, no Scene); ui_charmap_screen.c is the screen.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "charmap.h"
#include "joint_limits.h"
#include "platform.h"
#include "platform_files.h"

#define CM_PATH 1100
#include "pose_ref.h"

// A role that just got its bone keeps the limits and the mass it had; one that had none (it had lost its bone) gets
// them the way the rest of the map has them: the human preset when the map has limits, the preset masses again when
// the map's masses are the preset's.
static void role_carry(CharMap* m, int role, const CharRoleMap* old) {
    CharRoleMap* rm = &m->roles[role];
    rm->has_limit = old->has_limit;
    memcpy(rm->lim_min, old->lim_min, sizeof rm->lim_min);
    memcpy(rm->lim_max, old->lim_max, sizeof rm->lim_max);
    rm->mass = old->mass, rm->mass_center = old->mass_center;
    bool map_limits = false;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) map_limits = map_limits || (r != role && m->roles[r].has_limit);
    if (!rm->has_limit && map_limits) rm->has_limit = charlimit_preset(role, rm->lim_min, rm->lim_max);
    if (m->mass_source == CMS_PRESET) charmass_preset_human(m);
}

bool charmap_assign(CharMap* m, const Armature* a, int role, int bone) {
    if (!m || !a || role <= CR_NONE || role >= CR_COUNT) return false;
    if (bone < 0 || bone >= a->bone_count) {
        if (!m->roles[role].bone[0]) return false;
        charmap_set_role(m, role, "", "", 0.0f, CSRC_NONE);
    } else {
        char control[TL_BONE_NAME_LEN];
        charmap_find_control(a, bone, control, sizeof control);
        // the limits and the mass belong to the role, not to the bone it had
        CharRoleMap old = m->roles[role];
        charmap_set_role(m, role, a->bones[bone].name, control, 1.0f, CSRC_MANUAL);
        role_carry(m, role, &old);
    }
    charpose_update(a, m);
    charmap_classify(a, m, NULL);
    return true;
}

int charmap_mirror_bone(const Armature* a, int bone) {
    if (!a || bone < 0 || bone >= a->bone_count) return -1;
    int by_name = armature_mirror_bone(a, bone);
    if (by_name >= 0 && by_name != bone) return by_name;
    // by place: the bone whose head and tail are this one's mirrored in X
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    for (int b = 0; b < a->bone_count; b++) lo = v3_min(lo, a->bones[b].head), hi = v3_max(hi, a->bones[b].head);
    vec3 ext = v3_sub(hi, lo);
    float tol = 0.02f * tl_maxf(ext.z, tl_maxf(ext.x, ext.y));
    vec3 h = a->bones[bone].head, t = a->bones[bone].tail;
    if (fabsf(h.x) < tol * 0.5f && fabsf(t.x) < tol * 0.5f) return -1; // a bone of the middle
    int best = -1;
    float best_d = tol;
    for (int b = 0; b < a->bone_count; b++) {
        if (b == bone) continue;
        vec3 bh = a->bones[b].head, bt = a->bones[b].tail;
        float d = tl_maxf(v3_len(v3_sub(bh, v3(-h.x, h.y, h.z))), v3_len(v3_sub(bt, v3(-t.x, t.y, t.z))));
        if (d < best_d) best_d = d, best = b;
    }
    return best;
}

int charmap_mirror_side(CharMap* m, const Armature* a, int from_side) {
    if (!m || !a || (from_side != 1 && from_side != 2)) return 0;
    int n = 0;
    for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
        if (charrole_side(r) != from_side) continue;
        int b = charmap_bone(a, m, r), mr = charrole_mirror(r);
        if (b < 0) continue;
        int mb = charmap_mirror_bone(a, b);
        if (mb < 0 || charmap_bone(a, m, mr) == mb) continue;
        char control[TL_BONE_NAME_LEN];
        charmap_find_control(a, mb, control, sizeof control);
        CharRoleMap old = m->roles[mr];
        charmap_set_role(m, mr, a->bones[mb].name, control, m->roles[r].confidence, CSRC_MANUAL);
        role_carry(m, mr, &old);
        n++;
    }
    if (n) {
        charpose_update(a, m);
        charmap_classify(a, m, NULL);
    }
    return n;
}

// --- Defining a character from a few picks (the guide of the correspondence screen) --------------------------------------------

const int CHARMAP_GUIDE_ROLES[CHARMAP_GUIDE_COUNT] = { CR_HIPS, CR_CHEST, CR_HEAD, CR_UPPER_ARM_L, CR_HAND_L, CR_THIGH_L, CR_FOOT_L };

// The bones from low's parent up to high (both left out), the nearest to low first; -1 when high is not above low.
// When some of them deform, only those count (a control rig keeps helpers between its deforming bones).
static int bones_between(const Armature* a, int high, int low, int* out, int cap) {
    int all[64], n = 0;
    bool found = false;
    for (int b = a->bones[low].parent, guard = 0; b >= 0 && guard < a->bone_count; b = a->bones[b].parent, guard++) {
        if (b == high) {
            found = true;
            break;
        }
        if (n < 64) all[n++] = b;
    }
    if (!found) return -1;
    int deform = 0;
    for (int i = 0; i < n; i++) deform += a->bones[all[i]].deform;
    int k = 0;
    for (int i = 0; i < n && k < cap; i++)
        if (!deform || a->bones[all[i]].deform) out[k++] = all[i];
    return k;
}

static float bone_len(const Armature* a, int b) { return v3_len(v3_sub(a->bones[b].tail, a->bones[b].head)); }

static int fill_role(CharMap* m, const Armature* a, int role, int bone) {
    if (role <= CR_NONE || bone < 0 || m->roles[role].bone[0] || charmap_role_of_bone(m, a->bones[bone].name) != CR_NONE) return 0;
    char control[TL_BONE_NAME_LEN];
    charmap_find_control(a, bone, control, sizeof control);
    CharRoleMap old = m->roles[role];
    charmap_set_role(m, role, a->bones[bone].name, control, 0.9f, CSRC_MANUAL);
    role_carry(m, role, &old);
    return 1;
}

// A limb segment between two picked bones (upper arm and hand, thigh and foot): the longest bone between them is the
// middle joint (forearm, shin), the others its twist bones. Without a hierarchy between them (the deforming bones of
// some control rigs hang from other places), the bone whose head is nearest to the end of the top one.
static int fill_limb(CharMap* m, const Armature* a, int top, int end, int mid_role, int top_twist, int mid_twist) {
    int list[16], n = bones_between(a, top, end, list, 16), filled = 0;
    if (n > 0) {
        int mid = 0;
        for (int i = 1; i < n; i++)
            if (bone_len(a, list[i]) > bone_len(a, list[mid])) mid = i;
        filled += fill_role(m, a, mid_role, list[mid]);
        for (int i = 0; i < n; i++) {
            if (i == mid) continue;
            filled += fill_role(m, a, i > mid ? top_twist : mid_twist, list[i]); // list[0] is the nearest to the end
        }
        return filled;
    }
    vec3 elbow = a->bones[top].tail;
    int best = -1;
    float best_d = 0.25f * v3_len(v3_sub(a->bones[end].head, a->bones[top].head));
    for (int b = 0; b < a->bone_count; b++) {
        if (b == top || b == end || charmap_role_of_bone(m, a->bones[b].name) != CR_NONE) continue;
        if (!a->bones[b].deform && a->bones[top].deform) continue;
        float d = v3_len(v3_sub(a->bones[b].head, elbow));
        if (d < best_d) best_d = d, best = b;
    }
    return fill_role(m, a, mid_role, best);
}

int charmap_fill_from_picks(CharMap* m, const Armature* a) {
    if (!m || !a) return 0;
    int filled = 0, list[16], n;
    int hips = charmap_bone(a, m, CR_HIPS), chest = charmap_bone(a, m, CR_CHEST), head = charmap_bone(a, m, CR_HEAD);
    if (hips >= 0 && chest >= 0 && (n = bones_between(a, hips, chest, list, 16)) > 0) {
        // bottom to top: spine 1 to 4 (the last ones when there are more)
        int from = n > 4 ? n - 4 : 0;
        for (int i = n - 1, k = 0; i >= from && k < 4; i--, k++) filled += fill_role(m, a, CR_SPINE1 + k, list[i]);
    }
    if (chest >= 0 && head >= 0 && (n = bones_between(a, chest, head, list, 16)) > 0) {
        filled += fill_role(m, a, CR_NECK1, list[n - 1]);
        if (n > 1) filled += fill_role(m, a, CR_NECK2, list[n - 2]);
    }
    for (int side = 0; side < 2; side++) {
        int up = charmap_bone(a, m, side ? CR_UPPER_ARM_R : CR_UPPER_ARM_L), hand = charmap_bone(a, m, side ? CR_HAND_R : CR_HAND_L);
        int th = charmap_bone(a, m, side ? CR_THIGH_R : CR_THIGH_L), foot = charmap_bone(a, m, side ? CR_FOOT_R : CR_FOOT_L);
        int r = side ? CR_UPPER_ARM_R - CR_UPPER_ARM_L : 0;
        if (up >= 0 && chest >= 0 && (n = bones_between(a, chest, up, list, 16)) > 0) filled += fill_role(m, a, CR_CLAVICLE_L + r, list[0]);
        if (up >= 0 && hand >= 0) filled += fill_limb(m, a, up, hand, CR_FOREARM_L + r, CR_UPPER_ARM_TWIST_L + r, CR_FOREARM_TWIST_L + r);
        if (th >= 0 && foot >= 0) filled += fill_limb(m, a, th, foot, CR_SHIN_L + r, CR_THIGH_TWIST_L + r, CR_SHIN_TWIST_L + r);
        if (foot >= 0) { // the toe: the foot's child with the longest way down
            int toe = -1;
            for (int b = 0; b < a->bone_count; b++)
                if (a->bones[b].parent == foot && (toe < 0 || bone_len(a, b) > bone_len(a, toe))) toe = b;
            filled += fill_role(m, a, CR_TOE_L + r, toe);
        }
    }
    // the other side by the mirror of the first one, when it was not picked
    if (charmap_bone(a, m, CR_HAND_L) >= 0 && charmap_bone(a, m, CR_HAND_R) < 0) filled += charmap_mirror_side(m, a, 1);
    if (filled) {
        charpose_update(a, m);
        charmap_classify(a, m, NULL);
    }
    return filled;
}

int charmap_confidence_level(const CharMap* m, int role) {
    if (!m || role <= CR_NONE || role >= CR_COUNT || !m->roles[role].bone[0]) return 0;
    return m->roles[role].confidence >= 0.8f ? 2 : 1;
}

// --- The silhouettes -------------------------------------------------------------------------------------------------------

typedef struct SilPoint {
    float x, y;
} SilPoint;

// The person, seen from the front (its left on the right of the screen), arms halfway down. Center roles by index;
// the side roles are the LEFT ones in the order of TL_CHAR_SIDE_ROLES, the right side mirrored about x = 0.5.
static const SilPoint HUMAN_CENTER[CR_SIDE_FIRST] = {
    { 0, 0 },          { 0.5f, 0.965f },  { 0.5f, 0.45f },   { 0.5f, 0.395f }, { 0.5f, 0.355f }, { 0.5f, 0.315f }, { 0.5f, 0.275f },
    { 0.5f, 0.225f },  { 0.5f, 0.155f },  { 0.5f, 0.125f },  { 0.5f, 0.07f },  { 0.5f, 0.1f },   { 0.52f, 0.055f }, { 0.48f, 0.055f },
};
static const SilPoint QUAD_CENTER[CR_SIDE_FIRST] = {
    { 0, 0 },          { 0.5f, 0.965f },  { 0.72f, 0.35f },  { 0.65f, 0.34f }, { 0.58f, 0.335f }, { 0.5f, 0.335f }, { 0.43f, 0.34f },
    { 0.35f, 0.35f },  { 0.28f, 0.27f },  { 0.235f, 0.2f },  { 0.17f, 0.14f }, { 0.13f, 0.18f },  { 0.16f, 0.11f }, { 0.18f, 0.11f },
};

static SilPoint human_side(int k) {
    static const SilPoint limb[4] = { { 0.565f, 0.185f }, { 0.655f, 0.2f }, { 0.735f, 0.31f }, { 0.805f, 0.42f } };
    static const SilPoint leg[4] = { { 0.56f, 0.5f }, { 0.565f, 0.68f }, { 0.57f, 0.88f }, { 0.6f, 0.94f } };
    static const SilPoint twist[4] = { { 0.695f, 0.255f }, { 0.77f, 0.365f }, { 0.5625f, 0.59f }, { 0.5675f, 0.78f } };
    if (k < 4) return limb[k];
    if (k < 19) { // fingers: an open hand drawn beside the body, thumb nearest it
        int f = (k - 4) / 3, j = (k - 4) % 3;
        SilPoint p = { 0.835f + 0.035f * (float)f, (f == 0 ? 0.76f : 0.72f) - 0.055f * (float)j };
        return p;
    }
    if (k < 23) return leg[k - 19];
    return twist[k - 23];
}

static SilPoint quad_side(int k, bool right) {
    // seen from the side, facing the left of the screen; the far (right) side a little behind
    static const SilPoint arm[4] = { { 0.345f, 0.4f }, { 0.335f, 0.5f }, { 0.325f, 0.66f }, { 0.325f, 0.84f } };
    static const SilPoint leg[4] = { { 0.74f, 0.45f }, { 0.765f, 0.62f }, { 0.75f, 0.8f }, { 0.73f, 0.92f } };
    static const SilPoint twist[4] = { { 0.33f, 0.58f }, { 0.325f, 0.75f }, { 0.7525f, 0.535f }, { 0.7575f, 0.71f } };
    SilPoint p;
    if (k < 4) p = arm[k];
    else if (k < 19) {
        int f = (k - 4) / 3, j = (k - 4) % 3;
        p.x = 0.3f - 0.02f * (float)f, p.y = 0.9f + 0.02f * (float)j;
    } else if (k < 23) p = leg[k - 19];
    else p = twist[k - 23];
    if (right && k >= 4 && k < 19) p.x += 0.11f; // the far hand beside the near one
    else if (right) p.x += 0.055f, p.y -= 0.012f;
    return p;
}

bool charmap_silhouette_place(int silhouette, int role, float* x, float* y) {
    if (role <= CR_NONE || role >= CR_COUNT) return false;
    SilPoint p;
    if (role < CR_SIDE_FIRST) p = silhouette == CSIL_QUADRUPED ? QUAD_CENTER[role] : HUMAN_CENTER[role];
    else {
        int k = (role - CR_SIDE_FIRST) % CR_SIDE_COUNT;
        bool right = charrole_side(role) == 2;
        if (silhouette == CSIL_QUADRUPED) p = quad_side(k, right);
        else {
            p = human_side(k);
            if (right) p.x = 1.0f - p.x;
        }
    }
    if (x) *x = p.x;
    if (y) *y = p.y;
    return true;
}

int charmap_silhouette_for(const CharMap* m) { return m && m->rig_class == CRC_QUADRUPED ? CSIL_QUADRUPED : CSIL_HUMAN; }

// --- Maps remembered by the bones' names --------------------------------------------------------------------------------------

uint64_t charmap_names_signature(const Armature* a) {
    // the same set of names gives the same number whatever the order of the bones
    uint64_t sum = 0, x = 0;
    for (int b = 0; a && b < a->bone_count; b++) {
        uint64_t h = 1469598103934665603ull;
        for (const unsigned char* p = (const unsigned char*)a->bones[b].name; *p; p++) h = (h ^ *p) * 1099511628211ull;
        sum += h;
        x ^= h * 0x9E3779B97F4A7C15ull;
    }
    return sum ^ (x << 1) ^ (uint64_t)(a ? a->bone_count : 0);
}

static void remember_path(const char* dir, const Armature* a, char* out, size_t cap) {
    snprintf(out, cap, "%s/%016llx.tlmap", dir, (unsigned long long)charmap_names_signature(a));
}

bool charmap_remember_save(const char* dir, const Armature* a, const CharMap* m, char* err, size_t err_cap) {
    if (!dir || !dir[0] || !a || !m || a->bone_count <= 0) return false;
    tl_make_dirs(dir);
    char path[CM_PATH];
    remember_path(dir, a, path, sizeof path);
    return charmap_save_file(m, path, err, err_cap);
}

bool charmap_remember_load(const char* dir, const Armature* a, CharMap* m) {
    if (!dir || !dir[0] || !a || !m || a->bone_count <= 0) return false;
    char path[CM_PATH], err[128];
    remember_path(dir, a, path, sizeof path);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    static CharMap loaded;
    if (!charmap_load_file(&loaded, path, err, sizeof err)) return false;
    // a map of other bones (two rigs with the same signature are not expected, but a file can be edited by hand)
    if (charmap_validate(&loaded, a) > 0) return false;
    *m = loaded;
    charpose_update(a, m);
    charmap_classify(a, m, NULL);
    return true;
}

bool charmap_remember_forget(const char* dir, const Armature* a) {
    if (!dir || !dir[0] || !a) return false;
    char path[CM_PATH];
    remember_path(dir, a, path, sizeof path);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    tl_remove_file(path);
    return true;
}

// The Retarget on every auto-rig (onda "retarget universal", notas-dev/onda-retarget-universal/auto-rigs.md): the
// analyzer of the character definition (charmap_analyze.c) on a synthetic skeleton of each program's naming, made here
// from the public names (no file of any of them): Auto-Rig Pro (deforming bones with the c_ controls), Rigify (new, its
// FBX with the controls as bones, and the legacy one), Mixamo, MetaHuman (the UE5 skeleton with metacarpals, twist bones
// and a face of FACIAL_ bones), the UE4 mannequin, Character Creator / iClone / AccuRIG, Daz Genesis 8 and 9, VRoid
// with its secondary bones, Maya's HumanIK, Unity's Humanoid and VRM 1.0's thumb; and a studio's own rig made by hand
// (a hand that does not hang from the forearm, a heel, metacarpals, a hat, hair and clothes). Each bone is built with
// the role it must get; the check compares every role (main ones, fingers, twist, neck, jaw, eyes) and that the
// accessories get none. `tlender_tests rt-autorigs`; also in the am3.

typedef struct RtaSkel {
    int role[2048];    // the role each bone was built as (CR_NONE: an extra bone)
    bool forbid[2048]; // an accessory or a control: it must get no role
} RtaSkel;

// A skeleton by a naming convention. Templates: {S} the side, {F} the finger, {N} its joint 1..3, {P} Proximal /
// Intermediate / Distal, {Q} Metacarpal / Proximal / Distal (VRM 1.0's thumb), {M} the metacarpal's number (1..4,
// index to pinky). NULL: the skeleton has no such bone.
typedef struct RtaConv {
    const char* label;
    const char* conv; // the convention the analyzer must report ("" any)
    const char *root, *hips, *spine[5], *neck[2], *head, *jaw, *eye;
    const char* sides[2];
    const char *clav, *upper, *upper_twist, *fore, *fore_twist, *hand, *thigh, *thigh_twist, *shin, *shin_twist, *foot, *toe;
    bool twist_in_chain;      // the twist bone between the bone and the next (Daz, Rigify), else a child of the bone
    const char* pelvis;       // a bone between the hips and the thighs (CC_Base_Pelvis, Daz's pelvis)
    const char *finger, *thumb; // thumb: its own template (NULL: the finger's)
    const char* fingers[5];
    const char* metacarpal;   // a palm bone before the index to the pinky
    void (*extra)(Armature* a, RtaSkel* sk); // controls, a face, accessories
} RtaConv;

static void rta_fill(const char* tpl, const char* side, const char* finger, int n, int meta, char* out, size_t cap) {
    static const char* const P[3] = { "Proximal", "Intermediate", "Distal" };
    static const char* const Q[3] = { "Metacarpal", "Proximal", "Distal" };
    size_t k = 0;
    for (const char* p = tpl; *p && k + 1 < cap;) {
        const char* ins = NULL;
        char num[8];
        if (strncmp(p, "{S}", 3) == 0) ins = side;
        else if (strncmp(p, "{F}", 3) == 0) ins = finger;
        else if (strncmp(p, "{N}", 3) == 0) snprintf(num, sizeof num, "%d", n), ins = num;
        else if (strncmp(p, "{M}", 3) == 0) snprintf(num, sizeof num, "%d", meta), ins = num;
        else if (strncmp(p, "{P}", 3) == 0) ins = P[(n - 1) % 3];
        else if (strncmp(p, "{Q}", 3) == 0) ins = Q[(n - 1) % 3];
        if (ins) {
            for (; *ins && k + 1 < cap; ins++) out[k++] = *ins;
            p += 3;
        } else out[k++] = *p++;
    }
    out[k] = 0;
}

static int rta_bone(Armature* a, RtaSkel* sk, const char* name, int role, vec3 h, vec3 t, int parent) {
    int b = armature_add_bone(a, name, h, t);
    if (b < 0 || b >= 2048) return -1;
    if (parent >= 0) armature_set_bone_parent(a, b, parent, false);
    a->bones[b].deform = true;
    sk->role[b] = role;
    sk->forbid[b] = false;
    return b;
}

// An extra bone by its parent's name: a control (not deforming) or an accessory (deforming), both without a role.
static int rta_extra(Armature* a, RtaSkel* sk, const char* name, const char* parent, vec3 h, vec3 t, bool deform) {
    int b = rta_bone(a, sk, name, CR_NONE, h, t, parent && parent[0] ? armature_find_bone(a, parent) : -1);
    if (b >= 0) {
        a->bones[b].deform = deform;
        sk->forbid[b] = true;
    }
    return b;
}

static void rta_constrain(Armature* a, const char* bone, int type, const char* target) {
    int b = armature_find_bone(a, bone);
    if (b < 0) return;
    int c = bone_constraint_add(&a->bones[b], type);
    if (c >= 0) snprintf(a->bones[b].cons[c].target, sizeof a->bones[b].cons[c].target, "%s", target);
}

static vec3 rta_m(vec3 v, float mx) { return v3(v.x * mx, v.y, v.z); }

static void rta_build(Armature* a, RtaSkel* sk, const RtaConv* cv) {
    armature_init(a);
    memset(sk, 0, sizeof *sk);
    int root = cv->root ? rta_bone(a, sk, cv->root, CR_ROOT, v3(0, 0, 0), v3(0, 0.1f, 0), -1) : -1;
    int hips = rta_bone(a, sk, cv->hips, CR_HIPS, v3(0, 0, 1.0f), v3(0, 0, 1.1f), root);
    int ns = 0, nn = 0;
    while (ns < 5 && cv->spine[ns]) ns++;
    while (nn < 2 && cv->neck[nn]) nn++;
    int prev = hips, chest = hips;
    for (int i = 0; i < ns; i++) {
        int role = ns == 1 ? CR_SPINE1 : i == ns - 1 ? CR_CHEST : CR_SPINE1 + i;
        float z0 = 1.1f + 0.3f * (float)i / (float)ns, z1 = 1.1f + 0.3f * (float)(i + 1) / (float)ns;
        prev = chest = rta_bone(a, sk, cv->spine[i], role, v3(0, 0, z0), v3(0, 0, z1), prev);
    }
    for (int i = 0; i < nn; i++) {
        float z0 = 1.4f + 0.1f * (float)i / (float)nn, z1 = 1.4f + 0.1f * (float)(i + 1) / (float)nn;
        prev = rta_bone(a, sk, cv->neck[i], CR_NECK1 + i, v3(0, 0, z0), v3(0, 0, z1), prev);
    }
    int head = rta_bone(a, sk, cv->head, CR_HEAD, v3(0, 0, 1.5f), v3(0, 0, 1.7f), prev);
    if (cv->jaw) rta_bone(a, sk, cv->jaw, CR_JAW, v3(0, -0.03f, 1.55f), v3(0, -0.1f, 1.5f), head);
    for (int s = 0; s < 2; s++) {
        float mx = s ? -1.0f : 1.0f;
        char name[TL_BONE_NAME_LEN];
        int d = s ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
        if (cv->eye) {
            rta_fill(cv->eye, cv->sides[s], "", 0, 0, name, sizeof name);
            rta_bone(a, sk, name, s ? CR_EYE_R : CR_EYE_L, v3(0.03f * mx, -0.08f, 1.62f), v3(0.03f * mx, -0.1f, 1.62f), head);
        }
        // the arm along +X: clavicle, upper arm, forearm, hand (and the twist bones)
        int par = chest;
        if (cv->clav) {
            rta_fill(cv->clav, cv->sides[s], "", 0, 0, name, sizeof name);
            par = rta_bone(a, sk, name, CR_CLAVICLE_L + d, rta_m(v3(0.02f, 0, 1.36f), mx), rta_m(v3(0.15f, 0, 1.38f), mx), par);
        }
        static const float ax[4] = { 0.15f, 0.43f, 0.68f, 0.76f };
        const char* seg_name[2] = { cv->upper, cv->fore };
        const char* tw_name[2] = { cv->upper_twist, cv->fore_twist };
        for (int k = 0; k < 2; k++) {
            float x0 = ax[k], x1 = ax[k + 1], xm = 0.5f * (x0 + x1);
            rta_fill(seg_name[k], cv->sides[s], "", 0, 0, name, sizeof name);
            bool chain = tw_name[k] && cv->twist_in_chain;
            int b = rta_bone(a, sk, name, CR_UPPER_ARM_L + k + d, rta_m(v3(x0, 0, 1.38f), mx), rta_m(v3(chain ? xm : x1, 0, 1.38f), mx), par);
            par = b;
            if (tw_name[k]) {
                rta_fill(tw_name[k], cv->sides[s], "", 0, 0, name, sizeof name);
                int t = rta_bone(a, sk, name, CR_UPPER_ARM_TWIST_L + k + d, rta_m(v3(xm, 0, 1.38f), mx), rta_m(v3(x1, 0, 1.38f), mx), b);
                if (chain) par = t;
            }
        }
        rta_fill(cv->hand, cv->sides[s], "", 0, 0, name, sizeof name);
        int hand = rta_bone(a, sk, name, CR_HAND_L + d, rta_m(v3(0.68f, 0, 1.38f), mx), rta_m(v3(0.76f, 0, 1.38f), mx), par);
        static const int finger_role[5] = { CR_THUMB1_L, CR_INDEX1_L, CR_MIDDLE1_L, CR_RING1_L, CR_PINKY1_L };
        for (int f = 0; cv->finger && f < 5; f++) {
            int fp = hand;
            float y = f == 0 ? -0.04f : -0.03f + 0.02f * (float)f; // the thumb in front
            if (cv->metacarpal && f > 0) {
                rta_fill(cv->metacarpal, cv->sides[s], cv->fingers[f], 0, f, name, sizeof name);
                fp = rta_extra(a, sk, name, a->bones[hand].name, rta_m(v3(0.69f, y, 1.38f), mx), rta_m(v3(0.76f, y, 1.38f), mx), true);
                sk->forbid[fp] = false; // a metacarpal may be left alone, or not: only that it is no finger bone
            }
            for (int k = 0; k < 3; k++) {
                rta_fill(f == 0 && cv->thumb ? cv->thumb : cv->finger, cv->sides[s], cv->fingers[f], k + 1, f, name, sizeof name);
                float x0 = (f == 0 ? 0.70f : 0.76f) + 0.03f * (float)k;
                fp = rta_bone(a, sk, name, finger_role[f] + k + d, rta_m(v3(x0, y, 1.38f), mx), rta_m(v3(x0 + 0.03f, y, 1.38f), mx), fp);
            }
        }
        // the leg
        par = hips;
        if (cv->pelvis && s == 0) rta_extra(a, sk, cv->pelvis, cv->hips, v3(0, 0, 1.0f), v3(0, 0.0f, 0.92f), true), sk->forbid[a->bone_count - 1] = false;
        if (cv->pelvis) par = armature_find_bone(a, cv->pelvis);
        static const vec3 lp[5] = { { 0.1f, 0, 1.0f }, { 0.1f, -0.02f, 0.55f }, { 0.1f, 0, 0.1f }, { 0.1f, -0.12f, 0.02f }, { 0.1f, -0.2f, 0.02f } };
        const char* leg_name[2] = { cv->thigh, cv->shin };
        const char* leg_tw[2] = { cv->thigh_twist, cv->shin_twist };
        for (int k = 0; k < 2; k++) {
            vec3 h = lp[k], t = lp[k + 1], mid = v3_scale(v3_add(h, t), 0.5f);
            rta_fill(leg_name[k], cv->sides[s], "", 0, 0, name, sizeof name);
            bool chain = leg_tw[k] && cv->twist_in_chain;
            int b = rta_bone(a, sk, name, CR_THIGH_L + k + d, rta_m(h, mx), rta_m(chain ? mid : t, mx), par);
            par = b;
            if (leg_tw[k]) {
                rta_fill(leg_tw[k], cv->sides[s], "", 0, 0, name, sizeof name);
                int tb = rta_bone(a, sk, name, CR_THIGH_TWIST_L + k + d, rta_m(mid, mx), rta_m(t, mx), b);
                if (chain) par = tb;
            }
        }
        rta_fill(cv->foot, cv->sides[s], "", 0, 0, name, sizeof name);
        par = rta_bone(a, sk, name, CR_FOOT_L + d, rta_m(lp[2], mx), rta_m(lp[3], mx), par);
        if (cv->toe) {
            rta_fill(cv->toe, cv->sides[s], "", 0, 0, name, sizeof name);
            rta_bone(a, sk, name, CR_TOE_L + d, rta_m(lp[3], mx), rta_m(lp[4], mx), par);
        }
    }
    if (cv->extra) cv->extra(a, sk);
    armature_update(a);
}

// --- What each program adds to its skeleton ---------------------------------------------------------------------------------

// Auto-Rig Pro: the controls (not deforming) and the deforming bones following their FK controls.
static void rta_arp_extra(Armature* a, RtaSkel* sk) {
    rta_extra(a, sk, "c_traj", "", v3(0, 0, 0), v3(0, 0.3f, 0), false);
    rta_extra(a, sk, "c_pos", "c_traj", v3(0, 0, 0), v3(0, 0.25f, 0), false);
    rta_extra(a, sk, "c_root_master.x", "c_pos", v3(0, 0, 1.0f), v3(0, 0.2f, 1.0f), false);
    rta_extra(a, sk, "c_root.x", "c_root_master.x", v3(0, 0, 1.0f), v3(0, 0.15f, 1.0f), false);
    rta_extra(a, sk, "c_spine_01.x", "c_root.x", v3(0, 0, 1.1f), v3(0, 0, 1.2f), false);
    for (int s = 0; s < 2; s++) {
        float mx = s ? -1.0f : 1.0f;
        const char* sd = s ? "r" : "l";
        char n[64], d[64];
        static const char* const fk[4][2] = { { "arm", "arm_stretch" }, { "forearm", "forearm_stretch" }, { "thigh", "thigh_stretch" }, { "leg", "leg_stretch" } };
        static const vec3 at[4] = { { 0.15f, 0, 1.38f }, { 0.43f, 0, 1.38f }, { 0.1f, 0, 1.0f }, { 0.1f, -0.02f, 0.55f } };
        for (int k = 0; k < 4; k++) {
            snprintf(n, sizeof n, "c_%s_fk.%s", fk[k][0], sd);
            snprintf(d, sizeof d, "%s.%s", fk[k][1], sd);
            rta_extra(a, sk, n, "c_root.x", rta_m(at[k], mx), rta_m(v3_add(at[k], v3(0, 0.1f, 0)), mx), false);
            rta_constrain(a, d, CON_COPY_ROTATION, n);
        }
        snprintf(n, sizeof n, "c_hand_ik.%s", sd);
        rta_extra(a, sk, n, "c_traj", rta_m(v3(0.68f, 0, 1.38f), mx), rta_m(v3(0.76f, 0, 1.38f), mx), false);
        snprintf(n, sizeof n, "c_foot_ik.%s", sd);
        rta_extra(a, sk, n, "c_traj", rta_m(v3(0.1f, 0, 0.1f), mx), rta_m(v3(0.1f, -0.12f, 0.02f), mx), false);
        snprintf(n, sizeof n, "c_arms_pole.%s", sd);
        rta_extra(a, sk, n, "c_traj", rta_m(v3(0.43f, 0.5f, 1.38f), mx), rta_m(v3(0.43f, 0.55f, 1.38f), mx), false);
    }
}

// Rigify's FBX: the controls and the ORG / MCH bones come along as bones (all of them flagged as deforming).
static void rta_rigify_fbx_extra(Armature* a, RtaSkel* sk) {
    rta_extra(a, sk, "root", "", v3(0, 0, 0), v3(0, 0.3f, 0), true);
    rta_extra(a, sk, "torso", "root", v3(0, 0, 1.05f), v3(0, 0.2f, 1.05f), true);
    rta_extra(a, sk, "hips", "torso", v3(0, 0, 1.1f), v3(0, 0, 1.0f), true);
    rta_extra(a, sk, "chest", "torso", v3(0, 0, 1.2f), v3(0, 0, 1.4f), true);
    rta_extra(a, sk, "ORG-spine", "hips", v3(0, 0, 1.0f), v3(0, 0, 1.1f), true);
    rta_extra(a, sk, "MCH-spine.001", "chest", v3(0, 0, 1.2f), v3(0, 0, 1.3f), true);
    for (int s = 0; s < 2; s++) {
        float mx = s ? -1.0f : 1.0f;
        const char* sd = s ? "R" : "L";
        char n[64];
        snprintf(n, sizeof n, "upper_arm_fk.%s", sd);
        rta_extra(a, sk, n, "chest", rta_m(v3(0.15f, 0, 1.38f), mx), rta_m(v3(0.43f, 0, 1.38f), mx), true);
        snprintf(n, sizeof n, "hand_ik.%s", sd);
        rta_extra(a, sk, n, "root", rta_m(v3(0.68f, 0, 1.38f), mx), rta_m(v3(0.76f, 0, 1.38f), mx), true);
        snprintf(n, sizeof n, "ORG-upper_arm.%s", sd);
        rta_extra(a, sk, n, "chest", rta_m(v3(0.15f, 0, 1.38f), mx), rta_m(v3(0.43f, 0, 1.38f), mx), true);
        snprintf(n, sizeof n, "thigh_ik.%s", sd);
        rta_extra(a, sk, n, "hips", rta_m(v3(0.1f, 0, 1.0f), mx), rta_m(v3(0.1f, -0.02f, 0.55f), mx), true);
        snprintf(n, sizeof n, "foot_ik.%s", sd);
        rta_extra(a, sk, n, "root", rta_m(v3(0.1f, 0, 0.1f), mx), rta_m(v3(0.1f, -0.12f, 0.02f), mx), true);
        snprintf(n, sizeof n, "DEF-breast.%s", sd);
        rta_extra(a, sk, n, "DEF-spine.003", rta_m(v3(0.1f, -0.1f, 1.3f), mx), rta_m(v3(0.1f, -0.15f, 1.3f), mx), true);
    }
}

// The legacy Rigify: the first finger bone in two halves (DEF-f_index.01.L.01 and .02), the second half a child.
static void rta_rigify_legacy_extra(Armature* a, RtaSkel* sk) {
    static const char* const f[5] = { "thumb", "f_index", "f_middle", "f_ring", "f_pinky" };
    for (int s = 0; s < 2; s++)
        for (int i = 0; i < 5; i++) {
            char n[64], p[64], old[64];
            snprintf(old, sizeof old, "DEF-%s.01.%s", f[i], s ? "R" : "L");
            snprintf(p, sizeof p, "DEF-%s.01.%s.01", f[i], s ? "R" : "L");
            snprintf(n, sizeof n, "DEF-%s.01.%s.02", f[i], s ? "R" : "L");
            int b = armature_find_bone(a, old);
            if (b < 0) continue;
            armature_rename_bone(a, b, p);
            vec3 h = a->bones[b].head, t = a->bones[b].tail;
            rta_extra(a, sk, n, p, v3_scale(v3_add(h, t), 0.5f), t, true);
            sk->forbid[a->bone_count - 1] = false;
        }
}

// MetaHuman: the face (FACIAL_ bones under the head, eyes and jaw among them, hundreds of small ones), the corrective
// and IK bones of the body.
static void rta_metahuman_extra(Armature* a, RtaSkel* sk) {
    rta_extra(a, sk, "FACIAL_C_FacialRoot", "head", v3(0, 0, 1.55f), v3(0, -0.02f, 1.55f), true);
    int b = rta_bone(a, sk, "FACIAL_C_Jaw", CR_JAW, v3(0, -0.03f, 1.55f), v3(0, -0.1f, 1.5f), armature_find_bone(a, "FACIAL_C_FacialRoot"));
    (void)b;
    rta_bone(a, sk, "FACIAL_L_Eye", CR_EYE_L, v3(0.03f, -0.08f, 1.62f), v3(0.03f, -0.1f, 1.62f), armature_find_bone(a, "FACIAL_C_FacialRoot"));
    rta_bone(a, sk, "FACIAL_R_Eye", CR_EYE_R, v3(-0.03f, -0.08f, 1.62f), v3(-0.03f, -0.1f, 1.62f), armature_find_bone(a, "FACIAL_C_FacialRoot"));
    static const char* const parts[] = { "Cheek", "Lip", "Brow", "Nose", "Lid", "Ear", "Chin", "Forehead" };
    for (int i = 0; i < 400; i++) { // left, right and center, chains of two along the face
        char n[64], p[64];
        int side = i % 3;
        const char* sd = side == 0 ? "L" : side == 1 ? "R" : "C";
        float x = side == 0 ? 0.04f : side == 1 ? -0.04f : 0.0f;
        float z = 1.52f + 0.0004f * (float)(i / 3);
        snprintf(p, sizeof p, "FACIAL_%s_%s%d", sd, parts[(i / 3) % 8], i / 24);
        if (armature_find_bone(a, p) >= 0) {
            snprintf(n, sizeof n, "%s_end%d", p, i);
            rta_extra(a, sk, n, p, v3(x * 1.2f, -0.09f, z), v3(x * 1.2f, -0.1f, z), true);
        } else rta_extra(a, sk, p, "FACIAL_C_FacialRoot", v3(x, -0.08f, z), v3(x, -0.09f, z), true);
    }
    for (int s = 0; s < 2; s++) {
        float mx = s ? -1.0f : 1.0f;
        const char* sd = s ? "r" : "l";
        char n[64], p[64];
        snprintf(n, sizeof n, "upperarm_twist_02_%s", sd), snprintf(p, sizeof p, "upperarm_%s", sd);
        rta_extra(a, sk, n, p, rta_m(v3(0.2f, 0, 1.38f), mx), rta_m(v3(0.29f, 0, 1.38f), mx), true);
        snprintf(n, sizeof n, "upperarm_correctiveRoot_%s", sd);
        rta_extra(a, sk, n, p, rta_m(v3(0.15f, 0, 1.38f), mx), rta_m(v3(0.2f, 0, 1.38f), mx), false);
        snprintf(n, sizeof n, "ik_hand_%s", sd);
        rta_extra(a, sk, n, "ik_hand_gun", rta_m(v3(0.68f, 0, 1.38f), mx), rta_m(v3(0.76f, 0, 1.38f), mx), false);
        snprintf(n, sizeof n, "ik_foot_%s", sd);
        rta_extra(a, sk, n, "ik_foot_root", rta_m(v3(0.1f, 0, 0.1f), mx), rta_m(v3(0.1f, -0.12f, 0.02f), mx), false);
    }
}
static void rta_ue_ik_roots(Armature* a, RtaSkel* sk) {
    rta_extra(a, sk, "ik_foot_root", "root", v3(0, 0, 0), v3(0, 0.1f, 0), false);
    rta_extra(a, sk, "ik_hand_root", "root", v3(0, 0, 0), v3(0, 0.1f, 0), false);
    rta_extra(a, sk, "ik_hand_gun", "ik_hand_root", v3(-0.68f, 0, 1.38f), v3(-0.76f, 0, 1.38f), false);
}
static void rta_metahuman_all(Armature* a, RtaSkel* sk) {
    rta_ue_ik_roots(a, sk);
    rta_metahuman_extra(a, sk);
}

// VRoid: the secondary bones (J_Sec_): hair under the head, the coat's skirt in chains from the hips to near the ground,
// the bust, the sleeves.
static void rta_vroid_extra(Armature* a, RtaSkel* sk) {
    for (int i = 0; i < 4; i++) {
        char n[64], p[64] = "J_Bip_C_Head";
        for (int k = 0; k < 3; k++) {
            snprintf(n, sizeof n, "J_Sec_Hair%d_%02d", i + 1, k + 1);
            float x = -0.06f + 0.04f * (float)i;
            rta_extra(a, sk, n, p, v3(x, 0.05f, 1.68f - 0.08f * (float)k), v3(x, 0.06f, 1.6f - 0.08f * (float)k), true);
            snprintf(p, sizeof p, "%s", n);
        }
    }
    for (int s = 0; s < 2; s++) {
        float mx = s ? -1.0f : 1.0f;
        const char* sd = s ? "R" : "L";
        static const char* const part[3] = { "Front", "Side", "Back" };
        for (int c = 0; c < 3; c++) {
            char n[64], p[64] = "J_Bip_C_Hips";
            float y = -0.1f + 0.1f * (float)c;
            for (int k = 0; k < 5; k++) {
                snprintf(n, sizeof n, "J_Sec_%s_CoatSkirt%s_%02d", sd, part[c], k + 1);
                rta_extra(a, sk, n, p, rta_m(v3(0.12f, y, 1.0f - 0.19f * (float)k), mx), rta_m(v3(0.13f, y, 0.81f - 0.19f * (float)k), mx), true);
                snprintf(p, sizeof p, "%s", n);
            }
        }
        char n[64], p[64];
        snprintf(n, sizeof n, "J_Sec_%s_Bust1", sd);
        rta_extra(a, sk, n, "J_Bip_C_UpperChest", rta_m(v3(0.08f, -0.08f, 1.3f), mx), rta_m(v3(0.08f, -0.14f, 1.3f), mx), true);
        snprintf(n, sizeof n, "J_Sec_%s_TopsUpperArmInside_01", sd), snprintf(p, sizeof p, "J_Bip_%s_UpperArm", sd);
        rta_extra(a, sk, n, p, rta_m(v3(0.2f, 0.02f, 1.36f), mx), rta_m(v3(0.35f, 0.02f, 1.36f), mx), true);
        char q[64];
        snprintf(q, sizeof q, "J_Sec_%s_TopsUpperArmInside_02", sd);
        rta_extra(a, sk, q, n, rta_m(v3(0.35f, 0.02f, 1.36f), mx), rta_m(v3(0.5f, 0.02f, 1.36f), mx), true);
    }
}

// --- The conventions ------------------------------------------------------------------------------------------------------

static const RtaConv RTA_CONVS[] = {
    { "Auto-Rig Pro (deformação + controles c_)", "autorigpro", NULL, "root.x", { "spine_01.x", "spine_02.x", "spine_03.x" }, { "neck.x" },
      "head.x", "jawbone.x", "c_eye.{S}", { "l", "r" }, "shoulder.{S}", "arm_stretch.{S}", NULL, "forearm_stretch.{S}", NULL, "hand.{S}",
      "thigh_stretch.{S}", NULL, "leg_stretch.{S}", NULL, "foot.{S}", "toes_01.{S}", false, NULL, "c_{F}{N}.{S}", NULL,
      { "thumb", "index", "middle", "ring", "pinky" }, "c_{F}1_base.{S}", rta_arp_extra },
    { "Rigify (ossos DEF-)", "rigify", NULL, "DEF-spine", { "DEF-spine.001", "DEF-spine.002", "DEF-spine.003" }, { "DEF-spine.004", "DEF-spine.005" },
      "DEF-spine.006", "DEF-jaw", NULL, { "L", "R" }, "DEF-shoulder.{S}", "DEF-upper_arm.{S}", "DEF-upper_arm.{S}.001", "DEF-forearm.{S}",
      "DEF-forearm.{S}.001", "DEF-hand.{S}", "DEF-thigh.{S}", "DEF-thigh.{S}.001", "DEF-shin.{S}", "DEF-shin.{S}.001", "DEF-foot.{S}", "DEF-toe.{S}",
      true, NULL, "DEF-{F}.0{N}.{S}", NULL, { "thumb", "f_index", "f_middle", "f_ring", "f_pinky" }, NULL, NULL },
    { "Rigify em FBX (controles como ossos)", "rigify", NULL, "DEF-spine", { "DEF-spine.001", "DEF-spine.002", "DEF-spine.003" },
      { "DEF-spine.004", "DEF-spine.005" }, "DEF-spine.006", NULL, NULL, { "L", "R" }, "DEF-shoulder.{S}", "DEF-upper_arm.{S}", "DEF-upper_arm.{S}.001",
      "DEF-forearm.{S}", "DEF-forearm.{S}.001", "DEF-hand.{S}", "DEF-thigh.{S}", "DEF-thigh.{S}.001", "DEF-shin.{S}", "DEF-shin.{S}.001", "DEF-foot.{S}",
      "DEF-toe.{S}", true, NULL, "DEF-{F}.0{N}.{S}", NULL, { "thumb", "f_index", "f_middle", "f_ring", "f_pinky" }, NULL, rta_rigify_fbx_extra },
    { "Rigify legado (2.7x)", "rigify", NULL, "DEF-hips", { "DEF-spine", "DEF-chest" }, { "DEF-neck" }, "DEF-head", NULL, NULL, { "L", "R" },
      "DEF-shoulder.{S}", "DEF-upper_arm.01.{S}", "DEF-upper_arm.02.{S}", "DEF-forearm.01.{S}", "DEF-forearm.02.{S}", "DEF-hand.{S}",
      "DEF-thigh.01.{S}", "DEF-thigh.02.{S}", "DEF-shin.01.{S}", "DEF-shin.02.{S}", "DEF-foot.{S}", "DEF-toe.{S}", true, NULL, "DEF-{F}.0{N}.{S}", NULL,
      { "thumb", "f_index", "f_middle", "f_ring", "f_pinky" }, NULL, NULL },
    { "Mixamo", "mixamo", NULL, "mixamorig:Hips", { "mixamorig:Spine", "mixamorig:Spine1", "mixamorig:Spine2" }, { "mixamorig:Neck" },
      "mixamorig:Head", NULL, NULL, { "Left", "Right" }, "mixamorig:{S}Shoulder", "mixamorig:{S}Arm", NULL, "mixamorig:{S}ForeArm", NULL,
      "mixamorig:{S}Hand", "mixamorig:{S}UpLeg", NULL, "mixamorig:{S}Leg", NULL, "mixamorig:{S}Foot", "mixamorig:{S}ToeBase", false, NULL,
      "mixamorig:{S}Hand{F}{N}", NULL, { "Thumb", "Index", "Middle", "Ring", "Pinky" }, NULL, NULL },
    { "MetaHuman (UE5 + rosto FACIAL_)", "ue", "root", "pelvis", { "spine_01", "spine_02", "spine_03", "spine_04", "spine_05" }, { "neck_01", "neck_02" },
      "head", NULL, NULL, { "l", "r" }, "clavicle_{S}", "upperarm_{S}", "upperarm_twist_01_{S}", "lowerarm_{S}", "lowerarm_twist_01_{S}", "hand_{S}",
      "thigh_{S}", "thigh_twist_01_{S}", "calf_{S}", "calf_twist_01_{S}", "foot_{S}", "ball_{S}", false, NULL, "{F}_0{N}_{S}", NULL,
      { "thumb", "index", "middle", "ring", "pinky" }, "{F}_metacarpal_{S}", rta_metahuman_all },
    { "Manequim da UE4", "ue", "root", "pelvis", { "spine_01", "spine_02", "spine_03" }, { "neck_01" }, "head", NULL, NULL, { "l", "r" },
      "clavicle_{S}", "upperarm_{S}", "upperarm_twist_01_{S}", "lowerarm_{S}", "lowerarm_twist_01_{S}", "hand_{S}", "thigh_{S}", "thigh_twist_01_{S}",
      "calf_{S}", "calf_twist_01_{S}", "foot_{S}", "ball_{S}", false, NULL, "{F}_0{N}_{S}", NULL, { "thumb", "index", "middle", "ring", "pinky" }, NULL,
      rta_ue_ik_roots },
    { "Character Creator / iClone / AccuRIG", "cc", "RL_BoneRoot", "CC_Base_Hip", { "CC_Base_Waist", "CC_Base_Spine01", "CC_Base_Spine02" },
      { "CC_Base_NeckTwist01", "CC_Base_NeckTwist02" }, "CC_Base_Head", "CC_Base_JawRoot", "CC_Base_{S}_Eye", { "L", "R" }, "CC_Base_{S}_Clavicle",
      "CC_Base_{S}_Upperarm", "CC_Base_{S}_UpperarmTwist01", "CC_Base_{S}_Forearm", "CC_Base_{S}_ForearmTwist01", "CC_Base_{S}_Hand",
      "CC_Base_{S}_Thigh", "CC_Base_{S}_ThighTwist01", "CC_Base_{S}_Calf", "CC_Base_{S}_CalfTwist01", "CC_Base_{S}_Foot", "CC_Base_{S}_ToeBase",
      false, "CC_Base_Pelvis", "CC_Base_{S}_{F}{N}", NULL, { "Thumb", "Index", "Mid", "Ring", "Pinky" }, NULL, NULL },
    { "Daz Genesis 8", "daz", NULL, "hip", { "abdomenLower", "abdomenUpper", "chestLower", "chestUpper" }, { "neckLower", "neckUpper" }, "head",
      "lowerJaw", "{S}Eye", { "l", "r" }, "{S}Collar", "{S}ShldrBend", "{S}ShldrTwist", "{S}ForearmBend", "{S}ForearmTwist", "{S}Hand",
      "{S}ThighBend", "{S}ThighTwist", "{S}Shin", NULL, "{S}Foot", "{S}Toe", true, "pelvis", "{S}{F}{N}", NULL,
      { "Thumb", "Index", "Mid", "Ring", "Pinky" }, "{S}Carpal{M}", NULL },
    { "Daz Genesis 9", "daz", NULL, "hip", { "spine1", "spine2", "spine3", "spine4" }, { "neck1", "neck2" }, "head", "lowerjaw", "{S}_eye",
      { "l", "r" }, "{S}_shoulder", "{S}_upperarm", "{S}_upperarmtwist1", "{S}_forearm", "{S}_forearmtwist1", "{S}_hand", "{S}_thigh",
      "{S}_thightwist1", "{S}_shin", NULL, "{S}_foot", "{S}_toes", true, "pelvis", "{S}_{F}{N}", NULL, { "thumb", "index", "mid", "ring", "pinky" },
      NULL, NULL },
    { "VRoid (com ossos J_Sec_)", "vroid", NULL, "J_Bip_C_Hips", { "J_Bip_C_Spine", "J_Bip_C_Chest", "J_Bip_C_UpperChest" }, { "J_Bip_C_Neck" },
      "J_Bip_C_Head", NULL, "J_Adj_{S}_FaceEye", { "L", "R" }, "J_Bip_{S}_Shoulder", "J_Bip_{S}_UpperArm", NULL, "J_Bip_{S}_LowerArm", NULL,
      "J_Bip_{S}_Hand", "J_Bip_{S}_UpperLeg", NULL, "J_Bip_{S}_LowerLeg", NULL, "J_Bip_{S}_Foot", "J_Bip_{S}_ToeBase", false, NULL, "J_Bip_{S}_{F}{N}",
      NULL, { "Thumb", "Index", "Middle", "Ring", "Little" }, NULL, rta_vroid_extra },
    { "Maya HumanIK", "mixamo", "Character1_Reference", "Character1_Hips", { "Character1_Spine", "Character1_Spine1", "Character1_Spine2" },
      { "Character1_Neck", "Character1_Neck1" }, "Character1_Head", NULL, NULL, { "Left", "Right" }, "Character1_{S}Shoulder", "Character1_{S}Arm",
      "Character1_{S}ArmRoll", "Character1_{S}ForeArm", "Character1_{S}ForeArmRoll", "Character1_{S}Hand", "Character1_{S}UpLeg",
      "Character1_{S}UpLegRoll", "Character1_{S}Leg", "Character1_{S}LegRoll", "Character1_{S}Foot", "Character1_{S}ToeBase", false, NULL,
      "Character1_{S}Hand{F}{N}", NULL, { "Thumb", "Index", "Middle", "Ring", "Pinky" }, "Character1_{S}InHand{F}", NULL },
    { "Unity Humanoid", "unity", NULL, "Hips", { "Spine", "Chest", "UpperChest" }, { "Neck" }, "Head", "Jaw", "{S}Eye", { "Left", "Right" },
      "{S}Shoulder", "{S}UpperArm", NULL, "{S}LowerArm", NULL, "{S}Hand", "{S}UpperLeg", NULL, "{S}LowerLeg", NULL, "{S}Foot", "{S}Toes", false, NULL,
      "{S} {F} {P}", NULL, { "Thumb", "Index", "Middle", "Ring", "Little" }, NULL, NULL },
    { "VRM 1.0 (polegar Metacarpal / Proximal / Distal)", "unity", NULL, "hips", { "spine", "chest", "upperChest" }, { "neck" }, "head", NULL,
      "{S}Eye", { "left", "right" }, "{S}Shoulder", "{S}UpperArm", NULL, "{S}LowerArm", NULL, "{S}Hand", "{S}UpperLeg", NULL, "{S}LowerLeg", NULL,
      "{S}Foot", "{S}Toes", false, NULL, "{S}{F}{P}", "{S}Thumb{Q}", { "Thumb", "Index", "Middle", "Ring", "Little" }, NULL, NULL },
};
#define RTA_CONV_COUNT ((int)(sizeof RTA_CONVS / sizeof RTA_CONVS[0]))

// The role whose skeleton bone it is (charmap_role_of_bone also answers for a role's control).
static int rta_role_of(const CharMap* m, const char* bone) {
    for (int r = CR_NONE + 1; r < CR_COUNT; r++)
        if (strcmp(m->roles[r].bone, bone) == 0) return r;
    return CR_NONE;
}

// Compares the map with what each bone was built as; prints the first wrong ones. Returns the wrong main roles.
static int rta_check(const char* label, const Armature* a, const RtaSkel* sk, const CharMap* m, int* all_out) {
    int main_err = 0, all_err = 0, shown = 0;
    for (int b = 0; b < a->bone_count && b < 2048; b++) {
        int want = sk->role[b], got = rta_role_of(m, a->bones[b].name);
        bool bad = sk->forbid[b] ? got != CR_NONE : want != CR_NONE && got != want;
        if (!bad) continue;
        all_err++;
        if (want != CR_NONE && (charrole_main(want) || (want >= CR_SPINE1 && want <= CR_CHEST))) main_err++;
        if (sk->forbid[b] && got != CR_NONE) main_err++; // an accessory or a control taken for the body is as bad
        if (shown++ < 4)
            printf("      %s: %s devia ser %s e saiu %s\n", label, a->bones[b].name, sk->forbid[b] ? "nada" : charrole_code(want),
                   got ? charrole_code(got) : "nada");
    }
    if (all_out) *all_out = all_err;
    return main_err;
}

static void test_rta_conventions(void) {
    printf("Retarget universal: cada auto-rig reconhecido, os papéis (principais, dedos, torções) nos ossos certos\n");
    static Armature a;
    static RtaSkel sk;
    static CharMap m;
    for (int i = 0; i < RTA_CONV_COUNT; i++) {
        const RtaConv* cv = &RTA_CONVS[i];
        rta_build(&a, &sk, cv);
        CharAnalysis rep;
        bool ok = charmap_analyze(&a, NULL, &m, &rep);
        int all = 0, main_err = ok ? rta_check(cv->label, &a, &sk, &m, &all) : 99;
        bool conv = !cv->conv[0] || strcmp(rep.convention, cv->conv) == 0;
        CHECK(ok && main_err == 0 && all == 0 && conv && rep.main_mapped == rep.main_total,
              "%s: convenção %s (devia %s), %d de %d principais, %d papéis errados (%d principais), %d ossos", cv->label, rep.convention, cv->conv,
              rep.main_mapped, rep.main_total, all, main_err, a.bone_count);
        printf("    %-48s %4d ossos, %2d papéis, convenção %s\n", cv->label, a.bone_count, rep.mapped, rep.convention);
        armature_free(&a);
    }
    // the FK controls of a control rig: Auto-Rig Pro's deforming bones follow c_*_fk
    rta_build(&a, &sk, &RTA_CONVS[0]);
    CharAnalysis rep;
    charmap_analyze(&a, NULL, &m, &rep);
    CHECK(strcmp(m.roles[CR_UPPER_ARM_L].control, "c_arm_fk.l") == 0 && strcmp(m.roles[CR_SHIN_R].control, "c_leg_fk.r") == 0 &&
              strcmp(m.roles[CR_UPPER_ARM_L].bone, "arm_stretch.l") == 0,
          "Auto-Rig Pro: o braço é arm_stretch.l (deforma) com o controle %s; canela D com %s", m.roles[CR_UPPER_ARM_L].control,
          m.roles[CR_SHIN_R].control);
    armature_free(&a);
}

// --- A studio's own rig (the user's series: nine characters with the same rig), made by hand ----------------------------------
// The spine "BodyCtrl" (control, the root) > "Spine" > "Torax" > "Head", no neck; the arm "Clavicle" (one control for
// both sides) > "ShoulderCtrl.L" > "Arm1.L" (upper arm) > "Arm2.L" (forearm, IK); the hand "HandHeel.L" at the wrist
// carries the fingers and is the IK target, under the shoulder's control, or with no parent at all (Child Of), or not
// skinned (variants); fingers "Finger1a..1c" (thumb) and "Finger2a..5d" (a metacarpal and three bones, a non-deforming
// "FingerRoll" between the first two); "Shoulder.L" (Damped Track) the clavicle; the legs "PelvisCtrl" > "Pelvis.L" >
// "Leg1.L" > "Leg2.L" (IK), the foot "FootCtrl.L" > "ToeCtrl.L" > "FootHeel.L" > "Foot.L" and "FootCtrl.L" > "Toe.L";
// a hat of chains "Chapeu1..5.L/R" under the head (taken for the arms before), hair, clothes, sleeves.

typedef enum RtaHand { RTA_HAND_UNDER_SHOULDER = 0, RTA_HAND_NO_PARENT, RTA_HAND_NOT_SKINNED } RtaHand;

static void rta_studio_build(Armature* a, RtaSkel* sk, int hand_kind, bool neck) {
    armature_init(a);
    memset(sk, 0, sizeof *sk);
    const float S = 0.45f; // the real rig is about 4.4 units tall: the same shape at 1.75 m
#define P(x, y, z) v3((x) * S, (y) * S, (z) * S + 0.62f)
    rta_extra(a, sk, "BodyCtrl", "", P(0, 0.03f, -1.37f), P(0, -1.6f, -1.37f), false);
    int spine = rta_bone(a, sk, "Spine", CR_HIPS, P(0, -0.06f, 0.656f), P(0, -0.059f, 1.296f), armature_find_bone(a, "BodyCtrl"));
    int torax = rta_bone(a, sk, "Torax", CR_SPINE1, P(0, -0.059f, 1.296f), P(0, 0.033f, 2.035f), spine);
    int top = torax;
    if (neck) top = rta_bone(a, sk, "Neck", CR_NECK1, P(0, 0.033f, 2.035f), P(0, 0.02f, 2.2f), torax);
    int head = rta_bone(a, sk, "Head", CR_HEAD, P(0, 0.02f, neck ? 2.2f : 2.035f), P(0, -0.054f, 3.047f), top);
    rta_extra(a, sk, "EyeTrack", "Head", P(0, -1.5f, 2.6f), P(0, -1.5f, 2.8f), false);
    rta_extra(a, sk, "Clavicle", "Torax", P(0, 0.033f, 1.908f), P(0, 0.905f, 1.908f), false);
    rta_extra(a, sk, "PelvisCtrl", "Spine", P(0, -0.06f, 0.765f), P(0, 0.61f, 0.765f), true);
    sk->forbid[a->bone_count - 1] = false; // the analyzer may leave it or not: it must not be the hips (Spine is)
    for (int s = 0; s < 2; s++) {
        float mx = s ? -1.0f : 1.0f;
        int d = s ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
        const char* sd = s ? "R" : "L";
        char n[64], p[64];
#define N(fmt) (snprintf(n, sizeof n, fmt ".%s", sd), n)
#define Q(x, y, z) rta_m(P(x, y, z), mx)
        snprintf(p, sizeof p, "Eye.%s", sd);
        rta_bone(a, sk, p, s ? CR_EYE_R : CR_EYE_L, Q(0.15f, -0.17f, 2.6f), Q(0.15f, -0.45f, 2.6f), head);
        snprintf(p, sizeof p, "EyeCtrl.%s", sd);
        rta_extra(a, sk, p, "EyeTrack", Q(0.15f, -1.5f, 2.6f), Q(0.15f, -1.5f, 2.75f), false);
        rta_constrain(a, (snprintf(n, sizeof n, "Eye.%s", sd), n), CON_TRACK_TO, p);
        // the arm
        rta_extra(a, sk, N("ShoulderCtrl"), "Clavicle", Q(0.584f, 0.062f, 1.84f), Q(0.584f, 0.062f, 2.362f), false);
        snprintf(p, sizeof p, "ShoulderCtrl.%s", sd);
        int arm1 = rta_bone(a, sk, N("Arm1"), CR_UPPER_ARM_L + d, Q(0.584f, 0.062f, 1.84f), Q(1.296f, 0.083f, 1.823f), armature_find_bone(a, p));
        int arm2 = rta_bone(a, sk, N("Arm2"), CR_FOREARM_L + d, Q(1.296f, 0.083f, 1.823f), Q(1.89f, 0.064f, 1.813f), arm1);
        rta_extra(a, sk, N("ArmTrack"), p, Q(1.296f, 0.934f, 1.823f), Q(1.296f, 0.934f, 2.279f), false);
        int hand = rta_bone(a, sk, N("HandHeel"), CR_HAND_L + d, Q(1.89f, 0.064f, 1.813f), Q(1.89f, 0.383f, 1.813f),
                            hand_kind == RTA_HAND_NO_PARENT ? -1 : armature_find_bone(a, p));
        if (hand_kind == RTA_HAND_NOT_SKINNED) a->bones[hand].deform = false;
        char hname[64];
        snprintf(hname, sizeof hname, "%s", a->bones[hand].name);
        if (hand_kind == RTA_HAND_NO_PARENT) rta_constrain(a, hname, CON_CHILD_OF, p);
        int ik = bone_constraint_add(&a->bones[arm2], CON_IK);
        snprintf(a->bones[arm2].cons[ik].target, sizeof a->bones[arm2].cons[ik].target, "%s", hname);
        snprintf(a->bones[arm2].cons[ik].pole, sizeof a->bones[arm2].cons[ik].pole, "ArmTrack.%s", sd);
        a->bones[arm2].cons[ik].chain = 2;
        // the fingers: Finger1 the thumb (a, b, c), 2..5 a metacarpal (a) and three bones, a FingerRoll after the first
        static const float fy[5] = { -0.057f, -0.039f, 0.031f, 0.105f, 0.181f }, fx[5] = { 1.983f, 2.151f, 2.161f, 2.162f, 2.152f };
        static const int first[5] = { CR_THUMB1_L, CR_INDEX1_L, CR_MIDDLE1_L, CR_RING1_L, CR_PINKY1_L };
        for (int f = 0; f < 5; f++) {
            char fa[64], roll[64];
            snprintf(fa, sizeof fa, "Finger%da.%s", f + 1, sd);
            int b = rta_bone(a, sk, fa, f == 0 ? first[0] + d : CR_NONE, Q(1.89f, 0.064f, 1.813f), Q(fx[f], fy[f], 1.80f), hand);
            snprintf(roll, sizeof roll, "FingerRoll%d.%s", f + 1, sd);
            int r = rta_extra(a, sk, roll, fa, Q(fx[f], fy[f], 1.80f), Q(fx[f], fy[f], 1.9f), false);
            int par = r;
            int count = f == 0 ? 2 : 3;
            for (int k = 0; k < count; k++) {
                char fb[64];
                snprintf(fb, sizeof fb, "Finger%d%c.%s", f + 1, 'b' + k, sd);
                float x0 = fx[f] + 0.07f * (float)k, x1 = x0 + 0.07f;
                int role = f == 0 ? first[0] + 1 + k : first[f] + k;
                par = rta_bone(a, sk, fb, role + d, Q(x0, fy[f], 1.80f - 0.04f * (float)k), Q(x1, fy[f], 1.76f - 0.04f * (float)k), par);
            }
            (void)b;
        }
        int sh = rta_bone(a, sk, N("Shoulder"), CR_CLAVICLE_L + d, P(0, 0.033f, 2.035f), Q(0.584f, 0.062f, 1.84f), torax);
        rta_constrain(a, a->bones[sh].name, CON_DAMPED_TRACK, p);
        // the leg
        int pel = rta_extra(a, sk, N("Pelvis"), "PelvisCtrl", P(0, -0.06f, 0.656f), Q(0.432f, -0.031f, 0.441f), true);
        int leg1 = rta_bone(a, sk, N("Leg1"), CR_THIGH_L + d, Q(0.432f, -0.031f, 0.441f), Q(0.432f, -0.015f, -0.236f), pel);
        int leg2 = rta_bone(a, sk, N("Leg2"), CR_SHIN_L + d, Q(0.432f, -0.015f, -0.236f), Q(0.432f, 0.015f, -1.106f), leg1);
        rta_extra(a, sk, N("FootCtrl"), "BodyCtrl", Q(0.432f, 0.015f, -1.106f), Q(0.432f, -0.59f, -1.106f), false);
        snprintf(p, sizeof p, "FootCtrl.%s", sd);
        rta_bone(a, sk, N("Toe"), CR_TOE_L + d, Q(0.432f, -0.366f, -1.266f), Q(0.432f, -0.59f, -1.266f), armature_find_bone(a, p));
        rta_extra(a, sk, N("ToeCtrl"), p, Q(0.432f, -0.366f, -1.266f), Q(0.432f, -0.366f, -0.894f), false);
        snprintf(p, sizeof p, "ToeCtrl.%s", sd);
        int heel = rta_extra(a, sk, N("FootHeel"), p, Q(0.432f, 0.015f, -1.106f), Q(0.432f, 0.364f, -1.277f), true);
        rta_bone(a, sk, N("Foot"), CR_FOOT_L + d, Q(0.432f, 0.015f, -1.106f), Q(0.432f, -0.366f, -1.266f), heel);
        rta_extra(a, sk, N("LegTrack"), "BodyCtrl", Q(0.432f, -1.533f, -0.236f), Q(0.432f, -1.533f, 0.299f), false);
        ik = bone_constraint_add(&a->bones[leg2], CON_IK);
        snprintf(a->bones[leg2].cons[ik].target, sizeof a->bones[leg2].cons[ik].target, "FootHeel.%s", sd);
        snprintf(a->bones[leg2].cons[ik].pole, sizeof a->bones[leg2].cons[ik].pole, "LegTrack.%s", sd);
        a->bones[leg2].cons[ik].chain = 2;
        // the hat (chains along the brim, under the head), hair, clothes and sleeves: deforming, never a limb
        char prev[64] = "Head";
        for (int k = 0; k < 5; k++) {
            snprintf(n, sizeof n, "Chapeu%d.%s", k + 1, sd);
            rta_extra(a, sk, n, prev, Q(0.14f + 0.08f * (float)k, 0.04f, 2.88f + (k < 2 ? 0.08f * (float)k : 0.16f - 0.1f * (float)(k - 2))),
                      Q(0.22f + 0.08f * (float)k, 0.05f, 2.96f + (k < 2 ? 0.08f * (float)k : 0.08f - 0.1f * (float)(k - 2))), true);
            snprintf(prev, sizeof prev, "%s", n);
        }
        snprintf(prev, sizeof prev, "Head");
        for (int k = 0; k < 3; k++) {
            snprintf(n, sizeof n, "Hair1%c.%s", 'a' + k, sd);
            rta_extra(a, sk, n, prev, Q(0.27f, 0.16f + 0.02f * (float)k, 2.41f - 0.06f * (float)k), Q(0.31f, 0.18f + 0.02f * (float)k, 2.35f - 0.06f * (float)k), true);
            snprintf(prev, sizeof prev, "%s", n);
        }
        snprintf(n, sizeof n, "RoupaLado1.%s", sd);
        rta_extra(a, sk, n, "PelvisCtrl", Q(0.35f, 0, 0.6f), Q(0.38f, 0, 0.2f), true);
        snprintf(p, sizeof p, "RoupaLado2.%s", sd);
        rta_extra(a, sk, p, n, Q(0.38f, 0, 0.2f), Q(0.4f, 0, -0.2f), true);
        snprintf(p, sizeof p, "Arm1.%s", sd);
        rta_extra(a, sk, N("CamisaCtrl"), p, Q(0.584f, 0.062f, 1.84f), Q(0.9f, 0.062f, 1.84f), false);
        snprintf(p, sizeof p, "CamisaCtrl.%s", sd);
        rta_extra(a, sk, N("Manga1a"), p, Q(0.59f, 0.08f, 1.7f), Q(0.8f, 0.08f, 1.68f), true);
        snprintf(p, sizeof p, "Manga1a.%s", sd);
        rta_extra(a, sk, N("Manga1b"), p, Q(0.8f, 0.08f, 1.68f), Q(1.0f, 0.08f, 1.66f), true);
        snprintf(p, sizeof p, "Manga1b.%s", sd);
        rta_extra(a, sk, N("Manga1c"), p, Q(1.0f, 0.08f, 1.66f), Q(1.2f, 0.08f, 1.64f), true);
#undef N
#undef Q
    }
    rta_extra(a, sk, "RoupaFrente1", "PelvisCtrl", P(0, -0.2f, 0.6f), P(0, -0.22f, 0.2f), true);
    rta_extra(a, sk, "RoupaFrente2", "RoupaFrente1", P(0, -0.22f, 0.2f), P(0, -0.24f, -0.2f), true);
    rta_extra(a, sk, "Martelo", "", P(1.5f, -0.5f, 0.5f), P(1.5f, -0.5f, 1.2f), false); // a prop of its own, no parent
#undef P
    armature_update(a);
}

static void test_rta_studio(void) {
    printf("Retarget universal: o rig de estúdio próprio (mão que não pende do antebraço, calcanhar, chapéu, roupa)\n");
    static Armature a;
    static RtaSkel sk;
    static CharMap m;
    static const char* const label[3] = { "mão sob o controle do ombro", "mão sem pai (Child Of)", "mão sem pele (só os dedos deformam)" };
    for (int v = 0; v < 6; v++) {
        int kind = v % 3;
        bool neck = v >= 3;
        rta_studio_build(&a, &sk, kind, neck);
        CharAnalysis rep;
        bool ok = charmap_analyze(&a, NULL, &m, &rep);
        char what[96];
        snprintf(what, sizeof what, "%s%s", label[kind], neck ? ", com pescoço" : "");
        int all = 0, main_err = ok ? rta_check(what, &a, &sk, &m, &all) : 99;
        CHECK(ok && main_err == 0 && all == 0 && rep.main_mapped == rep.main_total, "rig de estúdio, %s: %d de %d principais, %d papéis errados (%d principais)",
              what, rep.main_mapped, rep.main_total, all, main_err);
        printf("    rig de estúdio, %-42s %3d ossos, %2d papéis\n", what, a.bone_count, rep.mapped);
        armature_free(&a);
    }
    // the same through the Retarget window's mapping (rtjob_map_armature, with the skin of a mesh): the hat stays out
    static Scene s;
    scene_init_empty(&s);
    int obj = scene_add_armature(&s, v3(0, 0, 0));
    Armature* ra = obj >= 0 ? object_armature(&s, &s.objects[obj]) : NULL;
    if (ra) {
        armature_free(ra);
        rta_studio_build(ra, &sk, RTA_HAND_NOT_SKINNED, false);
        int how = -1;
        bool mapped = rtjob_map_armature(&s, obj, &how);
        int miss = ra->charmap ? charmap_missing_main(ra->charmap, NULL, 0) : -1;
        bool hat = false;
        for (int r = CR_NONE + 1; ra->charmap && r < CR_COUNT; r++)
            hat = hat || strncmp(ra->charmap->roles[r].bone, "Chapeu", 6) == 0 || strncmp(ra->charmap->roles[r].bone, "Manga", 5) == 0 ||
                  strncmp(ra->charmap->roles[r].bone, "Hair", 4) == 0;
        CHECK(mapped && miss == 0 && !hat && am_role_is(ra, ra->charmap, CR_HAND_L, "HandHeel.L") && am_role_is(ra, ra->charmap, CR_INDEX1_R, "Finger2b.R"),
              "janela Retarget no rig de estúdio: %d principais faltando, chapéu %s, mão %s", miss, hat ? "TOMADO" : "fora",
              ra->charmap ? ra->charmap->roles[CR_HAND_L].bone : "-");
    }
    scene_clear(&s);
}

static void test_rt_autorigs_all(void) {
    bool was = posemotion_enabled();
    posemotion_set_enabled(true);
    test_rta_conventions();
    test_rta_studio();
    posemotion_set_enabled(was);
}

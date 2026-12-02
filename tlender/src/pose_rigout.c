// The output of the pose tools on a control rig (pose_rigout.h, plan item AM6).
#include "pose_rigout.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "autorig.h"
#include "i18n.h"
#include "pose_ref.h"
#include "rig.h"
#include "rig_systems.h"

static bool internal_bone(const char* name) { return strncmp(name, "DEF-", 4) == 0 || strncmp(name, "MCH-", 4) == 0 || strncmp(name, "ORG-", 4) == 0; }

// The rig system of a mapped armature: what the analyzer kept as the map's convention, else from the marker bones.
static int system_of(const Armature* a, const CharMap* m) {
    int sys = m ? rigsys_from_code(m->convention) : RIGSYS_NONE;
    if (sys == RIGSYS_NONE && m && strcmp(m->convention, "tlender") == 0) sys = RIGSYS_TLENDER;
    return sys != RIGSYS_NONE ? sys : rigsys_detect(a);
}

bool poserig_is_control_rig(const Armature* a, const CharMap* m) {
    if (!a) return false;
    // a rig without a map yet (just generated, the meta-rig deleted: issue 132): only its constraints tell
    for (int r = CR_NONE + 1; m && r < CR_COUNT; r++)
        if (m->roles[r].bone[0] && m->roles[r].control[0] && strcmp(m->roles[r].bone, m->roles[r].control) != 0) return true;
    for (int b = 0; b < a->bone_count; b++)
        if (a->bones[b].con_count > 0) return true;
    return false;
}

// --- A rig of its own (no rig system known): what its constraints say --------------------------------------------------------
// The target bone (in the same armature) of the bone's first enabled constraint of one of the types, -1.
static int con_target(const Armature* a, int bone, const int* types, int ntypes, int* con) {
    const Bone* b = &a->bones[bone];
    for (int k = 0; k < b->con_count; k++) {
        const BoneConstraint* c = &b->cons[k];
        bool type = false;
        for (int t = 0; t < ntypes; t++) type = type || c->type == types[t];
        if (!type || !c->enabled || c->influence < 0.5f || c->target_obj[0] || !c->target[0]) continue;
        int t = armature_find_bone(a, c->target);
        if (t >= 0 && t != bone) {
            if (con) *con = k;
            return t;
        }
    }
    return -1;
}

static bool is_ancestor(const Armature* a, int anc, int b) {
    for (int p = a->bones[b].parent, guard = 0; p >= 0 && guard < a->bone_count; p = a->bones[p].parent, guard++)
        if (p == anc) return true;
    return false;
}

// The control an animator moves to move a target bone: the bone itself, or the one above it that carries it (a foot
// roll's chain under its IK foot control), up to the bone that the hips hang from (the rig's root does not count).
static int carrier_of(const Armature* a, const CharMap* m, int target) {
    int hips = charmap_bone(a, m, CR_HIPS), top = target;
    for (int p = a->bones[target].parent, guard = 0; p >= 0 && guard < a->bone_count; p = a->bones[p].parent, guard++) {
        if (hips >= 0 && (p == hips || is_ancestor(a, p, hips))) break;
        if (charmap_role_of_bone(m, a->bones[p].name) != CR_NONE) break;
        top = p;
    }
    return top;
}

static int body_of(const PoseRig* r, const Armature* a, const CharMap* m);

static const int COPY_TYPES[2] = { CON_COPY_TRANSFORMS, CON_COPY_ROTATION };
static const int IK_TYPE[1] = { CON_IK };

// The IK constraint of a limb's bone toward a bone of the rig (target: that bone), NULL.
static const BoneConstraint* limb_ik(const Armature* a, int bone, int* target) {
    int k = -1, t = bone >= 0 ? con_target(a, bone, IK_TYPE, 1, &k) : -1;
    if (t < 0 && bone >= 0) {
        // the bone copies a bone of a parallel IK chain (an IK/FK rig's IKArm.L.001): the IK is on that one
        int c = con_target(a, bone, COPY_TYPES, 2, NULL);
        if (c >= 0) {
            t = con_target(a, c, IK_TYPE, 1, &k);
            bone = c;
        }
    }
    if (target) *target = t;
    return t >= 0 ? &a->bones[bone].cons[k] : NULL;
}

// A constraint moves the bone now: enabled, with influence (a driver may have turned it off), and not a Limit.
static bool bone_follows(const Bone* b) {
    for (int k = 0; k < b->con_count; k++) {
        const BoneConstraint* c = &b->cons[k];
        if (!c->enabled || c->influence < 1e-3f) continue;
        if (c->type == CON_LIMIT_LOCATION || c->type == CON_LIMIT_ROTATION || c->type == CON_LIMIT_SCALE || c->type == CON_LIMIT_DISTANCE) continue;
        return true;
    }
    return false;
}

// Every constraint that moves the bone copies another bone's rotation (or transforms) on top of the bone's own (Copy
// Rotation Add / Offset / Before / After, not Replace): its own channels still turn it. A finger of a rig of its own
// (the user's Policial Suzana: the middle joint adds a curl control's rotation, the tip adds the middle joint's).
static bool keeps_own_rotation(const Bone* b) {
    bool any = false;
    for (int k = 0; k < b->con_count; k++) {
        const BoneConstraint* c = &b->cons[k];
        if (!c->enabled || c->influence < 1e-3f) continue;
        if (c->type == CON_LIMIT_LOCATION || c->type == CON_LIMIT_ROTATION || c->type == CON_LIMIT_SCALE || c->type == CON_LIMIT_DISTANCE) continue;
        if ((c->type == CON_COPY_ROTATION || c->type == CON_COPY_TRANSFORMS) && c->mix != 0 && c->target[0]) {
            any = true;
            continue;
        }
        return false;
    }
    return any;
}

int poserig_control(const Armature* a, const CharMap* m, int role) {
    int b = charmap_bone(a, m, role), c = charmap_control(a, m, role);
    if (b < 0) return -1;
    // a rig of its own whose bone adds another bone's rotation to its own: the bone itself (placed through its constraints,
    // place_bone). Its target is a control higher up (a curl control that is the parent of the whole finger): posing the
    // joint by that control turned the whole finger and the tip added it twice more (the tip bent ~100 degrees where the
    // mocap bent 13)
    if ((c < 0 || c == b) && system_of(a, m) == RIGSYS_NONE && !internal_bone(a->bones[b].name) && keeps_own_rotation(&a->bones[b])) return b;
    // a rig of its own switched to FK by its own switch (driven_switch): its bone's constraints are off, it is the control
    if (a->bones[b].con_count > 0 && !internal_bone(a->bones[b].name) && !bone_follows(&a->bones[b])) return b;
    if (c >= 0 && c != b) return c;
    // the rig's naming: "DEF-spine.001" is posed by "spine_fk.001", "DEF-neck" by "neck", "DEF-shoulder.L" by "shoulder.L"
    const char* name = a->bones[b].name;
    if (internal_bone(name)) {
        const char* base = name + 4;
        const char* dot = strchr(base, '.');
        char cand[TL_BONE_NAME_LEN];
        if (dot) snprintf(cand, sizeof cand, "%.*s_fk%s", (int)(dot - base), base, dot);
        else snprintf(cand, sizeof cand, "%s_fk", base);
        int k = armature_find_bone(a, cand);
        if (k < 0) k = armature_find_bone(a, base);
        if (k >= 0 && k != b && !internal_bone(a->bones[k].name)) return k;
        // by what the bone is: Rigify calls its neck and head controls "neck" and "head" whatever the bones' names
        const char* by_role = role == CR_HEAD ? "head" : role == CR_NECK1 ? "neck" : NULL;
        k = by_role ? armature_find_bone(a, by_role) : -1;
        if (k >= 0 && k != b) return k;
        return -1; // an inner bone of a control rig with no control: the animator does not pose it, neither does the tool
    }
    int sys = system_of(a, m);
    if (a->bones[b].con_count == 0) {
        // Auto-Rig Pro's deforming bone with no constraint under its control (shoulder.l under c_shoulder.l): the control,
        // which also carries the arm; turning the bone itself moved nothing else and got no key
        if (sys == RIGSYS_ARP || sys == RIGSYS_ADVSKEL) {
            int k = rigsys_fk_control(a, sys, b);
            if (k >= 0 && k != b && is_ancestor(a, k, b)) return k;
        }
        return b;
    }
    // a bone that constraints drive: the control its rig system names, or the one its constraints lead to
    int k = rigsys_fk_control(a, sys, b);
    if (k >= 0 && k != b) return k;
    // a rig of its own: the bone copies itself from a bone of the rig (a hand from its IK hand, a spine from a spine
    // control): what carries that bone
    int t = con_target(a, b, COPY_TYPES, 2, NULL);
    return t >= 0 ? carrier_of(a, m, t) : -1;
}

// A role's bone that a constraint aims at a bone of the rig (Damped Track, Track To, Locked Track, Stretch To) and that
// nothing else poses: it is posed by moving what it aims at (a studio rig's clavicle, tracking the shoulder control the arm
// hangs from: the control goes where the solved clavicle points). -1: none.
static const int AIM_TYPES[4] = { CON_DAMPED_TRACK, CON_TRACK_TO, CON_LOCKED_TRACK, CON_STRETCH_TO };
static int aim_target(const Armature* a, const CharMap* m, int role) {
    int b = charmap_bone(a, m, role);
    if (b < 0 || internal_bone(a->bones[b].name)) return -1;
    int t = con_target(a, b, AIM_TYPES, 4, NULL);
    return t >= 0 && !is_ancestor(a, b, t) && charmap_role_of_bone(m, a->bones[t].name) == CR_NONE ? t : -1;
}

// A joint whose bone the rig's own IK places (a thigh, a shin, an upper arm, a forearm of a rig of its own): not
// locked in the tree, its IK is followed (follow_own_ik).
static bool own_ik_joint(const Armature* a, const CharMap* m, int role) {
    int k = role >= CR_SIDE_FIRST ? (role - CR_SIDE_FIRST) % CR_SIDE_COUNT : -1, base = role - k;
    if (k != 1 && k != 2 && k != 19 && k != 20) return false;
    int mid = charmap_bone(a, m, base + (k <= 2 ? 2 : 20));
    return limb_ik(a, mid, NULL) != NULL;
}

// The auto-rig's module a bone belongs to, filled; false when the rig is not a generated one or the bone has none.
static bool module_of(const Armature* a, int bone, RigModuleInfo* out) {
    if (!a->autorig_rig || bone < 0) return false;
    int id = autorig_bone_module(a, bone);
    if (id < 0) return false;
    static RigModuleInfo mods[128];
    int n = autorig_modules(a, mods, 128);
    for (int i = 0; i < n; i++)
        if (mods[i].id == id) {
            *out = mods[i];
            return true;
        }
    return false;
}

int poserig_body_control(const Armature* a, const CharMap* m) {
    RigModuleInfo mod;
    int c = charmap_control(a, m, CR_HIPS);
    if (module_of(a, c, &mod) && mod.type == RMOD_SPINE && mod.holder >= 0) return mod.holder;
    int t = armature_find_bone(a, "torso");
    if (t >= 0 && !internal_bone(a->bones[t].name)) return t;
    return rigsys_body_control(a, system_of(a, m));
}

// The rig's IK/FK property of what a role belongs to: its index in Scene.rig.props (-1: none), and for the auto-rig
// the module. A generated rig keeps it on the module's holder; other rigs (Rigify) on a bone named after the limb
// ("upper_arm_parent.L" for the control "upper_arm_fk.L").
static const int LIMB_FIRST[4] = { CR_UPPER_ARM_L, CR_UPPER_ARM_R, CR_THIGH_L, CR_THIGH_R };

static int limb_of_role(int role) {
    for (int l = 0; l < 4; l++)
        if (LIMB_FIRST[l] == role) return l;
    return -1;
}

// The values of the IK/FK property of the last ikfk_prop (FK 1 and IK 0 unless the rig system says otherwise).
static float g_fk_value = 1.0f, g_ik_value = 0.0f;

static bool prop_in_ik(const Scene* s, int p) {
    float v = s->rig.props[p].value;
    return fabsf(v - g_ik_value) < fabsf(v - g_fk_value);
}

// A rig of its own whose limb has an IK/FK switch of its own: a property (on a settings bone) that a driver reads to set
// the influence of a constraint of the limb's bones (D1GQ's "Ik/Fk Left Arm" on "Right.Arm (Settings Panel)" drives the
// IK of bip_upperArm_L / bip_lowerArm_L, the hand's Copy Transforms and the Stretch To above the arm). Its FK value is the
// one that turns the influence off (the driver's curve read at 0 and at 1). -1: none.
// A property that switches a SPACE, not IK / FK: "IK Parent | HandHeel.L", "Clavicle Parent", "pole_parent", "follow",
// "space" (the influence of the Child Of constraints between two parents: the studio rig's hand and pole between the
// shoulder control and the body control). Taken for a switch, going "to FK" moved the hand to the other parent and the
// arms of a rig with only IK broke (2,6 m off).
static bool space_word(const char* name) {
    static const char* const W[] = { "parent", "space", "follow", "pai", "espaço", "espaco" };
    for (size_t w = 0; w < sizeof W / sizeof W[0]; w++) {
        size_t n = strlen(W[w]);
        for (const char* c = name; *c; c++) {
            size_t k = 0;
            while (k < n && c[k] && (c[k] | 32) == (W[w][k] | 32)) k++;
            if (k == n) return true;
        }
    }
    return false;
}

static int driven_switch(const Scene* s, int object, const Armature* a, const CharMap* m, int limb) {
    bool arm = limb < 2, right = limb & 1;
    int bones[4] = { charmap_bone(a, m, LIMB_FIRST[limb]), charmap_bone(a, m, arm ? (right ? CR_FOREARM_R : CR_FOREARM_L) : (right ? CR_SHIN_R : CR_SHIN_L)),
                     charmap_bone(a, m, arm ? (right ? CR_HAND_R : CR_HAND_L) : (right ? CR_FOOT_R : CR_FOOT_L)), -1 };
    for (int d = 0; d < s->rig.driver_count; d++) {
        const Driver* dr = &s->rig.drivers[d];
        if (dr->object != object || !dr->enabled || dr->var_count < 1 || strncmp(dr->prop, "con", 3) != 0) continue;
        bool mine = false;
        for (int k = 0; k < 3 && !mine; k++) mine = bones[k] >= 0 && strcmp(dr->bone, a->bones[bones[k]].name) == 0;
        if (!mine) continue;
        const DriverTarget* t = &dr->vars[0].t[0];
        if (!t->prop[0] || (t->object >= 0 && t->object != object)) continue;
        int p = rig_prop_find(s, object, t->bone, t->prop);
        if (p < 0 || space_word(t->prop)) continue;
        // a driver on a Child Of / Armature constraint switches the bone's parent (a space), not IK / FK
        int ci = atoi(dr->prop + 3), db = armature_find_bone(a, dr->bone);
        if (db >= 0 && ci >= 0 && ci < a->bones[db].con_count &&
            (a->bones[db].cons[ci].type == CON_CHILD_OF || a->bones[db].cons[ci].type == CON_ARMATURE))
            continue;
        // which value of the switch turns the constraint off: the driver's curve at 0 and at 1 (no curve: the value)
        float y0 = 0.0f, y1 = 1.0f;
        if (dr->use_curve && dr->curve.count > 0) y0 = fcurve_eval(&dr->curve, 0.0f), y1 = fcurve_eval(&dr->curve, 1.0f);
        if (fabsf(y0 - y1) < 1e-3f) continue;
        g_fk_value = y0 < y1 ? 0.0f : 1.0f, g_ik_value = 1.0f - g_fk_value;
        return p;
    }
    return -1;
}

// --- "Configurar rig": names, codes ------------------------------------------------------------------------------------------
static const char* const LIMB_MODE_NAME[PRL_COUNT] = { N_("Automático"), N_("FK"), N_("IK") };
const char* poserig_limb_mode_name(int mode) { return mode >= 0 && mode < PRL_COUNT ? LIMB_MODE_NAME[mode] : LIMB_MODE_NAME[0]; }
static const char* const LIMB_NAME[POSERIG_LIMBS] = { N_("Braço esquerdo"), N_("Braço direito"), N_("Perna esquerda"), N_("Perna direita") };
static const char* const LIMB_CODE[POSERIG_LIMBS] = { "arm_l", "arm_r", "leg_l", "leg_r" };
const char* poserig_limb_name(int limb) { return limb >= 0 && limb < POSERIG_LIMBS ? LIMB_NAME[limb] : ""; }
const char* poserig_limb_code(int limb) { return limb >= 0 && limb < POSERIG_LIMBS ? LIMB_CODE[limb] : ""; }
int poserig_limb_from_code(const char* code) {
    for (int l = 0; code && l < POSERIG_LIMBS; l++)
        if (strcmp(code, LIMB_CODE[l]) == 0) return l;
    return -1;
}

void poserig_setup_init(PoseRigSetup* st) {
    memset(st, 0, sizeof *st);
    for (int l = 0; l < POSERIG_LIMBS; l++) st->limb[l].switch_fk = 1.0f, st->limb[l].switch_ik = 0.0f;
}

bool poserig_setup_is_default(const PoseRigSetup* st) {
    if (!st) return true;
    if (st->body[0]) return false;
    for (int l = 0; l < POSERIG_LIMBS; l++) {
        const PoseRigLimb* k = &st->limb[l];
        if (k->mode != PRL_AUTO || k->ik[0] || k->pole[0] || k->switch_prop[0]) return false;
    }
    return true;
}

// A property named as an IK/FK switch on the limb's side: "ik" and "fk" in its name (any case), and the side and the limb
// in its name or its bone's ("Ik/Fk Left Arm", "arm_ikfk.L", "IK_FK" on "thigh_parent.R"...). Its FK value: 1 unless the
// name puts FK first ("FK_IK", "fkik": then FK is 0 and IK its maximum).
static bool ci_has(const char* s, const char* w) {
    size_t n = strlen(w);
    for (; *s; s++) {
        size_t k = 0;
        while (k < n && s[k] && (s[k] | 32) == (w[k] | 32)) k++;
        if (k == n) return true;
    }
    return false;
}
static int side_of_text(const char* t) {
    size_t n = strlen(t);
    if (ci_has(t, "left") || ci_has(t, "esq") || ci_has(t, "_l_") || ci_has(t, " l ")) return 0;
    if (ci_has(t, "right") || ci_has(t, "dir") || ci_has(t, "_r_") || ci_has(t, " r ")) return 1;
    if (n >= 2 && (t[n - 2] == '.' || t[n - 2] == '_' || t[n - 2] == ' ' || t[n - 2] == '-')) {
        if ((t[n - 1] | 32) == 'l') return 0;
        if ((t[n - 1] | 32) == 'r') return 1;
    }
    if (n >= 2 && (t[1] == '_' || t[1] == '.') && ((t[0] | 32) == 'l' || (t[0] | 32) == 'r')) return (t[0] | 32) == 'r';
    return -1;
}
static int limb_kind_of_text(const char* t) { // 0 arm, 1 leg, -1 neither
    if (ci_has(t, "arm") || ci_has(t, "hand") || ci_has(t, "braç") || ci_has(t, "mão") || ci_has(t, "elbow") || ci_has(t, "wrist")) return 0;
    if (ci_has(t, "leg") || ci_has(t, "foot") || ci_has(t, "perna") || ci_has(t, "pé") || ci_has(t, "knee") || ci_has(t, "thigh")) return 1;
    return -1;
}
static int named_switch(const Scene* s, int object, int limb, float* fk, float* ik) {
    int want_side = limb & 1, want_kind = limb >= 2;
    for (int i = 0; i < s->rig.prop_count; i++) {
        const CustomProp* p = &s->rig.props[i];
        if (p->object != object || p->group[0] || !ci_has(p->name, "ik") || !ci_has(p->name, "fk") || space_word(p->name)) continue;
        int side = side_of_text(p->name), kind = limb_kind_of_text(p->name);
        if (side < 0) side = side_of_text(p->bone);
        if (kind < 0) kind = limb_kind_of_text(p->bone);
        if (side != want_side || kind != want_kind) continue;
        const char* i_ = NULL;
        const char* f_ = NULL;
        for (const char* c = p->name; *c && (!i_ || !f_); c++) {
            if (!i_ && (c[0] | 32) == 'i' && (c[1] | 32) == 'k') i_ = c;
            if (!f_ && (c[0] | 32) == 'f' && (c[1] | 32) == 'k') f_ = c;
        }
        bool fk_first = f_ && i_ && f_ < i_;
        float hi = p->max > p->min ? p->max : 1.0f;
        *fk = fk_first ? 0.0f : 1.0f, *ik = fk_first ? hi : 0.0f;
        return i;
    }
    return -1;
}

static int ikfk_prop(const Scene* s, int object, const Armature* a, const CharMap* m, const PoseRigSetup* st, int role, RigModuleInfo* mod, bool* has_mod) {
    int c = charmap_control(a, m, role);
    g_fk_value = 1.0f, g_ik_value = 0.0f;
    *has_mod = module_of(a, c, mod);
    int limb0 = limb_of_role(role);
    if (st && limb0 >= 0 && st->limb[limb0].switch_prop[0]) { // "Configurar rig": the switch the user named
        const PoseRigLimb* k = &st->limb[limb0];
        g_fk_value = k->switch_fk, g_ik_value = k->switch_ik;
        return rig_prop_find(s, object, k->switch_bone, k->switch_prop);
    }
    if (*has_mod) return mod->holder >= 0 ? rig_prop_find(s, object, a->bones[mod->holder].name, "IK_FK") : -1;
    // the rig system's switch (Auto-Rig Pro's "ik_fk_switch" on the hand and foot IK controls...)
    RigLimbSwitch sw;
    int limb = limb_of_role(role);
    if (limb >= 0 && rigsys_limb_switch(a, system_of(a, m), limb, &sw)) {
        int p = rig_prop_find(s, object, sw.bone, sw.prop);
        if (p >= 0) {
            g_fk_value = sw.fk, g_ik_value = sw.ik;
            return p;
        }
    }
    if (limb >= 0) {
        int p = driven_switch(s, object, a, m, limb);
        if (p >= 0) return p;
        g_fk_value = 1.0f, g_ik_value = 0.0f;
    }
    if (c >= 0) {
        const char* name = a->bones[c].name;
        const char* fk = strstr(name, "_fk");
        if (fk) {
            size_t stem = (size_t)(fk - name);
            const char* suffix = fk + 3;
            size_t sl = strlen(suffix);
            for (int i = 0; i < s->rig.prop_count; i++) {
                const CustomProp* p = &s->rig.props[i];
                if (p->object != object || strcmp(p->name, "IK_FK") != 0) continue;
                size_t bl = strlen(p->bone);
                if (bl >= stem + sl && strncmp(p->bone, name, stem) == 0 && strcmp(p->bone + bl - sl, suffix) == 0) return i;
            }
        }
    }
    // a rig of its own: a property named as the limb's switch (only with "Configurar rig", where the user sees it)
    if (limb >= 0 && st) {
        float fk = 1.0f, ik = 0.0f;
        int p = named_switch(s, object, limb, &fk, &ik);
        if (p >= 0) {
            g_fk_value = fk, g_ik_value = ik;
            return p;
        }
    }
    return -1;
}

// The auto-rig's spine held on its curve (IK_FK 0): its FK controls do nothing.
static bool spine_on_curve(const Scene* s, int object, const Armature* a, const CharMap* m) {
    RigModuleInfo mod;
    bool has;
    int p = ikfk_prop(s, object, a, m, NULL, CR_HIPS, &mod, &has);
    return has && mod.type == RMOD_SPINE && p >= 0 && prop_in_ik(s, p);
}

void poserig_init(PoseRig* r, Scene* s, int object) {
    memset(r, 0, sizeof *r);
    r->scene = s;
    r->object = object;
    r->opt.respect_ik = true;
}

void poserig_begin(PoseRig* r) {
    const Scene* s = r->scene;
    r->prop_count = 0;
    for (int i = 0; i < s->rig.prop_count && r->prop_count < TL_POSERIG_PROPS; i++) {
        if (s->rig.props[i].object != r->object) continue;
        r->prop_index[r->prop_count] = i;
        r->prop_value[r->prop_count++] = s->rig.props[i].value;
    }
}

static void restore_props(PoseRig* r) {
    Scene* s = r->scene;
    for (int k = 0; k < r->prop_count; k++)
        if (r->prop_index[k] < s->rig.prop_count) s->rig.props[r->prop_index[k]].value = r->prop_value[k];
}

void poserig_evaluate(PoseRig* r, Armature* a) {
    (void)a;
    scene_update_world(r->scene);
}

void poserig_cancel(PoseRig* r) {
    restore_props(r);
    scene_update_world(r->scene);
}

int poserig_changed_props(const PoseRig* r, int* out, int cap) {
    const Scene* s = r->scene;
    int n = 0;
    for (int k = 0; k < r->prop_count; k++) {
        int i = r->prop_index[k];
        if (i >= s->rig.prop_count || s->rig.props[i].value == r->prop_value[k]) continue;
        if (n < cap) out[n] = i;
        n++;
    }
    return n;
}

void poserig_lock_tree(PoseRig* r, Armature* a, const CharMap* m, CharIk* ik) {
    bool curve = spine_on_curve(r->scene, r->object, a, m);
    int body = body_of(r, a, m);
    r->locked = 0;
    for (int i = 0; i < ik->n; i++) {
        int role = ik->role[i];
        bool lock = poserig_control(a, m, role) < 0 && !own_ik_joint(a, m, role) && aim_target(a, m, role) < 0;
        if (ik->joints[i].parent < 0) lock = lock && body < 0; // the hips: through the control that carries the body
        else if (curve && role >= CR_SPINE1 && role <= CR_CHEST) lock = true;
        if (lock && !ik->joints[i].locked) {
            ik->joints[i].locked = true;
            r->locked++;
        }
    }
}

static int bone_depth(const Armature* a, int bone) {
    int d = 0;
    for (int p = a->bones[bone].parent; p >= 0 && d < a->bone_count; p = a->bones[p].parent) d++;
    return d;
}

// The control turns to where its skeleton bone's solved orientation puts it: the two turn together from the rest
// pose, so control = (target * skeleton_rest^-1) * control_rest. Only its rotation channel changes.
static void set_control(Armature* a, int ctrl, int skel, const double target[4]) {
    float q[4] = { (float)target[0], (float)target[1], (float)target[2], (float)target[3] };
    float srest[4], crest[4], inv[4], delta[4], want[4];
    charpose_bone_rotation(&a->bones[skel], true, srest);
    charpose_bone_rotation(&a->bones[ctrl], true, crest);
    quat_conjugate(srest, inv);
    quat_mul(q, inv, delta);
    quat_mul(delta, crest, want);
    quat_normalize(want);
    Bone* b = &a->bones[ctrl];
    vec3 loc, scale, old_loc = b->loc, old_scale = b->scale;
    mat4 rot;
    mat4_decompose(b->pose, &loc, &rot, &scale);
    armature_set_pose_matrix(a, ctrl, mat4_mul(mat4_translate(loc), mat4_mul(mat4_from_quat(want), mat4_scale(scale))));
    b->loc = old_loc;
    b->scale = old_scale;
}

// The control turns by what its skeleton bone still has to turn to reach the solved orientation (armature space).
static void turn_control(Armature* a, int ctrl, int skel, const double target[4]) {
    float q[4] = { (float)target[0], (float)target[1], (float)target[2], (float)target[3] };
    float cur[4], inv[4], delta[4], cw[4], want[4];
    charpose_bone_rotation(&a->bones[skel], false, cur);
    quat_conjugate(cur, inv);
    quat_mul(q, inv, delta);
    charpose_bone_rotation(&a->bones[ctrl], false, cw);
    quat_mul(delta, cw, want);
    quat_normalize(want);
    Bone* b = &a->bones[ctrl];
    vec3 loc, scale, old_loc = b->loc, old_scale = b->scale;
    mat4 rot;
    mat4_decompose(b->pose, &loc, &rot, &scale);
    armature_set_pose_matrix(a, ctrl, mat4_mul(mat4_translate(loc), mat4_mul(mat4_from_quat(want), mat4_scale(scale))));
    b->loc = old_loc;
    b->scale = old_scale;
}

// The control moves by delta (armature space); only its location channel changes.
static void move_control(Armature* a, int ctrl, vec3 delta) {
    Bone* b = &a->bones[ctrl];
    vec3 scale = b->scale;
    float quat[4];
    memcpy(quat, b->quat, sizeof quat);
    armature_set_pose_matrix(a, ctrl, mat4_mul(mat4_translate(delta), b->pose));
    b->scale = scale;
    memcpy(b->quat, quat, sizeof quat);
}

// Where a limb's pole goes: in front of the solved elbow / knee (mid), on the side it bends to, `dist` from it. An
// almost straight limb has no side: there the pole keeps the side of `fallback` (where the rig's own follow puts it),
// and between the two it turns over smoothly with the bend. A hard switch at one bend made the pole jump across the
// limb between two frames (Foxy: 308 mm from frame 1 to 2, the knee 28 degrees off on frame 1). Full bend side from about
// 7 degrees of bend, the fallback's under about 1 degree.
static vec3 pole_place(vec3 top, vec3 mid, vec3 end, vec3 fallback, float dist) {
    vec3 line = v3_sub(end, top);
    float len2 = v3_dot(line, line), reach = v3_len(v3_sub(mid, top)) + v3_len(v3_sub(end, mid));
    if (len2 < 1e-12f || reach < 1e-6f) return fallback;
    vec3 axis = v3_scale(line, 1.0f / sqrtf(len2));
    vec3 out = v3_sub(v3_sub(mid, top), v3_scale(axis, v3_dot(v3_sub(mid, top), axis)));
    vec3 back = v3_sub(v3_sub(fallback, top), v3_scale(axis, v3_dot(v3_sub(fallback, top), axis)));
    float w = (v3_len(out) / reach - 0.005f) / 0.025f;
    w = w < 0.0f ? 0.0f : w > 1.0f ? 1.0f : w;
    vec3 dir = v3_len(back) > 1e-7f ? v3_scale(v3_norm(back), 1.0f - w) : v3(0, 0, 0);
    if (v3_len(out) > 1e-9f) dir = v3_add(dir, v3_scale(v3_norm(out), w));
    if (v3_len(dir) < 1e-6f) return fallback;
    return v3_add(mid, v3_scale(v3_norm(dir), dist));
}

// --- A limb in IK: its IK control to the solved hand / foot, its pole to the solved elbow / knee ------------------------------
static void place_bone(Scene* s, Armature* a, int bone, mat4 want);

// A control moved by delta (armature space), also when constraints move it (Auto-Rig Pro's pole and IK hand are a Child Of
// the root master: their channels alone put them where the body is not)
static void move_ctrl(Scene* s, Armature* a, int ctrl, vec3 delta) {
    Bone* b = &a->bones[ctrl];
    if (!s || !bone_follows(b)) {
        move_control(a, ctrl, delta);
        return;
    }
    place_bone(s, a, ctrl, mat4_mul(mat4_translate(delta), b->pose)); // its orientation as the rig shows it now
}
static int limb_end_role(int limb) { return limb < 2 ? (limb & 1 ? CR_HAND_R : CR_HAND_L) : (limb & 1 ? CR_FOOT_R : CR_FOOT_L); }
static int limb_mid_role(int limb) { return limb < 2 ? (limb & 1 ? CR_FOREARM_R : CR_FOREARM_L) : (limb & 1 ? CR_SHIN_R : CR_SHIN_L); }

static int named_bone(const Armature* a, const char* name) { return name && name[0] ? armature_find_bone(a, name) : -1; }

// The control that carries the body: the one the user named ("Configurar rig"), else the rig's.
static int body_of(const PoseRig* r, const Armature* a, const CharMap* m) {
    int b = r && r->setup ? named_bone(a, r->setup->body) : -1;
    return b >= 0 ? b : poserig_body_control(a, m);
}

// The bone an animator moves to move the IK target of a rig of its own: the target itself when it is the hand / foot (a
// studio rig's arm IK aims at the hand bone, which the fingers hang from), else what carries it (the foot control above a
// foot roll's chain).
static int own_handle(const Armature* a, const CharMap* m, int limb) {
    int target = -1;
    const BoneConstraint* con = limb_ik(a, charmap_bone(a, m, limb_mid_role(limb)), &target);
    if (!con || target < 0) return -1;
    if (charmap_role_of_bone(m, a->bones[target].name) != CR_NONE) return target;
    return carrier_of(a, m, target);
}

// The pole of a rig of its own (its shin / forearm's IK); -1: none.
static int own_pole(const Armature* a, const CharMap* m, int limb) {
    int target = -1;
    const BoneConstraint* con = limb_ik(a, charmap_bone(a, m, limb_mid_role(limb)), &target);
    return con && con->pole[0] ? armature_find_bone(a, con->pole) : -1;
}

int poserig_limb_ik_control(const Scene* s, int object, const PoseRigSetup* st, int limb) {
    if (!s || object < 0 || object >= s->object_count || limb < 0 || limb >= POSERIG_LIMBS) return -1;
    const Armature* a = object_armature_c(s, &s->objects[object]);
    const CharMap* m = a ? a->charmap : NULL;
    if (!a) return -1;
    int b = st ? named_bone(a, st->limb[limb].ik) : -1;
    if (b >= 0) return b;
    RigModuleInfo mod; // the auto-rig: its module's IK control
    if (m && module_of(a, charmap_control(a, m, LIMB_FIRST[limb]), &mod) && mod.ik_ctrl >= 0) return mod.ik_ctrl;
    b = rigsys_ik_control(a, system_of(a, m), limb);
    return b >= 0 ? b : m ? own_handle(a, m, limb) : -1;
}

int poserig_limb_pole(const Scene* s, int object, const PoseRigSetup* st, int limb) {
    if (!s || object < 0 || object >= s->object_count || limb < 0 || limb >= POSERIG_LIMBS) return -1;
    const Armature* a = object_armature_c(s, &s->objects[object]);
    const CharMap* m = a ? a->charmap : NULL;
    if (!a) return -1;
    int b = st ? named_bone(a, st->limb[limb].pole) : -1;
    if (b >= 0) return b;
    RigModuleInfo mod;
    if (m && module_of(a, charmap_control(a, m, LIMB_FIRST[limb]), &mod) && mod.pole >= 0) return mod.pole;
    b = rigsys_pole_control(a, system_of(a, m), limb);
    return b >= 0 ? b : m ? own_pole(a, m, limb) : -1;
}

int poserig_limb_switch(const Scene* s, int object, const PoseRigSetup* st, int limb, float* fk, float* ik) {
    if (!s || object < 0 || object >= s->object_count || limb < 0 || limb >= POSERIG_LIMBS) return -1;
    const Armature* a = object_armature_c(s, &s->objects[object]);
    const CharMap* m = a ? a->charmap : NULL;
    if (!a || !m || charmap_bone(a, m, LIMB_FIRST[limb]) < 0) return -1;
    RigModuleInfo mod;
    bool has;
    static const PoseRigSetup none; // a named switch is looked for too (named_switch)
    int p = ikfk_prop(s, object, a, m, st ? st : &none, LIMB_FIRST[limb], &mod, &has);
    if (fk) *fk = g_fk_value;
    if (ik) *ik = g_ik_value;
    return p;
}

// A bone's pose (armature space) set through its channels, also when constraints move it (a Child Of between spaces): the
// channels are corrected by what the rig evaluates, a step or two (a constraint that multiplies the pose from the left is
// undone in one).
static void place_bone(Scene* s, Armature* a, int bone, mat4 want) {
    Bone* b = &a->bones[bone];
    vec3 scale = b->scale;
    armature_set_pose_matrix(a, bone, want);
    b->scale = scale;
    if (!bone_follows(b)) return;
    for (int it = 0; it < 2; it++) {
        scene_update_world(s);
        mat4 now = b->pose, inv;
        vec3 d = v3_sub(bone_pose_head(b), v3(want.m[12], want.m[13], want.m[14]));
        float rot = 0.0f;
        for (int k = 0; k < 3; k++) rot += fabsf(now.m[k] - want.m[k]) + fabsf(now.m[4 + k] - want.m[4 + k]) + fabsf(now.m[8 + k] - want.m[8 + k]);
        if (v3_len(d) < 1e-5f && rot < 1e-4f) return;
        if (!mat4_inverse(now, &inv)) return;
        mat4 local = mat4_mul(mat4_translate(b->loc), mat4_mul(mat4_from_quat(b->quat), mat4_scale(b->scale)));
        mat4 chan = armature_local_to_pose(a, bone, local);
        armature_set_pose_matrix(a, bone, mat4_mul(chan, mat4_mul(inv, want)));
        b->scale = scale;
    }
}

// A Copy Rotation / Copy Transforms toward a bone of the rig moves the bone now
static bool copies_bone(const Bone* b) {
    for (int k = 0; k < b->con_count; k++) {
        const BoneConstraint* c = &b->cons[k];
        if (c->enabled && c->influence > 1e-3f && c->target[0] && (c->type == CON_COPY_ROTATION || c->type == CON_COPY_TRANSFORMS))
            return true;
    }
    return false;
}

static float rot_gap(mat4 a, mat4 b) {
    float r = 0.0f;
    for (int k = 0; k < 3; k++) r += fabsf(a.m[k] - b.m[k]) + fabsf(a.m[4 + k] - b.m[4 + k]) + fabsf(a.m[8 + k] - b.m[8 + k]);
    return r;
}

int poserig_match_constrained(Scene* s, Armature* a, const unsigned char* which, const mat4* want) {
    int n = 0;
    for (int b = 0; b < a->bone_count; b++) n += which[b] && copies_bone(&a->bones[b]) ? 1 : 0;
    if (!n) return 0;
    // per bone: which side the constraint's rotation comes in (0: after the bone's own, as Copy Rotation's Add / After
    // in local space; 1: before it), switched when a pass made it worse; and the gap of the last pass
    unsigned char* side = calloc((size_t)a->bone_count, 1);
    float* gap = malloc(sizeof *gap * (size_t)a->bone_count);
    if (!side || !gap) {
        free(side), free(gap);
        return 0;
    }
    for (int b = 0; b < a->bone_count; b++) gap[b] = 1e30f;
    int fixed = 0;
    for (int it = 0; it < 6; it++) {
        scene_update_world(s);
        bool done = true;
        for (int b = 0; b < a->bone_count; b++) {
            Bone* bb = &a->bones[b];
            if (!which[b] || !copies_bone(bb)) continue;
            mat4 now = bb->pose, inv;
            float g = rot_gap(now, want[b]);
            if (g < 1e-4f || !mat4_inverse(now, &inv)) continue;
            done = false;
            if (it == 0) fixed++;
            if (g > gap[b] * 0.9f) side[b] ^= 1; // that side did not close the gap: the other one
            gap[b] = g;
            vec3 scale = bb->scale;
            mat4 local = mat4_mul(mat4_translate(bb->loc), mat4_mul(mat4_from_quat(bb->quat), mat4_scale(bb->scale)));
            mat4 chan = armature_local_to_pose(a, b, local);
            // now = chan with the constraint's turn on one side: the channels that give want with that same turn
            mat4 next = side[b] ? mat4_mul(chan, mat4_mul(inv, want[b])) : mat4_mul(want[b], mat4_mul(inv, chan));
            next.m[12] = chan.m[12], next.m[13] = chan.m[13], next.m[14] = chan.m[14]; // the turn only (the head stays)
            armature_set_pose_matrix(a, b, next);
            bb->scale = scale;
        }
        if (done) break;
    }
    scene_update_world(s);
    free(side), free(gap);
    return fixed;
}

static mat4 rigid_of(const Bone* b) {
    float q[4];
    charpose_bone_rotation(b, false, q);
    return mat4_mul(mat4_translate(bone_pose_head(b)), mat4_from_quat(q));
}

// The limb's IK control (handle) to where the solved hand / foot is, and turned as it: measured on the rig as it evaluates
// (what the hand / foot does when the control turns: carried by it, copying it, at the end of the IK chain it aims), not
// assumed from the rest. The bones between the control and the hand / foot it carries go back to rest first (a foot roll's
// chain, the foot's own channels: the foot turns by its control, and what hangs from the control with it, the toe). The
// handle turns about its own head first, then moves by what the hand / foot still misses.
static bool follow_handle(Scene* s, Armature* a, const CharIk* ik, int limb, int handle) {
    int je = ik->joint_of_role[limb_end_role(limb)];
    if (handle < 0 || je < 0) return false;
    int end = ik->bone[je];
    if (is_ancestor(a, handle, end))
        for (int b = end, guard = 0; b >= 0 && b != handle && guard < a->bone_count; b = a->bones[b].parent, guard++) {
            Bone* bb = &a->bones[b];
            if (!bb->connected) bb->loc = v3(0, 0, 0);
            bb->quat[0] = 1.0f, bb->quat[1] = bb->quat[2] = bb->quat[3] = 0.0f;
            bb->scale = v3(1, 1, 1);
        }
    const FbikJoint* fe = &ik->joints[je];
    float q[4] = { (float)fe->rot[0], (float)fe->rot[1], (float)fe->rot[2], (float)fe->rot[3] };
    vec3 want_pos = v3((float)fe->pos[0], (float)fe->pos[1], (float)fe->pos[2]);
    mat4 solved = mat4_mul(mat4_translate(want_pos), mat4_from_quat(q));
    for (int it = 0; it < 2; it++) {
        scene_update_world(s);
        const Bone* eb = &a->bones[end];
        Bone* hb = &a->bones[handle];
        mat4 inv;
        if (!mat4_inverse(rigid_of(eb), &inv)) return false;
        // the turn: the hand / foot's orientation solved, the handle kept where it is
        mat4 turned = mat4_mul(mat4_mul(solved, inv), hb->pose);
        vec3 head = bone_pose_head(hb);
        turned.m[12] = head.x, turned.m[13] = head.y, turned.m[14] = head.z;
        place_bone(s, a, handle, turned);
        // the place: the handle moves by what the hand / foot misses
        scene_update_world(s);
        vec3 miss = v3_sub(want_pos, bone_pose_head(&a->bones[end]));
        if (v3_len(miss) > 1e-6f) {
            mat4 moved = hb->pose;
            moved.m[12] += miss.x, moved.m[13] += miss.y, moved.m[14] += miss.z;
            place_bone(s, a, handle, moved);
        }
        scene_update_world(s);
        float cq[4];
        charpose_bone_rotation(&a->bones[end], false, cq);
        float d = fabsf(cq[0] * q[0] + cq[1] * q[1] + cq[2] * q[2] + cq[3] * q[3]);
        if (v3_len(v3_sub(want_pos, bone_pose_head(&a->bones[end]))) < 2e-4f && d > 0.99999f) break; // within 0.2 mm and 0.5 degrees
    }
    return true;
}

// The pole of a rig system's limb (Auto-Rig Pro, Rigify, AdvancedSkeleton), placed before the handle: it turns with the
// limb's top bone from where it is now (a rigid follow that does not flip when the limb is almost straight), and on a bent
// limb goes in front of the solved elbow / knee, on the side it bends to, as far as it was from it.
static void pole_follow_top(Scene* s, Armature* a, const CharIk* ik, int limb, int pole) {
    int je = ik->joint_of_role[limb_end_role(limb)], jm = ik->joint_of_role[limb_mid_role(limb)], jt = ik->joint_of_role[LIMB_FIRST[limb]];
    if (pole < 0 || jt < 0 || je < 0) return;
    const FbikJoint* ft = &ik->joints[jt];
    const Bone* tb = &a->bones[ik->bone[jt]];
    float tq[4] = { (float)ft->rot[0], (float)ft->rot[1], (float)ft->rot[2], (float)ft->rot[3] }, cq[4];
    charpose_bone_rotation(tb, false, cq);
    mat4 solved_top = mat4_mul(mat4_translate(v3((float)ft->pos[0], (float)ft->pos[1], (float)ft->pos[2])), mat4_from_quat(tq));
    mat4 now_top = mat4_mul(mat4_translate(bone_pose_head(tb)), mat4_from_quat(cq)), inv_top;
    if (!mat4_inverse(now_top, &inv_top)) return;
    Bone* pb = &a->bones[pole];
    vec3 want = mat4_mul_point(mat4_mul(solved_top, inv_top), bone_pose_head(pb));
    if (jm >= 0) {
        vec3 top = v3((float)ft->pos[0], (float)ft->pos[1], (float)ft->pos[2]);
        vec3 mid = v3((float)ik->joints[jm].pos[0], (float)ik->joints[jm].pos[1], (float)ik->joints[jm].pos[2]);
        vec3 end = v3((float)ik->joints[je].pos[0], (float)ik->joints[je].pos[1], (float)ik->joints[je].pos[2]);
        float reach = v3_len(v3_sub(mid, top)) + v3_len(v3_sub(end, mid));
        float dist = v3_len(v3_sub(bone_pose_head(pb), bone_pose_head(&a->bones[ik->bone[jm]])));
        if (dist < 0.3f * reach) dist = 0.5f * reach;
        want = pole_place(top, mid, end, want, dist);
    }
    move_ctrl(s, a, pole, v3_sub(want, bone_pose_head(pb)));
}

// The pole of a rig of its own (or one the user named): in front of the solved elbow / knee at its rest distance; an almost
// straight limb turns it with the top bone from its rest side (pole_place blends to the bend).
static void pole_from_rest(Scene* s, Armature* a, const CharIk* ik, int limb, int pole) {
    int je = ik->joint_of_role[limb_end_role(limb)], jm = ik->joint_of_role[limb_mid_role(limb)], jt = ik->joint_of_role[LIMB_FIRST[limb]];
    if (pole < 0 || je < 0 || jm < 0 || jt < 0) return;
    vec3 top = v3((float)ik->joints[jt].pos[0], (float)ik->joints[jt].pos[1], (float)ik->joints[jt].pos[2]);
    vec3 mid = v3((float)ik->joints[jm].pos[0], (float)ik->joints[jm].pos[1], (float)ik->joints[jm].pos[2]);
    vec3 end = v3((float)ik->joints[je].pos[0], (float)ik->joints[je].pos[1], (float)ik->joints[je].pos[2]);
    float reach = v3_len(v3_sub(mid, top)) + v3_len(v3_sub(end, mid));
    Bone* pb = &a->bones[pole];
    vec3 rest_off = v3_sub(pb->head, a->bones[ik->bone[jm]].head); // where the pole sits from the knee at rest
    float dist = v3_len(rest_off);
    if (dist < 0.3f * reach) dist = 0.5f * reach;
    float rq[4], nq[4], inv[4], d[4];
    charpose_bone_rotation(&a->bones[ik->bone[jt]], true, rq);
    for (int c = 0; c < 4; c++) nq[c] = (float)ik->joints[jt].rot[c];
    quat_conjugate(rq, inv);
    quat_mul(nq, inv, d);
    vec3 want = pole_place(top, mid, end, v3_add(mid, mat4_mul_dir(mat4_from_quat(d), rest_off)), dist);
    // the pole itself: it is the animator's control (what carries it may be the foot control: a pole under the IK foot)
    scene_update_world(s);
    move_ctrl(s, a, pole, v3_sub(want, bone_pose_head(pb)));
}

// A rig of its own with no pole on the limb's IK: the top bone has an IK of its own (one bone) toward a control, solved with
// the limb's IK as one tree: that goal pulls the top bone's tip (the knee, the elbow) toward the control while the limb's
// goal pulls the end; the control goes onto the solved knee / elbow, so that the two goals agree (anywhere else the solver
// meets them halfway, and a stretching IK stretches the bones to).
static void top_aim_to_mid(Armature* a, const CharMap* m, const CharIk* ik, int limb) {
    int jm = ik->joint_of_role[limb_mid_role(limb)], jt = ik->joint_of_role[LIMB_FIRST[limb]];
    if (jm < 0 || jt < 0) return;
    int aimed = -1;
    const BoneConstraint* top_ik = limb_ik(a, ik->bone[jt], &aimed);
    if (!top_ik || top_ik->chain != 1 || aimed < 0) return;
    vec3 mid = v3((float)ik->joints[jm].pos[0], (float)ik->joints[jm].pos[1], (float)ik->joints[jm].pos[2]);
    armature_update(a);
    Bone* ab = &a->bones[aimed];
    vec3 at_now = top_ik->head_tail > 0.5f ? bone_pose_tail(ab) : bone_pose_head(ab);
    move_control(a, carrier_of(a, m, aimed), v3_sub(mid, at_now));
}

// The side a limb in IK bends to, settled on the rig as it evaluates: the rig's elbow / knee is measured against the
// solved one, and `ctrl` turns about the line from the limb's top to its end by the angle between them (a pole: its
// place turns about that line, `turn` false; the top control of a chain with no pole, Rigify's default: the control
// itself turns, `turn` true), a few times, as long as each step brings the knee nearer. Measured, not assumed: the
// pole's angle and the bones' roll, the pole's parent (the root, the hips, the foot...) and its constraints all decide
// where the rig puts the knee for a pole placed in front of it. Before (Rigify v5.1, the plan's mocap) the knee's side
// was 51 degrees off on average and 93 at worst: the pole was moved, and Rigify's IK has no pole until pole_vector is on.
// *learned (a pole, may be NULL): turned by it first (what the frames before found), then the whole turn when the limb
// was bent enough to measure it: kept, the pole does not swing round on every bent frame after a straight one.
static void settle_limb_side(Scene* s, Armature* a, const CharIk* ik, int limb, int ctrl, bool turn, float* learned) {
    bool arm = limb < 2, right = limb & 1;
    int end_role = arm ? (right ? CR_HAND_R : CR_HAND_L) : (right ? CR_FOOT_R : CR_FOOT_L);
    int mid_role = arm ? (right ? CR_FOREARM_R : CR_FOREARM_L) : (right ? CR_SHIN_R : CR_SHIN_L);
    int je = ik->joint_of_role[end_role], jm = ik->joint_of_role[mid_role], jt = ik->joint_of_role[LIMB_FIRST[limb]];
    if (je < 0 || jm < 0 || jt < 0 || ctrl < 0) return;
    if (turn) {
        armature_update(a);
        set_control(a, ctrl, ik->bone[jt], ik->joints[jt].rot);
    }
    vec3 want = v3((float)ik->joints[jm].pos[0], (float)ik->joints[jm].pos[1], (float)ik->joints[jm].pos[2]);
    Bone* b = &a->bones[ctrl];
    float last = 1e9f, total = 0.0f, pre = learned && !turn ? *learned : 0.0f;
    bool measured = false;
    if (fabsf(pre) > 1e-5f) {
        // the pole turned by what the frames before found, about the solved limb's line
        vec3 h = v3((float)ik->joints[jt].pos[0], (float)ik->joints[jt].pos[1], (float)ik->joints[jt].pos[2]);
        vec3 e = v3((float)ik->joints[je].pos[0], (float)ik->joints[je].pos[1], (float)ik->joints[je].pos[2]);
        if (v3_len(v3_sub(e, h)) > 1e-6f) {
            float q[4];
            quat_from_axis_angle(v3_norm(v3_sub(e, h)), pre, q);
            mat4 about = mat4_mul(mat4_translate(h), mat4_mul(mat4_from_quat(q), mat4_translate(v3_scale(h, -1.0f))));
            scene_update_world(s);
            vec3 at = bone_pose_head(b);
            move_ctrl(s, a, ctrl, v3_sub(mat4_mul_point(about, at), at));
            total = pre;
        }
    }
    for (int it = 0; it < 5; it++) {
        scene_update_world(s);
        vec3 h = bone_pose_head(&a->bones[ik->bone[jt]]), k = bone_pose_head(&a->bones[ik->bone[jm]]), e = bone_pose_head(&a->bones[ik->bone[je]]);
        vec3 axis = v3_sub(e, h);
        float len = v3_len(axis);
        if (len < 1e-6f) break;
        axis = v3_scale(axis, 1.0f / len);
        vec3 now = v3_sub(v3_sub(k, h), v3_scale(axis, v3_dot(v3_sub(k, h), axis)));
        vec3 to = v3_sub(v3_sub(want, h), v3_scale(axis, v3_dot(v3_sub(want, h), axis)));
        // an almost straight limb has no side to turn to
        if (v3_len(now) < 0.004f * len || v3_len(to) < 0.004f * len) break; // about 1 degree of bend
        float ang = atan2f(v3_dot(v3_cross(now, to), axis), v3_dot(now, to));
        measured = true;
        if (fabsf(ang) < 0.3f * TL_PI / 180.0f) break;
        if (fabsf(ang) > 0.9f * last) break; // the control does not move the knee (or no longer brings it nearer)
        last = fabsf(ang);
        total += ang;
        float q[4];
        quat_from_axis_angle(axis, ang, q);
        mat4 about = mat4_mul(mat4_translate(h), mat4_mul(mat4_from_quat(q), mat4_translate(v3_scale(h, -1.0f))));
        if (turn) {
            vec3 scale = b->scale;
            armature_set_pose_matrix(a, ctrl, mat4_mul(about, b->pose));
            b->scale = scale;
        } else {
            vec3 at = bone_pose_head(b);
            move_ctrl(s, a, ctrl, v3_sub(mat4_mul_point(about, at), at));
        }
    }
    if (learned && measured && !turn) *learned = atan2f(sinf(total), cosf(total));
    scene_update_world(s);
}


// The control's pose from its channels and its parent's pose as it is now (the controls above were just written):
// the controls below it read it without evaluating the whole rig.
static void refresh_pose(Armature* a, int bone) {
    Bone* b = &a->bones[bone];
    mat4 local = mat4_mul(mat4_translate(b->loc), mat4_mul(mat4_from_quat(b->quat), mat4_scale(b->scale)));
    b->pose = armature_local_to_pose(a, bone, local);
}

// The parent of a control was moved by what was written (an ancestor or a constraint target of it written, and it
// not written itself): its pose is old until the rig is evaluated.
static bool parent_stale(const Armature* a, int bone, const bool* written) {
    int p = a->bones[bone].parent;
    if (p < 0 || written[p]) return false;
    for (int x = p, guard = 0; x >= 0 && guard < a->bone_count; x = a->bones[x].parent, guard++) {
        if (x != p && written[x]) return true;
        const Bone* b = &a->bones[x];
        for (int c = 0; c < b->con_count; c++) {
            int t = b->cons[c].target[0] && !b->cons[c].target_obj[0] ? armature_find_bone(a, b->cons[c].target) : -1;
            if (t >= 0 && written[t]) return true;
        }
    }
    return false;
}

// The limb a role of an arm or a leg belongs to (its top, middle or end joint), -1.
static int limb_of_any_role(int role) {
    for (int l = 0; l < 4; l++)
        if (role == LIMB_FIRST[l] || role == limb_mid_role(l) || role == limb_end_role(l)) return l;
    return -1;
}

// The limb goes through its IK now: as poserig_prepare decided; else by the rig's switch, or an IK with no switch.
static bool limb_goes_ik(PoseRig* r, const Armature* a, const CharMap* m, int l) {
    if (charmap_bone(a, m, LIMB_FIRST[l]) < 0) return false;
    if (r->prepared) return r->limb_ik[l];
    RigModuleInfo mod;
    bool has;
    int p = ikfk_prop(r->scene, r->object, a, m, r->setup, LIMB_FIRST[l], &mod, &has);
    return p >= 0 ? prop_in_ik(r->scene, p) : limb_ik(a, charmap_bone(a, m, limb_mid_role(l)), NULL) != NULL;
}

static int write_controls(PoseRig* r, Armature* a, const CharMap* m, const CharIk* ik, bool delta) {
    Scene* s = r->scene;
    int body = body_of(r, a, m);
    // the controls to pose, the ones nearer the root first
    int joint[FBIK_MAX_JOINTS], ctrl[FBIK_MAX_JOINTS], depth[FBIK_MAX_JOINTS], n = 0;
    for (int i = 0; i < ik->n; i++) {
        if (ik->joints[i].locked) continue;
        int c = ik->joints[i].parent < 0 && body >= 0 ? body : poserig_control(a, m, ik->role[i]);
        if (c < 0) continue;
        int d = bone_depth(a, c), at = n++;
        for (; at > 0 && depth[at - 1] > d; at--) depth[at] = depth[at - 1], joint[at] = joint[at - 1], ctrl[at] = ctrl[at - 1];
        depth[at] = d, joint[at] = i, ctrl[at] = c;
    }
    int root_ctrl = -1, root_joint = -1;
    r->refined = delta ? r->refined + 1 : 0;
    // the controls above are in place before the ones below are set: a written control's pose is refreshed from its
    // parent's at once; the whole rig is evaluated only when a control hangs from a bone that what was written moves
    // (a deforming spine bone between the spine controls and the arm controls). It used to be evaluated once per level.
    bool* written = calloc((size_t)a->bone_count + 1, sizeof(bool));
    bool dirty = true;
    for (int k = 0; k < n; k++) {
        if (!written || (dirty && parent_stale(a, ctrl[k], written))) {
            armature_update(a);
            if (written) memset(written, 0, (size_t)a->bone_count * sizeof(bool));
            dirty = false;
        }
        // the body control turns relative to what the rig shows now (the hips control under it may be posed: writing it
        // from the rest pose turned the body by that); the others from the rest pose, as their skeleton bone (a limb in
        // IK has its FK controls elsewhere than its bones, and they must take the solved pose itself)
        bool body_ctrl = ik->joints[joint[k]].parent < 0 && body >= 0;
        if (delta || body_ctrl) turn_control(a, ctrl[k], ik->bone[joint[k]], ik->joints[joint[k]].rot);
        else set_control(a, ctrl[k], ik->bone[joint[k]], ik->joints[joint[k]].rot);
        refresh_pose(a, ctrl[k]);
        // a joint below hangs from this control rather than from the role's own bone (Auto-Rig Pro's arm_twist under
        // c_shoulder, the clavicle being shoulder.l, turning about another point): the control turns about its head so
        // that the joint lands where it was solved (else the whole arm is a few centimeters off)
        if (!body_ctrl && ik->joints[joint[k]].parent >= 0)
            for (int c = 0; c < ik->n; c++) {
                int bc = ik->bone[c];
                if (ik->joints[c].parent != joint[k] || !is_ancestor(a, ctrl[k], bc) || is_ancestor(a, ik->bone[joint[k]], bc)) continue;
                armature_update(a);
                Bone* cb = &a->bones[ctrl[k]];
                vec3 h = bone_pose_head(cb), now = bone_pose_head(&a->bones[bc]);
                vec3 want = v3((float)ik->joints[c].pos[0], (float)ik->joints[c].pos[1], (float)ik->joints[c].pos[2]);
                if (v3_len(v3_sub(now, want)) < 1e-4f || v3_len(v3_sub(now, h)) < 1e-6f || v3_len(v3_sub(want, h)) < 1e-6f) break;
                float q[4];
                quat_between(v3_sub(now, h), v3_sub(want, h), q);
                mat4 about = mat4_mul(mat4_translate(h), mat4_mul(mat4_from_quat(q), mat4_translate(v3_scale(h, -1.0f))));
                vec3 loc = cb->loc, scale = cb->scale;
                armature_set_pose_matrix(a, ctrl[k], mat4_mul(about, cb->pose));
                cb->loc = loc, cb->scale = scale;
                refresh_pose(a, ctrl[k]);
                break;
            }
        if (written) written[ctrl[k]] = true;
        dirty = true;
        if (ik->joints[joint[k]].parent < 0) root_ctrl = ctrl[k], root_joint = joint[k];
    }
    free(written);
    if (root_ctrl >= 0) { // the hips also move: the control by what the skeleton bone still has to move
        armature_update(a);
        const FbikJoint* fj = &ik->joints[root_joint];
        vec3 want = v3((float)fj->pos[0], (float)fj->pos[1], (float)fj->pos[2]);
        move_control(a, root_ctrl, v3_sub(want, bone_pose_head(&a->bones[ik->bone[root_joint]])));
    }
    // a bone aimed at a control (aim_target): the control goes where the solved bone points, as far as it is from it
    for (int i = 0; i < ik->n; i++) {
        if (ik->joints[i].locked || ik->joints[i].parent < 0 || poserig_control(a, m, ik->role[i]) >= 0) continue;
        int t = aim_target(a, m, ik->role[i]);
        if (t < 0) continue;
        scene_update_world(s);
        const Bone* bb = &a->bones[ik->bone[i]];
        float q[4] = { (float)ik->joints[i].rot[0], (float)ik->joints[i].rot[1], (float)ik->joints[i].rot[2], (float)ik->joints[i].rot[3] };
        vec3 head = bone_pose_head(bb), at = bone_pose_head(&a->bones[t]);
        float dist = v3_len(v3_sub(at, head));
        if (dist < 1e-6f) continue;
        // the bone's own axis (Y) in the solved orientation: the rest orientation of the role turned to the solved one
        vec3 want = v3_add(head, v3_scale(v3_norm(mat4_mul_dir(mat4_from_quat(q), v3(0, 1, 0))), dist));
        move_ctrl(s, a, t, v3_sub(want, at)); // through its constraints (a shoulder control that is a Child Of the clavicle)
    }
    // a control that does not carry its bone (the IK hand a hand copies itself from): it moves to the bone's place too;
    // and a bone that is its own control but does not hang below the bone of the joint above (a studio rig's upper arm
    // under a shoulder control that is not the clavicle's bone): turning it does not bring it to its place
    // (not the FK controls of a limb that goes by its IK: they do not carry its bones now, and moved on every frame they
    // ran away, Rigify's thigh_fk 11 m off after 120 frames)
    bool limb_by_ik[4];
    for (int l = 0; l < 4; l++) limb_by_ik[l] = limb_goes_ik(r, a, m, l);
    for (int k = 0; k < n; k++) {
        int bone = ik->bone[joint[k]];
        if (ctrl[k] == root_ctrl || ik->joints[joint[k]].parent < 0) continue;
        bool own_detached = ctrl[k] == bone && !a->bones[bone].connected && !is_ancestor(a, ik->bone[ik->joints[joint[k]].parent], bone);
        if (!own_detached && (ctrl[k] == bone || is_ancestor(a, ctrl[k], bone))) continue;
        int limb = limb_of_any_role(ik->role[joint[k]]);
        if (!own_detached && limb >= 0 && limb_by_ik[limb]) continue;
        bool skip = false;
        for (int q = 0; q < r->no_carry_n && !skip; q++) skip = r->no_carry[q] == ctrl[k];
        if (skip) continue;
        scene_update_world(s);
        const FbikJoint* fj = &ik->joints[joint[k]];
        vec3 want = v3((float)fj->pos[0], (float)fj->pos[1], (float)fj->pos[2]);
        vec3 d = v3_sub(want, bone_pose_head(&a->bones[bone]));
        if (v3_len(d) <= 1e-5f) continue;
        // kept only when it brings the bone there: a control the bone does not follow in place (Auto-Rig Pro's c_hand_fk,
        // whose rotation alone the hand copies; c_arm_fk, which copies the shoulder's place) ran away when moved on every
        // frame (15 m after 120 frames) or carried the FK chain off the arm; it is left alone from then on
        vec3 loc = a->bones[ctrl[k]].loc;
        move_control(a, ctrl[k], d);
        scene_update_world(s);
        if (v3_len(v3_sub(want, bone_pose_head(&a->bones[bone]))) > 0.5f * v3_len(d)) {
            a->bones[ctrl[k]].loc = loc;
            if (r->no_carry_n < (int)(sizeof r->no_carry / sizeof r->no_carry[0])) r->no_carry[r->no_carry_n++] = ctrl[k];
        }
    }
    r->controls = n;
    scene_update_world(s);
    // a limb in FK whose chain turns about another point than the role's bone (Man's Auto-Rig Pro arm: its FK chain starts
    // 35 mm from arm_twist, the bone mapped as the upper arm): the next joint (elbow, hand) lands off the solve and the
    // limb stretches; the control turns about its own head until the next joint is where it was solved, the controls below
    // it are written again (they keep their own orientation); kept only when it brings the joint nearer
    for (int l = 0; l < 4 && !delta; l++) {
        if (limb_by_ik[l]) continue;
        const int seg[2][2] = { { LIMB_FIRST[l], limb_mid_role(l) }, { limb_mid_role(l), limb_end_role(l) } };
        for (int g = 0; g < 2; g++) {
            int jr = ik->joint_of_role[seg[g][0]], jc = ik->joint_of_role[seg[g][1]], kk = -1;
            if (jr < 0 || jc < 0) continue;
            for (int k = 0; k < n && kk < 0; k++)
                if (joint[k] == jr) kk = k;
            if (kk < 0 || ctrl[kk] == root_ctrl) continue;
            Bone* cb = &a->bones[ctrl[kk]];
            vec3 h = bone_pose_head(cb), now = bone_pose_head(&a->bones[ik->bone[jc]]);
            vec3 want = v3((float)ik->joints[jc].pos[0], (float)ik->joints[jc].pos[1], (float)ik->joints[jc].pos[2]);
            float miss = v3_len(v3_sub(now, want));
            if (miss < 1e-3f || v3_len(v3_sub(now, h)) < 1e-4f || v3_len(v3_sub(want, h)) < 1e-4f) continue;
            // only a pivot inside the limb: a limb that starts off its place already (Delight's shoulder, 16 cm) would
            // trade its direction for the place (its arm 15 degrees off the source)
            vec3 start = v3((float)ik->joints[jr].pos[0], (float)ik->joints[jr].pos[1], (float)ik->joints[jr].pos[2]);
            if (v3_len(v3_sub(bone_pose_head(&a->bones[ik->bone[jr]]), start)) > 0.5f * miss) continue;
            float q[4], saved[4];
            quat_between(v3_sub(now, h), v3_sub(want, h), q);
            memcpy(saved, cb->quat, sizeof saved);
            mat4 about = mat4_mul(mat4_translate(h), mat4_mul(mat4_from_quat(q), mat4_translate(v3_scale(h, -1.0f))));
            vec3 loc = cb->loc, scale = cb->scale;
            for (int pass = 0; pass < 2; pass++) {
                if (pass == 0) armature_set_pose_matrix(a, ctrl[kk], mat4_mul(about, cb->pose));
                else memcpy(cb->quat, saved, sizeof saved);
                cb->loc = loc, cb->scale = scale;
                for (int k = 0; k < n; k++) // the controls below keep their own orientation (the bones between them moved too)
                    if (ctrl[k] != ctrl[kk] && is_ancestor(a, ctrl[kk], ctrl[k])) {
                        armature_update(a);
                        set_control(a, ctrl[k], ik->bone[joint[k]], ik->joints[joint[k]].rot);
                    }
                scene_update_world(s);
                if (pass == 0 && v3_len(v3_sub(bone_pose_head(&a->bones[ik->bone[jc]]), want)) < 0.9f * miss) break; // nearer: kept
            }
        }
    }
    // the limbs the rig has in IK (poserig_prepare decided it; else the rig's switch, or an IK with no switch)
    r->ik_limbs = r->ik_left = 0;
    const PoseRigSetup* st = r->setup;
    int sys = system_of(a, m);
    for (int l = 0; l < 4; l++) {
        if (ik->joint_of_role[LIMB_FIRST[l]] < 0) continue;
        RigModuleInfo mod;
        bool has;
        ikfk_prop(s, r->object, a, m, st, LIMB_FIRST[l], &mod, &has); // the auto-rig's module (has, mod)
        // a control the user named, other than the one the rig has (the same name, filled in by "Preencher automático",
        // keeps the rig's own way: the auto-rig's snap, a rig system's pole rules)
        bool named = st && st->limb[l].ik[0] && named_bone(a, st->limb[l].ik) != poserig_limb_ik_control(s, r->object, NULL, l);
        if (!limb_by_ik[l]) continue; // FK: its controls took the pose
        if (!r->opt.respect_ik) {
            r->ik_left++;
            continue;
        }
        if (has && !named) { // the auto-rig: its own snap
            if (autorig_snap(s, r->object, mod.id, false, false)) r->ik_limbs++;
            else r->ik_left++;
            continue;
        }
        int handle = poserig_limb_ik_control(s, r->object, st, l), pole = poserig_limb_pole(s, r->object, st, l);
        if (handle < 0) {
            r->ik_left++;
            continue;
        }
        bool rig_system = !named && rigsys_ik_control(a, sys, l) >= 0;
        // the pole off (Rigify's pole_vector 0, its default): the top control's turn sets the knee / elbow, the pole is
        // left alone (moved, it ran away: 15 m off after 120 frames)
        int top = rig_system ? rigsys_ik_top_control(a, sys, l) : -1;
        RigLimbSwitch sw;
        int pv = top >= 0 && rigsys_limb_switch(a, sys, l, &sw) ? rig_prop_find(s, r->object, sw.bone, "pole_vector") : -1;
        bool by_top = top >= 0 && (pv < 0 || s->rig.props[pv].value < 0.5f);
        if (rig_system && !by_top) pole_follow_top(s, a, ik, l, pole);
        // the chain's top control (Rigify's thigh_ik) to where the limb starts in the solve, as the FK control goes in FK
        // (the hips turn about another point there: the thigh started up to 45 mm off); kept only when it carries the
        // limb's start, else put back (a control that does not move the bone ran away when moved on every frame)
        int jt = ik->joint_of_role[LIMB_FIRST[l]];
        if (top >= 0 && jt >= 0 && !a->bones[top].connected) {
            scene_update_world(s);
            const Bone* tb = &a->bones[ik->bone[jt]];
            vec3 want = v3((float)ik->joints[jt].pos[0], (float)ik->joints[jt].pos[1], (float)ik->joints[jt].pos[2]);
            vec3 miss = v3_sub(want, bone_pose_head(tb));
            if (v3_len(miss) > 1e-4f) {
                vec3 loc = a->bones[top].loc;
                move_control(a, top, miss);
                scene_update_world(s);
                if (v3_len(v3_sub(want, bone_pose_head(tb))) > 0.5f * v3_len(miss)) {
                    a->bones[top].loc = loc;
                    scene_update_world(s);
                }
            }
        }
        follow_handle(s, a, ik, l, handle);
        if (!rig_system) {
            if (pole >= 0) pole_from_rest(s, a, ik, l, pole);
            else top_aim_to_mid(a, m, ik, l);
        }
        r->ik_limbs++;
        scene_update_world(s);
        if (by_top) settle_limb_side(s, a, ik, l, top, true, NULL);
        else settle_limb_side(s, a, ik, l, pole, false, &r->side_turn[l]);
        // the FK controls under the handle (the fingers of a hand that is its own IK control, the toe under the foot
        // control): written again, their parent moved
        bool again = false;
        for (int k = 0; k < n; k++) {
            if (ctrl[k] == handle || !is_ancestor(a, handle, ctrl[k])) continue;
            armature_update(a), again = true; // the bones between the controls moved with the handle too
            set_control(a, ctrl[k], ik->bone[joint[k]], ik->joints[joint[k]].rot);
        }
        if (again) scene_update_world(s);
    }
    r->baked = 0;
    if (r->opt.bake_bones) {
        // the skeleton bones' own channels take the pose they show, the bones above first
        int order[FBIK_MAX_JOINTS], od[FBIK_MAX_JOINTS], nb = 0;
        for (int i = 0; i < ik->n; i++) {
            int d = bone_depth(a, ik->bone[i]), at = nb++;
            for (; at > 0 && od[at - 1] > d; at--) od[at] = od[at - 1], order[at] = order[at - 1];
            od[at] = d, order[at] = ik->bone[i];
        }
        for (int k = 0; k < nb; k++) {
            bool is_ctrl = false;
            for (int j = 0; j < n; j++) is_ctrl = is_ctrl || ctrl[j] == order[k];
            if (is_ctrl) continue;
            armature_set_pose_matrix(a, order[k], a->bones[order[k]].pose);
            r->baked++;
        }
        scene_update_world(s);
    }
    return n;
}

int poserig_handle_of_control(const Armature* a, const CharMap* m, int bone) {
    if (bone < 0 || bone >= a->bone_count) return -1;
    if (bone == poserig_body_control(a, m)) return PH_HIPS;
    RigModuleInfo mod;
    if (!module_of(a, bone, &mod)) { // another rig system's IK handles and poles
        int sys = system_of(a, m);
        for (int l = 0; l < 4; l++) {
            int base = l < 2 ? PH_HAND_L : PH_FOOT_L, pbase = l < 2 ? PH_ELBOW_L : PH_KNEE_L;
            if (bone == rigsys_ik_control(a, sys, l)) return base + (l & 1);
            if (bone == rigsys_pole_control(a, sys, l)) return pbase + (l & 1);
        }
        return -1;
    }
    if (mod.type != RMOD_ARM && mod.type != RMOD_LEG) return -1;
    int right = mod.side == 2;
    if (bone == mod.ik_ctrl) return (mod.type == RMOD_ARM ? PH_HAND_L : PH_FOOT_L) + right;
    if (bone == mod.pole) return (mod.type == RMOD_ARM ? PH_ELBOW_L : PH_KNEE_L) + right;
    return -1;
}

bool poserig_keyable(const Armature* a, int bone, bool baked) {
    const char* name = a->bones[bone].name;
    // Auto-Rig Pro and AdvancedSkeleton: their own rule (controls only)
    if (armature_find_bone(a, "c_traj") >= 0) return rigsys_keyable(a, RIGSYS_ARP, bone, baked);
    if (armature_find_bone(a, "RootX_M") >= 0) return rigsys_keyable(a, RIGSYS_ADVSKEL, bone, baked);
    if (strncmp(name, "MCH-", 4) == 0 || strncmp(name, "ORG-", 4) == 0) return false;
    if (strncmp(name, "DEF-", 4) == 0) return baked;
    return true;
}

static void hook_evaluate(void* user, Armature* a) {
    PoseRig* r = user;
    restore_props(r); // a drag update starts from what the action began with, the rig's properties included
    poserig_evaluate(r, a);
}
int poserig_write(PoseRig* r, Armature* a, const CharMap* m, const CharIk* ik) { return write_controls(r, a, m, ik, false); }
int poserig_refine(PoseRig* r, Armature* a, const CharMap* m, const CharIk* ik) { return write_controls(r, a, m, ik, true); }

static void hook_tree(void* user, Armature* a, const CharMap* m, struct CharIk* ik) { poserig_lock_tree(user, a, m, ik); }
static int hook_write(void* user, Armature* a, const CharMap* m, const struct CharIk* ik) { return poserig_write(user, a, m, ik); }
static int hook_refine(void* user, Armature* a, const CharMap* m, const struct CharIk* ik) { return poserig_refine(user, a, m, ik); }

PoseDragHooks poserig_hooks(PoseRig* r) {
    PoseDragHooks h = { r, hook_evaluate, hook_tree, hook_write, hook_refine };
    return h;
}

int poserig_ik_limb_count(PoseRig* r, const Armature* a, const CharMap* m) {
    int n = 0;
    for (int l = 0; l < 4; l++) {
        RigModuleInfo mod;
        bool has;
        int p = charmap_bone(a, m, LIMB_FIRST[l]) >= 0 ? ikfk_prop(r->scene, r->object, a, m, r->setup, LIMB_FIRST[l], &mod, &has) : -1;
        n += p >= 0 && prop_in_ik(r->scene, p);
    }
    return n;
}

bool poserig_own_switch(const Scene* s, int object) {
    if (!s || object < 0 || object >= s->object_count) return false;
    const Armature* a = object_armature_c(s, &s->objects[object]);
    const CharMap* m = a ? a->charmap : NULL;
    if (!m || !poserig_is_control_rig(a, m)) return false;
    for (int l = 0; l < 4; l++) {
        if (charmap_bone(a, m, LIMB_FIRST[l]) < 0) continue;
        RigModuleInfo mod;
        if (module_of(a, charmap_control(a, m, LIMB_FIRST[l]), &mod)) continue; // the auto-rig: its own switch
        if (rigsys_ik_control(a, system_of(a, m), l) >= 0) continue;     // a rig system: its IK is followed
        int p = driven_switch(s, object, a, m, l);
        if (p >= 0 && prop_in_ik(s, p)) return true;
    }
    return false;
}

int poserig_limbs_to_fk(PoseRig* r, Armature* a, const CharMap* m) {
    Scene* s = r->scene;
    static CharIk ik;
    scene_update_world(s);
    if (!charik_build(a, m, 0, &ik)) return 0; // the pose the rig shows now
    int changed = 0;
    static const int roles[5] = { CR_UPPER_ARM_L, CR_UPPER_ARM_R, CR_THIGH_L, CR_THIGH_R, CR_HIPS };
    for (int i = 0; i < 5; i++) {
        RigModuleInfo mod;
        bool has;
        int p = charmap_bone(a, m, roles[i]) >= 0 ? ikfk_prop(s, r->object, a, m, NULL, roles[i], &mod, &has) : -1;
        if (p < 0 || !prop_in_ik(s, p)) continue;
        if (roles[i] == CR_HIPS && !(has && mod.type == RMOD_SPINE)) continue;
        s->rig.props[p].value = g_fk_value;
        changed++;
    }
    if (!changed) return 0;
    scene_update_world(s);
    poserig_lock_tree(r, a, m, &ik);
    poserig_write(r, a, m, &ik);
    return changed;
}

// --- "Configurar rig": each limb as its mode says --------------------------------------------------------------------------
int poserig_prepare(PoseRig* r, Armature* a, const CharMap* m, bool rig_to_fk) {
    Scene* s = r->scene;
    static CharIk ik;
    scene_update_world(s);
    bool built = charik_build(a, m, 0, &ik); // the pose the rig shows now
    const PoseRigSetup* st = r->setup;
    int changed = 0;
    for (int l = 0; l < 4; l++) {
        r->limb_ik[l] = false;
        if (charmap_bone(a, m, LIMB_FIRST[l]) < 0) continue;
        RigModuleInfo mod;
        bool has;
        int p = ikfk_prop(s, r->object, a, m, st, LIMB_FIRST[l], &mod, &has);
        float fk = g_fk_value, ikv = g_ik_value;
        int mode = st ? st->limb[l].mode : PRL_AUTO;
        bool want = mode == PRL_IK || (mode == PRL_AUTO && !rig_to_fk);
        if (p < 0) {
            // no switch: an IK of the rig's own poses the limb whatever the mode (it has no FK: a studio rig's arm whose IK
            // aims at the hand itself); a control the user named for a limb in IK; else the limb is FK
            r->limb_ik[l] = limb_ik(a, charmap_bone(a, m, limb_mid_role(l)), NULL) != NULL || (mode == PRL_IK && st && st->limb[l].ik[0]);
            continue;
        }
        float v = want ? ikv : fk;
        if (fabsf(s->rig.props[p].value - v) > 1e-6f) s->rig.props[p].value = v, changed++;
        r->limb_ik[l] = want;
    }
    // the auto-rig's spine held on its curve: to FK, every joint of the spine takes the motion (the limbs' modes are
    // the hands' and the feet's)
    RigModuleInfo mod;
    bool has;
    int p = charmap_bone(a, m, CR_HIPS) >= 0 ? ikfk_prop(s, r->object, a, m, NULL, CR_HIPS, &mod, &has) : -1;
    if (p >= 0 && has && mod.type == RMOD_SPINE && prop_in_ik(s, p)) s->rig.props[p].value = g_fk_value, changed++;
    r->prepared = true;
    if (changed && built) {
        scene_update_world(s);
        poserig_lock_tree(r, a, m, &ik);
        poserig_write(r, a, m, &ik);
    }
    return changed;
}

void poserig_setup_detect(const Scene* s, int object, PoseRigSetup* out, bool* has_fk) {
    poserig_setup_init(out);
    for (int l = 0; has_fk && l < POSERIG_LIMBS; l++) has_fk[l] = true;
    if (!s || object < 0 || object >= s->object_count) return;
    const Armature* a = object_armature_c(s, &s->objects[object]);
    const CharMap* m = a ? a->charmap : NULL;
    if (!a || !m) return;
    for (int l = 0; l < POSERIG_LIMBS; l++) {
        if (charmap_bone(a, m, LIMB_FIRST[l]) < 0) continue;
        PoseRigLimb* k = &out->limb[l];
        int h = poserig_limb_ik_control(s, object, NULL, l), pole = poserig_limb_pole(s, object, NULL, l);
        if (h >= 0) snprintf(k->ik, sizeof k->ik, "%s", a->bones[h].name);
        if (pole >= 0) snprintf(k->pole, sizeof k->pole, "%s", a->bones[pole].name);
        float fk = 1.0f, ik = 0.0f;
        int p = poserig_limb_switch(s, object, NULL, l, &fk, &ik);
        if (p >= 0) {
            snprintf(k->switch_bone, sizeof k->switch_bone, "%s", s->rig.props[p].bone);
            snprintf(k->switch_prop, sizeof k->switch_prop, "%s", s->rig.props[p].name);
            k->switch_fk = fk, k->switch_ik = ik;
        }
        if (has_fk) has_fk[l] = p >= 0 || limb_ik(a, charmap_bone(a, m, limb_mid_role(l)), NULL) == NULL;
    }
    int b = poserig_body_control(a, m);
    if (b >= 0) snprintf(out->body, sizeof out->body, "%s", a->bones[b].name);
}

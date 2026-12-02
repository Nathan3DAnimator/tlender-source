// Modular auto-rig: modules of the meta-rig, their validation, the built-in meta-rigs and Generate (autorig.h).
//
// Every module writes bones into a new armature (Gen.g) with constraints that only name bones, and records its
// custom properties and drivers; the right side comes from the left by Symmetrize; spline chains are settled (their
// DEF rest becomes what the Spline IK gives at rest, so the rest pose deforms nothing); then the result replaces the
// rig object's bones (or nothing, when it equals them) and the properties and drivers replace the rig's own.
//
// Mechanism bones (MCH-) and why each exists:
//  - MCH-<limb>_socket: the parent the FK and IK chains share; the stretch limit measures from it (no cycle).
//  - MCH-<bone>_ik: the IK chain, apart from the FK controls (the animator's channels never move it).
//  - MCH-<hand>_ik / MCH-<foot>_ik: the IK target under the control, held within reach by the stretch limit; the hand
//    or foot follow it in IK.
//  - MCH-<ctrl>_space: the space switch (an Armature constraint whose weights the "Space" property drives).
//  - MCH-<foot>_heel / _tip / _ball: the foot roll pivots.
//  - MCH-head_socket: the head's isolate rotation (blend of the neck and the root, location kept on the neck).
//  - MCH-spine_base / MCH-spine_top: the spline's end points with the chain's tangent (the hips and chest controls
//    turn about the torso pivot, not at the ends).
//  - MCH-<finger>_curl: the curl of each phalanx, between the controls (the controls follow it, their channels stay).
//  - MCH-<bone> with twist bones: the IK / FK blend the twist bones read (only in that twist mode).
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "armature_mirror.h"
#include "autorig.h"
#include "face_rig.h"
#include "i18n.h"
#include "meshpick.h"
#include "platform.h"
#include "rig.h"
#include "rig_panel.h"
#include "scene.h"

// ---------------------------------------------------------------------------
// Modules
// ---------------------------------------------------------------------------

const char* rig_module_type_name(int type) {
    static const char* names[RMOD_COUNT] = { N_("Nenhum"),          N_("Coluna"), N_("Pescoço e cabeça"),
                                             N_("Braço"),           N_("Perna"),  N_("Dedo"),
                                             N_("Cauda / tentáculo"), N_("Osso simples"), N_("Olho / mira"),
                                             N_("Mandíbula"),       N_("Lábios"), N_("Pálpebras"),
                                             N_("Sobrancelha"),     N_("Bochecha"), N_("Nariz"),
                                             N_("Língua") };
    return type >= 0 && type < RMOD_COUNT ? names[type] : "";
}

const char* rig_twist_name(int twist) {
    static const char* names[RTWIST_COUNT] = { N_("Nenhuma"), N_("B-Bones"), N_("Ossos de torção") };
    return twist >= 0 && twist < RTWIST_COUNT ? names[twist] : "";
}

void rig_module_defaults(RigModule* m, int type) {
    memset(m, 0, sizeof *m);
    m->type = (uint8_t)(type > RMOD_NONE && type < RMOD_COUNT ? type : RMOD_NONE);
    m->segments = 4;
    m->pivot = 1;
    m->stretch_max = 1.25f;
    switch (m->type) {
    case RMOD_SPINE: m->flags = RMF_FK | RMF_BBONES; break;
    case RMOD_NECK:
        m->flags = RMF_ISOLATE | RMF_BBONES;
        m->segments = 3;
        break;
    case RMOD_ARM:
        m->twist = RTWIST_BBONE;
        m->flags = RMF_STRETCH;
        break;
    case RMOD_LEG:
        m->twist = RTWIST_BBONE;
        m->flags = RMF_STRETCH | RMF_FOOT_ROLL;
        break;
    case RMOD_FINGER: m->segments = 2; break;
    case RMOD_CHAIN:
        m->flags = RMF_SPLINE | RMF_BBONES;
        m->segments = 3;
        break;
    case RMOD_BASIC: m->flags = RMF_DEFORM; break;
    case RMOD_AIM:
        m->flags = RMF_DEFORM;
        snprintf(m->target, sizeof m->target, "eyes");
        break;
    case RMOD_LIPS:
        m->flags = RMF_STICKY;
        snprintf(m->target, sizeof m->target, "jaw");
        break;
    case RMOD_EYELID: snprintf(m->target, sizeof m->target, "eye.L"); break;
    case RMOD_CHEEK: m->flags = RMF_FOLLOW; break;
    case RMOD_TONGUE:
        m->flags = RMF_BBONES;
        m->segments = 2;
        break;
    default: break;
    }
}

int rig_module_min_bones(int type) {
    switch (type) {
    case RMOD_SPINE: return 2;
    case RMOD_ARM: return 3;
    case RMOD_LEG: return 3;
    case RMOD_EYELID: return 2;
    case RMOD_CHAIN: return 2;
    default: return 1;
    }
}

int rig_module_max_bones(int type) {
    switch (type) {
    case RMOD_SPINE: return 8;
    case RMOD_NECK: return 8;
    case RMOD_ARM: return 3;
    case RMOD_LEG: return 4;
    case RMOD_FINGER: return 8;
    case RMOD_CHAIN: return TL_RIG_CHAIN;
    case RMOD_EYELID:
    case RMOD_BROW:
    case RMOD_CHEEK:
    case RMOD_NOSE:
    case RMOD_TONGUE: return 8;
    default: return 1;
    }
}

int autorig_module_chain(const Armature* a, int bone, int* out, int cap) {
    if (bone < 0 || bone >= a->bone_count || cap <= 0) return 0;
    int most = rig_module_max_bones(a->bones[bone].rigmod.type);
    if (most <= 0 || most > cap) most = cap;
    int n = 0;
    for (int cur = bone; cur >= 0 && n < most;) {
        out[n++] = cur;
        int next = -1, count = 0;
        for (int c = 0; c < a->bone_count; c++)
            if (a->bones[c].parent == cur && a->bones[c].connected) {
                if (next < 0) next = c;
                count++;
            }
        if (count != 1 || a->bones[next].rigmod.type != RMOD_NONE) break;
        cur = next;
    }
    return n;
}

static bool name_has(const char* name, const char* word) {
    for (const char* p = name; *p; p++) {
        size_t i = 0;
        while (word[i] && p[i] && (p[i] | 0x20) == (word[i] | 0x20)) i++;
        if (!word[i]) return true;
    }
    return false;
}

// The heel marker of a leg: a child of the shin, not connected, named "heel" (Rigify's heel.02).
static int leg_heel(const Armature* a, int shin) {
    for (int c = 0; c < a->bone_count; c++)
        if (a->bones[c].parent == shin && !a->bones[c].connected && a->bones[c].rigmod.type == RMOD_NONE &&
            name_has(a->bones[c].name, "heel"))
            return c;
    return -1;
}

#include "autorig_face_meta.inc"

bool autorig_bend_axis(vec3 a, vec3 b, vec3 c, vec3* axis) {
    vec3 u = v3_sub(b, a), w = v3_sub(c, b);
    vec3 n = v3_cross(u, w);
    float lu = v3_len(u), lw = v3_len(w), ln = v3_len(n);
    if (lu < 1e-6f || lw < 1e-6f || ln < 1e-3f * lu * lw) return false; // straighter than ~0.06 degrees
    *axis = v3_scale(n, 1.0f / ln);
    return true;
}

static vec3 rest_axis(const Bone* b, int k) {
    mat4 r = bone_rest_matrix(b->head, b->tail, b->roll);
    return v3_norm(v3(r.m[k * 4], r.m[k * 4 + 1], r.m[k * 4 + 2]));
}

// The limb bones whose X axis must be the bend axis: the two IK bones (arms, legs) or every phalanx (fingers).
static int roll_bones(const Armature* a, int bone, int* chain, int* n) {
    *n = autorig_module_chain(a, bone, chain, TL_RIG_CHAIN);
    int t = a->bones[bone].rigmod.type;
    if (t == RMOD_ARM || t == RMOD_LEG) return *n >= 2 ? 2 : 0;
    if (t == RMOD_FINGER) return *n >= 2 ? *n : 0;
    return 0;
}

int autorig_fix_roll(Armature* meta, int bone) {
    int chain[TL_RIG_CHAIN], n;
    int m = roll_bones(meta, bone, chain, &n);
    if (m == 0) return 0;
    vec3 axis;
    if (!autorig_bend_axis(meta->bones[chain[0]].head, meta->bones[chain[1]].head, meta->bones[chain[1]].tail, &axis))
        return 0;
    int changed = 0;
    for (int k = 0; k < m; k++) {
        Bone* b = &meta->bones[chain[k]];
        vec3 y = v3_norm(v3_sub(b->tail, b->head));
        float roll = bone_roll_from_z(b->head, b->tail, v3_cross(axis, y));
        if (fabsf(roll - b->roll) > 1e-6f) {
            b->roll = roll;
            changed++;
        }
    }
    if (changed) meta->revision++;
    return changed;
}

// ---------------------------------------------------------------------------
// Validation
// ---------------------------------------------------------------------------

static void issue(AutorigIssue* out, int cap, int* n, int bone, int level, const char* fmt, ...) {
    if (*n < cap) {
        AutorigIssue* is = &out[*n];
        is->bone = bone;
        is->level = level;
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(is->text, sizeof is->text, fmt, ap);
        va_end(ap);
    }
    (*n)++;
}

int autorig_validate(const Armature* meta, AutorigIssue* out, int cap) {
    int n = 0;
    int* owner = malloc(sizeof *owner * (size_t)(meta->bone_count ? meta->bone_count : 1));
    if (!owner) return 0;
    for (int b = 0; b < meta->bone_count; b++) owner[b] = -1;
    for (int b = 0; b < meta->bone_count; b++) {
        const RigModule* m = &meta->bones[b].rigmod;
        if (m->type == RMOD_NONE) continue;
        int chain[TL_RIG_CHAIN];
        int count = autorig_module_chain(meta, b, chain, TL_RIG_CHAIN);
        const char* tname = TR(rig_module_type_name(m->type));
        for (int k = 0; k < count; k++) {
            if (owner[chain[k]] >= 0 && owner[chain[k]] != b)
                issue(out, cap, &n, chain[k], AUTORIG_ISSUE_WARNING, TR("%s já faz parte do módulo de %s"),
                      meta->bones[chain[k]].name, meta->bones[owner[chain[k]]].name);
            owner[chain[k]] = b;
        }
        int need = rig_module_min_bones(m->type);
        if (count < need) {
            issue(out, cap, &n, b, AUTORIG_ISSUE_ERROR, TR("%s: cadeia curta demais (precisa de %d ossos conectados, tem %d)"),
                  tname, need, count);
            continue;
        }
        if (m->type == RMOD_ARM || m->type == RMOD_LEG) {
            const Bone* b0 = &meta->bones[chain[0]];
            const Bone* b1 = &meta->bones[chain[1]];
            vec3 axis;
            if (!autorig_bend_axis(b0->head, b1->head, b1->tail, &axis)) {
                issue(out, cap, &n, chain[1], AUTORIG_ISSUE_WARNING,
                      m->type == RMOD_ARM ? TR("Cotovelo reto: sem polo dedutível (dobre um pouco o meta-rig)")
                                          : TR("Joelho reto: sem polo dedutível (dobre um pouco o meta-rig)"));
            } else {
                float d0 = v3_dot(rest_axis(b0, 0), axis), d1 = v3_dot(rest_axis(b1, 0), axis);
                if (fabsf(d0) < 0.99f || fabsf(d1) < 0.99f || d0 * d1 < 0.0f)
                    issue(out, cap, &n, chain[0], AUTORIG_ISSUE_WARNING,
                          TR("%s: a rolagem não segue a dobra (o eixo X deve ser o da dobra; use Corrigir rolagem)"), tname);
            }
            if (m->type == RMOD_LEG && (m->flags & RMF_FOOT_ROLL) && count < 4)
                issue(out, cap, &n, chain[count - 1], AUTORIG_ISSUE_WARNING,
                      TR("Perna sem dedo: a rotação do pé usa só o calcanhar e a ponta do pé"));
            if (m->type == RMOD_LEG && count >= 3) {
                int heel = leg_heel(meta, chain[1]);
                if (heel >= 0) owner[heel] = b;
            }
        }
        if (m->type == RMOD_FINGER && (m->flags & RMF_IK) && count < 2)
            issue(out, cap, &n, b, AUTORIG_ISSUE_WARNING, TR("Dedo com IK precisa de 2 ossos ou mais"));
        if (m->type == RMOD_SPINE && (m->pivot < 1 || m->pivot >= count))
            issue(out, cap, &n, b, AUTORIG_ISSUE_WARNING, TR("Coluna: o pivô do torso deve ficar entre 1 e %d"), count - 1);
        if (m->type == RMOD_AIM && meta->bones[b].parent < 0)
            issue(out, cap, &n, b, AUTORIG_ISSUE_WARNING, TR("Olho sem pai: o alvo fica preso à raiz"));
        if (m->type == RMOD_EYELID || m->type == RMOD_LIPS) {
            int ex[64];
            int ne = autorig_module_extra(meta, b, ex, 64);
            for (int k = 0; k < ne; k++) owner[ex[k]] = b;
            if (m->type == RMOD_EYELID && ne < 2)
                issue(out, cap, &n, b, AUTORIG_ISSUE_WARNING,
                      TR("Pálpebras: falta a de baixo (o mesmo nome com .B no lugar do .T, 2 ossos ou mais)"));
            if (m->type == RMOD_EYELID && face_eye_bone(meta, b) < 0)
                issue(out, cap, &n, b, AUTORIG_ISSUE_WARNING, TR("Pálpebras: o osso do olho (alvo) não existe"));
            LipChains lc;
            if (m->type == RMOD_LIPS) lip_chains(meta, b, &lc);
            if (m->type == RMOD_LIPS && (lc.start[0][0] < 0 || lc.start[1][0] < 0))
                issue(out, cap, &n, b, AUTORIG_ISSUE_WARNING,
                      TR("Lábios: faltam as cadeias lip.T.L e lip.B.L (filhas do osso da boca, do meio ao canto)"));
            if (m->type == RMOD_LIPS && m->target[0] && armature_find_bone(meta, m->target) < 0)
                issue(out, cap, &n, b, AUTORIG_ISSUE_WARNING, TR("Lábios: a mandíbula (alvo) não existe"));
        }
        // A side with a mirror module of another type
        char mname[TL_BONE_NAME_LEN];
        bone_mirror_name(meta->bones[b].name, mname, sizeof mname);
        int mb = strcmp(mname, meta->bones[b].name) ? armature_find_bone(meta, mname) : -1;
        if (mb >= 0 && meta->bones[mb].rigmod.type != m->type && b < mb)
            issue(out, cap, &n, b, AUTORIG_ISSUE_WARNING, TR("O espelho de %s tem outro módulo (o lado R é gerado do L)"),
                  meta->bones[b].name);
    }
    free(owner);
    return n;
}

// ---------------------------------------------------------------------------
// Built-in meta-rigs
// ---------------------------------------------------------------------------

const char* metarig_preset_name(int preset) {
    static const char* names[METARIG_COUNT] = { N_("Humano"), N_("Humano simples"),  N_("Quadrúpede"),
                                                N_("Braço"),  N_("Perna"),           N_("Coluna"),
                                                N_("Cauda / tentáculo"), N_("Ossos básicos"),
                                                N_("Rosto"), N_("Humano com rosto") };
    return preset >= 0 && preset < METARIG_COUNT ? names[preset] : "";
}

// A meta bone: parent by name ("" none), roll with Z toward up_hint (0: forward -Y for steep bones, up +Z otherwise).
static int mb(Armature* a, const char* name, vec3 h, vec3 t, const char* parent, bool connected) {
    int b = armature_add_bone(a, name, h, t);
    if (b < 0) return -1;
    Bone* bone = &a->bones[b];
    bone->parent = armature_find_bone(a, parent);
    bone->connected = connected && bone->parent >= 0;
    if (bone->connected) bone->head = a->bones[bone->parent].tail;
    vec3 d = v3_norm(v3_sub(bone->tail, bone->head));
    bone->roll = bone_roll_from_z(bone->head, bone->tail, fabsf(d.z) > 0.7f ? v3(0, -1, 0) : v3(0, 0, 1));
    return b;
}

static void mmod(Armature* a, const char* name, int type) {
    int b = armature_find_bone(a, name);
    if (b >= 0) rig_module_defaults(&a->bones[b].rigmod, type);
}

static RigModule* mmod_get(Armature* a, const char* name) {
    int b = armature_find_bone(a, name);
    return b >= 0 ? &a->bones[b].rigmod : NULL;
}

// A chain of n bones from p0 toward p1 (lengths scaled by fractions that sum to 1), named base, base.001...
static void mchain(Armature* a, const char* base, vec3 p0, vec3 p1, int n, const float* frac, const char* parent,
                   bool first_connected) {
    char name[TL_BONE_NAME_LEN], prev[TL_BONE_NAME_LEN];
    snprintf(prev, sizeof prev, "%s", parent);
    vec3 at = p0;
    float acc = 0.0f;
    for (int i = 0; i < n; i++) {
        acc += frac ? frac[i] : 1.0f / (float)n;
        vec3 to = v3_add(p0, v3_scale(v3_sub(p1, p0), acc));
        if (i == 0) snprintf(name, sizeof name, "%s", base);
        else snprintf(name, sizeof name, "%s.%03d", base, i);
        mb(a, name, at, to, prev, i > 0 || first_connected);
        snprintf(prev, sizeof prev, "%s", name);
        at = to;
    }
}

static void add_arm(Armature* a, const char* parent, float s, bool fingers) {
    // T-ish pose with the elbow slightly back (+Y) and the hand palm down
    mb(a, "upper_arm.L", v3(0.19f * s, 0.04f * s, 1.44f * s), v3(0.45f * s, 0.07f * s, 1.42f * s), parent, false);
    mb(a, "forearm.L", v3(0, 0, 0), v3(0.70f * s, 0.03f * s, 1.41f * s), "upper_arm.L", true);
    mb(a, "hand.L", v3(0, 0, 0), v3(0.80f * s, 0.02f * s, 1.40f * s), "forearm.L", true);
    mmod(a, "upper_arm.L", RMOD_ARM);
    if (!fingers) return;
    static const struct {
        const char* name;
        float x, y, z, len, dy, dz;
    } F[5] = { { "thumb", 0.725f, -0.025f, 1.395f, 0.075f, -0.55f, -0.25f },
               { "f_index", 0.805f, -0.018f, 1.400f, 0.085f, -0.05f, -0.06f },
               { "f_middle", 0.805f, 0.004f, 1.401f, 0.092f, 0.0f, -0.06f },
               { "f_ring", 0.800f, 0.024f, 1.400f, 0.085f, 0.06f, -0.06f },
               { "f_pinky", 0.795f, 0.042f, 1.398f, 0.068f, 0.12f, -0.06f } };
    for (int f = 0; f < 5; f++) {
        char base[TL_BONE_NAME_LEN], name[TL_BONE_NAME_LEN], prev[TL_BONE_NAME_LEN];
        snprintf(base, sizeof base, "%s", F[f].name);
        vec3 at = v3(F[f].x * s, F[f].y * s, F[f].z * s);
        vec3 dir = v3_norm(v3(1.0f, F[f].dy, F[f].dz));
        static const float frac[3] = { 0.45f, 0.30f, 0.25f };
        static const float bend[3] = { 0.0f, 0.12f, 0.22f }; // the phalanges curl a little (the bend axis for IK)
        snprintf(prev, sizeof prev, "hand.L");
        for (int k = 0; k < 3; k++) {
            snprintf(name, sizeof name, "%s.%02d.L", base, k + 1);
            vec3 d = v3_norm(v3_add(dir, v3(0, 0, -bend[k])));
            vec3 to = v3_add(at, v3_scale(d, F[f].len * frac[k] * s));
            mb(a, name, at, to, prev, k > 0);
            snprintf(prev, sizeof prev, "%s", name);
            at = to;
        }
        snprintf(name, sizeof name, "%s.01.L", base);
        mmod(a, name, RMOD_FINGER);
    }
}

static void add_leg(Armature* a, const char* parent, float s, const char* pre, vec3 hip, vec3 knee, vec3 ankle,
                    vec3 ball, vec3 tip) {
    char n[5][TL_BONE_NAME_LEN];
    static const char* base[5] = { "thigh", "shin", "foot", "toe", "heel" };
    for (int i = 0; i < 5; i++) snprintf(n[i], sizeof n[i], "%s%s.L", pre, base[i]);
    (void)s;
    mb(a, n[0], hip, knee, parent, false);
    mb(a, n[1], hip, ankle, n[0], true);
    mb(a, n[2], hip, ball, n[1], true);
    mb(a, n[3], hip, tip, n[2], true);
    float w = 0.04f * s;
    vec3 heel = v3(ankle.x, ankle.y + 0.04f * s, 0.0f);
    mb(a, n[4], v3(heel.x - w, heel.y, heel.z), v3(heel.x + w, heel.y, heel.z), n[1], false);
    a->bones[armature_find_bone(a, n[4])].deform = false;
    mmod(a, n[0], RMOD_LEG);
}

// Every ".L" bone gets its ".R" mirror (joints, roll, parent's mirror, module).
static void mirror_left(Armature* a) {
    int n = a->bone_count;
    for (int b = 0; b < n; b++) a->bones[b].select = false;
    for (int b = 0; b < n; b++) {
        size_t l = strlen(a->bones[b].name);
        if (l > 2 && strcmp(a->bones[b].name + l - 2, ".L") == 0) a->bones[b].select = true;
    }
    armature_symmetrize(a, -1);
    for (int b = 0; b < a->bone_count; b++) a->bones[b].select = a->bones[b].select_head = a->bones[b].select_tail = false;
}

static void spine_and_head(Armature* a, float s, int bones, bool head) {
    static const float frac4[4] = { 0.21f, 0.25f, 0.27f, 0.27f };
    static const float frac3[3] = { 0.30f, 0.35f, 0.35f };
    mchain(a, "spine", v3(0, 0.06f * s, 1.00f * s), v3(0, 0.05f * s, 1.48f * s), bones, bones == 4 ? frac4 : frac3, "",
           false);
    // a gentle S curve
    for (int i = 1; i < bones; i++) {
        char name[TL_BONE_NAME_LEN];
        snprintf(name, sizeof name, "spine.%03d", i);
        int b = armature_find_bone(a, name);
        if (b > 0) {
            float y = (i == bones - 1 ? 0.035f : 0.025f) * s;
            a->bones[b].head.y = y;
            a->bones[a->bones[b].parent].tail.y = y;
        }
    }
    mmod(a, "spine", RMOD_SPINE);
    if (!head) return;
    char top[TL_BONE_NAME_LEN];
    snprintf(top, sizeof top, "spine.%03d", bones - 1);
    mb(a, "neck", v3(0, 0, 0), v3(0, 0.02f * s, 1.60f * s), top, true);
    mb(a, "head", v3(0, 0, 0), v3(0, 0.02f * s, 1.82f * s), "neck", true);
    mmod(a, "neck", RMOD_NECK);
}

// The face guides under the head (human proportions, the eye.L bone already there): lids around the eye, lips from the
// middle to the corners under the mouth marker, jaw, tongue, brows, cheeks and nose. The .L bones are mirrored later.
static vec3 face_dir_slerp(vec3 a, vec3 b, float t) {
    float d = clampf(v3_dot(a, b), -1.0f, 1.0f), th = acosf(d);
    if (th < 1e-5f) return a;
    float s = sinf(th);
    return v3_norm(v3_add(v3_scale(a, sinf((1.0f - t) * th) / s), v3_scale(b, sinf(t * th) / s)));
}

static void face_lid(Armature* a, const char* stem, vec3 eye, float r, vec3 in, vec3 mid, vec3 out, int n) {
    char name[TL_BONE_NAME_LEN], prev[TL_BONE_NAME_LEN] = "head";
    vec3 at = v3(0, 0, 0);
    for (int k = 0; k <= n; k++) {
        float u = (float)k / (float)n;
        vec3 d = u < 0.5f ? face_dir_slerp(in, mid, u * 2.0f) : face_dir_slerp(mid, out, u * 2.0f - 1.0f);
        vec3 p = v3_add(eye, v3_scale(d, r));
        if (k > 0) {
            if (k == 1) snprintf(name, sizeof name, "%s.L", stem);
            else snprintf(name, sizeof name, "%s.%03d.L", stem, k - 1);
            mb(a, name, at, p, prev, k > 1);
            snprintf(prev, sizeof prev, "%s", name);
        }
        at = p;
    }
}

// A chain through points: names stem, stem.001... with the side after the number (stem.L, stem.001.L).
static void face_chain(Armature* a, const char* stem, const char* side, const vec3* P, int n, const char* parent) {
    char name[TL_BONE_NAME_LEN], prev[TL_BONE_NAME_LEN];
    snprintf(prev, sizeof prev, "%s", parent);
    for (int k = 0; k < n; k++) {
        if (k == 0) snprintf(name, sizeof name, "%s%s", stem, side);
        else snprintf(name, sizeof name, "%s.%03d%s", stem, k, side);
        mb(a, name, P[k], P[k + 1], prev, k > 0);
        snprintf(prev, sizeof prev, "%s", name);
    }
}

static void add_face(Armature* a) {
    vec3 eye = v3(0.032f, -0.075f, 1.70f);
    if (armature_find_bone(a, "eye.L") < 0) {
        mb(a, "eye.L", eye, v3(eye.x, eye.y - 0.025f, eye.z), "head", false);
        mmod(a, "eye.L", RMOD_AIM);
    }
    vec3 in = v3_norm(v3(-0.65f, -0.75f, -0.08f)), out = v3_norm(v3(0.70f, -0.70f, 0.02f));
    face_lid(a, "lid.T", eye, 0.0135f, in, v3_norm(v3(0.0f, -0.80f, 0.60f)), out, 4);
    face_lid(a, "lid.B", eye, 0.0135f, in, v3_norm(v3(0.0f, -0.85f, -0.52f)), out, 4);
    mmod(a, "lid.T.L", RMOD_EYELID);
    mb(a, "jaw", v3(0.0f, -0.030f, 1.655f), v3(0.0f, -0.092f, 1.603f), "head", false);
    mmod(a, "jaw", RMOD_JAW);
    int m = mb(a, "mouth", v3(0.0f, -0.097f, 1.635f), v3(0.0f, -0.117f, 1.635f), "head", false);
    if (m >= 0) a->bones[m].deform = false;
    mmod(a, "mouth", RMOD_LIPS);
    static const vec3 top[3] = { { 0.0f, -0.104f, 1.641f }, { 0.012f, -0.101f, 1.6425f }, { 0.023f, -0.091f, 1.636f } };
    static const vec3 bot[3] = { { 0.0f, -0.102f, 1.628f }, { 0.011f, -0.099f, 1.6285f }, { 0.023f, -0.091f, 1.636f } };
    face_chain(a, "lip.T", ".L", top, 2, "mouth");
    face_chain(a, "lip.B", ".L", bot, 2, "mouth");
    static const vec3 tongue[4] = { { 0.0f, -0.040f, 1.632f }, { 0.0f, -0.058f, 1.633f }, { 0.0f, -0.073f, 1.634f },
                                    { 0.0f, -0.084f, 1.633f } };
    face_chain(a, "tongue", "", tongue, 3, "jaw");
    mmod(a, "tongue", RMOD_TONGUE);
    static const vec3 brow[4] = { { 0.012f, -0.094f, 1.722f }, { 0.028f, -0.093f, 1.728f }, { 0.045f, -0.087f, 1.726f },
                                  { 0.058f, -0.076f, 1.717f } };
    face_chain(a, "brow", ".L", brow, 3, "head");
    mmod(a, "brow.L", RMOD_BROW);
    static const vec3 cheek[3] = { { 0.040f, -0.087f, 1.668f }, { 0.050f, -0.082f, 1.650f }, { 0.052f, -0.072f, 1.632f } };
    face_chain(a, "cheek", ".L", cheek, 2, "head");
    mmod(a, "cheek.L", RMOD_CHEEK);
    static const vec3 nose[3] = { { 0.0f, -0.094f, 1.704f }, { 0.0f, -0.103f, 1.684f }, { 0.0f, -0.112f, 1.668f } };
    face_chain(a, "nose", "", nose, 2, "head");
    mmod(a, "nose", RMOD_NOSE);
}

void metarig_build(Armature* a, int preset) {
    float s = 1.0f;
    switch (preset) {
    case METARIG_HUMAN:
    case METARIG_HUMAN_FACE:
    case METARIG_HUMAN_SIMPLE: {
        bool full = preset != METARIG_HUMAN_SIMPLE;
        spine_and_head(a, s, full ? 4 : 3, true);
        const char* top = full ? "spine.003" : "spine.002";
        mb(a, "shoulder.L", v3(0.02f, 0.0f, 1.445f), v3(0.17f, 0.04f, 1.445f), top, false);
        mmod(a, "shoulder.L", RMOD_BASIC);
        add_arm(a, "shoulder.L", s, full);
        add_leg(a, "spine", s, "", v3(0.10f, 0.01f, 1.00f), v3(0.11f, -0.02f, 0.54f), v3(0.12f, 0.03f, 0.09f),
                v3(0.12f, -0.09f, 0.02f), v3(0.12f, -0.17f, 0.02f));
        if (full) {
            mb(a, "eye.L", v3(0.032f, -0.075f, 1.70f), v3(0.032f, -0.10f, 1.70f), "head", false);
            mmod(a, "eye.L", RMOD_AIM);
            if (preset == METARIG_HUMAN_FACE) add_face(a);
        } else {
            RigModule* m;
            if ((m = mmod_get(a, "upper_arm.L"))) m->twist = RTWIST_NONE;
            if ((m = mmod_get(a, "thigh.L"))) m->twist = RTWIST_NONE;
            if ((m = mmod_get(a, "spine"))) m->flags &= (uint16_t)~RMF_BBONES;
            if ((m = mmod_get(a, "neck"))) m->flags &= (uint16_t)~RMF_BBONES;
        }
        break;
    }
    case METARIG_QUADRUPED: {
        static const float frac[4] = { 0.25f, 0.25f, 0.25f, 0.25f };
        mchain(a, "spine", v3(0, 0.45f, 0.95f), v3(0, -0.30f, 1.02f), 4, frac, "", false);
        mmod(a, "spine", RMOD_SPINE);
        mb(a, "neck", v3(0, 0, 0), v3(0, -0.48f, 1.25f), "spine.003", true);
        mb(a, "head", v3(0, 0, 0), v3(0, -0.72f, 1.22f), "neck", true);
        mmod(a, "neck", RMOD_NECK);
        static const float tfrac[4] = { 0.30f, 0.27f, 0.23f, 0.20f };
        mchain(a, "tail", v3(0, 0.47f, 0.95f), v3(0, 1.05f, 0.80f), 4, tfrac, "spine", false);
        mmod(a, "tail", RMOD_CHAIN);
        add_leg(a, "spine.003", s, "front_", v3(0.14f, -0.25f, 0.92f), v3(0.15f, -0.19f, 0.55f), v3(0.15f, -0.26f, 0.13f),
                v3(0.15f, -0.31f, 0.03f), v3(0.15f, -0.37f, 0.02f));
        add_leg(a, "spine", s, "", v3(0.14f, 0.40f, 0.92f), v3(0.15f, 0.27f, 0.60f), v3(0.15f, 0.44f, 0.30f),
                v3(0.15f, 0.41f, 0.04f), v3(0.15f, 0.33f, 0.02f));
        break;
    }
    case METARIG_FACE:
        mb(a, "head", v3(0.0f, 0.02f, 1.60f), v3(0.0f, 0.02f, 1.82f), "", false);
        mmod(a, "head", RMOD_BASIC);
        add_face(a);
        break;
    case METARIG_ARM: add_arm(a, "", s, true); break;
    case METARIG_LEG:
        add_leg(a, "", s, "", v3(0.10f, 0.01f, 1.00f), v3(0.11f, -0.02f, 0.54f), v3(0.12f, 0.03f, 0.09f),
                v3(0.12f, -0.09f, 0.02f), v3(0.12f, -0.17f, 0.02f));
        break;
    case METARIG_SPINE: spine_and_head(a, s, 4, false); break;
    case METARIG_TAIL: {
        static const float frac[6] = { 0.22f, 0.20f, 0.18f, 0.16f, 0.13f, 0.11f };
        mchain(a, "tail", v3(0, 0, 0), v3(0, 0, 1.2f), 6, frac, "", false);
        // a slight arc, so the chain has a plane
        for (int b = 0; b < a->bone_count; b++) {
            float t = a->bones[b].tail.z / 1.2f;
            a->bones[b].tail.y = 0.15f * t * t;
            if (b + 1 < a->bone_count) a->bones[b + 1].head = a->bones[b].tail;
        }
        mmod(a, "tail", RMOD_CHAIN);
        break;
    }
    default:
        mb(a, "Bone", v3(0, 0, 0), v3(0, 0, 1), "", false);
        mmod(a, "Bone", RMOD_BASIC);
        break;
    }
    // Rolls: limb and finger chains on their bend (what the IK needs), then the right side from the left.
    for (int b = 0; b < a->bone_count; b++)
        if (a->bones[b].rigmod.type) autorig_fix_roll(a, b);
    mirror_left(a);
    a->active = -1;
    a->revision++;
    armature_update(a);
}

int scene_add_metarig(Scene* s, int preset, vec3 at) {
    int index = scene_add_armature(s, at);
    if (index < 0) return -1;
    Object* o = &s->objects[index];
    Armature* a = &s->armatures[o->armature];
    a->bone_count = 0;
    metarig_build(a, preset);
    if (a->bone_count == 0) metarig_build(a, METARIG_BASIC);
    scene_rename_object(s, index, "metarig");
    a->show_names = false;
    return index;
}


// ---------------------------------------------------------------------------
// Generate: the generator's state
// ---------------------------------------------------------------------------

typedef struct GenProp {
    char bone[TL_BONE_NAME_LEN];
    char name[TL_CURVE_PROP_LEN];
    int type;
    float value, min, max, soft_min, soft_max;
    char desc[TL_PROP_DESC_LEN];
} GenProp;

typedef struct GenVar {
    char name[TL_DRIVER_VAR_LEN];
    int type;                      // DVAR_SINGLE_PROP (a property of a rig bone) or DVAR_TRANSFORM
    char bone[TL_BONE_NAME_LEN];
    char prop[TL_CURVE_PROP_LEN];
    int transform, rot_mode, space;
    char bone2[TL_BONE_NAME_LEN];  // DVAR_DISTANCE: the second bone
} GenVar;

typedef struct GenDriver {
    char bone[TL_BONE_NAME_LEN];
    int channel;
    char prop[TL_CURVE_PROP_LEN];
    char expr[TL_DRIVER_EXPR_LEN];
    GenVar var[3];
    int nvar;
} GenDriver;

#define GEN_SPACES 6
typedef struct GenSpace { // a space switch, finished once every module exists (its targets may come later)
    char ctrl[TL_BONE_NAME_LEN];  // the control: it has the "Space" property
    char mch[TL_BONE_NAME_LEN];   // its parent MCH-..._space
    int count, def;
    const char* label[GEN_SPACES]; // msgids
    char target[GEN_SPACES][TL_BONE_NAME_LEN]; // "" = World
} GenSpace;

typedef struct GenBone {          // what the generator keeps per generated bone
    char parent[TL_BONE_NAME_LEN]; // by name, resolved at the end
    char pick[TL_BONE_NAME_LEN];   // mesh picking control of a DEF bone ("": the detected one)
    bool mirror_src;               // made by a left module whose right twin comes from Symmetrize
} GenBone;

typedef struct Gen {
    Scene* s;
    const Armature* meta;
    Armature g;
    GenBone* gb;
    int gb_cap;
    GenProp* props;
    int nprops, cprops;
    GenDriver* drv;
    int ndrv, cdrv;
    GenSpace* spaces;
    int nspaces, cspaces;
    // per meta bone
    char (*attach)[TL_BONE_NAME_LEN]; // the rig bone its children attach to
    int* coll_of;                     // the collection of its module's controls (-1)
    // per module id: the right twin's id (-1)
    int* twin_id;
    int twin_cap;
    int nmod, cur_module, cur_type;
    bool left_mode;
    int coll_def, coll_mch;
    float height;
    bool oom;
} Gen;

static bool grow_arr(void** p, int* cap, int need, size_t elem) {
    if (need <= *cap) return true;
    int n = *cap ? *cap * 2 : 64;
    while (n < need) n *= 2;
    void* q = realloc(*p, elem * (size_t)n);
    if (!q) return false;
    memset((char*)q + elem * (size_t)*cap, 0, elem * (size_t)(n - *cap));
    *p = q;
    *cap = n;
    return true;
}

// "upper_arm.L" -> stem "upper_arm", tail ".L"; "spine.001" -> "spine", ".001"; "thumb.01.L" -> "thumb", ".01.L". The
// side marker (.L .R _L _R -L -R) and the numbers after dots stay in the tail. Returns the side (0, 1 left, 2 right).
static int split_name(const char* name, char* stem, char* tail) {
    size_t len = strlen(name), end = len;
    int side = 0;
    if (end > 2 && (name[end - 2] == '.' || name[end - 2] == '_' || name[end - 2] == '-') &&
        (name[end - 1] == 'L' || name[end - 1] == 'R' || name[end - 1] == 'l' || name[end - 1] == 'r')) {
        side = (name[end - 1] | 0x20) == 'l' ? 1 : 2;
        end -= 2;
    }
    for (;;) { // ".NNN" segments
        size_t k = end;
        while (k > 0 && name[k - 1] >= '0' && name[k - 1] <= '9') k--;
        if (k == end || k <= 1 || name[k - 1] != '.') break;
        end = k - 1;
    }
    if (end == 0) {
        end = len;
        side = 0;
    }
    snprintf(stem, TL_BONE_NAME_LEN, "%.*s", (int)end, name);
    snprintf(tail, TL_BONE_NAME_LEN, "%s", name + end);
    return side;
}

static int name_side(const char* name) {
    char stem[TL_BONE_NAME_LEN], tail[TL_BONE_NAME_LEN];
    return split_name(name, stem, tail);
}

// prefix + stem + suffix + tail ("MCH-" "upper_arm" "_ik" ".L").
static void gname(char* out, const char* prefix, const char* meta_name, const char* suffix) {
    char stem[TL_BONE_NAME_LEN], tail[TL_BONE_NAME_LEN];
    split_name(meta_name, stem, tail);
    snprintf(out, TL_BONE_NAME_LEN, "%s%.40s%s%.12s", prefix, stem, suffix, tail);
}

// The same with only the side kept ("f_index.01.L" -> "f_index_ik.L").
static void gname_side(char* out, const char* prefix, const char* meta_name, const char* suffix) {
    char stem[TL_BONE_NAME_LEN], tail[TL_BONE_NAME_LEN];
    int side = split_name(meta_name, stem, tail);
    size_t tl = strlen(tail);
    snprintf(out, TL_BONE_NAME_LEN, "%s%.40s%s%s", prefix, stem, suffix, side ? tail + tl - 2 : "");
}

// Bone color sets (Blender's themes) by side (center, left, right) and use (0 main / IK, 1 FK, 2 tweak / extra).
static int side_color(int side, int use) {
    static const int sets[3][3] = { { 9, 2, 6 }, { 4, 7, 12 }, { 1, 5, 3 } };
    return sets[side >= 0 && side < 3 ? side : 0][use >= 0 && use < 3 ? use : 0];
}

static int mirror_color(int c) {
    static const int left[3] = { 4, 7, 12 }, right[3] = { 1, 5, 3 };
    for (int i = 0; i < 3; i++) {
        if (c == left[i]) return right[i];
        if (c == right[i]) return left[i];
    }
    return c;
}

static int gcoll(Gen* G, const char* name) {
    for (int i = 0; i < G->g.collection_count; i++)
        if (strcmp(G->g.collections[i].name, name) == 0) return i;
    return armature_collection_add(&G->g, name);
}

static float roll_auto(vec3 h, vec3 t) {
    vec3 d = v3_norm(v3_sub(t, h));
    return bone_roll_from_z(h, t, fabsf(d.z) > 0.7f ? v3(0, -1, 0) : v3(0, 0, 1));
}

// A generated bone. Pointers into G->g.bones change with every new bone: take them again by index.
static int gbone(Gen* G, const char* name, vec3 head, vec3 tail, float roll, const char* parent, bool connected,
                 int role, int kind, int index) {
    if (G->oom) return -1;
    if (v3_len(v3_sub(tail, head)) < 1e-6f) tail = v3_add(head, v3(0, 0, 0.01f));
    // name and parent often come from bname(): pointers into the bones that armature_add_bone moves
    char nm[TL_BONE_NAME_LEN], par[TL_BONE_NAME_LEN];
    snprintf(nm, sizeof nm, "%s", name ? name : "");
    snprintf(par, sizeof par, "%s", parent ? parent : "");
    name = nm;
    parent = par;
    int b = armature_add_bone(&G->g, name, head, tail);
    if (b < 0 || !grow_arr((void**)&G->gb, &G->gb_cap, b + 1, sizeof *G->gb)) {
        G->oom = true;
        return -1;
    }
    Bone* bone = &G->g.bones[b];
    bone->roll = roll;
    bone->connected = connected;
    bone->deform = role == RROLE_DEF;
    bone->rig_role = (uint8_t)role;
    bone->rig_kind = (uint8_t)kind;
    bone->rig_index = (uint8_t)index;
    bone->rig_module = (int16_t)G->cur_module;
    bone->rig_mtype = (uint8_t)G->cur_type;
    if (role == RROLE_DEF && G->coll_def >= 0) bone->collections |= 1u << G->coll_def;
    if (role == RROLE_MCH && G->coll_mch >= 0) bone->collections |= 1u << G->coll_mch;
    GenBone* gb = &G->gb[b];
    memset(gb, 0, sizeof *gb);
    snprintf(gb->parent, sizeof gb->parent, "%s", parent ? parent : "");
    gb->mirror_src = G->left_mode;
    return b;
}

static const char* bname(const Gen* G, int b) { return b >= 0 ? G->g.bones[b].name : ""; }

// A control: its shape (radius in meters), color and collection; the bone itself hides behind the shape.
static void gctrl(Gen* G, int b, int shape, float radius, int color, int coll) {
    if (b < 0) return;
    Bone* bone = &G->g.bones[b];
    float len = v3_len(v3_sub(bone->tail, bone->head));
    bone->shape = shape;
    bone->shape_scale = len > 1e-6f ? radius / (0.35f * len) : 1.0f;
    bone->shape_wire = true;
    bone->color = color;
    if (coll >= 0) bone->collections |= 1u << coll;
}

static BoneConstraint* gcon(Gen* G, int b, int type, const char* target, int* index) {
    if (b < 0) return NULL;
    int k = bone_constraint_add(&G->g.bones[b], type);
    if (k < 0) return NULL;
    if (index) *index = k;
    BoneConstraint* c = &G->g.bones[b].cons[k];
    if (target) snprintf(c->target, sizeof c->target, "%s", target);
    return c;
}

static GenProp* gprop(Gen* G, int b, const char* name, int type, float value, float min, float max, const char* desc) {
    if (b < 0 || !grow_arr((void**)&G->props, &G->cprops, G->nprops + 1, sizeof *G->props)) return NULL;
    GenProp* p = &G->props[G->nprops++];
    snprintf(p->bone, sizeof p->bone, "%s", G->g.bones[b].name);
    snprintf(p->name, sizeof p->name, "%s", name);
    p->type = type;
    p->value = value;
    p->min = p->soft_min = min;
    p->max = p->soft_max = max;
    snprintf(p->desc, sizeof p->desc, "%s", desc ? desc : "");
    return p;
}

// A driver on a channel of a rig bone; "con<k>" / "con<k>.w<j>" for constraint influences and Armature weights.
static GenDriver* gdriver(Gen* G, int b, int channel, const char* prop, const char* expr) {
    if (b < 0 || !grow_arr((void**)&G->drv, &G->cdrv, G->ndrv + 1, sizeof *G->drv)) return NULL;
    GenDriver* d = &G->drv[G->ndrv++];
    snprintf(d->bone, sizeof d->bone, "%s", G->g.bones[b].name);
    d->channel = channel;
    snprintf(d->prop, sizeof d->prop, "%s", prop ? prop : "");
    snprintf(d->expr, sizeof d->expr, "%s", expr);
    return d;
}

static void gvar_prop(GenDriver* d, const char* name, const Gen* G, int bone, const char* prop) {
    if (!d || d->nvar >= 3 || bone < 0) return;
    GenVar* v = &d->var[d->nvar++];
    snprintf(v->name, sizeof v->name, "%s", name);
    v->type = DVAR_SINGLE_PROP;
    snprintf(v->bone, sizeof v->bone, "%s", G->g.bones[bone].name);
    snprintf(v->prop, sizeof v->prop, "%s", prop);
}

// The distance between two bones' heads in the armature's space (the rig object's scale doesn't change it).
static void gvar_distance(GenDriver* d, const char* name, const Gen* G, int b0, int b1) {
    if (!d || d->nvar >= 3 || b0 < 0 || b1 < 0) return;
    GenVar* v = &d->var[d->nvar++];
    snprintf(v->name, sizeof v->name, "%s", name);
    v->type = DVAR_DISTANCE;
    snprintf(v->bone, sizeof v->bone, "%s", G->g.bones[b0].name);
    snprintf(v->bone2, sizeof v->bone2, "%s", G->g.bones[b1].name);
    v->space = DSPACE_POSE;
}

static void gvar_twist(GenDriver* d, const char* name, const Gen* G, int bone) {
    if (!d || d->nvar >= 3 || bone < 0) return;
    GenVar* v = &d->var[d->nvar++];
    snprintf(v->name, sizeof v->name, "%s", name);
    v->type = DVAR_TRANSFORM;
    snprintf(v->bone, sizeof v->bone, "%s", G->g.bones[bone].name);
    v->transform = DT_ROT_Y;
    v->rot_mode = DROT_SWING_TWIST_Y;
    v->space = DSPACE_TRANSFORM;
}

// The constraint's influence driven by a property of the holder bone: expr reads it as "v".
static void gdrive_influence(Gen* G, int b, int con, const char* expr, int holder, const char* prop) {
    char path[16];
    snprintf(path, sizeof path, "con%d", con);
    GenDriver* d = gdriver(G, b, CH_PROP, path, expr);
    gvar_prop(d, "v", G, holder, prop);
}

static GenSpace* gspace(Gen* G, int ctrl, int mch, int def) {
    if (ctrl < 0 || mch < 0 || !grow_arr((void**)&G->spaces, &G->cspaces, G->nspaces + 1, sizeof *G->spaces)) return NULL;
    GenSpace* sp = &G->spaces[G->nspaces++];
    memset(sp, 0, sizeof *sp);
    snprintf(sp->ctrl, sizeof sp->ctrl, "%s", bname(G, ctrl));
    snprintf(sp->mch, sizeof sp->mch, "%s", bname(G, mch));
    sp->def = def;
    return sp;
}

static void gspace_add(GenSpace* sp, const char* label, const char* target) {
    if (!sp || sp->count >= GEN_SPACES) return;
    sp->label[sp->count] = label;
    snprintf(sp->target[sp->count], sizeof sp->target[0], "%s", target);
    sp->count++;
}

// ---------------------------------------------------------------------------
// Generate: modules
// ---------------------------------------------------------------------------

typedef struct ModCtx {
    int bone;                     // the meta bone with the module
    const RigModule* m;
    int chain[TL_RIG_CHAIN], n;
    vec3 J[TL_RIG_CHAIN + 1];     // joints: the chain's heads, then the last tail
    float roll[TL_RIG_CHAIN];
    bool conn[TL_RIG_CHAIN];      // connected to the previous chain bone
    const char* name[TL_RIG_CHAIN];
    char parent[TL_BONE_NAME_LEN]; // the rig bone the module hangs from
    int side;
    int coll;                     // the collection of the parent's module (basic modules join it)
} ModCtx;

static float clamp_radius(const Gen* G, float r, float lo, float hi) { return clampf(r, lo * G->height, hi * G->height); }

static float seg_len(const ModCtx* M, int k) { return v3_len(v3_sub(M->J[k + 1], M->J[k])); }

static void set_attach(Gen* G, int meta_bone, int rig_bone) {
    if (rig_bone >= 0) snprintf(G->attach[meta_bone], sizeof G->attach[0], "%s", bname(G, rig_bone));
}

static void set_pick(Gen* G, int def, int ctrl) {
    if (def >= 0 && ctrl >= 0) snprintf(G->gb[def].pick, sizeof G->gb[def].pick, "%s", bname(G, ctrl));
}

static void gen_basic(Gen* G, ModCtx* M) {
    const Bone* src = &G->meta->bones[M->chain[0]];
    int coll = M->coll >= 0 ? M->coll : gcoll(G, TR("Extras"));
    int c = gbone(G, src->name, M->J[0], M->J[1], M->roll[0], M->parent, false, RROLE_CTRL, RK_BASIC, 0);
    gctrl(G, c, BSHAPE_CIRCLE, clamp_radius(G, seg_len(M, 0) * 0.35f, 0.02f, 0.1f), side_color(M->side, 0), coll);
    G->coll_of[M->bone] = coll;
    set_attach(G, M->chain[0], c);
    if (!(M->m->flags & RMF_DEFORM) || !src->deform) return;
    char n[TL_BONE_NAME_LEN];
    snprintf(n, sizeof n, "DEF-%.58s", src->name);
    int d = gbone(G, n, M->J[0], M->J[1], M->roll[0], M->parent, false, RROLE_DEF, RK_DEF, 0);
    gcon(G, d, CON_COPY_TRANSFORMS, bname(G, c), NULL);
    set_attach(G, M->chain[0], d);
}

static vec3 aim_target_point(const Bone* b, float dist) {
    vec3 y = v3_norm(v3_sub(b->tail, b->head));
    return v3_add(b->head, v3_scale(y, dist));
}

static void gen_aim(Gen* G, ModCtx* M) {
    const Bone* src = &G->meta->bones[M->chain[0]];
    float dist = 0.18f * G->height, len = seg_len(M, 0);
    vec3 y = v3_norm(v3_sub(M->J[1], M->J[0]));
    int coll = M->coll >= 0 ? M->coll : gcoll(G, TR("Cabeça"));
    G->coll_of[M->bone] = coll;
    int shared = -1;
    if (M->m->target[0]) {
        shared = armature_find_bone(&G->g, M->m->target);
        if (shared < 0) {
            // The middle of the targets of every eye that shares it (the mirrored ones too when only the left side is
            // in the meta-rig).
            vec3 sum = v3(0, 0, 0);
            int count = 0;
            for (int b = 0; b < G->meta->bone_count; b++) {
                const Bone* e = &G->meta->bones[b];
                if (e->rigmod.type != RMOD_AIM || strcmp(e->rigmod.target, M->m->target) != 0) continue;
                vec3 p = aim_target_point(e, dist);
                sum = v3_add(sum, p);
                count++;
                char mn[TL_BONE_NAME_LEN];
                bone_mirror_name(e->name, mn, sizeof mn);
                if (strcmp(mn, e->name) != 0 && armature_find_bone(G->meta, mn) < 0) {
                    sum = v3_add(sum, v3(-p.x, p.y, p.z));
                    count++;
                }
            }
            vec3 at = count ? v3_scale(sum, 1.0f / (float)count) : aim_target_point(src, dist);
            bool saved = G->left_mode;
            int saved_mod = G->cur_module;
            G->left_mode = false; // shared by both sides: not mirrored, in no module
            G->cur_module = -1;
            shared = gbone(G, M->m->target, at, v3_add(at, v3_scale(y, len * 2.0f)), 0.0f, M->parent, false, RROLE_CTRL,
                           RK_AIM_TARGET, 1);
            G->left_mode = saved;
            G->cur_module = saved_mod;
            gctrl(G, shared, BSHAPE_CIRCLE, 0.06f * G->height, side_color(0, 0), coll);
        }
    }
    char n[TL_BONE_NAME_LEN];
    gname(n, "", src->name, "_target");
    vec3 tp = aim_target_point(src, dist);
    int t = gbone(G, n, tp, v3_add(tp, v3_scale(y, len)), 0.0f, shared >= 0 ? bname(G, shared) : M->parent, false,
                  RROLE_CTRL, RK_AIM_TARGET, 0);
    gctrl(G, t, BSHAPE_CIRCLE, 0.02f * G->height, side_color(M->side, 0), coll);
    bool deform = (M->m->flags & RMF_DEFORM) && src->deform;
    snprintf(n, sizeof n, "%s%.58s", deform ? "DEF-" : "MCH-", src->name);
    int d = gbone(G, n, M->J[0], M->J[1], M->roll[0], M->parent, false, deform ? RROLE_DEF : RROLE_MCH, RK_AIM, 0);
    gcon(G, d, CON_DAMPED_TRACK, bname(G, t), NULL);
    set_pick(G, d, t);
    set_attach(G, M->chain[0], d);
}

static void gen_neck(Gen* G, ModCtx* M) {
    int n = M->n, last = n - 1;
    int coll = gcoll(G, TR("Cabeça"));
    G->coll_of[M->bone] = coll;
    int ctrl[8] = { -1, -1, -1, -1, -1, -1, -1, -1 }, def[8];
    for (int k = 0; k < last; k++) {
        ctrl[k] = gbone(G, M->name[k], M->J[k], M->J[k + 1], M->roll[k], k ? bname(G, ctrl[k - 1]) : M->parent,
                        k > 0 && M->conn[k], RROLE_CTRL, RK_FK, k);
        gctrl(G, ctrl[k], BSHAPE_CIRCLE, 0.05f * G->height, side_color(M->side, 1), coll);
    }
    char follow[TL_BONE_NAME_LEN];
    snprintf(follow, sizeof follow, "%s", last > 0 ? bname(G, ctrl[last - 1]) : M->parent);
    bool iso = M->m->flags & RMF_ISOLATE;
    int socket = -1;
    char nm[TL_BONE_NAME_LEN];
    if (iso) {
        gname(nm, "MCH-", M->name[last], "_socket");
        socket = gbone(G, nm, M->J[last], M->J[n], M->roll[last], "", false, RROLE_MCH, RK_SOCKET, 0);
    }
    int head = gbone(G, M->name[last], M->J[last], M->J[n], M->roll[last], iso ? bname(G, socket) : follow,
                     !iso && last > 0 && M->conn[last], RROLE_CTRL, RK_FK, last);
    gctrl(G, head, BSHAPE_CIRCLE, 0.07f * G->height, side_color(M->side, 0), coll);
    if (iso && socket >= 0) {
        // Armature: the neck (1 - isolate) and the root (isolate); then the location stays on the neck's end
        BoneConstraint* c = gcon(G, socket, CON_ARMATURE, NULL, NULL);
        if (c) {
            con_list_add(c, follow, 1.0f);
            con_list_add(c, "root", 0.0f);
        }
        GenDriver* d = gdriver(G, socket, CH_PROP, "con0.w0", "1 - v");
        gvar_prop(d, "v", G, head, "Isolate");
        d = gdriver(G, socket, CH_PROP, "con0.w1", "v");
        gvar_prop(d, "v", G, head, "Isolate");
        bool on_tail;
        int fb = armature_find_bone(&G->g, follow);
        if (last > 0) on_tail = fb >= 0 && v3_len(v3_sub(G->g.bones[fb].tail, M->J[last])) < 1e-4f;
        else { // the parent's tail: the meta parent tells
            int mp = G->meta->bones[M->chain[0]].parent;
            on_tail = mp >= 0 && v3_len(v3_sub(G->meta->bones[mp].tail, M->J[0])) < 1e-4f;
        }
        BoneConstraint* cl = on_tail ? gcon(G, socket, CON_COPY_LOCATION, follow, NULL) : NULL;
        if (cl) cl->head_tail = 1.0f;
        gprop(G, head, "Isolate", PROP_FLOAT, 0.0f, 0.0f, 1.0f,
              TR("Isolar a rotação da cabeça: 0 segue o pescoço, 1 segue a raiz"));
    }
    for (int k = 0; k < n; k++) {
        char dn[TL_BONE_NAME_LEN];
        snprintf(dn, sizeof dn, "DEF-%.58s", M->name[k]);
        def[k] = gbone(G, dn, M->J[k], M->J[k + 1], M->roll[k], k ? bname(G, def[k - 1]) : M->parent,
                       k > 0 && M->conn[k], RROLE_DEF, RK_DEF, k);
        int src = k < last ? ctrl[k] : head;
        gcon(G, def[k], CON_COPY_TRANSFORMS, bname(G, src), NULL);
        if ((M->m->flags & RMF_BBONES) && k < last && def[k] >= 0)
            G->g.bones[def[k]].bbone_segments = M->m->segments > 1 ? M->m->segments : 2;
        set_pick(G, def[k], src);
        set_attach(G, M->chain[k], def[k]);
    }
}

static vec3 dir_of(vec3 a, vec3 b) { return v3_norm(v3_sub(b, a)); }

// Spine: torso (at the pivot) > hips and chest, the spline through the hips' end, a tweak between them and the
// chest's end; FK controls from the hips up; the DEF chain follows the spline (IK_FK 0) or the FK controls (1).
static void gen_spine(Gen* G, ModCtx* M) {
    int n = M->n, p = M->m->pivot;
    if (p < 1) p = 1;
    if (p > n - 1) p = n - 1;
    bool fk = M->m->flags & RMF_FK;
    int coll = gcoll(G, TR("Torso")), coll_fk = fk ? gcoll(G, TR("Torso (FK)")) : -1;
    G->coll_of[M->bone] = coll;
    vec3* J = M->J;
    float total = 0.0f;
    for (int k = 0; k < n; k++) total += seg_len(M, k);
    float avg = total / (float)n;
    vec3 dp = dir_of(J[p - 1], J[p + 1]);
    vec3 tt = v3_add(J[p], v3_scale(dp, avg));
    int torso = gbone(G, "torso", J[p], tt, roll_auto(J[p], tt), M->parent, false, RROLE_CTRL, RK_MASTER, 0);
    gctrl(G, torso, BSHAPE_SQUARE, 0.13f * G->height, side_color(0, 0), coll);
    int hips = gbone(G, "hips", J[p], J[0], roll_auto(J[p], J[0]), bname(G, torso), false, RROLE_CTRL, RK_MASTER, 1);
    gctrl(G, hips, BSHAPE_CIRCLE, 0.09f * G->height, side_color(0, 1), coll);
    int chest = gbone(G, "chest", J[p], J[n], roll_auto(J[p], J[n]), bname(G, torso), false, RROLE_CTRL, RK_MASTER, 2);
    gctrl(G, chest, BSHAPE_CIRCLE, 0.10f * G->height, side_color(0, 1), coll);
    int base = gbone(G, "MCH-spine_base", J[0], v3_add(J[0], v3_scale(dir_of(J[0], J[1]), seg_len(M, 0) * 0.5f)),
                     M->roll[0], bname(G, hips), false, RROLE_MCH, RK_SPLINE, 0);
    int tweak = gbone(G, "spine_tweak", J[p], v3_add(J[p], v3_scale(dp, avg * 0.5f)), M->roll[p], "", false, RROLE_CTRL,
                      RK_TWEAK, 1);
    gctrl(G, tweak, BSHAPE_SPHERE, 0.025f * G->height, side_color(0, 2), coll);
    BoneConstraint* c = gcon(G, tweak, CON_ARMATURE, NULL, NULL); // halfway between the hips and the chest
    if (c) {
        con_list_add(c, bname(G, hips), 0.5f);
        con_list_add(c, bname(G, chest), 0.5f);
    }
    int top = gbone(G, "MCH-spine_top", J[n], v3_add(J[n], v3_scale(dir_of(J[n - 1], J[n]), seg_len(M, n - 1) * 0.5f)),
                    M->roll[n - 1], bname(G, chest), false, RROLE_MCH, RK_SPLINE, 2);
    // The spline reads the twist of its controls' channels: the top one takes the chest's twist (about the spine;
    // the hips' Y axis points down, so its twist adds) as a quaternion with w = 1 (normalized: tan of half the angle).
    GenDriver* d = gdriver(G, top, CH_ROT_Y, "", "tan((c + h) * 0.5)");
    gvar_twist(d, "c", G, chest);
    gvar_twist(d, "h", G, hips);
    int fkb[8] = { -1, -1, -1, -1, -1, -1, -1, -1 }, def[8];
    if (fk)
        for (int k = 0; k < n; k++) {
            char nm[TL_BONE_NAME_LEN];
            gname(nm, "", M->name[k], "_fk");
            fkb[k] = gbone(G, nm, J[k], J[k + 1], M->roll[k], k ? bname(G, fkb[k - 1]) : bname(G, hips), k > 0, RROLE_CTRL,
                           RK_FK, k);
            gctrl(G, fkb[k], BSHAPE_CIRCLE, 0.075f * G->height, side_color(0, 1), coll_fk);
        }
    for (int k = 0; k < n; k++) {
        char dn[TL_BONE_NAME_LEN];
        snprintf(dn, sizeof dn, "DEF-%.58s", M->name[k]);
        def[k] = gbone(G, dn, J[k], J[k + 1], M->roll[k], k ? bname(G, def[k - 1]) : bname(G, base), k > 0 && M->conn[k],
                       RROLE_DEF, RK_DEF, k);
        if (def[k] >= 0 && (M->m->flags & RMF_BBONES))
            G->g.bones[def[k]].bbone_segments = M->m->segments > 1 ? M->m->segments : 2;
        if (fk) { // the FK pose in FK mode only: in spline mode the chain follows its own parents (the twist adds up)
            int ci = -1;
            BoneConstraint* ct = gcon(G, def[k], CON_COPY_TRANSFORMS, bname(G, fkb[k]), &ci);
            if (ct) ct->influence = 0.0f;
            gdrive_influence(G, def[k], ci, "v", torso, "IK_FK");
        }
        set_pick(G, def[k], k < p ? hips : chest);
        set_attach(G, M->chain[k], def[k]);
    }
    int si = -1;
    c = gcon(G, def[n - 1], CON_SPLINE_IK, NULL, &si);
    if (c) {
        const char* names[3] = { bname(G, base), bname(G, tweak), bname(G, top) };
        con_list_set(c, names, 3);
        c->chain = n;
        c->list.y_scale = SPLINE_Y_FIT_CURVE;
        c->list.even = true; // the rest is exact only with even divisions (see settle_splines)
        c->list.use_ctrl_rot = true;
    }
    if (fk) {
        gdrive_influence(G, def[n - 1], si, "1 - v", torso, "IK_FK");
        gprop(G, torso, "IK_FK", PROP_FLOAT, 0.0f, 0.0f, 1.0f, TR("0: curva (torso, quadril, peito), 1: FK"));
    }
}

// Tail / tentacle: FK controls; with the spline, three controls (base, middle halfway between them, tip).
static void gen_chain(Gen* G, ModCtx* M) {
    int n = M->n;
    bool spline = (M->m->flags & RMF_SPLINE) && n >= 2;
    char cn[TL_BONE_NAME_LEN];
    snprintf(cn, sizeof cn, "%s%s", TR("Cauda"), M->side == 1 ? ".L" : M->side == 2 ? ".R" : "");
    int coll = gcoll(G, cn);
    G->coll_of[M->bone] = coll;
    vec3* J = M->J;
    int fk[TL_RIG_CHAIN], def[TL_RIG_CHAIN], base = -1, mid = -1, tip = -1;
    for (int k = 0; k < n; k++) {
        fk[k] = gbone(G, M->name[k], J[k], J[k + 1], M->roll[k], k ? bname(G, fk[k - 1]) : M->parent, k > 0 && M->conn[k],
                      RROLE_CTRL, RK_FK, k);
        gctrl(G, fk[k], BSHAPE_CIRCLE, clamp_radius(G, seg_len(M, k) * 0.45f, 0.012f, 0.06f), side_color(M->side, 1), coll);
    }
    char nm[TL_BONE_NAME_LEN];
    if (spline) {
        int q = n / 2;
        gname(nm, "", M->name[0], "_ik_base");
        base = gbone(G, nm, J[0], v3_add(J[0], v3_scale(dir_of(J[0], J[1]), seg_len(M, 0) * 0.5f)), M->roll[0], M->parent,
                     false, RROLE_CTRL, RK_SPLINE, 0);
        gname(nm, "", M->name[0], "_ik_tip");
        tip = gbone(G, nm, J[n], v3_add(J[n], v3_scale(dir_of(J[n - 1], J[n]), seg_len(M, n - 1) * 0.5f)), M->roll[n - 1],
                    M->parent, false, RROLE_CTRL, RK_SPLINE, 2);
        gname(nm, "", M->name[0], "_ik_mid");
        mid = gbone(G, nm, J[q], v3_add(J[q], v3_scale(dir_of(J[q - 1], J[q + 1]), seg_len(M, q) * 0.5f)), M->roll[q], "",
                    false, RROLE_CTRL, RK_SPLINE, 1);
        float r = clamp_radius(G, seg_len(M, 0) * 0.6f, 0.02f, 0.08f);
        gctrl(G, base, BSHAPE_CUBE, r, side_color(M->side, 0), coll);
        gctrl(G, mid, BSHAPE_SPHERE, r * 0.7f, side_color(M->side, 2), coll);
        gctrl(G, tip, BSHAPE_CUBE, r * 0.8f, side_color(M->side, 0), coll);
        BoneConstraint* c = gcon(G, mid, CON_ARMATURE, NULL, NULL);
        if (c) {
            con_list_add(c, bname(G, base), 0.5f);
            con_list_add(c, bname(G, tip), 0.5f);
        }
        gprop(G, base, "IK_FK", PROP_FLOAT, 0.0f, 0.0f, 1.0f, TR("0: curva (Spline IK), 1: FK"));
    }
    for (int k = 0; k < n; k++) {
        char dn[TL_BONE_NAME_LEN];
        snprintf(dn, sizeof dn, "DEF-%.58s", M->name[k]);
        def[k] = gbone(G, dn, J[k], J[k + 1], M->roll[k], k ? bname(G, def[k - 1]) : spline ? bname(G, base) : M->parent,
                       k > 0 && M->conn[k], RROLE_DEF, RK_DEF, k);
        int ci = -1;
        BoneConstraint* ct = gcon(G, def[k], CON_COPY_TRANSFORMS, bname(G, fk[k]), &ci);
        if (spline) {
            if (ct) ct->influence = 0.0f;
            gdrive_influence(G, def[k], ci, "v", base, "IK_FK");
            int third = k * 3 / n;
            set_pick(G, def[k], third == 0 ? base : third == 1 ? mid : tip);
        } else {
            set_pick(G, def[k], fk[k]);
        }
        if (def[k] >= 0 && (M->m->flags & RMF_BBONES))
            G->g.bones[def[k]].bbone_segments = M->m->segments > 1 ? M->m->segments : 2;
        set_attach(G, M->chain[k], def[k]);
    }
    if (spline) {
        int si = -1;
        BoneConstraint* c = gcon(G, def[n - 1], CON_SPLINE_IK, NULL, &si);
        if (c) {
            const char* names[3] = { bname(G, base), bname(G, mid), bname(G, tip) };
            con_list_set(c, names, 3);
            c->chain = n;
            c->list.y_scale = SPLINE_Y_FIT_CURVE;
            c->list.even = true;
            c->list.use_ctrl_rot = true;
        }
        gdrive_influence(G, def[n - 1], si, "1 - v", base, "IK_FK");
    }
}

// Finger: FK controls each under its curl MCH; the first control has Curl (and IK_FK with the IK option).
static void gen_finger(Gen* G, ModCtx* M) {
    int n = M->n;
    bool ik = (M->m->flags & RMF_IK) && n >= 2;
    int coll = gcoll(G, M->m->type == RMOD_TONGUE ? TR("Rosto") : TR("Dedos"));
    G->coll_of[M->bone] = coll;
    vec3* J = M->J;
    int curl[TL_RIG_CHAIN], fk[TL_RIG_CHAIN], ikb[TL_RIG_CHAIN], def[TL_RIG_CHAIN], tipc = -1;
    char nm[TL_BONE_NAME_LEN];
    for (int k = 0; k < n; k++) {
        gname(nm, "MCH-", M->name[k], "_curl");
        curl[k] = gbone(G, nm, J[k], J[k + 1], M->roll[k], k ? bname(G, fk[k - 1]) : M->parent, k > 0 && M->conn[k],
                        RROLE_MCH, RK_CURL, k);
        fk[k] = gbone(G, M->name[k], J[k], J[k + 1], M->roll[k], bname(G, curl[k]), false, RROLE_CTRL, RK_FK, k);
        gctrl(G, fk[k], BSHAPE_CIRCLE, clamp_radius(G, seg_len(M, k) * 0.5f, 0.005f, 0.03f), side_color(M->side, 1), coll);
    }
    // 80 degrees per phalanx at Curl 1, the way the finger already bends (else toward the bones' -Z): about X, w = 1
    // normalized (tan of half the angle)
    vec3 bend;
    float dir = -1.0f;
    if (n >= 2 && autorig_bend_axis(J[0], J[1], J[2], &bend))
        dir = v3_dot(rest_axis(&G->meta->bones[M->chain[0]], 0), bend) >= 0.0f ? 1.0f : -1.0f;
    char cexpr[48];
    snprintf(cexpr, sizeof cexpr, "tan(v * %.4f)", 0.698f * dir);
    for (int k = 0; k < n; k++) {
        GenDriver* d = gdriver(G, curl[k], CH_ROT_X, "", cexpr);
        gvar_prop(d, "v", G, fk[0], "Curl");
    }
    gprop(G, fk[0], "Curl", PROP_FLOAT, 0.0f, -1.0f, 1.0f, TR("Dobra o dedo inteiro: 1 fecha, -1 abre para trás"));
    if (ik) {
        for (int k = 0; k < n; k++) {
            gname(nm, "MCH-", M->name[k], "_ik");
            ikb[k] = gbone(G, nm, J[k], J[k + 1], M->roll[k], k ? bname(G, ikb[k - 1]) : M->parent, k > 0, RROLE_MCH, RK_IK, k);
        }
        gname_side(nm, "", M->name[0], "_ik");
        tipc = gbone(G, nm, J[n], v3_add(J[n], v3_scale(dir_of(J[n - 1], J[n]), seg_len(M, n - 1) * 0.6f)), M->roll[n - 1],
                     M->parent, false, RROLE_CTRL, RK_IK_CTRL, 0);
        gctrl(G, tipc, BSHAPE_CUBE, clamp_radius(G, seg_len(M, n - 1) * 0.5f, 0.006f, 0.03f), side_color(M->side, 0), coll);
        BoneConstraint* c = gcon(G, ikb[n - 1], CON_IK, bname(G, tipc), NULL);
        if (c) {
            c->chain = n;
            c->use_tail = true;
        }
        gprop(G, fk[0], "IK_FK", PROP_FLOAT, 1.0f, 0.0f, 1.0f, TR("0: IK, 1: FK"));
    }
    for (int k = 0; k < n; k++) {
        char dn[TL_BONE_NAME_LEN];
        snprintf(dn, sizeof dn, "DEF-%.58s", M->name[k]);
        def[k] = gbone(G, dn, J[k], J[k + 1], M->roll[k], k ? bname(G, def[k - 1]) : M->parent, k > 0 && M->conn[k],
                       RROLE_DEF, RK_DEF, k);
        gcon(G, def[k], CON_COPY_TRANSFORMS, bname(G, fk[k]), NULL);
        if (ik) {
            int ci = -1;
            BoneConstraint* c = gcon(G, def[k], CON_COPY_TRANSFORMS, bname(G, ikb[k]), &ci);
            if (c) c->influence = 0.0f;
            gdrive_influence(G, def[k], ci, "1 - v", fk[0], "IK_FK");
        }
        if (def[k] >= 0 && (M->m->flags & RMF_BBONES))
            G->g.bones[def[k]].bbone_segments = M->m->segments > 1 ? M->m->segments : 2;
        set_pick(G, def[k], fk[k]);
        set_attach(G, M->chain[k], def[k]);
    }
}

#include "autorig_face.inc"

// Arm / leg: FK controls and an MCH IK chain under a shared socket, blended by IK_FK into the DEF chain. The IK
// root first aims at the target (Damped Track) and turns its bend toward the pole (Locked Track): the IK then only
// bends about the joint's axis, so the elbow / knee stays a hinge and Snap FK -> IK is exact. The target stays within
// reach (Limit Distance), up to the stretch limit with IK_Stretch.
static void gen_limb(Gen* G, ModCtx* M) {
    const RigModule* m = M->m;
    bool leg = m->type == RMOD_LEG;
    int n = M->n;
    vec3* J = M->J;
    const char* limb = leg ? TR("Perna") : TR("Braço");
    char cn[TL_BONE_NAME_LEN], nm[TL_BONE_NAME_LEN];
    snprintf(cn, sizeof cn, "%s%s (IK)", limb, M->side == 1 ? ".L" : M->side == 2 ? ".R" : "");
    int cik = gcoll(G, cn);
    snprintf(cn, sizeof cn, "%s%s (FK)", limb, M->side == 1 ? ".L" : M->side == 2 ? ".R" : "");
    int cfk = gcoll(G, cn);
    G->coll_of[M->bone] = cfk;
    float L0 = seg_len(M, 0), L1 = seg_len(M, 1), L = L0 + L1;
    vec3 X0 = rest_axis(&G->meta->bones[M->chain[0]], 0), X;
    if (!autorig_bend_axis(J[0], J[1], J[2], &X)) X = X0;
    vec3 axis = dir_of(J[0], J[2]);
    vec3 u = v3_sub(J[1], J[0]);
    vec3 e = v3_sub(u, v3_scale(axis, v3_dot(u, axis)));
    if (v3_len(e) < 1e-4f * L) e = v3_cross(X, axis); // straight: the side the bone's roll gives
    e = v3_norm(e);
    vec3 P = v3_add(J[1], v3_scale(e, L0 * 1.2f));
    int track = v3_dot(e, v3_cross(X, axis)) >= 0.0f ? 2 : 5; // the aim bone's +Z or -Z faces the pole
    float ikfk = leg ? 0.0f : 1.0f;
    bool stretch = m->flags & RMF_STRETCH;

    gname(nm, "MCH-", M->name[0], "_socket");
    int socket = gbone(G, nm, J[0], v3_add(J[0], v3_scale(u, 0.25f)), M->roll[0], M->parent, false, RROLE_MCH, RK_SOCKET, 0);
    int fk[4] = { -1, -1, -1, -1 }, def[4] = { -1, -1, -1, -1 };
    for (int k = 0; k < n; k++) {
        gname(nm, "", M->name[k], "_fk");
        fk[k] = gbone(G, nm, J[k], J[k + 1], M->roll[k], bname(G, k ? fk[k - 1] : socket), k > 0 && M->conn[k], RROLE_CTRL,
                      RK_FK, k);
        gctrl(G, fk[k], BSHAPE_CIRCLE, clamp_radius(G, seg_len(M, k) * 0.3f, 0.02f, 0.06f), side_color(M->side, 1), cfk);
    }
    // the IK chain hangs from an aim bone running from its root to its tip: it points at the target and turns its bend
    // plane to the pole, so the chain starts bent in the right plane (an aimed root bone would start it straight)
    gname(nm, "MCH-", M->name[0], "_ik_aim");
    vec3 aim_z = v3_cross(X, axis);
    int aim = gbone(G, nm, J[0], J[2], bone_roll_from_z(J[0], J[2], aim_z), bname(G, socket), false, RROLE_MCH, RK_SOCKET, 1);
    gname(nm, "MCH-", M->name[0], "_ik");
    int ik0 = gbone(G, nm, J[0], J[1], M->roll[0], bname(G, aim), false, RROLE_MCH, RK_IK, 0);
    gname(nm, "MCH-", M->name[1], "_ik");
    int ik1 = gbone(G, nm, J[1], J[2], M->roll[1], bname(G, ik0), true, RROLE_MCH, RK_IK, 1);
    // the IK control under its space switch
    gname(nm, "MCH-", M->name[2], "_ik_space");
    int space = gbone(G, nm, J[2], J[3], M->roll[2], "", false, RROLE_MCH, RK_SPACE, 0);
    gname(nm, "", M->name[2], "_ik");
    int ikc = gbone(G, nm, J[2], J[3], M->roll[2], bname(G, space), false, RROLE_CTRL, RK_IK_CTRL, 0);
    gctrl(G, ikc, BSHAPE_CUBE, clamp_radius(G, seg_len(M, 2) * 0.45f, 0.03f, 0.07f), side_color(M->side, 0), cik);
    GenSpace* sp = gspace(G, ikc, space, 1);
    gspace_add(sp, N_("Mundo"), "");
    gspace_add(sp, N_("Raiz"), "root");
    gspace_add(sp, N_("Torso"), "torso");
    if (leg) gspace_add(sp, N_("Quadril"), "hips");
    else {
        gspace_add(sp, N_("Peito"), "chest");
        gspace_add(sp, N_("Cabeça"), "head");
    }
    // foot roll: heel > tip > ball pivots under the control
    int tparent = ikc, tip = -1;
    if (leg && n == 4 && (m->flags & RMF_FOOT_ROLL)) {
        int hb = leg_heel(G->meta, M->chain[1]);
        vec3 H = hb >= 0 ? v3_scale(v3_add(G->meta->bones[hb].head, G->meta->bones[hb].tail), 0.5f) : v3(J[2].x, J[2].y, J[4].z);
        vec3 T = J[4], B = J[3], fwd = v3_sub(T, H);
        fwd.z = 0.0f;
        fwd = v3_len(fwd) > 1e-6f ? v3_norm(fwd) : v3(0, -1, 0);
        float fl = 0.25f * v3_len(v3_sub(T, H));
        vec3 up = v3(0, 0, 1);
        gname(nm, "MCH-", M->name[2], "_heel");
        int heel = gbone(G, nm, H, v3_add(H, v3_scale(fwd, fl)), bone_roll_from_z(H, v3_add(H, fwd), up), bname(G, ikc),
                         false, RROLE_MCH, RK_ROLL, 0);
        gname(nm, "MCH-", M->name[2], "_tip");
        tip = gbone(G, nm, T, v3_add(T, v3_scale(fwd, fl)), bone_roll_from_z(T, v3_add(T, fwd), up), bname(G, heel), false,
                    RROLE_MCH, RK_ROLL, 1);
        gname(nm, "MCH-", M->name[2], "_ball");
        int ball = gbone(G, nm, B, v3_add(B, v3_scale(fwd, fl)), bone_roll_from_z(B, v3_add(B, fwd), up), bname(G, tip),
                         false, RROLE_MCH, RK_ROLL, 2);
        tparent = ball;
        // Roll < 0 rocks back on the heel, 0..30 degrees lifts the heel on the ball, above that the toe tip. Heel / Tip
        // / Ball add to their pivot. A rotation about the pivots' X with w = 1 (normalized): tan of half the angle.
        GenDriver* d = gdriver(G, heel, CH_ROT_X, "", "tan(radians(h - min(r, 0)) * 0.5)");
        gvar_prop(d, "r", G, ikc, "Roll");
        gvar_prop(d, "h", G, ikc, "Heel");
        d = gdriver(G, tip, CH_ROT_X, "", "tan(-radians(max(r - 30, 0) + t) * 0.5)");
        gvar_prop(d, "r", G, ikc, "Roll");
        gvar_prop(d, "t", G, ikc, "Tip");
        d = gdriver(G, ball, CH_ROT_X, "", "tan(-radians(clamp(r, 0, 30) + b) * 0.5)");
        gvar_prop(d, "r", G, ikc, "Roll");
        gvar_prop(d, "b", G, ikc, "Ball");
        GenProp* gp = gprop(G, ikc, "Roll", PROP_FLOAT, 0.0f, -180.0f, 180.0f,
                            TR("Rolar o pé (graus): negativo no calcanhar, até 30 na bola do pé, depois na ponta"));
        if (gp) gp->soft_min = -90.0f, gp->soft_max = 90.0f;
        static const char* const extra[3] = { "Heel", "Tip", "Ball" };
        static const char* const desc[3] = { N_("Girar no calcanhar (graus)"), N_("Girar na ponta do pé (graus)"),
                                             N_("Erguer o calcanhar na bola do pé (graus)") };
        for (int i = 0; i < 3; i++) {
            gp = gprop(G, ikc, extra[i], PROP_FLOAT, 0.0f, -180.0f, 180.0f, TR(desc[i]));
            if (gp) gp->soft_min = -90.0f, gp->soft_max = 90.0f;
        }
    }
    gname(nm, "MCH-", M->name[2], "_ik");
    int target = gbone(G, nm, J[2], J[3], M->roll[2], bname(G, tparent), false, RROLE_MCH, RK_IK, 2);
    // reach: within the chain's length from the socket (times the stretch limit, blended by IK_Stretch)
    if (stretch) {
        BoneConstraint* c = gcon(G, target, CON_LIMIT_DISTANCE, bname(G, socket), NULL);
        if (c) c->dist.distance = L * fmaxf(m->stretch_max, 1.0f);
    }
    int li = -1;
    BoneConstraint* lim = gcon(G, target, CON_LIMIT_DISTANCE, bname(G, socket), &li);
    if (lim) lim->dist.distance = L;
    if (stretch && lim) {
        lim->influence = 0.0f; // IK_Stretch starts at 1
        gdrive_influence(G, target, li, "1 - v", ikc, "IK_Stretch");
    }
    int toe_ik = -1;
    if (n == 4) {
        gname(nm, "", M->name[3], "_ik");
        toe_ik = gbone(G, nm, J[3], J[4], M->roll[3], bname(G, tip >= 0 ? tip : target), false, RROLE_CTRL, RK_TOE_IK, 3);
        gctrl(G, toe_ik, BSHAPE_CIRCLE, clamp_radius(G, seg_len(M, 3) * 0.5f, 0.015f, 0.05f), side_color(M->side, 0), cik);
    }
    // pole, under its own space switch
    gname(nm, "MCH-", M->name[0], "_pole_space");
    vec3 pt = v3_add(P, v3_scale(e, L0 * 0.2f));
    int pspace = gbone(G, nm, P, pt, 0.0f, "", false, RROLE_MCH, RK_SPACE, 1);
    gname(nm, "", M->name[0], "_pole");
    int pole = gbone(G, nm, P, pt, 0.0f, bname(G, pspace), false, RROLE_CTRL, RK_POLE, 0);
    gctrl(G, pole, BSHAPE_DIAMOND, 0.025f * G->height, side_color(M->side, 0), cik);
    sp = gspace(G, pole, pspace, 1);
    gspace_add(sp, N_("Mundo"), "");
    gspace_add(sp, N_("Raiz"), "root");
    gspace_add(sp, leg ? N_("Pé") : N_("Mão"), bname(G, ikc));
    // the aim bone points at the target and turns the bend to the pole
    gcon(G, aim, CON_DAMPED_TRACK, bname(G, target), NULL);
    BoneConstraint* lt = gcon(G, aim, CON_LOCKED_TRACK, bname(G, pole), NULL);
    if (lt) {
        lt->xform.up = 1; // Y locked
        lt->track = track;
    }
    // Then the two bones bend about the joint's axis by the law of cosines on the distance d from the socket to the
    // target: an exact two-bone IK (no iterations: it reaches and snaps exactly), the joint always a hinge. The angles
    // are relative to the rest; quaternions about X with w = 1 (normalized: tan of half the angle). Past the reach, the
    // chain stretches uniformly by d / L (the target's limit keeps d within the stretch limit, or L without stretch).
    {
        float sg = track == 2 ? 0.5f : -0.5f; // half the angle, toward the joint's side
        double d0 = v3_len(v3_sub(J[2], J[0]));
        double a0 = acos(clampf((float)((L0 * L0 + d0 * d0 - L1 * L1) / (2.0 * L0 * d0)), -1.0f, 1.0f));
        double b0 = acos(clampf((float)((L0 * L0 + L1 * L1 - d0 * d0) / (2.0 * L0 * L1)), -1.0f, 1.0f));
        char expr[TL_DRIVER_EXPR_LEN];
        snprintf(expr, sizeof expr, "tan(%.9g * (acos(clamp((%.9g + min(d, %.9g) ** 2) / (%.9g * min(d, %.9g)), -1, 1)) - %.9g))",
                 sg, L0 * L0 - L1 * L1, L, 2.0f * L0, L, a0);
        GenDriver* d = gdriver(G, ik0, CH_ROT_X, "", expr);
        gvar_distance(d, "d", G, socket, target);
        snprintf(expr, sizeof expr, "tan(%.9g * (acos(clamp((%.9g - min(d, %.9g) ** 2) / %.9g, -1, 1)) - %.9g))", sg,
                 L0 * L0 + L1 * L1, L, 2.0f * L0 * L1, b0);
        d = gdriver(G, ik1, CH_ROT_X, "", expr);
        gvar_distance(d, "d", G, socket, target);
        if (stretch)
            for (int ch = CH_SCALE_X; ch <= CH_SCALE_Z; ch++) {
                snprintf(expr, sizeof expr, "max(1, d / %.9g)", L);
                d = gdriver(G, ik0, ch, "", expr);
                gvar_distance(d, "d", G, socket, target);
            }
    }
    // the blend: FK always, the IK chain by 1 - IK_FK
    int iks[4] = { ik0, ik1, target, toe_ik };
    bool twist_bones = m->twist == RTWIST_BONES;
    for (int k = 0; k < n; k++) {
        bool tb = twist_bones && k < 2;
        char dn[TL_BONE_NAME_LEN];
        snprintf(dn, sizeof dn, "%s%.58s", tb ? "MCH-" : "DEF-", M->name[k]);
        def[k] = gbone(G, dn, J[k], J[k + 1], M->roll[k], k ? bname(G, def[k - 1]) : M->parent, k > 0 && M->conn[k],
                       tb ? RROLE_MCH : RROLE_DEF, RK_DEF, k);
        gcon(G, def[k], CON_COPY_TRANSFORMS, bname(G, fk[k]), NULL);
        int ci = -1;
        BoneConstraint* c = gcon(G, def[k], CON_COPY_TRANSFORMS, bname(G, iks[k]), &ci);
        if (c) c->influence = 1.0f - ikfk;
        gdrive_influence(G, def[k], ci, "1 - v", ikc, "IK_FK");
        if (stretch && k < 2) { // the stretched IK keeps the volume (the FK scale stays the animator's)
            c = gcon(G, def[k], CON_MAINTAIN_VOLUME, NULL, &ci);
            if (c) c->influence = 1.0f - ikfk;
            gdrive_influence(G, def[k], ci, "1 - v", ikc, "IK_FK");
        }
        if (def[k] >= 0 && m->twist == RTWIST_BBONE && k < 2)
            G->g.bones[def[k]].bbone_segments = m->segments > 1 ? m->segments : 2;
        int pk = fk[k];
        if (leg && k == 2) pk = ikc; // the leg is in IK: the foot picks its IK control
        if (leg && k == 3) pk = toe_ik;
        set_pick(G, def[k], pk);
        set_attach(G, M->chain[k], def[k]);
    }
    // twist bones: segments of the two limb bones, each turning about Y by a share of the next bone's twist
    if (twist_bones)
        for (int k = 0; k < 2; k++) {
            int segs = m->segments < 2 ? 2 : m->segments > 8 ? 8 : m->segments;
            for (int i = 0; i < segs; i++) {
                char suf[8];
                snprintf(suf, sizeof suf, ".%03d", i + 1);
                gname(nm, "DEF-", M->name[k], suf);
                vec3 d = v3_sub(J[k + 1], J[k]);
                int t = gbone(G, nm, v3_add(J[k], v3_scale(d, (float)i / segs)), v3_add(J[k], v3_scale(d, (float)(i + 1) / segs)),
                              M->roll[k], bname(G, def[k]), false, RROLE_DEF, RK_TWIST, i);
                BoneConstraint* c = gcon(G, t, CON_COPY_ROTATION, bname(G, def[k + 1]), NULL);
                if (c) {
                    c->axis[0] = c->axis[2] = false;
                    c->owner_space = c->target_space = CON_SPACE_LOCAL;
                    c->influence = ((float)i + 0.5f) / (float)segs;
                }
                set_pick(G, t, fk[k]);
            }
        }
    gprop(G, ikc, "IK_FK", PROP_FLOAT, ikfk, 0.0f, 1.0f, TR("0: IK, 1: FK"));
    if (stretch) gprop(G, ikc, "IK_Stretch", PROP_FLOAT, 1.0f, 0.0f, 1.0f, TR("O IK estica até o limite do módulo"));
}

// ---------------------------------------------------------------------------
// Generate: finishing the armature
// ---------------------------------------------------------------------------

// Space switches: the Armature constraint over the spaces that exist, the "Space" property (its description lists
// the spaces' names, "|" between them) and one driver per weight.
static void finish_spaces(Gen* G) {
    for (int i = 0; i < G->nspaces; i++) {
        GenSpace* sp = &G->spaces[i];
        int mch = armature_find_bone(&G->g, sp->mch), ctrl = armature_find_bone(&G->g, sp->ctrl);
        if (mch < 0 || ctrl < 0) continue;
        const char* label[GEN_SPACES];
        char target[GEN_SPACES][TL_BONE_NAME_LEN];
        int count = 0, def = 0;
        for (int k = 0; k < sp->count; k++) {
            if (sp->target[k][0] && armature_find_bone(&G->g, sp->target[k]) < 0) continue; // that module isn't there
            if (k == sp->def) def = count;
            label[count] = sp->label[k];
            snprintf(target[count], sizeof target[0], "%s", sp->target[k]);
            count++;
        }
        BoneConstraint* c = gcon(G, mch, CON_ARMATURE, NULL, NULL);
        if (!c) continue;
        char desc[TL_PROP_DESC_LEN] = "";
        int slot = 0;
        for (int k = 0; k < count; k++) {
            size_t l = strlen(desc);
            snprintf(desc + l, sizeof desc - l, "%s%s", k ? "|" : "", TR(label[k]));
            if (!target[k][0]) continue; // World: no target (every weight 0 leaves the bone as it is)
            con_list_add(c, target[k], k == def ? 1.0f : 0.0f);
            char path[16], expr[24];
            snprintf(path, sizeof path, "con0.w%d", slot++);
            snprintf(expr, sizeof expr, "v == %d", k);
            GenDriver* d = gdriver(G, mch, CH_PROP, path, expr);
            gvar_prop(d, "v", G, ctrl, "Space");
        }
        GenProp* p = gprop(G, ctrl, "Space", PROP_INT, (float)def, 0.0f, (float)(count - 1), desc);
        (void)p;
    }
}

// Parents by name; connected only when the head sits on the parent's tail. Names not found stay for a later pass.
static void resolve_parents(Gen* G, bool last) {
    for (int b = 0; b < G->g.bone_count; b++) {
        GenBone* gb = &G->gb[b];
        if (!gb->parent[0]) continue;
        int p = armature_find_bone(&G->g, gb->parent);
        if (p < 0 && !last) continue;
        Bone* bone = &G->g.bones[b];
        bone->parent = p >= 0 && p != b && !armature_bone_is_ancestor(&G->g, b, p) ? p : -1;
        bone->connected = bone->connected && bone->parent >= 0 &&
                          v3_len(v3_sub(G->g.bones[bone->parent].tail, bone->head)) < 1e-5f;
        gb->parent[0] = '\0';
    }
}

// "Braço.L (IK)" <-> "Braço.R (IK)": the side marker inside a collection's name.
static bool coll_mirror_name(const char* name, char* out, size_t cap) {
    snprintf(out, cap, "%s", name);
    for (char* p = out; p[0] && p[1]; p++)
        if (p[0] == '.' && (p[1] == 'L' || p[1] == 'R') && (p[2] == '\0' || p[2] == ' ')) {
            p[1] = p[1] == 'L' ? 'R' : 'L';
            return true;
        }
    return false;
}

static void mirror_name(const char* name, char* out) { bone_mirror_name(name, out, TL_BONE_NAME_LEN); }

// The right side: Symmetrize the bones of the left modules that have a twin, then their collections, colors, module
// ids, picking, properties and drivers.
static void mirror_right(Gen* G) {
    Armature* g = &G->g;
    int before = g->bone_count, any = 0;
    for (int b = 0; b < before; b++) {
        g->bones[b].select = G->gb[b].mirror_src;
        g->bones[b].select_head = g->bones[b].select_tail = false;
        any += G->gb[b].mirror_src;
    }
    if (!any) return;
    armature_symmetrize(g, -1);
    if (!grow_arr((void**)&G->gb, &G->gb_cap, g->bone_count, sizeof *G->gb)) {
        G->oom = true;
        return;
    }
    for (int b = before; b < g->bone_count; b++) memset(&G->gb[b], 0, sizeof G->gb[b]);
    for (int b = 0; b < before; b++) {
        g->bones[b].select = false;
        if (!G->gb[b].mirror_src) continue;
        char mn[TL_BONE_NAME_LEN];
        mirror_name(g->bones[b].name, mn);
        int m = armature_find_bone(g, mn);
        if (m < 0 || m == b) continue;
        Bone* d = &g->bones[m];
        const Bone* src = &g->bones[b];
        uint32_t bits = 0;
        for (int i = 0; i < g->collection_count; i++) {
            if (!(src->collections & (1u << i))) continue;
            char cn[TL_BONE_NAME_LEN];
            int j = coll_mirror_name(g->collections[i].name, cn, sizeof cn) ? gcoll(G, cn) : i;
            if (j >= 0) bits |= 1u << j;
        }
        d->collections = bits;
        d->color = mirror_color(src->color);
        int id = src->rig_module;
        d->rig_module = (int16_t)(id >= 0 && id < G->twin_cap && G->twin_id[id] >= 0 ? G->twin_id[id] : id);
        if (G->gb[b].pick[0]) mirror_name(G->gb[b].pick, G->gb[m].pick);
    }
    for (int b = 0; b < g->bone_count; b++) g->bones[b].select = g->bones[b].select_head = g->bones[b].select_tail = false;
    // properties and drivers of the mirrored bones
    int np = G->nprops;
    for (int i = 0; i < np; i++) {
        int b = armature_find_bone(g, G->props[i].bone);
        if (b < 0 || b >= before || !G->gb[b].mirror_src) continue;
        if (!grow_arr((void**)&G->props, &G->cprops, G->nprops + 1, sizeof *G->props)) break;
        GenProp* p = &G->props[G->nprops++];
        *p = G->props[i];
        mirror_name(G->props[i].bone, p->bone);
    }
    int nd = G->ndrv;
    for (int i = 0; i < nd; i++) {
        int b = armature_find_bone(g, G->drv[i].bone);
        if (b < 0 || b >= before || !G->gb[b].mirror_src) continue;
        if (!grow_arr((void**)&G->drv, &G->cdrv, G->ndrv + 1, sizeof *G->drv)) break;
        GenDriver* d = &G->drv[G->ndrv++];
        *d = G->drv[i];
        mirror_name(G->drv[i].bone, d->bone);
        for (int v = 0; v < d->nvar; v++) {
            mirror_name(G->drv[i].var[v].bone, d->var[v].bone);
            if (d->var[v].bone2[0]) mirror_name(G->drv[i].var[v].bone2, d->var[v].bone2);
        }
    }
}

#define IK_SETTLE_MAX 16
// Spline chains: the DEF rest becomes what the Spline IK gives at rest, so the rest pose moves nothing; their FK
// controls take the same rest. With the bones' proportions (the solver's default) the rest would be a fixed point
// where every bone's chord / arc ratio is the same, which a curve with straighter and more bent parts doesn't have
// (the joints only slide toward a degenerate chain); with even divisions the joints are simply at equal arc lengths
// of the rest curve. The curve is the solver's own sampled one (rig_eval.c: solve_spline).
#define SETTLE_STEPS 16 // rig_eval.c: SPLINE_STEPS
#define SETTLE_PTS (SETTLE_STEPS * (TL_CON_LIST_MAX - 1) + 1)
typedef struct SettleCurve {
    vec3 pts[SETTLE_PTS];
    float arc[SETTLE_PTS];
    int np;
    vec3 end_dir;
} SettleCurve;

static bool settle_curve(const Armature* g, const BoneConstraint* c, SettleCurve* sc) {
    int nc = con_list_count(c);
    if (nc < 2) return false;
    if (nc > TL_CON_LIST_MAX) nc = TL_CON_LIST_MAX;
    vec3 P[TL_CON_LIST_MAX], Y[TL_CON_LIST_MAX], hin[TL_CON_LIST_MAX], hout[TL_CON_LIST_MAX];
    for (int j = 0; j < nc; j++) {
        char nm[TL_BONE_NAME_LEN];
        con_list_get(c, j, nm);
        int b = armature_find_bone(g, nm);
        if (b < 0) return false;
        mat4 r = g->bones[b].rest; // the controls are at rest
        P[j] = v3(r.m[12], r.m[13], r.m[14]);
        Y[j] = v3(r.m[4], r.m[5], r.m[6]);
    }
    for (int j = 0; j < nc; j++) {
        vec3 dir;
        if (c->list.use_ctrl_rot && v3_len(Y[j]) > 1e-8f) dir = v3_norm(Y[j]);
        else {
            vec3 d = j == 0 ? v3_sub(P[1], P[0]) : j == nc - 1 ? v3_sub(P[j], P[j - 1]) : v3_sub(P[j + 1], P[j - 1]);
            dir = v3_len(d) > 1e-8f ? v3_norm(d) : v3(0, 0, 1);
        }
        float lin = j > 0 ? v3_len(v3_sub(P[j], P[j - 1])) / 3.0f : 0.0f;
        float lout = j < nc - 1 ? v3_len(v3_sub(P[j + 1], P[j])) / 3.0f : 0.0f;
        hin[j] = v3_sub(P[j], v3_scale(dir, lin));
        hout[j] = v3_add(P[j], v3_scale(dir, lout));
    }
    sc->np = 0;
    for (int sgm = 0; sgm < nc - 1; sgm++) {
        vec3 b0 = P[sgm], b1 = hout[sgm], b2 = hin[sgm + 1], b3 = P[sgm + 1];
        for (int i = sgm == 0 ? 0 : 1; i <= SETTLE_STEPS; i++) {
            float t = (float)i / SETTLE_STEPS, u = 1.0f - t;
            vec3 p = v3_add(v3_add(v3_scale(b0, u * u * u), v3_scale(b1, 3.0f * u * u * t)),
                            v3_add(v3_scale(b2, 3.0f * u * t * t), v3_scale(b3, t * t * t)));
            sc->arc[sc->np] = sc->np ? sc->arc[sc->np - 1] + v3_len(v3_sub(p, sc->pts[sc->np - 1])) : 0.0f;
            sc->pts[sc->np++] = p;
        }
    }
    if (sc->arc[sc->np - 1] < 1e-8f) return false;
    sc->end_dir = v3_norm(v3_sub(sc->pts[sc->np - 1], sc->pts[sc->np - 2]));
    return true;
}

static vec3 settle_at(const SettleCurve* sc, double u) {
    float len = sc->arc[sc->np - 1];
    if (u >= len) return v3_add(sc->pts[sc->np - 1], v3_scale(sc->end_dir, (float)(u - len)));
    int seg = 0;
    while (seg < sc->np - 2 && sc->arc[seg + 1] < u) seg++;
    float span = sc->arc[seg + 1] - sc->arc[seg], f = span > 0.0f ? (float)((u - sc->arc[seg]) / span) : 0.0f;
    return v3_add(sc->pts[seg], v3_scale(v3_sub(sc->pts[seg + 1], sc->pts[seg]), f));
}

// The joints of a chain at even divisions of the curve (what the solver does with even set).
static void settle_chain(Armature* g, const int* ch, int m, const BoneConstraint* c) {
    SettleCurve sc;
    if (m < 1 || !settle_curve(g, c, &sc)) return;
    double len = sc.arc[sc.np - 1];
    for (int i = 0; i < m; i++) {
        Bone* b = &g->bones[ch[i]];
        b->head = settle_at(&sc, len * (double)i / (double)m);
        b->tail = settle_at(&sc, len * (double)(i + 1) / (double)m);
    }
}

static void settle_splines(Gen* G) {
    Armature* g = &G->g;
    int chain[256], nc = 0;
    for (int b = 0; b < g->bone_count; b++)
        for (int k = 0; k < g->bones[b].con_count; k++) {
            const BoneConstraint* c = &g->bones[b].cons[k];
            if (c->type != CON_SPLINE_IK || c->influence <= 0.0f) continue;
            int ch[IK_SETTLE_MAX], m = 0;
            for (int j = b; j >= 0 && m < (c->chain > 0 ? c->chain : IK_SETTLE_MAX) && m < IK_SETTLE_MAX; j = g->bones[j].parent)
                ch[m++] = j;
            for (int i = 0; i < m / 2; i++) { // root first
                int t = ch[i];
                ch[i] = ch[m - 1 - i];
                ch[m - 1 - i] = t;
            }
            armature_update(g);
            settle_chain(g, ch, m, c);
            for (int i = 0; i < m && nc < 256; i++) chain[nc++] = ch[i];
        }
    if (!nc) return;
    // the rolls: what the solver gives at the settled joints (twice: the second round only confirms)
    for (int round = 0; round < 2; round++) {
        g->revision++;
        armature_update(g);
        for (int i = 0; i < nc; i++) {
            Bone* b = &g->bones[chain[i]];
            vec3 z = v3(b->pose.m[8], b->pose.m[9], b->pose.m[10]);
            b->roll = bone_roll_from_z(b->head, b->tail, z);
        }
    }
    // the FK controls of the same chains, and the connections the new joints may break
    for (int i = 0; i < nc; i++) {
        const Bone* d = &g->bones[chain[i]];
        for (int b = 0; b < g->bone_count; b++) {
            Bone* f = &g->bones[b];
            if (f->rig_kind == RK_FK && f->rig_module == d->rig_module && f->rig_index == d->rig_index && d->rig_module >= 0) {
                f->head = d->head;
                f->tail = d->tail;
                f->roll = d->roll;
            }
        }
    }
    for (int b = 0; b < g->bone_count; b++) {
        Bone* x = &g->bones[b];
        if (x->connected && (x->parent < 0 || v3_len(v3_sub(g->bones[x->parent].tail, x->head)) > 1e-5f)) x->connected = false;
    }
    g->revision++;
    armature_update(g);
}

// DEF and MCH go last in the collection list, hidden.
static void finish_collections(Gen* G) {
    Armature* g = &G->g;
    int order[TL_MAX_BONE_COLLECTIONS], n = 0;
    for (int i = 0; i < g->collection_count; i++)
        if (i != G->coll_def && i != G->coll_mch) order[n++] = i;
    if (G->coll_def >= 0) order[n++] = G->coll_def;
    if (G->coll_mch >= 0) order[n++] = G->coll_mch;
    int where[TL_MAX_BONE_COLLECTIONS];
    BoneCollection old[TL_MAX_BONE_COLLECTIONS];
    memcpy(old, g->collections, sizeof old);
    for (int i = 0; i < n; i++) {
        g->collections[i] = old[order[i]];
        where[order[i]] = i;
    }
    for (int b = 0; b < g->bone_count; b++) {
        uint32_t bits = 0, c = g->bones[b].collections;
        for (int i = 0; i < n; i++)
            if (c & (1u << i)) bits |= 1u << where[i];
        g->bones[b].collections = bits;
    }
    for (int i = 0; i < n; i++)
        g->collections[i].visible = !(order[i] == G->coll_def || order[i] == G->coll_mch);
    G->coll_def = G->coll_def >= 0 ? where[G->coll_def] : -1;
    G->coll_mch = G->coll_mch >= 0 ? where[G->coll_mch] : -1;
    g->collection_active = 0;
    rig_panel_auto_layout(g); // the rig panel: one row per group, .L | .R side by side, DEF and MCH not in it
}

// The character picker's buttons: the controls where they are seen from the front, IK controls and poles moved out a
// little so they don't sit on the FK ones.
void autorig_picker_layout(Armature* rig, bool reset_custom) {
    if (!rig || rig->bone_count == 0) return;
    vec3 lo = v3(1e9f, 1e9f, 1e9f), hi = v3(-1e9f, -1e9f, -1e9f);
    for (int b = 0; b < rig->bone_count; b++) {
        const Bone* x = &rig->bones[b];
        lo = v3(fminf(lo.x, fminf(x->head.x, x->tail.x)), fminf(lo.y, fminf(x->head.y, x->tail.y)),
                fminf(lo.z, fminf(x->head.z, x->tail.z)));
        hi = v3(fmaxf(hi.x, fmaxf(x->head.x, x->tail.x)), fmaxf(hi.y, fmaxf(x->head.y, x->tail.y)),
                fmaxf(hi.z, fmaxf(x->head.z, x->tail.z)));
    }
    float height = fmaxf(fmaxf(hi.z - lo.z, 0.6f * fmaxf(hi.x - lo.x, hi.y - lo.y)), 0.3f);
    for (int b = 0; b < rig->bone_count; b++) {
        Bone* x = &rig->bones[b];
        if (x->rig_role != RROLE_CTRL || (x->picker_custom && !reset_custom)) continue;
        vec3 mid = v3_scale(v3_add(x->head, x->tail), 0.5f);
        float sx = mid.x > 1e-4f ? 1.0f : mid.x < -1e-4f ? -1.0f : 0.0f, px = mid.x, pz = mid.z;
        switch (x->rig_kind) {
        case RK_IK_CTRL:
        case RK_TOE_IK: px += sx * 0.05f * height; break;
        case RK_POLE: px += sx * 0.09f * height; break;
        case RK_ROOT: pz = lo.z - 0.04f * height; break;
        case RK_MASTER: px += (x->rig_index == 1 ? -1.0f : x->rig_index == 2 ? 1.0f : 0.0f) * 0.06f * height; break;
        default: break;
        }
        x->picker[0] = px;
        x->picker[1] = pz;
        x->picker_custom = false;
    }
}

// ---------------------------------------------------------------------------
// Generate: into the rig object
// ---------------------------------------------------------------------------

static bool floats_equal(const float* a, const float* b, int n) { return memcmp(a, b, sizeof(float) * (size_t)n) == 0; }

// What a regenerate compares: everything Generate writes, without the pose, selection, visibility of the bone and the
// values the drivers write (influences, Armature weights).
static bool constraint_same(const BoneConstraint* a, const BoneConstraint* b) {
    BoneConstraint x = *a, y = *b;
    x.influence = y.influence = 0.0f;
    if (x.type == CON_ARMATURE) memset(x.list.weight, 0, sizeof x.list.weight), memset(y.list.weight, 0, sizeof y.list.weight);
    if (x.type == CON_CHILD_OF) x.childof.set_inverse = y.childof.set_inverse = false;
    return memcmp(&x, &y, sizeof x) == 0;
}

static bool bone_same(const Bone* a, const Bone* b) {
    if (strcmp(a->name, b->name) != 0 || a->parent != b->parent || a->connected != b->connected || a->deform != b->deform)
        return false;
    if (!floats_equal(&a->head.x, &b->head.x, 3) || !floats_equal(&a->tail.x, &b->tail.x, 3) || a->roll != b->roll) return false;
    if (a->color != b->color || a->shape != b->shape || a->shape_scale != b->shape_scale || a->shape_wire != b->shape_wire ||
        a->collections != b->collections || strcmp(a->pick_bone, b->pick_bone) != 0)
        return false;
    if (a->bbone_segments != b->bbone_segments || a->bbone_mapping != b->bbone_mapping ||
        memcmp(&a->bbone_rest, &b->bbone_rest, sizeof a->bbone_rest) != 0 ||
        memcmp(a->bbone_handle_type, b->bbone_handle_type, sizeof a->bbone_handle_type) != 0 ||
        memcmp(a->bbone_handle, b->bbone_handle, sizeof a->bbone_handle) != 0)
        return false;
    if (a->rig_role != b->rig_role || a->rig_kind != b->rig_kind || a->rig_index != b->rig_index ||
        a->rig_module != b->rig_module || a->rig_mtype != b->rig_mtype || a->con_count != b->con_count)
        return false;
    for (int k = 0; k < a->con_count; k++)
        if (!constraint_same(&a->cons[k], &b->cons[k])) return false;
    return true;
}

static bool props_same(const Scene* s, int obj, const Gen* G) {
    int n = 0;
    for (int i = 0; i < s->rig.prop_count; i++)
        if (s->rig.props[i].object == obj) n++;
    if (n != G->nprops) return false;
    for (int i = 0; i < G->nprops; i++) {
        const GenProp* gp = &G->props[i];
        int k = rig_prop_find(s, obj, gp->bone, gp->name);
        if (k < 0) return false;
        const CustomProp* p = &s->rig.props[k];
        if (p->type != gp->type || p->min != gp->min || p->max != gp->max || p->soft_min != gp->soft_min ||
            p->soft_max != gp->soft_max || strcmp(p->desc, gp->desc) != 0)
            return false;
    }
    return true;
}

static bool drivers_same(const Scene* s, int obj, const Gen* G) {
    int n = 0;
    for (int i = 0; i < s->rig.driver_count; i++)
        if (s->rig.drivers[i].object == obj) n++;
    if (n != G->ndrv) return false;
    for (int i = 0; i < G->ndrv; i++) {
        const GenDriver* gd = &G->drv[i];
        int k = rig_driver_find(s, obj, gd->bone, gd->channel, gd->prop);
        if (k < 0) return false;
        const Driver* d = &s->rig.drivers[k];
        if (d->type != DRIVER_EXPR || strcmp(d->expr, gd->expr) != 0 || d->var_count != gd->nvar || d->use_curve) return false;
        for (int v = 0; v < gd->nvar; v++) {
            const DriverVar* dv = &d->vars[v];
            const GenVar* gv = &gd->var[v];
            if (strcmp(dv->name, gv->name) != 0 || dv->type != gv->type || dv->t[0].object != obj ||
                strcmp(dv->t[0].bone, gv->bone) != 0)
                return false;
            if (gv->type == DVAR_SINGLE_PROP && (dv->t[0].channel != CH_PROP || strcmp(dv->t[0].prop, gv->prop) != 0)) return false;
            if (gv->type == DVAR_TRANSFORM && (dv->t[0].transform != gv->transform || dv->rot_mode != gv->rot_mode ||
                                              dv->t[0].space != gv->space))
                return false;
            if (gv->type == DVAR_DISTANCE && (dv->t[1].object != obj || strcmp(dv->t[1].bone, gv->bone2) != 0 ||
                                             dv->t[0].space != gv->space || dv->t[1].space != gv->space))
                return false;
        }
    }
    return true;
}

typedef struct OldValue {
    char bone[TL_BONE_NAME_LEN];
    char name[TL_CURVE_PROP_LEN];
    float value;
} OldValue;

static void write_props_drivers(Scene* s, int obj, const Gen* G) {
    // the values the animator set stay (by bone and name)
    OldValue* old = NULL;
    int nold = 0, cold = 0;
    for (int i = s->rig.prop_count - 1; i >= 0; i--) {
        const CustomProp* p = &s->rig.props[i];
        if (p->object != obj) continue;
        if (grow_arr((void**)&old, &cold, nold + 1, sizeof *old)) {
            snprintf(old[nold].bone, sizeof old[0].bone, "%s", p->bone);
            snprintf(old[nold].name, sizeof old[0].name, "%s", p->name);
            old[nold++].value = p->value;
        }
        rig_prop_remove(s, i);
    }
    for (int i = s->rig.driver_count - 1; i >= 0; i--)
        if (s->rig.drivers[i].object == obj) rig_driver_remove(s, i);
    for (int i = 0; i < G->nprops; i++) {
        const GenProp* gp = &G->props[i];
        int k = rig_prop_add(s, obj, gp->bone, gp->name, gp->type);
        if (k < 0) continue;
        CustomProp* p = &s->rig.props[k];
        snprintf(p->name, sizeof p->name, "%s", gp->name);
        p->min = gp->min;
        p->max = gp->max;
        p->soft_min = gp->soft_min;
        p->soft_max = gp->soft_max;
        p->def = gp->value;
        p->value = gp->value;
        for (int o = 0; o < nold; o++)
            if (strcmp(old[o].bone, gp->bone) == 0 && strcmp(old[o].name, gp->name) == 0) p->value = old[o].value;
        p->value = rig_prop_clamp(p, p->value);
        snprintf(p->desc, sizeof p->desc, "%s", gp->desc);
    }
    free(old);
    for (int i = 0; i < G->ndrv; i++) {
        const GenDriver* gd = &G->drv[i];
        int k = rig_driver_add(s, obj, gd->bone, gd->channel, gd->prop);
        if (k < 0) continue;
        Driver* d = &s->rig.drivers[k];
        d->type = DRIVER_EXPR;
        snprintf(d->expr, sizeof d->expr, "%s", gd->expr);
        d->var_count = gd->nvar;
        for (int v = 0; v < gd->nvar; v++) {
            DriverVar* dv = &d->vars[v];
            const GenVar* gv = &gd->var[v];
            memset(dv, 0, sizeof *dv);
            snprintf(dv->name, sizeof dv->name, "%s", gv->name);
            dv->type = gv->type;
            dv->rot_mode = gv->rot_mode;
            for (int t = 0; t < 2; t++) {
                dv->t[t].object = t ? -1 : obj;
                dv->t[t].channel = CH_LOC_X;
            }
            snprintf(dv->t[0].bone, sizeof dv->t[0].bone, "%s", gv->bone);
            if (gv->type == DVAR_SINGLE_PROP) {
                dv->t[0].channel = CH_PROP;
                snprintf(dv->t[0].prop, sizeof dv->t[0].prop, "%s", gv->prop);
            }
            dv->t[0].transform = gv->transform;
            dv->t[0].space = gv->space;
            if (gv->type == DVAR_DISTANCE) {
                dv->t[1].object = obj;
                snprintf(dv->t[1].bone, sizeof dv->t[1].bone, "%s", gv->bone2);
                dv->t[1].space = gv->space;
            }
        }
    }
    rig_touch(s);
}

// Moves the new bones into the rig armature: the pose, selection and visibility of bones that stay, the picker places
// the rigger moved and the collections' visibility carry over. Returns whether anything changed.
// The rigger's order of the collections and their rig panel layout (rig_panel.h) stay through a regenerate: the
// generated collections take the rig's order by name, and the panel settings of the ones it had.
static void keep_collection_layout(const Armature* A, Armature* g) {
    int at = 0;
    for (int i = 0; i < A->collection_count; i++)
        for (int j = at; j < g->collection_count; j++)
            if (strcmp(g->collections[j].name, A->collections[i].name) == 0) {
                armature_collection_move_to(g, j, at);
                g->collections[at].panel_show = A->collections[i].panel_show;
                g->collections[at].panel_row = A->collections[i].panel_row;
                at++;
                break;
            }
    if (at < g->collection_count) rig_panel_normalize(g); // new collections: rows of their own after the others
}

static bool write_bones(Armature* A, Gen* G, bool created) {
    Armature* g = &G->g;
    if (!created) keep_collection_layout(A, g);
    bool same = !created && A->bone_count == g->bone_count && A->collection_count == g->collection_count;
    for (int b = 0; same && b < g->bone_count; b++) same = bone_same(&A->bones[b], &g->bones[b]);
    for (int i = 0; same && i < g->collection_count; i++) same = strcmp(A->collections[i].name, g->collections[i].name) == 0;
    if (same) {
        for (int b = 0; b < g->bone_count; b++) // a moved picker button stays; the generated places follow the rig
            if (!A->bones[b].picker_custom) memcpy(A->bones[b].picker, g->bones[b].picker, sizeof g->bones[b].picker);
        return false;
    }
    char active[TL_BONE_NAME_LEN] = "";
    if (A->active >= 0 && A->active < A->bone_count) snprintf(active, sizeof active, "%s", A->bones[A->active].name);
    for (int b = 0; b < g->bone_count; b++) {
        Bone* nb = &g->bones[b];
        int ob = armature_find_bone(A, nb->name);
        if (ob < 0) continue;
        const Bone* o = &A->bones[ob];
        nb->loc = o->loc;
        memcpy(nb->quat, o->quat, sizeof nb->quat);
        nb->scale = o->scale;
        nb->bbone_pose = o->bbone_pose;
        nb->select = o->select;
        nb->hide = o->hide;
        if (o->picker_custom) {
            nb->picker_custom = true;
            memcpy(nb->picker, o->picker, sizeof nb->picker);
        }
        bone_copy_display(nb, o); // the rigger's custom shape and pose bone color (the generator sets neither)
    }
    for (int i = 0; i < g->collection_count; i++)
        for (int j = 0; j < A->collection_count; j++)
            if (strcmp(g->collections[i].name, A->collections[j].name) == 0) g->collections[i].visible = A->collections[j].visible;
    armature_rig_free(A);
    free(A->bones);
    A->bones = g->bones;
    A->bone_count = g->bone_count;
    A->bone_cap = g->bone_cap;
    g->bones = NULL;
    g->bone_count = g->bone_cap = 0;
    memcpy(A->collections, g->collections, sizeof A->collections);
    A->collection_count = g->collection_count;
    A->collection_active = g->collection_active;
    A->active = armature_find_bone(A, active);
    A->revision++;
    return true;
}

static int depth_of(const Armature* a, int b) {
    int d = 0;
    for (int p = a->bones[b].parent; p >= 0 && d <= a->bone_count; p = a->bones[p].parent) d++;
    return d;
}

static void gen_free(Gen* G) {
    armature_free(&G->g);
    free(G->gb);
    free(G->props);
    free(G->drv);
    free(G->spaces);
    free(G->attach);
    free(G->coll_of);
    free(G->twin_id);
}

static int find_rig_object(const Scene* s, const Armature* meta) {
    if (!meta->autorig_target[0]) return -1;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_ARMATURE || strcmp(o->name, meta->autorig_target) != 0) continue;
        const Armature* a = object_armature_c(s, o);
        if (a && a->autorig_rig) return i;
    }
    return -1;
}

int autorig_generate(Scene* s, int meta_object, AutoRigReport* rep) {
    bool prof = getenv("TLENDER_AUTORIG_PROFILE") != NULL;
    double tp = tl_time_seconds();
#define PROF(what) do { if (prof) { double t1 = tl_time_seconds(); printf("  autorig %-22s %.2f ms\n", what, (t1 - tp) * 1000.0); tp = t1; } } while (0)
    AutoRigReport scratch;
    if (!rep) rep = &scratch;
    memset(rep, 0, sizeof *rep);
    double t0 = tl_time_seconds();
    if (meta_object < 0 || meta_object >= s->object_count || s->objects[meta_object].type != OBJ_ARMATURE) {
        snprintf(rep->error, sizeof rep->error, "%s", TR("Selecione o meta-rig (uma armature com módulos)"));
        return -1;
    }
    const Armature* meta = object_armature_c(s, &s->objects[meta_object]);
    if (!meta || meta->bone_count == 0) {
        snprintf(rep->error, sizeof rep->error, "%s", TR("O meta-rig não tem ossos"));
        return -1;
    }
    if (meta->autorig_rig) {
        snprintf(rep->error, sizeof rep->error, "%s", TR("Esta armature é um rig gerado: gere a partir do meta-rig"));
        return -1;
    }
    AutorigIssue issues[64];
    int ni = autorig_validate(meta, issues, 64);
    for (int i = 0; i < ni && i < 64; i++) {
        if (issues[i].level == AUTORIG_ISSUE_ERROR) {
            snprintf(rep->error, sizeof rep->error, "%s: %s", meta->bones[issues[i].bone].name, issues[i].text);
            return -1;
        }
        rep->warnings++;
    }
    int nb = meta->bone_count;
    Gen G;
    memset(&G, 0, sizeof G);
    G.s = s;
    G.meta = meta;
    armature_init(&G.g);
    G.attach = calloc((size_t)nb, sizeof *G.attach);
    G.coll_of = malloc(sizeof *G.coll_of * (size_t)nb);
    int* covered = malloc(sizeof *covered * (size_t)nb);
    int* twin = malloc(sizeof *twin * (size_t)nb);
    int* order = malloc(sizeof *order * (size_t)nb);
    int* depth = malloc(sizeof *depth * (size_t)nb);
    uint8_t* skip = calloc((size_t)nb, 1);
    if (!G.attach || !G.coll_of || !covered || !twin || !order || !depth || !skip) {
        snprintf(rep->error, sizeof rep->error, "%s", TR("Memória insuficiente."));
        goto fail;
    }
    vec3 lo = v3(1e9f, 1e9f, 1e9f), hi = v3(-1e9f, -1e9f, -1e9f);
    for (int b = 0; b < nb; b++) {
        G.coll_of[b] = covered[b] = twin[b] = -1;
        const Bone* x = &meta->bones[b];
        lo = v3(fminf(lo.x, fminf(x->head.x, x->tail.x)), fminf(lo.y, fminf(x->head.y, x->tail.y)),
                fminf(lo.z, fminf(x->head.z, x->tail.z)));
        hi = v3(fmaxf(hi.x, fmaxf(x->head.x, x->tail.x)), fmaxf(hi.y, fmaxf(x->head.y, x->tail.y)),
                fmaxf(hi.z, fmaxf(x->head.z, x->tail.z)));
    }
    G.height = fmaxf(fmaxf(hi.z - lo.z, 0.6f * fmaxf(hi.x - lo.x, hi.y - lo.y)), 0.3f);
    G.coll_def = gcoll(&G, "DEF");
    G.coll_mch = gcoll(&G, "MCH");
    // the root
    G.cur_module = -1;
    int root = gbone(&G, "root", v3(0, 0, 0), v3(0, 0, 0.12f * G.height), 0.0f, "", false, RROLE_CTRL, RK_ROOT, 0);
    gctrl(&G, root, BSHAPE_CIRCLE, 0.45f * G.height, 13, gcoll(&G, TR("Raiz")));
    // coverage, then the twins (a left module whose ".R" mirror has the same type comes from Symmetrize)
    for (int b = 0; b < nb; b++) {
        int type = meta->bones[b].rigmod.type;
        if (type == RMOD_NONE) continue;
        int chain[TL_RIG_CHAIN];
        int n = autorig_module_chain(meta, b, chain, TL_RIG_CHAIN);
        for (int k = 0; k < n; k++)
            if (covered[chain[k]] < 0) covered[chain[k]] = b;
        if (type == RMOD_LEG && n >= 2) {
            int heel = leg_heel(meta, chain[1]);
            if (heel >= 0 && covered[heel] < 0) covered[heel] = b;
        }
        int ex[64];
        int ne = autorig_module_extra(meta, b, ex, 64);
        for (int k = 0; k < ne; k++)
            if (covered[ex[k]] < 0) covered[ex[k]] = b;
    }
    for (int b = 0; b < nb; b++) {
        bool module = meta->bones[b].rigmod.type != RMOD_NONE || covered[b] < 0;
        if (!module || name_side(meta->bones[b].name) != 1) continue;
        char mn[TL_BONE_NAME_LEN];
        mirror_name(meta->bones[b].name, mn);
        int m = armature_find_bone(meta, mn);
        if (m < 0) { // no right bone in the meta-rig: Symmetrize still makes the right side
            twin[b] = b;
            continue;
        }
        bool mmodule = meta->bones[m].rigmod.type != RMOD_NONE || covered[m] < 0;
        if (mmodule && meta->bones[m].rigmod.type == meta->bones[b].rigmod.type) {
            twin[b] = m;
            skip[m] = 1;
        }
    }
    for (int b = 0; b < nb; b++) {
        order[b] = b;
        depth[b] = depth_of(meta, b);
    }
    for (int i = 1; i < nb; i++) { // parents first (stable)
        int v = order[i], j = i - 1;
        while (j >= 0 && depth[order[j]] > depth[v]) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = v;
    }
    for (int oi = 0; oi < nb && !G.oom; oi++) {
        int b = order[oi];
        const Bone* mbone = &meta->bones[b];
        bool explicit_mod = mbone->rigmod.type != RMOD_NONE;
        if (skip[b] || (!explicit_mod && covered[b] >= 0)) continue;
        ModCtx M;
        memset(&M, 0, sizeof M);
        RigModule implicit;
        M.bone = b;
        if (explicit_mod) {
            M.m = &mbone->rigmod;
            M.n = autorig_module_chain(meta, b, M.chain, TL_RIG_CHAIN);
        } else {
            rig_module_defaults(&implicit, RMOD_BASIC);
            if (!mbone->deform) implicit.flags = 0;
            M.m = &implicit;
            M.chain[0] = b;
            M.n = 1;
        }
        for (int k = 0; k < M.n; k++) {
            const Bone* x = &meta->bones[M.chain[k]];
            M.J[k] = x->head;
            M.roll[k] = x->roll;
            M.conn[k] = k > 0 && x->connected;
            M.name[k] = x->name;
        }
        M.J[M.n] = meta->bones[M.chain[M.n - 1]].tail;
        int p = mbone->parent;
        snprintf(M.parent, sizeof M.parent, "%s", p >= 0 && G.attach[p][0] ? G.attach[p] : "root");
        M.coll = p >= 0 ? G.coll_of[p] : -1;
        M.side = name_side(mbone->name);
        G.cur_module = G.nmod++;
        G.cur_type = M.m->type;
        G.left_mode = twin[b] >= 0;
        if (!grow_arr((void**)&G.twin_id, &G.twin_cap, G.nmod + 1, sizeof *G.twin_id)) G.oom = true;
        else G.twin_id[G.cur_module] = -1;
        if (G.left_mode && !G.oom) G.twin_id[G.cur_module] = G.nmod++;
        switch (M.m->type) {
        case RMOD_SPINE: gen_spine(&G, &M); break;
        case RMOD_NECK: gen_neck(&G, &M); break;
        case RMOD_ARM:
        case RMOD_LEG: gen_limb(&G, &M); break;
        case RMOD_FINGER: gen_finger(&G, &M); break;
        case RMOD_CHAIN: gen_chain(&G, &M); break;
        case RMOD_AIM: gen_aim(&G, &M); break;
        case RMOD_JAW: gen_jaw(&G, &M); break;
        case RMOD_LIPS: gen_lips(&G, &M); break;
        case RMOD_EYELID: gen_eyelid(&G, &M); break;
        case RMOD_BROW:
        case RMOD_CHEEK:
        case RMOD_NOSE: gen_skin(&G, &M); break;
        case RMOD_TONGUE: gen_finger(&G, &M); break;
        default: gen_basic(&G, &M); break;
        }
        // the chain's bones (and a leg's heel) share the module's collection; the twin's attach by mirrored names
        for (int k = 0; k < nb; k++)
            if (covered[k] == b && k != b) {
                G.coll_of[k] = G.coll_of[b];
                if (!G.attach[k][0]) snprintf(G.attach[k], sizeof G.attach[0], "%s", G.attach[M.chain[M.n - 1]]);
            }
        if (twin[b] >= 0 && twin[b] != b)
            for (int k = 0; k < nb; k++) {
                if (covered[k] != b && k != b) continue;
                char mn[TL_BONE_NAME_LEN];
                mirror_name(meta->bones[k].name, mn);
                int mk = armature_find_bone(meta, mn);
                if (mk >= 0) mirror_name(G.attach[k], G.attach[mk]);
            }
    }
    G.left_mode = false;
    G.cur_module = -1;
    if (G.oom) {
        snprintf(rep->error, sizeof rep->error, "%s", TR("Memória insuficiente."));
        goto fail;
    }
    PROF("modules");
    finish_spaces(&G);
    resolve_parents(&G, false);
    PROF("spaces+parents");
    mirror_right(&G);
    resolve_parents(&G, true);
    PROF("mirror");
    settle_splines(&G);
    PROF("settle");
    finish_collections(&G);
    autorig_picker_layout(&G.g, true);
    // mesh picking: the detected controls, then the ones each module knows better
    PROF("collections+picker");
    meshpick_detect_controls(&G.g);
    for (int b = 0; b < G.g.bone_count; b++)
        if (G.gb[b].pick[0] && armature_find_bone(&G.g, G.gb[b].pick) >= 0)
            snprintf(G.g.bones[b].pick_bone, sizeof G.g.bones[b].pick_bone, "%s", G.gb[b].pick);
    G.g.mesh_pick = true;
    if (G.oom) {
        snprintf(rep->error, sizeof rep->error, "%s", TR("Memória insuficiente."));
        goto fail;
    }
    // the rig object: the one the meta-rig names, or a new one where the meta-rig is
    int rig = find_rig_object(s, meta);
    if (rig < 0) {
        int prev_active = s->active;
        uint8_t* sel = malloc((size_t)s->object_count + 1);
        for (int i = 0; sel && i < s->object_count; i++) sel[i] = s->objects[i].selected;
        int count = s->object_count;
        rig = scene_add_armature(s, s->objects[meta_object].loc);
        for (int i = 0; sel && i < count; i++) s->objects[i].selected = sel[i];
        free(sel);
        if (rig < 0) {
            snprintf(rep->error, sizeof rep->error, "%s", TR("Memória insuficiente."));
            goto fail;
        }
        s->objects[rig].selected = false;
        s->active = prev_active;
        meta = object_armature_c(s, &s->objects[meta_object]); // the armature array may have moved
        G.meta = meta;
        Object* ro = &s->objects[rig];
        const Object* mo = &s->objects[meta_object];
        ro->rot = mo->rot;
        ro->scale = mo->scale;
        char name[TL_NAME_LEN];
        snprintf(name, sizeof name, "RIG-%.58s", mo->name);
        scene_rename_object(s, rig, name);
        Armature* ra = object_armature(s, ro);
        ra->bone_count = 0;
        ra->show_shapes = true;
        rep->created = true;
    }
    Armature* A = object_armature(s, &s->objects[rig]);
    PROF("pick+object");
    bool changed = write_bones(A, &G, rep->created);
    A->autorig_rig = true;
    A->show_shapes = true;
    A->mesh_pick = true;
    bool pd = props_same(s, rig, &G) && drivers_same(s, rig, &G);
    PROF("write_bones+compare");
    if (!pd || changed) write_props_drivers(s, rig, &G);
    rep->unchanged = !changed && pd;
    Armature* ma = object_armature(s, &s->objects[meta_object]);
    snprintf(ma->autorig_target, sizeof ma->autorig_target, "%s", s->objects[rig].name);
    PROF("props_drivers");
    armature_update(A);
    PROF("armature_update");
    scene_update_world(s);
    PROF("update_world");
    for (int b = 0; b < A->bone_count; b++) {
        int role = A->bones[b].rig_role;
        rep->ctrl += role == RROLE_CTRL;
        rep->def += role == RROLE_DEF;
        rep->mch += role == RROLE_MCH;
    }
    rep->bones = A->bone_count;
    rep->modules = G.nmod;
    rep->props = G.nprops;
    rep->drivers = G.ndrv;
    rep->ms = (tl_time_seconds() - t0) * 1000.0;
    gen_free(&G);
    free(covered);
    free(twin);
    free(order);
    free(depth);
    free(skip);
    return rig;
fail:
    gen_free(&G);
    free(covered);
    free(twin);
    free(order);
    free(depth);
    free(skip);
    return -1;
}

// ---------------------------------------------------------------------------
// The face guides of an existing meta-rig (face_rig.h)
// ---------------------------------------------------------------------------

bool metarig_has_face(const Armature* a) {
    for (int b = 0; b < a->bone_count; b++)
        if (a->bones[b].rigmod.type >= RMOD_JAW && a->bones[b].rigmod.type <= RMOD_TONGUE) return true;
    return false;
}

// The guides at the template's place, then moved and scaled onto the meta-rig's head bone (the template's head runs
// from z 1.60 to 1.82); the new .L bones mirrored to the right.
int metarig_add_face(Armature* a) {
    if (metarig_has_face(a)) return 0;
    int head = armature_find_bone(a, "head");
    vec3 h0 = v3(0.0f, 0.02f, 1.60f);
    float scale = 1.0f;
    vec3 to = h0;
    if (head >= 0) {
        float len = v3_len(v3_sub(a->bones[head].tail, a->bones[head].head));
        scale = len > 1e-5f ? len / 0.22f : 1.0f;
        to = a->bones[head].head;
    } else {
        mb(a, "head", h0, v3(0.0f, 0.02f, 1.82f), "", false);
        mmod(a, "head", RMOD_BASIC);
    }
    int before = a->bone_count;
    bool had_eye = armature_find_bone(a, "eye.L") >= 0;
    add_face(a);
    for (int b = before; b < a->bone_count; b++) {
        Bone* x = &a->bones[b];
        x->head = v3_add(to, v3_scale(v3_sub(x->head, h0), scale));
        x->tail = v3_add(to, v3_scale(v3_sub(x->tail, h0), scale));
    }
    for (int b = 0; b < a->bone_count; b++) a->bones[b].select = a->bones[b].select_head = a->bones[b].select_tail = false;
    for (int b = before; b < a->bone_count; b++) {
        size_t l = strlen(a->bones[b].name);
        if (l > 2 && strcmp(a->bones[b].name + l - 2, ".L") == 0) {
            char mn[TL_BONE_NAME_LEN];
            bone_mirror_name(a->bones[b].name, mn, sizeof mn);
            if (armature_find_bone(a, mn) < 0) a->bones[b].select = true;
        }
    }
    armature_symmetrize(a, -1);
    for (int b = 0; b < a->bone_count; b++) a->bones[b].select = a->bones[b].select_head = a->bones[b].select_tail = false;
    (void)had_eye;
    a->revision++;
    armature_update(a);
    return a->bone_count - before;
}

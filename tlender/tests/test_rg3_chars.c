// Regressions of the retarget onto the user's characters (onda RG 3, notas-dev/onda-rg-3/retarget-personagens.md): each
// rig of the bug ("Delight", "Foxy", "Woman") had something of its own that broke the retarget with the window's
// defaults; each is made here as a synthetic rig with the same particularity (nothing of the user's files):
//   - a skirt of chains hanging from the hips (3 pairs reaching near the ground) and game names ("JNT_L_Shoulder" is the
//     upper arm, "JNT_L_Leg" the thigh, "JNT_Cog" the hips): the analyzer took the skirt for six legs and dropped every
//     role;
//   - an Auto-Rig Pro rig exported to FBX with its controls (every bone flagged as deforming, no constraints): the copies
//     of the legs (IK, FK, twist) were six legs too, the controls (c_spine_01.x) were taken for the skeleton, the arm
//     joint (arm_twist, unskinned) was missed for arm_stretch (which starts two thirds down), the FK controls were
//     posed and moved nothing, and the deforming pieces hang from the rig's trajectory (detached), some connected to a
//     control's tail;
//   - a rig of its own named with common words: "Arm.L.001" is the forearm (read as the arm's twist), "Leg" the thigh
//     (read as the shin), the foot a child of the root (an IK foot): the forearm and the thigh were missing and the foot
//     stayed at rest;
//   - a skin skeleton whose bones copy themselves from the animator's rig (another armature): the window took the skin
//     skeleton and nothing moved;
//   - an IK rig of its own (Source's bip_ names, IK on the shin and the forearm, the top bone aimed at a pole by an IK of
//     one bone, the hand and the foot copying their IK controls, stretching IK): the IK was not followed, and the
//     stretch of one frame fed the next (the rig blew up);
//   - a map an older analyzer saved in the file (no forearm, no thigh): the window kept it.
//   - legs in IK with a pole (Foxy's), and a file saved posed: the leg started away from the hips, the knee bent to
//     another side than the solve's, the pole jumped across the leg near a straight knee (test_rg3_ik_legs);
//   - the IK rig with "Stretch To" above the limb and an IK/FK switch of its own (Delight's arms): "Switch the rig to FK"
//     did not find the switch (test_rg3_stretch_switch).
// Included by test_am3.c after test_rg7_window.c (its helpers); tlender_tests rg-retarget runs it too.
#include "retarget_job.h"

// A bone by name, head, tail, parent name ("" none), connected.
static int rg3_bone(Armature* a, const char* name, vec3 h, vec3 t, const char* parent, bool connected) {
    int b = armature_add_bone(a, name, h, t);
    int p = parent && parent[0] ? armature_find_bone(a, parent) : -1;
    if (b >= 0 && p >= 0) armature_set_bone_parent(a, b, p, connected);
    return b;
}

static vec3 rg3_x(vec3 v, int side) { return side ? v3(-v.x, v.y, v.z) : v; }

// Fingers on a hand: thumb, index, middle, pinky, three segments each ("<prefix><finger>_<k><suffix>").
static void rg3_fingers(Armature* a, const char* hand, int side, const char* prefix, const char* suffix) {
    static const char* const names[4] = { "Thumb", "Index", "Middle", "Pinky" };
    static const float ys[4] = { -0.035f, -0.02f, 0.0f, 0.02f };
    const Bone* hb = &a->bones[armature_find_bone(a, hand)];
    for (int f = 0; f < 4; f++) {
        char prev[64] = "";
        snprintf(prev, sizeof prev, "%s", hand);
        for (int k = 0; k < 3; k++) {
            char name[64];
            snprintf(name, sizeof name, "%s%s_%d%s", prefix, names[f], k + 1, suffix);
            float x0 = fabsf(hb->tail.x) + 0.02f * (float)k, x1 = x0 + 0.02f;
            rg3_bone(a, name, rg3_x(v3(x0, ys[f], hb->tail.z), side), rg3_x(v3(x1, ys[f], hb->tail.z), side), prev, k > 0);
            snprintf(prev, sizeof prev, "%s", name);
        }
    }
}

// Where the body's joints are (1.75 m, T pose, facing -Y), the left side.
#define RG3_HIPS v3(0, 0, 1.0f)
#define RG3_CHEST v3(0, 0, 1.25f)
#define RG3_NECK v3(0, 0, 1.42f)
#define RG3_HEAD v3(0, 0, 1.52f)
#define RG3_CLAV v3(0.03f, 0, 1.40f)
#define RG3_SHOULDER v3(0.17f, 0, 1.40f)
#define RG3_ELBOW v3(0.45f, 0.01f, 1.40f)
#define RG3_WRIST v3(0.70f, 0, 1.40f)
#define RG3_HIP v3(0.1f, 0, 0.95f)
#define RG3_KNEE v3(0.1f, -0.015f, 0.52f)
#define RG3_ANKLE v3(0.1f, 0, 0.09f)
#define RG3_TOE v3(0.1f, -0.12f, 0.02f)

// A scene with the source (the library's SOMA skeleton walking, 1.6 m) and an armature object for the target.
typedef struct Rg3Scene {
    Scene s;
    int src, dst, mesh;
    Armature* a;
} Rg3Scene;

static bool rg3_scene(Rg3Scene* w) {
    memset(w, 0, sizeof *w);
    scene_init_empty(&w->s);
    w->s.fps = 30.0f;
    w->s.frame_start = 1, w->s.frame_end = 250;
    w->src = rgw_skeleton(&w->s, SKL_SOMA30, 1.6f, 2.0f);
    w->dst = scene_add_armature(&w->s, v3(0, 0, 0));
    w->a = w->dst >= 0 ? object_armature(&w->s, &w->s.objects[w->dst]) : NULL;
    if (w->src < 0 || !w->a) return false;
    rgw_key_walk(&w->s, w->src, SKL_SOMA30, 24, 30.0f);
    return true;
}

// A mesh deformed by the target, with a group (weight 1 on a vertex) for each name of the list.
static void rg3_skin(Rg3Scene* w, int armature, const char* const* names, int count) {
    w->mesh = scene_add_primitive(&w->s, PRIM_CUBE, v3(0, 0, 1));
    Object* o = &w->s.objects[w->mesh];
    o->deform_armature = armature;
    o->deform_modifier = true;
    Mesh* me = &w->s.meshes[o->mesh];
    for (int i = 0; i < count; i++) {
        int g = mesh_vgroup_add(me, names[i]);
        if (g >= 0 && me->vgroups[g].w) me->vgroups[g].w[0] = 1.0f;
    }
}

static vec3 rg3_world(const Scene* s, int obj, int role) {
    const Armature* a = object_armature((Scene*)s, (Object*)&s->objects[obj]);
    int b = a && a->charmap ? charmap_bone(a, a->charmap, role) : -1;
    return b >= 0 ? mat4_mul_point(object_matrix(&s->objects[obj]), bone_pose_head(&a->bones[b])) : v3(0, 0, 0);
}

// Bakes the source onto the target with the window's defaults (no foot holds: the limbs as the rotations make them)
// and returns the worst angle, over the frames, between each limb segment of the target and the source's (world).
static bool g_rg3_fk; // rg3_bake_limbs with "Switch the rig to FK"
static float rg3_bake_limbs(Rg3Scene* w, int* frames_out, float* stretch_out) {
    RetargetJob j;
    rtjob_init(&j);
    bool ok = rtjob_set_source(&j, &w->s, w->src) && rtjob_set_target(&j, &w->s, w->dst);
    j.params.foot_contact = false;
    j.rig_to_fk = g_rg3_fk;
    RetargetReport rep;
    int frames = ok ? rtjob_bake(&j, &w->s, NULL, 0, 0, &rep, NULL, NULL) : 0;
    if (frames_out) *frames_out = frames;
    static const int seg[8][2] = { { CR_UPPER_ARM_L, CR_FOREARM_L }, { CR_FOREARM_L, CR_HAND_L }, { CR_UPPER_ARM_R, CR_FOREARM_R }, { CR_FOREARM_R, CR_HAND_R },
                                   { CR_THIGH_L, CR_SHIN_L },        { CR_SHIN_L, CR_FOOT_L },    { CR_THIGH_R, CR_SHIN_R },        { CR_SHIN_R, CR_FOOT_R } };
    float worst = frames > 0 ? 0.0f : 999.0f, stretch = 0.0f;
    Armature* a = object_armature(&w->s, &w->s.objects[j.dst]);
    for (int f = j.frame_start; frames > 0 && f <= j.frame_end; f += 4) {
        anim_evaluate_scene(&w->s, (float)f);
        scene_update_world(&w->s);
        for (int k = 0; k < 8; k++) {
            vec3 a0 = rg3_world(&w->s, w->src, seg[k][0]), a1 = rg3_world(&w->s, w->src, seg[k][1]);
            vec3 b0 = rg3_world(&w->s, j.dst, seg[k][0]), b1 = rg3_world(&w->s, j.dst, seg[k][1]);
            float c = v3_dot(v3_norm(v3_sub(a1, a0)), v3_norm(v3_sub(b1, b0)));
            float e = acosf(fmaxf(-1.0f, fminf(1.0f, c))) / AM_DEG;
            if (getenv("RG3_DEBUG") && e > 2.0f) printf("      quadro %d: %s > %s a %.1f graus\n", f, charrole_code(seg[k][0]), charrole_code(seg[k][1]), (double)e);
            worst = fmaxf(worst, e);
            // the segment's length against its rest (a rig that stretches must not run away)
            int r0 = charmap_bone(a, a->charmap, seg[k][0]), r1 = charmap_bone(a, a->charmap, seg[k][1]);
            float rest = v3_len(v3_sub(a->bones[r1].head, a->bones[r0].head));
            stretch = fmaxf(stretch, fabsf(v3_len(v3_sub(b1, b0)) - rest) / fmaxf(rest, 1e-6f));
        }
    }
    if (stretch_out) *stretch_out = stretch;
    return worst;
}

static int rg3_role_bone(const Armature* a, int role) { return a->charmap ? charmap_bone(a, a->charmap, role) : -1; }
static bool rg3_is(const Armature* a, int role, const char* name) {
    int b = rg3_role_bone(a, role);
    return b >= 0 && strcmp(a->bones[b].name, name) == 0;
}

// --- A skirt and game names ------------------------------------------------------------------------------------------------------

static void test_rg3_skirt(void) {
    printf("RG3: saia de cadeias e nomes de jogo (JNT_L_Shoulder é o braço, JNT_L_Leg a coxa, JNT_Cog o quadril)\n");
    static Rg3Scene w;
    if (!rg3_scene(&w)) {
        CHECK(false, "cena");
        return;
    }
    Armature* a = w.a;
    rg3_bone(a, "JNT_Cog", RG3_HIPS, v3(0, 0, 0.9f), "", false);
    rg3_bone(a, "JNT_Spine_01", v3(0, 0, 1.1f), RG3_CHEST, "JNT_Cog", false);
    rg3_bone(a, "JNT_Spine_02", RG3_CHEST, RG3_NECK, "JNT_Spine_01", true);
    rg3_bone(a, "JNT_Neck", RG3_NECK, RG3_HEAD, "JNT_Spine_02", true);
    rg3_bone(a, "JNT_Head", RG3_HEAD, v3(0, 0, 1.72f), "JNT_Neck", true);
    for (int s = 0; s < 2; s++) {
        char n[8][32];
        const char* L = s ? "R" : "L";
        snprintf(n[0], 32, "JNT_%s_Clavicle", L), snprintf(n[1], 32, "JNT_%s_Shoulder", L), snprintf(n[2], 32, "JNT_%s_Elbow", L), snprintf(n[3], 32, "JNT_%s_Wrist", L);
        snprintf(n[4], 32, "JNT_%s_Leg", L), snprintf(n[5], 32, "JNT_%s_Knee", L), snprintf(n[6], 32, "JNT_%s_Ankle", L), snprintf(n[7], 32, "JNT_%s_Toe", L);
        rg3_bone(a, n[0], rg3_x(RG3_CLAV, s), rg3_x(RG3_SHOULDER, s), "JNT_Spine_02", false);
        rg3_bone(a, n[1], rg3_x(RG3_SHOULDER, s), rg3_x(RG3_ELBOW, s), n[0], true);
        rg3_bone(a, n[2], rg3_x(RG3_ELBOW, s), rg3_x(RG3_WRIST, s), n[1], true);
        rg3_bone(a, n[3], rg3_x(RG3_WRIST, s), rg3_x(v3(0.78f, 0, 1.40f), s), n[2], true);
        char pre[32];
        snprintf(pre, sizeof pre, "JNT_%s_Finger_", L);
        rg3_fingers(a, n[3], s, pre, "");
        rg3_bone(a, n[4], rg3_x(RG3_HIP, s), rg3_x(RG3_KNEE, s), "JNT_Cog", false);
        rg3_bone(a, n[5], rg3_x(RG3_KNEE, s), rg3_x(RG3_ANKLE, s), n[4], true);
        rg3_bone(a, n[6], rg3_x(RG3_ANKLE, s), rg3_x(RG3_TOE, s), n[5], true);
        rg3_bone(a, n[7], rg3_x(RG3_TOE, s), rg3_x(v3(0.1f, -0.18f, 0.02f), s), n[6], true);
    }
    // the skirt: three pairs of chains from the waist down to just above the ankles
    rg3_bone(a, "JNT_DressRoot", v3(0, 0, 1.08f), v3(0, 0, 1.2f), "JNT_Cog", false);
    static const float ys[3] = { -0.06f, 0.0f, 0.06f };
    for (int p = 0; p < 3; p++)
        for (int s = 0; s < 2; s++) {
            char prev[48] = "JNT_DressRoot";
            for (int k = 0; k < 3; k++) {
                char name[48];
                snprintf(name, sizeof name, "Dress_%c_%d_%d", s ? 'R' : 'L', p, k);
                float x0 = 0.08f + 0.04f * (float)k, x1 = x0 + 0.04f, z0 = 1.08f - 0.3f * (float)k, z1 = z0 - 0.3f;
                rg3_bone(a, name, rg3_x(v3(x0, ys[p], z0), s), rg3_x(v3(x1, ys[p], z1 < 0.17f ? 0.17f : z1), s), prev, k > 0);
                snprintf(prev, sizeof prev, "%s", name);
            }
        }
    armature_update(a);
    int how = -1;
    bool mapped = rtjob_map_armature(&w.s, w.dst, &how);
    int missing = a->charmap ? charmap_missing_main(a->charmap, NULL, 0) : 99;
    CHECK(mapped && missing == 0 && rg3_is(a, CR_HIPS, "JNT_Cog") && rg3_is(a, CR_UPPER_ARM_L, "JNT_L_Shoulder") && rg3_is(a, CR_FOREARM_L, "JNT_L_Elbow") &&
              rg3_is(a, CR_THIGH_L, "JNT_L_Leg") && rg3_is(a, CR_SHIN_L, "JNT_L_Knee") && rg3_is(a, CR_FOOT_R, "JNT_R_Ankle") && a->charmap->rig_class != CRC_NON_HUMAN,
          "a saia não vira seis pernas: %d papéis principais faltando, quadril %s, braço %s, coxa %s, classe %s", missing,
          rg3_role_bone(a, CR_HIPS) >= 0 ? a->bones[rg3_role_bone(a, CR_HIPS)].name : "-",
          rg3_role_bone(a, CR_UPPER_ARM_L) >= 0 ? a->bones[rg3_role_bone(a, CR_UPPER_ARM_L)].name : "-",
          rg3_role_bone(a, CR_THIGH_L) >= 0 ? a->bones[rg3_role_bone(a, CR_THIGH_L)].name : "-", a->charmap ? charmap_class_code(a->charmap->rig_class) : "-");
    float stretch = 0.0f;
    int frames = 0;
    float worst = rg3_bake_limbs(&w, &frames, &stretch);
    CHECK(frames > 0 && worst < 1.0f, "retargetado: braços e pernas na direção dos da fonte (pior %.2f graus, %d quadros)", (double)worst, frames);
    scene_clear(&w.s);
}

// --- Auto-Rig Pro exported to FBX with its controls ---------------------------------------------------------------------------------

static void test_rg3_arp_fbx(void) {
    printf("RG3: Auto-Rig Pro exportado em FBX com os controles (todos os ossos \"deform\", sem restrições)\n");
    static Rg3Scene w;
    if (!rg3_scene(&w)) {
        CHECK(false, "cena");
        return;
    }
    Armature* a = w.a;
    rg3_bone(a, "c_pos", v3(0, 0, 0), v3(0, -0.2f, 0), "", false);
    rg3_bone(a, "c_traj", v3(0, 0, 0), v3(0, -0.1f, 0), "c_pos", false);
    rg3_bone(a, "c_root_master.x", v3(0, 0, 0.82f), RG3_HIPS, "c_traj", false);
    rg3_bone(a, "c_root.x", RG3_HIPS, v3(0, 0, 0.82f), "c_root_master.x", false);
    rg3_bone(a, "root.x", RG3_HIPS, v3(0, 0, 0.82f), "c_root.x", false);
    // the spine: each deforming bone under its control, not under the bone below it
    rg3_bone(a, "c_spine_01.x", v3(0, 0, 1.0f), v3(0, 0, 1.15f), "c_root_master.x", false);
    rg3_bone(a, "spine_01.x", v3(0, 0, 1.0f), v3(0, 0, 1.15f), "c_spine_01.x", false);
    rg3_bone(a, "c_spine_02.x", v3(0, 0, 1.15f), RG3_NECK, "c_spine_01.x", false);
    rg3_bone(a, "spine_02.x", v3(0, 0, 1.15f), RG3_NECK, "c_spine_02.x", false);
    rg3_bone(a, "neck.x", RG3_NECK, RG3_HEAD, "spine_02.x", false);
    rg3_bone(a, "head.x", RG3_HEAD, v3(0, 0, 1.72f), "c_traj", false); // detached
    const char* skin[64];
    int ns = 0;
    skin[ns++] = "root.x", skin[ns++] = "spine_01.x", skin[ns++] = "spine_02.x", skin[ns++] = "neck.x", skin[ns++] = "head.x";
    static char names[2][24][40];
    for (int s = 0; s < 2; s++) {
        char (*n)[40] = names[s];
        const char* x = s ? "r" : "l";
        int k = 0;
#define RG3N(fmt) (snprintf(n[k], 40, fmt "%s", x), n[k++])
        const char* c_shoulder = RG3N("c_shoulder.");
        const char* shoulder = RG3N("shoulder.");
        const char* arm_twist = RG3N("arm_twist.");
        const char* arm_stretch = RG3N("arm_stretch.");
        const char* fore_stretch = RG3N("forearm_stretch.");
        const char* arm = RG3N("arm.");
        const char* forearm = RG3N("forearm.");
        const char* hand = RG3N("hand.");
        const char* c_thigh_b = RG3N("c_thigh_b.");
        const char* thigh_ik = RG3N("thigh_ik.");
        const char* leg_ik = RG3N("leg_ik.");
        const char* thigh_fk = RG3N("thigh_fk.");
        const char* leg_fk = RG3N("leg_fk.");
        const char* foot = RG3N("foot.");
        const char* toes = RG3N("toes_01.");
        const char* thigh_twist = RG3N("thigh_twist.");
        const char* thigh_stretch = RG3N("thigh_stretch.");
        const char* leg_stretch = RG3N("leg_stretch.");
#undef RG3N
        vec3 sh = rg3_x(RG3_SHOULDER, s), el = rg3_x(RG3_ELBOW, s), wr = rg3_x(RG3_WRIST, s);
        rg3_bone(a, c_shoulder, rg3_x(RG3_CLAV, s), sh, "spine_02.x", false);
        rg3_bone(a, shoulder, rg3_x(RG3_CLAV, s), sh, c_shoulder, false);
        rg3_bone(a, arm_twist, sh, v3_add(sh, v3_scale(v3_sub(el, sh), 1.0f / 3.0f)), c_shoulder, true);
        rg3_bone(a, arm_stretch, v3_add(sh, v3_scale(v3_sub(el, sh), 2.0f / 3.0f)), el, arm_twist, false);
        rg3_bone(a, fore_stretch, el, wr, "c_traj", false); // detached
        rg3_bone(a, arm, sh, el, c_shoulder, false);       // the helper chain the hand hangs from
        rg3_bone(a, forearm, el, wr, arm, true);
        rg3_bone(a, hand, wr, rg3_x(v3(0.78f, 0, 1.40f), s), forearm, true);
        rg3_fingers(a, hand, s, "", s ? ".r" : ".l");
        vec3 hp = rg3_x(RG3_HIP, s), kn = rg3_x(RG3_KNEE, s), an = rg3_x(RG3_ANKLE, s);
        rg3_bone(a, c_thigh_b, v3_add(hp, v3(0, 0, 0.05f)), hp, "root.x", false);
        rg3_bone(a, thigh_ik, hp, kn, c_thigh_b, true); // the copies of the leg, all in the same place
        rg3_bone(a, leg_ik, kn, an, thigh_ik, true);
        rg3_bone(a, thigh_fk, hp, kn, c_thigh_b, true);
        rg3_bone(a, leg_fk, kn, an, thigh_fk, true);
        rg3_bone(a, foot, an, rg3_x(RG3_TOE, s), leg_fk, true); // the foot at the FK leg's tail, connected
        rg3_bone(a, toes, rg3_x(RG3_TOE, s), rg3_x(v3(0.1f, -0.18f, 0.02f), s), foot, true);
        rg3_bone(a, thigh_twist, hp, v3_add(hp, v3_scale(v3_sub(kn, hp), 1.0f / 3.0f)), c_thigh_b, true);
        rg3_bone(a, thigh_stretch, v3_add(hp, v3_scale(v3_sub(kn, hp), 2.0f / 3.0f)), kn, thigh_twist, false);
        rg3_bone(a, leg_stretch, kn, an, "c_traj", false); // detached
        const char* skinned[] = { shoulder, arm_stretch, fore_stretch, hand, thigh_twist, thigh_stretch, leg_stretch, foot, toes };
        for (int i = 0; i < 9; i++) skin[ns++] = skinned[i];
    }
    for (int b = 0; b < a->bone_count; b++) a->bones[b].deform = true; // as the FBX importer flags them
    armature_update(a);
    rg3_skin(&w, w.dst, skin, ns);
    static unsigned char mask[512];
    bool by_skin = rtjob_skin_bones(&w.s, w.dst, mask);
    bool mapped = rtjob_map_armature(&w.s, w.dst, NULL);
    bool no_controls = true;
    for (int r = CR_HIPS; r < CR_COUNT && a->charmap; r++) no_controls = no_controls && !a->charmap->roles[r].control[0];
    CHECK(by_skin && mapped && rg3_is(a, CR_HIPS, "root.x") && rg3_is(a, CR_SPINE1, "spine_01.x") && rg3_is(a, CR_UPPER_ARM_L, "arm_twist.l") &&
              rg3_is(a, CR_FOREARM_L, "forearm_stretch.l") && rg3_is(a, CR_HAND_L, "hand.l") && rg3_is(a, CR_THIGH_R, "thigh_twist.r") &&
              rg3_is(a, CR_SHIN_R, "leg_stretch.r") && rg3_is(a, CR_FOOT_R, "foot.r") && no_controls,
          "pela pele: quadril root.x, coluna spine_01.x (não o controle), braço arm_twist (a junta), antebraço forearm_stretch, coxa thigh_twist, canela "
          "leg_stretch; nenhum controle (o FBX não os liga a nada): %s / %s / %s / %s",
          rg3_role_bone(a, CR_SPINE1) >= 0 ? a->bones[rg3_role_bone(a, CR_SPINE1)].name : "-",
          rg3_role_bone(a, CR_UPPER_ARM_L) >= 0 ? a->bones[rg3_role_bone(a, CR_UPPER_ARM_L)].name : "-",
          rg3_role_bone(a, CR_THIGH_R) >= 0 ? a->bones[rg3_role_bone(a, CR_THIGH_R)].name : "-", no_controls ? "sem controles" : "COM controles");
    int frames = 0;
    float stretch = 0.0f, worst = rg3_bake_limbs(&w, &frames, &stretch);
    CHECK(frames > 0 && worst < 1.0f, "retargetado: os pedaços soltos (sob c_traj, um preso na ponta do controle) vão às juntas; braços e pernas a %.2f graus da fonte",
          (double)worst);
    scene_clear(&w.s);
}

// --- Common words of a rig of its own: Arm.L.001, Leg, LowerLeg, the foot under the root -----------------------------------------

static void rg3_words_rig(Armature* a) {
    rg3_bone(a, "Root", v3(0, 0, 0), v3(0, -0.2f, 0), "", false);
    rg3_bone(a, "Pelvis", RG3_HIPS, v3(0, 0, 1.1f), "Root", false);
    rg3_bone(a, "Body", v3(0, 0, 1.1f), RG3_NECK, "Pelvis", true);
    rg3_bone(a, "Neck", RG3_NECK, RG3_HEAD, "Body", true);
    rg3_bone(a, "Head", RG3_HEAD, v3(0, 0, 1.72f), "Neck", true);
    rg3_bone(a, "Hip", v3(0, 0, 1.0f), v3(0, 0, 0.94f), "Pelvis", false);
    for (int s = 0; s < 2; s++) {
        char sh[16], arm[16], arm1[20], hand[16], leg[16], low[20], foot[16], toe[16];
        const char* x = s ? "R" : "L";
        snprintf(sh, 16, "Shoulder.%s", x), snprintf(arm, 16, "Arm.%s", x), snprintf(arm1, 20, "Arm.%s.001", x), snprintf(hand, 16, "Hand.%s", x);
        snprintf(leg, 16, "Leg.%s", x), snprintf(low, 20, "LowerLeg.%s", x), snprintf(foot, 16, "Foot.%s", x), snprintf(toe, 16, "Toe.%s", x);
        rg3_bone(a, sh, rg3_x(RG3_CLAV, s), rg3_x(RG3_SHOULDER, s), "Body", false);
        rg3_bone(a, arm, rg3_x(RG3_SHOULDER, s), rg3_x(RG3_ELBOW, s), sh, true);
        rg3_bone(a, arm1, rg3_x(RG3_ELBOW, s), rg3_x(RG3_WRIST, s), arm, true);
        rg3_bone(a, hand, rg3_x(RG3_WRIST, s), rg3_x(v3(0.78f, 0, 1.40f), s), arm1, true);
        rg3_fingers(a, hand, s, "", s ? ".R" : ".L");
        rg3_bone(a, leg, rg3_x(RG3_HIP, s), rg3_x(RG3_KNEE, s), "Hip", false);
        rg3_bone(a, low, rg3_x(RG3_KNEE, s), rg3_x(RG3_ANKLE, s), leg, true);
        rg3_bone(a, foot, rg3_x(RG3_ANKLE, s), rg3_x(RG3_TOE, s), "Root", false); // an IK foot: under the root
        rg3_bone(a, toe, rg3_x(RG3_TOE, s), rg3_x(v3(0.1f, -0.18f, 0.02f), s), foot, true);
    }
    armature_update(a);
}

static void test_rg3_words(void) {
    printf("RG3: rig próprio com palavras comuns (Arm.L.001, Leg e LowerLeg, o pé filho da raiz)\n");
    static Rg3Scene w;
    if (!rg3_scene(&w)) {
        CHECK(false, "cena");
        return;
    }
    Armature* a = w.a;
    rg3_words_rig(a);
    bool mapped = rtjob_map_armature(&w.s, w.dst, NULL);
    CHECK(mapped && rg3_is(a, CR_FOREARM_L, "Arm.L.001") && rg3_is(a, CR_THIGH_L, "Leg.L") && rg3_is(a, CR_SHIN_L, "LowerLeg.L") && rg3_is(a, CR_FOOT_R, "Foot.R") &&
              charmap_missing_main(a->charmap, NULL, 0) == 0,
          "Arm.L.001 é o antebraço, Leg.L a coxa, LowerLeg.L a canela (antebraço %s, coxa %s, canela %s)",
          rg3_role_bone(a, CR_FOREARM_L) >= 0 ? a->bones[rg3_role_bone(a, CR_FOREARM_L)].name : "-",
          rg3_role_bone(a, CR_THIGH_L) >= 0 ? a->bones[rg3_role_bone(a, CR_THIGH_L)].name : "-",
          rg3_role_bone(a, CR_SHIN_L) >= 0 ? a->bones[rg3_role_bone(a, CR_SHIN_L)].name : "-");
    int frames = 0;
    float stretch = 0.0f, worst = rg3_bake_limbs(&w, &frames, &stretch);
    CHECK(frames > 0 && worst < 1.0f && stretch < 0.01f, "retargetado: o pé filho da raiz vai ao tornozelo (pior %.2f graus, segmentos a %.2f%% do comprimento)",
          (double)worst, (double)(stretch * 100.0f));
    scene_clear(&w.s);
}

// --- A map an older analyzer saved -------------------------------------------------------------------------------------------------

static void test_rg3_stale_map(void) {
    printf("RG3: mapa antigo guardado no arquivo (sem antebraço e sem coxa)\n");
    static Rg3Scene w;
    if (!rg3_scene(&w)) {
        CHECK(false, "cena");
        return;
    }
    Armature* a = w.a;
    rg3_words_rig(a);
    CharMap* m = armature_charmap_ensure(a);
    // what the analyzer of before made of it: the shin on Leg, no thigh, no forearm
    charmap_set_role(m, CR_HIPS, "Pelvis", "", 0.7f, CSRC_NAMES);
    charmap_set_role(m, CR_SPINE1, "Body", "", 0.7f, CSRC_NAMES);
    charmap_set_role(m, CR_HEAD, "Head", "", 0.7f, CSRC_NAMES);
    for (int s = 0; s < 2; s++) {
        int d = s ? CR_CLAVICLE_R - CR_CLAVICLE_L : 0;
        charmap_set_role(m, CR_UPPER_ARM_L + d, s ? "Arm.R" : "Arm.L", "", 0.7f, CSRC_NAMES);
        charmap_set_role(m, CR_HAND_L + d, s ? "Hand.R" : "Hand.L", "", 0.7f, CSRC_NAMES);
        charmap_set_role(m, CR_SHIN_L + d, s ? "Leg.R" : "Leg.L", "", 0.7f, CSRC_NAMES);
        charmap_set_role(m, CR_FOOT_L + d, s ? "Foot.R" : "Foot.L", "", 0.7f, CSRC_NAMES);
    }
    charmap_set_role(m, CR_HAND_L, "Hand.L", "", 1.0f, CSRC_MANUAL); // picked by hand: stays
    int before = charmap_missing_main(m, NULL, 0);
    RetargetJob j;
    rtjob_init(&j);
    bool ok = rtjob_set_target(&j, &w.s, w.dst);
    int after = charmap_missing_main(a->charmap, NULL, 0);
    CHECK(ok && before == 4 && after == 0 && rg3_is(a, CR_FOREARM_L, "Arm.L.001") && rg3_is(a, CR_THIGH_R, "Leg.R") && a->charmap->roles[CR_HAND_L].source == CSRC_MANUAL,
          "a janela analisa de novo um mapa com papéis principais faltando (%d antes, %d depois) e guarda o que foi escolhido à mão", before, after);
    scene_clear(&w.s);
}

// --- A skin skeleton that follows the animator's rig --------------------------------------------------------------------------------

static void test_rg3_driven_skin(void) {
    printf("RG3: esqueleto da pele que copia o rig de animação (outra armature)\n");
    static Rg3Scene w;
    if (!rg3_scene(&w)) {
        CHECK(false, "cena");
        return;
    }
    // the animator's rig: the target armature; the skin skeleton: another one, every bone copying the rig's
    rg3_words_rig(w.a);
    int skin = scene_add_armature(&w.s, v3(0, 0, 0));
    Armature* sa = object_armature(&w.s, &w.s.objects[skin]);
    for (int b = 0; b < w.a->bone_count; b++) {
        const Bone* rb = &w.a->bones[b];
        char name[64];
        snprintf(name, sizeof name, "JNT_%s", rb->name);
        int nb = armature_add_bone(sa, name, rb->head, rb->tail);
        int k = bone_constraint_add(&sa->bones[nb], CON_COPY_TRANSFORMS);
        snprintf(sa->bones[nb].cons[k].target_obj, sizeof sa->bones[nb].cons[k].target_obj, "%s", w.s.objects[w.dst].name);
        snprintf(sa->bones[nb].cons[k].target, sizeof sa->bones[nb].cons[k].target, "%s", rb->name);
    }
    armature_update(sa);
    const char* skinned[] = { "JNT_Pelvis", "JNT_Body", "JNT_Head", "JNT_Arm.L", "JNT_Leg.L" };
    rg3_skin(&w, skin, skinned, 5);
    int guess = rtjob_suggest_target(&w.s, w.src);
    RetargetJob j;
    rtjob_init(&j);
    bool ok = rtjob_set_source(&j, &w.s, w.src) && rtjob_set_target(&j, &w.s, skin);
    CHECK(rtjob_driver(&w.s, skin) == w.dst && guess == w.dst && ok && j.dst == w.dst,
          "o destino vira o rig que a pele copia (sugerido %d, escolhido %d, o rig é %d)", guess, j.dst, w.dst);
    scene_clear(&w.s);
}

// --- An IK rig of its own -------------------------------------------------------------------------------------------------------------

static void test_rg3_own_ik(void) {
    printf("RG3: rig de IK próprio (IK na canela e no antebraço, polo pelo IK de um osso, mão e pé copiando os controles, IK que estica)\n");
    static Rg3Scene w;
    if (!rg3_scene(&w)) {
        CHECK(false, "cena");
        return;
    }
    Armature* a = w.a;
    rg3_bone(a, "Root", v3(0, 0, 0), v3(0, 0, 0.2f), "", false);
    rg3_bone(a, "Cog", RG3_HIPS, v3(0, 0, 0.92f), "Root", false);
    rg3_bone(a, "Spine_01", v3(0, 0, 1.08f), RG3_CHEST, "Cog", false);
    rg3_bone(a, "Spine_02", RG3_CHEST, RG3_NECK, "Spine_01", true);
    rg3_bone(a, "Neck", RG3_NECK, RG3_HEAD, "Spine_02", true);
    rg3_bone(a, "Head", RG3_HEAD, v3(0, 0, 1.72f), "Neck", true);
    for (int s = 0; s < 2; s++) {
        const char* x = s ? "R" : "L";
        char collar[24], up[24], low[24], hand[24], ikhand[24], apole[24], hip[24], knee[24], foot[24], ikfoot[24], ftarget[24], lpole[24];
        snprintf(collar, 24, "bip_collar_%s", x), snprintf(up, 24, "bip_upperArm_%s", x), snprintf(low, 24, "bip_lowerArm_%s", x), snprintf(hand, 24, "bip_hand_%s", x);
        snprintf(ikhand, 24, "Ik_Hand_%s", x), snprintf(apole, 24, "Ik_Arm_Pole_%s", x), snprintf(hip, 24, "bip_hip_%s", x), snprintf(knee, 24, "bip_knee_%s", x);
        snprintf(foot, 24, "bip_foot_%s", x), snprintf(ikfoot, 24, "Ik_Foot_%s", x), snprintf(ftarget, 24, "Foot_Target_%s", x), snprintf(lpole, 24, "Ik_Leg_Pole_%s", x);
        vec3 el = rg3_x(RG3_ELBOW, s), wr = rg3_x(RG3_WRIST, s), kn = rg3_x(RG3_KNEE, s), an = rg3_x(RG3_ANKLE, s);
        rg3_bone(a, collar, rg3_x(RG3_CLAV, s), rg3_x(RG3_SHOULDER, s), "Spine_02", false);
        rg3_bone(a, up, rg3_x(RG3_SHOULDER, s), el, collar, true);
        rg3_bone(a, low, el, wr, up, true);
        rg3_bone(a, hand, wr, rg3_x(v3(0.78f, 0, 1.40f), s), low, true);
        rg3_fingers(a, hand, s, "bip_", s ? "_R" : "_L");
        rg3_bone(a, ikhand, wr, rg3_x(v3(0.78f, 0, 1.40f), s), "Cog", false);
        rg3_bone(a, apole, v3_add(el, v3(0, 0.35f, 0)), v3_add(el, v3(0, 0.45f, 0)), "Cog", false);
        rg3_bone(a, hip, rg3_x(RG3_HIP, s), kn, "Cog", false);
        rg3_bone(a, knee, kn, an, hip, true);
        rg3_bone(a, foot, an, rg3_x(RG3_TOE, s), knee, true);
        rg3_bone(a, ikfoot, an, v3_add(an, v3(0, 0, 0.1f)), "Root", false);
        rg3_bone(a, ftarget, an, rg3_x(RG3_TOE, s), ikfoot, false);
        rg3_bone(a, lpole, v3_add(kn, v3(0, -0.5f, 0)), v3_add(kn, v3(0, -0.6f, 0)), "Root", false);
        // the constraints: IK of two bones on the shin and the forearm (stretching), the top bone aimed at the pole by an
        // IK of one bone, the foot and the hand copying their IK controls
        Bone* kb = &a->bones[armature_find_bone(a, knee)];
        int c = bone_constraint_add(kb, CON_IK);
        snprintf(kb->cons[c].target, sizeof kb->cons[c].target, "%s", ftarget), kb->cons[c].chain = 2, kb->cons[c].stretch = true;
        Bone* hb = &a->bones[armature_find_bone(a, hip)];
        c = bone_constraint_add(hb, CON_IK);
        snprintf(hb->cons[c].target, sizeof hb->cons[c].target, "%s", lpole), hb->cons[c].chain = 1;
        Bone* fb = &a->bones[armature_find_bone(a, foot)];
        c = bone_constraint_add(fb, CON_COPY_TRANSFORMS);
        snprintf(fb->cons[c].target, sizeof fb->cons[c].target, "%s", ftarget);
        Bone* lb = &a->bones[armature_find_bone(a, low)];
        c = bone_constraint_add(lb, CON_IK);
        snprintf(lb->cons[c].target, sizeof lb->cons[c].target, "%s", ikhand), lb->cons[c].chain = 2, lb->cons[c].stretch = true;
        Bone* ub = &a->bones[armature_find_bone(a, up)];
        c = bone_constraint_add(ub, CON_IK);
        snprintf(ub->cons[c].target, sizeof ub->cons[c].target, "%s", apole), ub->cons[c].chain = 1;
        Bone* nb = &a->bones[armature_find_bone(a, hand)];
        c = bone_constraint_add(nb, CON_COPY_TRANSFORMS);
        snprintf(nb->cons[c].target, sizeof nb->cons[c].target, "%s", ikhand);
    }
    armature_update(a);
    scene_update_world(&w.s);
    bool mapped = rtjob_map_armature(&w.s, w.dst, NULL);
    CHECK(mapped && rg3_is(a, CR_HIPS, "Cog") && rg3_is(a, CR_THIGH_L, "bip_hip_L") && rg3_is(a, CR_SHIN_L, "bip_knee_L") && rg3_is(a, CR_UPPER_ARM_R, "bip_upperArm_R") &&
              rg3_is(a, CR_FOREARM_R, "bip_lowerArm_R") && rg3_is(a, CR_CLAVICLE_R, "bip_collar_R"),
          "nomes do Source (bip_hip_L é a coxa): mapeados (coxa %s)", rg3_role_bone(a, CR_THIGH_L) >= 0 ? a->bones[rg3_role_bone(a, CR_THIGH_L)].name : "-");
    {
        // the rig's IK off by default (20/11/2026): FK even without a switch of its own ("Usar o IK do rig" off)
        RetargetJob jw;
        rtjob_init(&jw);
        bool set = rtjob_set_source(&jw, &w.s, w.src) && rtjob_set_target(&jw, &w.s, w.dst);
        CHECK(set && jw.rig_to_fk, "sem chave IK/FK própria, a janela também passa o rig para FK (\"Usar o IK do rig\" desligado)");
    }
    int frames = 0;
    float stretch = 0.0f, worst = rg3_bake_limbs(&w, &frames, &stretch);
    CHECK(frames > 0 && worst < 6.0f && stretch < 0.02f,
          "retargetado pelos controles do IK: braços e pernas a %.2f graus da fonte (limite 6), segmentos a %.2f%% do comprimento (o IK que estica não dispara)",
          (double)worst, (double)(stretch * 100.0f));
    scene_clear(&w.s);
}

// --- Legs in IK with a pole (the second report: "the pole sometimes goes wrong, or the leg itself") ----------------------------
// Foxy's legs: an IK of two bones on the shin toward the foot (a child of the root), a pole, a stretching IK; and its file
// saved posed (the "Hip" between the pelvis and the thighs turned, Delight's old action moving the thighs). Three poles:
// a child of the root with pole angle -90 (Foxy's), a child of the foot with 0, a child of the pelvis with +90 (the
// rig's knee then is not in front of the pole: the side is settled on the rig). Each baked against the same rig with
// no constraints (the FK the solve asks for), frame by frame: the knee's side, the knee and the ankle, the pole's steps.
static void rg3_ik_legs_rig(Armature* a, int variant, bool constraints) {
    rg3_words_rig(a);
    static const float angle[3] = { -90.0f, 0.0f, 90.0f };
    for (int s = 0; s < 2 && constraints; s++) {
        const char* x = s ? "R" : "L";
        char low[24], foot[24], pole[24];
        snprintf(low, 24, "LowerLeg.%s", x), snprintf(foot, 24, "Foot.%s", x), snprintf(pole, 24, "IKLeg.%s", x);
        vec3 kn = rg3_x(RG3_KNEE, s);
        const char* parent = variant == 0 ? "Root" : variant == 1 ? foot : "Pelvis";
        rg3_bone(a, pole, v3_add(kn, v3(0, -0.5f, 0)), v3_add(kn, v3(0, -0.6f, 0)), parent, false);
        Bone* lb = &a->bones[armature_find_bone(a, low)];
        int c = bone_constraint_add(lb, CON_IK);
        BoneConstraint* k = &lb->cons[c];
        snprintf(k->target, sizeof k->target, "%s", foot), snprintf(k->pole, sizeof k->pole, "%s", pole);
        k->chain = 2, k->stretch = variant != 1, k->pole_angle = angle[variant] * AM_DEG;
    }
    armature_update(a);
}

// What the file left posed: the Hip turned, the thighs moved.
static void rg3_leftovers(Armature* a) {
    Bone* hip = &a->bones[armature_find_bone(a, "Hip")];
    quat_from_axis_angle(v3(0, 1, 0), 15.0f * AM_DEG, hip->quat);
    for (int s = 0; s < 2; s++) a->bones[armature_find_bone(a, s ? "Leg.R" : "Leg.L")].loc = v3(0.03f, 0.0f, 0.02f);
    armature_update(a);
}

static void test_rg3_ik_legs(void) {
    static const char* const label[3] = { "polo filho da raiz, ângulo -90", "polo filho do pé, ângulo 0", "polo filho da pélvis, ângulo +90" };
    for (int v = 0; v < 3; v++) {
        printf("RG3: perna em IK com polo (%s), arquivo salvo posado\n", label[v]);
        static Rg3Scene w[2];
        RetargetJob j[2];
        bool ok = true;
        for (int k = 0; k < 2; k++) { // 0: the IK rig, 1: the same without constraints (FK)
            ok = ok && rg3_scene(&w[k]);
            if (!ok) break;
            rg3_ik_legs_rig(w[k].a, v, k == 0);
            rg3_leftovers(w[k].a);
            scene_update_world(&w[k].s);
            rtjob_init(&j[k]);
            ok = rtjob_set_source(&j[k], &w[k].s, w[k].src) && rtjob_set_target(&j[k], &w[k].s, w[k].dst);
            j[k].params.foot_contact = false;
            RetargetReport rep;
            ok = ok && rtjob_bake(&j[k], &w[k].s, NULL, 0, 0, &rep, NULL, NULL) > 0;
        }
        if (!ok) {
            CHECK(false, "cena e assado");
            for (int k = 0; k < 2; k++) scene_clear(&w[k].s);
            continue;
        }
        Armature* a = w[0].a;
        float leg = v3_len(v3_sub(RG3_KNEE, RG3_HIP)) + v3_len(v3_sub(RG3_ANKLE, RG3_KNEE));
        float side = 0.0f, knee = 0.0f, ankle = 0.0f, step = 0.0f, hip_turn = 0.0f, thigh_loc = 0.0f;
        int straight = 0, frames = 0, wf = 0;
        vec3 prev_pole[2], prev2_pole[2];
        for (int f = j[0].frame_start; f <= j[0].frame_end; f++, frames++) {
            for (int k = 0; k < 2; k++) {
                anim_evaluate_scene(&w[k].s, (float)f);
                scene_update_world(&w[k].s);
            }
            for (int s = 0; s < 2; s++) {
                vec3 p[2][3];
                for (int k = 0; k < 2; k++) {
                    p[k][0] = rg3_world(&w[k].s, w[k].dst, s ? CR_THIGH_R : CR_THIGH_L);
                    p[k][1] = rg3_world(&w[k].s, w[k].dst, s ? CR_SHIN_R : CR_SHIN_L);
                    p[k][2] = rg3_world(&w[k].s, w[k].dst, s ? CR_FOOT_R : CR_FOOT_L);
                }
                knee = fmaxf(knee, v3_len(v3_sub(p[0][1], p[1][1])) / leg);
                ankle = fmaxf(ankle, v3_len(v3_sub(p[0][2], p[1][2])) / leg);
                // the knee's side: from the hip-ankle line to the knee, the IK rig's against the FK's
                vec3 sd[2];
                float bend[2];
                for (int k = 0; k < 2; k++) {
                    vec3 u = v3_norm(v3_sub(p[k][2], p[k][0])), hk = v3_sub(p[k][1], p[k][0]);
                    sd[k] = v3_sub(hk, v3_scale(u, v3_dot(hk, u)));
                    bend[k] = acosf(fmaxf(-1.0f, fminf(1.0f, v3_dot(v3_norm(hk), v3_norm(v3_sub(p[k][2], p[k][1])))))) / AM_DEG;
                }
                if (bend[1] < 10.0f) straight++;
                if (bend[1] > 5.0f && v3_len(sd[0]) > 1e-6f) {
                    float e = acosf(fmaxf(-1.0f, fminf(1.0f, v3_dot(v3_norm(sd[0]), v3_norm(sd[1]))))) / AM_DEG;
                    if (e > side) side = e, wf = f;
                }
                int pb = armature_find_bone(a, s ? "IKLeg.R" : "IKLeg.L");
                vec3 pole = mat4_mul_point(object_matrix(&w[0].s.objects[w[0].dst]), bone_pose_head(&a->bones[pb]));
                // a jump: the pole's step changes at once (its acceleration), where the walk only swings it round
                if (f > j[0].frame_start + 1)
                    step = fmaxf(step, v3_len(v3_add(v3_sub(pole, v3_scale(prev_pole[s], 2.0f)), prev2_pole[s])) / leg);
                if (getenv("RG3_DEBUG")) {
                    float e = v3_len(sd[0]) > 1e-6f && v3_len(sd[1]) > 1e-6f
                                  ? acosf(fmaxf(-1.0f, fminf(1.0f, v3_dot(v3_norm(sd[0]), v3_norm(sd[1]))))) / AM_DEG : -1.0f;
                    printf("      q%d %c: dobra IK %.1f FK %.1f, lado %.1f graus, joelho %.1f mm, polo andou %.1f mm\n", f, s ? 'R' : 'L', (double)bend[0], (double)bend[1], (double)e,
                           (double)(v3_len(v3_sub(p[0][1], p[1][1])) * 1000.0f), f > j[0].frame_start ? (double)(v3_len(v3_sub(pole, prev_pole[s])) * 1000.0f) : 0.0);
                }
                prev2_pole[s] = prev_pole[s], prev_pole[s] = pole;
            }
            const Bone* hb = &a->bones[armature_find_bone(a, "Hip")];
            hip_turn = fmaxf(hip_turn, 2.0f * acosf(fminf(1.0f, fabsf(hb->quat[0]))) / AM_DEG);
            thigh_loc = fmaxf(thigh_loc, v3_len(a->bones[armature_find_bone(a, "Leg.L")].loc));
        }
        printf("    %d quadros (%d lados de perna quase esticada no FK)\n", frames, straight);
        CHECK(side < 3.0f, "o joelho dobra para o lado do FK: pior %.2f graus (q%d)", (double)side, wf);
        CHECK(knee < 0.01f && ankle < 0.01f, "joelho e tornozelo do IK onde o FK os põe: até %.2f%% e %.2f%% da perna", (double)(knee * 100.0f), (double)(ankle * 100.0f));
        CHECK(step < 0.06f, "o polo anda sem pular: o passo dele muda no máximo %.1f%% da perna de um quadro para o outro", (double)(step * 100.0f));
        CHECK(hip_turn < 0.01f && thigh_loc < 1e-5f, "a pose que o arquivo deixou volta ao repouso, com keys (Hip girado %.2f graus, coxa movida %.2f mm)",
              (double)hip_turn, (double)(thigh_loc * 1000.0f));
        for (int k = 0; k < 2; k++) scene_clear(&w[k].s);
    }
}

// --- A stretching IK rig with "Stretch To" above the limb and an IK/FK switch of its own (Delight's D1GQ) ------------------------
// The arm hangs from Arm_Stretch (Stretch To the IK hand), the leg from Leg_Stretch (Stretch To the foot's target), the IKs
// stretch; a property per limb on a settings bone ("Ik/Fk Arm L") drives, by drivers, the influence of the first
// constraint of each bone of the limb. Through the IK the stretched parents bend the solve (Delight's arms 33-37 degrees
// off); "Switch the rig to FK" must find that switch (no rig system names it) and pose the skin bones themselves.
static void rg3_driven(Scene* s, int obj, const char* bone, const char* holder, const char* prop) {
    int d = rig_driver_add(s, obj, bone, CH_PROP, "con0");
    if (d < 0) return;
    Driver* dr = &s->rig.drivers[d];
    if (dr->var_count == 0) rig_driver_var_add(s, d, DVAR_SINGLE_PROP);
    DriverTarget* t = &dr->vars[0].t[0];
    t->object = obj, t->channel = CH_PROP;
    snprintf(t->bone, sizeof t->bone, "%s", holder), snprintf(t->prop, sizeof t->prop, "%s", prop);
}

static void rg3_stretch_switch_rig(Rg3Scene* w) {
    Armature* a = w->a;
    rg3_bone(a, "Root", v3(0, 0, 0), v3(0, 0, 0.2f), "", false);
    rg3_bone(a, "Cog", RG3_HIPS, v3(0, 0, 0.92f), "Root", false);
    rg3_bone(a, "Spine_01", v3(0, 0, 1.08f), RG3_CHEST, "Cog", false);
    rg3_bone(a, "Spine_02", RG3_CHEST, RG3_NECK, "Spine_01", true);
    rg3_bone(a, "Neck", RG3_NECK, RG3_HEAD, "Spine_02", true);
    rg3_bone(a, "Head", RG3_HEAD, v3(0, 0, 1.72f), "Neck", true);
    for (int s = 0; s < 2; s++) {
        const char* x = s ? "R" : "L";
        char collar[24], ast[24], up[24], low[24], hand[24], ikhand[24], apole[24], lst[24], hip[24], knee[24], foot[24], ikfoot[24], ftarget[24], lpole[24],
            set[24], parm[24], pleg[24];
        snprintf(collar, 24, "bip_collar_%s", x), snprintf(ast, 24, "Arm_Stretch_Ik_%s", x), snprintf(up, 24, "bip_upperArm_%s", x);
        snprintf(low, 24, "bip_lowerArm_%s", x), snprintf(hand, 24, "bip_hand_%s", x), snprintf(ikhand, 24, "Ik_Hand_%s", x);
        snprintf(apole, 24, "Ik_Arm_Pole_%s", x), snprintf(lst, 24, "Leg_Stretch_Ik_%s", x), snprintf(hip, 24, "bip_hip_%s", x);
        snprintf(knee, 24, "bip_knee_%s", x), snprintf(foot, 24, "bip_foot_%s", x), snprintf(ikfoot, 24, "Ik_Foot_%s", x);
        snprintf(ftarget, 24, "Foot_Target_%s", x), snprintf(lpole, 24, "Ik_Leg_Pole_%s", x), snprintf(set, 24, "%s.Limbs (Settings)", x);
        snprintf(parm, 24, "Ik/Fk Arm %s", x), snprintf(pleg, 24, "Ik/Fk Leg %s", x);
        vec3 sh = rg3_x(RG3_SHOULDER, s), el = rg3_x(RG3_ELBOW, s), wr = rg3_x(RG3_WRIST, s), hp = rg3_x(RG3_HIP, s), kn = rg3_x(RG3_KNEE, s),
             an = rg3_x(RG3_ANKLE, s);
        rg3_bone(a, collar, rg3_x(RG3_CLAV, s), sh, "Spine_02", false);
        rg3_bone(a, ast, sh, wr, collar, false);
        rg3_bone(a, up, sh, el, ast, false);
        rg3_bone(a, low, el, wr, up, true);
        rg3_bone(a, hand, wr, rg3_x(v3(0.78f, 0, 1.40f), s), low, true);
        rg3_fingers(a, hand, s, "bip_", s ? "_R" : "_L");
        rg3_bone(a, ikhand, wr, rg3_x(v3(0.78f, 0, 1.40f), s), "Cog", false);
        rg3_bone(a, apole, v3_add(el, v3(0, 0.35f, 0)), v3_add(el, v3(0, 0.45f, 0)), "Cog", false);
        rg3_bone(a, lst, hp, an, "Cog", false);
        rg3_bone(a, hip, hp, kn, lst, false);
        rg3_bone(a, knee, kn, an, hip, true);
        rg3_bone(a, foot, an, rg3_x(RG3_TOE, s), knee, true);
        rg3_bone(a, ikfoot, an, v3_add(an, v3(0, 0, 0.1f)), "Root", false);
        rg3_bone(a, ftarget, an, rg3_x(RG3_TOE, s), ikfoot, false);
        rg3_bone(a, lpole, v3_add(kn, v3(0, -0.5f, 0)), v3_add(kn, v3(0, -0.6f, 0)), "Root", false);
        rg3_bone(a, set, v3_add(sh, v3(0, 0, 0.3f)), v3_add(sh, v3(0, 0, 0.4f)), "Spine_02", false);
        // the constraints, the switched one first on each bone
        struct {
            const char* bone;
            int type;
            const char* target;
            int chain;
            bool stretch;
        } cs[8] = { { ast, CON_STRETCH_TO, ikhand, 0, false }, { up, CON_IK, apole, 1, false },      { low, CON_IK, ikhand, 2, true },
                    { hand, CON_COPY_TRANSFORMS, ikhand, 0, false }, { lst, CON_STRETCH_TO, ftarget, 0, false }, { hip, CON_IK, lpole, 1, false },
                    { knee, CON_IK, ftarget, 2, true },      { foot, CON_COPY_TRANSFORMS, ftarget, 0, false } };
        for (int k = 0; k < 8; k++) {
            Bone* b = &a->bones[armature_find_bone(a, cs[k].bone)];
            int c = bone_constraint_add(b, cs[k].type);
            snprintf(b->cons[c].target, sizeof b->cons[c].target, "%s", cs[k].target);
            b->cons[c].chain = cs[k].chain, b->cons[c].stretch = cs[k].stretch;
        }
        armature_update(a);
        int p = rig_prop_add(&w->s, w->dst, set, parm, PROP_FLOAT);
        if (p >= 0) w->s.rig.props[p].value = 1.0f;
        p = rig_prop_add(&w->s, w->dst, set, pleg, PROP_FLOAT);
        if (p >= 0) w->s.rig.props[p].value = 1.0f;
        for (int k = 0; k < 8; k++) rg3_driven(&w->s, w->dst, cs[k].bone, set, k < 4 ? parm : pleg);
    }
    rig_touch(&w->s);
    armature_update(a);
    scene_update_world(&w->s);
}

static void test_rg3_stretch_switch(void) {
    printf("RG3: rig que estica com Stretch To acima do membro e chave IK/FK própria (D1GQ da Delight)\n");
    float worst[2] = { 0 }, stretch[2] = { 0 };
    int frames[2] = { 0 }, keyed_skin = 0;
    float switch_after = -1.0f;
    for (int k = 0; k < 2; k++) { // 0: through the rig's IK (the default), 1: "Switch the rig to FK"
        static Rg3Scene w;
        if (!rg3_scene(&w)) {
            CHECK(false, "cena");
            return;
        }
        rg3_stretch_switch_rig(&w);
        bool mapped = rtjob_map_armature(&w.s, w.dst, NULL);
        if (k == 0) {
            CHECK(mapped && rg3_is(w.a, CR_UPPER_ARM_L, "bip_upperArm_L") && rg3_is(w.a, CR_THIGH_R, "bip_hip_R"), "mapeado nos ossos da pele (braço %s)",
                  rg3_role_bone(w.a, CR_UPPER_ARM_L) >= 0 ? w.a->bones[rg3_role_bone(w.a, CR_UPPER_ARM_L)].name : "-");
            // the window's default: this rig switched to FK by itself
            RetargetJob jw;
            rtjob_init(&jw);
            bool set = rtjob_set_source(&jw, &w.s, w.src) && rtjob_set_target(&jw, &w.s, w.dst);
            CHECK(set && jw.rig_to_fk, "a janela liga \"Passar o rig para FK\" sozinha para este rig (chave IK/FK própria em IK)");
        }
        g_rg3_fk = k == 1;
        worst[k] = rg3_bake_limbs(&w, &frames[k], &stretch[k]);
        g_rg3_fk = false;
        if (k == 1) {
            int p = rig_prop_find(&w.s, w.dst, "L.Limbs (Settings)", "Ik/Fk Arm L");
            switch_after = p >= 0 ? w.s.rig.props[p].value : -1.0f;
            int act = w.s.objects[w.dst].layer_action[0];
            for (int c = 0; act >= 0 && c < w.s.actions[act].curve_count; c++)
                keyed_skin += strcmp(w.s.actions[act].curves[c].bone, "bip_upperArm_L") == 0 || strcmp(w.s.actions[act].curves[c].bone, "bip_hip_R") == 0;
        }
        scene_clear(&w.s);
    }
    {
        // the auto-rig (its own switch, followed by its snap): left off
        static Rg3Scene w;
        AutoRigReport ar;
        bool ok = rg3_scene(&w);
        int meta = ok ? scene_add_metarig(&w.s, METARIG_HUMAN, v3(2, 0, 0)) : -1;
        int rig = meta >= 0 ? autorig_generate(&w.s, meta, &ar) : -1;
        RetargetJob jw;
        rtjob_init(&jw);
        bool set = rig >= 0 && rtjob_set_source(&jw, &w.s, w.src) && rtjob_set_target(&jw, &w.s, rig);
        CHECK(set && jw.rig_to_fk, "no auto-rig a janela também passa o rig para FK (\"Usar o IK do rig\" desligado)");
        scene_clear(&w.s);
    }
    printf("    pelo IK do rig: braços e pernas a %.2f graus da fonte (pior), segmentos a %.2f%% do comprimento\n", (double)worst[0],
           (double)(stretch[0] * 100.0f));
    CHECK(switch_after == 0.0f && keyed_skin > 0, "\"Passar o rig para FK\" acha a chave do próprio rig pelo driver (Ik/Fk Arm L = %.0f) e grava nos ossos da pele (%d curvas)",
          (double)switch_after, keyed_skin);
    CHECK(frames[1] > 0 && worst[1] < 1.0f && stretch[1] < 0.005f, "em FK: braços e pernas a %.2f graus da fonte (pelo IK %.2f), segmentos a %.2f%% do comprimento",
          (double)worst[1], (double)worst[0], (double)(stretch[1] * 100.0f));
}

static void test_rg3_chars_all(void) {
    test_rg3_skirt();
    test_rg3_arp_fbx();
    test_rg3_words();
    test_rg3_stale_map();
    test_rg3_driven_skin();
    test_rg3_own_ik();
    test_rg3_ik_legs();
    test_rg3_stretch_switch();
}

// Rig systems (rig_systems.h) and the guide of the correspondence screen (charmap_fill_from_picks). Included by test_am2.c.
// A small rig built here with Auto-Rig Pro's public names (controls "c_*", deforming bones that copy them, the
// "ik_fk_switch" of the leg on "c_foot_ik.l"): recognized, mapped with its FK controls, posed by dragging in FK and,
// with the leg in IK, through its IK handle. The same rig with names no table knows: a control rig found by its
// constraints. A skeleton without names: defined by 7 picks.
#include "rig_systems.h"

typedef struct RsRig {
    Scene s;
    int object;
    Armature* a;
} RsRig;

static int rs_bone(Armature* a, const char* name, vec3 h, vec3 t, const char* parent, bool deform) {
    int b = armature_add_bone(a, name, h, t);
    if (b < 0) return -1;
    if (parent) {
        int p = armature_find_bone(a, parent);
        if (p >= 0) armature_set_bone_parent(a, b, p, false);
    }
    a->bones[b].deform = deform;
    return b;
}

static void rs_copy(Armature* a, const char* bone, const char* target, int type) {
    int b = armature_find_bone(a, bone);
    if (b < 0) return;
    int c = bone_constraint_add(&a->bones[b], type);
    if (c >= 0) snprintf(a->bones[b].cons[c].target, sizeof a->bones[b].cons[c].target, "%s", target);
}

// The rig. names[0] / names[1] turn the controls' and the skeleton's names into another rig's ("" keeps Auto-Rig Pro's).
static bool rs_build(RsRig* r, const char* ctrl_prefix, const char* def_prefix) {
    scene_init_empty(&r->s);
    r->object = scene_add_armature(&r->s, v3(0, 0, 0));
    r->a = r->object >= 0 ? object_armature(&r->s, &r->s.objects[r->object]) : NULL;
    if (!r->a) return false;
    Armature* a = r->a;
    char traj[64];
    snprintf(traj, sizeof traj, "%straj", ctrl_prefix);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "%s", traj);
    a->bones[0].head = v3(0, 0, 0), a->bones[0].tail = v3(0, 0.4f, 0), a->bones[0].deform = false;
    static const struct { const char* name; float h[3], t[3]; const char* parent; } C[] = {
        { "root_master.x", { 0, 0, 1.0f }, { 0, 0.3f, 1.0f }, "traj" },
        { "root.x", { 0, 0, 1.0f }, { 0, 0, 1.1f }, "root_master.x" },
        { "spine_01.x", { 0, 0, 1.1f }, { 0, 0, 1.25f }, "root_master.x" },
        { "spine_02.x", { 0, 0, 1.25f }, { 0, 0, 1.4f }, "spine_01.x" },
        { "neck.x", { 0, 0, 1.4f }, { 0, 0, 1.5f }, "spine_02.x" },
        { "head.x", { 0, 0, 1.5f }, { 0, 0, 1.7f }, "neck.x" },
        { "shoulder.l", { 0.03f, 0, 1.38f }, { 0.17f, 0, 1.38f }, "spine_02.x" },
        { "arm_fk.l", { 0.17f, 0, 1.38f }, { 0.45f, 0.01f, 1.38f }, "shoulder.l" },
        { "forearm_fk.l", { 0.45f, 0.01f, 1.38f }, { 0.70f, 0, 1.38f }, "arm_fk.l" },
        { "hand_fk.l", { 0.70f, 0, 1.38f }, { 0.80f, 0, 1.38f }, "forearm_fk.l" },
        { "shoulder.r", { -0.03f, 0, 1.38f }, { -0.17f, 0, 1.38f }, "spine_02.x" },
        { "arm_fk.r", { -0.17f, 0, 1.38f }, { -0.45f, 0.01f, 1.38f }, "shoulder.r" },
        { "forearm_fk.r", { -0.45f, 0.01f, 1.38f }, { -0.70f, 0, 1.38f }, "arm_fk.r" },
        { "hand_fk.r", { -0.70f, 0, 1.38f }, { -0.80f, 0, 1.38f }, "forearm_fk.r" },
        { "thigh_fk.l", { 0.1f, 0, 1.0f }, { 0.1f, -0.03f, 0.55f }, "root.x" },
        { "leg_fk.l", { 0.1f, -0.03f, 0.55f }, { 0.1f, 0, 0.1f }, "thigh_fk.l" },
        { "foot_fk.l", { 0.1f, 0, 0.1f }, { 0.1f, -0.15f, 0.02f }, "leg_fk.l" },
        { "thigh_fk.r", { -0.1f, 0, 1.0f }, { -0.1f, -0.03f, 0.55f }, "root.x" },
        { "leg_fk.r", { -0.1f, -0.03f, 0.55f }, { -0.1f, 0, 0.1f }, "thigh_fk.r" },
        { "foot_fk.r", { -0.1f, 0, 0.1f }, { -0.1f, -0.15f, 0.02f }, "leg_fk.r" },
        { "foot_ik.l", { 0.1f, 0, 0.1f }, { 0.1f, -0.15f, 0.02f }, "traj" },
        { "foot_ik.r", { -0.1f, 0, 0.1f }, { -0.1f, -0.15f, 0.02f }, "traj" },
        { "hand_ik.l", { 0.70f, 0, 1.38f }, { 0.80f, 0, 1.38f }, "traj" },
        { "hand_ik.r", { -0.70f, 0, 1.38f }, { -0.80f, 0, 1.38f }, "traj" },
        { "leg_pole.l", { 0.1f, -0.6f, 0.55f }, { 0.1f, -0.7f, 0.55f }, "traj" },
    };
    char n[64], p[64];
    for (size_t i = 0; i < sizeof C / sizeof C[0]; i++) {
        snprintf(n, sizeof n, "%s%s", ctrl_prefix, C[i].name);
        snprintf(p, sizeof p, "%s%s", ctrl_prefix, C[i].parent);
        rs_bone(a, n, v3(C[i].h[0], C[i].h[1], C[i].h[2]), v3(C[i].t[0], C[i].t[1], C[i].t[2]), p, false);
    }
    // the skeleton: deforming bones parented among themselves that copy their control's rotation
    static const struct { const char* name; const char* ctrl; const char* parent; } D[] = {
        { "root.x", "root.x", NULL },          { "spine_01.x", "spine_01.x", "root.x" }, { "spine_02.x", "spine_02.x", "spine_01.x" },
        { "neck.x", "neck.x", "spine_02.x" }, { "head.x", "head.x", "neck.x" },          { "shoulder.l", "shoulder.l", "spine_02.x" },
        { "arm_stretch.l", "arm_fk.l", "shoulder.l" }, { "forearm_stretch.l", "forearm_fk.l", "arm_stretch.l" },
        { "hand.l", "hand_fk.l", "forearm_stretch.l" }, { "shoulder.r", "shoulder.r", "spine_02.x" },
        { "arm_stretch.r", "arm_fk.r", "shoulder.r" }, { "forearm_stretch.r", "forearm_fk.r", "arm_stretch.r" },
        { "hand.r", "hand_fk.r", "forearm_stretch.r" }, { "thigh_stretch.l", "thigh_fk.l", "root.x" },
        { "leg_stretch.l", "leg_fk.l", "thigh_stretch.l" }, { "foot.l", "foot_fk.l", "leg_stretch.l" },
        { "thigh_stretch.r", "thigh_fk.r", "root.x" }, { "leg_stretch.r", "leg_fk.r", "thigh_stretch.r" },
        { "foot.r", "foot_fk.r", "leg_stretch.r" },
    };
    for (size_t i = 0; i < sizeof D / sizeof D[0]; i++) {
        snprintf(n, sizeof n, "%s%s", ctrl_prefix, D[i].ctrl);
        int c = armature_find_bone(a, n);
        char dn[64], dp[64];
        snprintf(dn, sizeof dn, "%s%s", def_prefix, D[i].name);
        snprintf(dp, sizeof dp, "%s%s", def_prefix, D[i].parent ? D[i].parent : "");
        rs_bone(a, dn, a->bones[c].head, a->bones[c].tail, D[i].parent ? dp : NULL, true);
        rs_copy(a, dn, n, i == 0 ? CON_COPY_TRANSFORMS : CON_COPY_ROTATION);
    }
    snprintf(n, sizeof n, "%sfoot_ik.l", ctrl_prefix);
    int p0 = rig_prop_add(&r->s, r->object, n, "ik_fk_switch", PROP_FLOAT);
    if (p0 >= 0) r->s.rig.props[p0].value = 1.0f; // the leg in FK
    armature_update(a);
    scene_update_world(&r->s);
    return true;
}

// The left leg goes to IK: its FK copies off, an IK on the shin toward the foot handle, the foot turned by the handle.
static void rs_leg_ik(RsRig* r) {
    Armature* a = r->a;
    static const char* const off[] = { "thigh_stretch.l", "leg_stretch.l", "foot.l" };
    for (int i = 0; i < 3; i++) {
        Bone* b = &a->bones[armature_find_bone(a, off[i])];
        for (int c = 0; c < b->con_count; c++) b->cons[c].enabled = false;
    }
    Bone* shin = &a->bones[armature_find_bone(a, "leg_stretch.l")];
    int c = bone_constraint_add(shin, CON_IK);
    snprintf(shin->cons[c].target, sizeof shin->cons[c].target, "c_foot_ik.l");
    shin->cons[c].chain = 2;
    rs_copy(a, "foot.l", "c_foot_ik.l", CON_COPY_ROTATION);
    int p = rig_prop_find(&r->s, r->object, "c_foot_ik.l", "ik_fk_switch");
    if (p >= 0) r->s.rig.props[p].value = 0.0f;
    armature_update(a);
    scene_update_world(&r->s);
}

static void test_rigsys_arp(void) {
    printf("Sistemas de rig: Auto-Rig Pro feito aqui (nomes públicos), arrasto em FK e em IK\n");
    static RsRig r;
    if (!rs_build(&r, "c_", "")) {
        CHECK(false, "ARP: montar o rig");
        return;
    }
    Armature* a = r.a;
    CHECK(rigsys_detect(a) == RIGSYS_ARP, "ARP reconhecido pelos ossos marcadores (%s)", rigsys_code(rigsys_detect(a)));
    CharMap* m = armature_charmap_ensure(a);
    CharAnalysis rep;
    bool ok = m && charmap_analyze(a, NULL, m, &rep);
    CHECK(ok && strcmp(rep.convention, "autorigpro") == 0 && rep.main_mapped == rep.main_total, "ARP: convenção %s, %d de %d papéis principais",
          rep.convention, rep.main_mapped, rep.main_total);
    CHECK(ok && strcmp(m->roles[CR_UPPER_ARM_L].bone, "arm_stretch.l") == 0 && strcmp(m->roles[CR_UPPER_ARM_L].control, "c_arm_fk.l") == 0 &&
              strcmp(m->roles[CR_SHIN_R].control, "c_leg_fk.r") == 0 && strcmp(m->roles[CR_HIPS].control, "c_root.x") == 0,
          "ARP: braço = arm_stretch.l posado por c_arm_fk.l (%s / %s), canela D por %s, quadril por %s", m->roles[CR_UPPER_ARM_L].bone,
          m->roles[CR_UPPER_ARM_L].control, m->roles[CR_SHIN_R].control, m->roles[CR_HIPS].control);
    if (!ok) {
        scene_clear(&r.s);
        return;
    }
    charpose_update(a, m);
    charlimit_preset_human(m);
    charmass_preset_human(m);
    static PoseRig pr;
    poserig_init(&pr, &r.s, r.object);
    static PoseDrag d;
    posedrag_init(&d);
    d.hooks = poserig_hooks(&pr);
    CHECK(poserig_is_control_rig(a, m) && poserig_body_control(a, m) == armature_find_bone(a, "c_root_master.x"),
          "ARP: rig de controle, corpo carregado por c_root_master.x");
    // FK: the left hand
    vec3 p, target;
    posedrag_handle_place(a, m, PH_HAND_L, &p, NULL);
    target = v3_add(p, v3(0.05f, -0.12f, 0.18f));
    static PoseSnap before;
    posesnap_take(&before, a);
    poserig_begin(&pr);
    posedrag_begin(&d, a, m, PH_HAND_L, false);
    float jump = 0.0f;
    vec3 last = v3(0, 0, 0), now;
    for (int i = 0; i < 4; i++) {
        posedrag_update(&d, a, m, target, NULL);
        scene_update_world(&r.s);
        posedrag_handle_place(a, m, PH_HAND_L, &now, NULL);
        if (i) jump = fmaxf(jump, v3_len(v3_sub(now, last)));
        last = now;
    }
    posedrag_end(&d, a, m, true);
    float err = v3_len(v3_sub(now, target));
    static int ch[512];
    int n = posesnap_changed(&before, a, ch, NULL, 512), wrong = 0;
    for (int i = 0; i < n && i < 512; i++)
        if (poserig_keyable(a, ch[i], false) && strncmp(a->bones[ch[i]].name, "c_", 2) != 0) wrong++;
    CHECK(err < 1e-3f && jump < 1e-5f && wrong == 0, "ARP em FK: mão E a %.2f mm do alvo, salto %.4f mm entre atualizações iguais, %d chave(s) fora dos controles",
          err * 1000.0f, jump * 1000.0f, wrong);
    CHECK(!poserig_keyable(a, armature_find_bone(a, "arm_stretch.l"), false) && poserig_keyable(a, armature_find_bone(a, "c_arm_fk.l"), false),
          "ARP: só os controles c_ recebem chave");
    // a foot dragged the way the mouse does it (40 small steps, up, out and forward): the hips keep their direction and the
    // knee does not flip from one step to the next (the report of 12/11/2026: twists that broke the model)
    {
        int hips = charmap_bone(a, m, CR_HIPS), th = charmap_bone(a, m, CR_THIGH_R), sh = charmap_bone(a, m, CR_SHIN_R), ft = charmap_bone(a, m, CR_FOOT_R);
        float q0[4], q1[4];
        charpose_bone_rotation(&a->bones[hips], false, q0);
        posedrag_handle_place(a, m, PH_FOOT_R, &p, NULL);
        poserig_begin(&pr);
        posedrag_begin(&d, a, m, PH_FOOT_R, false);
        float hips_turn = 0.0f, knee_jump = 0.0f;
        vec3 last_n = v3(0, 0, 0);
        double t0 = tl_time_seconds();
        for (int i = 1; i <= 40; i++) {
            float s = (float)i / 40.0f * 3.14159f;
            posedrag_update(&d, a, m, v3_add(p, v3(-0.2f * sinf(s), -0.3f * sinf(s * 0.5f), 0.3f * (1.0f - cosf(s)))), NULL);
            scene_update_world(&r.s);
            charpose_bone_rotation(&a->bones[hips], false, q1);
            float dq = fabsf(q0[0] * q1[0] + q0[1] * q1[1] + q0[2] * q1[2] + q0[3] * q1[3]);
            hips_turn = fmaxf(hips_turn, 2.0f * acosf(fminf(1.0f, dq)) / AM_DEG);
            vec3 h0 = bone_pose_head(&a->bones[th]), h1 = bone_pose_head(&a->bones[sh]), h2 = bone_pose_head(&a->bones[ft]);
            vec3 u = v3_sub(h1, h0), w = v3_sub(h2, h1), n = v3_cross(u, w);
            float bend = acosf(fmaxf(-1.0f, fminf(1.0f, v3_dot(v3_norm(u), v3_norm(w))))) / AM_DEG;
            if (bend < 15.0f) last_n = v3(0, 0, 0);
            else {
                n = v3_norm(n);
                if (v3_len(last_n) > 0.5f) knee_jump = fmaxf(knee_jump, acosf(fmaxf(-1.0f, fminf(1.0f, v3_dot(n, last_n)))) / AM_DEG);
                last_n = n;
            }
        }
        double ms = (tl_time_seconds() - t0) * 1000.0 / 40.0;
        posedrag_end(&d, a, m, false);
        poserig_cancel(&pr);
        printf("    caminho do pé D em 40 passos: quadril girou %.1f graus, joelho pulou até %.1f graus num passo, %.2f ms por passo\n", hips_turn, knee_jump, ms);
        CHECK(hips_turn < 10.0f && knee_jump < 30.0f, "ARP: arrastar o pé não gira o quadril (%.1f graus) nem vira o joelho (%.1f graus)", hips_turn, knee_jump);
    }
    // IK: the left leg through c_foot_ik.l
    rs_leg_ik(&r);
    posedrag_handle_place(a, m, PH_FOOT_L, &p, NULL);
    target = v3_add(p, v3(0.0f, -0.18f, 0.15f));
    int ik_ctrl = armature_find_bone(a, "c_foot_ik.l");
    vec3 ik_before = bone_pose_head(&a->bones[ik_ctrl]);
    CHECK(poserig_ik_limb_count(&pr, a, m) == 1, "ARP: perna E em IK pela chave ik_fk_switch (%d membro)", poserig_ik_limb_count(&pr, a, m));
    poserig_begin(&pr);
    posedrag_begin(&d, a, m, PH_FOOT_L, false);
    posedrag_update(&d, a, m, target, NULL);
    scene_update_world(&r.s);
    posedrag_end(&d, a, m, true);
    posedrag_handle_place(a, m, PH_FOOT_L, &now, NULL);
    err = v3_len(v3_sub(now, target));
    float moved = v3_len(v3_sub(bone_pose_head(&a->bones[ik_ctrl]), ik_before));
    CHECK(err < 5e-3f && moved > 0.1f && pr.ik_limbs >= 1, "ARP em IK: pé E a %.2f mm do alvo, c_foot_ik.l andou %.0f mm, %d membro(s) pela alça IK", err * 1000.0f,
          moved * 1000.0f, pr.ik_limbs);
    CHECK(poserig_handle_of_control(a, m, ik_ctrl) == PH_FOOT_L && poserig_handle_of_control(a, m, armature_find_bone(a, "c_leg_pole.l")) == PH_KNEE_L,
          "ARP: c_foot_ik.l é a alça do pé e c_leg_pole.l a do joelho");
    CHECK(poserig_limbs_to_fk(&pr, a, m) == 1 && r.s.rig.props[rig_prop_find(&r.s, r.object, "c_foot_ik.l", "ik_fk_switch")].value == 1.0f,
          "ARP: passar membros para FK põe ik_fk_switch em 1");
    posedrag_free(&d);
    posesnap_free(&before);
    scene_clear(&r.s);
}

// The same rig with names no table knows: a control rig found by its constraints.
static void test_rigsys_unknown(void) {
    static RsRig r;
    if (!rs_build(&r, "ctl_", "skin_")) {
        CHECK(false, "rig desconhecido: montar");
        return;
    }
    Armature* a = r.a;
    int sys = rigsys_detect(a);
    int fore = armature_find_bone(a, "skin_forearm_stretch.l"), want = armature_find_bone(a, "ctl_forearm_fk.l");
    CHECK(sys == RIGSYS_CONTROL && rigsys_fk_control(a, sys, fore) == want, "rig de controle desconhecido: achado pelas restrições (%s), antebraço posado por %s",
          rigsys_code(sys), rigsys_fk_control(a, sys, fore) >= 0 ? a->bones[rigsys_fk_control(a, sys, fore)].name : "-");
    scene_clear(&r.s);
}

// A skeleton without names: 7 picks and the rest filled in.
static void test_rigsys_guide(void) {
    static Armature a;
    armature_init(&a);
    static const struct { float h[3], t[3]; int parent; } B[] = {
        { { 0, 0, 1.0f }, { 0, 0, 1.15f }, -1 },        // 0 hips
        { { 0, 0, 1.15f }, { 0, 0, 1.28f }, 0 },        // 1 spine
        { { 0, 0, 1.28f }, { 0, 0, 1.42f }, 1 },        // 2 chest
        { { 0, 0, 1.42f }, { 0, 0, 1.52f }, 2 },        // 3 neck
        { { 0, 0, 1.52f }, { 0, 0, 1.72f }, 3 },        // 4 head
        { { 0.03f, 0, 1.40f }, { 0.17f, 0, 1.40f }, 2 }, // 5 clavicle L
        { { 0.17f, 0, 1.40f }, { 0.44f, 0, 1.40f }, 5 }, // 6 upper arm L
        { { 0.44f, 0, 1.40f }, { 0.68f, 0, 1.40f }, 6 }, // 7 forearm L
        { { 0.68f, 0, 1.40f }, { 0.78f, 0, 1.40f }, 7 }, // 8 hand L
        { { -0.03f, 0, 1.40f }, { -0.17f, 0, 1.40f }, 2 }, // 9 clavicle R
        { { -0.17f, 0, 1.40f }, { -0.44f, 0, 1.40f }, 9 }, // 10
        { { -0.44f, 0, 1.40f }, { -0.68f, 0, 1.40f }, 10 }, // 11
        { { -0.68f, 0, 1.40f }, { -0.78f, 0, 1.40f }, 11 }, // 12 hand R
        { { 0.1f, 0, 1.0f }, { 0.1f, -0.02f, 0.55f }, 0 }, // 13 thigh L
        { { 0.1f, -0.02f, 0.55f }, { 0.1f, 0, 0.1f }, 13 }, // 14 shin L
        { { 0.1f, 0, 0.1f }, { 0.1f, -0.14f, 0.02f }, 14 }, // 15 foot L
        { { -0.1f, 0, 1.0f }, { -0.1f, -0.02f, 0.55f }, 0 }, // 16
        { { -0.1f, -0.02f, 0.55f }, { -0.1f, 0, 0.1f }, 16 }, // 17
        { { -0.1f, 0, 0.1f }, { -0.1f, -0.14f, 0.02f }, 17 }, // 18 foot R
    };
    for (size_t i = 0; i < sizeof B / sizeof B[0]; i++) {
        char n[16];
        snprintf(n, sizeof n, "j%02d", (int)i);
        int b = armature_add_bone(&a, n, v3(B[i].h[0], B[i].h[1], B[i].h[2]), v3(B[i].t[0], B[i].t[1], B[i].t[2]));
        if (B[i].parent >= 0) armature_set_bone_parent(&a, b, B[i].parent, true);
    }
    armature_update(&a);
    static CharMap m;
    charmap_clear(&m);
    static const int pick[CHARMAP_GUIDE_COUNT] = { 0, 2, 4, 6, 8, 13, 15 };
    for (int i = 0; i < CHARMAP_GUIDE_COUNT; i++) charmap_assign(&m, &a, CHARMAP_GUIDE_ROLES[i], pick[i]);
    int filled = charmap_fill_from_picks(&m, &a);
    int missing = charmap_missing_main(&m, NULL, 0);
    static const struct { int role, bone; } W[] = { { CR_SPINE1, 1 }, { CR_NECK1, 3 }, { CR_CLAVICLE_L, 5 }, { CR_FOREARM_L, 7 },
                                                    { CR_SHIN_L, 14 }, { CR_UPPER_ARM_R, 10 }, { CR_FOREARM_R, 11 }, { CR_HAND_R, 12 },
                                                    { CR_THIGH_R, 16 }, { CR_SHIN_R, 17 }, { CR_FOOT_R, 18 } };
    int wrong = 0;
    for (size_t i = 0; i < sizeof W / sizeof W[0]; i++) wrong += charmap_bone(&a, &m, W[i].role) != W[i].bone;
    CHECK(missing == 0 && wrong == 0, "guia: 7 ossos escolhidos, %d papéis completados, faltam %d principais, %d no osso errado", filled, missing, wrong);
    armature_free(&a);
}

static void test_rigsys_all(void) {
    test_rigsys_arp();
    test_rigsys_unknown();
    test_rigsys_guide();
}

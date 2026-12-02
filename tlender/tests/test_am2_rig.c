// Tests of the plan item AM6, the output of the pose tools on a control rig (pose_rigout.h). Included by test_am2.c.
#include "pose_rigout.h"

typedef struct Am6Rig {
    Scene s;
    int object;
    Armature* a;
    CharMap* m;
    PoseDrag d;
    PoseRig pr;
    PoseSnap before;
} Am6Rig;

// The rig's map with the human limits and masses, the tool hooked to the rig.
static bool am6_setup(Am6Rig* r, int object) {
    r->object = object;
    r->a = object >= 0 ? object_armature(&r->s, &r->s.objects[object]) : NULL;
    if (!r->a) return false;
    r->m = armature_charmap_ensure(r->a);
    CharAnalysis rep;
    if (!r->m || !charmap_analyze(r->a, NULL, r->m, &rep)) return false;
    charpose_update(r->a, r->m);
    charlimit_preset_human(r->m);
    charmass_preset_human(r->m);
    scene_update_world(&r->s);
    posedrag_init(&r->d);
    r->d.opt.floor_z = posedrag_rest_floor(r->a, r->m);
    poserig_init(&r->pr, &r->s, object);
    r->d.hooks = poserig_hooks(&r->pr);
    memset(&r->before, 0, sizeof r->before);
    return true;
}

static bool am6_autorig(Am6Rig* r) {
    AutoRigReport ar;
    scene_init_empty(&r->s);
    int meta = scene_add_metarig(&r->s, METARIG_HUMAN, v3(0, 0, 0));
    return am6_setup(r, autorig_generate(&r->s, meta, &ar));
}

static bool am6_rigify(Am6Rig* r) {
    char path[600];
    snprintf(path, sizeof path, "%s/tests/data/blend/rigify/rigify_v501.blend", TLENDER_SOURCE_DIR);
    scene_init_empty(&r->s);
    BlendImport imp;
    if (!bi_import(&r->s, path, false, &imp)) return false;
    blend_import_free(&imp);
    return am6_setup(r, bi_find_object(&r->s, "rig"));
}

static void am6_free(Am6Rig* r) {
    posedrag_free(&r->d);
    posesnap_free(&r->before);
    scene_clear(&r->s);
}

static vec3 am6_handle(const Am6Rig* r, int h) {
    vec3 p = v3(0, 0, 0);
    posedrag_handle_place(r->a, r->m, h, &p, NULL);
    return p;
}

// A drag of a handle by delta on the rig. Returns how far the handle (the skeleton bone, as the rig shows it) ended
// from the target; *ms gets the time of the update.
static float am6_drag(Am6Rig* r, int h, vec3 delta, double* ms) {
    vec3 target = v3_add(am6_handle(r, h), delta);
    posesnap_take(&r->before, r->a);
    poserig_begin(&r->pr);
    if (!posedrag_begin(&r->d, r->a, r->m, h, false)) return 1e9f;
    double t0 = tl_time_seconds();
    posedrag_update(&r->d, r->a, r->m, target, NULL);
    if (ms) *ms = (tl_time_seconds() - t0) * 1000.0;
    posedrag_end(&r->d, r->a, r->m, true);
    return v3_len(v3_sub(am6_handle(r, h), target));
}

// The bones the last drag changed: how many, how many are not controls, and whether `name` is among them.
static int am6_changed(const Am6Rig* r, int* not_controls, const char* name, bool* has_name) {
    static int ch[2048];
    int n = posesnap_changed(&r->before, r->a, ch, NULL, 2048);
    *not_controls = 0;
    if (has_name) *has_name = false;
    for (int i = 0; i < n && i < 2048; i++) {
        const char* bn = r->a->bones[ch[i]].name;
        if (!poserig_keyable(r->a, ch[i], false)) continue; // what Auto Key leaves alone: the rig's inner bones
        if (strncmp(bn, "DEF-", 4) == 0 || strncmp(bn, "MCH-", 4) == 0 || strncmp(bn, "ORG-", 4) == 0) {
            (*not_controls)++;
            if (getenv("AM6DBG")) printf("      [fora dos controles: %s]\n", bn);
        }
        if (has_name && name && strcmp(bn, name) == 0) *has_name = true;
    }
    return n;
}

static float am6_knee(const Am6Rig* r, int role) {
    float ang[3] = { 0, 0, 0 };
    charlimit_angles(r->a, r->m, role, ang);
    return ang[CLIM_FLEX] / AM_DEG;
}

static void am6_set_prop(Am6Rig* r, const char* bone, const char* name, float v) {
    int p = rig_prop_find(&r->s, r->object, bone, name);
    if (p >= 0) r->s.rig.props[p].value = v;
    scene_update_world(&r->s);
}

static float am6_prop(const Am6Rig* r, const char* bone, const char* name) {
    int p = rig_prop_find(&r->s, r->object, bone, name);
    return p >= 0 ? r->s.rig.props[p].value : -1.0f;
}

static void test_am6_autorig(void) {
    printf("AM6: saída no auto-rig humano (braços em FK, pernas em IK, coluna na curva: como o rig é gerado)\n");
    static Am6Rig r;
    if (!am6_autorig(&r)) {
        CHECK(false, "auto-rig humano gerado");
        return;
    }
    CHECK(poserig_is_control_rig(r.a, r.m) && poserig_ik_limb_count(&r.pr, r.a, r.m) == 2 && poserig_body_control(r.a, r.m) == armature_find_bone(r.a, "torso"),
          "rig de controle: 2 membros em IK (as pernas), o corpo anda pelo controle torso");
    // issue 132: the rig just generated, before its map exists (the meta-rig deleted, the Retarget panel drawn)
    CHECK(poserig_is_control_rig(r.a, NULL) && !poserig_is_control_rig(NULL, NULL),
          "sem mapa ainda (issue 132): o rig gerado é de controle pelas restrições, sem travar");
    CHECK(poserig_control(r.a, r.m, CR_UPPER_ARM_L) == armature_find_bone(r.a, "upper_arm_fk.L") && poserig_control(r.a, r.m, CR_NECK1) == armature_find_bone(r.a, "neck"),
          "os papéis são posados pelos controles FK (upper_arm_fk.L, neck)");
    vec3 foot0[2] = { am6_handle(&r, PH_FOOT_L), am6_handle(&r, PH_FOOT_R) };
    int notc;
    bool has;
    double ms;
    // 1. the right hand dragged: the arm is in FK, its FK controls take the pose
    float e = am6_drag(&r, PH_HAND_R, v3(0.25f, -0.3f, -0.25f), &ms);
    int n = am6_changed(&r, &notc, "forearm_fk.R", &has);
    float feet = fmaxf(v3_len(v3_sub(am6_handle(&r, PH_FOOT_L), foot0[0])), v3_len(v3_sub(am6_handle(&r, PH_FOOT_R), foot0[1])));
    printf("    mão direita: a %.2f mm do alvo; %d ossos mudaram, %d fora dos controles; pés plantados %.3f mm; %d controles, %d juntas travadas, %d membros em IK; %.2f ms\n",
           e * 1000.0f, n, notc, feet * 1000.0f, r.pr.controls, r.pr.locked, r.pr.ik_limbs, ms);
    CHECK(e < 0.005f && has && notc == 0 && n > 0 && feet < 0.002f, "mão direita arrastada: chega (%.2f mm), as keys iriam para os controles FK do braço e nenhum osso DEF ou MCH muda (%d)",
          e * 1000.0f, notc);
    CHECK(r.pr.locked >= 3 && r.pr.ik_limbs == 2, "a coluna na curva fica de fora da resolução (%d juntas travadas) e as 2 pernas em IK são movidas pelo IK", r.pr.locked);
    // 2. the hips down and back: the legs are in IK and stay in IK; their IK controls hold the feet, the poles follow the knees
    float ikfk = am6_prop(&r, "foot_ik.L", "IK_FK");
    e = am6_drag(&r, PH_HIPS, v3(0, 0.15f, -0.2f), &ms);
    n = am6_changed(&r, &notc, "torso", &has);
    bool pole;
    am6_changed(&r, &notc, "thigh_pole.L", &pole);
    feet = fmaxf(v3_len(v3_sub(am6_handle(&r, PH_FOOT_L), foot0[0])), v3_len(v3_sub(am6_handle(&r, PH_FOOT_R), foot0[1])));
    float kl = am6_knee(&r, CR_SHIN_L), kr = am6_knee(&r, CR_SHIN_R);
    printf("    quadril para baixo e para trás: a %.2f mm do alvo; joelhos %.0f e %.0f graus; pés %.3f mm; %d ossos mudaram (%d fora dos controles); %.2f ms\n", e * 1000.0f, kl,
           kr, feet * 1000.0f, n, notc, ms);
    CHECK(e < 0.005f && has && pole && notc == 0 && kl > 30.0f && kr > 30.0f && feet < 0.002f && am6_prop(&r, "foot_ik.L", "IK_FK") == ikfk && ikfk == 0.0f,
          "quadril arrastado: o torso anda, as pernas continuam em IK (IK_FK %.0f), os polos acompanham os joelhos (%.0f e %.0f graus) e os pés ficam (%.3f mm)", ikfk, kl, kr,
          feet * 1000.0f);
    // 3. a foot dragged: the leg is in IK, its IK control goes to the target
    bool ikc;
    e = am6_drag(&r, PH_FOOT_L, v3(0.0f, -0.3f, 0.15f), &ms);
    n = am6_changed(&r, &notc, "foot_ik.L", &ikc);
    printf("    pé esquerdo: a %.2f mm do alvo; %d ossos mudaram (%d fora dos controles); %.2f ms\n", e * 1000.0f, n, notc, ms);
    CHECK(e < 0.005f && ikc && notc == 0, "pé arrastado com a perna em IK: o controle foot_ik.L vai ao alvo (%.2f mm)", e * 1000.0f);
    // the foot roll the snap clears comes back with a cancelled drag, with the pose
    am6_set_prop(&r, "foot_ik.R", "Roll", 0.5f);
    posesnap_take(&r.before, r.a);
    poserig_begin(&r.pr);
    posedrag_begin(&r.d, r.a, r.m, PH_HIPS, false);
    posedrag_update(&r.d, r.a, r.m, v3_add(am6_handle(&r, PH_HIPS), v3(0, 0, -0.1f)), NULL);
    float roll_during = am6_prop(&r, "foot_ik.R", "Roll");
    int changed_props[8];
    int ncp = poserig_changed_props(&r.pr, changed_props, 8);
    posedrag_end(&r.d, r.a, r.m, false);
    poserig_cancel(&r.pr);
    CHECK(roll_during == 0.0f && ncp >= 1 && am6_prop(&r, "foot_ik.R", "Roll") == 0.5f && posesnap_changed(&r.before, r.a, NULL, NULL, 0) == 0,
          "arrasto cancelado no rig: a pose volta bit a bit e o Roll do pé (que o snap zera) volta a %.1f", am6_prop(&r, "foot_ik.R", "Roll"));
    am6_set_prop(&r, "foot_ik.R", "Roll", 0.0f);
    // 4. "respect the rig's IK" off: only the FK controls are written; the legs in IK keep what their IK controls say
    posedrag_reset(r.a, r.m, PRG_ALL, PRS_REST);
    for (int b = 0; b < r.a->bone_count; b++) r.a->bones[b].loc = v3(0, 0, 0), quat_identity(r.a->bones[b].quat);
    scene_update_world(&r.s);
    r.pr.opt.respect_ik = false;
    am6_drag(&r, PH_HIPS, v3(0, 0.15f, -0.2f), &ms);
    bool ikc_off;
    am6_changed(&r, &notc, "foot_ik.L", &ikc_off);
    CHECK(r.pr.ik_left == 2 && r.pr.ik_limbs == 0 && !ikc_off && notc == 0, "com \"respeitar IK do rig\" desligado os controles de IK não são tocados (%d membros ficam como estão)",
          r.pr.ik_left);
    r.pr.opt.respect_ik = true;
    // 5. everything to FK keeping the pose, then the whole body gives (the spine too)
    static CharIk before_fk, after_fk;
    charik_build(r.a, r.m, 0, &before_fk);
    int switched = poserig_limbs_to_fk(&r.pr, r.a, r.m);
    charik_build(r.a, r.m, 0, &after_fk);
    float moved = 0.0f;
    for (int i = 0; i < before_fk.n; i++) moved = fmaxf(moved, (float)am4_dist(before_fk.joints[i].pos, after_fk.joints[i].pos));
    printf("    passar tudo para FK: %d propriedades IK_FK mudaram; a pose mexeu no máximo %.3f mm\n", switched, moved * 1000.0f);
    CHECK(switched == 3 && am6_prop(&r, "foot_ik.L", "IK_FK") == 1.0f && am6_prop(&r, "torso", "IK_FK") == 1.0f && moved < 0.005f && poserig_ik_limb_count(&r.pr, r.a, r.m) == 0,
          "passar os membros e a coluna para FK: %d propriedades, a pose fica (%.3f mm)", switched, moved * 1000.0f);
    posedrag_reset(r.a, r.m, PRG_ALL, PRS_REST);
    for (int b = 0; b < r.a->bone_count; b++) r.a->bones[b].loc = v3(0, 0, 0), quat_identity(r.a->bones[b].quat);
    scene_update_world(&r.s);
    e = am6_drag(&r, PH_CHEST, v3(0, -0.2f, -0.05f), &ms);
    bool spine;
    n = am6_changed(&r, &notc, "spine_fk.002", &spine);
    printf("    tudo em FK, peito para a frente: a %.2f mm do alvo; %d ossos mudaram (%d fora dos controles); %d juntas travadas; %.2f ms\n", e * 1000.0f, n, notc, r.pr.locked, ms);
    CHECK(e < 0.01f && spine && notc == 0 && r.pr.locked == 0, "com a coluna em FK o peito arrastado dobra a coluna pelos controles spine_fk (%.2f mm do alvo)", e * 1000.0f);
    // 6. bake on the bones: the deform bones' own channels hold the pose (it stands with the constraints off)
    r.pr.opt.bake_bones = true;
    e = am6_drag(&r, PH_HAND_L, v3(-0.2f, -0.25f, 0.1f), &ms);
    static mat4 fk[1024];
    armature_update_fk(r.a, fk);
    float worst = 0.0f;
    static CharIk tree;
    charik_build(r.a, r.m, 0, &tree);
    for (int i = 0; i < tree.n; i++) {
        int b = tree.bone[i];
        vec3 fkp = v3(fk[b].m[12], fk[b].m[13], fk[b].m[14]);
        worst = fmaxf(worst, v3_len(v3_sub(fkp, bone_pose_head(&r.a->bones[b]))));
    }
    static int bch[2048];
    int nb = posesnap_changed(&r.before, r.a, bch, NULL, 2048);
    notc = 0;
    for (int i = 0; i < nb && i < 2048; i++) notc += strncmp(r.a->bones[bch[i]].name, "DEF-", 4) == 0 && poserig_keyable(r.a, bch[i], true);
    printf("    assar nos ossos: %d ossos de esqueleto assados; sem as constraints eles ficam a no máximo %.3f mm de onde o rig os mostra\n", r.pr.baked, worst * 1000.0f);
    CHECK(r.pr.baked > 10 && notc > 10 && worst < 0.002f && e < 0.01f, "assar nos ossos: %d ossos DEF recebem a pose nos próprios canais (sem constraints: %.3f mm)", r.pr.baked,
          worst * 1000.0f);
    r.pr.opt.bake_bones = false;
    am6_free(&r);
}

static void test_am6_rigify(void) {
    printf("AM6: saída no rig do Rigify (706 ossos, gerado pelo Blender 5.1 e importado)\n");
    static Am6Rig r;
    if (!am6_rigify(&r)) {
        printf("    sem tests/data/blend/rigify/rigify_v501.blend: não testado\n");
        return;
    }
    int ik = poserig_ik_limb_count(&r.pr, r.a, r.m);
    CHECK(poserig_is_control_rig(r.a, r.m) && ik == 4 && poserig_body_control(r.a, r.m) == armature_find_bone(r.a, "torso") &&
              poserig_control(r.a, r.m, CR_SPINE2) == armature_find_bone(r.a, "spine_fk.002") && poserig_control(r.a, r.m, CR_HEAD) >= 0 &&
              poserig_control(r.a, r.m, CR_THIGH_L) == armature_find_bone(r.a, "thigh_fk.L"),
          "Rigify: %d membros em IK, o corpo anda pelo torso, a coluna pelos spine_fk, as pernas pelos thigh_fk", ik);
    // a leg in IK follows by its IK control (foot_ik.L) and its pole (thigh_ik_target.L)
    {
        int fik = armature_find_bone(r.a, "foot_ik.L");
        vec3 f0 = fik >= 0 ? bone_pose_head(&r.a->bones[fik]) : v3(0, 0, 0);
        // a drag that is put back afterwards: the checks below start from the rig's own pose
        vec3 target = v3_add(am6_handle(&r, PH_FOOT_L), v3(0.0f, -0.15f, 0.12f));
        poserig_begin(&r.pr);
        posedrag_begin(&r.d, r.a, r.m, PH_FOOT_L, false);
        posedrag_update(&r.d, r.a, r.m, target, NULL);
        float err = v3_len(v3_sub(am6_handle(&r, PH_FOOT_L), target));
        float fmoved = fik >= 0 ? v3_len(v3_sub(bone_pose_head(&r.a->bones[fik]), f0)) : 0.0f;
        posedrag_end(&r.d, r.a, r.m, false);
        poserig_cancel(&r.pr);
        printf("    perna E em IK: pé a %.2f mm do alvo, foot_ik.L andou %.0f mm, %d membro(s) pela alça IK\n", err * 1000.0f, fmoved * 1000.0f, r.pr.ik_limbs);
        CHECK(err < 5e-3f && fmoved > 0.05f && r.pr.ik_limbs >= 1, "Rigify: perna em IK seguida pela alça foot_ik.L (%.2f mm do alvo)", err * 1000.0f);
    }
    // the limbs to FK keeping the pose
    static CharIk before_fk, after_fk;
    charik_build(r.a, r.m, 0, &before_fk);
    int switched = poserig_limbs_to_fk(&r.pr, r.a, r.m);
    charik_build(r.a, r.m, 0, &after_fk);
    float moved = 0.0f;
    for (int i = 0; i < before_fk.n; i++) moved = fmaxf(moved, (float)am4_dist(before_fk.joints[i].pos, after_fk.joints[i].pos));
    printf("    passar os membros para FK: %d propriedades; a pose mexeu no máximo %.3f mm\n", switched, moved * 1000.0f);
    CHECK(switched == 4 && poserig_ik_limb_count(&r.pr, r.a, r.m) == 0 && moved < 0.01f, "Rigify: os 4 membros passam para FK e a pose fica (%.3f mm)", moved * 1000.0f);
    vec3 foot0[2] = { am6_handle(&r, PH_FOOT_L), am6_handle(&r, PH_FOOT_R) };
    int notc;
    bool has;
    double ms;
    if (getenv("AM6DBG")) { // which joints the rig does not bring to the solved pose
        static CharIk t;
        vec3 target = v3_add(am6_handle(&r, PH_HAND_R), v3(0.2f, -0.25f, 0.1f));
        poserig_begin(&r.pr);
        posedrag_begin(&r.d, r.a, r.m, PH_HAND_R, false);
        posedrag_update(&r.d, r.a, r.m, target, NULL);
        charik_build(r.a, r.m, 0, &t);
        printf("      refinou %d vezes, travadas %d, pino %.4f mm, iter %d\n", r.pr.refined, r.pr.locked, r.d.result.pin_error * 1000.0, r.d.result.iterations);
        for (int i = 0; i < t.n; i++) {
            float ang[3] = { 0, 0, 0 };
            charlimit_angles(r.a, r.m, t.role[i], ang);
            printf("      %-14s ctrl %-18s pos (%.3f %.3f %.3f) flex %.1f\n", charrole_code(t.role[i]), poserig_control(r.a, r.m, t.role[i]) >= 0 ? r.a->bones[poserig_control(r.a, r.m, t.role[i])].name : "-",
                   t.joints[i].pos[0], t.joints[i].pos[1], t.joints[i].pos[2], ang[0] / AM_DEG);
        }
        posedrag_end(&r.d, r.a, r.m, false);
        poserig_cancel(&r.pr);
    }
    float e = am6_drag(&r, PH_HAND_R, v3(0.2f, -0.25f, 0.1f), &ms);
    int n = am6_changed(&r, &notc, "forearm_fk.R", &has);
    float feet = fmaxf(v3_len(v3_sub(am6_handle(&r, PH_FOOT_L), foot0[0])), v3_len(v3_sub(am6_handle(&r, PH_FOOT_R), foot0[1])));
    printf("    mão direita: a %.2f mm do alvo; %d ossos mudaram (%d fora dos controles); pés %.3f mm; %d juntas travadas; %.2f ms\n", e * 1000.0f, n, notc, feet * 1000.0f,
           r.pr.locked, ms);
    CHECK(e < 0.01f && has && notc == 0 && feet < 0.005f, "Rigify: mão arrastada chega (%.2f mm) pelos controles FK, nenhum osso DEF, ORG ou MCH muda", e * 1000.0f);
    e = am6_drag(&r, PH_HIPS, v3(0, 0.12f, -0.15f), &ms);
    n = am6_changed(&r, &notc, "torso", &has);
    feet = fmaxf(v3_len(v3_sub(am6_handle(&r, PH_FOOT_L), foot0[0])), v3_len(v3_sub(am6_handle(&r, PH_FOOT_R), foot0[1])));
    printf("    quadril: a %.2f mm do alvo; joelhos %.0f e %.0f graus; pés %.3f mm; %d ossos mudaram (%d fora dos controles); %.2f ms\n", e * 1000.0f, am6_knee(&r, CR_SHIN_L),
           am6_knee(&r, CR_SHIN_R), feet * 1000.0f, n, notc, ms);
    CHECK(e < 0.01f && has && notc == 0 && feet < 0.005f && am6_knee(&r, CR_SHIN_L) > 20.0f, "Rigify: quadril arrastado pelo torso, os joelhos dobram e os pés ficam (%.3f mm)",
          feet * 1000.0f);
    am6_free(&r);
}

static void test_am6_all(void) {
    test_am6_autorig();
    test_am6_rigify();
}

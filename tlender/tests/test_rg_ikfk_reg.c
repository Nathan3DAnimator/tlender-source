// Regressions of IK and FK of the hands and feet and of "Configurar rig" (onda retarget universal, 20/11/2026):
// `tlender_tests rg-ikfk-testes`, also inside rg-retarget and am3. Synthetic rigs only (nothing of the user's files):
//   - the studio rig of the user's series (only IK in the limbs: the arm's IK aims at the hand itself, the foot under the
//     foot control, the clavicle aiming at the shoulder control): every limb by its IK, whatever the mode;
//   - the Tlender auto-rig with a mode per limb (feet in IK and hands in FK; all FK; all by "Usar o IK do rig");
//   - "Configurar rig" kept in the profile (.tlrtp) and a rig's own switch found by its name.
// Each bake is compared with the same rig without its constraints, the roles posed on their own bones (the solve itself).
// Included by test_am3.c after test_rg_ikfk.c (its helpers, and test_rg3_chars.c's).
#include "platform_files.h"
#include "retarget_profile.h"

typedef struct RgtCmp {
    float end, mid, rot, toe; // the worst hand / foot and elbow / knee distance over the leg, end orientation, toe direction
    int frames;
} RgtCmp;

static void rgt_plain(Armature* a) {
    for (int b = 0; b < a->bone_count; b++) a->bones[b].con_count = 0;
    for (int r = 0; r < CR_COUNT; r++) a->charmap->roles[r].control[0] = 0;
}

static RgtCmp rgt_compare(Scene* sa, int da, int f0, int f1, Scene* sb, int db) {
    RgtCmp c;
    memset(&c, 0, sizeof c);
    const Armature* aa = object_armature(sa, &sa->objects[da]);
    const Armature* ab = object_armature(sb, &sb->objects[db]);
    static const int MID[4] = { CR_FOREARM_L, CR_FOREARM_R, CR_SHIN_L, CR_SHIN_R }, END[4] = { CR_HAND_L, CR_HAND_R, CR_FOOT_L, CR_FOOT_R };
    int t0 = charmap_bone(aa, aa->charmap, CR_THIGH_L), t1 = charmap_bone(aa, aa->charmap, CR_SHIN_L), t2 = charmap_bone(aa, aa->charmap, CR_FOOT_L);
    float leg = t0 >= 0 && t1 >= 0 && t2 >= 0 ? v3_len(v3_sub(aa->bones[t1].head, aa->bones[t0].head)) + v3_len(v3_sub(aa->bones[t2].head, aa->bones[t1].head)) : 1.0f;
    for (int f = f0; f <= f1; f += 2, c.frames++) {
        anim_evaluate_scene(sa, (float)f), scene_update_world(sa);
        anim_evaluate_scene(sb, (float)f), scene_update_world(sb);
        for (int l = 0; l < 4; l++) {
            c.end = fmaxf(c.end, v3_len(v3_sub(rg3_world(sa, da, END[l]), rg3_world(sb, db, END[l]))) / leg);
            c.mid = fmaxf(c.mid, v3_len(v3_sub(rg3_world(sa, da, MID[l]), rg3_world(sb, db, MID[l]))) / leg);
            int e0 = charmap_bone(aa, aa->charmap, END[l]), e1 = charmap_bone(ab, ab->charmap, END[l]);
            if (e0 < 0 || e1 < 0) continue;
            float qa[4], qb[4];
            quat_from_mat4(mat4_mul(object_matrix(&sa->objects[da]), aa->bones[e0].pose), qa);
            quat_from_mat4(mat4_mul(object_matrix(&sb->objects[db]), ab->bones[e1].pose), qb);
            c.rot = fmaxf(c.rot, rgk_quat_angle(qa, qb));
            if (l >= 2) {
                int t = l == 2 ? CR_TOE_L : CR_TOE_R;
                if (charmap_bone(aa, aa->charmap, t) < 0) continue;
                vec3 va = v3_sub(rg3_world(sa, da, t), rg3_world(sa, da, END[l])), vb = v3_sub(rg3_world(sb, db, t), rg3_world(sb, db, END[l]));
                if (v3_len(va) > 1e-5f && v3_len(vb) > 1e-5f) c.toe = fmaxf(c.toe, rgi_ang(v3_norm(va), v3_norm(vb)));
            }
        }
    }
    return c;
}

// The studio rig (see the top): built on the scene's target armature, roles given by hand (the analyzer of rigs of their
// own is another front's work).
static void rgt_studio_rig(Armature* a, bool constraints) {
    rg3_bone(a, "BodyCtrl", v3(0, 0, 0), v3(0, 0.3f, 0), "", false);
    rg3_bone(a, "Spine", RG3_HIPS, RG3_CHEST, "BodyCtrl", false);
    rg3_bone(a, "Torax", RG3_CHEST, RG3_NECK, "Spine", true);
    rg3_bone(a, "Neck", RG3_NECK, RG3_HEAD, "Torax", true);
    rg3_bone(a, "Head", RG3_HEAD, v3(0, 0, 1.72f), "Neck", true);
    rg3_bone(a, "Clavicle", v3(0, 0, 1.40f), v3(0, 0, 1.45f), "Torax", false);
    rg3_bone(a, "PelvisCtrl", RG3_HIPS, v3(0, 0, 0.9f), "Spine", false);
    static const char* const base[15] = { "ShoulderCtrl", "Shoulder", "Arm1", "Arm2", "HandHeel", "ArmTrack", "Pelvis", "Leg1",
                                          "Leg2",         "FootCtrl", "ToeCtrl", "FootHeel", "Foot", "Toe", "LegTrack" };
    for (int s = 0; s < 2; s++) {
        char n[15][24];
        for (int k = 0; k < 15; k++) snprintf(n[k], 24, "%s.%s", base[k], s ? "R" : "L");
        vec3 sh = rg3_x(RG3_SHOULDER, s), el = rg3_x(RG3_ELBOW, s), wr = rg3_x(RG3_WRIST, s), hip = rg3_x(RG3_HIP, s), kn = rg3_x(RG3_KNEE, s);
        vec3 an = rg3_x(RG3_ANKLE, s), toe = rg3_x(RG3_TOE, s);
        rg3_bone(a, n[0], sh, v3_add(sh, v3(0, 0, 0.06f)), "Clavicle", false);
        rg3_bone(a, n[1], rg3_x(RG3_CLAV, s), sh, "Torax", false);
        rg3_bone(a, n[2], sh, el, n[0], false);
        rg3_bone(a, n[3], el, wr, n[2], true);
        rg3_bone(a, n[4], wr, rg3_x(v3(0.78f, 0, 1.40f), s), n[0], false);
        rg3_fingers(a, n[4], s, "Finger", s ? ".R" : ".L");
        rg3_bone(a, n[5], v3_add(el, v3(0, 0.35f, 0)), v3_add(el, v3(0, 0.45f, 0)), n[0], false);
        rg3_bone(a, n[6], rg3_x(v3(0.05f, 0, 0.97f), s), hip, "PelvisCtrl", false);
        rg3_bone(a, n[7], hip, kn, n[6], true);
        rg3_bone(a, n[8], kn, an, n[7], true);
        rg3_bone(a, n[9], v3_add(an, v3(0, 0.05f, -0.09f)), v3_add(toe, v3(0, 0, -0.02f)), "BodyCtrl", false);
        rg3_bone(a, n[10], toe, v3_add(toe, v3(0, 0, 0.05f)), n[9], false);
        rg3_bone(a, n[11], an, toe, n[10], false);
        rg3_bone(a, n[12], an, toe, n[11], false);
        rg3_bone(a, n[13], toe, v3_add(toe, v3(0, -0.06f, 0)), n[9], false);
        rg3_bone(a, n[14], v3_add(kn, v3(0, -0.5f, 0)), v3_add(kn, v3(0, -0.6f, 0)), "BodyCtrl", false);
        if (!constraints) continue;
        Bone* b = &a->bones[armature_find_bone(a, n[3])];
        int c = bone_constraint_add(b, CON_IK);
        snprintf(b->cons[c].target, sizeof b->cons[c].target, "%s", n[4]), snprintf(b->cons[c].pole, sizeof b->cons[c].pole, "%s", n[5]);
        b->cons[c].chain = 2, b->cons[c].pole_angle = -90.0f * AM_DEG;
        b = &a->bones[armature_find_bone(a, n[8])];
        c = bone_constraint_add(b, CON_IK);
        snprintf(b->cons[c].target, sizeof b->cons[c].target, "%s", n[11]), snprintf(b->cons[c].pole, sizeof b->cons[c].pole, "%s", n[14]);
        b->cons[c].chain = 2, b->cons[c].pole_angle = -90.0f * AM_DEG;
        b = &a->bones[armature_find_bone(a, n[1])];
        c = bone_constraint_add(b, CON_DAMPED_TRACK);
        snprintf(b->cons[c].target, sizeof b->cons[c].target, "%s", n[0]);
    }
    armature_update(a);
    static const char* const roles[][2] = { { "hips", "Spine" },           { "chest", "Torax" },        { "neck1", "Neck" },       { "head", "Head" },
                                            { "clavicle.L", "Shoulder.L" }, { "upper_arm.L", "Arm1.L" }, { "forearm.L", "Arm2.L" }, { "hand.L", "HandHeel.L" },
                                            { "thigh.L", "Leg1.L" },        { "shin.L", "Leg2.L" },      { "foot.L", "Foot.L" },    { "toe.L", "Toe.L" },
                                            { "clavicle.R", "Shoulder.R" }, { "upper_arm.R", "Arm1.R" }, { "forearm.R", "Arm2.R" }, { "hand.R", "HandHeel.R" },
                                            { "thigh.R", "Leg1.R" },        { "shin.R", "Leg2.R" },      { "foot.R", "Foot.R" },    { "toe.R", "Toe.R" } };
    CharMap* m = armature_charmap_ensure(a);
    for (size_t i = 0; m && i < sizeof roles / sizeof roles[0]; i++) charmap_assign(m, a, charrole_from_code(roles[i][0]), armature_find_bone(a, roles[i][1]));
    if (m) charpose_update(a, m);
}

static bool rgt_studio_bake(Rg3Scene* w, bool constraints, bool rig_to_fk, int arm_mode, RetargetJob* j, RetargetReport* rep) {
    if (!rg3_scene(w)) return false;
    rgt_studio_rig(w->a, constraints);
    scene_update_world(&w->s);
    rtjob_init(j);
    if (!rtjob_set_source(j, &w->s, w->src) || !rtjob_set_target(j, &w->s, w->dst)) return false;
    j->params.foot_contact = false;
    j->rig_to_fk = rig_to_fk;
    j->rig.limb[0].mode = j->rig.limb[1].mode = arm_mode;
    if (!constraints) rgt_plain(w->a);
    return rtjob_bake(j, &w->s, NULL, 0, 0, rep, NULL, NULL) > 0;
}

static void test_rgikfk_studio(void) {
    printf("Retarget: rig de estúdio só com IK (alvo do braço é a própria mão, pé sob o controle do pé, clavícula mirando o controle do ombro)\n");
    static Rg3Scene wa, wb;
    RetargetJob ja, jb;
    RetargetReport ra, rb;
    bool ok = rgt_studio_bake(&wb, false, true, PRL_AUTO, &jb, &rb);
    CHECK(ok, "assado B (o mesmo rig sem restrições)");
    if (ok && rg3_scene(&wa)) {
        // what "Configurar rig" finds: no FK in any limb, the IK controls and the poles
        rgt_studio_rig(wa.a, true);
        scene_update_world(&wa.s);
        PoseRigSetup found;
        bool has_fk[POSERIG_LIMBS];
        poserig_setup_detect(&wa.s, wa.dst, &found, has_fk);
        CHECK(!has_fk[0] && !has_fk[1] && !has_fk[2] && !has_fk[3], "nenhum membro tem cadeia FK (só IK, sem chave)");
        CHECK(!strcmp(found.limb[0].ik, "HandHeel.L") && !strcmp(found.limb[2].ik, "FootCtrl.L") && !strcmp(found.limb[3].ik, "FootCtrl.R"),
              "controle de IK achado: a própria mão (%s) e o controle do pé (%s)", found.limb[0].ik, found.limb[2].ik);
        CHECK(!strcmp(found.limb[1].pole, "ArmTrack.R") && !strcmp(found.limb[2].pole, "LegTrack.L"), "polos achados pelas restrições (%s, %s)", found.limb[1].pole,
              found.limb[2].pole);
        scene_clear(&wa.s);
    }
    static const struct { bool fk; int arms; const char* what; } runs[3] = {
        { true, PRL_AUTO, "padrão (IK do rig desligado)" }, { false, PRL_AUTO, "\"Usar o IK do rig\" ligado" }, { true, PRL_FK, "braços em FK pedido" } };
    for (int k = 0; ok && k < 3; k++) {
        if (!rgt_studio_bake(&wa, true, runs[k].fk, runs[k].arms, &ja, &ra)) {
            CHECK(false, "assado A (%s)", runs[k].what);
            break;
        }
        RgtCmp c = rgt_compare(&wa.s, ja.dst, ja.frame_start, ja.frame_end, &wb.s, wb.dst);
        printf("    %s: %d membros pelo IK; pior mão/pé %.2f%% da perna, cotovelo/joelho %.2f%%, giro da ponta %.2f°, ponta do pé %.2f°\n", runs[k].what, ra.ik_limbs,
               (double)(c.end * 100.0f), (double)(c.mid * 100.0f), (double)c.rot, (double)c.toe);
        CHECK(ra.ik_limbs == 4, "%s: os quatro membros vão pelo IK (%d)", runs[k].what, ra.ik_limbs);
        CHECK(c.end < 0.01f && c.mid < 0.02f && c.rot < 2.0f && c.toe < 3.0f,
              "%s: mão e pé onde o retarget os pôs (%.2f%%), cotovelo e joelho (%.2f%%), giro da mão/pé %.2f°, ponta do pé %.2f°", runs[k].what,
              (double)(c.end * 100.0f), (double)(c.mid * 100.0f), (double)c.rot, (double)c.toe);
        scene_clear(&wa.s);
    }
    scene_clear(&wb.s);
}

// The Tlender auto-rig (its IK/FK switches) with a mode per limb, against the same rig without constraints.
static bool rgt_autorig_bake(Scene* s, bool plain, bool rig_to_fk, int arms, int legs, RetargetJob* j, RetargetReport* rep) {
    scene_init_empty(s);
    s->fps = 30.0f, s->frame_start = 1, s->frame_end = 250;
    int src = rgw_skeleton(s, SKL_SOMA30, 1.6f, 2.0f);
    rgw_key_walk(s, src, SKL_SOMA30, 24, 30.0f);
    AutoRigReport ar;
    int meta = scene_add_metarig(s, METARIG_HUMAN, v3(0, 0, 0));
    int dst = meta >= 0 ? autorig_generate(s, meta, &ar) : -1;
    if (src < 0 || dst < 0) return false;
    scene_update_world(s);
    rtjob_init(j);
    if (!rtjob_set_source(j, s, src) || !rtjob_set_target(j, s, dst)) return false;
    j->params.foot_contact = false;
    j->rig_to_fk = rig_to_fk;
    for (int l = 0; l < POSERIG_LIMBS; l++) j->rig.limb[l].mode = l < 2 ? arms : legs;
    if (plain) rgt_plain(object_armature(s, &s->objects[j->dst]));
    return rtjob_bake(j, s, NULL, 0, 0, rep, NULL, NULL) > 0;
}

static void test_rgikfk_modes(void) {
    printf("Retarget: modo por membro no auto-rig (pés em IK e mãos em FK, tudo FK, tudo pelo IK do rig)\n");
    static Scene sa, sb;
    RetargetJob ja, jb;
    RetargetReport ra, rb;
    if (!rgt_autorig_bake(&sb, true, true, PRL_AUTO, PRL_AUTO, &jb, &rb)) {
        CHECK(false, "assado B (auto-rig sem restrições)");
        scene_clear(&sb);
        return;
    }
    static const struct { bool fk; int arms, legs, ik_limbs; const char* what; } runs[3] = {
        { true, PRL_FK, PRL_IK, 2, "pés em IK, mãos em FK" }, { true, PRL_AUTO, PRL_AUTO, 0, "tudo FK (o padrão)" }, { false, PRL_AUTO, PRL_AUTO, 4, "\"Usar o IK do rig\"" } };
    for (int k = 0; k < 3; k++) {
        if (!rgt_autorig_bake(&sa, false, runs[k].fk, runs[k].arms, runs[k].legs, &ja, &ra)) {
            CHECK(false, "assado A (%s)", runs[k].what);
            break;
        }
        // the switches as the modes say, after the bake
        int sw_ok = 0;
        for (int l = 0; l < POSERIG_LIMBS; l++) {
            float fk = 1.0f, ik = 0.0f;
            int p = poserig_limb_switch(&sa, ja.dst, &ja.rig, l, &fk, &ik);
            bool want_ik = runs[k].ik_limbs == 4 || (runs[k].ik_limbs == 2 && l >= 2);
            sw_ok += p >= 0 && fabsf(sa.rig.props[p].value - (want_ik ? ik : fk)) < 1e-4f;
        }
        RgtCmp c = rgt_compare(&sa, ja.dst, ja.frame_start, ja.frame_end, &sb, jb.dst);
        printf("    %s: %d membros pelo IK, %d chaves certas; pior mão/pé %.2f%% da perna, cotovelo/joelho %.2f%%, giro %.2f°\n", runs[k].what, ra.ik_limbs, sw_ok,
               (double)(c.end * 100.0f), (double)(c.mid * 100.0f), (double)c.rot);
        CHECK(ra.ik_limbs == runs[k].ik_limbs && sw_ok == 4, "%s: %d membros pelo IK (esperado %d), chaves IK/FK %d de 4 como o modo diz", runs[k].what, ra.ik_limbs,
              runs[k].ik_limbs, sw_ok);
        CHECK(c.end < 0.01f && c.mid < 0.02f && c.rot < 2.0f, "%s: mãos e pés onde o retarget os pôs (%.2f%%), cotovelo/joelho %.2f%%, giro %.2f°", runs[k].what,
              (double)(c.end * 100.0f), (double)(c.mid * 100.0f), (double)c.rot);
        scene_clear(&sa);
    }
    scene_clear(&sb);
}

// "Configurar rig" in the profile: written, read back and applied (names with spaces), an older profile without it is
// automatic; and the switch of a rig of its own found by its name.
static void test_rgikfk_profile(void) {
    printf("Retarget: Configurar rig no perfil (.tlrtp) e a chave IK/FK achada pelo nome\n");
    static Rg3Scene w;
    if (!rg3_scene(&w)) {
        CHECK(false, "cena");
        return;
    }
    rgt_studio_rig(w.a, true);
    int settings = rg3_bone(w.a, "Left.Arm (Settings Panel)", v3(0.3f, 0.3f, 1.6f), v3(0.3f, 0.3f, 1.7f), "BodyCtrl", false);
    rg3_bone(w.a, "Legs Settings", v3(-0.3f, 0.3f, 1.6f), v3(-0.3f, 0.3f, 1.7f), "BodyCtrl", false);
    armature_update(w.a);
    int p0 = rig_prop_add(&w.s, w.dst, "Left.Arm (Settings Panel)", "Ik/Fk Left Arm", PROP_FLOAT);
    int p3 = rig_prop_add(&w.s, w.dst, "Legs Settings", "FK_IK_R_leg", PROP_FLOAT);
    if (p3 >= 0) w.s.rig.props[p3].min = 0.0f, w.s.rig.props[p3].max = 10.0f;
    scene_update_world(&w.s);
    RetargetJob j;
    rtjob_init(&j);
    bool set = settings >= 0 && rtjob_set_source(&j, &w.s, w.src) && rtjob_set_target(&j, &w.s, w.dst);
    PoseRigSetup found;
    poserig_setup_detect(&w.s, w.dst, &found, NULL);
    CHECK(set && p0 >= 0 && !strcmp(found.limb[0].switch_prop, "Ik/Fk Left Arm") && !strcmp(found.limb[0].switch_bone, "Left.Arm (Settings Panel)") &&
              found.limb[0].switch_fk == 1.0f && found.limb[0].switch_ik == 0.0f && !found.limb[1].switch_prop[0],
          "chave do braço esquerdo achada pelo nome (\"%s\" em \"%s\", FK %.0f, IK %.0f); o direito sem chave", found.limb[0].switch_prop, found.limb[0].switch_bone,
          (double)found.limb[0].switch_fk, (double)found.limb[0].switch_ik);
    CHECK(!strcmp(found.limb[3].switch_prop, "FK_IK_R_leg") && found.limb[3].switch_fk == 0.0f && found.limb[3].switch_ik == 10.0f,
          "chave \"FK_IK\" (FK primeiro): FK 0, IK no máximo dela (%.0f / %.0f)", (double)found.limb[3].switch_fk, (double)found.limb[3].switch_ik);
    // the setup into a profile and back
    j.rig.limb[0].mode = PRL_FK, j.rig.limb[2].mode = PRL_IK, j.rig.limb[3].mode = PRL_FK;
    snprintf(j.rig.limb[0].ik, sizeof j.rig.limb[0].ik, "%s", "HandHeel.L");
    snprintf(j.rig.limb[2].pole, sizeof j.rig.limb[2].pole, "%s", "LegTrack.L");
    snprintf(j.rig.limb[1].switch_bone, sizeof j.rig.limb[1].switch_bone, "%s", "Left.Arm (Settings Panel)");
    snprintf(j.rig.limb[1].switch_prop, sizeof j.rig.limb[1].switch_prop, "%s", "Ik/Fk Left Arm");
    j.rig.limb[1].switch_fk = 0.0f, j.rig.limb[1].switch_ik = 1.0f;
    snprintf(j.rig.body, sizeof j.rig.body, "%s", "BodyCtrl");
    char dir[1100], path[1200], old_path[1200], err[256] = "";
    snprintf(dir, sizeof dir, "%s/tlender_rg_configurar_rig", getenv("TEMP") ? getenv("TEMP") : ".");
    tl_make_dirs(dir);
    RtProfile p, q, o;
    rtprof_init(&p), rtprof_init(&q), rtprof_init(&o);
    rtprof_path(dir, "Rig de estudio", path, sizeof path);
    bool saved = rtprof_capture(&p, "Rig de estudio", &w.s, &j, NULL) && rtprof_save(&p, path, err, sizeof err);
    bool loaded = saved && rtprof_load(&q, path, err, sizeof err);
    CHECK(loaded && !memcmp(&q.rig, &j.rig, sizeof q.rig), "Configurar rig gravado e lido igual (modos, controle de IK, polo, chave com espaços, corpo)");
    RetargetJob j2;
    rtjob_init(&j2);
    j2.dst = w.dst;
    CHECK(loaded && rtprof_apply(&q, &w.s, w.dst, &j2, NULL) >= 0 && !memcmp(&j2.rig, &j.rig, sizeof j2.rig) && rtprof_match(&q, &w.s, w.dst) >= RTPROF_MATCH,
          "o perfil aplicado a outro personagem do mesmo rig traz o Configurar rig");
    // an older profile (no "rig" lines): automatic
    FILE* f = loaded ? tl_fopen(path, "rb") : NULL;
    snprintf(old_path, sizeof old_path, "%s/antigo.tlrtp", dir);
    FILE* g = f ? tl_fopen(old_path, "wb") : NULL;
    char line[1024];
    while (f && g && fgets(line, sizeof line, f))
        if (strncmp(line, "rig ", 4) != 0) fputs(line, g);
    if (f) fclose(f);
    if (g) fclose(g);
    CHECK(g && rtprof_load(&o, old_path, err, sizeof err) && poserig_setup_is_default(&o.rig), "perfil antigo (sem as linhas rig): tudo automático");
    rtprof_free(&p), rtprof_free(&q), rtprof_free(&o);
    tl_remove_file(path), tl_remove_file(old_path);
    scene_clear(&w.s);
}

// The studio rig with a face panel's properties (a character of the series): the hand and the pole hang from no bone but
// switch their parent between the shoulder control and the body control by two Child Of each, whose influences drivers
// read from "IK Parent | HandHeel.L" / "IK Parent | ArmTrack.L" (1: the body); the shoulder control is a Child Of the
// clavicle. A space, not an IK/FK switch: taken for one, "to FK" moved the hands to the other parent (2,6 m off) and the
// shoulder control ran away (it was moved without its Child Of).
static void rgt_child_of(Bone* b, const char* target, float influence) {
    int c = bone_constraint_add(b, CON_CHILD_OF);
    if (c < 0) return;
    snprintf(b->cons[c].target, sizeof b->cons[c].target, "%s", target);
    b->cons[c].influence = influence;
}
static void rgt_space_drivers(Scene* s, int obj, const char* bone, const char* prop) {
    for (int k = 0; k < 2; k++) {
        char con[8];
        snprintf(con, sizeof con, "con%d", k);
        int d = rig_driver_add(s, obj, bone, CH_PROP, con);
        if (d < 0) continue;
        Driver* dr = &s->rig.drivers[d];
        if (dr->var_count == 0) rig_driver_var_add(s, d, DVAR_SINGLE_PROP);
        DriverTarget* t = &dr->vars[0].t[0];
        t->object = obj, t->channel = CH_PROP;
        snprintf(t->bone, sizeof t->bone, "%s", bone), snprintf(t->prop, sizeof t->prop, "%s", prop);
        if (k == 0) dr->type = DRIVER_EXPR, snprintf(dr->expr, sizeof dr->expr, "%s", "1 - var");
    }
}
static void rgt_space_rig(Rg3Scene* w, bool constraints) {
    Armature* a = w->a;
    rgt_studio_rig(a, constraints);
    for (int s = 0; s < 2; s++) {
        char hand[24], pole[24], sh[24], prop_h[64], prop_p[64];
        snprintf(hand, 24, "HandHeel.%s", s ? "R" : "L"), snprintf(pole, 24, "ArmTrack.%s", s ? "R" : "L"), snprintf(sh, 24, "ShoulderCtrl.%s", s ? "R" : "L");
        snprintf(prop_h, 64, "IK Parent | %s", hand), snprintf(prop_p, 64, "IK Parent | %s", pole);
        int hb = armature_find_bone(a, hand), pb = armature_find_bone(a, pole), sb = armature_find_bone(a, sh);
        armature_set_bone_parent(a, hb, -1, false);
        armature_set_bone_parent(a, pb, -1, false);
        armature_set_bone_parent(a, sb, -1, false);
        if (!constraints) continue;
        rgt_child_of(&a->bones[hb], sh, 0.0f), rgt_child_of(&a->bones[hb], "BodyCtrl", 1.0f);
        rgt_child_of(&a->bones[pb], sh, 0.0f), rgt_child_of(&a->bones[pb], "BodyCtrl", 1.0f);
        rgt_child_of(&a->bones[sb], "Clavicle", 1.0f);
        int p = rig_prop_add(&w->s, w->dst, hand, prop_h, PROP_FLOAT);
        if (p >= 0) w->s.rig.props[p].value = 1.0f, w->s.rig.props[p].max = 1.0f;
        p = rig_prop_add(&w->s, w->dst, pole, prop_p, PROP_FLOAT);
        if (p >= 0) w->s.rig.props[p].value = 1.0f, w->s.rig.props[p].max = 1.0f;
        rgt_space_drivers(&w->s, w->dst, hand, prop_h);
        rgt_space_drivers(&w->s, w->dst, pole, prop_p);
    }
    armature_update(a);
    rig_touch(&w->s);
}

static void test_rgikfk_space(void) {
    printf("Retarget: rig de estúdio com troca de espaço (\"IK Parent\": a mão e o polo entre o ombro e o corpo por Child Of) não é chave IK/FK\n");
    static Rg3Scene wa, wb;
    RetargetJob ja, jb;
    RetargetReport ra, rb;
    bool ok = rg3_scene(&wb);
    if (ok) {
        rgt_space_rig(&wb, false);
        scene_update_world(&wb.s);
        rtjob_init(&jb);
        ok = rtjob_set_source(&jb, &wb.s, wb.src) && rtjob_set_target(&jb, &wb.s, wb.dst);
        jb.params.foot_contact = false;
        rgt_plain(wb.a);
        ok = ok && rtjob_bake(&jb, &wb.s, NULL, 0, 0, &rb, NULL, NULL) > 0;
    }
    CHECK(ok, "assado B (o mesmo rig sem restrições)");
    for (int k = 0; ok && k < 2; k++) {
        if (!rg3_scene(&wa)) break;
        rgt_space_rig(&wa, true);
        scene_update_world(&wa.s);
        rtjob_init(&ja);
        bool set = rtjob_set_source(&ja, &wa.s, wa.src) && rtjob_set_target(&ja, &wa.s, wa.dst);
        ja.params.foot_contact = false;
        ja.rig_to_fk = k == 0; // the window's default, then "Usar o IK do rig"
        bool has_fk[POSERIG_LIMBS];
        PoseRigSetup found;
        poserig_setup_detect(&wa.s, wa.dst, &found, has_fk);
        if (k == 0)
            CHECK(set && !poserig_own_switch(&wa.s, wa.dst) && !found.limb[0].switch_prop[0] && !found.limb[1].switch_prop[0] && !has_fk[0] && !has_fk[1],
                  "\"IK Parent\" não é chave IK/FK (chave própria %d, achada \"%s\"); os braços só têm IK", poserig_own_switch(&wa.s, wa.dst), found.limb[0].switch_prop);
        int ph = rig_prop_find(&wa.s, wa.dst, "HandHeel.L", "IK Parent | HandHeel.L");
        bool baked = set && rtjob_bake(&ja, &wa.s, NULL, 0, 0, &ra, NULL, NULL) > 0;
        RgtCmp c = rgt_compare(&wa.s, ja.dst, ja.frame_start, ja.frame_end, &wb.s, wb.dst);
        printf("    %s: %d membros pelo IK; pior mão/pé %.2f%% da perna, cotovelo/joelho %.2f%%, giro %.2f°; \"IK Parent\" = %.2f\n", k ? "IK do rig" : "padrão",
               ra.ik_limbs, (double)(c.end * 100.0f), (double)(c.mid * 100.0f), (double)c.rot, ph >= 0 ? (double)wa.s.rig.props[ph].value : -1.0);
        CHECK(baked && ra.ik_limbs == 4 && c.end < 0.01f && c.mid < 0.02f && c.rot < 2.0f && ph >= 0 && wa.s.rig.props[ph].value == 1.0f,
              "%s: 4 membros pelo IK (%d), mão onde o retarget a pôs (%.2f%% da perna, giro %.2f°), a propriedade de espaço como estava",
              k ? "\"Usar o IK do rig\"" : "padrão", ra.ik_limbs, (double)(c.end * 100.0f), (double)c.rot);
        scene_clear(&wa.s);
    }
    scene_clear(&wb.s);
}

static void test_rgikfk_all(void) {
    test_rgikfk_space();
    test_rgikfk_studio();
    test_rgikfk_modes();
    test_rgikfk_profile();
}

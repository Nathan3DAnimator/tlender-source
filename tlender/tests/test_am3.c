// Tests of the third part of the plan's "Pose e movimento" block (Part 15, stage 2: AM10 the analyzer v1 and the class
// of the rig, AM7 the correspondence screen, AM11 the retarget, AM13 BVH, AM14 the library of source skeletons, AM8
// Motion Check, AM29 the locks in time, AM9 the editable trail). Included by test_core.c after test_am2.c (it uses
// the skeleton builders of test_am.c). `tlender_tests am3` runs them.

// --- AM10: the class of the rig and the report ------------------------------------------------------------------------------

static int am10_chain(Armature* a, const char* name, int parent, vec3 from, vec3 step, int count) {
    int prev = parent;
    for (int i = 0; i < count; i++) {
        vec3 h = v3_add(from, v3_scale(step, (float)i)), t = v3_add(from, v3_scale(step, (float)(i + 1)));
        int b = armature_add_bone(a, name, h, t);
        if (prev >= 0) armature_set_bone_parent(a, b, prev, i > 0);
        prev = b;
    }
    return prev;
}

// A biped robot made here: the body of the unnamed test skeleton plus a second pair of arms on the chest.
static void am10_build_robot(Armature* a, AmSkel* sk) {
    am_skel_build(a, sk, &AM_CONVS[AM_CONV_COUNT - 1], 0.0f);
    int chest = -1;
    for (int b = 0; b < a->bone_count; b++)
        if (sk->role[b] == CR_CHEST) chest = b;
    for (int s = 0; s < 2; s++) {
        float mx = s ? -1.0f : 1.0f;
        am10_chain(a, "servo", chest, v3(0.14f * mx, 0, 1.25f), v3(0.2f * mx, 0, 0), 3);
    }
    armature_update(a);
}

// A horse made here, without names: horizontal spine, four legs of four bones, neck, head and a tail.
static void am10_build_horse(Armature* a) {
    armature_init(a);
    int hips = armature_add_bone(a, "h", v3(0, 0.6f, 1.3f), v3(0, 0.3f, 1.32f));
    int sp = am10_chain(a, "h", hips, v3(0, 0.3f, 1.32f), v3(0, -0.3f, 0.0f), 2);
    int chest = armature_add_bone(a, "h", v3(0, -0.3f, 1.32f), v3(0, -0.6f, 1.36f));
    armature_set_bone_parent(a, chest, sp, true);
    int neck = am10_chain(a, "h", chest, v3(0, -0.6f, 1.36f), v3(0, -0.2f, 0.3f), 2);
    int head = armature_add_bone(a, "h", v3(0, -1.0f, 1.96f), v3(0, -1.35f, 1.8f));
    armature_set_bone_parent(a, head, neck, true);
    am10_chain(a, "h", hips, v3(0, 0.6f, 1.3f), v3(0, 0.15f, -0.15f), 4); // tail
    for (int leg = 0; leg < 4; leg++) {
        float x = (leg & 1) ? -0.18f : 0.18f, y = leg < 2 ? 0.55f : -0.5f;
        am10_chain(a, "h", leg < 2 ? hips : chest, v3(x, y, 1.2f), v3(0, 0, -0.3f), 4);
    }
    armature_update(a);
}

// A spider made here, without names: an abdomen, a thorax with four pairs of legs of three bones, a head.
static void am10_build_spider(Armature* a, int pairs) {
    armature_init(a);
    int abdomen = armature_add_bone(a, "a", v3(0, 0.5f, 0.3f), v3(0, 0.15f, 0.3f));
    int thorax = armature_add_bone(a, "a", v3(0, 0.15f, 0.3f), v3(0, -0.15f, 0.3f));
    armature_set_bone_parent(a, thorax, abdomen, true);
    int head = armature_add_bone(a, "a", v3(0, -0.15f, 0.3f), v3(0, -0.3f, 0.28f));
    armature_set_bone_parent(a, head, thorax, true);
    for (int p = 0; p < pairs; p++)
        for (int s = 0; s < 2; s++) {
            float mx = s ? -1.0f : 1.0f, y = -0.12f + 0.08f * (float)p;
            int b0 = armature_add_bone(a, "a", v3(0.08f * mx, y, 0.3f), v3(0.3f * mx, y * 1.5f, 0.45f));
            int b1 = armature_add_bone(a, "a", v3(0.3f * mx, y * 1.5f, 0.45f), v3(0.55f * mx, y * 2.0f, 0.2f));
            int b2 = armature_add_bone(a, "a", v3(0.55f * mx, y * 2.0f, 0.2f), v3(0.65f * mx, y * 2.2f, 0.0f));
            armature_set_bone_parent(a, b0, thorax, false);
            armature_set_bone_parent(a, b1, b0, true);
            armature_set_bone_parent(a, b2, b1, true);
        }
    armature_update(a);
}

static void am10_build_snake(Armature* a) {
    armature_init(a);
    am10_chain(a, "s", -1, v3(0, -1.0f, 0.05f), v3(0, 0.2f, 0), 12);
    armature_update(a);
}

static int am10_chain_kinds(const CharMap* m, int kind) {
    int n = 0;
    for (int i = 0; i < m->chain_count; i++) n += m->chains[i].kind == kind;
    return n;
}

// The nine reference rigs of the plan's AM33 and the class each must get. The auto-rig and the Rigify rig are the
// real ones; Mixamo, the UE mannequin and VRoid are skeletons made here with each program's public bone names (their
// files are not in the repository); the robot, the horse, the spider and the snake are made here.
static void test_am10_rigs(void) {
    printf("AM10: classe dos 9 rigs de referência\n");
    static Scene s;
    static Armature a;
    static AmSkel sk;
    static CharMap m;
    CharAnalysis rep;
    CharClassInfo ci;
    AutoRigReport ar;
    // 1: the auto-rig human
    scene_init_empty(&s);
    int meta = scene_add_metarig(&s, METARIG_HUMAN, v3(0, 0, 0));
    int rig = autorig_generate(&s, meta, &ar);
    const Armature* ra = rig >= 0 ? object_armature(&s, &s.objects[rig]) : NULL;
    bool ok = ra && charmap_analyze(ra, NULL, &m, &rep);
    if (ok) charmap_classify(ra, &m, &ci);
    CHECK(ok && rep.rig_class == CRC_HUMANOID && ci.reason == CCR_ALL_MAIN && ci.leg_pairs == 1 && ci.extra_limbs == 0,
          "1 auto-rig humano (gerado): %s, %d par de pernas, %d membros a mais", ok ? charmap_class_code(rep.rig_class) : "-", ci.leg_pairs, ci.extra_limbs);
    if (ok) printf("    auto-rig humano: braço/perna %.2f, perna/altura %.2f\n", (double)ci.arm_leg_ratio, (double)ci.leg_height_ratio);
    scene_clear(&s);
    // 2: Blender's Rigify rig
    char path[600];
    snprintf(path, sizeof path, "%s/tests/data/blend/rigify/rigify_v501.blend", TLENDER_SOURCE_DIR);
    scene_init_empty(&s);
    BlendImport imp;
    if (bi_import(&s, path, false, &imp)) {
        blend_import_free(&imp);
        int ro = bi_find_object(&s, "rig");
        ra = ro >= 0 ? object_armature(&s, &s.objects[ro]) : NULL;
        ok = ra && charmap_analyze(ra, NULL, &m, &rep);
        if (ok) charmap_classify(ra, &m, &ci);
        CHECK(ok && rep.rig_class == CRC_HUMANOID && ci.reason == CCR_ALL_MAIN, "2 Rigify (Blender 5.1): %s (%s)", ok ? charmap_class_code(rep.rig_class) : "-",
              ok ? charmap_class_reason_name(ci.reason) : "");
        if (ok) printf("    Rigify: braço/perna %.2f, perna/altura %.2f, %d cadeias\n", (double)ci.arm_leg_ratio, (double)ci.leg_height_ratio, m.chain_count);
        scene_clear(&s);
    } else CHECK(false, "2 Rigify: importar %s", path);
    // 3, 4, 5: Mixamo, the UE mannequin and VRoid by their names
    static const char* const label[3] = { "3 Mixamo", "4 manequim da UE", "5 VRoid" };
    for (int c = 1; c <= 3; c++) {
        am_skel_build(&a, &sk, &AM_CONVS[c], c == 2 ? 45.0f : 0.0f);
        ok = charmap_analyze(&a, NULL, &m, &rep);
        charmap_classify(&a, &m, &ci);
        CHECK(ok && rep.rig_class == CRC_HUMANOID && ci.reason == CCR_ALL_MAIN && strcmp(rep.convention, AM_CONVS[c].id) == 0,
              "%s (esqueleto feito aqui com os nomes): %s, convenção %s", label[c - 1], charmap_class_code(rep.rig_class), rep.convention);
        armature_free(&a);
    }
    // 6: the robot
    am10_build_robot(&a, &sk);
    ok = charmap_analyze(&a, NULL, &m, &rep);
    charmap_classify(&a, &m, &ci);
    CHECK(ok && rep.rig_class == CRC_NEAR_HUMAN && ci.reason == CCR_EXTRA_LIMBS && ci.extra_limbs == 2 && am10_chain_kinds(&m, CCK_ARM) == 2 &&
              rep.main_mapped == rep.main_total,
          "6 robô de quatro braços (feito aqui): %s, %d membros a mais, %d cadeias de braço, %d de %d principais", charmap_class_code(rep.rig_class),
          ci.extra_limbs, am10_chain_kinds(&m, CCK_ARM), rep.main_mapped, rep.main_total);
    armature_free(&a);
    // 7: the horse
    am10_build_horse(&a);
    ok = charmap_analyze(&a, NULL, &m, &rep);
    charmap_classify(&a, &m, &ci);
    CHECK(ok && rep.rig_class == CRC_QUADRUPED && ci.reason == CCR_FOUR_LEGS && ci.leg_pairs == 2 && am10_chain_kinds(&m, CCK_LEG) == 2 &&
              am10_chain_kinds(&m, CCK_TAIL) == 1,
          "7 cavalo (feito aqui, sem nomes): %s, %d pares de pernas, %d cadeias de perna da frente, %d de cauda", charmap_class_code(rep.rig_class),
          ci.leg_pairs, am10_chain_kinds(&m, CCK_LEG), am10_chain_kinds(&m, CCK_TAIL));
    armature_free(&a);
    // 8: the spider
    am10_build_spider(&a, 4);
    ok = charmap_analyze(&a, NULL, &m, &rep);
    charmap_classify(&a, &m, &ci);
    CHECK(ok && rep.rig_class == CRC_NON_HUMAN && ci.reason == CCR_MANY_LEGS && ci.leg_pairs == 4 && am10_chain_kinds(&m, CCK_LEG) == 8 && rep.mapped == 0,
          "8 aranha (feita aqui): %s, %d pares de pernas, %d cadeias de perna, %d papéis", charmap_class_code(rep.rig_class), ci.leg_pairs,
          am10_chain_kinds(&m, CCK_LEG), rep.mapped);
    int legs_ok = 0;
    for (int i = 0; i < m.chain_count; i++) legs_ok += m.chains[i].kind == CCK_LEG && charmap_chain_bones(&a, &m.chains[i], NULL, 0) == 3;
    CHECK(legs_ok == 8 && strcmp(m.chains[0].name, "leg_1.L") == 0 && strcmp(m.chains[7].name, "leg_4.R") == 0,
          "aranha: as 8 pernas com os seus 3 ossos, leg_1 na frente (%s ... %s)", m.chains[0].name, m.chains[7].name);
    armature_free(&a);
    // 9: the snake
    am10_build_snake(&a);
    ok = charmap_analyze(&a, NULL, &m, &rep);
    charmap_classify(&a, &m, &ci);
    CHECK(ok && rep.rig_class == CRC_NON_HUMAN && ci.reason == CCR_ONLY_CHAINS && rep.mapped == 0 && m.chain_count == 1,
          "9 cobra (feita aqui, 12 ossos): %s, %d cadeia", charmap_class_code(rep.rig_class), m.chain_count);
    armature_free(&a);
}

static void test_am10_classes(void) {
    printf("AM10: as outras classes e os motivos\n");
    static Scene s;
    static Armature a;
    static AmSkel sk;
    static CharMap m;
    CharAnalysis rep;
    CharClassInfo ci;
    // the mechanical presets
    int mech = 0;
    for (int p = 0; p < MECH_COUNT; p++) {
        scene_init_empty(&s);
        int o = scene_add_mech_rig(&s, p, v3(0, 0, 0));
        const Armature* ma = o >= 0 ? object_armature(&s, &s.objects[o]) : NULL;
        bool ok = ma && charmap_analyze(ma, NULL, &m, &rep);
        if (ok && rep.rig_class == CRC_MECHANICAL) mech++;
        else printf("    preset mecânico %d: %s\n", p, ok ? charmap_class_code(rep.rig_class) : "sem armature");
        scene_clear(&s);
    }
    CHECK(mech == MECH_COUNT, "os %d rigs mecânicos (pistão, engrenagens, corrente, cabo): classe mecânico em %d", MECH_COUNT, mech);
    // a biped with the arms of a gorilla: every main role, other proportions
    am_skel_build(&a, &sk, &AM_CONVS[1], 0.0f);
    for (int b = 0; b < a.bone_count; b++) {
        int role = sk.role[b];
        int left = charrole_side(role) == 2 ? charrole_mirror(role) : role;
        if (left < CR_UPPER_ARM_L || left > CR_PINKY3_L) continue;
        float mx = charrole_side(role) == 2 ? -1.0f : 1.0f;
        a.bones[b].head.x = mx * (0.15f + (fabsf(a.bones[b].head.x) - 0.15f) * 2.6f);
        a.bones[b].tail.x = mx * (0.15f + (fabsf(a.bones[b].tail.x) - 0.15f) * 2.6f);
    }
    armature_update(&a);
    bool ok = charmap_analyze(&a, NULL, &m, &rep);
    charmap_classify(&a, &m, &ci);
    CHECK(ok && rep.rig_class == CRC_NEAR_HUMAN && ci.reason == CCR_PROPORTIONS && rep.main_mapped == rep.main_total,
          "bípede com braços 2,6 vezes mais longos: %s (braço/perna %.2f)", charmap_class_code(rep.rig_class), (double)ci.arm_leg_ratio);
    armature_free(&a);
    // a biped without hands: main roles missing
    am_skel_build(&a, &sk, &AM_CONVS[5], 0.0f); // the Biped names have no fingers
    for (int b = 0; b < a.bone_count; b++) a.bones[b].select = sk.role[b] == CR_HAND_L || sk.role[b] == CR_HAND_R;
    armature_delete_selected(&a);
    armature_update(&a);
    ok = charmap_analyze(&a, NULL, &m, &rep);
    charmap_classify(&a, &m, &ci);
    CHECK(ok && rep.rig_class == CRC_NEAR_HUMAN && ci.reason == CCR_MISSING_MAIN && rep.main_mapped == rep.main_total - 2,
          "bípede sem mãos: %s, %d de %d principais", charmap_class_code(rep.rig_class), rep.main_mapped, rep.main_total);
    // the class follows the map when it is edited by hand
    charmap_set_role(&m, CR_HAND_L, "Bip01 L Forearm", "", 1.0f, CSRC_MANUAL);
    charmap_set_role(&m, CR_HAND_R, "Bip01 R Forearm", "", 1.0f, CSRC_MANUAL);
    charmap_classify(&a, &m, &ci);
    CHECK(m.rig_class == CRC_NEAR_HUMAN && ci.reason == CCR_MISSING_MAIN, "papéis trocados à mão: a classe é recalculada (%s)", charmap_class_code(m.rig_class));
    armature_free(&a);
    // an insect: three pairs
    am10_build_spider(&a, 3);
    ok = charmap_analyze(&a, NULL, &m, &rep);
    CHECK(ok && rep.rig_class == CRC_NON_HUMAN && am10_chain_kinds(&m, CCK_LEG) == 6, "inseto de 6 pernas: %s, %d cadeias de perna",
          charmap_class_code(rep.rig_class), am10_chain_kinds(&m, CCK_LEG));
    armature_free(&a);
    // every class has its path and every reason its sentence
    bool texts = true;
    for (int c = 0; c < CRC_COUNT; c++) texts = texts && charmap_class_path(c)[0];
    for (int r = 1; r < CCR_COUNT; r++) texts = texts && charmap_class_reason_name(r)[0];
    for (int k = 0; k < CCHK_COUNT; k++) texts = texts && charmap_check_kind_name(k)[0];
    CHECK(texts, "toda classe tem o seu caminho, todo motivo e todo item do relatório a sua frase");
    CHECK(charmap_chain_kind_from_code("arm") == CCK_ARM && strcmp(charmap_chain_kind_code(CCK_ARM), "arm") == 0, "cadeia de braço: tipo novo nos arquivos");
}

static int am10_find(const CharCheckItem* it, int n, int kind, int role) {
    for (int i = 0; i < n; i++)
        if (it[i].kind == kind && (role == CR_NONE || it[i].role == role)) return i;
    return -1;
}

static void test_am10_report(void) {
    printf("AM10: relatório junto do Check Rig\n");
    static Armature a;
    static AmSkel sk;
    static CharMap m;
    CharAnalysis rep;
    CharCheckItem it[64];
    char text[300];
    // a clean humanoid with limits: no error
    am_skel_build(&a, &sk, &AM_CONVS[2], 0.0f);
    charmap_analyze(&a, NULL, &m, &rep);
    charpose_update(&a, &m);
    charlimit_preset_human(&m);
    int n = charmap_check(&a, &m, it, 64), errors = 0;
    for (int i = 0; i < n && i < 64; i++) errors += it[i].error;
    CHECK(errors == 0 && am10_find(it, n, CCHK_NO_LIMITS, CR_NONE) < 0 && am10_find(it, n, CCHK_NO_FINGERS, CR_NONE) < 0,
          "humanoide completo com limites: nenhum erro (%d itens)", n);
    // a missing main role, with the candidate
    static CharMap edit;
    edit = m;
    charmap_set_role(&edit, CR_HAND_L, "", "", 0.0f, CSRC_NONE);
    n = charmap_check(&a, &edit, it, 64);
    int k = am10_find(it, n, CCHK_MISSING_MAIN, CR_HAND_L);
    CHECK(k == 0 && it[k].error && it[k].why == CCW_NONE && it[k].bone == armature_find_bone(&a, "hand_l"),
          "mão esquerda sem osso: erro, primeiro da lista, com o candidato (o único osso livre abaixo do antebraço)");
    if (k >= 0) {
        charmap_check_text(&a, &edit, &it[k], text, sizeof text);
        printf("    %s\n", text);
    }
    // more than one free bone below the role above: the user picks
    edit = m;
    charmap_set_role(&edit, CR_CLAVICLE_L, "", "", 0.0f, CSRC_NONE);
    charmap_set_role(&edit, CR_CLAVICLE_R, "", "", 0.0f, CSRC_NONE);
    charmap_set_role(&edit, CR_UPPER_ARM_L, "", "", 0.0f, CSRC_NONE);
    n = charmap_check(&a, &edit, it, 64);
    k = am10_find(it, n, CCHK_MISSING_MAIN, CR_UPPER_ARM_L);
    CHECK(k >= 0 && it[k].why == CCW_AMBIGUOUS && it[k].bone == charmap_bone(&a, &edit, CR_CHEST),
          "braço sem osso e as duas clavículas livres: motivo \"mais de um osso livre\", aponta o peito");
    if (k >= 0) {
        charmap_check_text(&a, &edit, &it[k], text, sizeof text);
        printf("    %s\n", text);
    }
    // nothing above it has a bone
    edit = m;
    for (int r = CR_ROOT; r <= CR_HEAD; r++) charmap_set_role(&edit, r, "", "", 0.0f, CSRC_NONE);
    n = charmap_check(&a, &edit, it, 64);
    k = am10_find(it, n, CCHK_MISSING_MAIN, CR_HEAD);
    CHECK(k >= 0 && it[k].why == CCW_NO_PARENT && it[k].bone < 0, "cabeça sem osso e nada acima dela no mapa: motivo \"o papel acima também não tem osso\"");
    // the bone is not there at all
    armature_free(&a);
    am_skel_build(&a, &sk, &AM_CONVS[5], 0.0f);
    for (int b2 = 0; b2 < a.bone_count; b2++) a.bones[b2].select = sk.role[b2] == CR_HAND_L || sk.role[b2] == CR_HAND_R;
    armature_delete_selected(&a);
    armature_update(&a);
    static CharMap nohands;
    charmap_analyze(&a, NULL, &nohands, &rep);
    n = charmap_check(&a, &nohands, it, 64);
    k = am10_find(it, n, CCHK_MISSING_MAIN, CR_HAND_R);
    CHECK(k >= 0 && it[k].why == CCW_NO_CANDIDATE, "bípede sem mãos: motivo \"nenhum osso livre abaixo\" do antebraço");
    armature_free(&a);
    am_skel_build(&a, &sk, &AM_CONVS[2], 0.0f);
    // one side only, low confidence, a bone that is gone
    edit = m;
    charmap_set_role(&edit, CR_TOE_R, "", "", 0.0f, CSRC_NONE);
    edit.roles[CR_NECK1].confidence = 0.4f;
    snprintf(edit.roles[CR_JAW].bone, sizeof edit.roles[CR_JAW].bone, "osso_que_sumiu");
    n = charmap_check(&a, &edit, it, 64);
    int gone = am10_find(it, n, CCHK_BONE_GONE, CR_JAW);
    CHECK(am10_find(it, n, CCHK_ONE_SIDED, CR_TOE_L) >= 0 && am10_find(it, n, CCHK_LOW_CONFIDENCE, CR_NECK1) >= 0 && gone >= 0 && it[gone].fixable &&
              it[gone].error,
          "ponta do pé só de um lado, pescoço em dúvida e osso que sumiu aparecem (%d itens)", n);
    int dropped = charmap_validate(&edit, &a);
    n = charmap_check(&a, &edit, it, 64);
    CHECK(dropped == 1 && am10_find(it, n, CCHK_BONE_GONE, CR_NONE) < 0, "corrigir tira do mapa o osso que sumiu");
    armature_free(&a);
    // no fingers, no limits, an extra limb, a rest pose that is neither T nor A
    am10_build_robot(&a, &sk);
    charmap_analyze(&a, NULL, &m, &rep);
    charpose_update(&a, &m);
    n = charmap_check(&a, &m, it, 64);
    int extra = 0;
    for (int i = 0; i < n && i < 64; i++) extra += it[i].kind == CCHK_EXTRA_LIMB;
    CHECK(extra == 2 && am10_find(it, n, CCHK_NO_LIMITS, CR_NONE) >= 0, "robô: 2 membros a mais e o aviso de mapa sem limites (%d itens)", n);
    armature_free(&a);
    am_skel_build(&a, &sk, &AM_CONVS[5], 80.0f);
    charmap_analyze(&a, NULL, &m, &rep);
    charpose_update(&a, &m);
    n = charmap_check(&a, &m, it, 64);
    CHECK(m.rest_pose == CRP_OTHER && am10_find(it, n, CCHK_REST_POSE, CR_NONE) >= 0 && am10_find(it, n, CCHK_NO_FINGERS, CR_HAND_L) >= 0 &&
              am10_find(it, n, CCHK_NO_FINGERS, CR_HAND_R) >= 0,
          "braços a 80 graus e mãos sem dedos: aviso da pose de descanso e nota de sem dedos nas duas mãos");
    armature_free(&a);
    // a spider has no person's report
    am10_build_spider(&a, 4);
    charmap_analyze(&a, NULL, &m, &rep);
    n = charmap_check(&a, &m, it, 64);
    CHECK(n == 0, "aranha: o relatório não cobra papéis de pessoa (%d itens)", n);
    armature_free(&a);
}

static void test_am10_all(void) {
    test_am10_rigs();
    test_am10_classes();
    test_am10_report();
}

// --- AM7: the correspondence screen (what it does to a map) ------------------------------------------------------------------

static void test_am7_edit(void) {
    printf("AM7: corrigir um papel errado e salvar\n");
    static Armature a;
    static AmSkel sk;
    static CharMap m, loaded;
    CharAnalysis rep;
    char first[200], why[200] = "";
    int main_err, all_err;
    am_skel_build(&a, &sk, &AM_CONVS[1], 0.0f);
    charmap_analyze(&a, NULL, &m, &rep);
    charpose_update(&a, &m);
    charlimit_preset_human(&m);
    charmass_preset_human(&m);
    // the error: the role of the left hand on the bone of the forearm (the forearm loses it: a bone has one role)
    charmap_set_role(&m, CR_HAND_L, "mixamorig:LeftForeArm", "", 0.4f, CSRC_TOPOLOGY);
    charmap_classify(&a, &m, NULL);
    am_skel_errors(&a, &sk, &m, &main_err, &all_err, first, sizeof first);
    CHECK(main_err == 2 && m.rig_class == CRC_NEAR_HUMAN && charmap_confidence_level(&m, CR_HAND_L) == 1 && charmap_confidence_level(&m, CR_FOREARM_L) == 0,
          "erro plantado: %d ossos no papel errado, classe %s, mão amarela e antebraço vermelho", main_err, charmap_class_code(m.rig_class));
    float lim = m.roles[CR_HAND_R].lim_max[0], mass = m.roles[CR_HAND_R].mass; // what the other hand has
    bool ok = charmap_assign(&m, &a, CR_HAND_L, armature_find_bone(&a, "mixamorig:LeftHand")) &&
              charmap_assign(&m, &a, CR_FOREARM_L, armature_find_bone(&a, "mixamorig:LeftForeArm"));
    am_skel_errors(&a, &sk, &m, &main_err, &all_err, first, sizeof first);
    CHECK(ok && main_err == 0 && all_err == 0 && m.rig_class == CRC_HUMANOID && m.roles[CR_HAND_L].source == CSRC_MANUAL &&
              m.roles[CR_HAND_L].confidence == 1.0f && charmap_confidence_level(&m, CR_FOREARM_L) == 2,
          "corrigido pela ação da tela: 0 ossos errados, classe %s, papéis marcados como escolhidos à mão (%s)", charmap_class_code(m.rig_class), first);
    CHECK(m.roles[CR_HAND_L].has_limit && m.roles[CR_HAND_L].lim_max[0] == lim && fabsf(m.roles[CR_HAND_L].mass - mass) < 1e-6f &&
              m.roles[CR_FOREARM_L].has_limit && m.roles[CR_FOREARM_L].mass > 0.0f && m.roles[CR_FOREARM_L].has_ref,
          "os papéis corrigidos ficam com limites e massa como o resto do mapa, e com a orientação de referência do osso novo");
    char err[200] = "";
    ok = charmap_save_file(&m, "am7_corrigido.tlmap", err, sizeof err) && charmap_load_file(&loaded, "am7_corrigido.tlmap", err, sizeof err);
    CHECK(ok && am_maps_equal(&m, &loaded, why, sizeof why), "mapa corrigido salvo em .tlmap e lido de volta igual (%s%s)", err, why);
    tl_remove_file("am7_corrigido.tlmap");
    // what was picked by hand survives a new analysis
    static CharMap again;
    charmap_analyze(&a, &m, &again, &rep);
    CHECK(again.roles[CR_HAND_L].source == CSRC_MANUAL && am_role_is(&a, &again, CR_HAND_L, "mixamorig:LeftHand"), "analisar de novo mantém o papel escolhido");
    // clearing a role
    CHECK(!charmap_assign(&m, &a, CR_JAW, -1) && charmap_assign(&m, &a, CR_HEAD, -1) && !m.roles[CR_HEAD].bone[0] && m.rig_class == CRC_NEAR_HUMAN,
          "limpar um papel sem osso não muda nada; limpar a cabeça tira o osso e a classe vira %s", charmap_class_code(m.rig_class));
    armature_free(&a);
}

static void test_am7_mirror(void) {
    printf("AM7: espelhar um lado\n");
    static Armature a;
    static AmSkel sk;
    static CharMap m;
    CharAnalysis rep;
    char first[200];
    int main_err, all_err;
    for (int c = 0; c < 2; c++) {
        const AmConv* cv = c ? &AM_CONVS[AM_CONV_COUNT - 1] : &AM_CONVS[0];
        am_skel_build(&a, &sk, cv, 30.0f);
        charmap_analyze(&a, NULL, &m, &rep);
        int cleared = 0;
        for (int r = CR_NONE + 1; r < CR_COUNT; r++)
            if (charrole_side(r) == 2 && m.roles[r].bone[0]) charmap_set_role(&m, r, "", "", 0.0f, CSRC_NONE), cleared++;
        int n = charmap_mirror_side(&m, &a, 1);
        am_skel_errors(&a, &sk, &m, &main_err, &all_err, first, sizeof first);
        CHECK(n == cleared && all_err == 0 && m.rig_class == CRC_HUMANOID, "%s: %d papéis da direita apagados, espelhar E > D devolveu %d, %d ossos errados (%s)",
              c ? "sem nomes (pelo lugar dos ossos)" : "nomes .L/.R", cleared, n, all_err, first);
        // and the other way
        for (int r = CR_NONE + 1; r < CR_COUNT; r++)
            if (charrole_side(r) == 1) charmap_set_role(&m, r, "", "", 0.0f, CSRC_NONE);
        n = charmap_mirror_side(&m, &a, 2);
        am_skel_errors(&a, &sk, &m, &main_err, &all_err, first, sizeof first);
        CHECK(n == cleared && all_err == 0, "%s: espelhar D > E devolveu %d, %d ossos errados", c ? "sem nomes" : "nomes .L/.R", n, all_err);
        int hips = charmap_bone(&a, &m, CR_HIPS);
        CHECK(charmap_mirror_bone(&a, hips) < 0 || charmap_mirror_bone(&a, hips) == hips, "um osso do meio não tem par");
        armature_free(&a);
    }
}

static void test_am7_silhouette(void) {
    printf("AM7: silhuetas\n");
    bool inside = true, apart = true, sides = true;
    float closest = 1e9f;
    for (int sil = 0; sil < CSIL_COUNT; sil++)
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
            float x, y, x2, y2;
            inside = inside && charmap_silhouette_place(sil, r, &x, &y) && x > 0.02f && x < 0.98f && y > 0.02f && y < 0.98f;
            for (int q = r + 1; q < CR_COUNT; q++) {
                charmap_silhouette_place(sil, q, &x2, &y2);
                float d = sqrtf((x - x2) * (x - x2) + (y - y2) * (y - y2));
                closest = fminf(closest, d);
                apart = apart && d > 0.012f;
            }
            if (sil == CSIL_HUMAN && charrole_side(r)) sides = sides && (charrole_side(r) == 1 ? x > 0.5f : x < 0.5f);
        }
    CHECK(inside && apart, "os %d papéis têm lugar dentro das duas silhuetas e nenhum fica em cima de outro (menor distância %.3f)", CR_COUNT - 1, (double)closest);
    CHECK(sides, "na silhueta da pessoa o lado esquerdo do personagem fica à direita da tela");
    CHECK(!charmap_silhouette_place(CSIL_HUMAN, CR_NONE, NULL, NULL) && !charmap_silhouette_place(CSIL_HUMAN, CR_COUNT, NULL, NULL), "papel inválido não tem lugar");
    static CharMap m;
    charmap_clear(&m);
    m.rig_class = CRC_QUADRUPED;
    CHECK(charmap_silhouette_for(&m) == CSIL_QUADRUPED && charmap_silhouette_for(NULL) == CSIL_HUMAN, "quadrúpede abre na silhueta de quadrúpede");
}

static void test_am7_remember(void) {
    printf("AM7: lembrar o mapa para rigs com os mesmos nomes\n");
    static Armature a, b;
    static AmSkel sk;
    static CharMap m, got;
    CharAnalysis rep;
    char err[200] = "";
    const char* dir = "am7_charmaps";
    am_skel_build(&a, &sk, &AM_CONVS[3], 0.0f);
    charmap_analyze(&a, NULL, &m, &rep);
    charpose_update(&a, &m);
    int free_bone = -1; // a bone without a role, for a pick only this map has
    for (int i = 0; i < a.bone_count && free_bone < 0; i++)
        if (charmap_role_of_bone(&m, a.bones[i].name) == CR_NONE) free_bone = i;
    if (free_bone < 0) {
        charmap_set_role(&m, CR_TOE_R, "", "", 0.0f, CSRC_NONE);
        free_bone = armature_find_bone(&a, "J_Bip_R_ToeBase");
    }
    char picked[TL_BONE_NAME_LEN];
    snprintf(picked, sizeof picked, "%s", a.bones[free_bone].name);
    charmap_assign(&m, &a, CR_JAW, free_bone);
    CHECK(!charmap_remember_load(dir, &a, &got), "nada lembrado antes de salvar");
    bool saved = charmap_remember_save(dir, &a, &m, err, sizeof err);
    // the same names in another skeleton (another pose, so other bone places)
    am_skel_build(&b, &sk, &AM_CONVS[3], 45.0f);
    bool loaded = charmap_remember_load(dir, &b, &got);
    CHECK(saved && loaded && am_role_is(&b, &got, CR_JAW, picked) && charmap_mapped_count(&got) == charmap_mapped_count(&m) &&
              charmap_names_signature(&a) == charmap_names_signature(&b),
          "outro rig com os mesmos nomes recebe o mapa lembrado, com o papel escolhido à mão (%s) %s", picked, err);
    CHECK(got.rest_pose == CRP_A, "a pose de referência é medida no rig que recebeu o mapa (pose A)");
    armature_free(&b);
    am_skel_build(&b, &sk, &AM_CONVS[2], 0.0f);
    CHECK(charmap_names_signature(&a) != charmap_names_signature(&b) && !charmap_remember_load(dir, &b, &got), "rig com outros nomes não recebe");
    CHECK(charmap_remember_forget(dir, &a) && !charmap_remember_load(dir, &a, &got) && !charmap_remember_forget(dir, &a), "esquecer apaga o mapa lembrado");
    tl_remove_empty_dir(dir);
    armature_free(&a);
    armature_free(&b);
}

static void test_am7_all(void) {
    test_am7_edit();
    test_am7_mirror();
    test_am7_silhouette();
    test_am7_remember();
}

#include "test_am3_retarget.c" // AM11: the retarget
#include "test_am3_bvh.c"      // AM13: BVH
#include "test_am3_skel.c"     // AM14: the library of source skeletons
#include "test_am3_check.c"    // AM8: Motion Check
#include "test_am3_lock.c"     // AM29: locks in time and Reach
#include "test_am3_trail.c"    // AM9: the editable trail
#include "test_rg7_retarget.c" // RG7: the retarget of the RGB MoCap, measured against it
#include "test_rg7_window.c"   // RG7: the Retarget window without the window (retarget_job.c)
#include "test_rg_chars.c"      // RG3: the retarget onto real characters (tlender_tests rg-personagens, files from outside)
#include "test_rg3_chars.c"     // RG3: the particularities of those characters as synthetic rigs (regressions)
#include "test_rg_ikfk.c"       // IK and FK of the hands and feet, "Configurar rig" (tlender_tests rg-ikfk, files from outside)
#include "test_rg_ikfk_reg.c"   // and their regressions (tlender_tests rg-ikfk-testes)
#include "test_rg_face_profile.c" // onda RG 3: the face in the Retarget window and the saved profiles
#include "test_rt_autorigs.c"     // retarget universal: every auto-rig and a studio's own rig recognized (tlender_tests rt-autorigs)
#include "test_rg_face_modular.c" // the modular face: own expressions, many to many, Portuguese keys, a face panel's sliders

static void test_am3_all_items(void) {
    posemotion_set_enabled(true);
    if (getenv("TLENDER_TEST_UNBUFFERED")) setvbuf(stdout, NULL, _IONBF, 0); // to find where a crash is
    test_am10_all();
    test_am7_all();
    test_am11_all();
    test_am13_all();
    test_am14_all();
    test_am8_all();
    test_am29_all();
    test_am9_all();
    test_rg7_all();
    test_rg7_window_all();
    test_rg3_chars_all();
    test_rgikfk_all();
    test_rg_face_profile_all();
    test_rt_autorigs_all();
    test_rg_face_modular_all();
    posemotion_set_enabled(false);
}

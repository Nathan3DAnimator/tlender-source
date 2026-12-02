// Tests of the plan item AM14, the library of source skeletons (skeleton_lib.h). Included by test_am3.c after
// test_am3_bvh.c.
#include "skeleton_lib.h"

static void test_am14_tables(void) {
    printf("AM14: tabelas dos esqueletos de origem\n");
    static const int counts[SKL_COUNT] = { 30, 24, 55, 65, 87, 31, 52, 77 };
    bool sizes = true, order = true, names = true, roles = true, mains = true, codes = true, texts = true;
    for (int id = 0; id < SKL_COUNT; id++) {
        int n = skellib_joint_count(id), roots = 0;
        const SkelLibJoint* j = skellib_joints(id);
        if (n != counts[id]) {
            sizes = false;
            printf("    %s: %d juntas (esperado %d)\n", skellib_code(id), n, counts[id]);
        }
        bool used[CR_COUNT] = { false };
        for (int i = 0; j && i < n; i++) {
            roots += j[i].parent < 0;
            order = order && j[i].parent < i;
            for (int k = i + 1; k < n; k++) names = names && strcmp(j[i].name, j[k].name) != 0;
            if (j[i].role != CR_NONE) {
                roles = roles && j[i].role > CR_NONE && j[i].role < CR_COUNT && !used[j[i].role];
                used[j[i].role] = true;
                // a joint with a role hangs from a joint above it in the body, on the same side
                int p = j[i].parent;
                while (p >= 0 && j[p].role == CR_NONE) p = j[p].parent;
                if (p >= 0 && charrole_side(j[i].role) && charrole_side(j[p].role)) roles = roles && charrole_side(j[i].role) == charrole_side(j[p].role);
            }
        }
        order = order && roots == 1;
        for (int r = CR_NONE + 1; r < CR_COUNT; r++)
            if (charrole_main(r)) mains = mains && used[r];
        mains = mains && used[CR_SPINE1] && used[CR_CHEST];
        codes = codes && skellib_from_code(skellib_code(id)) == id;
        texts = texts && skellib_name(id)[0] && skellib_note(id)[0];
    }
    CHECK(sizes, "juntas por esqueleto: SOMA 30, SMPL 24, SMPL-X 55, Mixamo 65, manequim da UE5 87, CMU 31, RGB MoCap 52, SOMA Native77 77");
    CHECK(order && names, "cada tabela tem uma raiz só, os pais antes dos filhos e nomes únicos");
    CHECK(roles && mains, "cada papel aparece no máximo uma vez, do mesmo lado do que está acima, e os 15 papéis principais estão em todos os esqueletos");
    CHECK(codes && texts && skellib_from_code("nada") == -1, "códigos, nomes e avisos de cada esqueleto");
}

static bool am14_role(const Armature* a, const CharMap* m, int role, const char* bone) {
    int b = charmap_bone(a, m, role);
    return b >= 0 && strcmp(a->bones[b].name, bone) == 0;
}

static void test_am14_maps(void) {
    printf("AM14: reconhecer e mapear cada esqueleto\n");
    static Armature a;
    static CharMap m;
    int detected = 0, mapped = 0, human = 0;
    for (int id = 0; id < SKL_COUNT; id++) {
        armature_init(&a);
        bool built = skellib_build(id, &a, id == SKL_SMPL ? 1.2f : 0.0f) && a.bone_count == skellib_joint_count(id);
        int got = built ? skellib_detect(&a) : -2;
        int n = built ? skellib_map(id, &a, &m) : 0;
        int main_found = charmap_main_total() - charmap_missing_main(&m, NULL, 0);
        if (got == id) detected++;
        else printf("    %s: reconhecido como %s\n", skellib_code(id), got >= 0 ? skellib_code(got) : "nenhum");
        if (n > 0 && main_found == charmap_main_total() && strcmp(m.convention, skellib_code(id)) == 0 && m.rest_pose == CRP_T) mapped++;
        else printf("    %s: %d papéis, %d principais, pose %d\n", skellib_code(id), n, main_found, m.rest_pose);
        if (m.rig_class == CRC_HUMANOID) human++;
        else printf("    %s: classe %s\n", skellib_code(id), charmap_class_code(m.rig_class));
        armature_free(&a);
    }
    CHECK(detected == SKL_COUNT, "os %d esqueletos feitos pelas tabelas são reconhecidos, cada um como ele mesmo (%d)", SKL_COUNT, detected);
    CHECK(mapped == SKL_COUNT && human == SKL_COUNT, "mapa pronto de cada um: os 15 papéis principais, pose T, classe humanoide (%d e %d de %d)", mapped, human,
          SKL_COUNT);
    // the names that trip an analyzer: the same word is another bone in another skeleton
    armature_init(&a);
    skellib_build(SKL_SOMA30, &a, 0.0f);
    skellib_map(SKL_SOMA30, &a, &m);
    bool soma = am14_role(&a, &m, CR_THIGH_L, "LeftLeg") && am14_role(&a, &m, CR_SHIN_L, "LeftShin") && am14_role(&a, &m, CR_UPPER_ARM_R, "RightArm") &&
                am14_role(&a, &m, CR_CLAVICLE_R, "RightShoulder") && am14_role(&a, &m, CR_NECK2, "Neck2") && am14_role(&a, &m, CR_JAW, "Jaw");
    armature_free(&a);
    armature_init(&a);
    skellib_build(SKL_MIXAMO, &a, 0.0f);
    // as the files have them: "mixamorig:" before every name
    for (int b = 0; b < a.bone_count; b++) {
        char name[TL_BONE_NAME_LEN];
        snprintf(name, sizeof name, "mixamorig:%s", a.bones[b].name);
        armature_rename_bone(&a, b, name);
    }
    int with_prefix = skellib_detect(&a);
    skellib_map(SKL_MIXAMO, &a, &m);
    bool mixamo = am14_role(&a, &m, CR_SHIN_L, "mixamorig:LeftLeg") && am14_role(&a, &m, CR_THIGH_L, "mixamorig:LeftUpLeg") &&
                  am14_role(&a, &m, CR_CHEST, "mixamorig:Spine2") && am14_role(&a, &m, CR_PINKY3_R, "mixamorig:RightHandPinky3");
    armature_free(&a);
    armature_init(&a);
    skellib_build(SKL_SMPL, &a, 0.0f);
    skellib_map(SKL_SMPL, &a, &m);
    bool smpl = am14_role(&a, &m, CR_SHIN_L, "L_Knee") && am14_role(&a, &m, CR_THIGH_R, "R_Hip") && am14_role(&a, &m, CR_UPPER_ARM_L, "L_Shoulder") &&
                am14_role(&a, &m, CR_HAND_R, "R_Wrist") && am14_role(&a, &m, CR_TOE_L, "L_Foot") && am14_role(&a, &m, CR_CHEST, "Spine3");
    armature_free(&a);
    armature_init(&a);
    skellib_build(SKL_CMU, &a, 0.0f);
    skellib_map(SKL_CMU, &a, &m);
    bool cmu = am14_role(&a, &m, CR_SPINE1, "LowerBack") && am14_role(&a, &m, CR_CHEST, "Spine1") && am14_role(&a, &m, CR_THIGH_L, "LeftUpLeg") &&
               am14_role(&a, &m, CR_NECK2, "Neck1") && am14_role(&a, &m, CR_THUMB1_R, "RThumb") && charmap_role_of_bone(&m, "LHipJoint") == CR_NONE;
    armature_free(&a);
    armature_init(&a);
    skellib_build(SKL_UE5, &a, 0.0f);
    skellib_map(SKL_UE5, &a, &m);
    bool ue = am14_role(&a, &m, CR_CHEST, "spine_05") && am14_role(&a, &m, CR_ROOT, "root") && am14_role(&a, &m, CR_UPPER_ARM_TWIST_L, "upperarm_twist_01_l") &&
              am14_role(&a, &m, CR_INDEX1_R, "index_01_r") && charmap_role_of_bone(&m, "index_metacarpal_r") == CR_NONE &&
              charmap_role_of_bone(&m, "ik_foot_l") == CR_NONE;
    armature_free(&a);
    CHECK(soma && mixamo && smpl && cmu && ue && with_prefix == SKL_MIXAMO,
          "nomes que enganam: no SOMA LeftLeg é a coxa e no Mixamo é a canela; no SMPL o osso tem o nome da junta; no CMU LowerBack é a coluna; na UE5 os "
          "metacarpos e os ossos de IK ficam sem papel (%d %d %d %d %d, prefixo %d)",
          soma, mixamo, smpl, cmu, ue, with_prefix);
    // what is not one of them is not taken for one
    static AmSkel sk;
    am_skel_build(&a, &sk, &AM_CONVS[AM_CONV_COUNT - 1], 0.0f);
    int none = skellib_detect(&a);
    armature_free(&a);
    am_skel_build(&a, &sk, &AM_CONVS[3], 0.0f); // VRoid: not in the library
    int vroid = skellib_detect(&a);
    CHECK(none == -1 && vroid == -1 && skellib_map(SKL_SOMA30, &a, &m) == 0, "esqueleto sem nomes e VRoid não são tomados por nenhum da biblioteca");
    armature_free(&a);
}

// The acceptance: each skeleton retargets onto the human auto-rig.
static void test_am14_retarget(void) {
    printf("AM14: cada esqueleto retargeta para o auto-rig humano\n");
    static Scene s;
    AutoRigReport ar;
    scene_init_empty(&s);
    s.fps = 24.0f;
    int meta = scene_add_metarig(&s, METARIG_HUMAN, v3(0, 0, 0));
    int rig = autorig_generate(&s, meta, &ar);
    Armature* ra = rig >= 0 ? object_armature(&s, &s.objects[rig]) : NULL;
    CharMap* rm = ra ? armature_charmap_ensure(ra) : NULL;
    CharAnalysis crep;
    if (!ra || !rm || !charmap_analyze(ra, NULL, rm, &crep)) {
        CHECK(false, "auto-rig humano gerado");
        scene_clear(&s);
        return;
    }
    charpose_update(ra, rm);
    scene_update_world(&s);
    static RetargetSourcePose sp;
    for (int id = 0; id < SKL_COUNT; id++) {
        int o = scene_add_armature(&s, v3(2.0f + (float)id, 0, 0));
        Armature* a = o >= 0 ? object_armature(&s, &s.objects[o]) : NULL;
        CharMap* m = a && skellib_build(id, a, 0.0f) ? armature_charmap_ensure(a) : NULL;
        bool ok = m && skellib_detect(a) == id && skellib_map(id, a, m) > 0;
        // a step on the spot keyed on the skeleton
        for (int f = 0; ok && f <= 12; f++) {
            skellib_test_pose(a, m, (float)f / 12.0f);
            for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
                int b = charmap_bone(a, m, r);
                if (b >= 0) anim_key_bone(&s, o, b, (float)(f + 1), KEY_ROT | (r == CR_HIPS ? KEY_LOC : 0), 0, 0);
            }
        }
        for (int mode = 0; mode < 2; mode++) {
            bool okm = ok;
            char name[64];
            snprintf(name, sizeof name, "Retarget %s %d", skellib_code(id), mode);
            int layer = okm ? anim_layer_add(&s, name, LAYER_OVERRIDE) : -1;
            RetargetBakeArgs args;
            memset(&args, 0, sizeof args);
            args.src_object = o, args.dst_object = rig, args.frame_start = 1, args.frame_end = 13, args.step = 1, args.layer = layer;
            if (mode) retarget_params_default(&args.params); // RG7: the RGB MoCap's retarget (the default)
            else retarget_params_roles(&args.params);           // AM11: the feet where the source's are
            RetargetReport rep;
            memset(&rep, 0, sizeof rep);
            int frames = layer >= 0 ? retarget_bake(&s, &args, &rep) : 0;
            ra = object_armature(&s, &s.objects[rig]);
            a = object_armature(&s, &s.objects[o]);
            const Action* act = frames ? anim_object_action(&s, rig, layer, false) : NULL;
            int inner = 0;
            for (int c = 0; act && c < act->curve_count; c++) {
                int b = armature_find_bone(ra, act->curves[c].bone);
                if (!(b >= 0 && poserig_keyable(ra, b, false))) inner++;
            }
            // by the keys: the feet where the source's are, the head turned as the source's
            float feet = 0.0f, head = 0.0f;
            Retarget* rt = retarget_new();
            if (frames && retarget_bake_bind(&s, o, rig, &args.params, rt)) {
                for (int f = 1; f <= 13; f += 3) {
                    anim_evaluate_scene(&s, (float)f);
                    scene_update_world(&s);
                    retarget_source_pose(rt, a, a->charmap, &sp);
                    for (int side = 0; side < 2; side++) {
                        int fb = charmap_bone(ra, rm, side ? CR_FOOT_R : CR_FOOT_L);
                        vec3 want = retarget_map_point(rt, sp.pos[side ? CR_FOOT_R : CR_FOOT_L]), got = bone_pose_head(&ra->bones[fb]);
                        feet = fmaxf(feet, sqrtf((want.x - got.x) * (want.x - got.x) + (want.y - got.y) * (want.y - got.y)));
                    }
                    float sq[4], sr[4], dq[4], dr[4], sd[4], dd[4], inv[4];
                    int shb = charmap_bone(a, a->charmap, CR_HEAD), dhb = charmap_bone(ra, rm, CR_HEAD);
                    charpose_bone_rotation(&a->bones[shb], false, sq), charpose_role_target(a, a->charmap, CR_HEAD, 0.0f, sr);
                    charpose_bone_rotation(&ra->bones[dhb], false, dq), charpose_role_target(ra, rm, CR_HEAD, 0.0f, dr);
                    quat_conjugate(sr, inv), quat_mul(sq, inv, sd);
                    quat_conjugate(dr, inv), quat_mul(dq, inv, dd);
                    head = fmaxf(head, am11_angle(sd, dd));
                }
            } else okm = false;
            retarget_free(rt);
            printf("    %s: %d quadros, %d ossos com keys, pés a %.4f mm no assado e a %.2f mm pelas keys, cabeça a %.3f graus da fonte, escala %.3f\n", skellib_code(id),
                   frames, rep.bones_keyed, (double)(rep.worst_foot_error / AM11_MM), (double)(feet / AM11_MM), (double)(head / AM_DEG),
                   (double)(ra->bones[charmap_bone(ra, rm, CR_HIPS)].head.z));
            if (!mode)
                CHECK(okm && frames == 13 && act && inner == 0 && rep.bones_keyed > 20 && rep.worst_foot_error < 0.5f * AM11_MM && feet < 5.0f * AM11_MM &&
                      head < 1.0f * AM_DEG,
                  "%s para o auto-rig humano: 13 quadros numa camada, keys só em controles, pés a %.2f mm pelas keys (limite 5 mm), cabeça a %.3f graus (limite 1 grau)",
                  TR(skellib_name(id)), (double)(feet / AM11_MM), (double)(head / AM_DEG));
            else
                CHECK(okm && frames == 13 && act && inner == 0 && rep.bones_keyed > 20 && head < 1.0f * AM_DEG && rep.foot_slide < 0.01f,
                      "%s para o auto-rig humano pela conta do RGB MoCap: 13 quadros, keys só em controles, cabeça a %.3f graus (limite 1 grau), pé segurado desliza %.3f cm/s",
                      TR(skellib_name(id)), (double)(head / AM_DEG), (double)(rep.foot_slide * 100.0f));
            // the next bake starts from the rig alone; removed, not muted: 8 skeletons x 2 modes would pass the 16 layers
            if (layer >= 0) anim_layer_remove(&s, layer);
        }
    }
    scene_clear(&s);
}

static void test_am14_motion(void) {
    printf("AM14: movimento de teste\n");
    static Armature a;
    static CharMap m;
    armature_init(&a);
    skellib_build(SKL_SOMA30, &a, 1.0f);
    skellib_map(SKL_SOMA30, &a, &m);
    int lf = charmap_bone(&a, &m, CR_FOOT_L), rf = charmap_bone(&a, &m, CR_FOOT_R), hd = charmap_bone(&a, &m, CR_HAND_L);
    float foot_range = 0.0f, hand_range = 0.0f, lowest = 1e9f, floor = posedrag_rest_floor(&a, &m);
    vec3 f0 = v3(0, 0, 0), h0 = v3(0, 0, 0), first = v3(0, 0, 0), last = v3(0, 0, 0);
    for (int f = 0; f <= 24; f++) {
        skellib_test_pose(&a, &m, (float)f / 24.0f);
        vec3 fp = bone_pose_head(&a.bones[lf]), hp = bone_pose_head(&a.bones[hd]);
        if (f == 0) f0 = fp, h0 = hp, first = bone_pose_head(&a.bones[rf]);
        if (f == 24) last = bone_pose_head(&a.bones[rf]);
        foot_range = fmaxf(foot_range, v3_len(v3_sub(fp, f0)));
        hand_range = fmaxf(hand_range, v3_len(v3_sub(hp, h0)));
        lowest = fminf(lowest, fminf(fp.z, bone_pose_head(&a.bones[rf]).z) - floor - posedrag_ankle_height(&a, &m, 0));
    }
    CHECK(foot_range > 0.1f && hand_range > 0.05f && v3_len(v3_sub(first, last)) < 1e-4f && lowest > -1e-3f,
          "um passo no lugar: o pé anda %.2f m, a mão %.2f m, o ciclo fecha (%.2g m) e nenhum tornozelo desce abaixo do chão (%.4f m)", (double)foot_range,
          (double)hand_range, (double)v3_len(v3_sub(first, last)), (double)lowest);
    armature_free(&a);
}

static void test_am14_all(void) {
    test_am14_tables();
    test_am14_maps();
    test_am14_retarget();
    test_am14_motion();
}

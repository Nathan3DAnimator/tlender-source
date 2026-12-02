// Tests of the plan item AM13, BVH and the JSON beside it (io_bvh.h). Included by test_am3.c after test_am3_retarget.c.
#include "io_bvh.h"

// A file written here by hand: a root with position and rotation in one order, joints in other orders, a joint with
// six channels, names with spaces, End Sites, centimeters, numbers with many digits.
static const char AM13_FILE[] =
    "HIERARCHY\n"
    "ROOT Hips\n"
    "{\n"
    "\tOFFSET 0.0 95.123456 0.0\n"
    "\tCHANNELS 6 Xposition Yposition Zposition Zrotation Xrotation Yrotation\n"
    "\tJOINT Spine\n"
    "\t{\n"
    "\t\tOFFSET 0 12.5 0.333333343\n"
    "\t\tCHANNELS 3 Xrotation Yrotation Zrotation\n"
    "\t\tJOINT Bip01 L Arm\n"
    "\t\t{\n"
    "\t\t\tOFFSET 18 30 0\n"
    "\t\t\tCHANNELS 3 Zrotation Yrotation Xrotation\n"
    "\t\t\tEnd Site\n"
    "\t\t\t{\n"
    "\t\t\t\tOFFSET 55.5 0 0\n"
    "\t\t\t}\n"
    "\t\t}\n"
    "\t\tJOINT Head\n"
    "\t\t{\n"
    "\t\t\tOFFSET 0 40 0\n"
    "\t\t\tCHANNELS 6 Xposition Yposition Zposition Yrotation Xrotation Zrotation\n"
    "\t\t\tEnd Site\n"
    "\t\t\t{\n"
    "\t\t\t\tOFFSET 0 18 0\n"
    "\t\t\t}\n"
    "\t\t}\n"
    "\t}\n"
    "\tJOINT LeftUpLeg\n"
    "\t{\n"
    "\t\tOFFSET 9 -4 0\n"
    "\t\tCHANNELS 3 Zrotation Xrotation Yrotation\n"
    "\t\tEnd Site\n"
    "\t\t{\n"
    "\t\t\tOFFSET 0 -45 0\n"
    "\t\t}\n"
    "\t}\n"
    "}\n"
    "MOTION\n"
    "Frames: 3\n"
    "Frame Time: 0.0333333351\n"
    "0 95.123456 0 0 0 0 0 0 0 0 0 0 0 40 0 0 0 0 0 0 0\n"
    "1.5 96.000001 -2.25 0 0 90 10.1234567 -20.5 0.000123456 0 45 0 0 40 0 5 6 7 30 0 0\n"
    "3 97 -4.5 12.3456789 -7.5 180 0 0 0 -33.3333321 0 12 1 41 2 0 0 0 -15.5 4 2\n";

static void test_am13_file(void) {
    printf("AM13: BVH, ler e escrever\n");
    BvhClip a, b, c;
    char err[200] = "", why[200] = "";
    bool ok = bvh_parse(AM13_FILE, sizeof AM13_FILE - 1, &a, err, sizeof err);
    CHECK(ok && a.joint_count == 5 && a.channel_total == 21 && a.frame_count == 3 && fabsf(a.frame_time - 0.0333333351f) < 1e-9f, "arquivo lido: %d juntas, %d canais, %d quadros %s",
          ok ? a.joint_count : 0, ok ? a.channel_total : 0, ok ? a.frame_count : 0, err);
    if (!ok) return;
    CHECK(strcmp(a.joints[2].name, "Bip01 L Arm") == 0 && a.joints[2].parent == 1 && a.joints[3].parent == 1 && a.joints[4].parent == 0 && a.joints[2].has_end &&
              a.joints[2].end_offset[0] == 55.5f && !a.joints[1].has_end && a.joints[3].channel_count == 6 && a.joints[3].channels[3] == BVH_YROT &&
              a.joints[2].channels[0] == BVH_ZROT && a.joints[2].channels[2] == BVH_XROT && a.joints[4].channel_start == 18,
          "hierarquia: nome com espaços, pais, End Site, ordens de canais e junta de seis canais");
    // written and read again: the same numbers, to the bit
    size_t len = 0;
    char* text = bvh_write(&a, &len);
    ok = text && bvh_parse(text, len, &b, err, sizeof err);
    CHECK(ok && bvh_equal(&a, &b, why, sizeof why), "escrito e lido de novo: igual número por número (%s%s)", err, why);
    // and once more: the text itself is stable
    size_t len2 = 0;
    char* text2 = ok ? bvh_write(&b, &len2) : NULL;
    CHECK(text2 && len2 == len && memcmp(text, text2, len) == 0, "o texto escrito é o mesmo na segunda volta (%d bytes)", (int)len);
    // through a file
    ok = bvh_save_file(&a, "am13_ida.bvh", err, sizeof err) && bvh_load_file("am13_ida.bvh", &c, err, sizeof err);
    CHECK(ok && bvh_equal(&a, &c, why, sizeof why), "pelo arquivo em disco: igual (%s%s)", err, why);
    tl_remove_file("am13_ida.bvh");
    // a number changed is seen
    if (ok) {
        c.motion[25] += 1e-5f;
        CHECK(!bvh_equal(&a, &c, why, sizeof why) && why[0], "um número mudado em 1e-5 é visto como diferença (%s)", why);
    }
    free(text);
    free(text2);
    bvh_free(&b);
    bvh_free(&c);
    // files that are wrong say why
    static const char* const bad[4] = { "MOTION\n", "HIERARCHY\nROOT A\n{\nOFFSET 0 0\n}\n", "HIERARCHY\nROOT A\n{\nOFFSET 0 0 0\nCHANNELS 3 Xrotation Yrotation Wrotation\n}\nMOTION\nFrames: 1\nFrame Time: 0.1\n0 0 0\n",
                                        "HIERARCHY\nROOT A\n{\nOFFSET 0 0 0\nCHANNELS 3 Xrotation Yrotation Zrotation\n}\nMOTION\nFrames: 2\nFrame Time: 0.1\n0 0 0\n" };
    int refused = 0;
    for (int i = 0; i < 4; i++) {
        err[0] = 0;
        if (!bvh_parse(bad[i], strlen(bad[i]), &b, err, sizeof err) && err[0] && b.joints == NULL) refused++;
        bvh_free(&b);
    }
    CHECK(refused == 4, "4 arquivos errados (sem HIERARCHY, OFFSET incompleto, canal desconhecido, faltam números): recusados com o motivo (%d)", refused);
    bvh_free(&a);
}

static void test_am13_import(void) {
    printf("AM13: importar para a cena\n");
    static Scene s;
    BvhClip c;
    char err[200] = "";
    scene_init_empty(&s);
    s.fps = 30.0f;
    bool ok = bvh_parse(AM13_FILE, sizeof AM13_FILE - 1, &c, err, sizeof err);
    BvhImportOptions opt;
    memset(&opt, 0, sizeof opt);
    opt.frame_start = 1;
    float scale = ok ? bvh_import_scale(&c, &opt) : 0.0f;
    int o = ok ? bvh_import(&s, &c, &opt, "clipe") : -1;
    Armature* a = o >= 0 ? object_armature(&s, &s.objects[o]) : NULL;
    CHECK(a && a->bone_count == 5 && fabsf(scale - 0.01f) < 1e-9f && strcmp(s.objects[o].name, "clipe") == 0,
          "armature criada: %d ossos, escala adivinhada %.2f (centímetros)", a ? a->bone_count : 0, (double)scale);
    if (!a) {
        scene_clear(&s);
        bvh_free(&c);
        return;
    }
    // the rest pose in Tlender's axes: Y up becomes Z up, +Z of the file becomes -Y, centimeters become meters
    int hips = armature_find_bone(a, "Hips"), spine = armature_find_bone(a, "Spine"), arm = armature_find_bone(a, "Bip01 L Arm"), head = armature_find_bone(a, "Head"),
        leg = armature_find_bone(a, "LeftUpLeg");
    bool named = hips >= 0 && spine >= 0 && arm >= 0 && head >= 0 && leg >= 0;
    CHECK(named && v3_len(v3_sub(a->bones[hips].head, v3(0, 0, 0.95123456f))) < 1e-6f &&
              v3_len(v3_sub(a->bones[spine].head, v3(0, -0.00333333343f, 0.95123456f + 0.125f))) < 1e-6f &&
              v3_len(v3_sub(a->bones[arm].head, v3(0.18f, -0.00333333343f, 0.95123456f + 0.425f))) < 1e-6f &&
              v3_len(v3_sub(a->bones[arm].tail, v3(0.18f + 0.555f, -0.00333333343f, 0.95123456f + 0.425f))) < 1e-6f &&
              v3_len(v3_sub(a->bones[leg].tail, v3(0.09f, 0, 0.95123456f - 0.04f - 0.45f))) < 1e-6f && a->bones[arm].parent == spine &&
              a->bones[leg].parent == hips,
          "pose de descanso convertida: Y para cima vira Z para cima, centímetros viram metros, o osso aponta para o End Site");
    // frame 2 of the file (scene frame 2): the hips moved and turned 90 degrees about the file's Y (Tlender's Z)
    const Action* act = anim_object_action(&s, o, 0, false);
    int keys = 0;
    for (int k = 0; act && k < act->curve_count; k++) keys += act->curves[k].count;
    anim_evaluate_scene(&s, 2.0f);
    scene_update_world(&s);
    vec3 hp = bone_pose_head(&a->bones[hips]), lp = bone_pose_head(&a->bones[leg]);
    // the leg's joint hangs 9 cm to the file's +X of the hips: turned 90 degrees about Y it points to the file's -Z,
    // which is Tlender's +Y
    vec3 want_h = v3(0.015f, 0.0225f, 0.96000001f), want_l = v3_add(want_h, v3(0, 0.09f, -0.04f));
    CHECK(act && keys > 0 && v3_len(v3_sub(hp, want_h)) < 1e-5f && v3_len(v3_sub(lp, want_l)) < 1e-5f,
          "quadro 2 pelas keys: o quadril anda e gira 90 graus, a perna vai junto (erro %.2g e %.2g m)", (double)v3_len(v3_sub(hp, want_h)),
          (double)v3_len(v3_sub(lp, want_l)));
    // the head has position channels of its own: at frame 3 it sits at (1, 41, 2) cm from the spine, not at its offset
    anim_evaluate_scene(&s, 3.0f);
    scene_update_world(&s);
    vec3 sp = bone_pose_head(&a->bones[spine]), hd = bone_pose_head(&a->bones[head]);
    float dist = v3_len(v3_sub(hd, sp));
    CHECK(fabsf(dist - sqrtf(0.01f * 0.01f + 0.41f * 0.41f + 0.02f * 0.02f)) < 1e-5f, "junta com canais de posição: a cabeça fica a %.4f m da coluna (o canal, não o OFFSET)", (double)dist);
    CHECK(s.frame_end >= 3, "o fim da cena cobre o clipe");
    // a file that is already Z up and in meters
    opt.z_up = true, opt.scale = 1.0f;
    int o2 = bvh_import(&s, &c, &opt, "clipe z");
    Armature* a2 = o2 >= 0 ? object_armature(&s, &s.objects[o2]) : NULL;
    CHECK(a2 && v3_len(v3_sub(a2->bones[0].head, v3(0, 95.123456f, 0))) < 1e-4f, "com Z para cima e escala 1 os números do arquivo ficam como são");
    scene_clear(&s);
    bvh_free(&c);
}

// Tlender to BVH and back: the joints of the armature read from the file are where the bones of the rig were, frame
// by frame.
static void test_am13_roundtrip(void) {
    printf("AM13: exportar e importar de volta\n");
    static Scene s;
    scene_init_empty(&s);
    s.fps = 24.0f;
    s.frame_start = 1, s.frame_end = 25;
    int src = am11_scene_skel(&s, &AM_CONVS[1], v3(0, 0, 0), 1.0f, 1.0f, 1.0f, 1.0f, 0.3f);
    if (src < 0) {
        CHECK(false, "cena com o esqueleto");
        scene_clear(&s);
        return;
    }
    am11_key_clip(&s, src, 1, 25, 1, 0.5f);
    BvhClip clip, back;
    memset(&clip, 0, sizeof clip);
    memset(&back, 0, sizeof back);
    char err[200] = "", why[200] = "";
    BvhExportOptions eo;
    memset(&eo, 0, sizeof eo);
    bool ok = bvh_export(&s, src, 1, 25, &eo, &clip);
    Armature* sa = object_armature(&s, &s.objects[src]);
    CHECK(ok && clip.joint_count == sa->bone_count && clip.frame_count == 25 && clip.joints[0].channel_count == 6 && clip.joints[1].channel_count == 3 &&
              fabsf(clip.frame_time - 1.0f / 24.0f) < 1e-7f,
          "exportado: %d juntas (uma por osso), 25 quadros, raiz com posição e rotação", ok ? clip.joint_count : 0);
    ok = ok && bvh_save_file(&clip, "am13_volta.bvh", err, sizeof err) && bvh_load_file("am13_volta.bvh", &back, err, sizeof err);
    CHECK(ok && bvh_equal(&clip, &back, why, sizeof why), "o arquivo exportado, lido de volta, é igual ao clipe exportado (%s%s)", err, why);
    // the JSON beside it
    BvhSide side, got;
    memset(&side, 0, sizeof side);
    side.fps = 24.0f, side.frames = 25, side.seed = 1234, side.generation_seconds = 2.5f;
    snprintf(side.skeleton, sizeof side.skeleton, "mixamo");
    snprintf(side.text, sizeof side.text, "anda até a porta \"devagar\"");
    snprintf(side.model, sizeof side.model, "modelo de teste");
    side.contacts = malloc(50);
    side.contact_frames = 25;
    for (int f = 0; f < 25; f++) side.contacts[2 * f] = f < 12, side.contacts[2 * f + 1] = f >= 12;
    bool sok = bvh_side_save("am13_volta.bvh", &side, err, sizeof err) && bvh_side_load("am13_volta.bvh", &got);
    bool same = sok && got.fps == 24.0f && got.frames == 25 && got.seed == 1234 && got.generation_seconds == 2.5f && strcmp(got.skeleton, "mixamo") == 0 &&
                strcmp(got.text, side.text) == 0 && strcmp(got.model, side.model) == 0 && got.contact_frames == 25 && got.contacts &&
                memcmp(got.contacts, side.contacts, 50) == 0;
    char jp[64];
    bvh_side_path("pasta/clipe.v2.bvh", jp, sizeof jp);
    CHECK(same && strcmp(jp, "pasta/clipe.v2.json") == 0, "JSON lateral: fps, quadros, esqueleto, texto, semente, modelo e os contatos por quadro, ida e volta igual");
    bvh_side_free(&got);
    CHECK(!bvh_side_load("am13_nao_existe.bvh", &got), "sem JSON ao lado: o clipe entra sem ele");
    // imported back as a new armature: every joint where the bone was, at every frame
    int back_obj = -1;
    if (ok) {
        BvhImportOptions io;
        memset(&io, 0, sizeof io);
        io.frame_start = 1;
        back_obj = bvh_import(&s, &back, &io, "de volta");
    }
    Armature* ba = back_obj >= 0 ? object_armature(&s, &s.objects[back_obj]) : NULL;
    sa = object_armature(&s, &s.objects[src]);
    float worst = 0.0f, worst_dir = 0.0f;
    for (int f = 1; ba && f <= 25; f++) {
        anim_evaluate_scene(&s, (float)f);
        scene_update_world(&s);
        for (int b = 0; b < sa->bone_count; b++) {
            int k = armature_find_bone(ba, sa->bones[b].name);
            if (k < 0) {
                worst = 1e9f;
                continue;
            }
            worst = fmaxf(worst, v3_len(v3_sub(bone_pose_head(&ba->bones[k]), bone_pose_head(&sa->bones[b]))));
            // the turn of the joint from its rest pose is the same (the bone itself may point elsewhere: a BVH has no tails)
            float q0[4], r0[4], q1[4], r1[4], d0[4], d1[4], inv[4];
            charpose_bone_rotation(&sa->bones[b], false, q0), charpose_bone_rotation(&sa->bones[b], true, r0);
            charpose_bone_rotation(&ba->bones[k], false, q1), charpose_bone_rotation(&ba->bones[k], true, r1);
            quat_conjugate(r0, inv), quat_mul(q0, inv, d0);
            quat_conjugate(r1, inv), quat_mul(q1, inv, d1);
            worst_dir = fmaxf(worst_dir, am11_angle(d0, d1));
        }
    }
    printf("    Tlender para BVH (centímetros, Y para cima) e de volta, 52 ossos, 25 quadros: pior diferença de lugar das juntas %.4f mm, de giro %.4f graus\n",
           (double)(worst / AM11_MM), (double)(worst_dir / AM_DEG));
    CHECK(ba && worst < 0.05f * AM11_MM && worst_dir < 0.01f * AM_DEG, "ida e volta pelo arquivo: juntas a %.4f mm e giros a %.4f graus do original (limites 0,05 mm e 0,01 grau)",
          (double)(worst / AM11_MM), (double)(worst_dir / AM_DEG));
    // the same rig: the clip keyed straight on the rig it came from, on a layer
    am11_rest(sa);
    int layer = anim_layer_add(&s, "BVH", LAYER_OVERRIDE);
    static Armature orig;
    bool copied = armature_copy(&orig, sa);
    BvhImportOptions io;
    memset(&io, 0, sizeof io);
    io.frame_start = 1;
    int matching = ok ? bvh_matching_bones(&s, src, &back) : 0;
    // the base layer's clip is removed so that only the new layer poses the rig
    Action* base = anim_object_action(&s, src, 0, false);
    static float base_pose[64][3];
    float worst_same = 0.0f;
    if (ok && copied && base) {
        // what the base layer gives at frame 9
        anim_evaluate_scene(&s, 9.0f);
        scene_update_world(&s);
        for (int b = 0; b < sa->bone_count && b < 64; b++) {
            vec3 h = bone_pose_head(&sa->bones[b]);
            base_pose[b][0] = h.x, base_pose[b][1] = h.y, base_pose[b][2] = h.z;
        }
        int keyed = bvh_apply(&s, src, &back, &io, layer);
        s.layers[0].mute = true; // only the layer of the BVH
        am11_rest(sa);
        anim_evaluate_scene(&s, 9.0f);
        scene_update_world(&s);
        for (int b = 0; b < sa->bone_count && b < 64; b++) {
            vec3 h = bone_pose_head(&sa->bones[b]);
            worst_same = fmaxf(worst_same, v3_len(v3_sub(h, v3(base_pose[b][0], base_pose[b][1], base_pose[b][2]))));
        }
        s.layers[0].mute = false;
        CHECK(matching == back.joint_count && keyed == sa->bone_count && worst_same < 0.05f * AM11_MM,
              "o mesmo rig: as %d juntas têm osso de mesmo nome; o clipe gravado direto numa camada dá a pose original (pior %.4f mm)", matching,
              (double)(worst_same / AM11_MM));
    } else CHECK(false, "o mesmo rig: preparar");
    armature_free(&orig);
    free(side.contacts);
    tl_remove_file("am13_volta.bvh");
    tl_remove_file("am13_volta.json");
    bvh_free(&clip);
    bvh_free(&back);
    scene_clear(&s);
}

// The import retargets: a clip of one rig, read from its file, goes onto a rig with other names and proportions.
static void test_am13_retarget(void) {
    printf("AM13: a importação retargeta\n");
    static Scene s, t;
    char err[200] = "";
    // the clip: a Mixamo-named skeleton, exported to a file with the contacts beside it
    scene_init_empty(&s);
    s.fps = 30.0f;
    int src = am11_scene_skel(&s, &AM_CONVS[1], v3(0, 0, 0), 1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
    Armature* sa = src >= 0 ? object_armature(&s, &s.objects[src]) : NULL;
    BvhClip clip;
    memset(&clip, 0, sizeof clip);
    bool ok = sa != NULL;
    for (int f = 0; ok && f <= 40; f++) {
        am11_stand_clip(sa, sa->charmap, f);
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
            int b = charmap_bone(sa, sa->charmap, r);
            if (b >= 0) anim_key_bone(&s, src, b, (float)(f + 1), KEY_ROT | (r == CR_HIPS ? KEY_LOC : 0), 0, 0);
        }
    }
    BvhExportOptions eo;
    memset(&eo, 0, sizeof eo);
    ok = ok && bvh_export(&s, src, 1, 41, &eo, &clip) && bvh_save_file(&clip, "am13_clipe.bvh", err, sizeof err);
    BvhSide side;
    memset(&side, 0, sizeof side);
    side.fps = 30.0f, side.frames = 41;
    side.contacts = malloc(82);
    side.contact_frames = 41;
    for (int f = 0; f < 41; f++) side.contacts[2 * f] = f < 30, side.contacts[2 * f + 1] = 1;
    ok = ok && bvh_side_save("am13_clipe.bvh", &side, err, sizeof err);
    free(side.contacts);
    bvh_free(&clip);
    scene_clear(&s);
    // another project: the target character alone; the file is read, analyzed and retargeted
    scene_init_empty(&t);
    t.fps = 30.0f;
    int dst = am11_scene_skel(&t, &AM_CONVS[2], v3(0, 0, 0), 1.2f, 0.9f, 0.95f, 1.3f, 0.5f);
    BvhClip in;
    BvhSide got;
    memset(&in, 0, sizeof in);
    bool loaded = ok && dst >= 0 && bvh_load_file("am13_clipe.bvh", &in, err, sizeof err);
    bool has_side = loaded && bvh_side_load("am13_clipe.bvh", &got);
    BvhImportOptions io;
    memset(&io, 0, sizeof io);
    io.frame_start = 1;
    int matching = loaded ? bvh_matching_bones(&t, dst, &in) : -1;
    int clip_obj = loaded ? bvh_import(&t, &in, &io, "clipe") : -1;
    Armature* ca = clip_obj >= 0 ? object_armature(&t, &t.objects[clip_obj]) : NULL;
    CharMap* cm = ca ? armature_charmap_ensure(ca) : NULL;
    CharAnalysis rep;
    bool mapped = cm && charmap_analyze(ca, NULL, cm, &rep);
    CHECK(loaded && has_side && matching == 0 && mapped && rep.rig_class == CRC_HUMANOID && strcmp(rep.convention, "mixamo") == 0 && rep.main_mapped == rep.main_total,
          "o clipe lido do arquivo é de outro rig (0 ossos de mesmo nome no alvo) e o analisador o reconhece: %s, convenção %s, %d de %d principais %s",
          mapped ? charmap_class_code(rep.rig_class) : "-", mapped ? rep.convention : "-", mapped ? rep.main_mapped : 0, mapped ? rep.main_total : 0, err);
    if (mapped && has_side) {
        charpose_update(ca, cm);
        int layer = anim_layer_add(&t, "Retarget: clipe", LAYER_OVERRIDE);
        RetargetBakeArgs args;
        memset(&args, 0, sizeof args);
        args.src_object = clip_obj, args.dst_object = dst, args.frame_start = 1, args.frame_end = 41, args.step = 1, args.layer = layer;
        retarget_params_roles(&args.params); // AM11: the feet on the source's targets
        args.contacts = got.contacts, args.contact_first = 1, args.contact_count = got.contact_frames;
        RetargetReport rr;
        int frames = retarget_bake(&t, &args, &rr);
        const Action* act = anim_object_action(&t, dst, layer, false);
        printf("    retarget do clipe importado: %d quadros, %d ossos com keys, pés a %.4f mm dos alvos, pé esquerdo segurado em %d quadros e o direito em %d, desliza %.4f "
               "cm/s\n",
               frames, rr.bones_keyed, (double)(rr.worst_foot_error / AM11_MM), rr.contact_frames[0], rr.contact_frames[1], (double)(rr.foot_slide * 100.0f));
        CHECK(frames == 41 && act && act->curve_count > 0 && rr.worst_foot_error < 0.5f * AM11_MM && rr.contact_frames[0] == 30 && rr.contact_frames[1] == 41 &&
                  rr.foot_slide < 0.0001f,
              "importado e retargetado para um rig de outros nomes e proporções: keys numa camada, pés nos alvos, contatos do JSON usados (30 e 41 quadros)");
        // RG7: the same by the RGB MoCap's retarget (the default): the contacts of the JSON plan the feet
        int layer2 = anim_layer_add(&t, "Retarget: clipe (RGB MoCap)", LAYER_OVERRIDE);
        t.layers[layer].mute = true;
        args.layer = layer2;
        retarget_params_default(&args.params);
        RetargetReport rr2;
        int frames2 = retarget_bake(&t, &args, &rr2);
        const Action* act2 = anim_object_action(&t, dst, layer2, false);
        CHECK(frames2 == 41 && act2 && act2->curve_count > 0 && rr2.contact_frames[0] == 30 && rr2.contact_frames[1] == 41 && rr2.foot_slide < 0.02f,
              "o mesmo pela conta do RGB MoCap: keys numa camada, contatos do JSON usados (%d e %d quadros), pé segurado desliza %.3f cm/s (limite 2)",
              rr2.contact_frames[0], rr2.contact_frames[1], (double)(rr2.foot_slide * 100.0f));
        bvh_side_free(&got);
    } else CHECK(false, "retarget do clipe importado: preparar");
    bvh_free(&in);
    tl_remove_file("am13_clipe.bvh");
    tl_remove_file("am13_clipe.json");
    scene_clear(&t);
}

static void test_am13_all(void) {
    test_am13_file();
    test_am13_import();
    test_am13_roundtrip();
    test_am13_retarget();
}

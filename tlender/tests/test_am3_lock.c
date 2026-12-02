// Tests of the plan item AM29, the locks in time and Reach (pose_lock.h). Included by test_am3.c after test_am3_check.c.

// A walk on the spot whose left foot slides while it stands (frames 1 to 30): the hips sway and the leg does not
// compensate, as in a noisy capture.
static int am29_scene(Scene* s, int conv) {
    scene_init_empty(s);
    s->fps = 30.0f;
    s->frame_start = 1, s->frame_end = 40;
    int o = am11_scene_skel(s, &AM_CONVS[conv], v3(0, 0, 0), 1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
    if (o < 0) return -1;
    Armature* a = object_armature(s, &s->objects[o]);
    charlimit_preset_human(a->charmap);
    for (int f = 1; f <= 40; f++) {
        am11_stand_clip(a, a->charmap, f - 1);
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
            int b = charmap_bone(a, a->charmap, r);
            if (b >= 0) anim_key_bone(s, o, b, (float)f, KEY_ROT | (r == CR_HIPS ? KEY_LOC : 0), 0, 0);
        }
    }
    am11_rest(a);
    return o;
}

// The fastest the role's joint moves along the floor between frames f0 and f1 (by the keys), meters per second.
static float am29_slide(Scene* s, int o, int role, int f0, int f1) {
    Armature* a = object_armature(s, &s->objects[o]);
    int b = charmap_bone(a, a->charmap, role);
    float worst = 0.0f;
    vec3 prev = v3(0, 0, 0);
    for (int f = f0; f <= f1; f++) {
        anim_evaluate_scene(s, (float)f);
        scene_update_world(s);
        vec3 p = bone_pose_head(&a->bones[b]);
        if (f > f0) worst = fmaxf(worst, sqrtf((p.x - prev.x) * (p.x - prev.x) + (p.y - prev.y) * (p.y - prev.y)) * s->fps);
        prev = p;
    }
    return worst;
}

static void test_am29_lock(void) {
    printf("AM29: pé travado no tempo\n");
    static Scene s;
    int o = am29_scene(&s, 1);
    if (o < 0) {
        CHECK(false, "cena");
        return;
    }
    float before = am29_slide(&s, o, CR_FOOT_L, 5, 25);
    Armature* a = object_armature(&s, &s.objects[o]);
    // where the other foot and the head are, frame by frame, before the lock
    static vec3 other[41], head[41];
    for (int f = 1; f <= 40; f++) {
        anim_evaluate_scene(&s, (float)f);
        scene_update_world(&s);
        other[f] = bone_pose_head(&a->bones[charmap_bone(a, a->charmap, CR_FOOT_R)]);
        head[f] = bone_pose_head(&a->bones[charmap_bone(a, a->charmap, CR_HAND_L)]);
    }
    int layer = anim_layer_add(&s, "Travas", LAYER_ADDITIVE);
    PoseLockSpec k;
    memset(&k, 0, sizeof k);
    k.role = CR_FOOT_L, k.frame_start = 5, k.frame_end = 25, k.ease_in = 3, k.ease_out = 3, k.rotation = true;
    PoseLockReport rep;
    int frames = poselock_bake(&s, o, &k, 1, layer, &rep);
    float after = am29_slide(&s, o, CR_FOOT_L, 5, 25);
    a = object_armature(&s, &s.objects[o]);
    float other_moved = 0.0f, hand_moved = 0.0f, outside = 0.0f;
    for (int f = 1; f <= 40; f++) {
        anim_evaluate_scene(&s, (float)f);
        scene_update_world(&s);
        other_moved = fmaxf(other_moved, v3_len(v3_sub(bone_pose_head(&a->bones[charmap_bone(a, a->charmap, CR_FOOT_R)]), other[f])));
        hand_moved = fmaxf(hand_moved, v3_len(v3_sub(bone_pose_head(&a->bones[charmap_bone(a, a->charmap, CR_HAND_L)]), head[f])));
    }
    // outside the range and its ease, nothing changed: frames 1 and 30..40 (29 is the frame after the ease, keyed as it was)
    s.layers[layer].mute = true;
    static vec3 orig[41];
    for (int f = 1; f <= 40; f++) {
        anim_evaluate_scene(&s, (float)f);
        scene_update_world(&s);
        orig[f] = bone_pose_head(&a->bones[charmap_bone(a, a->charmap, CR_FOOT_L)]);
    }
    s.layers[layer].mute = false;
    for (int f = 1; f <= 40; f++) {
        if (f >= 2 && f <= 28) continue;
        anim_evaluate_scene(&s, (float)f);
        scene_update_world(&s);
        outside = fmaxf(outside, v3_len(v3_sub(bone_pose_head(&a->bones[charmap_bone(a, a->charmap, CR_FOOT_L)]), orig[f])));
    }
    printf("    pé esquerdo, quadros 5 a 25: desliza %.3f cm/s antes e %.5f cm/s depois (pelas keys), %.4f cm/s medido no assado; pino a %.4f mm; o outro pé "
           "mexeu %.4f mm, a mão %.2f mm; fora do intervalo %.4f mm; %.3f ms por quadro\n",
           (double)(before * 100.0f), (double)(after * 100.0f), (double)(rep.slide_after * 100.0f), (double)(rep.worst_error / AM11_MM),
           (double)(other_moved / AM11_MM), (double)(hand_moved / AM11_MM), (double)(outside / AM11_MM), rep.ms_per_frame);
    CHECK(frames == 27 && before > 0.01f && after < 0.0001f && rep.worst_error < 0.5f * AM11_MM,
          "aceite: o pé travado não desliza: %.5f cm/s pelas keys (antes %.3f cm/s; limite 0,01 cm/s), 27 quadros com a transição", (double)(after * 100.0f),
          (double)(before * 100.0f));
    CHECK(other_moved < 0.5f * AM11_MM && outside < 0.01f * AM11_MM, "o outro pé fica onde estava (%.4f mm) e fora do intervalo e da transição nada muda (%.4f mm)",
          (double)(other_moved / AM11_MM), (double)(outside / AM11_MM));
    // the weight of the layer blends it: at 0 the slide is back, at 1 it is gone
    s.layers[layer].weight = 0.0f;
    float w0 = am29_slide(&s, o, CR_FOOT_L, 5, 25);
    s.layers[layer].weight = 1.0f;
    CHECK(fabsf(w0 - before) < 1e-4f, "com o peso da camada em 0 o deslize volta (%.3f cm/s)", (double)(w0 * 100.0f));
    scene_clear(&s);
}

static void test_am29_reach(void) {
    printf("AM29: Alcance\n");
    static Scene s;
    int o = am29_scene(&s, 2);
    if (o < 0) {
        CHECK(false, "cena");
        return;
    }
    Armature* a = object_armature(&s, &s.objects[o]);
    int hand = charmap_bone(a, a->charmap, CR_HAND_R);
    static vec3 orig[41];
    for (int f = 1; f <= 40; f++) {
        anim_evaluate_scene(&s, (float)f);
        scene_update_world(&s);
        orig[f] = bone_pose_head(&a->bones[hand]);
    }
    int layer = anim_layer_add(&s, "Travas", LAYER_ADDITIVE);
    PoseLockSpec k;
    memset(&k, 0, sizeof k);
    k.role = CR_HAND_R, k.frame_start = 20, k.frame_end = 20, k.ease_in = 6, k.ease_out = 6, k.reach = true;
    k.offset = v3(0.0f, -0.15f, 0.10f);
    PoseLockReport rep;
    int frames = poselock_bake(&s, o, &k, 1, layer, &rep);
    float got[41];
    for (int f = 1; f <= 40; f++) {
        anim_evaluate_scene(&s, (float)f);
        scene_update_world(&s);
        got[f] = v3_len(v3_sub(bone_pose_head(&a->bones[hand]), orig[f]));
    }
    float want = v3_len(k.offset), worst_fall = 0.0f;
    for (int f = 14; f <= 26; f++) worst_fall = fmaxf(worst_fall, fabsf(got[f] - want * poselock_weight(&k, f)));
    bool outside = got[1] < 1e-5f && got[12] < 1e-5f && got[28] < 1e-5f && got[40] < 1e-5f;
    printf("    mão direita levada %.1f cm no quadro 20, raio 6: no quadro 20 %.2f cm, 17 %.2f, 14 %.2f, 13 %.4f; queda suave a %.3f mm da curva pedida\n",
           (double)(want * 100.0f), (double)(got[20] * 100.0f), (double)(got[17] * 100.0f), (double)(got[14] * 100.0f), (double)(got[13] * 100.0f),
           (double)(worst_fall / AM11_MM));
    CHECK(frames == 13 && fabsf(got[20] - want) < 0.5f * AM11_MM && got[17] > 0.3f * want && got[17] < 0.8f * want && outside && worst_fall < 1.0f * AM11_MM,
          "Alcance: no quadro editado a mão está onde foi posta, nos vizinhos a mudança cai suavemente até o raio e fora dele nada muda");
    // halfway with the layer at half its weight (an additive layer scales its offsets)
    s.layers[layer].weight = 0.5f;
    anim_evaluate_scene(&s, 20.0f);
    scene_update_world(&s);
    float half = v3_len(v3_sub(bone_pose_head(&a->bones[hand]), orig[20]));
    CHECK(fabsf(half - 0.5f * want) < 0.1f * want, "com o peso da camada em 0,5 a mão vai a %.1f cm (metade de %.1f, a menos de 10%%)", (double)(half * 100.0f),
          (double)(want * 100.0f));
    scene_clear(&s);
}

// On a control rig (the human auto-rig): the lock goes to the controls.
static void test_am29_rig(void) {
    printf("AM29: travar no auto-rig humano\n");
    static Scene s;
    AutoRigReport ar;
    scene_init_empty(&s);
    s.fps = 30.0f;
    int meta = scene_add_metarig(&s, METARIG_HUMAN, v3(0, 0, 0));
    int rig = autorig_generate(&s, meta, &ar);
    int src = am11_scene_skel(&s, &AM_CONVS[1], v3(-2, 0, 0), 1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
    Armature* ra = rig >= 0 ? object_armature(&s, &s.objects[rig]) : NULL;
    CharMap* rm = ra ? armature_charmap_ensure(ra) : NULL;
    CharAnalysis crep;
    if (!ra || !rm || src < 0 || !charmap_analyze(ra, NULL, rm, &crep)) {
        CHECK(false, "auto-rig humano gerado");
        scene_clear(&s);
        return;
    }
    charpose_update(ra, rm);
    charlimit_preset_human(rm);
    // the rig's animation: the sliding clip retargeted onto it (FK limbs), without holding the feet
    Armature* sa = object_armature(&s, &s.objects[src]);
    for (int f = 1; f <= 30; f++) {
        am11_stand_clip(sa, sa->charmap, f - 1);
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
            int b = charmap_bone(sa, sa->charmap, r);
            if (b >= 0) anim_key_bone(&s, src, b, (float)f, KEY_ROT | (r == CR_HIPS ? KEY_LOC : 0), 0, 0);
        }
    }
    RetargetBakeArgs args;
    memset(&args, 0, sizeof args);
    args.src_object = src, args.dst_object = rig, args.frame_start = 1, args.frame_end = 30, args.step = 1, args.layer = 0, args.rig_to_fk = true;
    retarget_params_default(&args.params);
    args.params.foot_contact = false;
    RetargetReport rrep;
    bool ok = retarget_bake(&s, &args, &rrep) == 30;
    float before = ok ? am29_slide(&s, rig, CR_FOOT_L, 5, 25) : 0.0f;
    int layer = anim_layer_add(&s, "Travas", LAYER_ADDITIVE);
    PoseLockSpec k;
    memset(&k, 0, sizeof k);
    k.role = CR_FOOT_L, k.frame_start = 5, k.frame_end = 25, k.ease_in = 2, k.ease_out = 2, k.rotation = true;
    PoseLockReport rep;
    int frames = ok ? poselock_bake(&s, rig, &k, 1, layer, &rep) : 0;
    float after = frames ? am29_slide(&s, rig, CR_FOOT_L, 5, 25) : 1.0f;
    const Action* act = frames ? anim_object_action(&s, rig, layer, false) : NULL;
    int inner = 0;
    ra = object_armature(&s, &s.objects[rig]);
    for (int c = 0; act && c < act->curve_count; c++) {
        int b = armature_find_bone(ra, act->curves[c].bone);
        if (!(b >= 0 && poserig_keyable(ra, b, false))) inner++;
    }
    printf("    auto-rig: pé esquerdo desliza %.3f cm/s antes e %.4f cm/s depois pelas keys dos controles; %.2f ms por quadro\n", (double)(before * 100.0f),
           (double)(after * 100.0f), rep.ms_per_frame);
    CHECK(ok && frames > 0 && act && inner == 0 && before > 0.01f && after < 0.01f,
          "no auto-rig as keys da trava vão para os controles (%d curvas em ossos internos) e o pé desliza %.4f cm/s (limite 0,01 cm/s)", inner,
          (double)(after * 100.0f));
    scene_clear(&s);
}

static void test_am29_all(void) {
    test_am29_lock();
    test_am29_reach();
    test_am29_rig();
}

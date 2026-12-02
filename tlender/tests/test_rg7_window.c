// Tests of the plan item RG7 (the Retarget window, retarget_job.c): what the window does without the window. Its state
// (the sides mapped by themselves, the clip's frames, the target guessed), the colors of the roles, in place, the
// adjustment per bone, the preview frame by frame matching the bake (the feet's plan), the bake into a new action or
// a new layer, a batch of clips and an RGB MoCap FBX as the source. Included by test_am3.c after test_rg7_retarget.c;
// tlender_tests rg-window runs it alone.
#include "retarget_job.h"

// A skeleton of the library in the scene: an armature object, `height` meters tall, `x` meters to the side.
static int rgw_skeleton(Scene* s, int lib, float height, float x) {
    int o = scene_add_armature(s, v3(x, 0, 0));
    Armature* a = o >= 0 ? object_armature(s, &s->objects[o]) : NULL;
    return a && skellib_build(lib, a, height) ? o : -1;
}

// The source's clip: the library's step on the spot, the hips walking forward (-Y) 0.6 m over the clip, keyed on its
// base layer at frames 1..frames (no character definition is made here: the job makes it).
static void rgw_key_walk(Scene* s, int o, int lib, int frames, float turn_arm) {
    Armature* a = object_armature(s, &s->objects[o]);
    CharMap* m = charmap_new();
    skellib_map(lib, a, m);
    for (int f = 0; f < frames; f++) {
        float u = (float)f / (float)(frames - 1);
        skellib_test_pose(a, m, u);
        int hb = charmap_bone(a, m, CR_HIPS);
        armature_set_pose_matrix(a, hb, mat4_mul(mat4_translate(v3(0, -0.6f * u, 0)), a->bones[hb].pose));
        if (turn_arm != 0.0f) {
            int ab = charmap_bone(a, m, CR_UPPER_ARM_L);
            float cur[4], t[4], want[4];
            charpose_bone_rotation(&a->bones[ab], false, cur);
            quat_from_axis_angle(v3(0, 1, 0), turn_arm * u * TL_PI / 180.0f, t);
            quat_mul(t, cur, want);
            charpose_set_role_rotation(a, m, CR_UPPER_ARM_L, want);
        }
        armature_update(a);
        for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
            int b = charmap_bone(a, m, r);
            if (b >= 0) anim_key_bone(s, o, b, (float)(f + 1), KEY_ROT | (r == CR_HIPS ? KEY_LOC : 0), 0, 0);
        }
    }
    for (int b = 0; b < a->bone_count; b++) {
        a->bones[b].loc = v3(0, 0, 0);
        quat_identity(a->bones[b].quat);
    }
    armature_update(a);
    charmap_free(m);
}

static float rgw_quat_angle(const float a[4], const float b[4]) {
    float d = fabsf(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]);
    return 2.0f * acosf(fminf(1.0f, d)) * 180.0f / TL_PI;
}

static vec3 rgw_head(const Armature* a, int role) {
    int b = charmap_bone(a, a->charmap, role);
    return b >= 0 ? bone_pose_head(&a->bones[b]) : v3(0, 0, 0);
}

// The scene of most tests: the target (Mixamo, 1.9 m, a mesh deformed by it), the source (SOMA, 1.6 m, walking) and
// another skeleton without keys nor mesh (a decoy for the guess).
typedef struct RgwScene {
    Scene s;
    int dst, src, decoy, mesh;
} RgwScene;

static bool rgw_scene(RgwScene* w, int frames) {
    memset(w, 0, sizeof *w);
    scene_init_empty(&w->s);
    w->s.fps = 30.0f;
    w->s.frame_start = 1, w->s.frame_end = 250;
    w->dst = rgw_skeleton(&w->s, SKL_MIXAMO, 1.9f, 0.0f);
    w->decoy = rgw_skeleton(&w->s, SKL_CMU, 1.7f, -3.0f);
    w->src = rgw_skeleton(&w->s, SKL_SOMA30, 1.6f, 2.0f);
    w->mesh = scene_add_primitive(&w->s, PRIM_CUBE, v3(0, 0, 1));
    if (w->dst < 0 || w->src < 0 || w->decoy < 0 || w->mesh < 0) return false;
    w->s.objects[w->mesh].deform_armature = w->dst;
    w->s.objects[w->mesh].deform_modifier = true;
    rgw_key_walk(&w->s, w->src, SKL_SOMA30, frames, 0.0f);
    anim_evaluate_scene(&w->s, 1.0f);
    scene_update_world(&w->s);
    return true;
}

// The state: nothing picked, the defaults; each side mapped by itself; the clip's frames; the target guessed.
static void test_rgw_state(void) {
    printf("RG7 janela: estado, mapa sozinho, intervalo do clipe, destino adivinhado\n");
    static RgwScene w;
    if (!rgw_scene(&w, 13)) {
        CHECK(false, "cena de teste");
        return;
    }
    Scene* s = &w.s;
    RetargetJob j;
    rtjob_init(&j);
    CHECK(j.src == -1 && j.dst == -1 && j.params.mode == RETARGET_MODE_RGBMOCAP && j.bake_to == RTJ_BAKE_NEW_ACTION && !j.params.in_place &&
              !rtjob_ready(&j, s),
          "início: nada escolhido, modo RGB MoCap, assar em ação nova, não está pronto");
    Armature* sa = object_armature(s, &s->objects[w.src]);
    bool no_map = sa->charmap == NULL;
    int how = -1;
    bool mapped = rtjob_map_armature(s, w.src, &how);
    CHECK(no_map && mapped && how == 1 && strcmp(sa->charmap->convention, "soma30") == 0, "a origem sem mapa ganha o mapa pronto da biblioteca (SOMA): %d", how);
    armature_charmap_remove(sa);
    bool src_ok = rtjob_set_source(&j, s, w.src);
    CHECK(src_ok && j.src == w.src && j.frame_start == 1 && j.frame_end == 13 && !j.rgbmocap && !j.params.source_rest_neutral,
          "origem escolhida: mapeada sozinha, intervalo do clipe %d a %d (1 a 13)", j.frame_start, j.frame_end);
    int guess = rtjob_suggest_target(s, w.src);
    CHECK(guess == w.dst, "destino adivinhado: a armature com malha (%d; esperado %d, não o esqueleto CMU sem malha)", guess, w.dst);
    CHECK(rtjob_is_mocap_clip(s, w.src) && !rtjob_is_mocap_clip(s, w.dst) && !rtjob_is_mocap_clip(s, w.decoy),
          "clipe de movimento: a origem animada sem malha sim; o personagem e o esqueleto parado não");
    bool dst_ok = rtjob_set_target(&j, s, guess);
    CHECK(dst_ok && rtjob_ready(&j, s) && strcmp(j.rest_dst, "T") == 0 && strcmp(j.rest_src, "T") == 0, "destino escolhido: pronto, repouso T e T");
    // the same object on both sides: the other side lets go
    rtjob_set_target(&j, s, w.src);
    CHECK(j.dst == w.src && j.src == -1 && !rtjob_ready(&j, s), "a mesma armature nos dois lados: a origem sai");
    scene_clear(s);
}

// The colors of the roles: green mapped, yellow in doubt, red missing (a main role, or one the other side has), grey
// for what nothing needs; mirrored back from the other side.
static void test_rgw_colors(void) {
    printf("RG7 janela: cores dos papéis\n");
    static RgwScene w;
    if (!rgw_scene(&w, 5)) {
        CHECK(false, "cena de teste");
        return;
    }
    Scene* s = &w.s;
    RetargetJob j;
    rtjob_init(&j);
    rtjob_set_source(&j, s, w.src);
    rtjob_set_target(&j, s, w.dst);
    Armature* da = object_armature(s, &s->objects[w.dst]);
    CharMap* dm = da->charmap;
    bool green = rtjob_role_state(s, w.dst, w.src, CR_HIPS) == RTJ_ROLE_OK && rtjob_role_state(s, w.dst, w.src, CR_HAND_L) == RTJ_ROLE_OK;
    charmap_assign(dm, da, CR_HAND_L, -1); // a main role cleared
    int hand = rtjob_role_state(s, w.dst, w.src, CR_HAND_L);
    dm->roles[CR_HEAD].confidence = 0.5f; // a role in doubt
    int head = rtjob_role_state(s, w.dst, w.src, CR_HEAD);
    // the twist bones: the SOMA has none, the Mixamo has none: nothing needs them
    int twist = rtjob_role_state(s, w.dst, w.src, CR_UPPER_ARM_TWIST_L);
    // a role the source has and the target lacks is red on the target (its motion would be lost)
    int jaw_src = rtjob_role_state(s, w.src, w.dst, CR_JAW), jaw_dst = rtjob_role_state(s, w.dst, w.src, CR_JAW);
    CHECK(green && hand == RTJ_ROLE_MISSING && head == RTJ_ROLE_DOUBT && twist == RTJ_ROLE_UNUSED, "estados: mapeado, faltando (mão sem osso), em dúvida (50%%), sem uso (torção)");
    CHECK(jaw_src == RTJ_ROLE_OK && jaw_dst == RTJ_ROLE_MISSING, "a mandíbula da origem sem par no destino: verde na origem, vermelha no destino (%d, %d)", jaw_src,
          jaw_dst);
    CHECK(rtjob_role_color(RTJ_ROLE_OK) == 0xFF6EC85Au && rtjob_role_color(RTJ_ROLE_DOUBT) == 0xFF46C3EBu && rtjob_role_color(RTJ_ROLE_MISSING) == 0xFF5050E1u &&
              rtjob_role_color(RTJ_ROLE_UNUSED) == 0xFF766E6Eu,
          "cores: verde, amarelo, vermelho e cinza (as da tela de correspondência)");
    int counts[RTJ_ROLE_STATE_COUNT];
    rtjob_role_counts(s, w.dst, w.src, counts);
    CHECK(counts[RTJ_ROLE_MISSING] >= 2 && counts[RTJ_ROLE_DOUBT] == 1 && counts[RTJ_ROLE_OK] > 20, "contagem por estado: %d mapeados, %d em dúvida, %d faltando",
          counts[RTJ_ROLE_OK], counts[RTJ_ROLE_DOUBT], counts[RTJ_ROLE_MISSING]);
    int mirrored = charmap_mirror_side(dm, da, 2); // right to left: the left hand comes back
    CHECK(mirrored > 0 && rtjob_role_state(s, w.dst, w.src, CR_HAND_L) == RTJ_ROLE_OK, "espelhar D > E devolve a mão esquerda (%d papéis)", mirrored);
    scene_clear(s);
}

// Bakes the job and returns the hips' path on the target: the largest horizontal distance from frame start.
static float rgw_hips_travel(Scene* s, const RetargetJob* j, int action) {
    Object* o = &s->objects[j->dst];
    int keep = o->layer_action[0];
    o->layer_action[0] = action;
    float far = 0.0f;
    vec3 p0 = v3(0, 0, 0);
    for (int f = j->frame_start; f <= j->frame_end; f++) {
        anim_evaluate_scene(s, (float)f);
        scene_update_world(s);
        vec3 p = rgw_head(object_armature(s, o), CR_HIPS);
        if (f == j->frame_start) p0 = p;
        far = fmaxf(far, sqrtf((p.x - p0.x) * (p.x - p0.x) + (p.y - p0.y) * (p.y - p0.y)));
    }
    o->layer_action[0] = keep;
    return far;
}

// In place: the hips stay over their place (they rise and turn), the bake into a new action and a new layer.
static void test_rgw_in_place_and_bake(void) {
    printf("RG7 janela: no lugar, assar em ação nova e em camada nova\n");
    static RgwScene w;
    if (!rgw_scene(&w, 13)) {
        CHECK(false, "cena de teste");
        return;
    }
    Scene* s = &w.s;
    RetargetJob j;
    rtjob_init(&j);
    rtjob_set_source(&j, s, w.src);
    rtjob_set_target(&j, s, w.dst);
    int had = s->objects[w.dst].layer_action[0], actions0 = 0;
    for (int i = 0; i < s->action_cap; i++) actions0 += scene_action_c(s, i) != NULL;
    RetargetReport rep;
    int layer = -2, action = -2;
    int frames = rtjob_bake(&j, s, NULL, 0, 0, &rep, &layer, &action);
    Action* act = action >= 0 ? scene_action(s, action) : NULL;
    char want[160];
    snprintf(want, sizeof want, "%s: %s", s->objects[w.dst].name, scene_action_c(s, s->objects[w.src].layer_action[0])->name);
    CHECK(frames == 13 && layer == -1 && act && s->objects[w.dst].layer_action[0] == action && strcmp(act->name, want) == 0 && act->curve_count > 0,
          "assar em ação nova: 13 quadros, ação \"%s\" no lugar da base do destino", act ? act->name : "-");
    int actions1 = 0;
    for (int i = 0; i < s->action_cap; i++) actions1 += scene_action_c(s, i) != NULL;
    CHECK(actions1 == actions0 + 1 && (had < 0 || scene_action_c(s, had)), "a ação que o destino tinha fica no arquivo (%d -> %d ações)", actions0, actions1);
    float walk = rgw_hips_travel(s, &j, action);
    // in place
    j.params.in_place = true;
    int action2 = -1;
    int frames2 = rtjob_bake(&j, s, NULL, 0, 0, &rep, NULL, &action2);
    float still = frames2 ? rgw_hips_travel(s, &j, action2) : 1.0f;
    printf("    no lugar: quadril anda %.3f m sem, %.4f m com\n", walk, still);
    CHECK(walk > 0.6f * 0.9f && still < 0.001f, "no lugar: o quadril do destino anda %.3f m sem a opção e %.4f m com ela", walk, still);
    CHECK(rep.contact_frames[0] == 0 && rep.contact_frames[1] == 0, "no lugar: nenhum pé preso (%d, %d)", rep.contact_frames[0], rep.contact_frames[1]);
    // into a new layer
    j.params.in_place = false;
    j.bake_to = RTJ_BAKE_NEW_LAYER;
    int layers0 = s->layer_count;
    layer = -2, action = -2;
    int frames3 = rtjob_bake(&j, s, NULL, 0, 0, &rep, &layer, &action);
    CHECK(frames3 == 13 && action == -1 && layer == layers0 && s->layer_count == layers0 + 1 && strncmp(s->layers[layer].name, "Retarget: ", 10) == 0 &&
              s->layers[layer].mode == LAYER_OVERRIDE,
          "assar em camada nova: \"%s\", sobreposição", layer >= 0 && layer < s->layer_count ? s->layers[layer].name : "-");
    // nothing to do: no layer or action left behind
    RetargetJob none = j;
    none.dst = -1;
    int layers1 = s->layer_count;
    CHECK(rtjob_bake(&none, s, NULL, 0, 0, &rep, NULL, NULL) == 0 && s->layer_count == layers1, "sem destino: nada feito, nenhuma camada a mais");
    scene_clear(s);
}

// The adjustment per bone: the target's bone turns by it about its own axes; a driven bone below follows; the other
// side does not move.
static void test_rgw_offset(void) {
    printf("RG7 janela: ajuste por osso\n");
    static RgwScene w;
    if (!rgw_scene(&w, 5)) {
        CHECK(false, "cena de teste");
        return;
    }
    Scene* s = &w.s;
    RetargetJob j;
    rtjob_init(&j);
    rtjob_set_source(&j, s, w.src);
    rtjob_set_target(&j, s, w.dst);
    anim_evaluate_scene(s, 3.0f);
    scene_update_world(s);
    Armature* sa = object_armature(s, &s->objects[w.src]);
    Armature* da = object_armature(s, &s->objects[w.dst]);
    float rot[2][4][4]; // without, with: upper arm L, forearm L, upper arm R, head
    vec3 hand[2];
    static const int roles[4] = { CR_UPPER_ARM_L, CR_FOREARM_L, CR_UPPER_ARM_R, CR_HEAD };
    for (int k = 0; k < 2; k++) {
        if (k) rtjob_set_offset(&j, CR_UPPER_ARM_L, 30.0f, 0.0f, 0.0f);
        Retarget* rt = retarget_new();
        bool ok = rt && retarget_bind(rt, sa, sa->charmap, da, da->charmap, &j.params) && retarget_pose(rt, sa, sa->charmap, da, da->charmap, 0.0f, NULL);
        retarget_free(rt);
        if (!ok) CHECK(false, "retarget com ajuste %d", k);
        for (int i = 0; i < 4; i++) charpose_bone_rotation(&da->bones[charmap_bone(da, da->charmap, roles[i])], false, rot[k][i]);
        hand[k] = rgw_head(da, CR_HAND_L);
    }
    float arm = rgw_quat_angle(rot[0][0], rot[1][0]), fore = rgw_quat_angle(rot[0][1], rot[1][1]);
    float other = fmaxf(rgw_quat_angle(rot[0][2], rot[1][2]), rgw_quat_angle(rot[0][3], rot[1][3]));
    // about the bone's own X: the turn's axis is the bone's X axis at the pose without it
    float inv[4], d[4];
    quat_conjugate(rot[0][0], inv);
    quat_mul(inv, rot[1][0], d); // in the bone's frame
    float local_x = fabsf(d[1]) / fmaxf(1e-6f, sqrtf(d[1] * d[1] + d[2] * d[2] + d[3] * d[3]));
    printf("    ajuste 30 graus em X no braço E: braço %.3f, antebraço %.3f, outros %.4f graus\n", arm, fore, other);
    CHECK(fabsf(arm - 30.0f) < 0.2f && local_x > 0.999f, "o braço E vira 30° no eixo X dele (%.2f°, eixo %.4f)", arm, local_x);
    CHECK(fabsf(fore - 30.0f) < 0.2f && v3_len(v3_sub(hand[1], hand[0])) > 0.05f, "o antebraço (guiado) acompanha (%.2f°) e a mão sai do lugar (%.3f m)", fore,
          v3_len(v3_sub(hand[1], hand[0])));
    CHECK(other < 0.01f, "o braço D e a cabeça não mudam (%.4f°)", other);
    CHECK(rtjob_has_offset(&j, CR_UPPER_ARM_L) && !rtjob_has_offset(&j, CR_HEAD), "o papel com ajuste é lembrado");
    rtjob_clear_offsets(&j);
    CHECK(!rtjob_has_offset(&j, CR_UPPER_ARM_L), "zerar todos");
    scene_clear(s);
}

// The preview frame by frame with the clip's plan poses each frame as the bake keyed it.
static void test_rgw_preview_matches_bake(void) {
    printf("RG7 janela: a prévia com o plano bate com o assado\n");
    static RgwScene w;
    if (!rgw_scene(&w, 25)) {
        CHECK(false, "cena de teste");
        return;
    }
    Scene* s = &w.s;
    RetargetJob j;
    rtjob_init(&j);
    rtjob_set_source(&j, s, w.src);
    rtjob_set_target(&j, s, w.dst);
    RetargetReport rep;
    int action = -1;
    int frames = rtjob_bake(&j, s, NULL, 0, 0, &rep, NULL, &action);
    Armature* sa = object_armature(s, &s->objects[w.src]);
    Armature* da = object_armature(s, &s->objects[w.dst]);
    Retarget* rt = retarget_new();
    RetargetBakeArgs args;
    memset(&args, 0, sizeof args);
    args.src_object = w.src, args.dst_object = w.dst, args.frame_start = j.frame_start, args.frame_end = j.frame_end, args.step = 1;
    args.params = j.params;
    bool ok = frames == 25 && rt && retarget_bind(rt, sa, sa->charmap, da, da->charmap, &j.params);
    RetargetPlan* plan = ok ? retarget_plan_clip(s, &args, rt, NULL) : NULL;
    float worst = 0.0f, worst_plain = 0.0f;
    int held = rep.contact_frames[0] + rep.contact_frames[1];
    static RetargetSourcePose sp;
    for (int f = j.frame_start; ok && plan && f <= j.frame_end; f++) {
        anim_evaluate_scene(s, (float)f); // the keys of the bake
        scene_update_world(s);
        vec3 baked[CR_COUNT];
        for (int r = CR_HIPS; r < CR_COUNT; r++) baked[r] = rgw_head(da, r);
        retarget_source_pose(rt, sa, sa->charmap, &sp);
        retarget_plan_frame(plan, f, &sp);
        retarget_apply(rt, &sp, da, da->charmap, f == j.frame_start ? 0.0f : 1.0f / s->fps, NULL);
        for (int r = CR_HIPS; r < CR_COUNT; r++)
            if (charmap_bone(da, da->charmap, r) >= 0) worst = fmaxf(worst, v3_len(v3_sub(rgw_head(da, r), baked[r])));
    }
    // frame by frame without the plan (what the panel's preview did): the held feet differ
    retarget_reset(rt);
    for (int f = j.frame_start; ok && f <= j.frame_end; f++) {
        anim_evaluate_scene(s, (float)f);
        scene_update_world(s);
        vec3 baked[2] = { rgw_head(da, CR_FOOT_L), rgw_head(da, CR_FOOT_R) };
        retarget_source_pose(rt, sa, sa->charmap, &sp);
        retarget_apply(rt, &sp, da, da->charmap, f == j.frame_start ? 0.0f : 1.0f / s->fps, NULL);
        worst_plain = fmaxf(worst_plain, fmaxf(v3_len(v3_sub(rgw_head(da, CR_FOOT_L), baked[0])), v3_len(v3_sub(rgw_head(da, CR_FOOT_R), baked[1]))));
    }
    printf("    prévia com plano x assado: %.4f mm (sem plano, pés: %.2f mm; pés presos %d quadros)\n", worst * 1000.0f, worst_plain * 1000.0f, held);
    CHECK(ok && plan && worst < 0.0005f, "prévia com o plano: a %.4f mm do assado no pior papel e quadro (pés presos em %d quadros; sem o plano os pés ficavam a %.2f mm)",
          worst * 1000.0f, held, worst_plain * 1000.0f);
    retarget_plan_free(plan);
    retarget_free(rt);
    RetargetBakeArgs off = args;
    off.params.in_place = true;
    Retarget* rt2 = retarget_new();
    CHECK(retarget_plan_clip(s, &off, rt2, NULL) == NULL, "no lugar não precisa de plano");
    retarget_free(rt2);
    scene_clear(s);
}

// A batch: each clip of the source into a new action of the target, the source's own action back.
static void test_rgw_batch(void) {
    printf("RG7 janela: lote\n");
    static RgwScene w;
    if (!rgw_scene(&w, 9)) {
        CHECK(false, "cena de teste");
        return;
    }
    Scene* s = &w.s;
    // a second clip of the source: the same walk with the left arm raised, 7 frames
    int first = s->objects[w.src].layer_action[0];
    int second = scene_add_action(s, "Braço");
    s->objects[w.src].layer_action[0] = second;
    rgw_key_walk(s, w.src, SKL_SOMA30, 7, 60.0f);
    s->objects[w.src].layer_action[0] = first;
    RetargetJob j;
    rtjob_init(&j);
    rtjob_set_source(&j, s, w.src);
    rtjob_set_target(&j, s, w.dst);
    int acts[8];
    int n = rtjob_source_actions(s, w.src, acts, 8);
    bool both = n == 2 && ((acts[0] == first && acts[1] == second) || (acts[0] == second && acts[1] == first));
    CHECK(both, "as ações da origem: as duas (%d)", n);
    int out[2] = { -2, -2 };
    RetargetReport last;
    int done = rtjob_bake_batch(&j, s, acts, n, out, &last);
    const Action* a0 = scene_action_c(s, out[0]);
    const Action* a1 = scene_action_c(s, out[1]);
    int r0a, r0b, r1a, r1b;
    bool ranges = a0 && a1 && rtjob_clip_range(s, w.dst, out[0], &r0a, &r0b) && rtjob_clip_range(s, w.dst, out[1], &r1a, &r1b);
    int len[2] = { ranges ? r0b - r0a + 1 : 0, ranges ? r1b - r1a + 1 : 0 };
    int want[2] = { acts[0] == first ? 9 : 7, acts[1] == first ? 9 : 7 };
    CHECK(done == 2 && ranges && len[0] == want[0] && len[1] == want[1], "lote: 2 clipes em ações novas, cada uma do tamanho do seu clipe (%d e %d quadros)", len[0],
          len[1]);
    CHECK(s->objects[w.src].layer_action[0] == first && s->objects[w.dst].layer_action[0] == out[1],
          "a origem volta à ação dela; o destino fica com a última assada (%s)", a1 ? a1->name : "-");
    CHECK(rtjob_source_actions(s, w.src, NULL, 0) == 2, "as ações novas são do destino, não entram na lista da origem");
    scene_clear(s);
}

// An RGB MoCap FBX as the source: recognized, the reference frame left out, its rest taken as neutral, baked.
static void test_rgw_rgbmocap_fbx(void) {
    printf("RG7 janela: FBX do RGB MoCap como origem\n");
    static Scene s;
    scene_init_empty(&s);
    s.fps = 30.0f;
    int dst = rgw_skeleton(&s, SKL_MIXAMO, 1.8f, 0.0f);
    char path[1200];
    snprintf(path, sizeof path, "%s/exmr_a_ref.fbx", rgb_dir());
    IoImportOptions opt;
    io_format_defaults(&g_io_fbx, &opt, NULL);
    IoReport rep;
    char err[256] = "";
    int first_new = s.object_count;
    bool ok = dst >= 0 && fbx_import_file(&s, path, &opt, &rep, err, sizeof err);
    int src = -1;
    for (int i = first_new; ok && i < s.object_count; i++)
        if (object_armature(&s, &s.objects[i])) src = i;
    RetargetJob j;
    rtjob_init(&j);
    int c0 = 0, c1 = 0;
    bool range = src >= 0 && rtjob_clip_range(&s, src, -1, &c0, &c1);
    bool set = src >= 0 && rtjob_set_source(&j, &s, src);
    CHECK(set && rtjob_is_mocap_clip(&s, src) && j.rgbmocap && j.reference_frame && j.params.source_rest_neutral && range && j.frame_start == c0 + 1 &&
              j.frame_end == c1 && strcmp(j.rest_src, "A") == 0,
          "%s: reconhecido, repouso A neutro, o quadro de referência (%d) fica de fora: %d a %d", "exmr_a_ref.fbx", c0, j.frame_start, j.frame_end);
    CHECK(rtjob_suggest_target(&s, src) == dst, "o destino adivinhado é o personagem Mixamo");
    rtjob_set_target(&j, &s, dst);
    RetargetReport brep;
    int action = -1;
    int frames = rtjob_bake(&j, &s, NULL, 0, 0, &brep, NULL, &action);
    printf("    FBX do RGB MoCap: %d quadros, %d ossos, juntas a %.1f mm em média da origem escalada, %.2f ms por quadro\n", frames, brep.bones_keyed, brep.mean_position_error * 1000.0f, brep.ms_per_frame);
    CHECK(frames == c1 - c0 && action >= 0 && brep.bones_keyed >= 20 && brep.worst_position_error < 0.5f,
          "assado: %d quadros, %d ossos com keys, juntas a %.1f mm em média da origem escalada", frames, brep.bones_keyed, brep.mean_position_error * 1000.0f);
    scene_clear(&s);
}

static void test_rg7_window_all(void) {
    test_rgw_state();
    test_rgw_colors();
    test_rgw_in_place_and_bake();
    test_rgw_offset();
    test_rgw_preview_matches_bake();
    test_rgw_batch();
    test_rgw_rgbmocap_fbx();
}

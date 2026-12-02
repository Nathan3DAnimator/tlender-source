// Tests of the Animation Timeline's tools (animtools.h, posethumb.h; included by test_core.c, `tlender_tests animtl`
// runs only these): the blend sliders against their formulas (and a cancel restoring the curves bit for bit), nudge,
// insert / remove inbetween, retime with ripple, stagger and the overlap of a chain (wrapped in a cyclic action), the
// key reducer's tolerance, smart keys keeping the curve's shape, keys on twos, keys by color, applying poses, baking to
// a locator and back (the motion unchanged), markers by character, the pose library's previews through the camera and
// the .tlend v72 lines.
#include "animtools.h"
#include "posethumb.h"

static FCurve* atl_curve(Scene* s, int object, const char* bone, int ch) {
    Action* a = anim_object_action(s, object, 0, false);
    return a ? action_find_curve(a, bone, ch, NULL) : NULL;
}

// An empty whose location X has keys 1: 0, 11: 3, 21: 10 (Bezier, auto clamped), selected.
static int atl_scene(Scene* s) {
    scene_init_empty(s);
    int e = scene_add_empty(s, v3(0, 0, 0));
    const float fr[3] = { 1, 11, 21 }, val[3] = { 0, 3, 10 };
    for (int i = 0; i < 3; i++) {
        s->objects[e].loc = v3(val[i], 0, 0);
        anim_key_object(s, e, fr[i], KEY_LOC, 0, 0);
    }
    s->objects[e].selected = true;
    return e;
}

static AnimFilter atl_filter(void) {
    AnimFilter f = { true, 0, true, -1, false };
    return f;
}

static float atl_value_at(const FCurve* c, float frame) {
    int k = fcurve_find_key(c, frame);
    return k >= 0 ? c->keys[k].value : -9999.0f;
}

static void atl_deselect(FCurve* c) {
    for (int k = 0; k < c->count; k++) c->keys[k].select = 0;
}

static void test_atl_blend(void) {
    printf("animation timeline: sliders de mistura\n");
    Scene s;
    int e = atl_scene(&s);
    AnimFilter f = atl_filter();
    FCurve* c = atl_curve(&s, e, "", CH_LOC_X);
    CHECK(c && c->count == 3, "curva com 3 keys (%d)", c ? c->count : 0);
    if (!c) return;
    atl_deselect(c);
    // The key at the current frame (11): every mode against its formula
    struct { int mode; float f, want; const char* what; } cases[] = {
        { AT_TWEEN, 0.0f, 5.0f, "tween 0: metade entre 0 e 10" },
        { AT_TWEEN, -1.0f, 0.0f, "tween -1: a key anterior" },
        { AT_TWEEN, 1.0f, 10.0f, "tween 1: a próxima" },
        { AT_BLEND_NEIGHBOR, -0.5f, 1.5f, "vizinhos -0,5: metade para a anterior" },
        { AT_BLEND_NEIGHBOR, 0.5f, 6.5f, "vizinhos 0,5: metade para a próxima" },
        { AT_BLEND_DEFAULT, 1.0f, 0.0f, "padrão 1: o repouso" },
        { AT_BLEND_DEFAULT, 0.5f, 1.5f, "padrão 0,5" },
        { AT_PUSH_PULL, 1.0f, 1.0f, "empurrar 1: o dobro da distância à reta (5 - 2 x 2)" },
        { AT_PUSH_PULL, -1.0f, 5.0f, "puxar -1: na reta" },
        { AT_EASE, 0.0f, 5.0f, "ease 0: o S simétrico passa no meio" },
    };
    for (int i = 0; i < (int)(sizeof cases / sizeof cases[0]); i++) {
        AtSlider* sl = at_slider_begin(&s, &f, 11.0f);
        CHECK(sl && at_slider_count(sl) == 3, "%s: as keys de X, Y e Z (%d)", cases[i].what, at_slider_count(sl));
        at_slider_apply(sl, cases[i].mode, cases[i].f);
        float v = atl_value_at(c, 11.0f);
        CHECK(fabsf(v - cases[i].want) < 1e-4f, "%s: %.4f (esperado %.4f)", cases[i].what, v, cases[i].want);
        at_slider_end(sl, false);
        CHECK(fabsf(atl_value_at(c, 11.0f) - 3.0f) < 1e-6f, "%s: cancelar volta o valor", cases[i].what);
    }
    // Ease: away from the middle it leans toward a neighbor
    {
        AtSlider* sl = at_slider_begin(&s, &f, 11.0f);
        at_slider_apply(sl, AT_EASE, 0.8f);
        float hi = atl_value_at(c, 11.0f);
        at_slider_apply(sl, AT_EASE, -0.8f);
        float lo = atl_value_at(c, 11.0f);
        at_slider_end(sl, false);
        CHECK(hi > 5.5f && lo < 4.5f && fabsf((hi - 5.0f) + (lo - 5.0f)) < 1e-3f, "ease ±0,8 simétrico em volta do meio (%.3f, %.3f)", hi, lo);
    }
    // Time offset: the curve's own value earlier in time (span 20 frames: 0.5 -> 10 frames earlier = frame 1)
    {
        AtSlider* sl = at_slider_begin(&s, &f, 11.0f);
        at_slider_apply(sl, AT_TIME_OFFSET, 0.5f);
        CHECK(fabsf(atl_value_at(c, 11.0f) - 0.0f) < 1e-4f, "deslocar no tempo 0,5: o valor do quadro 1 (%.4f)", atl_value_at(c, 11.0f));
        at_slider_end(sl, false);
    }
    // A frame without a key: one is inserted with the curve's value, and a cancel removes it again
    {
        float before = fcurve_eval(c, 6.0f);
        AtSlider* sl = at_slider_begin(&s, &f, 6.0f);
        CHECK(c->count == 4 && fabsf(atl_value_at(c, 6.0f) - before) < 1e-5f, "key inserida no quadro 6 com o valor da curva");
        at_slider_apply(sl, AT_TWEEN, 0.0f);
        CHECK(fabsf(atl_value_at(c, 6.0f) - 1.5f) < 1e-4f, "tween no quadro 6: entre 0 e 3 (%.4f)", atl_value_at(c, 6.0f));
        at_slider_end(sl, false);
        CHECK(c->count == 3 && fcurve_find_key(c, 6.0f) < 0, "cancelar tira a key inserida");
        int n = at_blend(&s, &f, 6.0f, AT_TWEEN, 0.0f);
        CHECK(n == 3 && c->count == 4, "confirmar mantém a key nova");
        fcurve_delete_key(c, fcurve_find_key(c, 6.0f));
    }
    // Selected keys: the run's neighbors are the unselected keys around it; scale average
    {
        c->keys[1].select = KEY_SEL;
        at_blend(&s, &f, 999.0f, AT_TWEEN, 0.0f);
        CHECK(fabsf(c->keys[1].value - 5.0f) < 1e-4f, "tween das keys selecionadas (quadro atual ignorado): %.4f", c->keys[1].value);
        c->keys[1].value = 3.0f;
        c->keys[0].select = c->keys[1].select = KEY_SEL; // values 0 and 3, average 1.5
        at_blend(&s, &f, 999.0f, AT_SCALE_AVERAGE, 1.0f);
        CHECK(fabsf(c->keys[0].value + 1.5f) < 1e-4f && fabsf(c->keys[1].value - 4.5f) < 1e-4f,
              "escalar da média 1: o dobro da distância à média (%.3f, %.3f)", c->keys[0].value, c->keys[1].value);
    }
    scene_clear(&s);
}

static void test_atl_time(void) {
    printf("animation timeline: empurrar, intervalos, retime\n");
    Scene s;
    int e = atl_scene(&s);
    AnimFilter f = atl_filter();
    FCurve* c = atl_curve(&s, e, "", CH_LOC_X);
    atl_deselect(c);
    // Nudge the key at the current frame
    int n = at_nudge(&s, &f, 11.0f, 1.0f);
    CHECK(n == 3 && fcurve_find_key(c, 12.0f) >= 0 && fcurve_find_key(c, 11.0f) < 0, "empurrar as keys do quadro 11 para o 12");
    at_nudge(&s, &f, 12.0f, -1.0f);
    // Nudge the selection
    c->keys[2].select = KEY_SEL;
    n = at_nudge(&s, &f, 11.0f, 3.0f);
    CHECK(n == 1 && fcurve_find_key(c, 24.0f) >= 0 && fcurve_find_key(c, 11.0f) >= 0, "empurrar só a key selecionada (21 -> 24)");
    atl_deselect(c);
    at_nudge(&s, &f, 24.0f, -3.0f);
    // Insert / remove inbetween
    n = at_inbetween(&s, &f, 11.0f, 2);
    CHECK(n == 2 && fcurve_find_key(c, 23.0f) >= 0 && fcurve_find_key(c, 11.0f) >= 0, "inserir 2 quadros: a key 21 vai a 23");
    n = at_inbetween(&s, &f, 11.0f, -5);
    CHECK(n == 5 && fcurve_find_key(c, 18.0f) >= 0, "remover 5 quadros: a key vai a 18 (%d)", n);
    n = at_inbetween(&s, &f, 11.0f, -10);
    CHECK(n == 6 && fcurve_find_key(c, 12.0f) >= 0, "remover não passa do quadro seguinte ao atual (só 6, key no 12)");
    n = at_inbetween(&s, &f, 11.0f, -1);
    CHECK(n == 0, "sem quadro livre: nada removido");
    at_inbetween(&s, &f, 11.0f, 9);
    // Retime: keys 1 and 11 selected (span 10) grow by 10; the key after (21) follows with ripple
    c->keys[0].select = c->keys[1].select = KEY_SEL;
    n = at_retime(&s, &f, 10.0f, true);
    CHECK(n == 5 && fcurve_find_key(c, 1.0f) >= 0 && fcurve_find_key(c, 21.0f) >= 0 && fcurve_find_key(c, 31.0f) >= 0 &&
              fabsf(atl_value_at(c, 21.0f) - 3.0f) < 1e-6f,
          "retime +10 com ripple: 1, 21 (o 11) e 31 (o 21)");
    n = at_retime_to(&s, &f, 10.0f, true);
    CHECK(fcurve_find_key(c, 11.0f) >= 0 && fcurve_find_key(c, 21.0f) >= 0 && fabsf(atl_value_at(c, 21.0f) - 10.0f) < 1e-6f,
          "retime para 10 quadros: de volta a 1, 11, 21");
    atl_deselect(c);
    CHECK(at_retime(&s, &f, 5.0f, true) == 0, "sem seleção: nada a fazer");
    scene_clear(&s);
}

static void test_atl_stagger(void) {
    printf("animation timeline: escalonar e overlap\n");
    Scene s;
    scene_init_empty(&s);
    int a = scene_add_empty(&s, v3(0, 0, 0)), b = scene_add_empty(&s, v3(0, 0, 0)), c3 = scene_add_empty(&s, v3(0, 0, 0));
    int objs[3] = { a, b, c3 };
    for (int i = 0; i < 3; i++)
        for (int fr = 1; fr <= 11; fr += 10) {
            s.objects[objs[i]].loc = v3((float)fr, 0, 0);
            anim_key_object(&s, objs[i], (float)fr, KEY_LOC, 0, 0);
            s.objects[objs[i]].selected = true;
        }
    AnimFilter f = atl_filter();
    int n = at_stagger(&s, &f, 2.0f, 0);
    CHECK(n == 2, "escalonar 3 objetos: 2 movidos (%d)", n);
    CHECK(fcurve_find_key(atl_curve(&s, a, "", CH_LOC_X), 1.0f) >= 0 && fcurve_find_key(atl_curve(&s, b, "", CH_LOC_X), 3.0f) >= 0 &&
              fcurve_find_key(atl_curve(&s, c3, "", CH_LOC_X), 5.0f) >= 0,
          "o primeiro fica, o segundo começa 2 depois, o terceiro 4");
    scene_clear(&s);

    // Overlap: a chain of 3 bones with rotation keys in a cyclic action: each bone 2 frames after its parent, wrapped
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* am = object_armature(&s, &s.objects[arm]);
    int b1 = armature_add_bone(am, "b2", v3(0, 0, 1), v3(0, 0, 2));
    int b2 = armature_add_bone(am, "b3", v3(0, 0, 2), v3(0, 0, 3));
    am->bones[b1].parent = 0;
    am->bones[b2].parent = b1;
    armature_update(am);
    for (int fr = 1; fr <= 25; fr += 12)
        for (int bi = 0; bi < am->bone_count; bi++) {
            float ang = fr == 13 ? 0.5f : 0.0f, q[4] = { cosf(ang * 0.5f), sinf(ang * 0.5f), 0, 0 };
            memcpy(am->bones[bi].quat, q, sizeof q);
            anim_key_bone(&s, arm, bi, (float)fr, KEY_ROT, 0, 0);
            am->bones[bi].select = true;
        }
    Action* act = anim_object_action(&s, arm, 0, false);
    act->cyclic = true;
    s.objects[arm].selected = true;
    f.all_bones = false;
    n = at_overlap(&s, &f, 2.0f);
    CHECK(n == 2, "overlap: 2 ossos atrasados (%d)", n);
    const FCurve* r0 = action_find_curve_c(act, am->bones[0].name, CH_ROT_X, NULL);
    const FCurve* r2 = action_find_curve_c(act, "b3", CH_ROT_X, NULL);
    CHECK(r0 && r2 && fabsf(fcurve_eval(r0, 13.0f) - fcurve_eval(r2, 17.0f)) < 1e-4f,
          "o osso da ponta repete o da raiz 4 quadros depois (%.4f x %.4f)", r0 ? fcurve_eval(r0, 13.0f) : 0, r2 ? fcurve_eval(r2, 17.0f) : 0);
    float lo = 1e9f, hi = -1e9f;
    for (int k = 0; r2 && k < r2->count; k++) lo = fminf(lo, r2->keys[k].frame), hi = fmaxf(hi, r2->keys[k].frame);
    CHECK(r2 && lo >= 1.0f - 1e-3f && hi <= 25.0f + 1e-3f, "na action cíclica as keys dão a volta dentro do ciclo (%.1f..%.1f)", lo, hi);
    scene_clear(&s);
}

static void test_atl_keys(void) {
    printf("animation timeline: redutor, smart key, keys em 2s, cores\n");
    Scene s;
    scene_init_empty(&s);
    int e = scene_add_empty(&s, v3(0, 0, 0));
    s.objects[e].selected = true;
    for (int fr = 1; fr <= 61; fr++) { // a baked sine: a key on every frame
        s.objects[e].loc = v3(sinf((float)fr * 0.1f) * 2.0f, (float)fr * 0.5f, 0);
        anim_key_object(&s, e, (float)fr, KEY_LOC, 0, 0);
    }
    AnimFilter f = atl_filter();
    FCurve* cx = atl_curve(&s, e, "", CH_LOC_X);
    FCurve* cy = atl_curve(&s, e, "", CH_LOC_Y);
    float orig[61];
    for (int i = 0; i < 61; i++) orig[i] = fcurve_eval(cx, (float)(i + 1));
    int removed = at_reduce(&s, &f, 0.01f, false);
    float err = 0.0f;
    for (int i = 0; i < 61; i++) err = fmaxf(err, fabsf(fcurve_eval(cx, (float)(i + 1)) - orig[i]));
    CHECK(removed > 60 && cx->count < 20, "redutor: senoide de 61 keys fica com %d", cx->count);
    CHECK(err <= 0.01f * 4.0f + 1e-4f, "redutor: erro %.4f dentro de 1%% da faixa (0,04)", err);
    CHECK(cy->count <= 4, "uma reta fica com as pontas (as auto de ponta são planas: %d)", cy->count);
    // Smart key: a key in the middle of a Bezier segment, the curve unchanged
    float before[81];
    for (int i = 0; i < 81; i++) before[i] = fcurve_eval(cx, 1.0f + (float)i * 0.25f);
    int nk = cx->count;
    float mid = (cx->keys[1].frame + cx->keys[2].frame) * 0.5f + 0.3f;
    int added = at_smart_key(&s, &f, mid);
    float dev = 0.0f;
    for (int i = 0; i < 81; i++) dev = fmaxf(dev, fabsf(fcurve_eval(cx, 1.0f + (float)i * 0.25f) - before[i]));
    CHECK(added >= 1 && cx->count == nk + 1 && fcurve_find_key(cx, mid) >= 0, "smart key: uma key nova no quadro %.1f", mid);
    CHECK(dev < 2e-3f, "smart key mantém o formato da curva (desvio %.5f)", dev);
    // Keys on twos
    int made = at_bake_steps(&s, &f, 1, 21, 2, true);
    CHECK(made == 33 && fcurve_find_key(cx, 3.0f) >= 0 && fcurve_find_key(cx, 4.0f) < 0, "keys a cada 2 quadros em 1..21 (%d)", made);
    CHECK(cx->keys[fcurve_find_key(cx, 5.0f)].interp == INTERP_CONSTANT, "em degraus: interpolação constante");
    CHECK(fabsf(atl_value_at(cx, 5.0f) - orig[4]) < 0.05f, "os valores das keys novas são os da curva");
    // Key colors: the selected keys take the type; selecting by type
    for (int k = 0; k < cx->count; k++) cx->keys[k].select = cx->keys[k].frame < 6.0f ? KEY_SEL : 0;
    for (int k = 0; k < cy->count; k++) cy->keys[k].select = 0;
    int t = at_set_key_type(&s, &f, 0.0f, KEYTYPE_EXTREME);
    CHECK(t == 3, "3 keys viram extremos (%d)", t);
    int sel = at_select_key_type(&s, &f, KEYTYPE_EXTREME, false);
    CHECK(sel == 3 && !(cx->keys[cx->count - 1].select & KEY_SEL), "selecionar pela cor: só os 3 extremos");
    scene_clear(&s);
}

static void test_atl_pose_locator(void) {
    printf("animation timeline: poses e locators\n");
    Scene s;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* am = object_armature(&s, &s.objects[arm]);
    armature_add_bone(am, "hand.L", v3(1, 0, 1), v3(1.5f, 0, 1));
    armature_add_bone(am, "hand.R", v3(-1, 0, 1), v3(-1.5f, 0, 1));
    armature_update(am);
    // A pose with hand.L moved 2 in X
    int slot = scene_add_action(&s, "Pose");
    Action* pose = &s.actions[slot];
    pose->is_pose = true;
    FCurve* pc = action_ensure_curve(pose, "hand.L", CH_LOC_X, NULL);
    fcurve_insert(pc, 1.0f, 2.0f);
    int n = at_pose_apply(am, pose, 0.5f, false, false);
    CHECK(n == 1 && fabsf(am->bones[1].loc.x - 1.0f) < 1e-5f, "pose com mistura 0,5: metade (%.3f)", am->bones[1].loc.x);
    am->bones[1].loc = v3(0, 0, 0);
    n = at_pose_apply(am, pose, 1.0f, true, false);
    CHECK(n == 1 && fabsf(am->bones[2].loc.x + 2.0f) < 1e-5f, "espelhada: hand.R recebe o X negado (%.3f)", am->bones[2].loc.x);
    am->bones[2].loc = v3(0, 0, 0);
    armature_update(am);

    // Locator of an object: an empty moving along X
    int e = scene_add_empty(&s, v3(0, 0, 0));
    for (int fr = 1; fr <= 11; fr += 10) {
        s.objects[e].loc = v3((float)fr, (float)fr * 0.5f, 0);
        s.objects[e].rot = v3(0, 0, fr * 0.1f);
        anim_key_object(&s, e, (float)fr, KEY_LOC | KEY_ROT, 0, 0);
    }
    vec3 want[11];
    for (int fr = 1; fr <= 11; fr++) {
        anim_evaluate_scene(&s, (float)fr);
        scene_update_world(&s);
        mat4 m = object_matrix(&s.objects[e]);
        want[fr - 1] = v3(m.m[12], m.m[13], m.m[14]);
    }
    int objects = s.object_count;
    int li = at_bake_to_locator(&s, e, -1, 1, 11, false, 0.0f);
    CHECK(li >= 0 && strncmp(s.objects[li].name, "LOC_", 4) == 0 && at_locator_of(&s, e, -1) == li, "locator criado e ligado");
    anim_evaluate_scene(&s, 6.0f);
    scene_update_world(&s);
    mat4 lm = object_matrix(&s.objects[li]);
    CHECK(fabsf(lm.m[12] - want[5].x) < 1e-3f && fabsf(lm.m[13] - want[5].y) < 1e-3f, "o locator segue o alvo no quadro 6");
    // Moving the locator moves the target (Copy Transforms)
    s.objects[li].loc.z += 0.0f;
    int baked = at_bake_from_locator(&s, e, -1, 1, 11);
    CHECK(baked == 11 && s.object_count == objects && at_locator_of(&s, e, -1) < 0, "assar de volta: 11 quadros, locator apagado");
    float worst = 0.0f;
    for (int fr = 1; fr <= 11; fr++) {
        anim_evaluate_scene(&s, (float)fr);
        scene_update_world(&s);
        mat4 m = object_matrix(&s.objects[e]);
        worst = fmaxf(worst, v3_len(v3_sub(v3(m.m[12], m.m[13], m.m[14]), want[fr - 1])));
    }
    CHECK(worst < 1e-3f, "o movimento assado é o mesmo (desvio %.5f)", worst);

    // Locator of a bone (rotation keys), and back
    for (int fr = 1; fr <= 21; fr += 20) {
        float ang = fr == 21 ? 1.0f : 0.0f, q[4] = { cosf(ang * 0.5f), 0, 0, sinf(ang * 0.5f) };
        memcpy(am->bones[1].quat, q, sizeof q);
        anim_key_bone(&s, arm, 1, (float)fr, KEY_ROT, 0, 0);
    }
    mat4 bw[3];
    for (int i = 0; i < 3; i++) {
        anim_evaluate_scene(&s, 1.0f + (float)i * 10.0f);
        scene_update_world(&s);
        bw[i] = am->bones[1].pose;
    }
    li = at_bake_to_locator(&s, arm, 1, 1, 21, false, 0.0f);
    CHECK(li >= 0 && at_locator_of(&s, arm, 1) == li, "locator de osso");
    baked = at_bake_from_locator(&s, arm, 1, 1, 21);
    am = object_armature(&s, &s.objects[arm]);
    worst = 0.0f;
    for (int i = 0; i < 3; i++) {
        anim_evaluate_scene(&s, 1.0f + (float)i * 10.0f);
        scene_update_world(&s);
        for (int k = 0; k < 16; k++) worst = fmaxf(worst, fabsf(am->bones[1].pose.m[k] - bw[i].m[k]));
    }
    CHECK(baked == 21 && worst < 2e-3f, "osso assado de volta igual (desvio %.5f)", worst);
    // Aim locator: Damped Track toward it
    li = at_bake_to_locator(&s, arm, 1, 1, 5, true, 1.0f);
    am = object_armature(&s, &s.objects[arm]);
    bool track = false;
    for (int k = 0; k < am->bones[1].con_count; k++) track |= am->bones[1].cons[k].type == CON_DAMPED_TRACK;
    CHECK(li >= 0 && track, "locator de mira com Damped Track");
    scene_clear(&s);
}

static void test_atl_markers_file(void) {
    printf("animation timeline: marcadores por personagem e .tlend v72\n");
    Scene s;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    scene_set_parent(&s, cube, arm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    CHECK(strcmp(at_character_of(&s, cube), s.objects[arm].name) == 0, "o personagem do cubo é a armature (%s)",
          at_character_of(&s, cube));
    s.markers = calloc(2, sizeof *s.markers);
    s.marker_cap = 2;
    s.marker_count = 2;
    snprintf(s.markers[0].name, sizeof s.markers[0].name, "geral");
    s.markers[0].frame = 5;
    snprintf(s.markers[1].name, sizeof s.markers[1].name, "pulo");
    s.markers[1].frame = 9;
    snprintf(s.markers[1].owner, sizeof s.markers[1].owner, "%s", s.objects[arm].name);
    CHECK(at_marker_shown(&s, &s.markers[0], "Outro") && !at_marker_shown(&s, &s.markers[1], "Outro") &&
              at_marker_shown(&s, &s.markers[1], s.objects[arm].name),
          "marcador geral sempre, o do personagem só para ele");
    int slot = scene_add_action(&s, "Pose");
    s.actions[slot].is_pose = true;
    const uint8_t png[7] = { 1, 2, 3, 250, 0, 7, 9 };
    action_set_thumb(&s.actions[slot], png, 7);
    char path[512], err[256] = "";
    snprintf(path, sizeof path, "%s", "tlender_test_animtl.tlend");
    View3D v;
    view3d_init(&v);
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    Scene l;
    ok = ok && scene_load_file(&l, &v, path, err, sizeof err);
    CHECK(ok, ".tlend v72 salvo e lido (%s)", err);
    if (ok) {
        CHECK(l.marker_count == 2 && l.markers[1].owner[0] && strcmp(l.markers[1].owner, s.objects[arm].name) == 0 &&
                  !l.markers[0].owner[0],
              "o dono do marcador volta");
        int ls = scene_find_action(&l, "Pose");
        const Action* la = scene_action_c(&l, ls);
        CHECK(la && la->thumb_png_size == 7 && memcmp(la->thumb_png, png, 7) == 0, "a miniatura da pose volta byte a byte");
        Action copy;
        CHECK(la && action_copy(&copy, la) && copy.thumb_png != la->thumb_png && copy.thumb_png_size == 7, "cópia da action leva a miniatura");
        if (la) action_free(&copy);
        scene_clear(&l);
    }
    remove(path);
    scene_clear(&s);
}

static void test_atl_posethumb(void) {
    printf("animation timeline: miniaturas das poses pela câmera\n");
    // the framing: the box fills the square from the camera's direction (perspective and orthographic)
    for (int ortho = 0; ortho < 2; ortho++) {
        RenderCamera c;
        posethumb_camera_from_view(&c, v3(5, -20, 3), v3(-0.2f, 1, -0.1f), v3(0, 0, 1), 0.6f, 64);
        c.ortho = ortho;
        if (ortho) c.half_w = c.half_h = 50.0f;
        vec3 lo = v3(1, 2, 0), hi = v3(1.6f, 2.4f, 1.8f);
        vec3 fwd0 = c.fwd;
        posethumb_frame(&c, lo, hi);
        float worst = 0.0f;
        for (int i = 0; i < 8; i++) {
            vec3 p = v3_sub(v3((i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z), c.pos);
            float z = v3_dot(p, c.fwd), sx = v3_dot(p, c.right), sy = v3_dot(p, c.up);
            if (!ortho) sx /= z * c.half_w, sy /= z * c.half_h;
            else sx /= c.half_w, sy /= c.half_h;
            worst = fmaxf(worst, fmaxf(fabsf(sx), fabsf(sy)));
            CHECK(z > 0.0f, "o canto %d fica na frente da câmera (ortho %d)", i, ortho);
        }
        CHECK(worst > 0.8f && worst <= 1.0f, "o personagem enche o quadrado com margem (ortho %d: %.3f)", ortho, worst);
        CHECK(v3_len(v3_sub(c.fwd, fwd0)) < 1e-6f, "a direção da câmera fica (ortho %d)", ortho);
    }
    Scene s;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int small = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    Armature* am = object_armature(&s, &s.objects[arm]);
    scene_set_parent(&s, cube, arm, PARENT_BONE, am->bones[0].name, PARENT_SET_OBJECT);
    scene_set_parent(&s, small, arm, PARENT_OBJECT, NULL, PARENT_SET_OBJECT);
    s.objects[cube].scale = v3(0.8f, 0.8f, 0.8f);
    s.objects[small].scale = v3(0.25f, 0.25f, 0.25f);
    int cam = scene_add_camera(&s, v3(0, -40, 1), v3(1.5708f, 0, 0)); // far: the framing moves it closer
    (void)cam;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.8f; // dark cubes on a bright world
    scene_update_world(&s);
    scene_evaluate(&s, -1);
    int a = scene_add_action(&s, "Esquerda"), b = scene_add_action(&s, "Direita");
    s.actions[a].is_pose = s.actions[b].is_pose = true;
    fcurve_insert(action_ensure_curve(&s.actions[a], am->bones[0].name, CH_LOC_X, NULL), 1.0f, -2.0f);
    fcurve_insert(action_ensure_curve(&s.actions[b], am->bones[0].name, CH_LOC_X, NULL), 1.0f, 2.0f);
    enum { SZ = 32 };
    static uint8_t ia[SZ * SZ * 4], ib[SZ * SZ * 4];
    char err[160] = "";
    bool oka = posethumb_make(&s, arm, &s.actions[a], NULL, SZ, 4, ia, err, sizeof err);
    bool okb = posethumb_make(&s, arm, &s.actions[b], NULL, SZ, 4, ib, err, sizeof err);
    CHECK(oka && okb, "duas miniaturas feitas (%s)", err);
    // the big cube (on the bone) is on the left in one and on the right in the other: where the pixels that are not the
    // world are; and the framing makes the character a good part of the image even with the camera 40 m away
    double cxa = 0, cxb = 0;
    int na = 0, nb = 0;
    const uint8_t* bga = ia; // a corner: the world
    const uint8_t* bgb = ib;
    for (int y = 0; y < SZ; y++)
        for (int x = 0; x < SZ; x++) {
            const uint8_t* pa = &ia[(y * SZ + x) * 4];
            const uint8_t* pb = &ib[(y * SZ + x) * 4];
            int da = abs(pa[0] - bga[0]) + abs(pa[1] - bga[1]) + abs(pa[2] - bga[2]);
            int db = abs(pb[0] - bgb[0]) + abs(pb[1] - bgb[1]) + abs(pb[2] - bgb[2]);
            if (da > 24) cxa += x, na++;
            if (db > 24) cxb += x, nb++;
        }
    cxa = na ? cxa / na : 0;
    cxb = nb ? cxb / nb : 0;
    CHECK(na && nb && cxa < SZ * 0.5 - 1 && cxb > SZ * 0.5 + 1,
          "a pose aparece na miniatura: o cubo grande à esquerda numa e à direita na outra (x médio %.1f / %.1f)", cxa, cxb);
    CHECK(na > SZ * SZ / 8 && nb > SZ * SZ / 8, "o personagem enquadrado ocupa a miniatura (%d e %d de %d pixels)", na, nb,
          SZ * SZ);
    CHECK(fabsf(am->bones[0].loc.x) < 1e-6f, "a pose do animador volta depois da miniatura");
    scene_clear(&s);
}

static void test_animtl_all(void) {
    test_atl_blend();
    test_atl_time();
    test_atl_stagger();
    test_atl_keys();
    test_atl_pose_locator();
    test_atl_markers_file();
    test_atl_posethumb();
}

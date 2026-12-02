// Animation tests (included by test_core.c; `tlender_tests anim` runs only these): F-curves (Blender's handles,
// Penner easings, extrapolation and cycles, curve tools), Maya-like animation layers, the AnimGraph (clips, blends,
// state machines, blend spaces, IK, springs, mirror, live preview), bone constraints and the pose tools.
#include "action.h"
#include "animgraph.h"

static bool nearf(float a, float b, float eps) { return fabsf(a - b) <= eps; }

static FCurve make_curve(int channel) {
    FCurve c;
    fcurve_init(&c, "", channel, NULL);
    return c;
}

static void set_interp_all(FCurve* c, int interp) {
    for (int k = 0; k < c->count; k++) c->keys[k].interp = (uint8_t)interp;
}

static void test_fcurves(void) {
    printf("animação: F-curves (alças, easing, ciclos, ferramentas)\n");
    FCurve c = make_curve(CH_LOC_X);
    fcurve_insert(&c, 1, 0);
    fcurve_insert(&c, 11, 10);
    set_interp_all(&c, INTERP_LINEAR);
    CHECK(nearf(fcurve_eval(&c, 6), 5.0f, 1e-5f), "linear no meio");
    // Vector handles make a Bezier segment a straight line.
    c.keys[0].interp = INTERP_BEZIER;
    c.keys[0].hl = c.keys[0].hr = c.keys[1].hl = c.keys[1].hr = HANDLE_VECTOR;
    fcurve_handles_recalc(&c);
    CHECK(nearf(fcurve_eval(&c, 3), 2.0f, 1e-3f) && nearf(fcurve_eval(&c, 8.5f), 7.5f, 1e-3f), "alças vetor = reta (%.4f)",
          fcurve_eval(&c, 3));
    // Penner easings start at the first value and end at the second, in every mode.
    bool ends = true;
    for (int i = INTERP_SINE; i < INTERP_COUNT; i++)
        for (int e = 0; e < EASE_COUNT; e++) {
            float a = anim_ease(i, e, 0.0f, 2.0f, 8.0f, 10.0f, 1.70158f, 0.8f, 4.1f);
            float b = anim_ease(i, e, 10.0f, 2.0f, 8.0f, 10.0f, 1.70158f, 0.8f, 4.1f);
            if (!nearf(a, 2.0f, 2e-3f) || !nearf(b, 10.0f, 2e-3f)) {
                ends = false;
                printf("    easing %d/%d: %.4f .. %.4f\n", i, e, a, b);
            }
        }
    CHECK(ends, "easings começam e terminam nos valores das keys");
    float peak = 0.0f;
    for (float t = 0; t <= 10.0f; t += 0.1f) peak = fmaxf(peak, anim_ease(INTERP_BACK, EASE_OUT, t, 0, 10, 10, 1.70158f, 0, 0));
    CHECK(peak > 10.5f, "Back (saída) passa do alvo: %.3f", peak);
    float bounce_mid = anim_ease(INTERP_BOUNCE, EASE_AUTO, 9.0f, 0, 10, 10, 0, 0, 0);
    CHECK(bounce_mid > 9.0f && bounce_mid <= 10.0f, "Bounce automático = saída (%.3f)", bounce_mid);

    // Extrapolation
    FCurve l = make_curve(CH_LOC_X);
    fcurve_insert(&l, 1, 0);
    fcurve_insert(&l, 11, 10);
    set_interp_all(&l, INTERP_LINEAR);
    l.pre = l.post = EXTRAP_LINEAR;
    fcurve_handles_recalc(&l);
    CHECK(nearf(fcurve_eval(&l, 21), 20.0f, 1e-4f) && nearf(fcurve_eval(&l, -9), -10.0f, 1e-4f), "extrapolação linear");
    l.post = EXTRAP_CYCLE;
    CHECK(nearf(fcurve_eval(&l, 16), 5.0f, 1e-4f) && nearf(fcurve_eval(&l, 13), 2.0f, 1e-4f), "ciclo");
    l.post = EXTRAP_CYCLE_OFFSET;
    CHECK(nearf(fcurve_eval(&l, 16), 15.0f, 1e-4f), "ciclo com deslocamento (%.3f)", fcurve_eval(&l, 16));
    l.post = EXTRAP_PINGPONG;
    CHECK(nearf(fcurve_eval(&l, 13), 8.0f, 1e-4f), "ping-pong (%.3f)", fcurve_eval(&l, 13));
    // A cycle with offset is smooth across the seam (cycle-aware auto handles).
    FCurve r = make_curve(CH_LOC_X);
    fcurve_insert(&r, 1, 0);
    fcurve_insert(&r, 11, 5);
    fcurve_insert(&r, 21, 10);
    r.pre = r.post = EXTRAP_CYCLE_OFFSET;
    fcurve_handles_recalc(&r);
    float s_left = (fcurve_eval(&r, 21) - fcurve_eval(&r, 20.9f)) / 0.1f, s_right = (fcurve_eval(&r, 21.1f) - fcurve_eval(&r, 21)) / 0.1f;
    CHECK(fabsf(s_left - s_right) < 0.03f && s_left > 0.3f, "ciclo suave na emenda (%.3f / %.3f)", s_left, s_right);

    // Curve tools
    FCurve e = make_curve(CH_ROT_X);
    fcurve_insert(&e, 1, 0.0f);
    fcurve_insert(&e, 2, 6.0f);
    CHECK(fcurve_euler_filter(&e) == 1 && nearf(e.keys[1].value, 6.0f - 2.0f * 3.14159265f, 1e-4f), "filtro de Euler");
    FCurve cl = make_curve(CH_LOC_X);
    fcurve_insert(&cl, 1, 0);
    fcurve_insert(&cl, 6, 5);
    fcurve_insert(&cl, 11, 10);
    set_interp_all(&cl, INTERP_LINEAR);
    CHECK(fcurve_clean(&cl, 0.001f, false) == 1 && cl.count == 2, "limpar remove a key redundante");
    FCurve tw = make_curve(CH_LOC_X);
    fcurve_insert(&tw, 1, 0);
    fcurve_insert(&tw, 6, 3);
    fcurve_insert(&tw, 11, 10);
    tw.keys[1].select = KEY_SEL;
    fcurve_tween_selected(&tw, 0.5f);
    CHECK(nearf(tw.keys[1].value, 5.0f, 1e-5f), "tween 0,5 entre os vizinhos");
    FCurve dec = make_curve(CH_LOC_X);
    for (int f = 1; f <= 41; f++) fcurve_insert(&dec, (float)f, sinf((float)f * 0.3f));
    fcurve_select_all(&dec, true);
    int removed = fcurve_decimate(&dec, 0.25f);
    CHECK(removed == 29 && dec.count == 12, "dizimar a 25%% (%d removidas, %d ficam)", removed, dec.count);
    FCurve nz = make_curve(CH_LOC_X);
    fcurve_insert(&nz, 1, 0);
    nz.noise_strength = 2.0f;
    nz.noise_scale = 3.0f;
    bool bounded = true, varies = false;
    for (int f = 1; f < 100; f++) {
        float v = fcurve_eval(&nz, (float)f);
        bounded &= fabsf(v) <= 2.0f && v == fcurve_eval(&nz, (float)f);
        varies |= fabsf(v) > 0.05f;
    }
    CHECK(bounded && varies, "ruído limitado, determinístico e não nulo");
    fcurve_free(&c);
    fcurve_free(&l);
    fcurve_free(&r);
    fcurve_free(&e);
    fcurve_free(&cl);
    fcurve_free(&tw);
    fcurve_free(&dec);
    fcurve_free(&nz);
}

static float obj_x(Scene* s, int o, float f) {
    anim_evaluate_object(s, o, f);
    return s->objects[o].loc.x;
}

static void test_anim_layers(void) {
    printf("animação: camadas (aditiva, override, peso, solo, mesclar, extrair)\n");
    static Scene s;
    scene_init_default(&s);
    Object* o = &s.objects[0];
    o->loc.x = 0;
    anim_key_object(&s, 0, 1, KEY_LOC, 0, 0);
    o->loc.x = 10;
    anim_key_object(&s, 0, 11, KEY_LOC, 0, 0);
    set_interp_all(action_find_curve(anim_object_action(&s, 0, 0, false), "", CH_LOC_X, NULL), INTERP_LINEAR);
    CHECK(nearf(obj_x(&s, 0, 6), 5.0f, 1e-5f), "base no meio = 5");
    int L1 = anim_layer_add(&s, "Offset", LAYER_ADDITIVE);
    CHECK(L1 == 1 && s.layer_active == 1, "nova camada ativa");
    obj_x(&s, 0, 6);
    o->loc.x = 7.0f;
    CHECK(anim_key_object(&s, 0, 6, KEY_LOC, L1, 0) == 3, "key na camada aditiva");
    const FCurve* l1x = action_find_curve(anim_object_action(&s, 0, L1, false), "", CH_LOC_X, NULL);
    CHECK(l1x && nearf(l1x->keys[0].value, 2.0f, 1e-5f), "a camada guarda o deslocamento (2)");
    CHECK(nearf(obj_x(&s, 0, 6), 7.0f, 1e-5f) && nearf(obj_x(&s, 0, 1), 2.0f, 1e-5f), "resultado = base + deslocamento");
    s.layers[L1].weight = 0.5f;
    CHECK(nearf(obj_x(&s, 0, 6), 6.0f, 1e-5f), "peso 0,5 = metade do deslocamento");
    s.layers[L1].weight = 1.0f;
    s.layers[L1].mute = true;
    CHECK(nearf(obj_x(&s, 0, 6), 5.0f, 1e-5f), "silenciada não conta");
    s.layers[L1].mute = false;
    int L2 = anim_layer_add(&s, "Override", LAYER_OVERRIDE);
    o->loc.x = 100.0f;
    anim_key_object(&s, 0, 6, KEY_LOC, L2, 0);
    CHECK(nearf(obj_x(&s, 0, 6), 100.0f, 1e-4f), "override substitui");
    s.layers[L2].weight = 0.25f;
    CHECK(nearf(obj_x(&s, 0, 6), 7.0f + 93.0f * 0.25f, 1e-4f), "override com peso mistura com as de baixo (%.3f)", o->loc.x);
    s.layers[L2].mode = LAYER_OVERRIDE_REST;
    CHECK(nearf(obj_x(&s, 0, 6), 25.0f, 1e-4f), "override do repouso mistura com 0 (%.3f)", o->loc.x);
    s.layers[L2].mode = LAYER_OVERRIDE;
    s.layers[L2].weight = 1.0f;
    s.layers[L1].solo = true;
    CHECK(nearf(obj_x(&s, 0, 6), 7.0f, 1e-4f), "solo isola a camada (com a base)");
    s.layers[L1].solo = false;
    anim_layer_remove(&s, L2);
    CHECK(s.layer_count == 2 && nearf(obj_x(&s, 0, 6), 7.0f, 1e-4f), "excluir camada");
    // Keying the base under an additive layer: solved so the result is the pose.
    obj_x(&s, 0, 11);
    o->loc.x = 20.0f;
    anim_key_object(&s, 0, 11, KEY_LOC, 0, 0);
    CHECK(nearf(obj_x(&s, 0, 11), 20.0f, 1e-4f), "key na base com camada em cima (%.3f)", o->loc.x);
    s.layers[L1].lock = true;
    CHECK(anim_key_object(&s, 0, 6, KEY_LOC, L1, 0) == -1, "camada travada recusa keys");
    s.layers[L1].lock = false;
    // Keyed weight
    fcurve_insert(&s.layers[L1].weight_curve, 1, 0.0f);
    fcurve_insert(&s.layers[L1].weight_curve, 11, 1.0f);
    set_interp_all(&s.layers[L1].weight_curve, INTERP_LINEAR);
    CHECK(nearf(obj_x(&s, 0, 6), 9.0f + 1.0f, 1e-4f), "peso animado (%.3f)", o->loc.x);
    fcurve_free(&s.layers[L1].weight_curve);
    // Scale: an additive layer multiplies; keying solves through it.
    obj_x(&s, 0, 1);
    o->scale.x = 2.0f;
    anim_key_object(&s, 0, 1, KEY_SCALE, L1, 0);
    anim_evaluate_object(&s, 0, 1);
    CHECK(nearf(o->scale.x, 2.0f, 1e-5f), "escala na camada aditiva (multiplica)");
    o->scale.x = 6.0f;
    anim_key_object(&s, 0, 1, KEY_SCALE, 0, 0);
    const FCurve* bsx = action_find_curve(anim_object_action(&s, 0, 0, false), "", CH_SCALE_X, NULL);
    anim_evaluate_object(&s, 0, 1);
    CHECK(bsx && nearf(bsx->keys[0].value, 3.0f, 1e-4f) && nearf(o->scale.x, 6.0f, 1e-4f), "a base guarda 3 (3 x 2 = 6)");
    // Named properties go through the layers too.
    anim_key_prop(&s, 0, "", "speed", 3.0f, 1, 0);
    anim_key_prop(&s, 0, "", "speed", 5.0f, 11, 0);
    CHECK(nearf(anim_prop_value(&s, 0, "", "speed", 6, 0), 4.0f, 1e-3f), "propriedade animada");
    // File round trip of the layer stack.
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    static Scene b;
    CHECK(scene_save_file(&s, &v, "tlender_test_layers.tlend", err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, NULL, "tlender_test_layers.tlend", err, sizeof err), "abrir: %s", err);
    CHECK(b.layer_count == 2 && strcmp(b.layers[1].name, "Offset") == 0 && b.layers[1].mode == LAYER_ADDITIVE,
          "camadas preservadas");
    CHECK(nearf(obj_x(&b, 0, 6), obj_x(&s, 0, 6), 1e-5f) && nearf(obj_x(&b, 0, 11), 20.0f, 1e-4f), "mesmo resultado ao abrir");
    tl_remove_file("tlender_test_layers.tlend");
    scene_clear(&b);
    // Merge: the result stays at the keys of both layers.
    float before[3] = { obj_x(&s, 0, 1), obj_x(&s, 0, 6), obj_x(&s, 0, 11) };
    CHECK(anim_layer_merge_down(&s, L1) && s.layer_count == 1, "mesclar na base");
    CHECK(nearf(obj_x(&s, 0, 1), before[0], 1e-4f) && nearf(obj_x(&s, 0, 6), before[1], 1e-4f) &&
              nearf(obj_x(&s, 0, 11), before[2], 1e-4f),
          "mesclar mantém o resultado (%.3f %.3f %.3f)", obj_x(&s, 0, 1), obj_x(&s, 0, 6), obj_x(&s, 0, 11));
    // Extract: the selection's curves move to a new layer, same result.
    scene_select_only(&s, 0);
    int le = anim_layer_extract(&s, 0, -1);
    CHECK(le == 1 && anim_object_action(&s, 0, 0, false)->curve_count == 0, "extrair move as curvas");
    CHECK(nearf(obj_x(&s, 0, 6), before[1], 1e-4f), "extrair mantém o resultado");
    // Bone rotation on a quaternion layer: the layer's rotation, scaled by its weight.
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    int Lq = anim_layer_add(&s, "Rot", LAYER_ADDITIVE);
    s.layers[Lq].rot_mode = LAYER_ROT_QUATERNION;
    float q90[4] = { cosf(TL_PI / 4), sinf(TL_PI / 4), 0, 0 };
    memcpy(a->bones[0].quat, q90, sizeof q90);
    CHECK(anim_key_bone(&s, arm, 0, 1, KEY_ROT, Lq, 0) == 4, "key de rotação na camada quatérnio");
    quat_identity(a->bones[0].quat);
    anim_evaluate_object(&s, arm, 1);
    CHECK(nearf(a->bones[0].quat[0], q90[0], 1e-4f) && nearf(a->bones[0].quat[1], q90[1], 1e-4f), "rotação da camada");
    s.layers[Lq].weight = 0.5f;
    anim_evaluate_object(&s, arm, 1);
    float ang = 2.0f * acosf(clampf(a->bones[0].quat[0], -1, 1));
    CHECK(nearf(ang, TL_PI / 4, 1e-3f), "peso 0,5 = metade do ângulo (%.2f°)", TL_RAD2DEG(ang));
    scene_clear(&s);
}

// A small rig: Bone (root, up Z), Lower (connected above it), hand.L / hand.R on the sides.
static int rig_scene(Scene* s, Armature** out) {
    scene_init_empty(s);
    int arm = scene_add_armature(s, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[arm]);
    int lo = armature_add_bone(a, "Lower", v3(0, 0, 1), v3(0, 0, 2));
    armature_set_bone_parent(a, lo, 0, true);
    armature_add_bone(a, "hand.L", v3(1, 0, 1), v3(1.5f, 0, 1));
    armature_add_bone(a, "hand.R", v3(-1, 0, 1), v3(-1.5f, 0, 1));
    armature_update(a);
    *out = a;
    return arm;
}

static void key_curve(Action* act, const char* bone, int ch, float f0, float v0, float f1, float v1, int interp) {
    FCurve* c = action_ensure_curve(act, bone, ch, NULL);
    fcurve_insert(c, f0, v0);
    if (f1 > f0) fcurve_insert(c, f1, v1);
    set_interp_all(c, interp);
    action_touch(act);
}

static void test_animgraph(void) {
    printf("AnimGraph: clipes, mistura, máquina de estados, blend space, IK, mola, espelho\n");
    static Scene s;
    Armature* a;
    int arm = rig_scene(&s, &a);
    // Clip A turns Bone 90 degrees about X over frames 1-21; clip B lifts it 1 m; A also tilts hand.L.
    int ia = scene_add_action(&s, "A"), ib = scene_add_action(&s, "B");
    Action* A = &s.actions[ia];
    key_curve(A, "Bone", CH_ROT_W, 1, 1.0f, 21, cosf(TL_PI / 4), INTERP_LINEAR);
    key_curve(A, "Bone", CH_ROT_X, 1, 0.0f, 21, sinf(TL_PI / 4), INTERP_LINEAR);
    key_curve(A, "hand.L", CH_ROT_W, 1, 0.9539392f, 0, 0, INTERP_LINEAR);
    key_curve(A, "hand.L", CH_ROT_Y, 1, 0.3f, 0, 0, INTERP_LINEAR);
    key_curve(&s.actions[ib], "Bone", CH_LOC_Z, 1, 0.0f, 21, 1.0f, INTERP_LINEAR);
    A = &s.actions[ia];
    int gi = scene_add_graph(&s, "G");
    AnimGraph* g = scene_graph(&s, gi);
    int clip = animgraph_add_node(g, AGN_CLIP, 0, 0);
    g->nodes[clip].action = ia;
    CHECK(animgraph_link(g, clip, animgraph_output_node(g), 0), "ligar clipe na saída");
    CHECK(!animgraph_link(g, clip, clip, 0), "ligação inválida recusada");
    s.objects[arm].anim_graph = gi;
    s.objects[arm].anim_graph_on = true;
    anim_evaluate_scene(&s, 11);
    CHECK(nearf(a->bones[0].quat[0], 0.92388f, 1e-3f) && nearf(a->bones[0].quat[1], 0.38268f, 1e-3f),
          "o clipe toca no quadro 11 (w %.4f x %.4f)", a->bones[0].quat[0], a->bones[0].quat[1]);
    float w11 = a->bones[0].quat[0];
    anim_evaluate_scene(&s, 31); // loops: frame 31 is the clip's 11
    CHECK(nearf(a->bones[0].quat[0], w11, 1e-4f), "o clipe repete (%.4f)", a->bones[0].quat[0]);
    anim_evaluate_scene(&s, 5);
    float w5 = a->bones[0].quat[0];
    animgraph_runtime_reset(&s);
    for (int f = 1; f <= 5; f++) anim_evaluate_scene(&s, (float)f);
    CHECK(nearf(a->bones[0].quat[0], w5, 1e-5f), "pular para trás = tocar do início (determinístico)");
    s.objects[arm].anim_graph_on = false;
    anim_evaluate_scene(&s, 11);
    CHECK(nearf(a->bones[0].quat[0], 1.0f, 1e-6f), "desligar o grafo volta ao repouso (w %.4f)", a->bones[0].quat[0]);
    s.objects[arm].anim_graph_on = true;
    // Blend A and B half way.
    int clip_b = animgraph_add_node(g, AGN_CLIP, 0, 100);
    g->nodes[clip_b].action = ib;
    int blend = animgraph_add_node(g, AGN_BLEND, 200, 0);
    animgraph_link(g, clip, blend, 0);
    animgraph_link(g, clip_b, blend, 1);
    animgraph_link(g, blend, animgraph_output_node(g), 0);
    g->nodes[blend].in[2] = 0.5f;
    anim_evaluate_scene(&s, 11);
    float bang = 2.0f * acosf(clampf(a->bones[0].quat[0], -1, 1));
    CHECK(nearf(a->bones[0].loc.z, 0.25f, 1e-3f) && nearf(bang, TL_PI / 8, 2e-3f), "mistura 0,5 (loc %.3f, %.1f°)",
          a->bones[0].loc.z, TL_RAD2DEG(bang));

    // State machine: Idle (A) -> Move (B) when the keyed bool "go" turns on at frame 10.
    int g2i = scene_add_graph(&s, "SM");
    AnimGraph* g2 = scene_graph(&s, g2i);
    int go = animgraph_add_param(g2, "go", AGP_BOOL);
    int smn = animgraph_add_node(g2, AGN_STATE_MACHINE, 200, 0);
    int st_move = animgraph_add_state(g2, smn, "Move", 200, 60);
    int ca = animgraph_add_node(g2, AGN_CLIP, 0, 0), cb = animgraph_add_node(g2, AGN_CLIP, 0, 100);
    g2->nodes[ca].action = ia;
    g2->nodes[cb].action = ib;
    CHECK(animgraph_link(g2, ca, smn, 0) && animgraph_link(g2, cb, smn, st_move), "estados ligados às poses");
    animgraph_link(g2, smn, animgraph_output_node(g2), 0);
    AgStateMachine* m = animgraph_node_sm(g2, smn);
    int tr = animgraph_add_transition(g2, smn, 0, st_move);
    CHECK(m && tr >= 0, "transição criada");
    m->trans[tr].cond_count = 1;
    m->trans[tr].conds[0].param = go;
    m->trans[tr].conds[0].op = AGCMP_TRUE;
    m->trans[tr].duration = 0.25f;
    m->trans[tr].blend = AGB_LINEAR;
    animgraph_touch(g2);
    s.objects[arm].anim_graph = g2i;
    anim_key_prop(&s, arm, "", "go", 0.0f, 1, 0);
    anim_key_prop(&s, arm, "", "go", 1.0f, 10, 0);
    FCurve* goc = action_find_curve(anim_object_action(&s, arm, 0, false), "", CH_PROP, "go");
    set_interp_all(goc, INTERP_CONSTANT);
    AgDebug dbg;
    anim_evaluate_scene(&s, 5);
    int smi = g2->nodes[smn].ival[0];
    CHECK(animgraph_debug(&s, arm, &dbg) && dbg.state[smi] == 0, "quadro 5: Idle");
    anim_evaluate_scene(&s, 25);
    CHECK(animgraph_debug(&s, arm, &dbg) && dbg.state[smi] == st_move && dbg.from_state[smi] == -1, "quadro 25: Move");
    CHECK(nearf(a->bones[0].loc.z, 0.75f, 1e-3f), "o clipe do estado começou na transição (loc %.3f)", a->bones[0].loc.z);
    m->trans[tr].blend = AGB_INERTIAL;
    animgraph_touch(g2);
    anim_evaluate_scene(&s, 25);
    CHECK(nearf(a->bones[0].loc.z, 0.75f, 1e-3f) && nearf(a->bones[0].quat[0], 1.0f, 1e-3f),
          "inercialização termina no novo estado (loc %.3f)", a->bones[0].loc.z);
    // Live preview: parameters set by hand drive the machine in real time.
    animgraph_set_live(&s, arm, true);
    animgraph_set_param_value(&s, arm, go, 0.0f);
    animgraph_runtime_reset(&s);
    animgraph_set_live(&s, arm, true);
    animgraph_set_param_value(&s, arm, go, 0.0f);
    for (int k = 0; k < 5; k++) animgraph_live_tick(&s, arm, 1.0 / 30.0);
    CHECK(animgraph_debug(&s, arm, &dbg) && dbg.state[smi] == 0, "ao vivo: Idle");
    animgraph_set_param_value(&s, arm, go, 1.0f);
    for (int k = 0; k < 20; k++) animgraph_live_tick(&s, arm, 1.0 / 30.0);
    CHECK(animgraph_debug(&s, arm, &dbg) && dbg.state[smi] == st_move, "ao vivo: o parâmetro muda o estado");
    animgraph_set_live(&s, arm, false);

    // File round trip of the graph (state machine, transition, parameter) and the same result.
    anim_evaluate_scene(&s, 25);
    float lz = a->bones[0].loc.z;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    static Scene b;
    CHECK(scene_save_file(&s, &v, "tlender_test_graph.tlend", err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, NULL, "tlender_test_graph.tlend", err, sizeof err), "abrir: %s", err);
    AnimGraph* bg = scene_graph(&b, b.objects[arm].anim_graph);
    AgStateMachine* bm = bg ? animgraph_node_sm(bg, smn) : NULL;
    CHECK(bg && bg->node_count == g2->node_count && bg->link_count == g2->link_count && bg->param_count == 1 &&
              strcmp(bg->params[0].name, "go") == 0,
          "grafo preservado");
    CHECK(bm && bm->state_count == 2 && strcmp(bm->states[1].name, "Move") == 0 && bm->trans_count == 1 &&
              bm->trans[0].conds[0].op == AGCMP_TRUE && bm->trans[0].blend == AGB_INERTIAL,
          "máquina de estados preservada");
    Armature* ba = object_armature(&b, &b.objects[arm]);
    anim_evaluate_scene(&b, 25);
    CHECK(ba && nearf(ba->bones[0].loc.z, lz, 1e-4f), "mesma pose depois de abrir");
    tl_remove_file("tlender_test_graph.tlend");
    scene_clear(&b);

    // Blend space 1D synced by phase: x = 0.25 between A (0) and B (1).
    int g3i = scene_add_graph(&s, "BS");
    AnimGraph* g3 = scene_graph(&s, g3i);
    int sp = animgraph_add_param(g3, "speed", AGP_FLOAT);
    g3->params[sp].value = 0.25f;
    int pn = animgraph_add_node(g3, AGN_PARAM, 0, 0);
    g3->nodes[pn].ival[0] = sp;
    int bs = animgraph_add_node(g3, AGN_BLEND_SPACE_1D, 200, 0);
    g3->nodes[bs].sample_count = 2;
    g3->nodes[bs].sample_action[0] = ia;
    g3->nodes[bs].sample_action[1] = ib;
    g3->nodes[bs].sample_pos[0][0] = 0.0f;
    g3->nodes[bs].sample_pos[1][0] = 1.0f;
    animgraph_link(g3, pn, bs, 0);
    animgraph_link(g3, bs, animgraph_output_node(g3), 0);
    s.objects[arm].anim_graph = g3i;
    anim_evaluate_scene(&s, 9);
    CHECK(animgraph_debug(&s, arm, &dbg), "blend space avaliado");
    float phase = dbg.clip_phase[bs];
    CHECK(nearf(a->bones[0].loc.z, 0.25f * phase, 2e-3f) && phase > 0.3f && phase < 0.5f,
          "pesos 0,75 / 0,25 em fase (loc %.4f, fase %.3f)", a->bones[0].loc.z, phase);

    // Two-bone IK to a point.
    int g4i = scene_add_graph(&s, "IK");
    AnimGraph* g4 = scene_graph(&s, g4i);
    int rest = animgraph_add_node(g4, AGN_REST, 0, 0);
    int ik = animgraph_add_node(g4, AGN_TWO_BONE_IK, 200, 0);
    snprintf(g4->nodes[ik].bone, sizeof g4->nodes[ik].bone, "Lower");
    g4->nodes[ik].in[2] = 0.5f;
    g4->nodes[ik].in[3] = 0.0f;
    g4->nodes[ik].in[4] = 1.2f;
    animgraph_link(g4, rest, ik, 0);
    animgraph_link(g4, ik, animgraph_output_node(g4), 0);
    s.objects[arm].anim_graph = g4i;
    anim_evaluate_scene(&s, 3);
    vec3 tip = bone_pose_tail(&a->bones[1]);
    CHECK(v3_len(v3_sub(tip, v3(0.5f, 0, 1.2f))) < 2e-3f, "IK alcança o alvo (%.3f %.3f %.3f)", tip.x, tip.y, tip.z);

    // Spring: still when nothing moves, lagging when the object moves.
    int g5i = scene_add_graph(&s, "Spring");
    AnimGraph* g5 = scene_graph(&s, g5i);
    int keyed = animgraph_add_node(g5, AGN_KEYED, 0, 0);
    int spr = animgraph_add_node(g5, AGN_SPRING, 200, 0);
    snprintf(g5->nodes[spr].bone, sizeof g5->nodes[spr].bone, "Bone");
    g5->nodes[spr].ival[0] = 2;
    animgraph_link(g5, keyed, spr, 0);
    animgraph_link(g5, spr, animgraph_output_node(g5), 0);
    s.objects[arm].anim_graph = g5i;
    for (int i = 0; i < a->bone_count; i++) { // the keyed pose: rest
        quat_identity(a->bones[i].quat);
        a->bones[i].loc = v3(0, 0, 0);
    }
    anim_evaluate_scene(&s, 40);
    scene_update_world(&s);
    tip = bone_pose_tail(&a->bones[1]);
    CHECK(v3_len(v3_sub(tip, v3(0, 0, 2))) < 1e-3f, "mola parada fica na pose (%.4f)", v3_len(v3_sub(tip, v3(0, 0, 2))));
    s.objects[arm].loc.x = 1.0f;
    scene_update_world(&s);
    anim_evaluate_scene(&s, 41);
    scene_update_world(&s);
    vec3 wt = mat4_mul_point(object_matrix(&s.objects[arm]), bone_pose_tail(&a->bones[1]));
    CHECK(wt.x < 0.99f, "mola atrasa quando o objeto anda (x %.3f)", wt.x);
    s.objects[arm].loc.x = 0.0f;

    // Mirror: hand.L's tilt goes to hand.R, mirrored.
    int g6i = scene_add_graph(&s, "Mirror");
    AnimGraph* g6 = scene_graph(&s, g6i);
    int c6 = animgraph_add_node(g6, AGN_CLIP, 0, 0);
    g6->nodes[c6].action = ia;
    int mir = animgraph_add_node(g6, AGN_MIRROR, 200, 0);
    animgraph_link(g6, c6, mir, 0);
    animgraph_link(g6, mir, animgraph_output_node(g6), 0);
    s.objects[arm].anim_graph = g6i;
    anim_evaluate_scene(&s, 1);
    int hl = armature_find_bone(a, "hand.L"), hr = armature_find_bone(a, "hand.R");
    CHECK(nearf(a->bones[hr].quat[2], -0.3f, 1e-3f) && nearf(a->bones[hl].quat[2], 0.0f, 1e-4f), "espelhar troca os lados");
    // Bake: the graph's result becomes keys, the graph turns off.
    s.objects[arm].anim_graph = gi;
    g = scene_graph(&s, gi); // scene_add_graph moved the array
    g->nodes[blend].in[2] = 0.0f; // clip A alone
    int frames = anim_bake(&s, arm, 1, 5, 1, 0, false, false);
    CHECK(frames == 5 && !s.objects[arm].anim_graph_on, "assar 5 quadros desliga o grafo");
    anim_evaluate_scene(&s, 3);
    const FCurve* bw = action_find_curve(anim_object_action(&s, arm, 0, false), "Bone", CH_ROT_W, NULL);
    CHECK(bw && bw->count == 5, "keys assadas por quadro (%d)", bw ? bw->count : 0);
    float pv, nv;
    CHECK(anim_target_neighbor_keys(&s, arm, 0, 3, &pv, &nv) && pv == 2.0f && nv == 4.0f, "keys vizinhas");
    scene_clear(&s);
}

static void test_constraints(void) {
    printf("restrições de osso: IK com polo, copiar, limitar, rastrear, esticar\n");
    static Scene s;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "Upper");
    int lo = armature_add_bone(a, "Lower", v3(0, 0, 1), v3(0, 0, 2));
    armature_set_bone_parent(a, lo, 0, true);
    int cb = armature_add_bone(a, "C", v3(2, 0, 0), v3(2, 0, 1)); // before its target: the order follows dependencies
    int tg = armature_add_bone(a, "Target", v3(0.6f, 0, 1.0f), v3(0.6f, 0, 1.3f));
    armature_add_bone(a, "Pole", v3(0, -1, 1), v3(0, -1, 1.3f));
    int rb = armature_add_bone(a, "R", v3(3, 0, 0), v3(3, 0, 1));
    int db = armature_add_bone(a, "D", v3(4, 0, 0), v3(4, 0, 1));
    int sb = armature_add_bone(a, "S", v3(5, 0, 0), v3(5, 0, 1));
    Bone* lower = &a->bones[lo];
    int ci = bone_constraint_add(lower, CON_IK);
    snprintf(lower->cons[ci].target, sizeof lower->cons[ci].target, "Target");
    snprintf(lower->cons[ci].pole, sizeof lower->cons[ci].pole, "Pole");
    lower->cons[ci].ik_solver = IK_SOLVER_FABRIK; // Tlender's solver: bends a straight chain toward the pole (test_ik.c: Blender's)
    armature_update(a);
    vec3 tip = bone_pose_tail(&a->bones[lo]);
    CHECK(v3_len(v3_sub(tip, v3(0.6f, 0, 1.0f))) < 1e-3f, "IK alcança o alvo (%.3f %.3f %.3f)", tip.x, tip.y, tip.z);
    vec3 knee = bone_pose_head(&a->bones[lo]);
    CHECK(knee.y < -0.05f, "o joelho aponta para o polo (y %.3f)", knee.y);
    lower->cons[ci].influence = 0.5f;
    armature_update(a);
    float d_half = v3_len(v3_sub(bone_pose_tail(&a->bones[lo]), v3(0.6f, 0, 1.0f)));
    CHECK(d_half > 0.05f && d_half < v3_len(v3_sub(v3(0, 0, 2), v3(0.6f, 0, 1.0f))), "influência 0,5 fica no meio");
    lower->cons[ci].influence = 1.0f;
    // Copy Location, following the target in the same update (dependency order).
    int cc = bone_constraint_add(&a->bones[cb], CON_COPY_LOCATION);
    snprintf(a->bones[cb].cons[cc].target, sizeof a->bones[cb].cons[cc].target, "Target");
    a->bones[tg].loc = v3(0, 0.25f, 0); // moves the target along its own Y (armature +Z)
    armature_update(a);
    CHECK(v3_len(v3_sub(bone_pose_head(&a->bones[cb]), bone_pose_head(&a->bones[tg]))) < 1e-4f, "copiar localização segue o alvo");
    CHECK(v3_len(v3_sub(bone_pose_tail(&a->bones[lo]), bone_pose_head(&a->bones[tg]))) < 2e-3f, "a IK segue o alvo movido");
    // Limit Rotation
    float q90[4] = { cosf(TL_PI / 4), sinf(TL_PI / 4), 0, 0 };
    memcpy(a->bones[rb].quat, q90, sizeof q90);
    int lr = bone_constraint_add(&a->bones[rb], CON_LIMIT_ROTATION);
    CHECK(!a->bones[rb].cons[lr].axis[0], "Limit Rotation nasce sem limites, como no Blender");
    a->bones[rb].cons[lr].axis[0] = true;
    a->bones[rb].cons[lr].min[0] = TL_DEG2RAD(-30);
    a->bones[rb].cons[lr].max[0] = TL_DEG2RAD(30);
    armature_update(a);
    vec3 ry = v3_norm(v3_sub(bone_pose_tail(&a->bones[rb]), bone_pose_head(&a->bones[rb])));
    float rang = TL_RAD2DEG(acosf(clampf(ry.z, -1, 1)));
    CHECK(nearf(rang, 30.0f, 0.05f), "limitar rotação a 30° (%.2f°)", rang);
    // Damped Track and Stretch To
    int dt = bone_constraint_add(&a->bones[db], CON_DAMPED_TRACK);
    snprintf(a->bones[db].cons[dt].target, sizeof a->bones[db].cons[dt].target, "Target");
    int st = bone_constraint_add(&a->bones[sb], CON_STRETCH_TO);
    snprintf(a->bones[sb].cons[st].target, sizeof a->bones[sb].cons[st].target, "Target");
    armature_update(a);
    vec3 th = bone_pose_head(&a->bones[tg]);
    vec3 dy = v3_norm(v3_sub(bone_pose_tail(&a->bones[db]), bone_pose_head(&a->bones[db])));
    CHECK(v3_dot(dy, v3_norm(v3_sub(th, v3(4, 0, 0)))) > 0.9999f, "rastrear aponta o osso para o alvo");
    CHECK(v3_len(v3_sub(bone_pose_tail(&a->bones[sb]), th)) < 1e-3f, "esticar até o alvo");
    // Apply Visual Transform: the constrained pose becomes the channels.
    mat4 lower_pose = a->bones[lo].pose;
    armature_apply_visual(a, false);
    for (int b = 0; b < a->bone_count; b++) a->bones[b].con_count = 0;
    armature_update(a);
    bool same = true;
    for (int k = 0; k < 16; k++) same &= fabsf(a->bones[lo].pose.m[k] - lower_pose.m[k]) < 1e-3f;
    CHECK(same, "aplicar transformação visual mantém a pose");
    // Keyed influence (an IK/FK switch over time).
    ci = bone_constraint_add(&a->bones[lo], CON_IK);
    snprintf(a->bones[lo].cons[ci].target, sizeof a->bones[lo].cons[ci].target, "Target");
    anim_key_prop(&s, arm, "Lower", "con0", 0.0f, 1, 0);
    anim_key_prop(&s, arm, "Lower", "con0", 1.0f, 11, 0);
    anim_evaluate_scene(&s, 6);
    CHECK(nearf(a->bones[lo].cons[0].influence, 0.5f, 1e-3f), "influência animada (%.3f)", a->bones[lo].cons[0].influence);
    // Rig data in the file.
    a->bones[lo].color = 3;
    a->bones[lo].shape = BSHAPE_CIRCLE;
    a->bones[lo].shape_scale = 1.5f;
    a->bones[lo].lock_rot[1] = true;
    int col = armature_collection_add(a, "Controls");
    a->bones[lo].collections = 1u << col;
    a->collections[col].visible = false;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    static Scene b;
    CHECK(scene_save_file(&s, &v, "tlender_test_rig.tlend", err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, NULL, "tlender_test_rig.tlend", err, sizeof err), "abrir: %s", err);
    Armature* ba = object_armature(&b, &b.objects[arm]);
    Bone* bl = ba ? &ba->bones[lo] : NULL;
    CHECK(bl && bl->con_count == 1 && bl->cons[0].type == CON_IK && strcmp(bl->cons[0].target, "Target") == 0 &&
              bl->color == 3 && bl->shape == BSHAPE_CIRCLE && nearf(bl->shape_scale, 1.5f, 1e-6f) && bl->lock_rot[1] &&
              bl->collections == 1u && ba->collection_count == 1 && !ba->collections[0].visible &&
              strcmp(ba->collections[0].name, "Controls") == 0,
          "restrições, cores, formas, travas e coleções preservadas");
    CHECK(ba && !armature_bone_visible(ba, lo) && armature_bone_visible(ba, 0), "coleção oculta esconde o osso");
    tl_remove_file("tlender_test_rig.tlend");
    scene_clear(&b);
    scene_clear(&s);
}

static void test_pose_tools(void) {
    printf("ferramentas de pose: nomes espelhados, colar espelhado, operações de keys, arquivo v10\n");
    struct {
        const char *in, *out;
    } names[] = { { "hand.L", "hand.R" }, { "L_arm", "R_arm" }, { "LeftFoot", "RightFoot" }, { "spine", "spine" },
                  { "hand.L.001", "hand.R.001" }, { "braço_esquerda", "braço_direita" } };
    bool ok = true;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        char out[64];
        bone_mirror_name(names[i].in, out, sizeof out);
        if (strcmp(out, names[i].out) != 0) {
            ok = false;
            printf("    %s -> %s\n", names[i].in, out);
        }
    }
    CHECK(ok, "nomes espelhados (.L/.R, L_, Left, .001, esquerda)");
    static Scene s;
    Armature* a;
    int arm = rig_scene(&s, &a);
    int hl = armature_find_bone(a, "hand.L"), hr = armature_find_bone(a, "hand.R");
    CHECK(armature_mirror_bone(a, hl) == hr && armature_mirror_bone(a, 0) == -1, "osso espelho");
    a->bones[hl].loc = v3(0.2f, 0, 0);
    float q[4] = { 0.9539392f, 0, 0.3f, 0 };
    memcpy(a->bones[hl].quat, q, sizeof q);
    anim_key_bone(&s, arm, hl, 1, KEY_ALL, 0, 0);
    AnimFilter f = { false, 0, true, arm };
    anim_keys_select_all(&s, &f, 0);
    CHECK(anim_keys_copy(&s, &f) == 10, "copiar 10 keys");
    CHECK(anim_keys_paste(&s, &f, 5, true) == 10, "colar espelhado");
    Action* act = anim_object_action(&s, arm, 0, false);
    const FCurve* rx = action_find_curve(act, "hand.R", CH_LOC_X, NULL);
    const FCurve* ry = action_find_curve(act, "hand.R", CH_ROT_Y, NULL);
    CHECK(rx && ry && fcurve_find_key(rx, 5) >= 0 && nearf(fcurve_eval(rx, 5), -0.2f, 1e-5f) && nearf(fcurve_eval(ry, 5), -0.3f, 1e-5f),
          "valores espelhados no outro lado");
    // Key operations: scale around a pivot, mirror, duplicate.
    FCurve* lx = action_find_curve(act, "hand.L", CH_LOC_X, NULL);
    a->bones[hl].loc.x = 0.5f;
    anim_key_bone(&s, arm, hl, 3, KEY_LOC, 0, 0);
    anim_key_bone(&s, arm, hl, 5, KEY_LOC, 0, 0);
    AnimFilter fl = { false, 0, true, arm };
    anim_keys_select_all(&s, &fl, 1);
    fcurve_select_all(lx, true);
    anim_keys_scale_selected(&s, &fl, 1.0f, 2.0f);
    CHECK(lx->count == 3 && lx->keys[1].frame == 5.0f && lx->keys[2].frame == 9.0f, "escalar keys no tempo");
    anim_keys_mirror_selected(&s, &fl, 5.0f);
    CHECK(lx->keys[0].frame == 1.0f && lx->keys[2].frame == 9.0f && nearf(lx->keys[0].value, 0.5f, 1e-6f), "espelhar keys");
    CHECK(anim_keys_duplicate_selected(&s, &fl, 20.0f) == 3 && lx->count == 6, "duplicar keys");
    anim_keys_set_type_selected(&s, &fl, KEYTYPE_BREAKDOWN);
    CHECK(lx->keys[5].type == KEYTYPE_BREAKDOWN, "tipo de keyframe");
    scene_clear(&s);

    // A v10 file: keys of objects and bones become actions.
    FILE* fp = fopen("tlender_test_v10.tlend", "wb");
    if (fp) {
        fputs("TLENDER 10\nview 0 0 0 10 0 0 0.7 0 1\nrender 64 64 100 4 4 0 1 0.05 0.05 0.05 1 0 0\nanim 1 250 5 24\n"
              "lightpaths 4 4 12 0 8 -1 0.1 1024\nrenderx 0 16 0.01 1 8 32\ncursor 0 0 0\nmeshes 0\nmaterials 0\n"
              "armatures 1\narmature 1 0 0 0 0 0 0\nbone -1 0 0 0 0 0 1 0 0 1 0 0 0 0 0.25 0.1 0.05 1 Bone\n"
              "pose 0 0 0 1 0 0 0 1 1 1\nkeys 2\nkf 1 2 1 0 0 0 0 0 0 1 1 1 1\n"
              "kf 11 2 1 0 0 0 0.70710677 0 0 1 1 1 0.70710677\nobjects 2 active 0\n"
              "o 3 -1 0 0 0 0 0 0 1 1 1 0.8 0.8 0.8 1 1 50 1000 1 1 1 0.1 Armature\nslots 0 0 0\narm 0\n"
              "parent -1 0 1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1 \nmodifier 0 -1 Armature\nkeys 0\n"
              "o 4 -1 0 0 0 0 0 0 1 1 1 0.8 0.8 0.8 1 0 50 1000 1 1 1 0.1 Empty\nslots 0 0 0\nempty 1\n"
              "parent -1 0 1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1 \nmodifier 0 -1 Armature\nkeys 2\n"
              "kf 1 1 1 0 0 0 0 0 0 1 1 1\nkf 11 1 1 10 0 0 0 0 0 1 1 1\nend\n",
              fp);
        fclose(fp);
    }
    static Scene b;
    char err[256] = "";
    CHECK(scene_load_file(&b, NULL, "tlender_test_v10.tlend", err, sizeof err), "abrir v10: %s", err);
    const Action* ea = anim_object_action(&b, 1, 0, false);
    const FCurve* ex = ea ? action_find_curve_c(ea, "", CH_LOC_X, NULL) : NULL;
    CHECK(ex && ex->count == 2 && ex->keys[0].interp == INTERP_LINEAR && nearf(fcurve_eval(ex, 6), 5.0f, 1e-5f),
          "keys de objeto viram curvas");
    CHECK(nearf(b.objects[1].loc.x, 4.0f, 1e-5f), "avaliado no quadro atual (5)");
    const Action* aa = anim_object_action(&b, 0, 0, false);
    const FCurve* bw = aa ? action_find_curve_c(aa, "Bone", CH_ROT_W, NULL) : NULL;
    const FCurve* bxq = aa ? action_find_curve_c(aa, "Bone", CH_ROT_X, NULL) : NULL;
    CHECK(bw && bxq && bw->count == 2 && nearf(bxq->keys[1].value, 0.70710677f, 1e-6f), "keys de osso viram curvas");
    tl_remove_file("tlender_test_v10.tlend");
    scene_clear(&b);
}

// The rest pose of a graph-driven rig, many frames: AnimGraph and layer evaluation cost.
static int bench_anim(void) {
    static Scene s;
    scene_init_empty(&s);
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    Armature* a = object_armature(&s, &s.objects[arm]);
    for (int i = 1; i < 120; i++) { // a 120-bone chain
        int b = armature_add_bone(a, "B", v3(0, 0, (float)i * 0.1f), v3(0, 0, (float)(i + 1) * 0.1f));
        armature_set_bone_parent(a, b, b - 1, true);
    }
    int act = scene_add_action(&s, "Walk");
    for (int b = 0; b < a->bone_count; b++)
        for (int ch = 0; ch < 10; ch++) {
            FCurve* c = action_ensure_curve(&s.actions[act], a->bones[b].name, ch, NULL);
            for (int f = 1; f <= 41; f += 4) fcurve_insert(c, (float)f, ch == CH_ROT_W ? 1.0f : ch >= CH_SCALE_X && ch <= CH_SCALE_Z ? 1.0f : 0.05f * sinf((float)(f + b)));
        }
    s.objects[arm].layer_action[0] = act;
    double t0 = tl_time_seconds();
    for (int f = 1; f <= 1000; f++) anim_evaluate_scene(&s, (float)(f % 41 + 1));
    double t_layers = tl_time_seconds() - t0;
    int g = scene_add_graph(&s, "G");
    AnimGraph* gr = scene_graph(&s, g);
    int c1 = animgraph_add_node(gr, AGN_CLIP, 0, 0), c2 = animgraph_add_node(gr, AGN_CLIP, 0, 100);
    gr->nodes[c1].action = gr->nodes[c2].action = act;
    int bl = animgraph_add_node(gr, AGN_BLEND, 200, 0);
    animgraph_link(gr, c1, bl, 0);
    animgraph_link(gr, c2, bl, 1);
    animgraph_link(gr, bl, animgraph_output_node(gr), 0);
    s.objects[arm].anim_graph = g;
    s.objects[arm].anim_graph_on = true;
    t0 = tl_time_seconds();
    for (int f = 1; f <= 1000; f++) anim_evaluate_scene(&s, (float)f);
    double t_graph = tl_time_seconds() - t0;
    printf("120 ossos, 1200 curvas: camadas %.3f ms/quadro, AnimGraph (2 clipes + mistura) %.3f ms/quadro\n",
           t_layers, t_graph);
    scene_clear(&s);
    return 0;
}

// --- `tlender_tests anim-demo <file>`: a small animated character to try the tools in the app -----------------------

// Turns a bone about a world axis through its head (its channel takes the change).
static void demo_rot(Armature* a, int b, vec3 axis, float deg) {
    armature_update(a);
    Bone* bone = &a->bones[b];
    float q[4];
    quat_from_axis_angle(axis, TL_DEG2RAD(deg), q);
    vec3 h = bone_pose_head(bone);
    mat4 m = mat4_mul(mat4_translate(h), mat4_mul(mat4_from_quat(q), mat4_mul(mat4_translate(v3_scale(h, -1.0f)), bone->pose)));
    armature_set_pose_matrix(a, b, m);
    armature_update(a);
}

static void demo_move(Armature* a, int b, vec3 delta) {
    armature_update(a);
    mat4 m = a->bones[b].pose;
    m.m[12] += delta.x;
    m.m[13] += delta.y;
    m.m[14] += delta.z;
    armature_set_pose_matrix(a, b, m);
    armature_update(a);
}

static int demo_bone(Armature* a, const char* name, vec3 h, vec3 t, int parent, bool connected, int color, bool deform) {
    int b = armature_add_bone(a, name, h, t);
    if (parent >= 0) armature_set_bone_parent(a, b, parent, connected);
    a->bones[b].color = color;
    a->bones[b].deform = deform;
    return b;
}

static void demo_part(Scene* s, int arm, const char* bone, PrimitiveType prim, vec3 at, vec3 scale, float r, float g, float bl) {
    int o = scene_add_primitive(s, prim, at);
    s->objects[o].scale = scale;
    s->objects[o].color[0] = r;
    s->objects[o].color[1] = g;
    s->objects[o].color[2] = bl;
    mesh_set_smooth(&s->meshes[s->objects[o].mesh], prim != PRIM_CUBE);
    snprintf(s->objects[o].name, sizeof s->objects[o].name, "%s_mesh", bone);
    scene_update_world(s);
    scene_set_parent(s, o, arm, PARENT_BONE, bone, PARENT_SET_OBJECT);
}

typedef struct DemoRig {
    int root, hips, spine, chest, head, arm[2], fore[2], thigh[2], shin[2], foot[2], pole[2], tail[3];
} DemoRig;

// The pose of a cycle at phase p (0..1): legs by their IK feet, hips bob, arms swing.
static void demo_locomotion_pose(Armature* a, const DemoRig* r, float p, float stride, float lift, float bob, float swing,
                                 float lean) {
    armature_pose_reset(a, false, KEY_ALL);
    for (int side = 0; side < 2; side++) {
        float ph = p + (side ? 0.5f : 0.0f);
        float y = -stride * cosf(2.0f * TL_PI * ph);           // forward is -Y
        float z = fmaxf(0.0f, sinf(2.0f * TL_PI * ph)) * lift; // lifted while it comes forward
        demo_move(a, r->foot[side], v3(0, y, z));
        // the arm opposite the leg
        demo_rot(a, r->arm[side], v3(0, 1, 0), side ? -72.0f : 72.0f);
        demo_rot(a, r->arm[side], v3(1, 0, 0), swing * cosf(2.0f * TL_PI * ph));
        demo_rot(a, r->fore[side], v3(1, 0, 0), -fabsf(swing) * 0.6f);
    }
    demo_move(a, r->hips, v3(0, 0, -bob * cosf(4.0f * TL_PI * p)));
    demo_rot(a, r->spine, v3(1, 0, 0), -lean);
    demo_rot(a, r->chest, v3(0, 0, 1), swing * 0.25f * cosf(2.0f * TL_PI * p));
}

static void demo_key_all(Scene* s, int arm, Armature* a, float f) {
    for (int b = 0; b < a->bone_count; b++) anim_key_bone(s, arm, b, f, KEY_ALL, 0, 0);
}

static int demo_clip(Scene* s, int arm, const char* name) {
    int act = scene_add_action(s, name);
    s->objects[arm].layer_action[0] = act;
    return act;
}

static int make_anim_demo(const char* path) {
    static Scene s;
    scene_init_default(&s);
    scene_select_only(&s, 0);
    int fm[8];
    scene_delete_selected(&s, fm, 8); // no default cube
    s.frame_start = 1;
    s.frame_end = 240;
    int arm = scene_add_armature(&s, v3(0, 0, 0));
    snprintf(s.objects[arm].name, sizeof s.objects[arm].name, "Rig");
    Armature* a = object_armature(&s, &s.objects[arm]);
    DemoRig r;
    // Bone 0 becomes the root control on the floor.
    r.root = 0;
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "Root");
    a->bones[0].head = v3(0, 0, 0);
    a->bones[0].tail = v3(0, -0.6f, 0);
    a->bones[0].deform = false;
    a->bones[0].shape = BSHAPE_CIRCLE;
    a->bones[0].shape_scale = 1.6f;
    a->bones[0].color = 9;
    r.hips = demo_bone(a, "Hips", v3(0, 0, 1.0f), v3(0, 0, 1.3f), r.root, false, 9, true);
    r.spine = demo_bone(a, "Spine", v3(0, 0, 1.3f), v3(0, 0, 1.7f), r.hips, true, 9, true);
    r.chest = demo_bone(a, "Chest", v3(0, 0, 1.7f), v3(0, 0, 2.0f), r.spine, true, 9, true);
    r.head = demo_bone(a, "Head", v3(0, 0, 2.02f), v3(0, 0, 2.4f), r.chest, false, 9, true);
    for (int side = 0; side < 2; side++) {
        float sx = side ? -1.0f : 1.0f;
        int col = side ? 1 : 4; // right red, left blue
        const char* sfx = side ? "R" : "L";
        char n[32];
        snprintf(n, sizeof n, "Arm.%s", sfx);
        r.arm[side] = demo_bone(a, n, v3(0.25f * sx, 0, 1.95f), v3(0.7f * sx, 0, 1.95f), r.chest, false, col, true);
        snprintf(n, sizeof n, "Forearm.%s", sfx);
        r.fore[side] = demo_bone(a, n, v3(0.7f * sx, 0, 1.95f), v3(1.15f * sx, 0, 1.95f), r.arm[side], true, col, true);
        snprintf(n, sizeof n, "Thigh.%s", sfx);
        r.thigh[side] = demo_bone(a, n, v3(0.15f * sx, 0, 1.0f), v3(0.15f * sx, -0.02f, 0.55f), r.hips, false, col, true);
        snprintf(n, sizeof n, "Shin.%s", sfx);
        r.shin[side] = demo_bone(a, n, v3(0.15f * sx, -0.02f, 0.55f), v3(0.15f * sx, 0, 0.1f), r.thigh[side], true, col, true);
        snprintf(n, sizeof n, "IK_Foot.%s", sfx);
        r.foot[side] = demo_bone(a, n, v3(0.15f * sx, 0, 0.1f), v3(0.15f * sx, -0.3f, 0.1f), r.root, false, col, false);
        a->bones[r.foot[side]].shape = BSHAPE_CUBE;
        a->bones[r.foot[side]].shape_scale = 0.8f;
        snprintf(n, sizeof n, "Pole.%s", sfx);
        r.pole[side] = demo_bone(a, n, v3(0.15f * sx, -0.9f, 0.55f), v3(0.15f * sx, -0.9f, 0.75f), r.root, false, col, false);
        a->bones[r.pole[side]].shape = BSHAPE_DIAMOND;
        snprintf(n, sizeof n, "Shin.%s", sfx);
        Bone* shin = &a->bones[armature_find_bone(a, n)];
        int c = bone_constraint_add(shin, CON_IK);
        snprintf(shin->cons[c].target, sizeof shin->cons[c].target, "IK_Foot.%s", sfx);
        snprintf(shin->cons[c].pole, sizeof shin->cons[c].pole, "Pole.%s", sfx);
    }
    r.tail[0] = demo_bone(a, "Tail.1", v3(0, 0.12f, 1.05f), v3(0, 0.45f, 0.95f), r.hips, false, 11, true);
    r.tail[1] = demo_bone(a, "Tail.2", v3(0, 0.45f, 0.95f), v3(0, 0.78f, 0.9f), r.tail[0], true, 11, true);
    r.tail[2] = demo_bone(a, "Tail.3", v3(0, 0.78f, 0.9f), v3(0, 1.1f, 0.9f), r.tail[1], true, 11, true);
    a->show_shapes = true;
    int cdef = armature_collection_add(a, "Deform"), cctl = armature_collection_add(a, "Controls");
    for (int b = 0; b < a->bone_count; b++) a->bones[b].collections = 1u << (a->bones[b].deform ? cdef : cctl);
    armature_update(a);
    scene_update_world(&s);
    // Body parts follow their bones (Ctrl+P > Bone).
    demo_part(&s, arm, "Hips", PRIM_CUBE, v3(0, 0, 1.15f), v3(0.22f, 0.14f, 0.15f), 0.85f, 0.55f, 0.25f);
    demo_part(&s, arm, "Spine", PRIM_CUBE, v3(0, 0, 1.5f), v3(0.2f, 0.13f, 0.17f), 0.9f, 0.7f, 0.35f);
    demo_part(&s, arm, "Chest", PRIM_CUBE, v3(0, 0, 1.85f), v3(0.28f, 0.16f, 0.17f), 0.9f, 0.6f, 0.3f);
    demo_part(&s, arm, "Head", PRIM_UV_SPHERE, v3(0, 0, 2.22f), v3(0.17f, 0.17f, 0.19f), 0.95f, 0.8f, 0.65f);
    for (int side = 0; side < 2; side++) {
        float sx = side ? -1.0f : 1.0f;
        const char* sfx = side ? "R" : "L";
        char n[32];
        snprintf(n, sizeof n, "Arm.%s", sfx);
        demo_part(&s, arm, n, PRIM_CUBE, v3(0.475f * sx, 0, 1.95f), v3(0.21f, 0.06f, 0.06f), 0.4f, 0.6f, 0.9f);
        snprintf(n, sizeof n, "Forearm.%s", sfx);
        demo_part(&s, arm, n, PRIM_CUBE, v3(0.925f * sx, 0, 1.95f), v3(0.21f, 0.05f, 0.05f), 0.95f, 0.8f, 0.65f);
        snprintf(n, sizeof n, "Thigh.%s", sfx);
        demo_part(&s, arm, n, PRIM_CUBE, v3(0.15f * sx, -0.01f, 0.775f), v3(0.08f, 0.08f, 0.21f), 0.3f, 0.35f, 0.6f);
        snprintf(n, sizeof n, "Shin.%s", sfx);
        demo_part(&s, arm, n, PRIM_CUBE, v3(0.15f * sx, -0.01f, 0.325f), v3(0.07f, 0.07f, 0.21f), 0.3f, 0.35f, 0.6f);
        snprintf(n, sizeof n, "IK_Foot.%s", sfx);
        demo_part(&s, arm, n, PRIM_CUBE, v3(0.15f * sx, -0.1f, 0.05f), v3(0.07f, 0.14f, 0.04f), 0.25f, 0.2f, 0.2f);
    }
    for (int i = 0; i < 3; i++) {
        char n[16];
        snprintf(n, sizeof n, "Tail.%d", i + 1);
        Bone* tb = &a->bones[r.tail[i]];
        vec3 mid = v3_scale(v3_add(tb->head, tb->tail), 0.5f);
        demo_part(&s, arm, n, PRIM_CUBE, mid, v3(0.05f, 0.16f, 0.05f), 0.85f, 0.55f, 0.25f);
    }
    // Clips
    int idle = demo_clip(&s, arm, "Idle");
    for (int k = 0; k <= 4; k++) { // 41 frames: breathing, a little sway
        float f = 1.0f + (float)k * 10.0f, ph = (float)k / 4.0f;
        armature_pose_reset(a, false, KEY_ALL);
        for (int side = 0; side < 2; side++) demo_rot(a, r.arm[side], v3(0, 1, 0), side ? -78.0f : 78.0f);
        demo_rot(a, r.chest, v3(1, 0, 0), -2.5f * sinf(2.0f * TL_PI * ph));
        demo_rot(a, r.head, v3(0, 1, 0), 4.0f * sinf(2.0f * TL_PI * ph));
        demo_move(a, r.hips, v3(0, 0, -0.012f * (1.0f - cosf(2.0f * TL_PI * ph))));
        demo_key_all(&s, arm, a, f);
    }
    int walk = demo_clip(&s, arm, "Walk");
    for (int k = 0; k <= 4; k++) demo_locomotion_pose(a, &r, (float)k / 4.0f, 0.32f, 0.16f, 0.04f, 25.0f, 4.0f), demo_key_all(&s, arm, a, 1.0f + 6.0f * k);
    int run = demo_clip(&s, arm, "Run");
    for (int k = 0; k <= 4; k++) demo_locomotion_pose(a, &r, (float)k / 4.0f, 0.5f, 0.3f, 0.07f, 45.0f, 14.0f), demo_key_all(&s, arm, a, 1.0f + 4.0f * k);
    int wave = demo_clip(&s, arm, "Wave");
    for (int k = 0; k <= 4; k++) {
        armature_pose_reset(a, false, KEY_ALL);
        demo_rot(a, r.arm[1], v3(0, 1, 0), 60.0f);
        demo_rot(a, r.fore[1], v3(0, 1, 0), (k & 1) ? 35.0f : -10.0f);
        demo_key_all(&s, arm, a, 1.0f + 5.0f * k);
    }
    for (int i = 0; i < s.action_cap; i++) // the clips loop
        if (s.actions[i].used) {
            s.actions[i].cyclic = true;
            for (int c = 0; c < s.actions[i].curve_count; c++) {
                s.actions[i].curves[c].pre = s.actions[i].curves[c].post = EXTRAP_CYCLE;
                fcurve_handles_recalc(&s.actions[i].curves[c]);
            }
        }
    // The timeline's action: the parameters over time and the hop of the additive layer.
    int timeline = scene_add_action(&s, "RigAction");
    s.objects[arm].layer_action[0] = timeline;
    armature_pose_reset(a, false, KEY_ALL);
    const float speed_keys[][2] = { { 1, 0 }, { 40, 0 }, { 70, 1 }, { 110, 1 }, { 140, 2 }, { 185, 2 }, { 215, 0 } };
    for (size_t i = 0; i < sizeof speed_keys / sizeof speed_keys[0]; i++)
        anim_key_prop(&s, arm, "", "speed", speed_keys[i][1], speed_keys[i][0], 0);
    anim_key_prop(&s, arm, "", "wave", 0.0f, 1, 0);
    anim_key_prop(&s, arm, "", "wave", 1.0f, 150, 0);
    anim_key_prop(&s, arm, "", "wave", 0.0f, 200, 0);
    set_interp_all(action_find_curve(&s.actions[timeline], "", CH_PROP, "wave"), INTERP_CONSTANT);
    int hop = anim_layer_add(&s, "Pulo", LAYER_ADDITIVE);
    const float hop_keys[][2] = { { 92, 0 }, { 100, 0.35f }, { 108, 0 } };
    for (int i = 0; i < 3; i++) {
        anim_evaluate_object(&s, arm, hop_keys[i][0]);
        s.objects[arm].loc.z = hop_keys[i][1];
        anim_key_object(&s, arm, hop_keys[i][0], KEY_LOC, hop, 0);
    }
    s.layer_active = 0;
    // AnimGraph "Locomocao": speed -> smooth -> blend space (Idle 0, Walk 1, Run 2); wave -> smooth -> upper arm layer;
    // a spring on the tail.
    int gi = scene_add_graph(&s, "Locomocao");
    AnimGraph* g = scene_graph(&s, gi);
    int p_speed = animgraph_add_param(g, "speed", AGP_FLOAT), p_wave = animgraph_add_param(g, "wave", AGP_BOOL);
    g->params[p_speed].max = 2.0f;
    g->params[p_speed].key_up = ImGuiKey_W;
    g->params[p_speed].key_down = ImGuiKey_S;
    g->params[p_speed].rate = 0.6f;
    g->params[p_wave].key_up = ImGuiKey_E;
    int n_speed = animgraph_add_node(g, AGN_PARAM, -560, 0), n_wave = animgraph_add_node(g, AGN_PARAM, -560, 260);
    g->nodes[n_speed].ival[0] = p_speed;
    g->nodes[n_wave].ival[0] = p_wave;
    int sm1 = animgraph_add_node(g, AGN_SMOOTH, -360, 0), sm2 = animgraph_add_node(g, AGN_SMOOTH, -360, 260);
    g->nodes[sm1].in[1] = 0.4f;
    animgraph_link(g, n_speed, sm1, 0);
    animgraph_link(g, n_wave, sm2, 0);
    int bs = animgraph_add_node(g, AGN_BLEND_SPACE_1D, -140, 0);
    AgNode* bsn = &g->nodes[bs];
    bsn->sample_count = 3;
    bsn->sample_action[0] = idle, bsn->sample_pos[0][0] = 0;
    bsn->sample_action[1] = walk, bsn->sample_pos[1][0] = 1;
    bsn->sample_action[2] = run, bsn->sample_pos[2][0] = 2;
    snprintf(bsn->label, sizeof bsn->label, "Locomoção");
    animgraph_link(g, sm1, bs, 0);
    int cw = animgraph_add_node(g, AGN_CLIP, -140, 300);
    g->nodes[cw].action = wave;
    int lay = animgraph_add_node(g, AGN_LAYERED, 140, 60);
    snprintf(g->nodes[lay].bone, sizeof g->nodes[lay].bone, "Arm.R");
    animgraph_link(g, bs, lay, 0);
    animgraph_link(g, cw, lay, 1);
    animgraph_link(g, sm2, lay, 2);
    int spr = animgraph_add_node(g, AGN_SPRING, 400, 60);
    snprintf(g->nodes[spr].bone, sizeof g->nodes[spr].bone, "Tail.1");
    g->nodes[spr].fval[0] = 45.0f;
    g->nodes[spr].fval[1] = 3.5f;
    g->nodes[spr].fval[2] = 3.0f;
    animgraph_link(g, lay, spr, 0);
    g->nodes[animgraph_output_node(g)].x = 660;
    animgraph_link(g, spr, animgraph_output_node(g), 0);
    // AnimGraph "Estados": a state machine Idle / Walk / Run by speed thresholds (inertialized).
    int g2i = scene_add_graph(&s, "Estados");
    AnimGraph* g2 = scene_graph(&s, g2i);
    int p2 = animgraph_add_param(g2, "speed", AGP_FLOAT);
    g2->params[p2].max = 2.0f;
    g2->params[p2].key_up = ImGuiKey_W;
    g2->params[p2].key_down = ImGuiKey_S;
    g2->params[p2].rate = 0.6f;
    int smn = animgraph_add_node(g2, AGN_STATE_MACHINE, 160, 40);
    int s_walk = animgraph_add_state(g2, smn, "Walk", 260, 0);
    int s_run = animgraph_add_state(g2, smn, "Run", 500, 60);
    int clips[3] = { idle, walk, run };
    for (int i = 0; i < 3; i++) {
        int c = animgraph_add_node(g2, AGN_CLIP, -160, -40 + 140.0f * i);
        g2->nodes[c].action = clips[i];
        animgraph_link(g2, c, smn, i);
    }
    animgraph_link(g2, smn, animgraph_output_node(g2), 0);
    struct { int from, to, op; float v; } tr[4] = { { 0, s_walk, AGCMP_GREATER, 0.5f }, { s_walk, 0, AGCMP_LESS, 0.4f },
                                                   { s_walk, s_run, AGCMP_GREATER, 1.5f }, { s_run, s_walk, AGCMP_LESS, 1.4f } };
    for (int i = 0; i < 4; i++) {
        int t = animgraph_add_transition(g2, smn, tr[i].from, tr[i].to);
        AgTransition* T = &animgraph_node_sm(g2, smn)->trans[t];
        T->cond_count = 1;
        T->conds[0].param = p2;
        T->conds[0].op = tr[i].op;
        T->conds[0].value = tr[i].v;
        T->blend = AGB_INERTIAL;
        T->duration = 0.35f;
    }
    s.objects[arm].anim_graph = gi;
    s.objects[arm].anim_graph_on = true;
    // Markers and the camera
    const struct { int f; const char* n; } marks[] = { { 1, "Parado" }, { 70, "Andar" }, { 100, "Pulo" }, { 140, "Correr" }, { 150, "Acenar" } };
    s.markers = calloc(8, sizeof *s.markers);
    s.marker_cap = 8;
    for (size_t i = 0; i < sizeof marks / sizeof marks[0]; i++) {
        s.markers[s.marker_count].frame = marks[i].f;
        snprintf(s.markers[s.marker_count].name, sizeof s.markers[0].name, "%s", marks[i].n);
        s.marker_count++;
    }
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_CAMERA) {
            vec3 p = v3(5.2f, -6.0f, 2.6f), t = v3(0, 0, 1.15f), d = v3_sub(t, p);
            s.objects[i].loc = p;
            s.objects[i].rot = v3(atan2f(sqrtf(d.x * d.x + d.y * d.y), -d.z), 0, atan2f(d.y, d.x) - TL_PI * 0.5f);
        }
    scene_select_only(&s, arm);
    s.frame_current = 1;
    anim_evaluate_scene(&s, 1);
    scene_update_world(&s);
    View3D v;
    view3d_init(&v);
    v.target = v3(0, 0, 1.1f);
    v.dist = 7.0f;
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf(ok ? "cena de demonstração: %s\n" : "erro: %s\n", ok ? path : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

static void test_anim_all(void) {
    test_fcurves();
    test_anim_layers();
    test_animgraph();
    test_constraints();
    test_pose_tools();
}

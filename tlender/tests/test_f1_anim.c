// Tests of the animation items of the plan's phase F1 (included by test_core.c; `tlender_tests f1-anim` runs only
// these): I11 channel sets (channel_set.h), I12 the studio Graph Editor tools and I10 mesh ghosts and editable paths.
#include "channel_set.h"
#include "fcurve_studio.h"
#include "anim_trail.h"

static int f1_count_fn_n;
static void f1_count_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s, (void)r, (void)u;
    f1_count_fn_n++;
}
static int f1_curves(Scene* s, const AnimFilter* f) {
    f1_count_fn_n = 0;
    anim_each_curve(s, f, f1_count_fn, NULL);
    return f1_count_fn_n;
}

// I11: create, save and use a set; .tlend round trip.
static void test_channel_sets(void) {
    printf("F1 I11: conjuntos de canais (criar, filtrar, selecionar, .tlend)\n");
    Scene s;
    int emp, arm;
    ae_scene(&s, &emp, &arm); // an empty and an armature (bones "Bone" and "hand.L") with location keys: 9 curves
    Armature* a = object_armature(&s, &s.objects[arm]);
    AnimFilter f = { false, -1, true, -1 };
    CHECK(f1_curves(&s, &f) == 9, "9 curvas sem conjunto (%d)", f1_curves(&s, &f));
    CHECK(channel_set_count(&s) == 0 && channel_set_filter(&s) == NULL && channel_set_active(&s) == -1, "cena sem conjuntos");

    // A channel set from the selected channels: the empty's X and the hand's Z.
    Action* ea = anim_object_action(&s, emp, 0, false);
    Action* aa = anim_object_action(&s, arm, 0, false);
    action_find_curve(ea, "", CH_LOC_X, NULL)->select = true;
    action_find_curve(aa, "hand.L", CH_LOC_Z, NULL)->select = true;
    int cs = channel_set_add(&s, "Braço", CHSET_CHANNELS);
    CHECK(cs == 0 && channel_set_add_selected_channels(&s, cs, &f) == 2 && channel_set_get(&s, cs)->count == 2,
          "conjunto dos canais selecionados");
    CHECK(channel_set_add_selected_channels(&s, cs, &f) == 0, "adicionar de novo não duplica");
    CHECK(channel_set_filter(&s) == NULL, "conjunto novo não filtra sozinho");
    channel_set_set_active(&s, cs);
    f.set = channel_set_filter(&s);
    CHECK(f.set && f1_curves(&s, &f) == 2, "o conjunto ativo filtra as curvas (%d)", f1_curves(&s, &f));
    // The editors' rows (the Graph Editor and the Dope Sheet build them from the same filter)
    AnimChannels ch;
    anim_channels_init(&ch);
    anim_channels_build(&ch, &s, &f, true, false);
    CHECK(ch.ref_count == 2 && ae_row(&ch, AROW_CURVE, emp, -1, CH_LOC_X) >= 0 && ae_row(&ch, AROW_CURVE, emp, -1, CH_LOC_Y) < 0,
          "lista de canais só com o conjunto (%d curvas)", ch.ref_count);
    anim_channels_free(&ch);
    // The key operators follow the filter: only the set's keys are selected
    anim_keys_select_all(&s, &f, 0);
    AnimFilter all = { false, -1, true, -1 };
    CHECK(anim_keys_selected_count(&s, &all) == 6, "selecionar tudo só pega as keys do conjunto (%d)",
          anim_keys_selected_count(&s, &all));
    anim_keys_select_all(&s, &all, 1);

    // Selection set (whole controls) and character set
    for (int b = 0; b < a->bone_count; b++) a->bones[b].select = b == 1;
    int sel = channel_set_add(&s, "Braço", CHSET_CONTROLS);
    CHECK(sel == 1 && strcmp(channel_set_get(&s, sel)->name, "Braço.001") == 0, "nome único (%s)", channel_set_get(&s, sel)->name);
    CHECK(channel_set_add_selected_controls(&s, sel, arm) == 1 &&
              channel_set_has_control(channel_set_get(&s, sel), s.objects[arm].name, "hand.L"),
          "conjunto de seleção dos ossos selecionados");
    f.set = channel_set_get(&s, sel);
    CHECK(f1_curves(&s, &f) == 3, "controle inteiro = os 3 canais do osso (%d)", f1_curves(&s, &f));
    a->bones[1].select = false;
    a->bones[0].select = true;
    CHECK(channel_set_select_controls(&s, sel, false) == 1 && a->bones[1].select && !a->bones[0].select && a->active == 1,
          "selecionar os controles do conjunto");
    a->bones[0].select = true;
    CHECK(channel_set_select_controls(&s, sel, true) == 1 && a->bones[0].select && a->bones[1].select, "selecionar somando");
    int chr = channel_set_add(&s, "Personagem", CHSET_CHARACTER);
    CHECK(channel_set_add_character(&s, chr, arm) == 1 + a->bone_count, "character set: o objeto e todos os ossos");
    f.set = channel_set_get(&s, chr);
    CHECK(f1_curves(&s, &f) == 6, "character set filtra as curvas do personagem (%d)", f1_curves(&s, &f));
    // The whole control absorbs its single channels; removing
    ChannelSet* set0 = channel_set_get(&s, cs);
    CHECK(channel_set_add_item(set0, s.objects[arm].name, "hand.L", CHSET_ALL, NULL) && set0->count == 2,
          "controle inteiro absorve os canais");
    CHECK(!channel_set_add_item(set0, s.objects[arm].name, "hand.L", CH_LOC_X, NULL), "canal de um controle inteiro já está");
    CHECK(channel_set_remove_item(set0, s.objects[arm].name, "hand.L", CHSET_ALL, NULL) && set0->count == 1, "remover controle");
    channel_set_add_item(set0, s.objects[arm].name, "hand.L", CH_LOC_Z, NULL);
    // An item without object works on any object with that bone
    int any = channel_set_add(&s, "Qualquer", CHSET_CONTROLS);
    channel_set_add_item(channel_set_get(&s, any), "", "Bone", CHSET_ALL, NULL);
    f.set = channel_set_get(&s, any);
    CHECK(f1_curves(&s, &f) == 3, "item sem objeto vale para qualquer objeto (%d)", f1_curves(&s, &f));
    // Renames keep the sets valid
    scene_bone_rename(&s, a, 1, "mao.L");
    CHECK(channel_set_has_control(channel_set_get(&s, sel), s.objects[arm].name, "mao.L") &&
              !channel_set_has_control(channel_set_get(&s, sel), s.objects[arm].name, "hand.L"),
          "renomear osso acompanha");
    scene_rename_object(&s, arm, "Heroi");
    CHECK(channel_set_has_control(channel_set_get(&s, sel), "Heroi", "mao.L"), "renomear objeto acompanha");
    f.set = channel_set_get(&s, cs);
    CHECK(f1_curves(&s, &f) == 2, "o conjunto continua filtrando depois de renomear (%d)", f1_curves(&s, &f));

    // .tlend round trip (v92 "chsets")
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_chsets.tlend";
    Scene b;
    CHECK(scene_save_file(&s, &v, path, err, sizeof err) && scene_load_file(&b, NULL, path, err, sizeof err), "v92: %s", err);
    bool same = channel_set_count(&b) == channel_set_count(&s) && channel_set_active(&b) == channel_set_active(&s);
    for (int i = 0; same && i < channel_set_count(&s); i++) {
        const ChannelSet* x = channel_set_get(&s, i);
        const ChannelSet* y = channel_set_get(&b, i);
        same = strcmp(x->name, y->name) == 0 && x->kind == y->kind && x->count == y->count;
        for (int k = 0; same && k < x->count; k++)
            same = strcmp(x->items[k].object, y->items[k].object) == 0 && strcmp(x->items[k].bone, y->items[k].bone) == 0 &&
                   strcmp(x->items[k].prop, y->items[k].prop) == 0 && x->items[k].channel == y->items[k].channel;
    }
    CHECK(same, "v92: conjuntos iguais depois de salvar e abrir (%d conjuntos)", channel_set_count(&b));
    AnimFilter fb = { false, -1, true, -1 };
    fb.set = channel_set_filter(&b);
    CHECK(fb.set && f1_curves(&b, &fb) == 2, "v92: o conjunto aberto filtra igual (%d)", fb.set ? f1_curves(&b, &fb) : -1);
    scene_clear(&b);
    // A copy (the undo's) is deep; removing the active set clears the filter; a scene without sets writes no line
    ChannelSets* copy = channel_sets_copy(s.chsets);
    CHECK(copy && copy->count == 4 && copy->sets[0].items != s.chsets->sets[0].items && copy->sets[0].count == 2, "cópia profunda");
    channel_sets_free(copy);
    channel_set_remove(&s, cs);
    CHECK(channel_set_count(&s) == 3 && channel_set_active(&s) == -1 && channel_set_find(&s, "Braço.001") == 0,
          "excluir o conjunto ativo");
    while (channel_set_count(&s)) channel_set_remove(&s, 0);
    CHECK(scene_save_file(&s, &v, path, err, sizeof err) && scene_load_file(&b, NULL, path, err, sizeof err) &&
              channel_set_count(&b) == 0,
          "sem conjuntos: %s", err);
    scene_clear(&b);
    scene_clear(&s);
    remove(path);
}

// --- I12: the studio Graph Editor tools, each measured on the curves ------------------------------------------------------

static void f1_keys(FCurve* c, const float* fv, int n, int handle) {
    fcurve_init(c, "", CH_LOC_X, NULL);
    for (int i = 0; i < n; i++) fcurve_insert(c, fv[i * 2], fv[i * 2 + 1]);
    for (int i = 0; i < c->count; i++) c->keys[i].hl = c->keys[i].hr = (uint8_t)handle;
    fcurve_handles_recalc(c);
}

// The largest amount the curve leaves the range of its two keys inside each segment (0: never past them).
static float f1_overshoot(const FCurve* c) {
    float worst = 0.0f;
    for (int i = 0; i + 1 < c->count; i++) {
        float lo = fminf(c->keys[i].value, c->keys[i + 1].value), hi = fmaxf(c->keys[i].value, c->keys[i + 1].value);
        for (float f = c->keys[i].frame; f <= c->keys[i + 1].frame; f += 0.125f) {
            float v = fcurve_eval(c, f);
            worst = fmaxf(worst, fmaxf(lo - v, v - hi));
        }
    }
    return worst;
}

static void test_stepped_preview(void) {
    printf("F1 I12: Stepped Preview (curvas em degraus, keys intactas)\n");
    static const float kv[] = { 1, 0, 11, 10, 21, -5 };
    FCurve c;
    f1_keys(&c, kv, 3, HANDLE_AUTO_CLAMPED);
    CHECK(nearf(fcurve_eval_stepped(&c, 5.5f), 0.0f, 1e-6f) && nearf(fcurve_eval_stepped(&c, 10.99f), 0.0f, 1e-6f),
          "degrau segura a key anterior (%g, %g)", fcurve_eval_stepped(&c, 5.5f), fcurve_eval_stepped(&c, 10.99f));
    CHECK(nearf(fcurve_eval_stepped(&c, 11.0f), 10.0f, 1e-6f) && nearf(fcurve_eval_stepped(&c, 20.9f), 10.0f, 1e-6f) &&
              nearf(fcurve_eval_stepped(&c, 21.0f), -5.0f, 1e-6f),
          "degrau troca no quadro da key");
    CHECK(nearf(fcurve_eval_stepped(&c, -10.0f), 0.0f, 1e-6f) && nearf(fcurve_eval_stepped(&c, 99.0f), -5.0f, 1e-6f), "degrau fora das keys");
    CHECK(fcurve_eval(&c, 6.0f) > 1.0f && fcurve_eval(&c, 6.0f) < 9.0f, "sem a prévia a curva interpola (%g)", fcurve_eval(&c, 6.0f));
    fcurve_free(&c);
    // The scene's switch: the evaluation is stepped, the keys do not change.
    Scene s;
    scene_init_empty(&s);
    int e = scene_add_empty(&s, v3(0, 0, 0));
    s.objects[e].loc = v3(0, 0, 0);
    anim_key_object(&s, e, 1, KEY_LOC, 0, 0);
    s.objects[e].loc = v3(10, 0, 0);
    anim_key_object(&s, e, 11, KEY_LOC, 0, 0);
    anim_evaluate_scene(&s, 6);
    float smooth = s.objects[e].loc.x;
    s.anim_stepped = true;
    anim_evaluate_scene(&s, 6);
    float stepped = s.objects[e].loc.x;
    anim_evaluate_scene(&s, 11);
    float at_key = s.objects[e].loc.x;
    const FCurve* cx = action_find_curve_c(anim_object_action(&s, e, 0, false), "", CH_LOC_X, NULL);
    CHECK(smooth > 1.0f && smooth < 9.0f && nearf(stepped, 0.0f, 1e-6f) && nearf(at_key, 10.0f, 1e-6f),
          "cena em degraus: %g vira %g no quadro 6 e %g no 11", smooth, stepped, at_key);
    CHECK(cx && cx->count == 2 && cx->keys[0].interp == INTERP_BEZIER && nearf(cx->keys[1].value, 10.0f, 1e-6f), "as keys não mudam");
    s.anim_stepped = false;
    anim_evaluate_scene(&s, 6);
    CHECK(nearf(s.objects[e].loc.x, smooth, 1e-6f), "desligar volta a interpolar");
    scene_clear(&s);
}

static void test_plateau(void) {
    printf("F1 I12: tangente Plateau\n");
    // Hold, peak and valley: flat handles at one third of each segment, the curve never past the keys.
    static const float kv[] = { 0, 0, 10, 5, 20, 5, 30, 2, 40, 8 };
    FCurve c;
    f1_keys(&c, kv, 5, HANDLE_PLATEAU);
    bool flat = true;
    for (int i = 0; i < c.count; i++) flat = flat && nearf(c.keys[i].ly, c.keys[i].value, 1e-6f) && nearf(c.keys[i].ry, c.keys[i].value, 1e-6f);
    CHECK(flat, "plana nos holds, picos, vales e pontas");
    CHECK(nearf(c.keys[1].lx, 10.0f - 10.0f / 3.0f, 1e-4f) && nearf(c.keys[1].rx, 10.0f + 10.0f / 3.0f, 1e-4f), "alças a um terço do segmento");
    CHECK(f1_overshoot(&c) < 1e-4f, "Plateau não passa das keys (%g)", f1_overshoot(&c));
    float hold = 0.0f;
    for (float f = 10.0f; f <= 20.0f; f += 0.25f) hold = fmaxf(hold, fabsf(fcurve_eval(&c, f) - 5.0f));
    CHECK(hold < 1e-5f, "o hold fica parado (%g)", hold);
    // The same keys with Auto handles do overshoot the hold: that is what Plateau fixes.
    FCurve au;
    f1_keys(&au, kv, 5, HANDLE_AUTO);
    printf("  medido: ultrapassagem com Plateau %.6f, com Automatica %.4f\n", f1_overshoot(&c), f1_overshoot(&au));
    CHECK(f1_overshoot(&au) > 0.05f, "com Automática a mesma curva passa (%g)", f1_overshoot(&au));
    fcurve_free(&au);
    fcurve_free(&c);
    // A rise: the slope between the neighbors, limited to 3x the gentler segment.
    static const float rise[] = { 0, 0, 10, 1, 20, 10, 30, 11 };
    f1_keys(&c, rise, 4, HANDLE_PLATEAU);
    CHECK(nearf(c.keys[1].ly, 0.0f, 1e-5f) && nearf(c.keys[1].ry, 2.0f, 1e-5f), "inclinação limitada: alças (%g, %g), esperado (0, 2)",
          c.keys[1].ly, c.keys[1].ry);
    CHECK(nearf(c.keys[2].ly, 9.0f, 1e-5f) && nearf(c.keys[2].ry, 11.0f, 1e-5f), "inclinação limitada: alças (%g, %g), esperado (9, 11)",
          c.keys[2].ly, c.keys[2].ry);
    bool mono = true;
    float prev = fcurve_eval(&c, 0.0f);
    for (float f = 0.125f; f <= 30.0f; f += 0.125f) {
        float v = fcurve_eval(&c, f);
        mono = mono && v >= prev - 1e-5f;
        prev = v;
    }
    CHECK(mono && f1_overshoot(&c) < 1e-4f, "subida monótona, sem passar das keys");
    fcurve_free(&c);
    static const float soft[] = { 0, 0, 10, 4, 20, 10 };
    f1_keys(&c, soft, 3, HANDLE_PLATEAU);
    CHECK(nearf(c.keys[1].ly, 4.0f - 0.5f * 10.0f / 3.0f, 1e-5f) && nearf(c.keys[1].ry, 4.0f + 0.5f * 10.0f / 3.0f, 1e-5f),
          "sem limite: a inclinação entre os vizinhos (%g, %g)", c.keys[1].ly, c.keys[1].ry);
    // The type stays: moving the key into a peak flattens it again.
    c.keys[1].value = 12.0f;
    fcurve_handles_recalc(&c);
    CHECK(c.keys[1].hl == HANDLE_PLATEAU && nearf(c.keys[1].ly, 12.0f, 1e-6f) && nearf(c.keys[1].ry, 12.0f, 1e-6f), "recalcula ao mover a key");
    // Set through the operator of the selected keys; a handle dragged alone becomes Aligned.
    for (int i = 0; i < c.count; i++) c.keys[i].hl = c.keys[i].hr = HANDLE_FREE, c.keys[i].select = i == 1 ? KEY_SEL : 0;
    fcurve_set_handles_selected(&c, HANDLE_PLATEAU);
    CHECK(c.keys[1].hl == HANDLE_PLATEAU && c.keys[1].hr == HANDLE_PLATEAU && c.keys[0].hl == HANDLE_FREE, "operador nas keys selecionadas");
    c.keys[1].select = KEY_SEL_RIGHT;
    fcurve_translate_selected(&c, 0.0f, 1.0f);
    CHECK(c.keys[1].hl == HANDLE_ALIGNED && c.keys[1].hr == HANDLE_ALIGNED, "arrastar a alça vira Alinhada");
    fcurve_free(&c);
    // .tlend: the handle type survives
    Scene s, b;
    scene_init_empty(&s);
    int e = scene_add_empty(&s, v3(0, 0, 0));
    for (int i = 0; i < 3; i++) {
        s.objects[e].loc = v3(soft[i * 2 + 1], 0, 0);
        anim_key_object(&s, e, soft[i * 2], KEY_LOC, 0, 0);
    }
    FCurve* cx = action_find_curve(anim_object_action(&s, e, 0, false), "", CH_LOC_X, NULL);
    fcurve_select_all(cx, true);
    fcurve_set_handles_selected(cx, HANDLE_PLATEAU);
    float want = cx->keys[1].ry;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_plateau.tlend";
    CHECK(scene_save_file(&s, &v, path, err, sizeof err) && scene_load_file(&b, NULL, path, err, sizeof err), "plateau .tlend: %s", err);
    const FCurve* bx = action_find_curve_c(anim_object_action(&b, 0, 0, false), "", CH_LOC_X, NULL);
    CHECK(bx && bx->count == 3 && bx->keys[1].hl == HANDLE_PLATEAU && bx->keys[1].hr == HANDLE_PLATEAU && nearf(bx->keys[1].ry, want, 1e-5f),
          "o tipo Plateau vai e volta no .tlend");
    scene_clear(&s);
    scene_clear(&b);
    remove(path);
}

// Amplitude of the sine of freq (Hz) in the keys of frames [f0, f1), sampled at fps.
static float f1_amplitude(const FCurve* c, int f0, int f1, float freq, float fps) {
    double a = 0.0, b = 0.0, mean = 0.0;
    int n = f1 - f0;
    for (int f = f0; f < f1; f++) mean += fcurve_eval(c, (float)f);
    mean /= n;
    for (int f = f0; f < f1; f++) {
        double t = (double)f / fps, v = fcurve_eval(c, (float)f) - mean;
        a += v * sin(2.0 * 3.14159265358979 * freq * t);
        b += v * cos(2.0 * 3.14159265358979 * freq * t);
    }
    return (float)(2.0 * sqrt(a * a + b * b) / n);
}

static void f1_signal(FCurve* c, int n, float fps, float base, float a_low, float f_low, float a_high, float f_high) {
    fcurve_init(c, "", CH_LOC_X, NULL);
    for (int f = 0; f < n; f++) {
        double t = (double)f / fps;
        fcurve_insert(c, (float)f, (float)(base + a_low * sin(2.0 * 3.14159265358979 * f_low * t) +
                                           a_high * sin(2.0 * 3.14159265358979 * f_high * t)));
    }
}

static void test_butterworth(void) {
    printf("F1 I12: filtro Butterworth\n");
    const float fps = 24.0f;
    // Theory: gain = 1 / (1 + (tan(pi f / fs) / tan(pi fc / fs))^(2 order)); cutoff 2 Hz at 24 fps, order 2
    CHECK(nearf(butterworth_gain(0.5f, 2.0f, fps, 2), 0.99644f, 2e-4f) && nearf(butterworth_gain(8.0f, 2.0f, fps, 2), 0.000572f, 2e-5f) &&
              nearf(butterworth_gain(2.0f, 2.0f, fps, 2), 0.5f, 1e-5f),
          "ganho teórico (%g, %g, %g)", butterworth_gain(0.5f, 2.0f, fps, 2), butterworth_gain(8.0f, 2.0f, fps, 2),
          butterworth_gain(2.0f, 2.0f, fps, 2));
    // 2 + sin(0.5 Hz) + 0.3 sin(8 Hz), a key per frame for 10 s; measured on the middle 6 s (whole periods of both)
    FCurve c;
    f1_signal(&c, 241, fps, 2.0f, 1.0f, 0.5f, 0.3f, 8.0f);
    float low0 = f1_amplitude(&c, 48, 192, 0.5f, fps), high0 = f1_amplitude(&c, 48, 192, 8.0f, fps);
    CHECK(nearf(low0, 1.0f, 1e-3f) && nearf(high0, 0.3f, 1e-3f), "sinal de teste: amplitudes %g e %g", low0, high0);
    int changed = fcurve_butterworth(&c, 2.0f, fps, 2, 1.0f, false);
    float low = f1_amplitude(&c, 48, 192, 0.5f, fps), high = f1_amplitude(&c, 48, 192, 8.0f, fps);
    double mean = 0.0;
    for (int f = 48; f < 192; f++) mean += c.keys[f].value;
    mean /= 144.0;
    CHECK(changed == 241, "todas as keys filtradas (%d)", changed);
    printf("  medido (corte 2 Hz, 24 fps, ordem 2): 0,5 Hz %.5f (teoria 0,99644), 8 Hz %.6f (teoria %.6f), média %.5f\n", low, high,
           0.3f * 0.000572f, mean);
    CHECK(nearf(low, 0.99644f, 5e-3f), "0,5 Hz passa: amplitude %g (teoria 0,99644)", low);
    CHECK(high < 0.3f * 0.003f, "8 Hz cortado: amplitude %g (teoria %g)", high, 0.3f * 0.000572f);
    CHECK(nearf((float)mean, 2.0f, 2e-3f), "o nível médio fica (%g)", mean);
    fcurve_free(&c);
    // At the cutoff the amplitude halves (two passes of -3 dB), with any order
    for (int order = 2; order <= 8; order += 2) {
        f1_signal(&c, 241, fps, 0.0f, 1.0f, 2.0f, 0.0f, 1.0f);
        fcurve_butterworth(&c, 2.0f, fps, order, 1.0f, false);
        float a = f1_amplitude(&c, 48, 192, 2.0f, fps);
        CHECK(nearf(a, 0.5f, 0.01f), "ordem %d: no corte a amplitude cai à metade (%g)", order, a);
        fcurve_free(&c);
    }
    // Order 4 cuts more than order 2 just above the cutoff (3 Hz)
    float a2, a4;
    f1_signal(&c, 241, fps, 0.0f, 1.0f, 3.0f, 0.0f, 1.0f);
    fcurve_butterworth(&c, 2.0f, fps, 2, 1.0f, false);
    a2 = f1_amplitude(&c, 48, 192, 3.0f, fps);
    fcurve_free(&c);
    f1_signal(&c, 241, fps, 0.0f, 1.0f, 3.0f, 0.0f, 1.0f);
    fcurve_butterworth(&c, 2.0f, fps, 4, 1.0f, false);
    a4 = f1_amplitude(&c, 48, 192, 3.0f, fps);
    fcurve_free(&c);
    printf("  medido em 3 Hz: ordem 2 %.4f (teoria %.4f), ordem 4 %.4f (teoria %.4f)\n", a2, butterworth_gain(3.0f, 2.0f, fps, 2), a4,
           butterworth_gain(3.0f, 2.0f, fps, 4));
    CHECK(nearf(a2, butterworth_gain(3.0f, 2.0f, fps, 2), 0.01f) && nearf(a4, butterworth_gain(3.0f, 2.0f, fps, 4), 0.01f) && a4 < a2,
          "3 Hz: ordem 2 deixa %g (teoria %g), ordem 4 deixa %g (teoria %g)", a2, butterworth_gain(3.0f, 2.0f, fps, 2), a4,
          butterworth_gain(3.0f, 2.0f, fps, 4));
    // A constant and a ramp come out unchanged (no drift at the ends)
    float worst = 0.0f;
    fcurve_init(&c, "", CH_LOC_X, NULL);
    for (int f = 0; f < 100; f++) fcurve_insert(&c, (float)f, 3.25f);
    fcurve_butterworth(&c, 2.0f, fps, 4, 1.0f, false);
    for (int f = 0; f < 100; f++) worst = fmaxf(worst, fabsf(c.keys[f].value - 3.25f));
    CHECK(worst < 1e-5f, "constante fica igual (%g)", worst);
    fcurve_free(&c);
    worst = 0.0f;
    fcurve_init(&c, "", CH_LOC_X, NULL);
    for (int f = 0; f < 100; f++) fcurve_insert(&c, (float)f, 0.5f * (float)f - 7.0f);
    fcurve_butterworth(&c, 2.0f, fps, 2, 1.0f, false);
    for (int f = 0; f < 100; f++) worst = fmaxf(worst, fabsf(c.keys[f].value - (0.5f * (float)f - 7.0f)));
    CHECK(worst < 1e-3f, "rampa fica igual, pontas incluídas (%g)", worst);
    fcurve_free(&c);
    // Only the selected keys change; blend mixes with the old values
    f1_signal(&c, 121, fps, 0.0f, 1.0f, 0.5f, 0.3f, 8.0f);
    FCurve orig;
    fcurve_copy(&orig, &c);
    for (int i = 0; i < c.count; i++) c.keys[i].select = i >= 24 && i <= 96 ? KEY_SEL : 0;
    changed = fcurve_butterworth(&c, 2.0f, fps, 2, 1.0f, true);
    bool outside_same = true;
    float inside = 0.0f;
    for (int i = 0; i < c.count; i++) {
        if (i < 24 || i > 96) outside_same = outside_same && c.keys[i].value == orig.keys[i].value;
        else inside = fmaxf(inside, fabsf(c.keys[i].value - orig.keys[i].value));
    }
    CHECK(changed == 73 && outside_same && inside > 0.1f, "só as keys selecionadas mudam (%d, mudança máxima %g)", changed, inside);
    FCurve half;
    fcurve_copy(&half, &orig);
    for (int i = 0; i < half.count; i++) half.keys[i].select = i >= 24 && i <= 96 ? KEY_SEL : 0;
    fcurve_butterworth(&half, 2.0f, fps, 2, 0.5f, true);
    worst = 0.0f;
    for (int i = 24; i <= 96; i++) worst = fmaxf(worst, fabsf(half.keys[i].value - 0.5f * (orig.keys[i].value + c.keys[i].value)));
    CHECK(worst < 1e-5f, "mistura 0,5 fica a meio caminho (%g)", worst);
    fcurve_free(&half);
    fcurve_free(&orig);
    fcurve_free(&c);
}

static void test_resample(void) {
    printf("F1 I12: Resample\n");
    static const float kv[] = { 0, 0, 7, 3, 13, -2, 20, 4, 30, 9 };
    FCurve c;
    f1_keys(&c, kv, 5, HANDLE_AUTO_CLAMPED);
    float before[41];
    for (int i = 0; i <= 40; i++) before[i] = fcurve_eval(&c, 0.5f * (float)i);
    int made = fcurve_resample(&c, 0.0f, 20.0f, 2.0f);
    bool ok = made == 11 && c.count == 12;
    float worst = 0.0f;
    for (int i = 0; ok && i < 11; i++) {
        ok = nearf(c.keys[i].frame, 2.0f * (float)i, 1e-5f) && (c.keys[i].select & KEY_SEL);
        worst = fmaxf(worst, fabsf(c.keys[i].value - before[i * 4]));
    }
    CHECK(ok && worst < 1e-5f, "keys a cada 2 quadros com o valor que a curva tinha (%d keys, erro %g)", made, worst);
    CHECK(nearf(c.keys[11].frame, 30.0f, 1e-6f) && nearf(c.keys[11].value, 9.0f, 1e-6f) && !(c.keys[11].select & KEY_SEL),
          "a key fora do intervalo fica");
    // Between the new keys the curve stays close to the old one
    worst = 0.0f;
    for (int i = 0; i <= 40; i++) worst = fmaxf(worst, fabsf(fcurve_eval(&c, 0.5f * (float)i) - before[i]));
    printf("  medido: erro nas keys novas < 1e-5, entre elas (passo 2) %.4f\n", worst);
    CHECK(worst < 0.25f, "entre as keys a curva fica perto da original (%g)", worst);
    // The span of the selected keys, another step; a step that does not divide the span stops before its end
    made = fcurve_resample_selected(&c, 5.0f);
    CHECK(made == 5 && c.count == 6 && nearf(c.keys[1].frame, 5.0f, 1e-5f) && nearf(c.keys[4].frame, 20.0f, 1e-5f),
          "pelas keys selecionadas, passo 5 (%d keys)", made);
    made = fcurve_resample(&c, 0.0f, 20.0f, 6.0f);
    CHECK(made == 4 && nearf(c.keys[3].frame, 18.0f, 1e-5f) && nearf(c.keys[4].frame, 30.0f, 1e-5f), "passo 6 em 0..20: 0, 6, 12, 18 (%d)", made);
    float v1 = fcurve_eval(&c, 0.5f), v2 = fcurve_eval(&c, 1.5f);
    made = fcurve_resample(&c, 0.0f, 2.0f, 0.5f);
    CHECK(made == 5 && nearf(c.keys[1].frame, 0.5f, 1e-5f) && nearf(c.keys[1].value, v1, 1e-5f) && nearf(c.keys[3].value, v2, 1e-5f),
          "passo de meio quadro (%d)", made);
    CHECK(fcurve_resample(&c, 0.0f, 20.0f, 0.0f) == 0 && fcurve_resample(&c, 20.0f, 0.0f, 1.0f) == 0, "passo ou intervalo inválido não muda nada");
    fcurve_free(&c);
}

static void test_ghost_curves(void) {
    printf("F1 I12: curva fantasma (buffer)\n");
    Scene s;
    int emp, arm;
    ae_scene(&s, &emp, &arm); // the empty's loc X goes 1, 11, 21 at frames 1, 11, 21
    AnimFilter f = { false, -1, true, -1 };
    Action* ea = anim_object_action(&s, emp, 0, false);
    FCurve* cx = action_find_curve(ea, "", CH_LOC_X, NULL);
    cx->select = true;
    CurveGhosts g = { 0 };
    CHECK(curve_ghosts_store(&g, &s, &f, true) == 1 && g.items[0].object == emp && g.items[0].channel == CH_LOC_X, "guardar a curva selecionada");
    float orig[21];
    for (int i = 0; i < 21; i++) orig[i] = fcurve_eval(cx, (float)(i + 1));
    for (int k = 0; k < cx->count; k++) cx->keys[k].value += 5.0f;
    fcurve_handles_recalc(cx);
    float worst = 0.0f;
    for (int i = 0; i < 21; i++) worst = fmaxf(worst, fabsf(fcurve_eval(&g.items[0].copy, (float)(i + 1)) - orig[i]));
    CHECK(worst < 1e-6f, "o fantasma guarda a curva de antes (%g)", worst);
    CHECK(nearf(curve_ghost_max_diff(&s, &g.items[0], 1, 21), 5.0f, 1e-4f), "diferença do fantasma para a curva: %g",
          curve_ghost_max_diff(&s, &g.items[0], 1, 21));
    // The action's curves move in memory: the ghost still finds its curve
    for (int i = 0; i < 8; i++) {
        char prop[32];
        snprintf(prop, sizeof prop, "extra%d", i);
        action_ensure_curve(ea, "", CH_PROP, prop);
    }
    cx = action_find_curve(ea, "", CH_LOC_X, NULL);
    CHECK(curve_ghost_target(&s, &g.items[0]) == cx, "o fantasma acha a curva depois de a action crescer");
    CHECK(curve_ghosts_swap(&g, &s) == 1, "trocar");
    worst = 0.0f;
    for (int i = 0; i < 21; i++) worst = fmaxf(worst, fabsf(fcurve_eval(cx, (float)(i + 1)) - orig[i]));
    CHECK(worst < 1e-6f && nearf(curve_ghost_max_diff(&s, &g.items[0], 1, 21), 5.0f, 1e-4f), "trocar traz a curva de antes (%g)", worst);
    curve_ghosts_swap(&g, &s);
    CHECK(nearf(fcurve_eval(cx, 11.0f), orig[10] + 5.0f, 1e-5f), "trocar de novo volta à editada");
    // A curve that is gone: nothing to swap
    action_remove_curve(ea, action_curve_index(ea, "", CH_LOC_X, NULL));
    CHECK(curve_ghost_target(&s, &g.items[0]) == NULL && curve_ghosts_swap(&g, &s) == 0 && curve_ghost_max_diff(&s, &g.items[0], 1, 21) == 0.0f,
          "curva excluída: o fantasma não troca");
    CHECK(curve_ghosts_store(&g, &s, &f, false) == 8 + 2 + 6, "guardar todas as curvas (%d)", g.count);
    curve_ghosts_clear(&g);
    CHECK(g.count == 0 && g.items == NULL, "limpar");
    scene_clear(&s);
}

// The operators of the Graph Editor's menu work on the curves with selected keys of the filter.
static void test_studio_operators(void) {
    Scene s;
    int emp, arm;
    ae_scene(&s, &emp, &arm);
    AnimFilter f = { false, -1, true, -1 };
    FCurve* cx = action_find_curve(anim_object_action(&s, emp, 0, false), "", CH_LOC_X, NULL);
    fcurve_select_all(cx, true);
    int made = anim_keys_resample(&s, &f, 1.0f);
    CHECK(made == 21 && cx->count == 21, "Reamostrar pelo filtro: só a curva com keys selecionadas (%d)", made);
    int changed = anim_keys_butterworth(&s, &f, 2.0f, 24.0f, 2, 1.0f);
    const FCurve* cy = action_find_curve_c(anim_object_action(&s, emp, 0, false), "", CH_LOC_Y, NULL);
    CHECK(changed == 21 && cy->count == 3, "Butterworth pelo filtro (%d keys); as outras curvas ficam", changed);
    scene_clear(&s);
}

// --- I10: ghosts of the deformed mesh and the editable motion path ------------------------------------------------------

// An armature ("Bone", plus the connected child "tip") with a plane skinned to "Bone"; the bone's location is keyed
// 0 at frame 1 and (0, 0, 2) at frame 11 (linear: z = 0.2 per frame).
static void f1_rig_scene(Scene* s, int* arm, int* plane) {
    scene_init_empty(s);
    *arm = scene_add_armature(s, v3(0, 0, 0));
    Armature* a = object_armature(s, &s->objects[*arm]);
    int tip = armature_add_bone(a, "tip", a->bones[0].tail, v3_add(a->bones[0].tail, v3(0, 0, 1)));
    armature_set_bone_parent(a, tip, 0, true);
    armature_update(a);
    *plane = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    Object* po = &s->objects[*plane];
    Mesh* m = &s->meshes[po->mesh];
    int g = mesh_vgroup_add(m, a->bones[0].name);
    for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, g, v, 1.0f);
    mesh_weights_changed(m);
    po->deform_modifier = true;
    po->deform_armature = *arm;
    a = object_armature(s, &s->objects[*arm]);
    a->bones[0].loc = v3(0, 0, 0);
    anim_key_bone(s, *arm, 0, 1.0f, KEY_LOC, 0, 0);
    a->bones[0].loc = v3(0, 0, 2);
    anim_key_bone(s, *arm, 0, 11.0f, KEY_LOC, 0, 0);
    Action* act = anim_object_action(s, *arm, 0, false);
    for (int c = 0; c < act->curve_count; c++)
        for (int k = 0; k < act->curves[c].count; k++) act->curves[c].keys[k].interp = INTERP_LINEAR;
    s->frame_current = 6;
    anim_evaluate_scene(s, 6.0f);
    scene_evaluate(s, -1);
}

static void test_mesh_ghosts(void) {
    printf("F1 I10: fantasma da malha deformada\n");
    Scene s;
    int arm, plane;
    f1_rig_scene(&s, &arm, &plane);
    Armature* a = object_armature(&s, &s.objects[arm]);
    int objs[8];
    CHECK(mesh_ghost_objects(&s, arm, objs, 8) == 1 && objs[0] == plane, "as malhas que a armature deforma");
    CHECK(mesh_ghost_objects(&s, plane, objs, 8) == 1 && objs[0] == plane, "uma malha é o próprio fantasma");
    // The bone's location is local to the bone: find the world direction it moves the mesh along from two real poses.
    const Mesh* em = object_eval_mesh(&s, &s.objects[plane]);
    vec3 at6 = mat4_mul_point(object_matrix(&s.objects[plane]), em->co[em->loops[em->face_start[0]]]);
    anim_evaluate_scene(&s, 11.0f);
    scene_evaluate(&s, -1);
    em = object_eval_mesh(&s, &s.objects[plane]);
    vec3 at11 = mat4_mul_point(object_matrix(&s.objects[plane]), em->co[em->loops[em->face_start[0]]]);
    anim_evaluate_scene(&s, 1.0f);
    scene_evaluate(&s, -1);
    em = object_eval_mesh(&s, &s.objects[plane]);
    vec3 at1 = mat4_mul_point(object_matrix(&s.objects[plane]), em->co[em->loops[em->face_start[0]]]);
    anim_evaluate_scene(&s, 6.0f);
    scene_evaluate(&s, -1);
    CHECK(nearf(v3_len(v3_sub(at11, at1)), 2.0f, 1e-4f) && nearf(v3_len(v3_sub(at6, at1)), 1.0f, 1e-4f),
          "a malha segue o osso: %g de 1 a 11, %g de 1 a 6", v3_len(v3_sub(at11, at1)), v3_len(v3_sub(at6, at1)));
    // An unkeyed edit of the pose (the animator is posing): the ghosts must leave it alone.
    float w0 = a->bones[1].quat[0];
    a->bones[1].quat[0] = 0.5f;
    int frames[3] = { 1, 11, 3 };
    MeshGhosts g;
    bool ok = mesh_ghosts_build(&s, arm, frames, 3, 0, -1, &g);
    CHECK(ok && g.count == 3 && g.stride == 1 && g.ghosts[0].tri_count == 2 && g.ghosts[0].frame == 1 && g.ghosts[1].frame == 11,
          "três fantasmas, 2 triângulos cada (%d)", ok ? g.ghosts[0].tri_count : -1);
    if (ok) {
        printf("  medido: fantasma x malha real nos quadros 1 e 11: %.6f e %.6f\n", v3_len(v3_sub(g.ghosts[0].tri[0], at1)),
               v3_len(v3_sub(g.ghosts[1].tri[0], at11)));
        CHECK(v3_len(v3_sub(g.ghosts[0].tri[0], at1)) < 1e-4f && v3_len(v3_sub(g.ghosts[1].tri[0], at11)) < 1e-4f,
              "o fantasma de cada quadro é a malha deformada daquele quadro (erros %g e %g)", v3_len(v3_sub(g.ghosts[0].tri[0], at1)),
              v3_len(v3_sub(g.ghosts[1].tri[0], at11)));
        vec3 want3 = v3_add(at1, v3_scale(v3_sub(at11, at1), 0.2f));
        CHECK(v3_len(v3_sub(g.ghosts[2].tri[0], want3)) < 1e-4f, "quadro 3: 20%% do caminho (erro %g)", v3_len(v3_sub(g.ghosts[2].tri[0], want3)));
        // every triangle of a ghost moved by the same amount (the whole plane follows the bone)
        float worst = 0.0f;
        for (int t = 0; t < g.ghosts[0].tri_count * 3; t++)
            worst = fmaxf(worst, v3_len(v3_sub(v3_sub(g.ghosts[1].tri[t], g.ghosts[0].tri[t]), v3_sub(at11, at1))));
        CHECK(worst < 1e-4f, "todos os vértices do fantasma se deslocam igual (%g)", worst);
    }
    mesh_ghosts_free(&g);
    em = object_eval_mesh(&s, &s.objects[plane]);
    vec3 now = mat4_mul_point(object_matrix(&s.objects[plane]), em->co[em->loops[em->face_start[0]]]);
    CHECK(s.frame_current == 6 && v3_len(v3_sub(now, at6)) < 1e-4f && a->bones[1].quat[0] == 0.5f,
          "a cena volta ao quadro atual e a pose sem key fica (erro %g)", v3_len(v3_sub(now, at6)));
    a->bones[1].quat[0] = w0;
    // The triangle budget: every n-th triangle
    int sphere = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(3, 0, 0));
    int total = 0;
    const Mesh* sm = &s.meshes[s.objects[sphere].mesh];
    for (uint32_t f = 0; f < sm->face_count; f++) total += (int)sm->face_size[f] - 2;
    ok = mesh_ghosts_build(&s, sphere, frames, 1, 100, -1, &g);
    CHECK(ok && g.stride == (total + 99) / 100 && g.ghosts[0].tri_count <= 100 && g.ghosts[0].tri_count >= 100 / 2,
          "orçamento de triângulos: %d de %d (1 a cada %d)", ok ? g.ghosts[0].tri_count : -1, total, g.stride);
    mesh_ghosts_free(&g);
    int emp = scene_add_empty(&s, v3(0, 0, 0));
    CHECK(!mesh_ghosts_build(&s, emp, frames, 1, 0, -1, &g) && g.count == 0, "objeto sem malha: sem fantasma");
    scene_clear(&s);
}

static float f1_key_value(Scene* s, int object, const char* bone, int channel, float frame) {
    const Action* act = anim_object_action(s, object, 0, false);
    const FCurve* c = act ? action_find_curve_c(act, bone, channel, NULL) : NULL;
    int k = c ? fcurve_find_key(c, frame) : -1;
    return k >= 0 ? c->keys[k].value : -9999.0f;
}

static vec3 f1_point_at(Scene* s, int object, int bone, float frame) {
    anim_evaluate_scene(s, frame);
    scene_update_world(s);
    vec3 p = motion_trail_point(s, object, bone);
    anim_evaluate_scene(s, (float)s->frame_current);
    scene_update_world(s);
    return p;
}

static void test_motion_trail(void) {
    printf("F1 I10: caminho de movimento editável\n");
    // An object under a rotated, scaled parent: keys at 1, 11 and 21.
    Scene s;
    scene_init_empty(&s);
    int par = scene_add_empty(&s, v3(1, 2, 3));
    s.objects[par].rot = v3(0.3f, -0.4f, 0.9f);
    s.objects[par].scale = v3(2, 2, 2);
    int e = scene_add_empty(&s, v3(0, 0, 0));
    scene_update_world(&s);
    scene_set_parent(&s, e, par, PARENT_OBJECT, "", PARENT_SET_OBJECT);
    for (int f = 1; f <= 21; f += 10) {
        s.objects[e].loc = v3((float)f * 0.1f, 0, 0);
        anim_key_object(&s, e, (float)f, KEY_LOC, 0, 0);
    }
    s.frame_current = 5;
    anim_evaluate_scene(&s, 5.0f);
    scene_update_world(&s);
    float k1 = f1_key_value(&s, e, "", CH_LOC_X, 1.0f), k21 = f1_key_value(&s, e, "", CH_LOC_X, 21.0f);
    float k11 = f1_key_value(&s, e, "", CH_LOC_X, 11.0f);
    vec3 before = f1_point_at(&s, e, -1, 11.0f);
    vec3 target = v3_add(before, v3(0.5f, -1.25f, 2.0f));
    int r = motion_trail_move_key(&s, e, -1, 11, target, 0);
    vec3 after = f1_point_at(&s, e, -1, 11.0f);
    CHECK(r == TRAIL_MOVE_LOCATION && v3_len(v3_sub(after, target)) < 1e-4f, "o ponto do quadro 11 vai para onde foi arrastado (erro %g)",
          v3_len(v3_sub(after, target)));
    printf("  medido: ponto do objeto a %.6f do alvo; key X do quadro 11 de %g para %g\n", v3_len(v3_sub(after, target)), k11,
           f1_key_value(&s, e, "", CH_LOC_X, 11.0f));
    CHECK(fabsf(f1_key_value(&s, e, "", CH_LOC_X, 11.0f) - k11) > 0.01f && f1_key_value(&s, e, "", CH_LOC_X, 1.0f) == k1 &&
              f1_key_value(&s, e, "", CH_LOC_X, 21.0f) == k21,
          "só a key do quadro 11 muda (de %g para %g)", k11, f1_key_value(&s, e, "", CH_LOC_X, 11.0f));
    const FCurve* cx = action_find_curve_c(anim_object_action(&s, e, 0, false), "", CH_LOC_X, NULL);
    CHECK(cx->count == 3 && s.frame_current == 5, "nenhuma key nova; o quadro atual fica");
    // The same key again (a drag is many steps): absolute, not accumulated
    r = motion_trail_move_key(&s, e, -1, 11, target, 0);
    CHECK(r == TRAIL_MOVE_LOCATION && v3_len(v3_sub(f1_point_at(&s, e, -1, 11.0f), target)) < 1e-4f, "repetir o passo não acumula");
    // A locked layer changes nothing
    s.layers[0].lock = true;
    CHECK(motion_trail_move_key(&s, e, -1, 11, before, 0) == TRAIL_MOVE_NONE && v3_len(v3_sub(f1_point_at(&s, e, -1, 11.0f), target)) < 1e-4f,
          "camada travada: nada muda");
    s.layers[0].lock = false;
    // On an additive layer above: the key goes to that layer, solved so the result is the position
    int layer = anim_layer_add(&s, "Ajuste", LAYER_ADDITIVE);
    vec3 target2 = v3_add(target, v3(-1, 0.5f, 0.25f));
    float base11 = f1_key_value(&s, e, "", CH_LOC_X, 11.0f); // the base layer's key (f1_key_value reads layer 0)
    r = motion_trail_move_key(&s, e, -1, 11, target2, layer);
    const Action* la = anim_object_action(&s, e, layer, false);
    const FCurve* lx = la ? action_find_curve_c(la, "", CH_LOC_X, NULL) : NULL;
    CHECK(r == TRAIL_MOVE_LOCATION && v3_len(v3_sub(f1_point_at(&s, e, -1, 11.0f), target2)) < 1e-3f,
          "numa camada aditiva o resultado também chega (erro %g)", v3_len(v3_sub(f1_point_at(&s, e, -1, 11.0f), target2)));
    CHECK(f1_key_value(&s, e, "", CH_LOC_X, 11.0f) == base11 && lx && fcurve_find_key(lx, 11.0f) >= 0,
          "a key foi para a camada ativa; a da camada base fica");
    scene_clear(&s);

    // Bones: a free root bone is translated, a connected child turns about its head.
    int arm, plane;
    f1_rig_scene(&s, &arm, &plane);
    Armature* a = object_armature(&s, &s.objects[arm]);
    s.objects[arm].loc = v3(2, -1, 0.5f);
    s.objects[arm].rot = v3(0.2f, 0.1f, -0.7f);
    scene_update_world(&s);
    anim_evaluate_scene(&s, 6.0f);
    before = f1_point_at(&s, arm, 0, 11.0f);
    target = v3_add(before, v3(0.75f, 0.5f, -0.4f));
    r = motion_trail_move_key(&s, arm, 0, 11, target, 0);
    CHECK(r == TRAIL_MOVE_LOCATION && v3_len(v3_sub(f1_point_at(&s, arm, 0, 11.0f), target)) < 1e-4f,
          "osso livre: a ponta vai para a posição (erro %g)", v3_len(v3_sub(f1_point_at(&s, arm, 0, 11.0f), target)));
    printf("  medido: ponta do osso livre a %.6f do alvo\n", v3_len(v3_sub(f1_point_at(&s, arm, 0, 11.0f), target)));
    CHECK(f1_key_value(&s, arm, a->bones[0].name, CH_LOC_X, 1.0f) == 0.0f && f1_key_value(&s, arm, a->bones[0].name, CH_LOC_Y, 1.0f) == 0.0f &&
              f1_key_value(&s, arm, a->bones[0].name, CH_LOC_Z, 1.0f) == 0.0f,
          "a key do quadro 1 do osso fica");
    // the connected child "tip": keyed in rotation at 11, then aimed
    anim_key_bone(&s, arm, 1, 11.0f, KEY_ROT, 0, 0);
    anim_evaluate_scene(&s, 11.0f);
    scene_update_world(&s);
    vec3 head = mat4_mul_point(object_matrix(&s.objects[arm]), bone_pose_head(&a->bones[1]));
    float len = v3_len(v3_sub(motion_trail_point(&s, arm, 1), head));
    anim_evaluate_scene(&s, 6.0f);
    scene_update_world(&s);
    vec3 aim = v3_add(head, v3(1.5f, 0.3f, 0.2f)); // farther than the bone is long
    r = motion_trail_move_key(&s, arm, 1, 11, aim, 0);
    vec3 tip_now = f1_point_at(&s, arm, 1, 11.0f);
    vec3 want = v3_add(head, v3_scale(v3_norm(v3_sub(aim, head)), len));
    printf("  medido: ponta do osso conectado a %.6f do ponto na direção do alvo\n", v3_len(v3_sub(tip_now, want)));
    CHECK(r == TRAIL_MOVE_ROTATION && v3_len(v3_sub(tip_now, want)) < 1e-3f,
          "osso conectado: gira em torno da cabeça e aponta para a posição (erro %g)", v3_len(v3_sub(tip_now, want)));
    CHECK(motion_trail_move_key(&s, arm, 99, 11, aim, 0) == TRAIL_MOVE_NONE && motion_trail_move_key(&s, -1, -1, 11, aim, 0) == TRAIL_MOVE_NONE,
          "alvo inválido: nada");
    scene_clear(&s);
}

static void test_f1_anim_all(void) {
    test_channel_sets();
    test_stepped_preview();
    test_plateau();
    test_butterworth();
    test_resample();
    test_ghost_curves();
    test_studio_operators();
    test_mesh_ghosts();
    test_motion_trail();
}

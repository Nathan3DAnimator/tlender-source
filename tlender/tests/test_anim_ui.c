// Tests of the animator's tools by stage (subchat AN-B; included by test_core.c after test_animtl.c, whose scene helpers
// it uses; `tlender_tests anim-ui` runs only these): the layout of the animation bars (anim_ui.h: no tool on two bars,
// every stage with tools in sight, every tool with what it does and how to use it), the record of what the bars drew
// (two bars drawing the same tool in a frame are caught), the stage following the tools, the exact value typed in the
// sliders, the pie's shortcut free in the Blender keymap, and the new key tools (interpolation, tangents, smoothing) on
// the selected keys or, with none selected, the keys at the frame.
#include "anim_ui.h"

static void test_anim_ui_layout(void) {
    printf("ferramentas do animador: layout das barras\n");
    char err[4096];
    int n = anim_ui_layout_check(err, sizeof err);
    CHECK(n == 0, "layout das barras sem problemas (%d):\n%s", n, err);
    int sight[ASTAGE_COUNT] = { 0 }, flyout[ASTAGE_COUNT] = { 0 }, bars[ABAR_COUNT] = { 0 };
    for (int i = 0; i < anim_ui_tool_count(); i++) {
        const AnimUiTool* t = anim_ui_tool(i);
        bars[t->bar]++;
        if (t->bar != ABAR_ANIM_TIMELINE) continue;
        if (t->frequent) sight[t->stage]++;
        else flyout[t->stage]++;
    }
    for (int s = 0; s < ASTAGE_WORK_COUNT; s++) {
        CHECK(sight[s] >= 3, "etapa %s: %d ferramentas à vista", anim_ui_stage_name(s), sight[s]);
        CHECK(flyout[s] >= 1, "etapa %s: as raras no menu ▾ (%d)", anim_ui_stage_name(s), flyout[s]);
        CHECK(anim_ui_stage_hint(s)[0] != '\0', "etapa %s com a dica da barra de status", anim_ui_stage_name(s));
    }
    for (int b = 0; b < ABAR_COUNT; b++) CHECK(bars[b] > 0, "barra %s com ferramentas", anim_ui_bar_name(b));
    // the ones the request names, each in its stage
    static const struct { const char* id; int stage; } want[] = {
        { "block.pose_copy", ASTAGE_BLOCK },  { "block.poselib", ASTAGE_BLOCK },   { "block.mirror_anim", ASTAGE_BLOCK },
        { "block.key_keyframe", ASTAGE_BLOCK }, { "spline.blend", ASTAGE_SPLINE }, { "spline.interp", ASTAGE_SPLINE },
        { "spline.handles", ASTAGE_SPLINE },  { "spline.overlap", ASTAGE_SPLINE }, { "spline.stagger", ASTAGE_SPLINE },
        { "polish.reduce", ASTAGE_POLISH },   { "polish.smooth", ASTAGE_POLISH },  { "polish.retime", ASTAGE_POLISH },
        { "polish.motion_check", ASTAGE_POLISH },
    };
    for (size_t i = 0; i < sizeof want / sizeof want[0]; i++) {
        const AnimUiTool* t = anim_ui_find(want[i].id);
        CHECK(t && t->stage == want[i].stage, "%s na etapa %s", want[i].id, anim_ui_stage_name(want[i].stage));
    }
    // the blend slider lives on the Animation Timeline, the Graph Editor only stands in for it
    const AnimUiTool* blend = anim_ui_find("spline.blend");
    CHECK(blend && blend->bar == ABAR_ANIM_TIMELINE && blend->fallback_bar == ABAR_GRAPH, "mistura: na linha do tempo, reserva no gráfico");
    CHECK(anim_ui_find("nao.existe") == NULL && anim_ui_index(NULL) == -1, "id desconhecido");
}

static void test_anim_ui_drawn(void) {
    printf("ferramentas do animador: o que as barras desenharam\n");
    char err[512];
    anim_ui_frame_begin(1001);
    anim_ui_drawn("spline.blend", ABAR_ANIM_TIMELINE);
    anim_ui_drawn("spline.blend", ABAR_GRAPH); // a tool on two bars in the same frame
    anim_ui_drawn("graph.normalize", ABAR_GRAPH);
    anim_ui_drawn("spline.interp", ABAR_ANIM_TIMELINE);
    anim_ui_drawn("spline.interp", ABAR_PIE); // the pie only points at it
    anim_ui_frame_begin(1002);
    CHECK(anim_ui_frame_duplicates(err, sizeof err) == 1 && strstr(err, "spline.blend"), "a mistura em duas barras é acusada (%s)", err);
    CHECK(anim_ui_drawn_last_frame("spline.blend", ABAR_ANIM_TIMELINE), "desenhada na linha do tempo no quadro anterior");
    CHECK(!anim_ui_drawn_last_frame("polish.reduce", ABAR_ANIM_TIMELINE), "não desenhada");
    anim_ui_drawn("spline.blend", ABAR_ANIM_TIMELINE);
    anim_ui_drawn("graph.normalize", ABAR_GRAPH);
    anim_ui_drawn("ds.only_sel", ABAR_DOPESHEET);
    anim_ui_drawn("nla.only_sel", ABAR_NLA); // the same option name in two editors: each its own
    anim_ui_frame_begin(1002); // same frame: nothing changes
    anim_ui_frame_begin(1003);
    CHECK(anim_ui_frame_duplicates(err, sizeof err) == 0, "sem repetição (%s)", err);
}

static void test_anim_ui_stage(void) {
    printf("ferramentas do animador: a etapa segue a ferramenta\n");
    anim_ui_set_stage(ASTAGE_BLOCK);
    anim_ui_used("polish.reduce");
    CHECK(anim_ui_stage() == ASTAGE_POLISH, "redutor: Polir");
    anim_ui_used("view.onion"); // an option of the view: the stage stays
    CHECK(anim_ui_stage() == ASTAGE_POLISH, "onion skin não muda a etapa");
    anim_ui_used("review.playblast"); // review is not a stage of the work
    CHECK(anim_ui_stage() == ASTAGE_POLISH, "playblast não muda a etapa");
    anim_ui_used("spline.blend");
    CHECK(anim_ui_stage() == ASTAGE_SPLINE, "mistura: Spline");
    anim_ui_set_stage(ASTAGE_VIEW);
    CHECK(anim_ui_stage() == ASTAGE_SPLINE, "Vista não é etapa de trabalho");
    anim_ui_set_stage(ASTAGE_BLOCK);
    CHECK(anim_ui_stage() == ASTAGE_BLOCK, "Bloquear");
    for (int s = 0; s < ASTAGE_COUNT; s++) CHECK((anim_ui_stage_color(s) >> 24) == 0xFF, "cor opaca da etapa %d", s);
}

static void test_anim_ui_typed(void) {
    printf("ferramentas do animador: valor exato digitado\n");
    static const struct { const char* in; bool ok; float v; } cases[] = {
        { "75", true, 75.0f },  { "-20", true, -20.0f }, { "12.5", true, 12.5f }, { "12,5", true, 12.5f }, { "0", true, 0.0f },
        { "", false, 0.0f },    { "-", false, 0.0f },    { ".", false, 0.0f },    { "1-2", false, 0.0f },  { "a5", false, 0.0f },
        { "120", true, 120.0f },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        float v = -999.0f;
        bool ok = anim_ui_typed_percent(cases[i].in, &v);
        CHECK(ok == cases[i].ok && (!ok || fabsf(v - cases[i].v) < 1e-5f), "\"%s\" -> %d %.2f", cases[i].in, ok, v);
    }
}

static void test_anim_ui_pie_key(void) {
    printf("ferramentas do animador: atalho do menu de pizza\n");
    Keymap km;
    keymap_default(&km);
    KmChord want;
    CHECK(keymap_parse_chord("Alt+K", &want), "Alt+K lido");
    CHECK(km.chord[KM_ANIM_PIE][0].key == want.key && km.chord[KM_ANIM_PIE][0].mods == want.mods, "menu do animador: Alt+K");
    CHECK(keymap_action_context(KM_ANIM_PIE) == KMC_WINDOW, "menu do animador em todo lugar (a entrada filtra o editor)");
    int clash = 0;
    for (int a = 0; a < KM_ACTION_COUNT; a++) {
        if (a == KM_ANIM_PIE) continue;
        for (int s = 0; s < KM_SLOTS; s++)
            if (km.chord[a][s].key == want.key && km.chord[a][s].mods == want.mods) {
                printf("    Alt+K também em %s\n", keymap_action_id((KmAction)a));
                clash++;
            }
    }
    CHECK(clash == 0, "Alt+K livre no keymap do Blender (%d)", clash);
}

static void test_anim_ui_key_tools(void) {
    printf("ferramentas do animador: interpolação, tangentes e suavizar\n");
    Scene s;
    int e = atl_scene(&s);
    AnimFilter f = atl_filter();
    FCurve* c = atl_curve(&s, e, "", CH_LOC_X);
    CHECK(c && c->count == 3, "curva com 3 keys");
    if (!c) return;
    // none selected: the keys at the frame (location X, Y and Z are keyed)
    atl_deselect(c);
    int n = at_set_interp(&s, &f, 11.0f, INTERP_CONSTANT);
    CHECK(n == 3 && c->keys[1].interp == INTERP_CONSTANT && c->keys[0].interp == INTERP_BEZIER && c->keys[2].interp == INTERP_BEZIER,
          "interpolação só nas keys do quadro, X/Y/Z (%d)", n);
    CHECK(!c->keys[1].select, "a key do quadro volta desmarcada");
    // selected: those
    c->keys[0].select = KEY_SEL;
    c->keys[2].select = KEY_SEL;
    n = at_set_interp(&s, &f, 11.0f, INTERP_LINEAR);
    CHECK(n == 2 && c->keys[0].interp == INTERP_LINEAR && c->keys[2].interp == INTERP_LINEAR && c->keys[1].interp == INTERP_CONSTANT,
          "interpolação nas selecionadas (%d)", n);
    CHECK(at_set_interp(&s, &f, 11.0f, INTERP_COUNT) == 0, "interpolação inválida não muda nada");
    n = at_set_handles(&s, &f, 11.0f, HANDLE_VECTOR);
    CHECK(n == 2 && c->keys[0].hl == HANDLE_VECTOR && c->keys[2].hr == HANDLE_VECTOR && c->keys[1].hl != HANDLE_VECTOR,
          "tangentes nas selecionadas (%d)", n);
    atl_deselect(c);
    n = at_set_handles(&s, &f, 11.0f, HANDLE_FREE);
    CHECK(n == 3 && c->keys[1].hl == HANDLE_FREE && c->keys[1].hr == HANDLE_FREE, "tangentes na key do quadro (%d)", n);
    // smooth: the middle key toward its neighbors' average (0, 3, 10: 0.25*0 + 0.5*3 + 0.25*10 = 4)
    atl_deselect(c);
    n = at_smooth(&s, &f, 11.0f, 1.0f);
    CHECK(n == 3 && fabsf(c->keys[1].value - 4.0f) < 1e-4f && c->keys[0].value == 0.0f && c->keys[2].value == 10.0f,
          "suavizar a key do quadro: %.3f", c->keys[1].value);
    CHECK(at_smooth(&s, &f, 50.0f, 1.0f) == 0, "nenhuma key no quadro 50: nada");
    scene_clear(&s);
}

static void test_anim_ui_all(void) {
    test_anim_ui_layout();
    test_anim_ui_drawn();
    test_anim_ui_stage();
    test_anim_ui_typed();
    test_anim_ui_pie_key();
    test_anim_ui_key_tools();
}

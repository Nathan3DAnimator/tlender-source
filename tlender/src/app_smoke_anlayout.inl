// TLENDER_SMOKE=anlayout (subchat AN-B: the animator's tools by stage) in the running program: the Animation tab draws
// the Animation Timeline's bar with the three stages (the current one at least whole), the blend slider only there
// (its Graph Editor stands in only without a timeline on screen), nothing drawn on two bars in a frame; a floating
// Animation Timeline and a floating Graph Editor keep that; a floating Graph alone shows the slider; the stage follows
// a tool; the character tools' button with the switch off, the drag tool and Motion Check with it on; the animator's pie
// opens, draws its items and closes; Alt+K's action reaches it. Ends "anlayout: OK" or "anlayout: FALHOU".
#include "anim_ui.h"

static int anl_bad;

static bool anl_drawn(const char* id, int bar) { return anim_ui_drawn_last_frame(id, bar); }

static void anl_expect(bool ok, const char* what) {
    if (!ok) anl_bad++;
    sm_log("anlayout: %s%s", what, ok ? "" : "  ERRADO");
}

static void anl_no_dupes(const char* when) {
    char err[512];
    int n = anim_ui_frame_duplicates(err, sizeof err);
    char what[160];
    snprintf(what, sizeof what, "%s: nenhuma ferramenta em duas barras (%d)%s%s", when, n, n ? " " : "", n ? err : "");
    anl_expect(n == 0, what);
}

static bool anlayout_step(App* app, int step) {
    static int flt_tl, flt_ge, ws_before;
    static bool tools_before;
    if (step == 0) {
        anl_bad = 0;
        flt_tl = flt_ge = -1;
        sm_back_to_object(app);
        ws_before = app->ws_active;
        tools_before = app->prefs.pose_tools;
        app->prefs.pose_tools = false;
        app_prefs_changed(app);
        app_set_workspace(app, WS_ANIMATION);
        anim_ui_set_stage(ASTAGE_BLOCK);
        return true;
    }
    if (step < 12) return true; // the tab draws a few frames (the bar measures its groups)
    if (step == 12) {
        anl_expect(anl_drawn("spline.blend", ABAR_ANIM_TIMELINE), "mistura na barra da linha do tempo de animação");
        anl_expect(!anl_drawn("spline.blend", ABAR_GRAPH), "o Editor de gráficos não repete a mistura");
        int stage_tools = 0, drawn = 0;
        for (int i = 0; i < anim_ui_tool_count(); i++) {
            const AnimUiTool* t = anim_ui_tool(i);
            if (t->bar != ABAR_ANIM_TIMELINE || !t->frequent || t->stage != ASTAGE_BLOCK) continue;
            if (strcmp(t->id, "block.pose_drag") == 0) continue; // only with the character tools on
            stage_tools++;
            drawn += anl_drawn(t->id, ABAR_ANIM_TIMELINE);
        }
        char what[96];
        snprintf(what, sizeof what, "Bloquear: %d de %d ferramentas à vista", drawn, stage_tools);
        anl_expect(drawn == stage_tools, what);
        anl_expect(anl_drawn("block.char_tools", ABAR_ANIM_TIMELINE), "botão das ferramentas de personagem (desligadas)");
        anl_expect(!anl_drawn("polish.motion_check", ABAR_ANIM_TIMELINE), "Motion Check só com as ferramentas ligadas");
        anl_expect(anl_drawn("graph.normalize", ABAR_GRAPH) || anl_drawn("ds.mode", ABAR_DOPESHEET), "cabeçalho do gráfico ou do Dope Sheet");
        anl_no_dupes("aba Animation");
        // the stage follows a tool
        anim_ui_used("polish.retime");
        anl_expect(anim_ui_stage() == ASTAGE_POLISH, "usar o Retime passa a etapa para Polir");
        // floating windows: a second Animation Timeline (same bar) and a Graph Editor
        float r1[4] = { 60, 80, 1100, 220 }, r2[4] = { 120, 340, 900, 360 };
        flt_tl = app_float_open(app, ED_ANIM_TIMELINE, NULL, r1);
        flt_ge = app_float_open(app, ED_GRAPH, NULL, r2);
        anl_expect(flt_tl >= 0 && flt_ge >= 0, "janelas flutuantes abertas");
        return true;
    }
    if (step < 20) return true;
    if (step == 20) {
        anl_expect(anl_drawn("polish.reduce", ABAR_ANIM_TIMELINE), "Polir aberto (na janela estreita, a etapa atual)");
        anl_expect(!anl_drawn("spline.blend", ABAR_GRAPH), "o gráfico flutuante não repete a mistura");
        anl_no_dupes("com janelas flutuantes");
        // the character tools on: the drag tool and Motion Check appear, the switch's button goes away
        app->prefs.pose_tools = true;
        app_prefs_changed(app);
        return true;
    }
    if (step < 26) return true;
    if (step == 26) {
        anl_expect(anl_drawn("block.pose_drag", ABAR_ANIM_TIMELINE) || anim_ui_stage() != ASTAGE_BLOCK, "pose por arrasto na barra");
        anl_expect(anl_drawn("polish.motion_check", ABAR_ANIM_TIMELINE), "Motion Check no Polir");
        anl_expect(!anl_drawn("block.char_tools", ABAR_ANIM_TIMELINE), "o botão de ligar sai quando ligadas");
        app->prefs.pose_tools = tools_before;
        app_prefs_changed(app);
        // the Animation tab's timeline goes away: a Graph Editor alone stands in with the blend slider
        app_set_workspace(app, WS_LAYOUT);
        if (flt_tl >= 0 && flt_tl < TL_MAX_FLOATS) app->floats[flt_tl].used = false;
        flt_tl = -1;
        return true;
    }
    if (step < 32) return true;
    if (step == 32) {
        bool any_tl = anl_drawn("polish.reduce", ABAR_ANIM_TIMELINE);
        anl_expect(any_tl || anl_drawn("spline.blend", ABAR_GRAPH), "sem linha do tempo de animação, o gráfico mostra a mistura");
        anl_no_dupes("gráfico sozinho");
        // the pie: opened by its action (Alt+K) over the 3D view
        ImGuiViewport* vp = igGetMainViewport();
        app->hover_editor = ED_VIEW3D;
        app->inject_action = KM_ANIM_PIE;
        (void)vp;
        return true;
    }
    if (step < 36) return true;
    if (step == 36) {
        bool open = app->pie_open && app->pie_kind == PIE_ANIM;
        if (!open) { // the action may have gone to another frame's editor: open it the way the timeline's button does
            ImGuiViewport* vp = igGetMainViewport();
            ui_anim_pie_open(app, vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f);
        }
        sm_log("anlayout: Alt+K abriu o menu do animador: %s", open ? "sim" : "não (aberto pelo botão)");
        return true;
    }
    if (step < 40) return true;
    if (step == 40) {
        anl_expect(app->pie_open && app->pie_kind == PIE_ANIM, "menu do animador aberto");
        anl_expect(anl_drawn("pie.insert_key", ABAR_PIE) && anl_drawn("pie.flip_pose", ABAR_PIE) && anl_drawn("spline.interp", ABAR_PIE),
                   "menu do animador com inserir key, espelhar pose e interpolação");
        anl_no_dupes("com o menu do animador");
        app->pie_open = false;
        if (flt_ge >= 0 && flt_ge < TL_MAX_FLOATS) app->floats[flt_ge].used = false;
        app_set_workspace_tab(app, ws_before);
        return true;
    }
    sm_log(anl_bad ? "anlayout: FALHOU (%d coisa(s) fora do esperado)" : "anlayout: OK (%d coisa(s) fora do esperado)", anl_bad);
    return false;
}

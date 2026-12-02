// The in-app tests of the plan items AM31 (the rig's controls and the character picker) and AM30 (the interface
// modes) of the optional Pose by dragging tool, included at the end of app_smoke.c after app_smoke_rigout.inl (they
// use the fd_ helpers of app_smoke_posedrag.inl).
//
// TLENDER_SMOKE=f2picker (AM31): the generated auto-rig in Pose Mode with the character picker and the rig panel open.
// With the tool off the picker's Alt + click is not taken; on, it pins the handle of the control clicked (an FK
// control, a limb's IK control, its pole, the torso), a pinned handle holds while another is dragged, the rig panel
// draws the tool's section and the handles take the colors the rig gives its controls.

static int fp_bone(const Armature* a, const char* name) { return armature_find_bone(a, name); }

static bool f2picker_step(App* app, int step) {
    static int bad, base_pos, rig, flt, panel0, side_tab;
    static bool was_on, side_open;
    Scene* s = &app->scene;
    PoseDrag* d = ui_posedrag_state();
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        was_on = app->prefs.pose_tools;
        side_open = app->view.side.open;
        side_tab = app->view.side.tab;
        app->prefs.pose_tools = true;
        posemotion_set_enabled(true);
        app_add_metarig(app, METARIG_HUMAN);
        app_set_object_selection(app, s->object_count - 1, false);
        app_autorig_generate(app);
        rig = -1;
        for (int i = 0; i < s->object_count; i++) {
            const Armature* ar = object_armature(s, &s->objects[i]);
            if (ar && ar->autorig_rig) rig = i;
        }
        if (rig >= 0) {
            app_set_object_selection(app, rig, false);
            app_set_mode(app, MODE_POSE);
        }
        bool ok = rig >= 0 && app->mode == MODE_POSE && ui_posedrag_prepare(app);
        ui_posedrag_set_on(app, false);
        float r[4] = { 60, 90, 420, 560 };
        flt = app_float_open(app, ED_PICKER, NULL, r);
        app->view.side.open = true;
        app->view.side.tab = SIDE_RIGPANEL;
        panel0 = ui_posedrag_rig_panel_drawn();
        Armature* a = rig >= 0 ? object_armature(s, &s->objects[rig]) : NULL;
        // the tool off: the picker keeps its click and marks nothing
        bool refused = a && !ui_posedrag_picker_click(app, a, fp_bone(a, "hand_fk.L")) && !ui_posedrag_picker_pinned(app, a, fp_bone(a, "hand_fk.L")) &&
                       posedrag_pin_count(d) == 0;
        ok = ok && refused && flt >= 0;
        if (!ok) bad++;
        sm_log("f2picker: auto-rig no Modo Pose, Seletor de personagem e Painel de rig abertos; com a ferramenta desligada o Alt + clique do seletor não é tomado%s",
               ok ? "" : "  ERRADO");
        return true;
    }
    Armature* a = rig >= 0 && rig < s->object_count ? object_armature(s, &s->objects[rig]) : NULL;
    if (!a || !a->charmap) {
        sm_log("f2picker: FALHOU (sem o rig)");
        return false;
    }
    if (step == 1) {
        int drawn = ui_posedrag_rig_panel_drawn() - panel0;
        ui_posedrag_set_on(app, true);
        // Alt + click in the picker on: an FK control, a leg's IK control, its pole, the torso; and a control with no handle
        bool c1 = ui_posedrag_picker_click(app, a, fp_bone(a, "hand_fk.L")), c2 = ui_posedrag_picker_click(app, a, fp_bone(a, "foot_ik.R"));
        bool c3 = ui_posedrag_picker_click(app, a, fp_bone(a, "thigh_pole.L")), c4 = ui_posedrag_picker_click(app, a, fp_bone(a, "torso"));
        bool c5 = ui_posedrag_picker_click(app, a, fp_bone(a, "root"));
        bool pins = d->pin[PH_HAND_L] && d->pin[PH_FOOT_R] && d->pin[PH_KNEE_L] && d->pin[PH_HIPS] && posedrag_pin_count(d) == 4;
        bool marked = ui_posedrag_picker_pinned(app, a, fp_bone(a, "hand_fk.L")) && ui_posedrag_picker_pinned(app, a, fp_bone(a, "foot_ik.R")) &&
                      !ui_posedrag_picker_pinned(app, a, fp_bone(a, "hand_fk.R"));
        // a second click frees: the knee and the hips go free again
        ui_posedrag_picker_click(app, a, fp_bone(a, "thigh_pole.L"));
        ui_posedrag_picker_click(app, a, fp_bone(a, "torso"));
        int left = posedrag_pin_count(d);
        // the pinned hand holds while the other is dragged
        vec3 hand = fd_handle(a, PH_HAND_L);
        float e = fd_drag(app, a, PH_HAND_R, v3(0.25f, -0.3f, -0.2f));
        float held = v3_len(v3_sub(fd_handle(a, PH_HAND_L), hand));
        bool ok = drawn > 0 && c1 && c2 && c3 && c4 && !c5 && pins && marked && left == 2 && e < 0.005f && held < 0.0005f;
        if (!ok) bad++;
        sm_log("f2picker: seção da ferramenta no Painel de rig desenhada %d vezes; pinos pelo seletor: hand_fk.L, foot_ik.R, thigh_pole.L e torso prendem mão, pé, joelho e quadril (4 pinos), root não tem alça; segundo clique solta (%d pinos); a mão presa mexeu %.4f mm enquanto a outra foi ao alvo (%.2f mm)%s",
               drawn, left, held * 1000.0f, e * 1000.0f, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 2) {
        // the handles take the color the rig gives the control; a control with the default colors keeps the tool's own
        int from_rig = 0, same = 0;
        for (int h = 0; h < PH_COUNT; h++) {
            unsigned col;
            if (!ui_posedrag_handle_color(app, h, &col)) continue;
            from_rig++;
            int c = poserig_control(a, a->charmap, posehandle_role(a->charmap, h));
            float n[3], sel[3], act[3];
            if (c >= 0 && bone_display_colors(&a->bones[c], true, n, sel, act) && col == COL32(n[0] * 255.0f, n[1] * 255.0f, n[2] * 255.0f, 235)) same++;
        }
        // a control given another color set: its handle follows
        int c = poserig_control(a, a->charmap, CR_HAND_L);
        int old = c >= 0 ? a->bones[c].color : 0;
        unsigned before = 0, after = 0;
        bool had = ui_posedrag_handle_color(app, PH_HAND_L, &before);
        if (c >= 0) a->bones[c].color = old == 5 ? 6 : 5;
        bool has = ui_posedrag_handle_color(app, PH_HAND_L, &after);
        if (c >= 0) a->bones[c].color = old;
        bool ok = same == from_rig && has && (!had || after != before);
        if (!ok) bad++;
        sm_log("f2picker: %d de %d alças com a cor que o rig dá ao controle (%d conferem); trocar a cor do controle da mão troca a cor da alça%s", from_rig, PH_COUNT, same,
               ok ? "" : "  ERRADO");
        return true;
    }
    ui_posedrag_unpin_all(app);
    ui_posedrag_set_on(app, false);
    amr_float_close(app, flt);
    app->view.side.open = side_open;
    app->view.side.tab = side_tab;
    app->prefs.pose_tools = was_on;
    posemotion_set_enabled(was_on);
    sm_back_to_object(app);
    app_undo_goto(app, base_pos);
    sm_log(bad ? "f2picker: FALHOU (%d coisa(s) fora do esperado)" : "f2picker: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f2modes (AM30): the tool's entries in the interface modes. A human meta-rig in Pose Mode, in the
// Blender profile and in the Maya one. With the pose tools off no entry is drawn anywhere; on, the 3D view's toolbar
// has the tool's button (in Maya's Tool Box strip), Maya's Shelf has it in the Animation tab and its Channel Box shows
// the handle's channels, the Pose menu has one more entry (and every entry it had before), and the handle's menu
// pins, mirrors and resets. The last line says "f2modes: OK" or "f2modes: FALHOU".
static struct {
    int count;
    bool has_tool;
    char first[64];
} g_fm;

static void fm_menu(void* user, const char* path, const char* item, IconId icon, int action, bool enabled) {
    (void)user, (void)path, (void)icon, (void)action, (void)enabled;
    if (!g_fm.count) snprintf(g_fm.first, sizeof g_fm.first, "%s", item);
    g_fm.count++;
    // (the menus are collected with the labels as written in the code, whatever the language of the interface)
    if (strcmp(item, "Pose por arrasto") == 0 || strcmp(item, TR("Pose por arrasto")) == 0) g_fm.has_tool = true;
}

static int fm_pose_menu(App* app, bool* has_tool) {
    g_fm.count = 0;
    g_fm.has_tool = false;
    int id = ui_menu_find("pose");
    if (id >= 0) ui_menu_collect(app, id, fm_menu, NULL);
    *has_tool = g_fm.has_tool;
    return g_fm.count;
}

static bool f2modes_step(App* app, int step) {
    static int bad, base_pos, obj, items_off;
    static int c0[5];
    static bool was_on;
    static Prefs* before; // the user's preferences, put back whole at the end (as the other profile phases do)
    Scene* s = &app->scene;
    int c[5];
    ui_posedrag_mode_counts(&c[0], &c[1], &c[2], &c[3], &c[4]);
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        was_on = app->prefs.pose_tools;
        // the profiles' memory in a folder of the test, not the user's; the user's preferences kept to put back
        interface_preset_set_user_root("tlender_smoke_perfis");
        for (int i = 0; i < UIP_COUNT; i++) interface_preset_memory_clear(i);
        ui_tabs_to_prefs(app);
        before = malloc(sizeof *before);
        if (!before) return false;
        *before = app->prefs;
        if (app->prefs.ui_preset != UIP_MAYA) app_ui_profile_switch(app, UIP_MAYA);
        app->prefs.pose_tools = false;
        posemotion_set_enabled(false);
        ui_posedrag_set_on(app, false);
        app_add_metarig(app, METARIG_HUMAN);
        obj = s->object_count - 1;
        app_set_object_selection(app, obj, false);
        app_set_mode(app, MODE_POSE);
        memcpy(c0, c, sizeof c0);
        bool ok = app->mode == MODE_POSE && app->prefs.ui_preset == UIP_MAYA;
        if (!ok) bad++;
        sm_log("f2modes: perfil Maya, meta-rig humano no Modo Pose, ferramentas de pose desligadas%s", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 1) {
        // off, in the Maya profile: no entry was drawn in the frames since; the Pose menu is what it is
        bool tool;
        items_off = fm_pose_menu(app, &tool);
        bool ok = memcmp(c, c0, sizeof c0) == 0 && !tool && items_off > 5 && !ui_posedrag_toggle(app) && !ui_posedrag_handle_action(app, PH_HAND_L, 0);
        if (!ok) bad++;
        sm_log("f2modes: desligado (Maya): nenhuma entrada desenhada na Tool Box, na Shelf, no Channel Box nem no menu; o menu Pose tem %d itens, sem o da ferramenta%s", items_off,
               ok ? "" : "  ERRADO");
        app->prefs.pose_tools = true;
        posemotion_set_enabled(true);
        memcpy(c0, c, sizeof c0);
        return true;
    }
    if (step == 2) {
        // on, the tool still switched off: the button is in the Tool Box (the toolbar in the strip) and in the Shelf's
        // Animation tab (the test opens that tab); the Pose menu has its entries and one more
        bool tool;
        int items = fm_pose_menu(app, &tool);
        bool box = c[0] > c0[0] && ui_strips_tool_box_frames() > 0;
        bool ok = box && tool && items > items_off;
        if (!ok) bad++;
        sm_log("f2modes: ligado (Maya): botão da ferramenta na Tool Box (%d quadros); menu Pose com %d itens (eram %d), o da ferramenta entre eles%s", c[0] - c0[0], items, items_off,
               ok ? "" : "  ERRADO");
        // the Shelf on its Animation tab
        const struct Strip* shelf = ui_strips_find(STRIP_SHELF);
        for (int t = 0; shelf && t < ui_shelf_tab_count(shelf); t++)
            if (strcmp(ui_shelf_tab_name(shelf, t), "Animation") == 0) ui_shelf_tab_pick(app, shelf, t);
        // the tool goes on by its one action (what the Tool Box button, the Shelf button and the menu entry call)
        bool on = ui_posedrag_toggle(app);
        if (!on || !ui_posedrag_on(app)) bad++;
        memcpy(c0, c, sizeof c0);
        return true;
    }
    Armature* a = obj >= 0 && obj < s->object_count ? object_armature(s, &s->objects[obj]) : NULL;
    if (step == 3) {
        // the Shelf's Animation tab and the Channel Box drew the tool's entries; the handle's menu actions
        bool shelf = c[1] > c0[1], channel = c[2] > c0[2];
        PoseDrag* d = ui_posedrag_state();
        bool pin = ui_posedrag_handle_action(app, PH_HAND_L, 0) && d->pin[PH_HAND_L];
        bool feet = ui_posedrag_handle_action(app, PH_HAND_L, 3) && posedrag_pin_count(d) == 3;
        bool free_all = ui_posedrag_handle_action(app, PH_HAND_L, 4) && posedrag_pin_count(d) == 0;
        float e = a ? fd_drag(app, a, PH_HAND_L, v3(-0.2f, -0.25f, 0.1f)) : 1.0f;
        bool mirrored = ui_posedrag_handle_action(app, PH_HAND_L, 1);
        // the right forearm points where the left one does, mirrored in X
        float sym = 1.0f;
        if (a) {
            const Bone* bl = &a->bones[charmap_bone(a, a->charmap, CR_FOREARM_L)];
            const Bone* br = &a->bones[charmap_bone(a, a->charmap, CR_FOREARM_R)];
            vec3 dl = v3_norm(v3_sub(bone_pose_tail(bl), bone_pose_head(bl))), dr = v3_norm(v3_sub(bone_pose_tail(br), bone_pose_head(br)));
            sym = v3_len(v3_sub(dr, v3(-dl.x, dl.y, dl.z)));
        }
        bool reset = ui_posedrag_handle_action(app, PH_HAND_L, 2);
        ui_posedrag_set_active_handle(PH_FOOT_R);
        bool ok = shelf && channel && pin && feet && free_all && e < 0.01f && mirrored && sym < 0.01f && reset && ui_posedrag_active_handle() == PH_FOOT_R;
        if (!ok) bad++;
        sm_log("f2modes: Maya: botões na aba Animation da Shelf (%d quadros) e a alça no Channel Box (%d quadros); menu da alça: prender, travar os pés, soltar tudo, espelhar (o outro antebraço a %.4f do espelho) e voltar a região%s",
               c[1] - c0[1], c[2] - c0[2], sym, ok ? "" : "  ERRADO");
        app_ui_profile_switch(app, UIP_BLENDER);
        memcpy(c0, c, sizeof c0);
        return true;
    }
    if (step == 4) {
        // the Blender profile: the button in the 3D view's toolbar (T), the tab in the side panel (N), the Pose menu's entry
        bool tool;
        int items = fm_pose_menu(app, &tool);
        bool ok = app->prefs.ui_preset == UIP_BLENDER && c[0] > c0[0] && tool && ui_posedrag_available(app) && items > items_off;
        if (!ok) bad++;
        sm_log("f2modes: perfil Blender: botão na barra de ferramentas da vista 3D (%d quadros), a aba Pose por arrasto no painel N, a entrada no menu Pose (%d itens)%s",
               c[0] - c0[0], items, ok ? "" : "  ERRADO");
        return true;
    }
    ui_posedrag_unpin_all(app);
    ui_posedrag_set_on(app, false);
    sm_back_to_object(app);
    app_undo_goto(app, base_pos);
    for (int i = 0; i < UIP_COUNT; i++) interface_preset_memory_clear(i);
    tl_remove_empty_dir("tlender_smoke_perfis/presets/interface_memoria");
    tl_remove_empty_dir("tlender_smoke_perfis/presets");
    tl_remove_empty_dir("tlender_smoke_perfis");
    interface_preset_set_user_root(NULL);
    app_prefs_apply(app, before); // the profile and everything else as the user had it
    free(before);
    before = NULL;
    app->open_ui_preset_confirm = 0;
    app->prefs.pose_tools = was_on;
    posemotion_set_enabled(was_on);
    sm_log(bad ? "f2modes: FALHOU (%d coisa(s) fora do esperado)" : "f2modes: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

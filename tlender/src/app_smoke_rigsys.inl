// In-app test phase of the rig systems (rig_systems.h), included at the end of app_smoke.c.
//
// TLENDER_SMOKE=f2rigsys: an armature with Auto-Rig Pro's public names (controls "c_*", deforming bones that copy
// them) made in the open program; the Pose by dragging tab prepares it (the system recognized, every main role, the
// FK controls), the left hand dragged lands on its target through the controls, the tab and the correspondence
// screen are drawn, and the screen's guide defines the character again from 7 bones. Everything is undone at the end.
// Ends "f2rigsys: OK" or "f2rigsys: FALHOU".
#include "rig_systems.h"

static void smr_bone(Armature* a, const char* name, vec3 h, vec3 t, const char* parent, bool deform, const char* copy) {
    int b = armature_add_bone(a, name, h, t);
    if (b < 0) return;
    int p = parent ? armature_find_bone(a, parent) : -1;
    if (p >= 0) armature_set_bone_parent(a, b, p, false);
    a->bones[b].deform = deform;
    if (copy) {
        int c = bone_constraint_add(&a->bones[b], deform && strcmp(name, "root.x") == 0 ? CON_COPY_TRANSFORMS : CON_COPY_ROTATION);
        if (c >= 0) snprintf(a->bones[b].cons[c].target, sizeof a->bones[b].cons[c].target, "%s", copy);
    }
}

static int smr_build(App* app) {
    Scene* s = &app->scene;
    int obj = scene_add_armature(s, v3(3.0f, 0, 0));
    Armature* a = obj >= 0 ? object_armature(s, &s->objects[obj]) : NULL;
    if (!a) return -1;
    snprintf(s->objects[obj].name, sizeof s->objects[obj].name, "Rig_ARP_teste");
    snprintf(a->bones[0].name, sizeof a->bones[0].name, "c_traj");
    a->bones[0].head = v3(0, 0, 0), a->bones[0].tail = v3(0, 0.4f, 0), a->bones[0].deform = false;
    static const struct { const char* c; const char* d; float h[3], t[3]; const char* cp; const char* dp; } B[] = {
        { "c_root_master.x", NULL, { 0, 0, 1.0f }, { 0, 0.3f, 1.0f }, "c_traj", NULL },
        { "c_root.x", "root.x", { 0, 0, 1.0f }, { 0, 0, 1.1f }, "c_root_master.x", NULL },
        { "c_spine_01.x", "spine_01.x", { 0, 0, 1.1f }, { 0, 0, 1.25f }, "c_root_master.x", "root.x" },
        { "c_spine_02.x", "spine_02.x", { 0, 0, 1.25f }, { 0, 0, 1.4f }, "c_spine_01.x", "spine_01.x" },
        { "c_neck.x", "neck.x", { 0, 0, 1.4f }, { 0, 0, 1.5f }, "c_spine_02.x", "spine_02.x" },
        { "c_head.x", "head.x", { 0, 0, 1.5f }, { 0, 0, 1.7f }, "c_neck.x", "neck.x" },
        { "c_shoulder.l", "shoulder.l", { 0.03f, 0, 1.38f }, { 0.17f, 0, 1.38f }, "c_spine_02.x", "spine_02.x" },
        { "c_arm_fk.l", "arm_stretch.l", { 0.17f, 0, 1.38f }, { 0.45f, 0.01f, 1.38f }, "c_shoulder.l", "shoulder.l" },
        { "c_forearm_fk.l", "forearm_stretch.l", { 0.45f, 0.01f, 1.38f }, { 0.70f, 0, 1.38f }, "c_arm_fk.l", "arm_stretch.l" },
        { "c_hand_fk.l", "hand.l", { 0.70f, 0, 1.38f }, { 0.80f, 0, 1.38f }, "c_forearm_fk.l", "forearm_stretch.l" },
        { "c_shoulder.r", "shoulder.r", { -0.03f, 0, 1.38f }, { -0.17f, 0, 1.38f }, "c_spine_02.x", "spine_02.x" },
        { "c_arm_fk.r", "arm_stretch.r", { -0.17f, 0, 1.38f }, { -0.45f, 0.01f, 1.38f }, "c_shoulder.r", "shoulder.r" },
        { "c_forearm_fk.r", "forearm_stretch.r", { -0.45f, 0.01f, 1.38f }, { -0.70f, 0, 1.38f }, "c_arm_fk.r", "arm_stretch.r" },
        { "c_hand_fk.r", "hand.r", { -0.70f, 0, 1.38f }, { -0.80f, 0, 1.38f }, "c_forearm_fk.r", "forearm_stretch.r" },
        { "c_thigh_fk.l", "thigh_stretch.l", { 0.1f, 0, 1.0f }, { 0.1f, -0.03f, 0.55f }, "c_root.x", "root.x" },
        { "c_leg_fk.l", "leg_stretch.l", { 0.1f, -0.03f, 0.55f }, { 0.1f, 0, 0.1f }, "c_thigh_fk.l", "thigh_stretch.l" },
        { "c_foot_fk.l", "foot.l", { 0.1f, 0, 0.1f }, { 0.1f, -0.15f, 0.02f }, "c_leg_fk.l", "leg_stretch.l" },
        { "c_thigh_fk.r", "thigh_stretch.r", { -0.1f, 0, 1.0f }, { -0.1f, -0.03f, 0.55f }, "c_root.x", "root.x" },
        { "c_leg_fk.r", "leg_stretch.r", { -0.1f, -0.03f, 0.55f }, { -0.1f, 0, 0.1f }, "c_thigh_fk.r", "thigh_stretch.r" },
        { "c_foot_fk.r", "foot.r", { -0.1f, 0, 0.1f }, { -0.1f, -0.15f, 0.02f }, "c_leg_fk.r", "leg_stretch.r" },
        { "c_hand_ik.l", NULL, { 0.70f, 0, 1.38f }, { 0.80f, 0, 1.38f }, "c_traj", NULL },
        { "c_foot_ik.l", NULL, { 0.1f, 0, 0.1f }, { 0.1f, -0.15f, 0.02f }, "c_traj", NULL },
    };
    for (size_t i = 0; i < sizeof B / sizeof B[0]; i++)
        smr_bone(a, B[i].c, v3(B[i].h[0], B[i].h[1], B[i].h[2]), v3(B[i].t[0], B[i].t[1], B[i].t[2]), B[i].cp, false, NULL);
    for (size_t i = 0; i < sizeof B / sizeof B[0]; i++)
        if (B[i].d) smr_bone(a, B[i].d, v3(B[i].h[0], B[i].h[1], B[i].h[2]), v3(B[i].t[0], B[i].t[1], B[i].t[2]), B[i].dp, true, B[i].c);
    armature_update(a);
    scene_update_world(s);
    return obj;
}

static bool f2rigsys_step(App* app, int step) {
    static int bad, base_pos, obj;
    static bool was_on, side_open;
    static int side_tab;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        was_on = app->prefs.pose_tools;
        side_open = app->view.side.open;
        side_tab = app->view.side.tab;
        app->prefs.pose_tools = true;
        posemotion_set_enabled(true);
        obj = smr_build(app);
        bool ok = obj >= 0;
        if (ok) {
            app_set_object_selection(app, obj, false);
            app_set_mode(app, MODE_POSE);
            ok = app->mode == MODE_POSE;
        }
        if (!ok) bad++;
        sm_log("f2rigsys: rig com os nomes do Auto-Rig Pro montado no programa e no Modo Pose%s", ok ? "" : "  ERRADO");
        return ok;
    }
    Armature* a = obj >= 0 && obj < s->object_count ? object_armature(s, &s->objects[obj]) : NULL;
    if (!a) {
        sm_log("f2rigsys: FALHOU (sem o rig)");
        return false;
    }
    if (step == 1) { // the tab prepares it
        bool prepared = ui_posedrag_prepare(app);
        ui_posedrag_set_on(app, true);
        app->view.side.open = true;
        app->view.side.tab = SIDE_POSEDRAG;
        const CharMap* m = a->charmap;
        bool ok = prepared && m && strcmp(m->convention, "autorigpro") == 0 && charmap_missing_main(m, NULL, 0) == 0 &&
                  strcmp(m->roles[CR_HAND_L].control, "c_hand_fk.l") == 0 && ui_posedrag_on(app);
        if (!ok) bad++;
        sm_log("f2rigsys: Preparar personagem: sistema %s, faltam %d papéis principais, mão E posada por %s%s", m ? m->convention : "-",
               m ? charmap_missing_main(m, NULL, 0) : -1, m ? m->roles[CR_HAND_L].control : "-", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 2) { // a drag of the left hand through the controls
        vec3 p;
        float q[4];
        posedrag_handle_place(a, a->charmap, PH_HAND_L, &p, q);
        vec3 target = v3_add(p, v3(0.05f, -0.12f, 0.18f));
        int pos0 = app->undo_pos;
        bool dragged = ui_posedrag_drag(app, PH_HAND_L, target, NULL);
        vec3 now;
        posedrag_handle_place(a, a->charmap, PH_HAND_L, &now, q);
        float err = v3_len(v3_sub(now, target));
        int ctrl = armature_find_bone(a, "c_arm_fk.l");
        float turned = ctrl >= 0 ? fabsf(a->bones[ctrl].quat[0] - 1.0f) : 0.0f;
        bool ok = dragged && err < 2e-3f && turned > 1e-4f && app->undo_pos == pos0 + 1;
        if (!ok) bad++;
        sm_log("f2rigsys: arrastar a mão E: %.2f mm do alvo, c_arm_fk.l girou, um passo de desfazer%s", err * 1000.0f, ok ? "" : "  ERRADO");
        ui_charmap_screen_open(app, obj); // drawn in the next frames with the tab
        return true;
    }
    if (step == 3) { // the guide: 7 bones
        ui_charmap_screen_guide_start(app, obj);
        static const char* const picks[CHARMAP_GUIDE_COUNT] = { "root.x", "spine_02.x", "head.x", "arm_stretch.l", "hand.l", "thigh_stretch.l", "foot.l" };
        int picked = 0;
        for (int i = 0; i < CHARMAP_GUIDE_COUNT; i++) picked += ui_charmap_screen_guide_pick(app, a, armature_find_bone(a, picks[i]));
        const CharMap* m = a->charmap;
        bool ok = picked == CHARMAP_GUIDE_COUNT && !ui_charmap_screen_guide_active() && m && charmap_missing_main(m, NULL, 0) == 0 &&
                  charmap_bone(a, m, CR_FOREARM_R) == armature_find_bone(a, "forearm_stretch.r") && ui_charmap_screen_is_open();
        if (!ok) bad++;
        sm_log("f2rigsys: guia passo a passo: %d ossos escolhidos, faltam %d papéis principais, antebraço D completado pelo espelho%s", picked,
               m ? charmap_missing_main(m, NULL, 0) : -1, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 4) {
        bool drawn = ui_charmap_screen_draw_count() > 0;
        if (!drawn) bad++;
        sm_log("f2rigsys: tela de correspondência e aba desenhadas%s", drawn ? "" : "  ERRADO");
        return true;
    }
    ui_charmap_screen_close();
    ui_posedrag_set_on(app, false);
    app->view.side.open = side_open;
    app->view.side.tab = side_tab;
    sm_back_to_object(app);
    app_undo_goto(app, base_pos);
    app->prefs.pose_tools = was_on;
    posemotion_set_enabled(was_on);
    sm_log(bad ? "f2rigsys: FALHOU (%d coisa(s) fora do esperado)" : "f2rigsys: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

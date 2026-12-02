// TLENDER_SMOKE=rgretarget (RG7: the Retarget window) in the running program, used as a user does, with Preferences >
// Animation > Pose and motion OFF: a generated human rig is the character; File > Import of an RGB MoCap FBX
// (tests/data/fbx/rgbmocap/exmr_a_ref.fbx) opens the Retarget window by itself with the clip as the source (its
// reference frame left out, its rest taken as neutral); the rig is picked as the target; the live preview poses it
// (scrubbed through the clip, the feet planned as the bake); a role is selected and adjusted; "Compare rest"; then
// "Bake" into a new action, whose keys give the preview's pose. TLENDER_SMOKE_SHOT_DIR=<folder>: pictures of the Tlender
// window alone (PrintWindow: even behind another window) rgretarget_<n>.png; TLENDER_SMOKE_HOLD_S=<s> keeps each moment. Ends
// "rgretarget: OK" or "rgretarget: FALHOU".
#include "io_formats.h"
#include "retarget_job.h"

static void rgretarget_shot(App* app, const char* name) {
    const char* dir = getenv("TLENDER_SMOKE_SHOT_DIR");
    if (!dir) return;
    // only the Tlender window, as the compositor has it (PrintWindow): nothing of the other windows on the screen, and the
    // foreground is not taken from whoever is using the computer
    int w = 0, h = 0;
    uint8_t* rgba = bugreport_capture_window_content(app->window, &w, &h);
    if (!rgba) {
        sm_log("rgretarget: sem foto (%s): a janela não pôde ser lida", name);
        return;
    }
    char path[1200];
    snprintf(path, sizeof path, "%s/rgretarget_%s.png", dir, name);
    png_write_rgba(path, rgba, w, h);
    free(rgba);
    sm_log("rgretarget: foto %s", path);
}

static vec3 rgr_head(const Armature* a, int role) {
    int b = a && a->charmap ? charmap_bone(a, a->charmap, role) : -1;
    return b >= 0 ? bone_pose_head(&a->bones[b]) : v3(0, 0, 0);
}

static bool rgretarget_step(App* app, int step) {
    (void)step;
    static int stage = 0, bad = 0, rig = -1, src = -1, base_pos, frame0, mid;
    static bool was_on;
    static double hold_until = 0, hold_s = -1;
    static vec3 preview_pose[CR_COUNT];
    static const char* shot; // a picture asked for: taken once the window has drawn what the stage did
    Scene* s = &app->scene;
    RetargetJob* j = ui_retarget_job(app);
    if (hold_s < 0) {
        const char* h = getenv("TLENDER_SMOKE_HOLD_S");
        hold_s = h ? atof(h) : 0.0;
    }
    if (tl_time_seconds() < hold_until) return true;
    if (shot) {
        rgretarget_shot(app, shot);
        shot = NULL;
    }
    Armature* ra = rig >= 0 && rig < s->object_count ? object_armature(s, &s->objects[rig]) : NULL;
    Armature* sa = src >= 0 && src < s->object_count ? object_armature(s, &s->objects[src]) : NULL;
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        app_set_workspace(app, WS_ANIMATION); // a 3D view and the timeline: the preview in sight
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        frame0 = s->frame_current;
        was_on = app->prefs.pose_tools;
        app->prefs.pose_tools = false; // the window does not need the pose tools
        posemotion_set_enabled(false);
        rig = p3_human_rig(app, NULL);
        bool ok = rig >= 0;
        if (!ok) bad++;
        sm_log("rgretarget: personagem: rig humano gerado (objeto %d); Preferências > Pose e movimento desligado%s", rig, ok ? "" : "  ERRADO");
        stage++;
        return true;
    }
    case 1: {
        // File > Import > FBX of an RGB MoCap clip: the window offers itself
        char path[1024];
        const IoFormat* f = NULL;
        bool found = sma_data("fbx/rgbmocap/exmr_a_ref.fbx", path, sizeof path) && (f = io_format_for_path(path)) != NULL;
        int first = s->object_count;
        bool imported = false;
        if (found) {
            IoImportOptions o;
            io_format_defaults(f, &o, NULL);
            imported = app_import_format(app, f->id, path, &o, NULL, NULL, 0);
        }
        src = -1;
        for (int i = first; imported && i < s->object_count; i++)
            if (object_armature(s, &s->objects[i])) src = i;
        bool ok = imported && src >= 0 && ui_retarget_window_is_open() && j->src == src && j->rgbmocap && j->reference_frame && j->params.source_rest_neutral;
        if (!ok) bad++;
        sm_log("rgretarget: FBX do RGB MoCap importado (%s): armature %d; janela Retarget %s, origem %d, RGB MoCap %d, quadro de referência %d fora, "
               "repouso neutro %d; intervalo %d a %d; destino adivinhado %d%s",
               found ? "achado" : "NÃO ACHADO", src, ui_retarget_window_is_open() ? "aberta sozinha" : "NÃO ABRIU", j->src, j->rgbmocap, j->reference_frame,
               j->params.source_rest_neutral, j->frame_start, j->frame_end, j->dst, ok ? "" : "  ERRADO");
        stage++;
        return true;
    }
    case 2: {
        // the character is picked as the target, the source put beside it
        bool ok = ui_retarget_choose_target(app, rig) && rtjob_ready(j, s);
        ui_retarget_source_beside(app, rig);
        // the two in sight: everything else hidden, both selected and framed
        for (int i = 0; i < s->object_count; i++) // the default cube and the meta-rig the rig was generated from
            if (i != src && i != rig) s->objects[i].hide = true;
        app_set_object_selection(app, src, false);
        app_set_object_selection(app, rig, true);
        app_frame_selected(app);
        scene_select_only(s, rig);
        // the rig's deforming bones shown with its controls: the pose reads in the pictures
        Armature* rga = object_armature(s, &s->objects[rig]);
        for (int c = 0; rga && c < rga->collection_count; c++)
            if (strstr(rga->collections[c].name, "DEF") || strstr(rga->collections[c].name, "Deform")) rga->collections[c].visible = true;
        if (!ok) bad++;
        sm_log("rgretarget: destino escolhido: %s (objeto %d), origem posta ao lado%s", rig >= 0 ? s->objects[rig].name : "-", rig, ok ? "" : "  ERRADO");
        stage++;
        hold_until = tl_time_seconds() + 0.3; // a few frames: the window starts the preview by itself
        return true;
    }
    case 3: {
        // the preview started by itself, with the feet planned; scrubbed to the middle of the clip
        bool on = ui_retarget_preview_on() && ui_retarget_preview_target() == rig && ui_retarget_preview_planned();
        vec3 h0 = rgr_head(ra, CR_HIPS), hand0 = rgr_head(ra, CR_HAND_L);
        mid = (j->frame_start + j->frame_end) / 2;
        for (int f = j->frame_start; f <= mid; f++) { // scrubbed through the clip as playing it would
            app_set_frame(app, f);
            ui_retarget_tick(app);
        }
        ra = object_armature(s, &s->objects[rig]);
        float moved = v3_len(v3_sub(rgr_head(ra, CR_HAND_L), hand0));
        for (int r = CR_HIPS; r < CR_COUNT; r++) preview_pose[r] = rgr_head(ra, r);
        int counts[RTJ_ROLE_STATE_COUNT];
        rtjob_role_counts(s, rig, src, counts);
        bool ok = on && moved > 0.001f && ui_retarget_window_draw_count() > 0 && counts[RTJ_ROLE_OK] > 20;
        if (!ok) bad++;
        sm_log("rgretarget: prévia ao vivo %s (pés planejados %s); no quadro %d a mão E andou %.1f mm (quadril em %.2f %.2f %.2f); destino: %d papéis "
               "verdes, %d amarelos, %d vermelhos%s",
               on ? "ligada sozinha" : "NÃO LIGOU", ui_retarget_preview_planned() ? "sim" : "não", mid, moved * 1000.0f, h0.x, h0.y, h0.z,
               counts[RTJ_ROLE_OK], counts[RTJ_ROLE_DOUBT], counts[RTJ_ROLE_MISSING], ok ? "" : "  ERRADO");
        shot = "1_janela_previa";
        hold_until = tl_time_seconds() + fmax(hold_s, 0.4);
        stage++;
        return true;
    }
    case 4: {
        // "Collapse": only the preview, the scrub and Bake; the 3D view shows the character in the source's pose
        ui_retarget_window_set_compact(true);
        sm_log("rgretarget: janela recolhida: a vista 3D mostra a prévia");
        shot = "2_previa_recolhida";
        hold_until = tl_time_seconds() + fmax(hold_s, 0.4);
        stage++;
        return true;
    }
    case 5: {
        ui_retarget_window_set_compact(false);
        // a role selected on the target and adjusted: the head turns, the preview follows
        ui_retarget_window_select_role(CR_HEAD);
        ui_retarget_window_pick_side(1);
        float q0[4], q1[4];
        int hb = charmap_bone(ra, ra->charmap, CR_HEAD);
        charpose_bone_rotation(&ra->bones[hb], false, q0);
        rtjob_set_offset(j, CR_HEAD, 0.0f, 0.0f, 25.0f);
        ui_retarget_preview_refresh(app, true);
        ra = object_armature(s, &s->objects[rig]);
        charpose_bone_rotation(&ra->bones[hb], false, q1);
        float d = fabsf(q0[0] * q1[0] + q0[1] * q1[1] + q0[2] * q1[2] + q0[3] * q1[3]);
        float deg = 2.0f * acosf(fminf(1.0f, d)) * 180.0f / TL_PI;
        bool ok = ui_retarget_window_role() == CR_HEAD && fabsf(deg - 25.0f) < 1.0f;
        if (!ok) bad++;
        sm_log("rgretarget: papel Cabeça selecionado no destino, ajuste de 25° (Lado Z): a cabeça virou %.1f°%s", deg, ok ? "" : "  ERRADO");
        shot = "3_ajuste_por_osso";
        hold_until = tl_time_seconds() + fmax(hold_s, 0.4);
        stage++;
        return true;
    }
    case 6: {
        rtjob_set_offset(j, CR_HEAD, 0.0f, 0.0f, 0.0f);
        ui_retarget_preview_refresh(app, true);
        // "Compare rest": the source in its rest (A), the target in what the retarget makes of it (its limbs along the source's)
        bool on = ui_retarget_compare_rest(app, true);
        float mean = 0.0f;
        int role = CR_NONE;
        float worst = ui_retarget_compare_result(&mean, &role);
        bool ok = on && ui_retarget_compare_on() && mean < 5.0f;
        if (!ok) bad++;
        sm_log("rgretarget: comparar repouso: origem %s, destino %s; os membros do destino ficaram a %.1f° dos da origem em média (pior %.1f°, %s)%s", j->rest_src,
               j->rest_dst, mean, worst, charrole_code(role), ok ? "" : "  ERRADO");
        shot = "4_comparar_repouso";
        hold_until = tl_time_seconds() + fmax(hold_s, 0.4);
        stage++;
        return true;
    }
    case 7: {
        ui_retarget_compare_rest(app, false);
        // the phone's layout (Tlender Mobile): one column that scrolls, bigger targets
        ui_retarget_window_force_phone(true);
        ui_retarget_window_select_role(CR_HAND_L);
        sm_log("rgretarget: layout do celular (uma coluna)");
        shot = "5_celular";
        hold_until = tl_time_seconds() + fmax(hold_s, 0.4);
        stage++;
        return true;
    }
    case 8: {
        ui_retarget_window_force_phone(false);
        // the bake into a new action: its keys give the preview's pose at the frame
        RetargetReport rep;
        int pos = app->undo_pos;
        int frames = ui_retarget_window_bake(app, &rep);
        int layer = -1, action = -1;
        ui_retarget_last_report(&layer, &action);
        ra = object_armature(s, &s->objects[rig]);
        bool on_base = action >= 0 && s->objects[rig].layer_action[0] == action;
        app_set_frame(app, mid);
        app_evaluate(app);
        ra = object_armature(s, &s->objects[rig]);
        float worst = 0.0f;
        for (int r = CR_HIPS; r < CR_COUNT; r++)
            if (charmap_bone(ra, ra->charmap, r) >= 0) worst = fmaxf(worst, v3_len(v3_sub(rgr_head(ra, r), preview_pose[r])));
        bool ok = frames == j->frame_end - j->frame_start + 1 && on_base && !ui_retarget_preview_on() && app->undo_pos == pos + 1 && worst < 0.002f;
        if (!ok) bad++;
        sm_log("rgretarget: assado em ação nova \"%s\": %d quadros, %d ossos com keys, %.2f ms por quadro; no quadro %d as keys ficam a %.2f mm da "
               "prévia%s",
               action >= 0 ? s->actions[action].name : "-", frames, rep.bones_keyed, rep.ms_per_frame, mid, worst * 1000.0f, ok ? "" : "  ERRADO");
        shot = "6_assado";
        hold_until = tl_time_seconds() + fmax(hold_s, 0.4);
        stage++;
        return true;
    }
    default: {
        ui_retarget_window_close(app);
        app->prefs.pose_tools = was_on;
        posemotion_set_enabled(was_on);
        app_undo_goto(app, base_pos);
        app_set_frame(app, frame0);
        (void)sa;
        sm_log(bad ? "rgretarget: FALHOU (%d coisa(s) fora do esperado)" : "rgretarget: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
    }
}

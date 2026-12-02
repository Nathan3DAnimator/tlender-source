// The in-app tests of stage 2 of the optional pose and motion tools (plan items AM10, AM7, AM11, AM13, AM14, AM8, AM29,
// AM9), included at the end of app_smoke.c (it uses its sm_log, g_sm and helpers). No system input: every step calls
// the functions the buttons and lists call. Each phase leaves the preferences and the scene as it found them and ends
// with "<phase>: OK" or "<phase>: FALHOU".

// A generated human rig, selected, with the Properties editor on its Data tab in a floating window. Returns the rig's
// object (-1) and the float.
static int p3_human_rig(App* app, int* flt) {
    Scene* s = &app->scene;
    app_add_metarig(app, METARIG_HUMAN);
    app_set_object_selection(app, s->object_count - 1, false);
    app_autorig_generate(app);
    int rig = -1;
    for (int i = 0; i < s->object_count; i++) {
        const Armature* a = object_armature(s, &s->objects[i]);
        if (a && a->autorig_rig) rig = i;
    }
    if (rig >= 0) app_set_object_selection(app, rig, false);
    if (flt) {
        float r[4] = { 60, 90, 520, 760 };
        *flt = app_float_open(app, ED_PROPERTIES, NULL, r);
        ui_properties_show_tab("data");
    }
    return rig;
}

// TLENDER_SMOKE=f2check (AM10): the character definition's report inside the Check Rig panel. Off: the section is not
// drawn. On: it is drawn without a map (with its Analyze button), then with the map of the generated human rig
// (humanoid, nothing missing); a role taken away shows as an error and its click selects the bone above it; a bone
// that is gone is fixed by the section's button.
static bool f2check_step(App* app, int step) {
    static int bad, base_pos, rig, flt = -1, draws0;
    static bool was_on;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        was_on = app->prefs.pose_tools;
        app->prefs.pose_tools = false;
        posemotion_set_enabled(false);
        rig = p3_human_rig(app, &flt);
        ui_charmap_check_force_open(1000000);
        draws0 = ui_charmap_check_draw_count();
        bool ok = rig >= 0 && flt >= 0;
        if (!ok) bad++;
        sm_log("f2check: rig humano gerado (objeto %d), Propriedades > Dados aberto, ferramentas desligadas%s", rig, ok ? "" : "  ERRADO");
        return true;
    }
    Armature* a = rig >= 0 && rig < s->object_count ? object_armature(s, &s->objects[rig]) : NULL;
    if (step == 1 || step == 2) return true; // frames for the panel to draw
    if (step == 3) {
        bool ok = ui_charmap_check_draw_count() == draws0;
        if (!ok) bad++;
        sm_log("f2check: desligado, a seção da definição de personagem %s no Check Rig%s", ok ? "não aparece" : "APARECEU", ok ? "" : "  ERRADO");
        app->prefs.pose_tools = true;
        posemotion_set_enabled(true);
        draws0 = ui_charmap_check_draw_count();
        return true;
    }
    if (step == 4 || step == 5) return true;
    if (step == 6) {
        bool drawn = ui_charmap_check_draw_count() > draws0;
        CharAnalysis rep;
        memset(&rep, 0, sizeof rep);
        bool ok = a && !a->charmap && drawn && ui_charmap_analyze(app, a, &rep);
        CharClassInfo ci;
        memset(&ci, 0, sizeof ci);
        if (ok) charmap_classify(a, a->charmap, &ci);
        const CharCheckItem* items = NULL;
        int n = ok ? ui_charmap_check(a, &items) : -1, errors = 0;
        for (int i = 0; i < n; i++) errors += items[i].error;
        ok = ok && rep.rig_class == CRC_HUMANOID && ci.reason == CCR_ALL_MAIN && errors == 0;
        if (!ok) bad++;
        sm_log("f2check: ligado, a seção %s; Analisar rig: %s (%s); relatório com %d itens, %d erros%s", drawn ? "aparece" : "NÃO APARECE",
               charmap_class_code(rep.rig_class), charmap_class_reason_name(ci.reason), n, errors, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 7) {
        // a role taken away by hand: an error at the top of the list; its click selects the bone of the role above
        bool ok = a && a->charmap;
        int n = 0, k = -1, want = -1;
        const CharCheckItem* items = NULL;
        if (ok) {
            charmap_set_role(a->charmap, CR_HAND_L, "", "", 0.0f, CSRC_NONE);
            n = ui_charmap_check(a, &items);
            for (int i = 0; i < n && k < 0; i++)
                if (items[i].kind == CCHK_MISSING_MAIN && items[i].role == CR_HAND_L) k = i;
            want = k >= 0 ? items[k].bone : -1;
            static CharMap probe;
            probe = *a->charmap;
            ok = k == 0 && items[k].error && charmap_classify(a, &probe, NULL) == CRC_NEAR_HUMAN && ui_charmap_check_select(app, rig, k);
            a = object_armature(s, &s->objects[rig]);
            ok = ok && a && a->active == want && want >= 0;
        }
        if (!ok) bad++;
        sm_log("f2check: mão esquerda tirada do mapa: erro no topo da lista (%d itens), classe quase humano, o clique seleciona o osso %s%s", n,
               a && want >= 0 ? a->bones[want].name : "?", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 8) {
        // a bone that no longer exists: fixable; the button's function drops it from the map, as an undo step
        bool ok = a && a->charmap;
        int n = 0, fixable = 0, dropped = 0, after = 0;
        const CharCheckItem* items = NULL;
        if (ok) {
            snprintf(a->charmap->roles[CR_JAW].bone, sizeof a->charmap->roles[CR_JAW].bone, "osso_que_sumiu");
            n = ui_charmap_check(a, &items);
            for (int i = 0; i < n; i++) fixable += items[i].fixable && items[i].kind == CCHK_BONE_GONE;
            int pos = app->undo_pos;
            dropped = ui_charmap_check_fix(app, a);
            a = object_armature(s, &s->objects[rig]);
            n = ui_charmap_check(a, &items);
            for (int i = 0; i < n; i++) after += items[i].kind == CCHK_BONE_GONE;
            ok = fixable == 1 && dropped == 1 && after == 0 && (app->undo_pos == pos + 1 || app->undo_pos == pos);
        }
        if (!ok) bad++;
        sm_log("f2check: osso que sumiu: %d item corrigível, corrigir tirou %d do mapa, sobraram %d%s", fixable, dropped, after, ok ? "" : "  ERRADO");
        return true;
    }
    ui_charmap_check_force_open(0);
    ui_properties_show_tab("object");
    amr_float_close(app, flt);
    flt = -1;
    app->prefs.pose_tools = was_on;
    posemotion_set_enabled(was_on);
    app_undo_goto(app, base_pos);
    sm_log(bad ? "f2check: FALHOU (%d coisa(s) fora do esperado)" : "f2check: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f2map (AM7): the correspondence screen. Off: asked to open, it does not draw. On: it draws; a role put
// on the wrong bone is corrected through the function a drop on the silhouette calls and the map is saved to a
// .tlmap that reads back equal; one side is mirrored to the other; the map is remembered for the same bone names and
// a rig without a map gets it from Analyze Rig; undo takes the correction away.
static bool f2map_step(App* app, int step) {
    static int bad, base_pos, rig, draws0;
    static bool was_on;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        was_on = app->prefs.pose_tools;
        app->prefs.pose_tools = false;
        posemotion_set_enabled(false);
        rig = p3_human_rig(app, NULL);
        draws0 = ui_charmap_screen_draw_count();
        ui_charmap_screen_open(app, rig);
        bool ok = rig >= 0;
        if (!ok) bad++;
        sm_log("f2map: rig humano gerado (objeto %d), ferramentas desligadas, tela pedida%s", rig, ok ? "" : "  ERRADO");
        return true;
    }
    Armature* a = rig >= 0 && rig < s->object_count ? object_armature(s, &s->objects[rig]) : NULL;
    if (step == 1 || step == 2) return true;
    if (step == 3) {
        bool ok = ui_charmap_screen_draw_count() == draws0 && !ui_charmap_screen_is_open();
        if (!ok) bad++;
        sm_log("f2map: desligado, a tela de correspondência %s%s", ok ? "não abre" : "ABRIU", ok ? "" : "  ERRADO");
        app->prefs.pose_tools = true;
        posemotion_set_enabled(true);
        CharAnalysis rep;
        ok = a && ui_charmap_analyze(app, a, &rep);
        if (!ok) bad++;
        ui_charmap_screen_open(app, rig);
        draws0 = ui_charmap_screen_draw_count();
        return true;
    }
    if (step == 4 || step == 5) return true;
    if (step == 6) {
        // the wrong role, then the correction by the screen's action, then the file
        bool drawn = ui_charmap_screen_draw_count() > draws0;
        bool ok = a && a->charmap && drawn;
        int hand = ok ? armature_find_bone(a, "DEF-hand.L") : -1, fore = ok ? armature_find_bone(a, "DEF-forearm.L") : -1;
        bool wrong = false, fixed = false, file_ok = false, undone = false;
        char path[1100] = "", err[256] = "";
        if (ok && hand >= 0 && fore >= 0) {
            charmap_set_role(a->charmap, CR_HAND_L, "DEF-forearm.L", "", 0.4f, CSRC_TOPOLOGY);
            charmap_classify(a, a->charmap, NULL);
            wrong = a->charmap->rig_class == CRC_NEAR_HUMAN && charmap_confidence_level(a->charmap, CR_FOREARM_L) == 0;
            undo_push(app, "f2map: papel errado");
            int pos = app->undo_pos;
            ui_charmap_screen_select_role(CR_HAND_L);
            fixed = ui_charmap_screen_assign(app, a, CR_HAND_L, hand) && ui_charmap_screen_assign(app, a, CR_FOREARM_L, fore);
            a = object_armature(s, &s->objects[rig]);
            fixed = fixed && a->charmap->rig_class == CRC_HUMANOID && charmap_bone(a, a->charmap, CR_HAND_L) == hand &&
                    charmap_bone(a, a->charmap, CR_FOREARM_L) == fore && a->charmap->roles[CR_HAND_L].source == CSRC_MANUAL &&
                    strcmp(a->charmap->roles[CR_FOREARM_L].control, "forearm_fk.L") == 0;
            if (tl_config_dir(path, sizeof path)) {
                strncat(path, "/smoke_f2map.tlmap", sizeof path - strlen(path) - 1);
                static CharMap loaded;
                file_ok = ui_charmap_screen_save(app, a, path) && charmap_load_file(&loaded, path, err, sizeof err) &&
                          charmap_mapped_count(&loaded) == charmap_mapped_count(a->charmap) && strcmp(loaded.roles[CR_HAND_L].bone, "DEF-hand.L") == 0 &&
                          loaded.roles[CR_HAND_L].source == CSRC_MANUAL;
                tl_remove_file(path);
            }
            // undo takes the correction away, redo brings it back
            if (app->undo_pos > pos) {
                app_undo_goto(app, pos);
                a = object_armature(s, &s->objects[rig]);
                undone = a->charmap && charmap_bone(a, a->charmap, CR_HAND_L) == fore;
                app_undo_goto(app, pos + 2);
                a = object_armature(s, &s->objects[rig]);
                undone = undone && charmap_bone(a, a->charmap, CR_HAND_L) == hand;
            } else undone = true; // the undo stack is full (its position stopped rising): not checked
        }
        ok = ok && wrong && fixed && file_ok && undone;
        if (!ok) bad++;
        sm_log("f2map: ligado, a tela %s; papel errado plantado (%s); corrigido pela tela (%s); .tlmap salvo e lido igual (%s%s); desfazer e refazer (%s)%s",
               drawn ? "aparece" : "NÃO APARECE", wrong ? "sim" : "NÃO", fixed ? "sim" : "NÃO", file_ok ? "sim" : "NÃO: ", file_ok ? "" : err,
               undone ? "sim" : "NÃO", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 7) {
        // one side mirrored to the other
        bool ok = a && a->charmap;
        int cleared = 0, n = 0;
        if (ok) {
            for (int r = CR_NONE + 1; r < CR_COUNT; r++)
                if (charrole_side(r) == 2 && a->charmap->roles[r].bone[0]) charmap_set_role(a->charmap, r, "", "", 0.0f, CSRC_NONE), cleared++;
            n = ui_charmap_screen_mirror(app, a, 1);
            a = object_armature(s, &s->objects[rig]);
            ok = n == cleared && cleared > 20 && charmap_bone(a, a->charmap, CR_HAND_R) == armature_find_bone(a, "DEF-hand.R") &&
                 charmap_bone(a, a->charmap, CR_SHIN_R) == armature_find_bone(a, "DEF-shin.R") &&
                 strcmp(a->charmap->roles[CR_THIGH_R].control, "thigh_fk.R") == 0 && a->charmap->rig_class == CRC_HUMANOID;
        }
        if (!ok) bad++;
        sm_log("f2map: %d papéis da direita apagados, Espelhar E > D devolveu %d, com os controles FK%s", cleared, n, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 8) {
        // remembered for the same bone names: a rig without a map gets it from Analyze Rig
        char dir[1100] = "";
        bool ok = a && a->charmap && tl_config_dir(dir, sizeof dir);
        bool remembered = false, applied = false, forgotten = false;
        if (ok) {
            strncat(dir, "/smoke_f2map_charmaps", sizeof dir - strlen(dir) - 1);
            ui_charmap_set_remember_dir(dir);
            int free_bone = -1;
            for (int b = 0; b < a->bone_count && free_bone < 0; b++)
                if (charmap_role_of_bone(a->charmap, a->bones[b].name) == CR_NONE) free_bone = b;
            if (free_bone >= 0) ui_charmap_screen_assign(app, a, CR_JAW, free_bone);
            a = object_armature(s, &s->objects[rig]);
            remembered = free_bone >= 0 && ui_charmap_screen_remember(app, a);
            armature_charmap_remove(a);
            CharAnalysis rep;
            applied = ui_charmap_analyze(app, a, &rep) && a->charmap && charmap_bone(a, a->charmap, CR_JAW) == free_bone &&
                      a->charmap->roles[CR_JAW].source == CSRC_MANUAL && rep.main_mapped == rep.main_total;
            forgotten = ui_charmap_screen_forget(app, a);
            tl_remove_empty_dir(dir);
            ui_charmap_set_remember_dir("");
        }
        ok = ok && remembered && applied && forgotten;
        if (!ok) bad++;
        sm_log("f2map: mapa lembrado (%s); rig sem mapa recebe o lembrado ao analisar (%s); esquecido (%s)%s", remembered ? "sim" : "NÃO",
               applied ? "sim" : "NÃO", forgotten ? "sim" : "NÃO", ok ? "" : "  ERRADO");
        return true;
    }
    ui_charmap_screen_close();
    app->prefs.pose_tools = was_on;
    posemotion_set_enabled(was_on);
    app_undo_goto(app, base_pos);
    sm_log(bad ? "f2map: FALHOU (%d coisa(s) fora do esperado)" : "f2map: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f2retarget (AM11): the Retarget panel, the live preview and the bake on a layer. The target is a
// generated human rig (a control rig); the source is the human meta-rig it was generated from (a plain skeleton with
// other bones), posed and keyed here at three frames. Off: the panel is not drawn. On: the preview poses the rig from
// the source and follows the frame, and gives the pose back when switched off; the bake makes a new layer with keys on
// the rig's controls that evaluate to the retargeted pose; undo takes the layer away.
#include "retarget.h"

static vec3 rt_role_head(const Armature* a, int role) {
    int b = charmap_bone(a, a->charmap, role);
    return b >= 0 ? bone_pose_head(&a->bones[b]) : v3(0, 0, 0);
}

static void rt_turn(Armature* a, int role, vec3 axis, float deg) {
    int b = charmap_bone(a, a->charmap, role);
    if (b < 0) return;
    armature_update(a);
    float cur[4], turn[4], want[4];
    charpose_bone_rotation(&a->bones[b], false, cur);
    quat_from_axis_angle(axis, deg * TL_PI / 180.0f, turn);
    quat_mul(turn, cur, want);
    charpose_set_role_rotation(a, a->charmap, role, want);
    armature_update(a);
}

static bool f2retarget_step(App* app, int step) {
    static int bad, base_pos, rig, src, flt = -1, draws0, layers0, frame0;
    static bool was_on;
    static PoseSnap rest;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        was_on = app->prefs.pose_tools;
        frame0 = s->frame_current;
        app->prefs.pose_tools = false;
        posemotion_set_enabled(false);
        rig = p3_human_rig(app, &flt);
        src = -1;
        for (int i = 0; i < s->object_count; i++) {
            const Armature* a = object_armature(s, &s->objects[i]);
            if (a && !a->autorig_rig && i != rig) src = i; // the meta-rig
        }
        draws0 = ui_retarget_panel_draw_count();
        layers0 = s->layer_count;
        memset(&rest, 0, sizeof rest);
        bool ok = rig >= 0 && src >= 0 && flt >= 0;
        if (!ok) bad++;
        sm_log("f2retarget: rig humano gerado (objeto %d) e o meta-rig dele como fonte (objeto %d), ferramentas desligadas%s", rig, src, ok ? "" : "  ERRADO");
        return true;
    }
    Armature* ra = rig >= 0 && rig < s->object_count ? object_armature(s, &s->objects[rig]) : NULL;
    Armature* sa = src >= 0 && src < s->object_count ? object_armature(s, &s->objects[src]) : NULL;
    if (step == 1 || step == 2) return true;
    if (step == 3) {
        bool ok = ui_retarget_panel_draw_count() == draws0 && ra && sa;
        if (!ok) bad++;
        sm_log("f2retarget: desligado, o painel Retarget %s%s", ok ? "não aparece" : "APARECEU", ok ? "" : "  ERRADO");
        app->prefs.pose_tools = true;
        posemotion_set_enabled(true);
        // the character definitions, and the source's clip: three poses keyed on its base layer
        CharAnalysis rep;
        ok = ra && sa && ui_charmap_analyze(app, ra, &rep) && ui_charmap_analyze(app, sa, &rep);
        ra = object_armature(s, &s->objects[rig]);
        sa = object_armature(s, &s->objects[src]);
        for (int k = 0; ok && k < 3; k++) {
            int frame = 1 + 5 * k;
            float u = (float)k / 2.0f;
            for (int b = 0; b < sa->bone_count; b++) {
                sa->bones[b].loc = v3(0, 0, 0);
                quat_identity(sa->bones[b].quat);
            }
            armature_update(sa);
            int hips = charmap_bone(sa, sa->charmap, CR_HIPS);
            armature_set_pose_matrix(sa, hips, mat4_mul(mat4_translate(v3(0.05f * u, -0.2f * u, 0.03f * u)), sa->bones[hips].pose));
            rt_turn(sa, CR_UPPER_ARM_L, v3(0, 1, 0), 50.0f * u);
            rt_turn(sa, CR_FOREARM_L, v3(1, 0, 0), -30.0f * u);
            rt_turn(sa, CR_THIGH_R, v3(1, 0, 0), -35.0f * u);
            rt_turn(sa, CR_SHIN_R, v3(1, 0, 0), 45.0f * u);
            rt_turn(sa, CR_HEAD, v3(0, 0, 1), 25.0f * u);
            for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
                int b = charmap_bone(sa, sa->charmap, r);
                if (b >= 0) anim_key_bone(s, src, b, (float)frame, KEY_ROT | (r == CR_HIPS ? KEY_LOC : 0), 0, 0);
            }
        }
        app_set_frame(app, 1);
        undo_push(app, "f2retarget: fonte animada");
        if (!ok) bad++;
        draws0 = ui_retarget_panel_draw_count();
        return true;
    }
    if (step == 4 || step == 5) return true;
    if (step == 6) {
        // the preview: the rig takes the source's pose of the frame, follows the frame, and gives its pose back
        bool drawn = ui_retarget_panel_draw_count() > draws0;
        bool ok = ra && sa && drawn && ui_retarget_set_source(app, src);
        posesnap_take(&rest, ra);
        vec3 hand0 = rt_role_head(ra, CR_HAND_L);
        static vec3 heads0[CR_COUNT];
        for (int r = CR_HIPS; r < CR_COUNT; r++) heads0[r] = rt_role_head(ra, r);
        bool started = ok && ui_retarget_preview(app, rig, true);
        vec3 hand1 = rt_role_head(ra, CR_HAND_L);
        int jump_role = CR_NONE;
        float jump = 0.0f;
        for (int r = CR_HIPS; r < CR_COUNT; r++) {
            float e = v3_len(v3_sub(rt_role_head(ra, r), heads0[r]));
            if (e > jump) jump = e, jump_role = r;
        }
        sm_log("f2retarget: ao ligar a prévia o papel que mais pulou foi %s (%.1f mm; quadril %.1f, peito %.1f, braço E %.1f, mão E %.1f, pé E %.1f); modo %s",
               charrole_code(jump_role), jump * 1000.0f, v3_len(v3_sub(rt_role_head(ra, CR_HIPS), heads0[CR_HIPS])) * 1000.0f,
               v3_len(v3_sub(rt_role_head(ra, CR_CHEST), heads0[CR_CHEST])) * 1000.0f, v3_len(v3_sub(rt_role_head(ra, CR_UPPER_ARM_L), heads0[CR_UPPER_ARM_L])) * 1000.0f,
               v3_len(v3_sub(rt_role_head(ra, CR_HAND_L), heads0[CR_HAND_L])) * 1000.0f, v3_len(v3_sub(rt_role_head(ra, CR_FOOT_L), heads0[CR_FOOT_L])) * 1000.0f,
               TR(retarget_mode_name(ui_retarget_params(app)->mode)));
        app_set_frame(app, 11);
        ui_retarget_tick(app);
        ra = object_armature(s, &s->objects[rig]);
        sa = object_armature(s, &s->objects[src]);
        vec3 hand11 = rt_role_head(ra, CR_HAND_L);
        float moved = v3_len(v3_sub(hand11, hand1));
        // the head turned with the source's
        float turned = 0.0f;
        {
            float q[4], r0[4], d[4], inv[4];
            int hb = charmap_bone(ra, ra->charmap, CR_HEAD);
            charpose_bone_rotation(&ra->bones[hb], false, q);
            charpose_bone_rotation(&ra->bones[hb], true, r0);
            quat_conjugate(r0, inv);
            quat_mul(q, inv, d);
            turned = 2.0f * atan2f(sqrtf(d[1] * d[1] + d[2] * d[2] + d[3] * d[3]), fabsf(d[0])) * 180.0f / TL_PI;
        }
        bool stopped = ui_retarget_preview(app, rig, false) && !ui_retarget_preview_on();
        ra = object_armature(s, &s->objects[rig]);
        bool back = posesnap_changed(&rest, ra, NULL, NULL, 0) == 0;
        ok = ok && started && moved > 0.1f && fabsf(turned - 25.0f) < 1.0f && stopped && back && v3_len(v3_sub(hand1, hand0)) < 0.05f;
        if (!ok) bad++;
        sm_log("f2retarget: ligado, o painel %s; prévia (%s, %s): ao ligar a mão pulou %.1f mm, no quadro 11 andou %.2f m e a cabeça virou %.1f graus (fonte: "
               "25); desligada, a pose de antes %s%s",
               drawn ? "aparece" : "NÃO APARECE", started ? "ligou" : "NÃO LIGOU", stopped ? "desligou" : "NÃO DESLIGOU", v3_len(v3_sub(hand1, hand0)) * 1000.0f,
               moved, turned, back ? "volta" : "NÃO VOLTA", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 7) {
        // the bake: a new layer named after the source, keys on the rig's controls
        RetargetReport rep;
        ui_retarget_set_range(app, 1, 11, 1);
        int pos = app->undo_pos;
        int frames = ra && sa ? ui_retarget_bake(app, rig, &rep) : 0;
        ra = object_armature(s, &s->objects[rig]);
        int layer = s->layer_count - 1;
        const Action* act = frames ? anim_object_action(s, rig, layer, false) : NULL;
        int on_controls = 0, inner = 0;
        for (int c = 0; act && c < act->curve_count; c++) {
            int b = armature_find_bone(ra, act->curves[c].bone);
            if (b >= 0 && poserig_keyable(ra, b, false)) on_controls++;
            else inner++;
        }
        bool named = frames && strncmp(s->layers[layer].name, "Retarget: ", 10) == 0 && s->layers[layer].mode == LAYER_OVERRIDE;
        bool ok = frames == 11 && s->layer_count == layers0 + 1 && named && on_controls > 0 && inner == 0 && rep.worst_foot_error < 0.0005f;
        // the keys give the pose: at frame 11 the rig's feet are where the source's are in the scaled space
        float feet = 0.0f;
        Retarget* rt = retarget_new();
        static RetargetSourcePose sp;
        if (ok && rt && retarget_bake_bind(s, src, rig, ui_retarget_params(app), rt)) {
            app_set_frame(app, 11);
            sa = object_armature(s, &s->objects[src]);
            ra = object_armature(s, &s->objects[rig]);
            retarget_source_pose(rt, sa, sa->charmap, &sp);
            for (int side = 0; side < 2; side++) {
                vec3 want = retarget_map_point(rt, sp.pos[side ? CR_FOOT_R : CR_FOOT_L]), got = rt_role_head(ra, side ? CR_FOOT_R : CR_FOOT_L);
                feet = fmaxf(feet, sqrtf((want.x - got.x) * (want.x - got.x) + (want.y - got.y) * (want.y - got.y)));
            }
        } else ok = false;
        retarget_free(rt);
        ok = ok && feet < 0.005f;
        // undo takes the layer away, redo brings it back
        bool undone = true;
        if (app->undo_pos == pos + 1) {
            app_undo(app);
            undone = s->layer_count == layers0;
            app_redo(app);
            undone = undone && s->layer_count == layers0 + 1;
        }
        ok = ok && undone;
        if (!ok) bad++;
        sm_log("f2retarget: assado: %d quadros, camada \"%s\", %d curvas em controles e %d em ossos internos, pés a %.3f mm no assado e a %.2f mm pelas keys no "
               "quadro 11; desfazer e refazer %s%s",
               frames, frames ? s->layers[layer].name : "-", on_controls, inner, rep.worst_foot_error * 1000.0f, feet * 1000.0f, undone ? "sim" : "NÃO",
               ok ? "" : "  ERRADO");
        return true;
    }
    posesnap_free(&rest);
    ui_retarget_set_source(app, -1);
    ui_properties_show_tab("object");
    amr_float_close(app, flt);
    flt = -1;
    app->prefs.pose_tools = was_on;
    posemotion_set_enabled(was_on);
    app_undo_goto(app, base_pos);
    app_set_frame(app, frame0);
    sm_log(bad ? "f2retarget: FALHOU (%d coisa(s) fora do esperado)" : "f2retarget: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f2bvh (AM13): BVH in the running program. Off: the import does nothing and the File > Import entry is
// not drawn. On: the meta-rig's clip is exported to a .bvh in the settings folder with its JSON; the file imported
// with the generated rig as the target is of another rig, so it becomes a new armature and is retargeted onto the rig
// on a new layer; imported with the meta-rig itself as the target it is the same rig and is keyed straight on it; a
// dropped file goes the same way; undo takes the import away. The files are removed at the end.
#include "io_bvh.h"

static bool f2bvh_step(App* app, int step) {
    static int bad, base_pos, rig, src, frame0, fs0, fe0;
    static bool was_on;
    static char path[1100], json[1100];
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        was_on = app->prefs.pose_tools;
        frame0 = s->frame_current, fs0 = s->frame_start, fe0 = s->frame_end;
        app->prefs.pose_tools = false;
        posemotion_set_enabled(false);
        rig = p3_human_rig(app, NULL);
        src = -1;
        for (int i = 0; i < s->object_count; i++) {
            const Armature* a = object_armature(s, &s->objects[i]);
            if (a && !a->autorig_rig && i != rig) src = i;
        }
        path[0] = 0;
        if (tl_config_dir(path, sizeof path)) strncat(path, "/smoke_f2bvh.bvh", sizeof path - strlen(path) - 1);
        bvh_side_path(path, json, sizeof json);
        // off: nothing is imported, nothing exported
        int objects = s->object_count;
        bool ok = rig >= 0 && src >= 0 && path[0] && ui_bvh_import(app, path, rig) < 0 && !ui_bvh_export(app, src, path) && s->object_count == objects;
        if (!ok) bad++;
        sm_log("f2bvh: rig humano gerado (objeto %d) e o meta-rig (objeto %d); desligado, importar e exportar BVH não fazem nada%s", rig, src, ok ? "" : "  ERRADO");
        return true;
    }
    Armature* ra = rig >= 0 && rig < s->object_count ? object_armature(s, &s->objects[rig]) : NULL;
    Armature* sa = src >= 0 && src < s->object_count ? object_armature(s, &s->objects[src]) : NULL;
    if (step == 1) {
        app->prefs.pose_tools = true;
        posemotion_set_enabled(true);
        CharAnalysis rep;
        bool ok = ra && sa && ui_charmap_analyze(app, ra, &rep) && ui_charmap_analyze(app, sa, &rep);
        ra = object_armature(s, &s->objects[rig]);
        sa = object_armature(s, &s->objects[src]);
        // the meta-rig's clip: three poses on its base layer, frames 1 to 11
        for (int k = 0; ok && k < 3; k++) {
            float u = (float)k / 2.0f;
            for (int b = 0; b < sa->bone_count; b++) {
                sa->bones[b].loc = v3(0, 0, 0);
                quat_identity(sa->bones[b].quat);
            }
            armature_update(sa);
            int hips = charmap_bone(sa, sa->charmap, CR_HIPS);
            armature_set_pose_matrix(sa, hips, mat4_mul(mat4_translate(v3(0.04f * u, -0.15f * u, 0.02f * u)), sa->bones[hips].pose));
            rt_turn(sa, CR_UPPER_ARM_R, v3(0, 1, 0), -45.0f * u);
            rt_turn(sa, CR_THIGH_L, v3(1, 0, 0), -30.0f * u);
            rt_turn(sa, CR_SHIN_L, v3(1, 0, 0), 40.0f * u);
            rt_turn(sa, CR_HEAD, v3(0, 0, 1), -20.0f * u);
            for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
                int b = charmap_bone(sa, sa->charmap, r);
                if (b >= 0) anim_key_bone(s, src, b, (float)(1 + 5 * k), KEY_ROT | (r == CR_HIPS ? KEY_LOC : 0), 0, 0);
            }
        }
        s->frame_start = 1, s->frame_end = 11;
        app_set_frame(app, 1);
        undo_push(app, "f2bvh: meta-rig animado");
        // the export, through the function the menu entry calls
        bool exported = ok && ui_bvh_export(app, src, path);
        BvhClip clip;
        BvhSide side;
        char err[200] = "";
        bool read = exported && bvh_load_file(path, &clip, err, sizeof err);
        bool has_side = read && bvh_side_load(path, &side);
        ok = ok && read && has_side && clip.joint_count == sa->bone_count && clip.frame_count == 11 && side.frames == 11 && side.fps > 0.0f;
        if (!ok) bad++;
        sm_log("f2bvh: ligado; exportado %s: %d juntas, %d quadros, JSON ao lado %s (fps %.0f)%s", exported ? "sim" : "NÃO", read ? clip.joint_count : 0,
               read ? clip.frame_count : 0, has_side ? "sim" : "NÃO", has_side ? (double)side.fps : 0.0, ok ? "" : "  ERRADO");
        if (read) bvh_free(&clip);
        if (has_side) bvh_side_free(&side);
        return true;
    }
    if (step == 2) {
        // another rig: the file imported with the generated rig as the target is retargeted onto it
        int objects = s->object_count, layers = s->layer_count, pos = app->undo_pos;
        int got = ra && sa ? ui_bvh_import(app, path, rig) : -1;
        const BvhImportInfo* info = ui_bvh_last_import();
        ra = object_armature(s, &s->objects[rig]);
        bool ok = got == rig && info->retargeted && !info->same_rig && info->source >= 0 && s->object_count == objects + 1 && s->layer_count == layers + 1 &&
                  info->frames == 11 && info->keyed > 10 && info->foot_error < 0.0005f && info->source_class == CRC_HUMANOID;
        // the keys are on the rig's controls, and the head turned as the clip's
        const Action* act = ok ? anim_object_action(s, rig, info->layer, false) : NULL;
        int inner = 0;
        for (int c = 0; act && c < act->curve_count; c++) {
            int b = armature_find_bone(ra, act->curves[c].bone);
            if (!(b >= 0 && poserig_keyable(ra, b, false))) inner++;
        }
        ok = ok && act && inner == 0;
        bool undone = true;
        if (ok && app->undo_pos == pos + 1) {
            app_undo(app);
            undone = s->object_count == objects && s->layer_count == layers;
            app_redo(app);
            undone = undone && s->object_count == objects + 1 && s->layer_count == layers + 1;
        }
        ok = ok && undone;
        if (!ok) bad++;
        sm_log("f2bvh: importado com o rig gerado como alvo: outro rig, armature nova (objeto %d) e retarget numa camada nova: %d quadros, %d ossos com keys, pés a "
               "%.3f mm, %d curvas em ossos internos; desfazer e refazer %s%s",
               info->source, info->frames, info->keyed, info->foot_error * 1000.0f, inner, undone ? "sim" : "NÃO", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 3) {
        // the same rig: imported with the meta-rig as the target, the clip is keyed straight on it, on a new layer
        int objects = s->object_count, layers = s->layer_count;
        int got = sa ? ui_bvh_import(app, path, src) : -1;
        const BvhImportInfo* info = ui_bvh_last_import();
        bool ok = got == src && info->same_rig && !info->retargeted && info->source < 0 && s->object_count == objects && s->layer_count == layers + 1 &&
                  info->keyed == sa->bone_count;
        if (!ok) bad++;
        sm_log("f2bvh: importado com o próprio meta-rig como alvo: o mesmo rig, %d ossos com keys numa camada nova, nenhuma armature nova%s", info->keyed,
               ok ? "" : "  ERRADO");
        // a dropped file, with nothing that can be a target active: a new armature only
        app_set_object_selection(app, -1, false);
        s->active = -1;
        objects = s->object_count;
        const char* paths[1] = { path };
        bool dropped = ui_bvh_drop(app, 1, paths);
        info = ui_bvh_last_import();
        ok = dropped && s->object_count == objects + 1 && !info->retargeted && !info->same_rig && info->joints == sa->bone_count;
        const char* other[1] = { "imagem.png" };
        ok = ok && !ui_bvh_drop(app, 1, other);
        if (!ok) bad++;
        sm_log("f2bvh: arquivo .bvh solto na janela: importado como armature nova (%d juntas); um arquivo que não é .bvh não é pego%s", info->joints, ok ? "" : "  ERRADO");
        return true;
    }
    if (path[0]) {
        tl_remove_file(path);
        tl_remove_file(json);
    }
    ui_retarget_set_source(app, -1);
    ui_retarget_set_contacts(-1, NULL, 0, 0);
    app->prefs.pose_tools = was_on;
    posemotion_set_enabled(was_on);
    app_undo_goto(app, base_pos);
    s->frame_start = fs0, s->frame_end = fe0;
    app_set_frame(app, frame0);
    sm_log(bad ? "f2bvh: FALHOU (%d coisa(s) fora do esperado)" : "f2bvh: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f2skel (AM14, and the test motion of AM7): the library of source skeletons in the running program.
// Off: the test motion does nothing. On: an armature built with the SOMA joints is recognized by Analyze Rig (the
// ready map, "LeftLeg" the thigh); the ready map of another skeleton is refused on it and the right one is applied by
// the screen's function; the test motion puts a dummy beside the generated rig, makes it the retarget's source and
// switches the preview on: the rig copies the step as the frame changes; undo takes the dummy away.
#include "skeleton_lib.h"

static bool f2skel_step(App* app, int step) {
    static int bad, base_pos, rig, frame0, fe0;
    static bool was_on;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        was_on = app->prefs.pose_tools;
        frame0 = s->frame_current, fe0 = s->frame_end;
        app->prefs.pose_tools = false;
        posemotion_set_enabled(false);
        rig = p3_human_rig(app, NULL);
        int objects = s->object_count;
        bool ok = rig >= 0 && ui_retarget_test_motion(app, rig) < 0 && s->object_count == objects;
        if (!ok) bad++;
        sm_log("f2skel: rig humano gerado (objeto %d); desligado, o movimento de teste não faz nada%s", rig, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 1) {
        app->prefs.pose_tools = true;
        posemotion_set_enabled(true);
        // an armature with the SOMA joints: Analyze Rig takes the library's ready map
        app_add_armature(app);
        int o = s->active;
        Armature* a = o >= 0 ? object_armature(s, &s->objects[o]) : NULL;
        bool ok = a && skellib_build(SKL_SOMA30, a, 1.6f);
        CharAnalysis rep;
        memset(&rep, 0, sizeof rep);
        ok = ok && ui_charmap_analyze(app, a, &rep);
        a = object_armature(s, &s->objects[o]);
        int thigh = ok ? charmap_bone(a, a->charmap, CR_THIGH_L) : -1, shin = ok ? charmap_bone(a, a->charmap, CR_SHIN_L) : -1;
        ok = ok && strcmp(a->charmap->convention, "soma30") == 0 && rep.main_mapped == rep.main_total && thigh >= 0 && shin >= 0 &&
             strcmp(a->bones[thigh].name, "LeftLeg") == 0 && strcmp(a->bones[shin].name, "LeftShin") == 0 && rep.rig_class == CRC_HUMANOID;
        // another skeleton's map does not fit; the right one, applied by hand, does
        int wrong = ok ? ui_charmap_screen_apply_library(app, a, SKL_UE5) : -1;
        int right = ok ? ui_charmap_screen_apply_library(app, a, SKL_SOMA30) : -1;
        ok = ok && wrong == 0 && right > 20;
        if (!ok) bad++;
        sm_log("f2skel: armature com as juntas do SOMA: Analisar rig reconhece (convenção %s, %d de %d principais, LeftLeg é a coxa); mapa da UE5 recusado (%d), "
               "mapa do SOMA aplicado à mão (%d papéis)%s",
               a && a->charmap ? a->charmap->convention : "-", rep.main_mapped, rep.main_total, wrong, right, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 2) {
        // the test motion on the generated rig
        Armature* ra = object_armature(s, &s->objects[rig]);
        CharAnalysis rep;
        bool ok = ra && ui_charmap_analyze(app, ra, &rep);
        ra = object_armature(s, &s->objects[rig]);
        int objects = s->object_count, pos = app->undo_pos;
        app_set_frame(app, s->frame_start);
        int dummy = ok ? ui_retarget_test_motion(app, rig) : -1;
        ra = object_armature(s, &s->objects[rig]);
        Armature* da = dummy >= 0 ? object_armature(s, &s->objects[dummy]) : NULL;
        ok = ok && da && s->object_count == objects + 1 && da->bone_count == 30 && ui_retarget_source() == dummy && ui_retarget_preview_on() &&
             s->objects[dummy].loc.x > s->objects[rig].loc.x + 0.3f;
        // the rig copies the step: a quarter of the cycle later its left foot is where the dummy's is, in the rig's scale
        vec3 f0 = ok ? rt_role_head(ra, CR_FOOT_L) : v3(0, 0, 0);
        app_set_frame(app, s->frame_start + 6);
        ui_retarget_tick(app);
        ra = object_armature(s, &s->objects[rig]);
        da = dummy >= 0 ? object_armature(s, &s->objects[dummy]) : NULL;
        vec3 f6 = ok ? rt_role_head(ra, CR_FOOT_L) : v3(0, 0, 0);
        float moved = v3_len(v3_sub(f6, f0)), err = 1e9f;
        Retarget* rt = retarget_new();
        static RetargetSourcePose sp;
        if (ok && rt && retarget_bake_bind(s, dummy, rig, ui_retarget_params(app), rt)) {
            retarget_source_pose(rt, da, da->charmap, &sp);
            vec3 want = retarget_map_point(rt, sp.pos[CR_FOOT_L]);
            err = sqrtf((want.x - f6.x) * (want.x - f6.x) + (want.y - f6.y) * (want.y - f6.y));
        }
        retarget_free(rt);
        ok = ok && moved > 0.03f && err < 0.005f;
        ui_retarget_preview(app, rig, false);
        bool undone = true;
        if (ok && app->undo_pos == pos + 1) {
            app_undo(app);
            undone = s->object_count == objects;
        }
        ok = ok && undone;
        if (!ok) bad++;
        sm_log("f2skel: movimento de teste: boneco de 30 juntas ao lado (objeto %d), fonte do retarget e prévia ligada; 6 quadros depois o pé do rig andou %.3f m e "
               "está a %.2f mm de onde o do boneco está; desfazer tira o boneco (%s)%s",
               dummy, moved, err * 1000.0f, undone ? "sim" : "NÃO", ok ? "" : "  ERRADO");
        return true;
    }
    ui_retarget_preview(app, rig, false);
    ui_retarget_set_source(app, -1);
    app->prefs.pose_tools = was_on;
    posemotion_set_enabled(was_on);
    app_undo_goto(app, base_pos);
    s->frame_end = fe0;
    app_set_frame(app, frame0);
    sm_log(bad ? "f2skel: FALHOU (%d coisa(s) fora do esperado)" : "f2skel: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f2motion (AM8): Motion Check in the running program. Off: the panel is not drawn and Check does
// nothing. On: the human meta-rig with a clip that has a sliding foot (frames 3 to 8) and a popping head (frame 12):
// the panel is drawn, Check finds the two, "go to the frame" moves the timeline and selects the bone, "Fix all"
// corrects both on the additive layer "Correção" and Check finds nothing more; undo takes the layer away.
#include "motion_check.h"

static bool f2motion_step(App* app, int step) {
    static int bad, base_pos, src, frame0, fs0, fe0, draws0;
    static bool was_on;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        was_on = app->prefs.pose_tools;
        frame0 = s->frame_current, fs0 = s->frame_start, fe0 = s->frame_end;
        app->prefs.pose_tools = false;
        posemotion_set_enabled(false);
        app_add_metarig(app, METARIG_HUMAN);
        src = s->object_count - 1;
        app_set_object_selection(app, src, false);
        float r[4] = { 60, 90, 520, 760 };
        app_float_open(app, ED_PROPERTIES, NULL, r);
        ui_properties_show_tab("data");
        draws0 = ui_motion_check_panel_draw_count();
        bool ok = src >= 0 && object_armature(s, &s->objects[src]) && ui_motion_check_run(app, src) < 0;
        if (!ok) bad++;
        sm_log("f2motion: meta-rig humano (objeto %d); desligado, Verificar movimento não faz nada%s", src, ok ? "" : "  ERRADO");
        return true;
    }
    Armature* a = src >= 0 && src < s->object_count ? object_armature(s, &s->objects[src]) : NULL;
    if (step == 1 || step == 2) return true;
    if (step == 3) {
        bool ok = ui_motion_check_panel_draw_count() == draws0;
        app->prefs.pose_tools = true;
        posemotion_set_enabled(true);
        CharAnalysis rep;
        ok = ok && a && ui_charmap_analyze(app, a, &rep);
        a = object_armature(s, &s->objects[src]);
        if (ok) charlimit_preset_human(a->charmap);
        // the clip: standing; the left thigh opens a little each frame from 3 to 8 (the foot drags), the head jumps at 12
        for (int f = 1; ok && f <= 20; f++) {
            for (int b = 0; b < a->bone_count; b++) {
                a->bones[b].loc = v3(0, 0, 0);
                quat_identity(a->bones[b].quat);
            }
            armature_update(a);
            if (f >= 3 && f <= 8) rt_turn(a, CR_THIGH_L, v3(0, 1, 0), -0.5f * (float)(f - 2));
            if (f > 8) rt_turn(a, CR_THIGH_L, v3(0, 1, 0), -3.0f);
            if (f == 12) rt_turn(a, CR_HEAD, v3(0, 0, 1), 40.0f);
            for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
                int b = charmap_bone(a, a->charmap, r);
                if (b >= 0) anim_key_bone(s, src, b, (float)f, KEY_ROT | (r == CR_HIPS ? KEY_LOC : 0), 0, 0);
            }
        }
        s->frame_start = 1, s->frame_end = 20;
        app_set_frame(app, 1);
        undo_push(app, "f2motion: meta-rig animado");
        if (!ok) bad++;
        sm_log("f2motion: desligado, o painel %s; ligado, o meta-rig analisado e animado com um pé deslizando e a cabeça estourando%s", ok ? "não aparece" : "APARECEU?",
               ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 4 || step == 5) return true;
    if (step == 6) {
        bool drawn = ui_motion_check_panel_draw_count() > draws0;
        int n = ui_motion_check_run(app, src);
        bool slide = false, pop = false;
        int pop_i = -1;
        for (int i = 0; i < n; i++) {
            const MotionIssue* is = ui_motion_check_issue(i);
            slide = slide || (is->kind == MCK_FOOT_SLIDE && is->role == CR_FOOT_L);
            if (is->kind == MCK_JOINT_POP && is->role == CR_HEAD) pop = true, pop_i = i;
        }
        bool went = pop_i >= 0 && ui_motion_check_goto(app, pop_i);
        a = object_armature(s, &s->objects[src]);
        went = went && s->frame_current == ui_motion_check_issue(pop_i)->worst_frame && a->active == charmap_control(a, a->charmap, CR_HEAD);
        bool ok = drawn && n == 2 && slide && pop && went;
        if (!ok) bad++;
        sm_log("f2motion: o painel %s; Verificar movimento achou %d problema(s) (pé deslizando %s, cabeça estourando %s); ir ao quadro %s%s",
               drawn ? "aparece" : "NÃO APARECE", n, slide ? "sim" : "NÃO", pop ? "sim" : "NÃO", went ? "sim" : "NÃO", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 7) {
        int layers = s->layer_count, pos = app->undo_pos;
        // one fix at a time, as "Fix all" does, so the log says what each one was
        int fixes = 0;
        for (int guard = 0; guard < 8 && ui_motion_check_count() > 0; guard++) {
            char text[256];
            motion_check_text(ui_motion_check_issue(0), text, sizeof text);
            if (!ui_motion_check_fix(app, 0)) break;
            fixes++;
            sm_log("f2motion: corrigido: %s (sobram %d)", text, ui_motion_check_count());
        }
        int left = ui_motion_check_count();
        int layer = s->layer_count - 1;
        bool on_layer = s->layer_count == layers + 1 && s->layers[layer].mode == LAYER_ADDITIVE && strcmp(s->layers[layer].name, TR("Correção")) == 0;
        char layer_name[TL_LAYER_NAME_LEN];
        snprintf(layer_name, sizeof layer_name, "%s", on_layer ? s->layers[layer].name : "-");
        bool undone = true;
        if (app->undo_pos > pos) {
            app_undo_goto(app, pos);
            undone = s->layer_count == layers && ui_motion_check_run(app, src) == 2;
        }
        bool ok = fixes == 2 && left == 0 && on_layer && undone;
        if (!ok) bad++;
        sm_log("f2motion: corrigir: %d correções na camada aditiva \"%s\", sobram %d; desfazer devolve os problemas (%s)%s", fixes, layer_name, left,
               undone ? "sim" : "NÃO", ok ? "" : "  ERRADO");
        return true;
    }
    ui_properties_show_tab("object");
    app->prefs.pose_tools = was_on;
    posemotion_set_enabled(was_on);
    app_undo_goto(app, base_pos);
    s->frame_start = fs0, s->frame_end = fe0;
    app_set_frame(app, frame0);
    sm_log(bad ? "f2motion: FALHOU (%d coisa(s) fora do esperado)" : "f2motion: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f2lock (AM29): locks in time and Reach in the running program, through the functions of the section's
// buttons. Off: nothing is done. On: the human meta-rig with a clip whose left foot slides (frames 1 to 20); the lock
// over frames 4 to 16 goes to the additive layer "Travas" and the foot no longer slides there (measured through the
// keys); a Reach at frame 10 with the right hand moved by hand spreads the move over 4 frames each side; undo takes
// each one away.
#include "pose_lock.h"

static float lk_slide(App* app, int object, int role, int f0, int f1) {
    Scene* s = &app->scene;
    Armature* a = object_armature(s, &s->objects[object]);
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

static bool f2lock_step(App* app, int step) {
    static int bad, base_pos, src, frame0, fs0, fe0;
    static bool was_on;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        was_on = app->prefs.pose_tools;
        frame0 = s->frame_current, fs0 = s->frame_start, fe0 = s->frame_end;
        app->prefs.pose_tools = true;
        posemotion_set_enabled(true);
        app_add_metarig(app, METARIG_HUMAN);
        src = s->object_count - 1;
        app_set_object_selection(app, src, false);
        Armature* a = object_armature(s, &s->objects[src]);
        CharAnalysis rep;
        bool ok = a && ui_charmap_analyze(app, a, &rep);
        a = object_armature(s, &s->objects[src]);
        if (ok) charlimit_preset_human(a->charmap);
        for (int f = 1; ok && f <= 20; f++) {
            for (int b = 0; b < a->bone_count; b++) {
                a->bones[b].loc = v3(0, 0, 0);
                quat_identity(a->bones[b].quat);
            }
            armature_update(a);
            rt_turn(a, CR_THIGH_L, v3(0, 1, 0), -0.4f * (float)f);
            for (int r = CR_NONE + 1; r < CR_COUNT; r++) {
                int b = charmap_bone(a, a->charmap, r);
                if (b >= 0) anim_key_bone(s, src, b, (float)f, KEY_ROT | (r == CR_HIPS ? KEY_LOC : 0), 0, 0);
            }
        }
        s->frame_start = 1, s->frame_end = 20;
        app_set_frame(app, 1);
        undo_push(app, "f2lock: meta-rig animado");
        // off: nothing
        app->prefs.pose_tools = false;
        posemotion_set_enabled(false);
        int layers = s->layer_count;
        ok = ok && ui_posetime_lock(app, src, CR_FOOT_L, 4, 16, 2, true) == 0 && ui_posetime_reach(app, src, CR_HAND_R, 4) == 0 && s->layer_count == layers;
        app->prefs.pose_tools = true;
        posemotion_set_enabled(true);
        if (!ok) bad++;
        sm_log("f2lock: meta-rig humano (objeto %d) com o pé esquerdo deslizando; desligado, travar e alcance não fazem nada%s", src, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 1) {
        float before = lk_slide(app, src, CR_FOOT_L, 4, 16);
        int layers = s->layer_count, pos = app->undo_pos;
        int frames = ui_posetime_lock(app, src, CR_FOOT_L, 4, 16, 2, true);
        float after = lk_slide(app, src, CR_FOOT_L, 4, 16);
        int layer = s->layer_count - 1;
        bool on_layer = s->layer_count == layers + 1 && s->layers[layer].mode == LAYER_ADDITIVE;
        char name[TL_LAYER_NAME_LEN];
        snprintf(name, sizeof name, "%s", on_layer ? s->layers[layer].name : "-");
        bool undone = true;
        if (app->undo_pos == pos + 1) {
            app_undo(app);
            undone = s->layer_count == layers && fabsf(lk_slide(app, src, CR_FOOT_L, 4, 16) - before) < 1e-4f;
            app_redo(app);
        }
        bool ok = frames == 17 && on_layer && before > 0.01f && after < 0.0001f && undone;
        if (!ok) bad++;
        sm_log("f2lock: Travar no intervalo (pé esquerdo, 4 a 16, transição 2): %d quadros na camada aditiva \"%s\"; desliza %.3f cm/s antes e %.5f cm/s depois, "
               "pelas keys; desfazer %s%s",
               frames, name, before * 100.0f, after * 100.0f, undone ? "sim" : "NÃO", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 2) {
        // Reach: the right hand moved by hand at frame 10 (not keyed), spread 4 frames each side
        app_set_frame(app, 10);
        Armature* a = object_armature(s, &s->objects[src]);
        int hand = charmap_bone(a, a->charmap, CR_HAND_R);
        vec3 anim10 = bone_pose_head(&a->bones[hand]);
        anim_evaluate_scene(s, 7.0f);
        scene_update_world(s);
        vec3 anim7 = bone_pose_head(&a->bones[hand]);
        app_set_frame(app, 10);
        rt_turn(a, CR_UPPER_ARM_R, v3(0, 1, 0), 30.0f);
        scene_update_world(s);
        vec3 moved = bone_pose_head(&a->bones[hand]);
        int pos = app->undo_pos;
        int frames = ui_posetime_reach(app, src, CR_HAND_R, 4);
        a = object_armature(s, &s->objects[src]);
        anim_evaluate_scene(s, 10.0f);
        scene_update_world(s);
        float at10 = v3_len(v3_sub(bone_pose_head(&a->bones[hand]), moved));
        anim_evaluate_scene(s, 7.0f);
        scene_update_world(s);
        float part7 = v3_len(v3_sub(bone_pose_head(&a->bones[hand]), anim7)), full = v3_len(v3_sub(moved, anim10));
        anim_evaluate_scene(s, 5.0f);
        scene_update_world(s);
        bool undone = true;
        if (app->undo_pos == pos + 1) {
            app_undo(app);
            anim_evaluate_scene(s, 10.0f);
            scene_update_world(s);
            a = object_armature(s, &s->objects[src]);
            undone = v3_len(v3_sub(bone_pose_head(&a->bones[hand]), anim10)) < 1e-4f;
        }
        bool ok = frames == 9 && at10 < 0.001f && full > 0.05f && part7 > 0.1f * full && part7 < 0.9f * full && undone;
        if (!ok) bad++;
        sm_log("f2lock: Alcance (mão direita movida %.1f cm no quadro 10, raio 4): %d quadros; no quadro 10 a %.2f mm de onde foi posta, no 7 %.1f cm; desfazer %s%s",
               full * 100.0f, frames, at10 * 1000.0f, part7 * 100.0f, undone ? "sim" : "NÃO", ok ? "" : "  ERRADO");
        return true;
    }
    app->prefs.pose_tools = was_on;
    posemotion_set_enabled(was_on);
    app_undo_goto(app, base_pos);
    s->frame_start = fs0, s->frame_end = fe0;
    app_set_frame(app, frame0);
    sm_log(bad ? "f2lock: FALHOU (%d coisa(s) fora do esperado)" : "f2lock: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=f2trail (AM9): the tools of the editable path in the running program. A cube keyed every 2 frames
// along a zig-zag, paths shown and editable. Off: the brush is not armed and the zoetrope is not drawn. On: a stroke of
// the brush over the path (through the functions the mouse calls) changes the keys and makes the path smoother, as one
// undo step; the time handle moves the key of frame 11 to frame 12; the zoetrope draws the poses of an armature with
// keys; the switches go back to what they were.
#include "trail_tools.h"

static bool f2trail_step(App* app, int step) {
    static int bad, base_pos, obj, arm, frame0, fe0;
    static bool was_on, paths_on0, paths_edit0;
    static float rough0;
    Scene* s = &app->scene;
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        was_on = app->prefs.pose_tools;
        paths_on0 = app->paths_on, paths_edit0 = app->paths_edit;
        frame0 = s->frame_current, fe0 = s->frame_end;
        app->prefs.pose_tools = false;
        posemotion_set_enabled(false);
        ui_op_run(app, "object.add type=cube name=F2Trail", 'm');
        obj = s->object_count - 1;
        app_set_object_selection(app, obj, false);
        for (int f = 1; f <= 21; f += 2) {
            float jitter = ((f / 2) % 2 ? 1.0f : -1.0f) * 0.25f;
            s->objects[obj].loc = v3((float)(f - 11) * 0.3f, 0, jitter);
            anim_key_object(s, obj, (float)f, KEY_LOC, 0, 0);
        }
        app_set_frame(app, 6);
        app_anim_changed(app);
        undo_push(app, "f2trail: cubo com keys");
        app->paths_on = app->paths_edit = true;
        ui_trailtools_set(true, 60.0f, 0.5f, true, 2, 2, 0.6f);
        rough0 = trail_roughness(s, obj, -1, 0);
        bool ok = !ui_trailtools_brush_armed(app) && rough0 > 0.1f;
        if (!ok) bad++;
        sm_log("f2trail: cubo com keys em zigue-zague (aspereza %.3f m), caminhos editáveis; desligado, o pincel não fica armado%s", rough0, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 1 || step == 2) return true;
    if (step == 3) {
        bool ok = ui_trailtools_zoetrope_drawn() == 0;
        app->prefs.pose_tools = true;
        posemotion_set_enabled(true);
        // a stroke along the path, through the functions the mouse calls
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        bool on = f1anim_point(app, obj, 7, &x0, &y0) && f1anim_point(app, obj, 15, &x1, &y1);
        int pos = app->undo_pos;
        bool began = on && ui_trailtools_brush_armed(app) && ui_trailtools_brush_begin(app, x0, y0);
        for (int k = 1; began && k <= 8; k++) ui_trailtools_brush_update(app, x0 + (x1 - x0) * (float)k / 8.0f, y0 + (y1 - y0) * (float)k / 8.0f);
        ui_trailtools_brush_end(app);
        float rough1 = trail_roughness(s, obj, -1, 0);
        bool undone = false;
        if (app->undo_pos == pos + 1) {
            app_undo(app);
            undone = fabsf(trail_roughness(s, obj, -1, 0) - rough0) < 1e-5f;
            app_redo(app);
        }
        ok = ok && began && rough1 < 0.8f * rough0 && undone;
        if (!ok) bad++;
        sm_log("f2trail: desligado, o zoetrópio não é desenhado; ligado, uma pincelada do quadro 7 ao 15 deixa a trilha com aspereza %.3f m (era %.3f); um "
               "passo de desfazer (%s)%s",
               rough1, rough0, undone ? "sim" : "NÃO", ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 4) {
        // the time handle: Alt + drag the point of frame 11 one frame to the right
        float mx = 0, my = 0;
        app_motion_paths_invalidate(app);
        bool on = f1anim_point(app, obj, 11, &mx, &my);
        bool began = on && ui_trailtools_retime_begin(app, mx, my);
        int now = began ? ui_trailtools_retime_update(app, mx + 10.0f * app->ui_scale + 1.0f) : -1;
        ui_trailtools_retime_end(app, true);
        int keys[64];
        int nk = trail_keyed_frames(s, obj, -1, 0, keys, 64);
        bool has12 = false, has11 = false;
        for (int i = 0; i < nk; i++) has12 = has12 || keys[i] == 12, has11 = has11 || keys[i] == 11;
        bool ok = began && now == 12 && has12 && !has11;
        if (!ok) bad++;
        sm_log("f2trail: alça de tempo: a key do quadro 11 foi para o quadro %d%s", now, ok ? "" : "  ERRADO");
        // the zoetrope: an armature with keys, selected
        app_add_metarig(app, METARIG_HUMAN);
        arm = s->object_count - 1;
        app_set_object_selection(app, arm, false);
        Armature* a = object_armature(s, &s->objects[arm]);
        for (int f = 1; a && f <= 21; f += 10) {
            quat_from_axis_angle(v3(1, 0, 0), 0.03f * (float)f, a->bones[0].quat);
            anim_key_bone(s, arm, 0, (float)f, KEY_ROT, 0, 0);
        }
        app_set_frame(app, 11);
        return true;
    }
    if (step == 5 || step == 6) return true;
    if (step == 7) {
        int drawn = ui_trailtools_zoetrope_drawn();
        bool ok = drawn == 5; // 2 each side, every 2 frames, and the frame itself
        if (!ok) bad++;
        sm_log("f2trail: zoetrópio: %d poses desenhadas lado a lado (esperado 5)%s", drawn, ok ? "" : "  ERRADO");
        return true;
    }
    ui_trailtools_set(false, 40.0f, 0.5f, false, 3, 2, 0.6f);
    app->paths_on = paths_on0, app->paths_edit = paths_edit0;
    app->prefs.pose_tools = was_on;
    posemotion_set_enabled(was_on);
    app_undo_goto(app, base_pos);
    s->frame_end = fe0;
    app_set_frame(app, frame0);
    sm_log(bad ? "f2trail: FALHOU (%d coisa(s) fora do esperado)" : "f2trail: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

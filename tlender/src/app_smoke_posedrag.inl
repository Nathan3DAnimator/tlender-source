// The in-app tests of the optional Pose by dragging tool (plan items AM5, AM6, AM31, AM30), included at the end of
// app_smoke.c (it uses its sm_log, g_sm and helpers). No system input: every step calls the functions the tool's
// buttons and handles call.
//
// TLENDER_SMOKE=f2drag (AM5): a human meta-rig (a plain skeleton) in Pose Mode. With the pose tools off nothing of the
// tool exists; turned on, the rig is prepared, ten test poses are made with the tool's own actions (one per frame,
// with Auto Key), the keys are checked to be plain curves that give the poses back and that a key edited by hand moves
// the pose, undo takes the last action away, and the switch goes back to what it was. The last line says "f2drag: OK"
// or "f2drag: FALHOU".
#include "fbik_char.h"
#include "pose_drag.h"

void ui_posedrag_draw_counts(int* view, int* panel); // ui_pose_drag.c: how many times the handles and the tab were drawn

static vec3 fd_handle(const Armature* a, int h) {
    vec3 p = v3(0, 0, 0);
    posedrag_handle_place(a, a->charmap, h, &p, NULL);
    return p;
}

// A drag of a handle by delta (armature space) through the tool's action. Returns how far it ended from the target.
static float fd_drag(App* app, Armature* a, int h, vec3 delta) {
    vec3 target = v3_add(fd_handle(a, h), delta);
    if (!ui_posedrag_drag(app, h, target, NULL)) return 1e9f;
    return v3_len(v3_sub(fd_handle(a, h), target));
}

static float fd_flex(const Armature* a, int role) {
    float ang[3] = { 0, 0, 0 };
    charlimit_angles(a, a->charmap, role, ang);
    return ang[CLIM_FLEX] * 180.0f / TL_PI;
}

static int fd_key_count(Scene* s, int object) {
    const Action* act = anim_object_action(s, object, s->layer_active, false);
    int n = 0;
    for (int c = 0; act && c < act->curve_count; c++) n += act->curves[c].count;
    return n;
}

#define FD_POSES 10
static bool f2drag_step(App* app, int step) {
    static int bad, base_pos, obj, view0, panel0, done;
    static bool was_on, was_autokey, side_open;
    static int side_tab, frame0;
    static float size; // the rig's height at rest, for the sizes of the drags
    static vec3 recorded[FD_POSES][PH_COUNT];
    Scene* s = &app->scene;
    PoseDrag* d = ui_posedrag_state();
    if (step == 0) {
        bad = done = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        was_on = app->prefs.pose_tools;
        was_autokey = app->autokey;
        frame0 = s->frame_current;
        side_open = app->view.side.open;
        side_tab = app->view.side.tab;
        app->prefs.pose_tools = false;
        posemotion_set_enabled(false);
        ui_posedrag_set_on(app, false);
        app_add_metarig(app, METARIG_HUMAN);
        obj = s->object_count - 1;
        app_set_object_selection(app, obj, false);
        app_set_mode(app, MODE_POSE);
        ui_posedrag_draw_counts(&view0, &panel0);
        bool ok = app->mode == MODE_POSE && object_armature(s, &s->objects[obj]) != NULL;
        if (!ok) bad++;
        sm_log("f2drag: meta-rig humano (objeto %d) no Modo Pose, ferramentas de pose desligadas%s", obj, ok ? "" : "  ERRADO");
        return true;
    }
    Armature* a = obj >= 0 && obj < s->object_count ? object_armature(s, &s->objects[obj]) : NULL;
    if (!a) {
        sm_log("f2drag: FALHOU (sem o rig)");
        return false;
    }
    if (step == 1) {
        // off: no tab, no handles, no input taken, the actions refuse, the rig untouched
        int view, panel;
        ui_posedrag_draw_counts(&view, &panel);
        ui_posedrag_set_on(app, true); // even asked on, it stays off while the preference is off
        vec3 w;
        int pos_before = app->undo_pos;
        bool refused = !ui_posedrag_available(app) && !ui_posedrag_on(app) && !ui_posedrag_switch() && !ui_posedrag_handle_world(app, PH_HIPS, &w) &&
                       !ui_posedrag_input(app, app->view.x + 10, app->view.y + 10, true, true) && !ui_posedrag_drag(app, PH_HIPS, v3(0, 0, 0.5f), NULL) &&
                       ui_posedrag_mirror(app, PMIR_FLIP) == 0 && ui_posedrag_fingers(app, 0, FGP_FIST, 1.0f) == 0;
        bool ok = refused && view == view0 && panel == panel0 && a->charmap == NULL && app->undo_pos == pos_before;
        if (!ok) bad++;
        sm_log("f2drag: desligado: sem aba, sem alças desenhadas (%d), sem entrada, as ações recusam e o rig não tem mapa%s", view - view0, ok ? "" : "  ERRADO");
        app->prefs.pose_tools = true;
        posemotion_set_enabled(true);
        bool prepared = ui_posedrag_prepare(app);
        ui_posedrag_set_on(app, true);
        app->view.side.open = true;
        app->view.side.tab = SIDE_POSEDRAG;
        app->autokey = true;
        app_set_frame(app, 1);
        ui_posedrag_draw_counts(&view0, &panel0);
        size = 1.0f;
        if (a->charmap) {
            int head = charmap_bone(a, a->charmap, CR_HEAD);
            if (head >= 0) size = a->bones[head].head.z - posedrag_rest_floor(a, a->charmap);
        }
        // a key on every mapped bone at frame 1 (what an animator's first "I" on the whole rig does), so each pose's
        // keys are the only thing that changes from frame to frame
        for (int r = CR_NONE + 1; a->charmap && r < CR_COUNT; r++) {
            int b = charmap_control(a, a->charmap, r);
            if (b >= 0) anim_key_bone(s, obj, b, 1.0f, KEY_LOC | KEY_ROT, s->layer_active, 0);
        }
        undo_push(app, "f2drag: keys do descanso");
        ok = prepared && ui_posedrag_on(app) && a->charmap && charmap_missing_main(a->charmap, NULL, 0) == 0;
        if (!ok) bad++;
        sm_log("f2drag: ligado: personagem preparado (%d papéis, altura %.2f m), ferramenta ligada, Auto Key ligado%s", a->charmap ? charmap_mapped_count(a->charmap) : 0,
               size, ok ? "" : "  ERRADO");
        return true;
    }
    if (step >= 2 && step < 2 + FD_POSES) {
        int pose = step - 2;
        float k = size / 1.5f; // the drags below are written for a body whose head joint is 1.5 m up
        if (step == 2) { // the tab and the handles were drawn since the tool went on
            int view, panel;
            ui_posedrag_draw_counts(&view, &panel);
            bool ok = view > view0 && panel > panel0;
            if (!ok) bad++;
            sm_log("f2drag: a aba Pose por arrasto e as alças foram desenhadas (%d e %d vezes)%s", panel - panel0, view - view0, ok ? "" : "  ERRADO");
        }
        app_set_frame(app, 1 + 10 * (pose + 1));
        ui_posedrag_unpin_all(app);
        d->opt.mirror = false;
        int keys_before = fd_key_count(s, obj);
        ui_posedrag_reset(app, PRG_ALL, PRS_REST); // every pose starts from the rest pose
        vec3 foot0[2] = { fd_handle(a, PH_FOOT_L), fd_handle(a, PH_FOOT_R) };
        vec3 hand0[2] = { fd_handle(a, PH_HAND_L), fd_handle(a, PH_HAND_R) };
        float err = 0.0f, feet = 0.0f, tol = 0.01f;
        bool check_feet[2] = { true, true }, ok = true;
        const char* name = "";
        char extra[160] = "";
        switch (pose) {
        case 0:
            name = "agachar";
            err = fd_drag(app, a, PH_HIPS, v3(0, 0.2f * k, -0.2f * k));
            ok = fd_flex(a, CR_SHIN_L) > 30.0f && fd_flex(a, CR_SHIN_R) > 30.0f;
            snprintf(extra, sizeof extra, "joelhos %.0f e %.0f graus", fd_flex(a, CR_SHIN_L), fd_flex(a, CR_SHIN_R));
            break;
        case 1:
            name = "mão direita ao alto";
            err = fd_drag(app, a, PH_HAND_R, v3(0.4f * k, -0.05f * k, 0.4f * k));
            break;
        case 2: {
            name = "mãos à frente (espelho ao vivo)";
            d->opt.mirror = true;
            err = fd_drag(app, a, PH_HAND_L, v3(-0.4f * k, -0.4f * k, -0.08f * k));
            vec3 hl = fd_handle(a, PH_HAND_L), hr = fd_handle(a, PH_HAND_R);
            float sym = v3_len(v3_sub(hr, v3(-hl.x, hl.y, hl.z)));
            ok = sym < 0.005f;
            snprintf(extra, sizeof extra, "a outra mão a %.2f mm do espelho", sym * 1000.0f);
            d->opt.mirror = false;
            break;
        }
        case 3:
            name = "passo";
            err = fd_drag(app, a, PH_FOOT_L, v3(0, -0.3f * k, 0.1f * k));
            check_feet[0] = false;
            break;
        case 4:
            name = "inclinar o tronco";
            err = fd_drag(app, a, PH_CHEST, v3(0, -0.2f * k, -0.05f * k));
            break;
        case 5: {
            name = "olhar para o lado";
            float q0[4], turn[4], want[4], got[4], inv[4], dq[4];
            vec3 p0 = fd_handle(a, PH_HEAD);
            posedrag_handle_place(a, a->charmap, PH_HEAD, NULL, q0);
            quat_from_axis_angle(v3(0, 0, 1), 40.0f * TL_PI / 180.0f, turn);
            quat_mul(turn, q0, want);
            ok = ui_posedrag_drag(app, PH_HEAD, p0, want);
            posedrag_handle_place(a, a->charmap, PH_HEAD, NULL, got);
            quat_conjugate(want, inv);
            quat_mul(got, inv, dq);
            float off = 2.0f * acosf(fminf(1.0f, fabsf(dq[0]))) * 180.0f / TL_PI;
            err = v3_len(v3_sub(fd_handle(a, PH_HEAD), p0));
            ok = ok && off < 1.0f;
            snprintf(extra, sizeof extra, "a %.2f graus do pedido", off);
            break;
        }
        case 6:
            name = "mão direita na canela";
            err = fd_drag(app, a, PH_HAND_R, v3_sub(v3_add(fd_handle(a, PH_KNEE_R), v3(-0.02f * k, -0.15f * k, -0.1f * k)), hand0[1]));
            break;
        case 7:
            name = "chute";
            err = fd_drag(app, a, PH_FOOT_R, v3(0, -0.4f * k, 0.35f * k));
            check_feet[1] = false;
            break;
        case 8: {
            name = "cotovelo para baixo (dica)";
            fd_drag(app, a, PH_HAND_L, v3(-0.2f * k, -0.15f * k, 0));
            vec3 hand = fd_handle(a, PH_HAND_L), elbow = fd_handle(a, PH_ELBOW_L);
            fd_drag(app, a, PH_ELBOW_L, v3(0, 0, -0.15f * k));
            err = v3_len(v3_sub(fd_handle(a, PH_HAND_L), hand));
            float down = elbow.z - fd_handle(a, PH_ELBOW_L).z;
            tol = 0.0005f;
            ok = down > 0.04f * k;
            snprintf(extra, sizeof extra, "cotovelo desceu %.0f mm, a mão ficou", down * 1000.0f);
            break;
        }
        default: {
            name = "sentar com a mão no joelho e um punho";
            float e1 = fd_drag(app, a, PH_HIPS, v3(0, 0.3f * k, -0.4f * k));
            ui_posedrag_pin(app, PH_HIPS, 1);
            vec3 knee = fd_handle(a, PH_KNEE_L);
            err = fd_drag(app, a, PH_HAND_L, v3_sub(v3(knee.x, knee.y - 0.03f * k, knee.z + 0.08f * k), fd_handle(a, PH_HAND_L)));
            float hips_moved = v3_len(v3_sub(fd_handle(a, PH_HIPS), d->pin_pos[PH_HIPS]));
            int fingers = ui_posedrag_fingers(app, 2, FGP_FIST, 1.0f);
            ok = e1 < 0.01f && hips_moved < 0.0005f && fingers == 15;
            snprintf(extra, sizeof extra, "quadril a %.2f mm do alvo e preso (mexeu %.3f mm); punho na mão direita: %d ossos", e1 * 1000.0f, hips_moved * 1000.0f, fingers);
            ui_posedrag_unpin_all(app);
            break;
        }
        }
        for (int i = 0; i < 2; i++)
            if (check_feet[i]) feet = fmaxf(feet, v3_len(v3_sub(fd_handle(a, PH_FOOT_L + i), foot0[i])));
        int out = charlimit_check(a, a->charmap, NULL, NULL, 0);
        int keys = fd_key_count(s, obj) - keys_before;
        for (int h = 0; h < PH_COUNT; h++) recorded[pose][h] = fd_handle(a, h);
        bool good = ok && err < tol && feet < 0.0005f && out == 0 && keys > 0;
        if (!good) bad++;
        done += good;
        sm_log("f2drag: pose %d (%s): alça a %.2f mm do alvo; pés plantados mexeram %.4f mm; %d juntas fora do limite; %d keys novas no quadro %d%s%s%s", pose + 1, name,
               err * 1000.0f, feet * 1000.0f, out, keys, s->frame_current, extra[0] ? "; " : "", extra, good ? "" : "  ERRADO");
        return true;
    }
    if (step == 2 + FD_POSES) {
        // the keys are plain curves of the armature object's action, on bones, location and rotation only; going back to
        // each frame gives each pose back
        const Action* act = anim_object_action(s, obj, s->layer_active, false);
        int curves = act ? act->curve_count : 0, plain = 0;
        for (int c = 0; c < curves; c++) {
            const FCurve* fc = &act->curves[c];
            bool rot = fc->channel == CH_ROT_X || fc->channel == CH_ROT_Y || fc->channel == CH_ROT_Z || fc->channel == CH_ROT_W;
            bool loc = fc->channel == CH_LOC_X || fc->channel == CH_LOC_Y || fc->channel == CH_LOC_Z;
            plain += fc->bone[0] && armature_find_bone(a, fc->bone) >= 0 && (rot || loc) && !fc->prop[0];
        }
        float worst = 0.0f;
        for (int pose = 0; pose < FD_POSES; pose++) {
            app_set_frame(app, 1 + 10 * (pose + 1));
            for (int h = 0; h < PH_COUNT; h++) worst = fmaxf(worst, v3_len(v3_sub(fd_handle(a, h), recorded[pose][h])));
        }
        // a key edited the way the Graph Editor edits it (its value changed) moves the pose
        app_set_frame(app, 21);
        int ub = charmap_bone(a, a->charmap, CR_UPPER_ARM_R);
        vec3 hand_before = fd_handle(a, PH_HAND_R);
        bool edited = false;
        Action* wact = anim_object_action(s, obj, s->layer_active, false);
        for (int c = 0; wact && ub >= 0 && c < wact->curve_count && !edited; c++) {
            FCurve* fc = &wact->curves[c];
            if (strcmp(fc->bone, a->bones[ub].name) != 0 || fc->channel != CH_ROT_X) continue;
            for (int kk = 0; kk < fc->count; kk++)
                if (fabsf(fc->keys[kk].frame - 21.0f) < 0.5f) {
                    fc->keys[kk].value += 0.25f;
                    fc->keys[kk].ly += 0.25f, fc->keys[kk].ry += 0.25f;
                    edited = true;
                }
        }
        if (wact) wact->revision++;
        app_anim_changed(app);
        float hand_moved = v3_len(v3_sub(fd_handle(a, PH_HAND_R), hand_before));
        bool ok = done == FD_POSES && curves > 0 && plain == curves && worst < 0.001f && edited && hand_moved > 0.02f;
        if (!ok) bad++;
        sm_log("f2drag: %d de %d poses; %d curvas na ação, %d são de osso (posição ou rotação); voltar a cada quadro dá a pose (pior %.3f mm); uma key editada à mão move a mão %.0f mm%s",
               done, FD_POSES, curves, plain, worst * 1000.0f, hand_moved * 1000.0f, ok ? "" : "  ERRADO");
        undo_push(app, "f2drag: key editada");
        return true;
    }
    if (step == 3 + FD_POSES) {
        // undo: one step takes a drag and its keys away; a cancelled drag leaves no trace
        app_set_frame(app, 111);
        undo_push(app, "f2drag: quadro 111"); // the state the undo goes back to
        int pos0 = app->undo_pos, keys0 = fd_key_count(s, obj);
        vec3 h0 = fd_handle(a, PH_HAND_L);
        float e = fd_drag(app, a, PH_HAND_L, v3(-0.2f * size / 1.5f, -0.2f * size / 1.5f, 0.1f * size / 1.5f));
        int pos1 = app->undo_pos, keys1 = fd_key_count(s, obj);
        app_undo(app);
        a = object_armature(s, &s->objects[obj]);
        float back = v3_len(v3_sub(fd_handle(a, PH_HAND_L), h0));
        int keys2 = fd_key_count(s, obj);
        // (with the undo stack full, Preferences > undo steps, the position stays and the oldest step is dropped: what
        // counts is that ONE undo takes the drag and its keys away)
        bool ok = e < 0.01f && (pos1 == pos0 + 1 || pos1 == pos0) && keys1 > keys0 && back < 1e-5f && keys2 == keys0;
        if (!ok) bad++;
        sm_log("f2drag: um arrasto é um passo de desfazer (%d) com %d keys; desfazer devolve a pose (%.2e m) e tira as keys%s", pos1 - pos0, keys1 - keys0, back,
               ok ? "" : "  ERRADO");
        return true;
    }
    ui_posedrag_set_on(app, false);
    app->view.side.open = side_open;
    app->view.side.tab = side_tab;
    app->autokey = was_autokey;
    app->prefs.pose_tools = was_on;
    posemotion_set_enabled(was_on);
    sm_back_to_object(app);
    app_undo_goto(app, base_pos);
    app_set_frame(app, frame0);
    sm_log(bad ? "f2drag: FALHOU (%d coisa(s) fora do esperado)" : "f2drag: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

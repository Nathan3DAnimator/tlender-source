// The in-app test of the output on a control rig (plan item AM6), included at the end of app_smoke.c after
// app_smoke_posedrag.inl (it uses its fd_ helpers).
//
// TLENDER_SMOKE=f2rigout: the generated human auto-rig (a control rig: arms in FK, legs in IK, the spine on its
// curve) posed by dragging with Auto Key. The keys must be on the controls an animator would key (the FK controls of a
// limb in FK, the IK control and the pole of a limb in IK, the torso for the hips), never on the inner bones of the
// rig, and be plain curves a key of which, edited, moves the pose. Then "bake on the bones" and "limbs to FK".
#include "pose_rigout.h"

static bool fr_has_curve(Scene* s, int obj, const char* bone, bool loc) {
    const Action* act = anim_object_action(s, obj, s->layer_active, false);
    for (int c = 0; act && c < act->curve_count; c++) {
        const FCurve* fc = &act->curves[c];
        bool is_loc = fc->channel == CH_LOC_X || fc->channel == CH_LOC_Y || fc->channel == CH_LOC_Z;
        if (strcmp(fc->bone, bone) == 0 && fc->channel != CH_PROP && is_loc == loc && fc->count > 0) return true;
    }
    return false;
}

// The curves of the action on bones: how many, and how many sit on bones with the prefix (the inner bones of the rig).
static int fr_curves(Scene* s, int obj, const char* prefix, int* on_prefix) {
    const Action* act = anim_object_action(s, obj, s->layer_active, false);
    int n = 0;
    *on_prefix = 0;
    for (int c = 0; act && c < act->curve_count; c++) {
        const FCurve* fc = &act->curves[c];
        if (!fc->bone[0] || fc->channel == CH_PROP) continue;
        n++;
        if (strncmp(fc->bone, prefix, strlen(prefix)) == 0) (*on_prefix)++;
    }
    return n;
}

static bool f2rigout_step(App* app, int step) {
    static int bad, base_pos, rig, frame0;
    static bool was_on, was_autokey;
    Scene* s = &app->scene;
    bool *respect_ik, *bake_bones;
    ui_posedrag_rig_options(&respect_ik, &bake_bones);
    if (step == 0) {
        bad = 0;
        sm_back_to_object(app);
        base_pos = app->undo_pos;
        was_on = app->prefs.pose_tools;
        was_autokey = app->autokey;
        frame0 = s->frame_current;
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
        ui_posedrag_set_on(app, true);
        *respect_ik = true;
        *bake_bones = false;
        app->autokey = true;
        app_set_frame(app, 1);
        ok = ok && ui_posedrag_on(app) && ui_posedrag_rig(app) != NULL;
        if (!ok) bad++;
        sm_log("f2rigout: auto-rig humano gerado (objeto %d) no Modo Pose, ferramenta ligada, rig de controle reconhecido%s", rig, ok ? "" : "  ERRADO");
        return true;
    }
    Armature* a = rig >= 0 && rig < s->object_count ? object_armature(s, &s->objects[rig]) : NULL;
    if (!a || !a->charmap) {
        sm_log("f2rigout: FALHOU (sem o rig)");
        return false;
    }
    if (step == 1) {
        // the right hand (the arm is in FK): keys on its FK controls
        float e = fd_drag(app, a, PH_HAND_R, v3(0.25f, -0.3f, -0.25f));
        int inner, mch;
        int curves = fr_curves(s, rig, "DEF-", &inner);
        fr_curves(s, rig, "MCH-", &mch);
        bool ok = e < 0.005f && fr_has_curve(s, rig, "upper_arm_fk.R", false) && fr_has_curve(s, rig, "forearm_fk.R", false) && inner == 0 && mch == 0 && curves > 0;
        if (!ok) bad++;
        sm_log("f2rigout: mão direita (braço em FK): a %.2f mm do alvo; keys em upper_arm_fk.R e forearm_fk.R; %d curvas de osso, %d em DEF e %d em MCH%s", e * 1000.0f,
               curves, inner, mch, ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 2) {
        // the hips (the legs are in IK and stay in IK): the torso moves, the poles follow the knees
        app_set_frame(app, 11);
        vec3 foot = fd_handle(a, PH_FOOT_L);
        float e = fd_drag(app, a, PH_HIPS, v3(0, 0.15f, -0.2f));
        float feet = v3_len(v3_sub(fd_handle(a, PH_FOOT_L), foot));
        int p = rig_prop_find(s, rig, "foot_ik.L", "IK_FK");
        float ikfk = p >= 0 ? s->rig.props[p].value : -1.0f;
        const PoseRig* pr = ui_posedrag_rig(app);
        bool ok = e < 0.005f && feet < 0.002f && fr_has_curve(s, rig, "torso", true) && fr_has_curve(s, rig, "thigh_pole.L", true) && ikfk == 0.0f && pr && pr->ik_limbs == 2;
        if (!ok) bad++;
        sm_log("f2rigout: quadril (pernas em IK): a %.2f mm do alvo; pé plantado mexeu %.3f mm; keys de posição no torso e no polo thigh_pole.L; a perna continua em IK (IK_FK %.0f); joelho %.0f graus%s",
               e * 1000.0f, feet * 1000.0f, ikfk, fd_flex(a, CR_SHIN_L), ok ? "" : "  ERRADO");
        return true;
    }
    if (step == 3) {
        // a foot (its leg in IK): the IK control goes; then a key of the FK forearm edited by hand moves the hand
        app_set_frame(app, 21);
        float e = fd_drag(app, a, PH_FOOT_L, v3(0, -0.3f, 0.15f));
        bool ikkey = fr_has_curve(s, rig, "foot_ik.L", true);
        app_set_frame(app, 1);
        vec3 hand = fd_handle(a, PH_HAND_R);
        bool edited = false;
        Action* act = anim_object_action(s, rig, s->layer_active, false);
        for (int c = 0; act && c < act->curve_count && !edited; c++) {
            FCurve* fc = &act->curves[c];
            if (strcmp(fc->bone, "forearm_fk.R") != 0 || fc->channel != CH_ROT_X) continue;
            for (int k = 0; k < fc->count; k++)
                if (fabsf(fc->keys[k].frame - 1.0f) < 0.5f) {
                    fc->keys[k].value += 0.2f;
                    fc->keys[k].ly += 0.2f, fc->keys[k].ry += 0.2f;
                    edited = true;
                }
        }
        if (act) act->revision++;
        app_anim_changed(app);
        float moved = v3_len(v3_sub(fd_handle(a, PH_HAND_R), hand));
        int inner, mch;
        int curves = fr_curves(s, rig, "DEF-", &inner);
        fr_curves(s, rig, "MCH-", &mch);
        bool ok = e < 0.005f && ikkey && edited && moved > 0.01f && inner == 0 && mch == 0;
        if (!ok) bad++;
        sm_log("f2rigout: pé esquerdo (perna em IK): a %.2f mm do alvo, key de posição no controle foot_ik.L; uma key do forearm_fk.R editada à mão move a mão %.0f mm; %d curvas de osso, nenhuma em DEF (%d) ou MCH (%d)%s",
               e * 1000.0f, moved * 1000.0f, curves, inner, mch, ok ? "" : "  ERRADO");
        undo_push(app, "f2rigout: key editada");
        return true;
    }
    if (step == 4) {
        // bake on the bones: the deform bones get keys too; then the limbs to FK keeping the pose
        app_set_frame(app, 31);
        *bake_bones = true;
        float e = fd_drag(app, a, PH_HAND_L, v3(-0.2f, -0.25f, 0.1f));
        *bake_bones = false;
        int inner, mch;
        fr_curves(s, rig, "DEF-", &inner);
        fr_curves(s, rig, "MCH-", &mch);
        vec3 before[PH_COUNT];
        for (int h = 0; h < PH_COUNT; h++) before[h] = fd_handle(a, h);
        int switched = ui_posedrag_limbs_to_fk(app);
        float moved = 0.0f;
        for (int h = 0; h < PH_COUNT; h++) moved = fmaxf(moved, v3_len(v3_sub(fd_handle(a, h), before[h])));
        int p = rig_prop_find(s, rig, "foot_ik.L", "IK_FK");
        float ikfk = p >= 0 ? s->rig.props[p].value : -1.0f;
        bool ok = e < 0.01f && inner > 0 && mch == 0 && switched == 3 && ikfk == 1.0f && moved < 0.005f;
        if (!ok) bad++;
        sm_log("f2rigout: assar nos ossos: %d curvas em ossos DEF (MCH %d); passar para FK: %d propriedades, IK_FK da perna %.0f, a pose mexeu %.3f mm%s", inner, mch, switched,
               ikfk, moved * 1000.0f, ok ? "" : "  ERRADO");
        return true;
    }
    ui_posedrag_set_on(app, false);
    *respect_ik = true;
    *bake_bones = false;
    app->autokey = was_autokey;
    app->prefs.pose_tools = was_on;
    posemotion_set_enabled(was_on);
    sm_back_to_object(app);
    app_undo_goto(app, base_pos);
    app_set_frame(app, frame0);
    sm_log(bad ? "f2rigout: FALHOU (%d coisa(s) fora do esperado)" : "f2rigout: OK (%d coisa(s) fora do esperado)", bad);
    return false;
}

// TLENDER_SMOKE=rgrig ("Configurar rig" in the Retarget window, 20/11/2026) in the running program: a generated human rig
// is the character, the RGB MoCap FBX of the tests (tests/data/fbx/rgbmocap/exmr_a_ref.fbx) the motion; the window's
// "Configurar rig" part: the arms set to FK and the legs to IK, the fields filled by what the rig has, saved as a profile
// (into the library of a test APPDATA: tools/smoke_rgrig.ps1), everything set back to automatic, the target picked again
// (the profile applied by itself brings the modes back), the bake (two limbs by the IK), the phone's layout.
// TLENDER_SMOKE_SHOT_DIR=<folder>: pictures rgretarget_rgrig_<n>.png. Ends "rgrig: OK" or "rgrig: FALHOU".
#include "retarget_profile.h"

static bool rgrig_step(App* app, int step) {
    (void)step;
    static int stage = 0, bad = 0, rig = -1, src = -1;
    static double hold_until = 0;
    static const char* shot;
    Scene* s = &app->scene;
    RetargetJob* j = ui_retarget_job(app);
    if (tl_time_seconds() < hold_until) return true;
    if (shot) {
        rgretarget_shot(app, shot);
        shot = NULL;
    }
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        app_set_workspace(app, WS_ANIMATION);
        sm_back_to_object(app);
        posemotion_set_enabled(false);
        // the profile an earlier run saved in the test library would be applied by itself to the target (its fields
        // already filled): out first, the run starts from the rig alone
        {
            char dir[1024], file[1200];
            if (rtprof_library_dir(dir, sizeof dir)) {
                rtprof_path(dir, "Smoke Configurar rig", file, sizeof file);
                if (rtprof_delete(file)) sm_log("rgrig: perfil de uma rodada anterior apagado da biblioteca de teste");
            }
        }
        rig = p3_human_rig(app, NULL);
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
        if (src >= 0) ui_retarget_window_open(app, src, rig); // (another smoke than rgretarget: the import does not open it)
        bool ok = rig >= 0 && src >= 0 && j->src == src && j->dst == rig && rtjob_ready(j, s);
        ui_retarget_source_beside(app, rig);
        for (int i = 0; i < s->object_count; i++)
            if (i != src && i != rig) s->objects[i].hide = true;
        app_set_object_selection(app, rig, true);
        app_frame_selected(app);
        ui_retarget_window_set_tab(2);
        if (!ok) bad++;
        sm_log("rgrig: rig humano %d, movimento %d (%s), janela na parte Configurar rig%s", rig, src, found ? "FBX dos testes" : "FBX NÃO ACHADO", ok ? "" : "  ERRADO");
        stage = ok ? 1 : 99;
        shot = "rgrig_1_configurar";
        hold_until = tl_time_seconds() + 0.6;
        return true;
    }
    case 1: {
        // arms in FK, legs in IK; the fields filled by what the rig has
        for (int l = 0; l < POSERIG_LIMBS; l++) ui_retarget_rig_set_mode(app, l, l < 2 ? PRL_FK : PRL_IK);
        int filled = ui_retarget_rig_autofill(app);
        bool ik[POSERIG_LIMBS];
        for (int l = 0; l < POSERIG_LIMBS; l++) ik[l] = ui_retarget_rig_limb_ik(app, l, NULL);
        bool ok = filled > 0 && !ik[0] && !ik[1] && ik[2] && ik[3] && j->rig.limb[2].ik[0] && j->rig.limb[2].pole[0] && j->rig.body[0];
        if (!ok) bad++;
        sm_log("rgrig: braços em FK, pernas em IK (%d %d %d %d); %d campos preenchidos (pé E: controle %s, polo %s, chave %s > %s; corpo %s)%s", ik[0], ik[1], ik[2],
               ik[3], filled, j->rig.limb[2].ik, j->rig.limb[2].pole, j->rig.limb[2].switch_bone, j->rig.limb[2].switch_prop, j->rig.body, ok ? "" : "  ERRADO");
        stage++;
        shot = "rgrig_2_modos";
        hold_until = tl_time_seconds() + 0.6;
        return true;
    }
    case 2: {
        // saved as a profile, set back to automatic, the target picked again: the profile brings it back
        PoseRigSetup want = j->rig;
        bool saved = ui_retarget_profile_save(app, "Smoke Configurar rig");
        ui_retarget_rig_reset(app);
        bool reset = poserig_setup_is_default(&j->rig);
        bool again = ui_retarget_choose_target(app, rig);
        bool back = !memcmp(&j->rig, &want, sizeof want);
        bool ok = saved && reset && again && back;
        if (!ok) bad++;
        sm_log("rgrig: perfil salvo %d, tudo automático %d, destino de novo com o perfil \"%s\" aplicado: Configurar rig de volta %d%s", saved, reset,
               ui_retarget_profile_applied(), back, ok ? "" : "  ERRADO");
        stage++;
        return true;
    }
    case 3: {
        RetargetReport rep;
        memset(&rep, 0, sizeof rep);
        int frames = ui_retarget_window_bake(app, &rep);
        bool ok = frames > 0 && rep.ik_limbs == 2 && rep.bones_keyed > 0;
        if (!ok) bad++;
        sm_log("rgrig: assado: %d quadros, %d ossos com keys, %d membros pelo IK (as pernas)%s", frames, rep.bones_keyed, rep.ik_limbs, ok ? "" : "  ERRADO");
        app_set_frame(app, j->frame_start + (j->frame_end - j->frame_start) / 2);
        app_evaluate(app);
        stage++;
        shot = "rgrig_3_assado";
        hold_until = tl_time_seconds() + 0.6;
        return true;
    }
    case 4: {
        ui_retarget_window_force_phone(true);
        ui_retarget_window_open(app, -1, -1);
        ui_retarget_window_set_tab(2);
        stage++;
        shot = "rgrig_4_celular";
        hold_until = tl_time_seconds() + 0.6;
        return true;
    }
    case 5:
        ui_retarget_window_force_phone(false);
        ui_retarget_window_close(app);
        stage = 99;
        return true;
    default:
        sm_log(bad ? "rgrig: FALHOU (%d coisa(s) fora do esperado)" : "rgrig: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
}

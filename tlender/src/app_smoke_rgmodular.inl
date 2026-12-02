// TLENDER_SMOKE=rgmodular (the modular face of the Retarget window, 20/11/2026) in the running program: a studio
// character whose shape keys are moved by drivers from a face panel's sliders (TLENDER_RG_CHAR, required: the files are
// private, the path is given when it runs), the motion and the face of TLENDER_RG_SOURCE (an RGB MoCap project folder,
// required). The Retarget window on its Face part: the map made by itself goes by the sliders, the
// Portuguese preset, jawOpen tested (the slider moves, the driver opens the mouth), an own expression on a key that
// ARKit has no counterpart for, many to many (the funnel opens the jaw a little too), Bake with the face (keys on the
// sliders), the phone's layout. Pictures of the Tlender window (TLENDER_SMOKE_SHOT_DIR): rgretarget_modular_*.png. Run it
// with APPDATA in a test folder (tools/smoke_rgmodular.ps1). Ends "rgmodular: OK" or "rgmodular: FALHOU". Nothing of the
// user's files is written.

// A shape key's value on the target's face meshes (the first that has it), -1 when none has it
static float rgmodular_key(App* app, const char* key) {
    RtFace* f = ui_retarget_face(app);
    Scene* s = &app->scene;
    for (int i = 0; i < f->fi.mesh_count; i++) {
        int o = f->fi.meshes[i];
        const Mesh* m = o >= 0 && o < s->object_count && s->objects[o].mesh >= 0 ? &s->meshes[s->objects[o].mesh] : NULL;
        int k = m ? shapekey_find(m, key) : -1;
        if (k > 0) return m->sk->keys[k].value;
    }
    return -1.0f;
}

// The view on the face, far enough for a big cartoon head (the whole face and the panel beside it)
static void rgmodular_face_view(App* app) {
    RtFace* f = ui_retarget_face(app);
    rgrosto_face_view(app, f->fi.arm);
    Scene* s = &app->scene;
    float sc = f->fi.arm >= 0 ? v3_len(mat4_mul_dir(object_matrix(&s->objects[f->fi.arm]), v3(1, 0, 0))) : 1.0f;
    float hl = f->fi.head_len * sc;
    if (hl > 0.0f) {
        app->view.dist = fmaxf(0.55f, hl * 6.0f);
        app->view.target = v3_add(app->view.target, v3(hl * 0.8f, 0, 0)); // the head and the panel on the left half
    }
    app->view.show_bones = true; // the panel's sliders seen
    app_evaluate(app);
}

// The first entry of an expression that moves a bone (the slider it goes by), "" when none
static const char* rgmodular_bone_of(RtFace* f, int expr) {
    int idx[16];
    int n = rtface_entries(f, expr, idx, 16);
    for (int k = 0; k < n && k < 16; k++)
        if (f->prof->map[idx[k]].kind != MRT_FT_KEY) return f->prof->map[idx[k]].target;
    return "";
}

static bool rgmodular_step(App* app, int step) {
    (void)step;
    static int stage = 0, bad = 0, src = -1, own = -1;
    static double hold_until = 0;
    static const char* shot;
    Scene* s = &app->scene;
    RetargetJob* j = ui_retarget_job(app);
    RtFace* f = ui_retarget_face(app);
    if (tl_time_seconds() < hold_until) return true;
    if (shot) {
        rgretarget_shot(app, shot);
        shot = NULL;
    }
    const char* project = getenv("TLENDER_RG_SOURCE");
    if (!project || !project[0]) { // no default: the project folder is the user's (<engine folder>\projects\<name>\exmr)
        sm_log("rgmodular: FALHOU (TLENDER_RG_SOURCE vazio: a pasta do projeto do RGB MoCap)");
        stage = 0;
        return false;
    }
    const char* character = getenv("TLENDER_RG_CHAR");
    int jaw = face_arkit_find("jawOpen");
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        bool blend = character && strstr(character, ".blend") && !strstr(character, ".tlend");
        char rep[512] = "";
        bool ok = character && character[0] && (blend ? app_import_blend(app, character, NULL, rep, sizeof rep) : rgrosto_import(app, character));
        ui_retarget_window_close(app);
        app_set_workspace(app, WS_ANIMATION);
        sm_back_to_object(app);
        if (!ok) bad++;
        sm_log("rgmodular: personagem de estúdio %s (%d objetos)", ok ? "aberto" : "NÃO ABRIU (TLENDER_RG_CHAR)", s->object_count);
        stage = ok ? 1 : 99;
        hold_until = tl_time_seconds() + 0.3;
        return true;
    }
    case 1: {
        char err[256] = "";
        MocapRigMotion m;
        memset(&m, 0, sizeof m);
        src = -1;
        if (mocap_rig_motion_load(project, "corrected_initial", &m, err, sizeof err)) {
            MocapRigSceneOptions o;
            memset(&o, 0, sizeof o);
            o.name = "Mocap ExMR";
            o.set_fps = o.set_range = true;
            src = mocap_rig_motion_to_scene(s, &m, &o, err, sizeof err);
            mocap_rig_motion_free(&m);
        }
        if (src >= 0) ui_retarget_window_open(app, src, -1);
        char root[1100];
        MocapFaceCapture fc;
        memset(&fc, 0, sizeof fc);
        FaceAnim fa;
        bool face = mfc_root_for(project, root, sizeof root, err, sizeof err) && mfc_load(root, &fc, err, sizeof err) &&
                    mfc_to_faceanim(&fc, project, true, s->frame_start > 0 ? s->frame_start : 1, &fa, err, sizeof err) &&
                    ui_retarget_face_set_source_anim(app, &fa, TR("Rastreio do rosto da aba Mocap"));
        if (face) faceanim_free(&fa);
        mfc_free(&fc);
        ui_retarget_window_set_tab(1);
        ui_retarget_face_select(jaw);
        int c[RTF_EXPR_STATE_COUNT];
        rtface_counts(f, s, c);
        int driven = 0;
        const char* names[256];
        int nk = rtface_target_keys(f, s, names, 256);
        for (int k = 0; k < nk && k < 256; k++) driven += rtface_key_driven(f, s, names[k]);
        const char* jb = rgmodular_bone_of(f, jaw);
        bool ok = src >= 0 && face && f->dst >= 0 && driven > 0 && jb[0];
        if (!ok) bad++;
        sm_log("rgmodular: destino \"%s\"; %d shape keys, %d com driver; mapa automático %d sugeridas, %d sem alvo; jawOpen pelo osso \"%s\"; rosto do mocap %d quadros%s%s",
               f->dst >= 0 ? s->objects[f->dst].name : "-", nk, driven, c[RTF_EXPR_SUGGESTED], c[RTF_EXPR_NONE], jb, f->ns, err[0] ? "; " : "", err);
        stage = ok ? 2 : 99;
        shot = "modular_janela";
        hold_until = tl_time_seconds() + 0.8;
        return true;
    }
    case 2: {
        int n = ui_retarget_face_apply_preset(app, 0);
        int c[RTF_EXPR_STATE_COUNT];
        rtface_counts(f, s, c);
        ui_retarget_preview(app, ui_retarget_preview_target(), false);
        ui_retarget_face_select(jaw);
        rgmodular_face_view(app);
        bool ok = n > 10 && rtface_expr_state(f, s, jaw) == RTF_EXPR_OK;
        if (!ok) bad++;
        sm_log("rgmodular: predefinição \"%s\": %d ligações, %d expressões ligadas, %d sugeridas%s", TR(mrt_face_preset_name(0)), n, c[RTF_EXPR_OK],
               c[RTF_EXPR_SUGGESTED], ok ? "" : "  FALHOU");
        stage = 3;
        shot = "modular_predefinicao";
        hold_until = tl_time_seconds() + 0.8;
        return true;
    }
    case 3: {
        float before = rgmodular_key(app, "BocaAbre");
        ui_retarget_face_test(app, 1.0f);
        app_evaluate(app);
        float after = rgmodular_key(app, "BocaAbre"), teeth = rgmodular_key(app, "DenteAbre");
        bool ok = after > 0.9f && before < 0.1f;
        if (!ok) bad++;
        sm_log("rgmodular: testar jawOpen em 1: o slider \"%s\" anda, o driver abre a boca: BocaAbre %.2f > %.2f, DenteAbre %.2f%s", rgmodular_bone_of(f, jaw),
               (double)before, (double)after, (double)teeth, ok ? "" : "  FALHOU");
        stage = 4;
        shot = "modular_testar_boca";
        hold_until = tl_time_seconds() + 0.8;
        return true;
    }
    case 4: {
        // an own expression on a key ARKit has no counterpart for, fed from the source by the upper lip's shrug
        ui_retarget_face_test(app, 0.0f);
        own = ui_retarget_face_new_expr(app, "Dentes", "Dente move");
        int e = own >= 0 ? ui_retarget_face_add_key(app, "DenteMove") : -1;
        int r = own >= 0 ? ui_retarget_face_add_route(app, face_arkit_find("mouthShrugUpper"), 1.0f) : -1;
        ui_retarget_face_test(app, 1.0f);
        app_evaluate(app);
        float v = rgmodular_key(app, "DenteMove");
        bool ok = own >= 0 && e >= 0 && r >= 0 && v > 0.9f && f->prof->map[e].kind != MRT_FT_KEY;
        if (!ok) bad++;
        sm_log("rgmodular: expressão própria \"Dente move\" (grupo Dentes) > DenteMove pelo osso \"%s\", vem de mouthShrugUpper; testar: DenteMove %.2f%s",
               e >= 0 ? f->prof->map[e].target : "-", (double)v, ok ? "" : "  FALHOU");
        stage = 5;
        shot = "modular_propria";
        hold_until = tl_time_seconds() + 0.8;
        return true;
    }
    case 5: {
        // many to many: the funnel opens the jaw a little too
        ui_retarget_face_test(app, 0.0f);
        ui_retarget_face_select(jaw);
        int r = ui_retarget_face_add_route(app, face_arkit_find("mouthFunnel"), 0.3f);
        float in[FACEANIM_CHANNELS] = { 0 }, ev[MRT_EXPR_TOTAL];
        in[face_arkit_find("mouthFunnel")] = 1.0f;
        rtface_expr_values(f, in, ev);
        bool ok = r >= 0 && rtface_routes(f, jaw, NULL, 0) == 2 && fabsf(ev[jaw] - 0.3f) < 1e-3f;
        if (!ok) bad++;
        sm_log("rgmodular: jawOpen <- jawOpen 1 + mouthFunnel 0,3 (o funil em 1 dá a mandíbula %.2f)%s", (double)ev[jaw], ok ? "" : "  FALHOU");
        stage = 6;
        shot = "modular_muitos";
        hold_until = tl_time_seconds() + 0.8;
        return true;
    }
    case 6: {
        for (int i = 0; i < s->object_count; i++)
            if (object_armature(s, &s->objects[i])) s->objects[i].hide = false;
        RetargetReport rep;
        memset(&rep, 0, sizeof rep);
        int frames = ui_retarget_window_bake(app, &rep);
        const RtfBakeReport* fr = rtjob_last_face_bake();
        // the mouth over the baked frames, from the sliders' keys through the drivers, against what the source asks (the
        // jaw's expression: its own value and the funnel's 0,3; the mouth's key a little less where the funnel closes it)
        float top = 0.0f, want = 0.0f, worst = 0.0f;
        int at = fr->first;
        for (int fm = fr->first; fr->frames > 0 && fm <= fr->last; fm += 2) {
            app_set_frame(app, fm);
            app_evaluate(app);
            float v = rgmodular_key(app, "DenteAbre"), in[FACEANIM_CHANNELS], ev[MRT_EXPR_TOTAL];
            if (!rtface_sample(f, s, fm, in)) continue;
            for (int c = 0; c < FACEANIM_CHANNELS; c++) in[c] *= f->prof->face_gain > 0.0f ? f->prof->face_gain : 1.0f;
            rtface_expr_values(f, in, ev);
            worst = fmaxf(worst, fabsf(v - ev[jaw]));
            if (ev[jaw] > want) want = ev[jaw];
            if (v > top) top = v, at = fm;
        }
        bool ok = frames > 0 && fr->frames > 0 && fr->keys > 0 && fr->meshes == 0 && worst < 0.05f;
        if (!ok) bad++;
        sm_log("rgmodular: assado: %d quadros; rosto %d quadros, %d keys nos ossos, %d malhas com ação nova; os dentes abrem até %.2f (quadro %d), a origem "
               "pede até %.2f, maior diferença %.3f%s",
               frames, fr->frames, fr->keys, fr->meshes, (double)top, at, (double)want, (double)worst, ok ? "" : "  FALHOU");
        app_set_frame(app, at);
        app_evaluate(app);
        rgmodular_face_view(app);
        stage = 7;
        shot = "modular_assado";
        hold_until = tl_time_seconds() + 1.0;
        return true;
    }
    case 7: {
        ui_retarget_window_close(app);
        for (int i = 0; i < TL_MAX_FLOATS; i++)
            if (app->floats[i].used && app->floats[i].editor == ED_RETARGET) app->floats[i].used = false;
        ui_retarget_window_force_phone(true);
        ui_retarget_window_open(app, src, j->dst);
        ui_retarget_window_set_tab(1);
        ui_retarget_face_select(own >= 0 ? own : jaw);
        bool kept = rtface_expr_find(f, "Dente move") == own && rtface_routes(f, jaw, NULL, 0) == 2;
        if (!kept) bad++;
        sm_log("rgmodular: janela aberta de novo no mesmo personagem: a expressão própria e as rotas %s", kept ? "ficaram" : "SUMIRAM  FALHOU");
        stage = 8;
        shot = "modular_celular";
        hold_until = tl_time_seconds() + 1.0;
        return true;
    }
    default:
        ui_retarget_window_force_phone(false);
        ui_retarget_window_close(app);
        sm_log(bad ? "rgmodular: FALHOU (%d coisa(s) fora do esperado)" : "rgmodular: OK (%d coisa(s) fora do esperado)", bad);
        stage = 0;
        return false;
    }
}

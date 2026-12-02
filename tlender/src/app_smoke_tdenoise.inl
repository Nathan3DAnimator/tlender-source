// TLENDER_SMOKE=tdenoise: Ctrl+F12 with Render > Denoise temporal na animação, as the user runs it. A mesh of the
// startup scene walks by keys over frames 1..4; the animation is rendered at 10% (PNG files in the config folder's
// smoke_tdenoise/) with the GPU Ray Tracing and Open Image Denoise, then with the Real-Time engine. Each frame after the
// first must go on from the last one's denoise (App.tden_frames: 3 per engine), and the first one start over. Ends
// "tdenoise: OK" or "tdenoise: FALHOU".

static bool tdenoise_step(App* app, int step) {
    (void)step;
    static int stage, bad, engine_i, waits;
    static RenderSettings r0;
    static int fs0, fe0, obj;
    static vec3 loc0;
    static const int ENGINES[2] = { RENDER_ENGINE_RT, RENDER_ENGINE_REALTIME };
    Scene* s = &app->scene;
    if (stage == 0) {
        bad = 0, engine_i = 0;
        sm_back_to_object(app);
        app->playing = false;
        obj = sm_select_mesh(app);
        if (obj < 0 || render_find_camera(s) < 0 || !app->gpu_dev_ok) {
            sm_log("tdenoise: sem malha, câmera ou GPU com ray tracing");
            sm_log("tdenoise: FALHOU (1 coisa(s) fora do esperado)");
            return false;
        }
        r0 = s->render;
        fs0 = s->frame_start, fe0 = s->frame_end;
        loc0 = s->objects[obj].loc;
        char dir[1024];
        if (tl_config_dir(dir, sizeof dir))
            snprintf(s->render.out.filepath, sizeof s->render.out.filepath, "%s/smoke_tdenoise/", dir);
        s->render.out.file_format = IMF_PNG;
        s->render.out.use_overwrite = true;
        s->render.res_percent = 10;
        s->render.samples = 8;
        s->render.denoise = 1;
        s->render.denoise_temporal = true;
        s->render.device = RENDER_GPU;
        s->render.rt.final_frames = 16;
        s->frame_start = 1, s->frame_end = 4;
        // the mesh walks: keys at 1 and 4
        s->objects[obj].loc = loc0;
        scene_update_world(s);
        anim_key_object(s, obj, 1.0f, KEY_LOC, s->layer_active, 0);
        s->objects[obj].loc = v3_add(loc0, v3(1.0f, 0.0f, 0.0f));
        scene_update_world(s);
        anim_key_object(s, obj, 4.0f, KEY_LOC, s->layer_active, 0);
        stage = 1;
        return true;
    }
    if (stage == 1) { // start an engine's animation
        s->render.engine = ENGINES[engine_i];
        app->tden_frames = 0;
        waits = 0;
        sm_log("tdenoise: Ctrl+F12 com o motor %d", s->render.engine);
        app_render_animation(app);
        stage = 2;
        return true;
    }
    if (stage == 2) { // until it ends
        if (app->anim_render && ++waits < 60 * 240) return true;
        bool ended = !app->anim_render;
        int want = 3; // frames 2, 3 and 4 go on from the one before
        bool ok = ended && app->tden_frames == want && app->anim_render_saved == 4;
        sm_log("tdenoise: motor %d: %s, %d quadros salvos, %d com o denoise temporal (esperado %d)%s", s->render.engine,
               ended ? "terminou" : "não terminou", app->anim_render_saved, app->tden_frames, want, ok ? "" : " (NÃO)");
        if (!ok) bad++;
        if (++engine_i < 2) {
            stage = 1;
            return true;
        }
        stage = 3;
        return true;
    }
    // back as it was (the keys stay on the startup scene, which is not saved)
    s->render = r0;
    s->frame_start = fs0, s->frame_end = fe0;
    if (bad) sm_log("tdenoise: FALHOU (%d coisa(s) fora do esperado)", bad);
    else sm_log("tdenoise: OK");
    return false;
}

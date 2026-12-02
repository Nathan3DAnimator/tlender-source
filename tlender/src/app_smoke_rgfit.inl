// TLENDER_SMOKE=rgfit (RG4, PC): "Ajustar à imagem" and the camera preview of the Mocap tab in the running program, on a
// project RGB MoCap's engine already made (TLENDER_MOCAP_FIT_PROJECT=<model project>, TLENDER_MOCAP_FIT_KIND, the video
// in TLENDER_MOCAP_VIDEOS): the tab opened, the video opened, the step after the export run through the queue
// (ms_fit_only: RGB MoCap's camera and points by _tlender/tlender_view.py, the fit), the result in the scene moved by it,
// the bones and the tracking box over the video at a few frames, then "Câmera na cena" and the 3D view looking through
// it (the video behind). TLENDER_MOCAP_SOURCE: the RGB MoCap installation when Preferences > AI has none.
// TLENDER_SMOKE_SHOT_DIR=<folder>: pictures (only while the window is in front) rgfit_<n>.png; TLENDER_SMOKE_HOLD_S=<s>
// keeps each moment on screen. Ends "rgfit: OK" or "rgfit: FALHOU".
#include "mocap_engine_fit.h"
#include "ui_mocap_engine_view.h"

static void rgfit_shot(App* app, const char* name) {
    const char* dir = getenv("TLENDER_SMOKE_SHOT_DIR");
    if (!dir) return;
    if (!glfwGetWindowAttrib(app->window, GLFW_FOCUSED)) {
        sm_log("rgfit: a janela não está na frente: sem foto (%s)", name);
        return;
    }
    int w = 0, h = 0;
    uint8_t* rgba = bugreport_capture_window(app->window, &w, &h);
    if (!rgba) return;
    char path[1200];
    snprintf(path, sizeof path, "%s/rgfit_%s.png", dir, name);
    png_write_rgba(path, rgba, w, h);
    free(rgba);
    sm_log("rgfit: foto %s", path);
}

static bool rgfit_step(App* app, int step) {
    (void)step;
    static int stage = 0, shots = 0;
    static double hold_until = 0, hold_s = -1, t0 = 0;
    if (hold_s < 0) {
        const char* h = getenv("TLENDER_SMOKE_HOLD_S");
        hold_s = h ? atof(h) : 0.0;
    }
    if (tl_time_seconds() < hold_until) return true;
    MocapSession* ms = ui_mocap_engine_session();
    char d[1600];
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        const char* src = getenv("TLENDER_MOCAP_SOURCE");
        if (src && src[0]) snprintf(app->prefs.mocap_source_dir, sizeof app->prefs.mocap_source_dir, "%s", src);
        app_set_workspace(app, WS_MOCAP);
        sm_log("rgfit: aba Mocap aberta");
        stage++;
        hold_until = tl_time_seconds() + 1.0;
        return true;
    }
    case 1: {
        const char* project = getenv("TLENDER_MOCAP_FIT_PROJECT");
        const char* vids = getenv("TLENDER_MOCAP_VIDEOS");
        if (!ms->engine_ok || !project || !vids) {
            sm_log("rgfit: motor %s, projeto %s, vídeo %s", ms->engine_ok ? "ok" : ms->status, project ? project : "-", vids ? vids : "-");
            sm_log("rgfit: FALHOU");
            return false;
        }
        char path[1024];
        snprintf(path, sizeof path, "%s", vids);
        char* semi = strchr(path, ';');
        if (semi) *semi = 0;
        ui_mocap_engine_open_video(app, path);
        // the project the engine already made for this video, as "Reconstruir 3D" leaves it
        const char* kind = getenv("TLENDER_MOCAP_FIT_KIND");
        snprintf(ms->project, sizeof ms->project, "%s", project);
        snprintf(ms->kind, sizeof ms->kind, "%s", kind && kind[0] ? kind : "corrected_initial");
        ms->state = MS_DONE;
        ms->set.fit_image = true;
        if (!ms_fit_only(ms)) {
            sm_log("rgfit: a etapa do ajuste não começou");
            sm_log("rgfit: FALHOU");
            return false;
        }
        t0 = tl_time_seconds();
        sm_log("rgfit: ajustando à imagem %s (%s)", ms->project, ms->kind);
        stage++;
        return true;
    }
    case 2: {
        static double said = 0;
        if (tl_time_seconds() - said > 5) {
            said = tl_time_seconds();
            sm_log("rgfit: estado %d, etapa %s, %s (%.0f s)", (int)ms->state, ms->stage, ms->status, said - t0);
        }
        if (ms_busy(ms)) {
            if (tl_time_seconds() - t0 > 600) {
                ms_cancel(ms);
                sm_log("rgfit: passou de 10 min");
                sm_log("rgfit: FALHOU");
                return false;
            }
            return true;
        }
        int o = ui_mocap_engine_object();
        if (o < 0) return tl_time_seconds() - t0 < 60; // the tick puts it in the scene
        sm_log("rgfit: pronto em %.1f s: %s", tl_time_seconds() - t0, ms->fit_note);
        ui_mev_describe(d, sizeof d);
        sm_log("rgfit: %s", d);
        MefFit f;
        char err[256];
        bool fitted = mef_load(ms->project, ms->kind, &f, err, sizeof err);
        if (fitted) mef_fit_free(&f);
        if (!fitted || !strstr(d, "ajustado sim") || !strstr(d, "câmera sim")) {
            sm_log("rgfit: o ajuste ou a câmera não ficaram (%s)", err);
            sm_log("rgfit: FALHOU");
            return false;
        }
        stage++;
        return true;
    }
    case 3: // the bones over the video at a few frames
        if (shots <= 3) {
            Scene* s = &app->scene;
            char n[32];
            snprintf(n, sizeof n, "1_video_%d", s->frame_current);
            if (shots > 0) rgfit_shot(app, n); // the frame set on the last call, drawn since
            if (shots == 3) {
                shots++;
                return true;
            }
            app_set_frame(app, s->frame_start + (s->frame_end - s->frame_start) * (shots + 1) / 4);
            shots++;
            hold_until = tl_time_seconds() + fmax(hold_s, 1.0);
            return true;
        }
        stage++;
        return true;
    case 4: { // "Câmera na cena" and the view through it
        ui_mev_set_options(app, true, true, true);
        int c = ui_mev_camera_object();
        if (c < 0) {
            sm_log("rgfit: a câmera não foi criada");
            sm_log("rgfit: FALHOU");
            return false;
        }
        Object* cam = &app->scene.objects[c];
        sm_log("rgfit: câmera na cena: %s, lente %.1f mm, fundo %s, render %dx%d", cam->name, (double)cam->cam_lens_mm, cam->ref[0].path,
               app->scene.render.res_x, app->scene.render.res_y);
        app->scene.active = c;
        app_view_camera_key(app);
        hold_until = tl_time_seconds() + fmax(hold_s, 1.5);
        stage++;
        return true;
    }
    case 5: {
        rgfit_shot(app, "2_pela_camera");
        // the armature seen through the scene camera lands where the preview draws it, at a few frames
        Scene* s = &app->scene;
        float worst = 0;
        int keep = s->frame_current;
        for (int k = 1; k <= 4; k++) {
            app_set_frame(app, s->frame_start + (s->frame_end - s->frame_start) * k / 5);
            float w = ui_mev_check_scene(app, ui_mocap_engine_object());
            sm_log("rgfit: quadro %d: a armature pela câmera da cena a %.2f px da prévia", s->frame_current, (double)w);
            worst = w < 0 ? 1e9f : fmaxf(worst, w);
        }
        app_set_frame(app, keep);
        if (worst > 2.0f) {
            sm_log("rgfit: a câmera na cena não vê a armature onde a prévia a desenha");
            sm_log("rgfit: FALHOU");
            return false;
        }
        ui_mev_describe(d, sizeof d);
        sm_log("rgfit: %s", d);
        sm_log("rgfit: OK");
        stage++;
        return false;
    }
    default: return false;
    }
}

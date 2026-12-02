// TLENDER_SMOKE=rgmocap (RG4, PC): the Mocap tab on RGB MoCap's engine in the running program, used as a user does:
// the tab opened, a video opened (TLENDER_MOCAP_VIDEOS, the first one; TLENDER_MOCAP_END=<s> the trim's end, 4 by
// default), Reconstruct 3D clicked, waited for (each stage logged), then the armature it put in the scene checked
// (Humanoid52: 52 bones, keys on the frames) and the animation played. TLENDER_MOCAP_SOURCE: the RGB MoCap installation
// when Preferences > AI has none. TLENDER_SMOKE_SHOT_DIR=<folder>: pictures of the window (only while it is in front)
// rgmocap_<n>.png; TLENDER_SMOKE_HOLD_S=<s> keeps each moment on screen. Ends "rgmocap: OK" or "rgmocap: FALHOU".
#include <GLFW/glfw3.h>
#include "bugreport.h"
#include "image.h"
#include "mocap_session.h"

static void rgmocap_shot(App* app, const char* name) {
    const char* dir = getenv("TLENDER_SMOKE_SHOT_DIR");
    if (!dir) return;
    if (!glfwGetWindowAttrib(app->window, GLFW_FOCUSED)) {
        sm_log("rgmocap: a janela não está na frente: sem foto (%s)", name);
        return;
    }
    int w = 0, h = 0;
    uint8_t* rgba = bugreport_capture_window(app->window, &w, &h);
    if (!rgba) return;
    char path[1200];
    snprintf(path, sizeof path, "%s/rgmocap_%s.png", dir, name);
    png_write_rgba(path, rgba, w, h);
    free(rgba);
    sm_log("rgmocap: foto %s", path);
}

static bool rgmocap_step(App* app, int step) {
    (void)step;
    static int stage = 0, last_state = -1, plays = 0;
    static double hold_until = 0, hold_s = -1, t0 = 0;
    static char last_stage[64];
    if (hold_s < 0) {
        const char* h = getenv("TLENDER_SMOKE_HOLD_S");
        hold_s = h ? atof(h) : 0.0;
    }
    if (tl_time_seconds() < hold_until) return true;
    MocapSession* ms = ui_mocap_engine_session();
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        const char* src = getenv("TLENDER_MOCAP_SOURCE");
        if (src && src[0]) snprintf(app->prefs.mocap_source_dir, sizeof app->prefs.mocap_source_dir, "%s", src);
        app_set_workspace(app, WS_MOCAP);
        sm_log("rgmocap: aba Mocap aberta; RGB MoCap em %s", app->prefs.mocap_source_dir[0] ? app->prefs.mocap_source_dir : "(não indicado)");
        stage++;
        hold_until = tl_time_seconds() + 1.0; // a frame or two: the tab opens the engine
        return true;
    }
    case 1: {
        if (!ms->engine_ok) {
            sm_log("rgmocap: motor não abriu: %s", ms->status);
            sm_log("rgmocap: FALHOU");
            return false;
        }
        const char* vids = getenv("TLENDER_MOCAP_VIDEOS");
        char path[1024] = "";
        if (vids) {
            snprintf(path, sizeof path, "%s", vids);
            char* semi = strchr(path, ';');
            if (semi) *semi = 0;
        }
        if (!path[0]) {
            sm_log("rgmocap: sem TLENDER_MOCAP_VIDEOS");
            sm_log("rgmocap: FALHOU");
            return false;
        }
        ui_mocap_engine_open_video(app, path);
        const char* e = getenv("TLENDER_MOCAP_END");
        ui_mocap_engine_set_trim(0, e ? (float)atof(e) : 4.0f);
        char d[1600];
        ui_mocap_engine_describe(d, sizeof d);
        sm_log("rgmocap: vídeo aberto: %s", d);
        rgmocap_shot(app, "1_video");
        hold_until = tl_time_seconds() + hold_s;
        stage++;
        return true;
    }
    case 2:
        if (!ui_mocap_engine_reconstruct()) {
            sm_log("rgmocap: Reconstruir 3D não começou: %s", ms->status);
            sm_log("rgmocap: FALHOU");
            return false;
        }
        t0 = tl_time_seconds();
        sm_log("rgmocap: Reconstruir 3D (modelo %s, resultado %s)", ms->set.model, ms->kind);
        stage++;
        return true;
    case 3:
        if (strcmp(last_stage, ms->stage)) {
            snprintf(last_stage, sizeof last_stage, "%s", ms->stage);
            sm_log("rgmocap: etapa %s (%.0f s)", last_stage, tl_time_seconds() - t0);
            if (!strcmp(last_stage, "exmr_batch") || !strcmp(last_stage, "flow_batch")) rgmocap_shot(app, "2_rodando");
        }
        if ((int)ms->state != last_state) last_state = (int)ms->state;
        if (ms_busy(ms)) {
            if (tl_time_seconds() - t0 > 3600) {
                sm_log("rgmocap: passou de uma hora");
                ms_cancel(ms);
                sm_log("rgmocap: FALHOU");
                return false;
            }
            return true;
        }
        if (ms->state != MS_DONE) {
            sm_log("rgmocap: a reconstrução terminou em %d: %s", (int)ms->state, ms->status);
            sm_log("rgmocap: FALHOU");
            return false;
        }
        sm_log("rgmocap: pronto em %.0f s: %s / %s", tl_time_seconds() - t0, ms->project, ms->kind);
        stage++;
        return true;
    case 4: { // the tick puts the result in the scene
        int o = ui_mocap_engine_object();
        if (o < 0) {
            if (tl_time_seconds() - t0 > 3600) {
                sm_log("rgmocap: a armature não apareceu");
                sm_log("rgmocap: FALHOU");
                return false;
            }
            return true;
        }
        Object* ob = &app->scene.objects[o];
        const Armature* a = object_armature_c(&app->scene, ob);
        int bones = a ? a->bone_count : 0;
        bool hips = a && armature_find_bone(a, "Hips") == 0 && armature_find_bone(a, "RightHandPinky3") >= 0;
        sm_log("rgmocap: na cena: %s, %d ossos, quadros %d..%d a %.0f qps", ob->name, bones, app->scene.frame_start, app->scene.frame_end,
               (double)app->scene.fps);
        if (bones != 52 || !hips) {
            sm_log("rgmocap: FALHOU");
            return false;
        }
        rgmocap_shot(app, "3_na_cena");
        hold_until = tl_time_seconds() + hold_s;
        stage++;
        return true;
    }
    case 5: // a few frames of the animation, the video beside it following the frame
        if (plays < 4) {
            Scene* s = &app->scene;
            s->frame_current = s->frame_start + (s->frame_end - s->frame_start) * (plays + 1) / 5;
            app_evaluate(app);
            char n[32];
            snprintf(n, sizeof n, "4_quadro_%d", s->frame_current);
            rgmocap_shot(app, n);
            plays++;
            hold_until = tl_time_seconds() + fmax(hold_s * 0.5, 0.3);
            return true;
        }
        sm_log("rgmocap: OK");
        stage++;
        return false;
    default: return false;
    }
}

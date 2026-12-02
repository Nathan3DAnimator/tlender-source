// TLENDER_SMOKE=rgvideos (PC): several videos on the Mocap tab in the running program, used as a user does: two videos
// dropped on the window (TLENDER_MOCAP_VIDEOS="<A>;<B>"), B marked "Outro ângulo de: A", Reconstruir 3D clicked and
// waited for (each video in turn; the engine's cache makes a made project quick), the fused armature in the scene
// checked (52 bones, one armature "(2 ângulos)"), then B made "Pessoa nova" and put in the scene again: two armatures
// side by side; then a manual delay and the fusion again. TLENDER_MOCAP_SOURCE / TLENDER_MOCAP_HOME: the RGB MoCap
// installation and the engine's folder (restored at the end). TLENDER_SMOKE_SHOT_DIR=<folder>: pictures rgvideos_<n>.png
// (only while the window is in front); TLENDER_SMOKE_HOLD_S keeps each moment on screen. Ends "rgvideos: OK" or
// "rgvideos: FALHOU".
#include "mocap_face_capture.h"
#include "mocap_videos.h"
#include "ui_mocap_videos.h"

#ifdef _WIN32 // the window really in front (GLFW's focus flag said yes while another program covered it)
__declspec(dllimport) void* __stdcall GetForegroundWindow(void);
__declspec(dllimport) unsigned long __stdcall GetWindowThreadProcessId(void* w, unsigned long* pid);
__declspec(dllimport) unsigned long __stdcall GetCurrentProcessId(void);
static bool rgvideos_in_front(void) {
    unsigned long pid = 0;
    void* w = GetForegroundWindow();
    if (w) GetWindowThreadProcessId(w, &pid);
    return w && pid == GetCurrentProcessId();
}
#else
static bool rgvideos_in_front(void) { return true; }
#endif

static void rgvideos_shot(App* app, const char* name) {
    const char* dir = getenv("TLENDER_SMOKE_SHOT_DIR");
    if (!dir) return;
    if (!rgvideos_in_front()) glfwFocusWindow(app->window);
    if (!glfwGetWindowAttrib(app->window, GLFW_FOCUSED) || !rgvideos_in_front()) {
        sm_log("rgvideos: a janela não está na frente: sem foto (%s)", name);
        return;
    }
    int w = 0, h = 0;
    uint8_t* rgba = bugreport_capture_window(app->window, &w, &h);
    if (!rgba) return;
    char path[1200];
    snprintf(path, sizeof path, "%s/rgvideos_%s.png", dir, name);
    png_write_rgba(path, rgba, w, h);
    free(rgba);
    sm_log("rgvideos: foto %s", path);
}

static bool rgvideos_fail(App* app, const char* why) {
    sm_log("rgvideos: %s", why);
    sm_log("rgvideos: FALHOU");
    (void)app;
    return false;
}

// The armatures the list put in the scene: their count, and the distance between the first two at the first frame
static int rgvideos_check(App* app, float* apart, char* names, size_t cap) {
    int objs[16], n = ui_mocap_videos_objects(app, objs, 16);
    names[0] = 0;
    *apart = 0;
    float pos[2][3] = { { 0 } };
    for (int i = 0; i < n; i++) {
        Object* ob = &app->scene.objects[objs[i]];
        const Armature* a = object_armature_c(&app->scene, ob);
        size_t l = strlen(names);
        snprintf(names + l, cap - l, "%s%s (%d ossos)", i ? ", " : "", ob->name, a ? a->bone_count : 0);
        if (a && a->bone_count != 52) return -1;
        if (i < 2 && a) {
            mat4 W = object_matrix(ob);
            vec3 h = bone_pose_head(&a->bones[0]); // Hips, posed, in the armature's space
            pos[i][0] = W.m[0] * h.x + W.m[4] * h.y + W.m[8] * h.z + W.m[12];
            pos[i][1] = W.m[1] * h.x + W.m[5] * h.y + W.m[9] * h.z + W.m[13];
            pos[i][2] = W.m[2] * h.x + W.m[6] * h.y + W.m[10] * h.z + W.m[14];
        }
    }
    if (n >= 2) *apart = sqrtf(powf(pos[0][0] - pos[1][0], 2) + powf(pos[0][1] - pos[1][1], 2) + powf(pos[0][2] - pos[1][2], 2));
    return n;
}

static bool rgvideos_step(App* app, int step) {
    (void)step;
    static int stage = 0;
    static double hold_until = 0, hold_s = -1, t0 = 0;
    static char last[600], old_source[1024], old_home[1024], pending[64];
    if (hold_s < 0) {
        const char* h = getenv("TLENDER_SMOKE_HOLD_S");
        hold_s = h ? atof(h) : 0.0;
    }
    static double pending_since = 0;
    if (pending[0]) { // the picture a frame after the change (the window redrawn with it), with the window in front
        if (pending_since <= 0) pending_since = tl_time_seconds();
        if (!rgvideos_in_front() && tl_time_seconds() - pending_since < 4.0) {
            glfwFocusWindow(app->window);
            return true;
        }
        pending_since = 0;
        rgvideos_shot(app, pending);
        pending[0] = 0;
        hold_until = tl_time_seconds() + hold_s;
        return true;
    }
    if (tl_time_seconds() < hold_until) return true;
    MocapSession* ms = ui_mocap_engine_session();
    char d[2400];
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        snprintf(old_source, sizeof old_source, "%s", app->prefs.mocap_source_dir);
        snprintf(old_home, sizeof old_home, "%s", app->prefs.mocap_home_dir);
        const char* src = getenv("TLENDER_MOCAP_SOURCE");
        const char* home = getenv("TLENDER_MOCAP_HOME");
        if (src && src[0]) snprintf(app->prefs.mocap_source_dir, sizeof app->prefs.mocap_source_dir, "%s", src);
        if (home && home[0]) snprintf(app->prefs.mocap_home_dir, sizeof app->prefs.mocap_home_dir, "%s", home);
        app_set_workspace(app, WS_MOCAP);
        sm_log("rgvideos: aba Mocap aberta; RGB MoCap em %s, motor em %s", app->prefs.mocap_source_dir, app->prefs.mocap_home_dir[0] ? app->prefs.mocap_home_dir : "(padrão)");
        stage++;
        hold_until = tl_time_seconds() + 1.5;
        return true;
    }
    case 1: {
        if (!ms->engine_ok) return rgvideos_fail(app, ms->status);
        char buf[2200];
        const char* vids = getenv("TLENDER_MOCAP_VIDEOS");
        snprintf(buf, sizeof buf, "%s", vids ? vids : "");
        char* semi = strchr(buf, ';');
        if (!semi) return rgvideos_fail(app, "TLENDER_MOCAP_VIDEOS precisa de dois vídeos separados por ;");
        *semi = 0;
        const char* paths[2] = { buf, semi + 1 };
        // a list from an earlier run goes: the two videos alone
        while (ui_mocap_videos_count() > 0) ui_mocap_videos_remove(app, ms, 0);
        if (!ui_mocap_videos_drop(app, ms, 2, paths) || ui_mocap_videos_count() != 2) return rgvideos_fail(app, "os dois vídeos não entraram na lista");
        ui_mocap_videos_describe(d, sizeof d);
        sm_log("rgvideos: soltos na janela: %s", d);
        snprintf(pending, sizeof pending, "1_lista");
        stage++;
        return true;
    }
    case 2:
        if (getenv("TLENDER_RGV_ROSTO")) { // B is the face's camera: "Só rosto" (it joins A's group by itself)
            if (!ui_mocap_videos_set_content(app, ms, 1, MV_CONTENT_FACE)) return rgvideos_fail(app, "não deu para marcar o 2º vídeo como \"Só rosto\"");
            ui_mocap_videos_set_offset(1, 0.0); // two takes, not one scene: the sound links nothing; the user's delay
            ui_mocap_videos_describe(d, sizeof d);
            sm_log("rgvideos: B só rosto: %s", d);
            ui_mocap_videos_activate(app, ms, 1);
            snprintf(pending, sizeof pending, "2_so_rosto");
            stage++;
            return true;
        }
        if (!ui_mocap_videos_set_role(app, 1, true, 0)) return rgvideos_fail(app, "não deu para marcar o 2º vídeo como outro ângulo do 1º");
        ui_mocap_videos_describe(d, sizeof d);
        sm_log("rgvideos: papel: %s", d);
        ui_mocap_videos_activate(app, ms, 1); // the angle shown (the strip marks it)
        snprintf(pending, sizeof pending, "2_outro_angulo");
        stage++;
        return true;
    case 3:
        ui_mocap_videos_activate(app, ms, 0);
        if (!ui_mocap_videos_reconstruct(app, ms) || !ui_mocap_videos_busy()) return rgvideos_fail(app, "Reconstruir 3D da lista não começou");
        t0 = tl_time_seconds();
        sm_log("rgvideos: Reconstruir 3D dos 2 vídeos");
        stage++;
        return true;
    case 4: {
        char now[600];
        snprintf(now, sizeof now, "%s | %s", ms->video, ms->stage);
        if (strcmp(now, last)) {
            snprintf(last, sizeof last, "%s", now);
            sm_log("rgvideos: %s (%.0f s)", now, tl_time_seconds() - t0);
            if (strstr(now, "exmr_batch")) rgvideos_shot(app, "3_rodando");
        }
        if (ui_mocap_videos_busy()) {
            if (tl_time_seconds() - t0 > 7200) {
                ui_mocap_videos_cancel(ms);
                return rgvideos_fail(app, "passou de duas horas");
            }
            return true;
        }
        float apart;
        char names[600];
        int n = rgvideos_check(app, &apart, names, sizeof names);
        ui_mocap_videos_describe(d, sizeof d);
        sm_log("rgvideos: pronto em %.0f s: %s", tl_time_seconds() - t0, d);
        sm_log("rgvideos: status: %s", app->status);
        if (getenv("TLENDER_RGV_ROSTO")) { // one armature (the body's), the face from B
            char fp[1100], fname[256], root[1100], err[400] = "";
            double delay = 0;
            bool listed = ui_mocap_videos_face_source(ms, fp, sizeof fp, &delay, fname, sizeof fname);
            static MocapFaceCapture fc;
            int frames = 0, tracked = 0;
            if (fp[0] && mfc_root_for(fp, root, sizeof root, err, sizeof err) && mfc_load(root, &fc, err, sizeof err)) {
                frames = fc.frames;
                for (int i = 0; i < fc.frames; i++) tracked += fc.valid[i] ? 1 : 0;
                mfc_free(&fc);
            }
            sm_log("rgvideos: na cena: %s; rosto do vídeo %s (listado %d), atraso %+.3f s, %d de %d quadros com rosto%s%s", names, fname, listed, delay,
                   tracked, frames, err[0] ? "; " : "", err);
            if (n != 1 || strstr(names, "(2 ")) return rgvideos_fail(app, "esperava só a armature do corpo (o vídeo do rosto não entra na fusão)");
            if (!listed || !strstr(fname, "Facial") || tracked < frames / 2 || frames <= 0) return rgvideos_fail(app, "o rosto não veio do vídeo \"Só rosto\"");
            app->scene.frame_current = app->scene.frame_start + 150;
            app_evaluate(app);
            snprintf(pending, sizeof pending, "4_corpo_e_rosto");
            stage = 7;
            return true;
        }
        if (n != 1 || !strstr(names, "(2 ")) return rgvideos_fail(app, "esperava uma armature fundida de 2 ângulos");
        sm_log("rgvideos: na cena: %s; quadros %d..%d a %.0f qps", names, app->scene.frame_start, app->scene.frame_end, (double)app->scene.fps);
        app->scene.frame_current = app->scene.frame_start + 150;
        app_evaluate(app);
        snprintf(pending, sizeof pending, "4_fundido");
        stage++;
        return true;
    }
    case 5: { // B as another person: two armatures side by side
        ui_mocap_videos_set_role(app, 1, false, -1);
        if (!ui_mocap_videos_compose(app, ms)) return rgvideos_fail(app, "Pôr na cena de novo falhou");
        float apart;
        char names[600];
        int n = rgvideos_check(app, &apart, names, sizeof names);
        sm_log("rgvideos: como pessoas diferentes: %s; %.2f m entre os quadris", names, apart);
        if (n != 2 || apart < 1.0f) return rgvideos_fail(app, "esperava duas armatures lado a lado");
        snprintf(pending, sizeof pending, "5_lado_a_lado");
        stage++;
        return true;
    }
    case 6: { // an angle again, with the user's delay
        ui_mocap_videos_set_role(app, 1, true, 0);
        ui_mocap_videos_set_offset(1, -2.27);
        if (!ui_mocap_videos_compose(app, ms)) return rgvideos_fail(app, "a fusão com o atraso à mão falhou");
        float apart;
        char names[600];
        int n = rgvideos_check(app, &apart, names, sizeof names);
        ui_mocap_videos_describe(d, sizeof d);
        sm_log("rgvideos: atraso à mão: %s; %s", d, app->status);
        if (n != 1) return rgvideos_fail(app, "esperava a armature fundida de novo");
        snprintf(pending, sizeof pending, "6_atraso_a_mao");
        stage++;
        return true;
    }
    case 7:
        snprintf(app->prefs.mocap_source_dir, sizeof app->prefs.mocap_source_dir, "%s", old_source);
        snprintf(app->prefs.mocap_home_dir, sizeof app->prefs.mocap_home_dir, "%s", old_home);
        sm_log("rgvideos: OK");
        stage++;
        return false;
    default: return false;
    }
}

// TLENDER_SMOKE=rgclique (PC): what shows right after the clicks of the Mocap tab, used as the user did (bug reported on
// 20/11/2026: "quando eu apertei para fazer a reconstrução 3D não aparece nada se tá carregando ou não"):
//   1. the tab opened: the engine opens on its own thread (the window keeps drawing: the longest frame is logged);
//   2. a video with two people (TLENDER_MOCAP_VIDEOS, the first), "Achar pessoas" clicked: how long the click took, the
//      bar and the step on the very next frame, the longest frame of the next 3 s; waited for;
//   3. the second person checked and "Reconstruir 3D" clicked at once (its people.json edit still being written): the
//      same measures; then Cancelar (the bar and the background task go away);
//   4. another video (TLENDER_MOCAP_VIDEOS, the second; else the first again after forgetting the group) and
//      "Reconstruir 3D" with one person: the same; Cancelar.
// TLENDER_SMOKE_SHOT_DIR: pictures rgclique_<n>.png of the window's own content (only while it is in front).
// Ends "rgclique: OK" or "rgclique: FALHOU".
#include "bugreport.h"
#include "image.h"
#include "mocap_people.h"
#include "mocap_progress.h"
#include "mocap_session.h"
#include "tasks.h"
#include "ui_mocap_progress.h"

static void rgclique_shot(App* app, const char* name) {
    const char* dir = getenv("TLENDER_SMOKE_SHOT_DIR");
    if (!dir) return;
    if (!glfwGetWindowAttrib(app->window, GLFW_FOCUSED)) {
        sm_log("rgclique: a janela não está na frente: sem foto (%s)", name);
        return;
    }
    int w = 0, h = 0;
    uint8_t* rgba = bugreport_capture_window_content(app->window, &w, &h); // the window's own content, never the screen
    if (!rgba) return;
    char path[1200];
    snprintf(path, sizeof path, "%s/rgclique_%s.png", dir, name);
    png_write_rgba(path, rgba, w, h);
    free(rgba);
    sm_log("rgclique: foto %s", path);
}

static bool rgclique_fail(const char* why) {
    sm_log("rgclique: %s", why);
    sm_log("rgclique: FALHOU");
    return false;
}

// The video's path n (0-based) of TLENDER_MOCAP_VIDEOS
static bool rgclique_video(int n, char* out, size_t cap) {
    const char* vids = getenv("TLENDER_MOCAP_VIDEOS");
    if (!vids) return false;
    char buf[4096];
    snprintf(buf, sizeof buf, "%s", vids);
    int i = 0;
    for (char* v = strtok(buf, ";"); v; v = strtok(NULL, ";"), i++)
        if (i == n) {
            snprintf(out, cap, "%s", v);
            return true;
        }
    return false;
}

static bool rgclique_step(App* app, int step) {
    (void)step;
    static int stage = 0, frames_after = 0;
    static double hold_until = 0, t_click = 0, last_frame = 0, worst = 0, click_ms = 0;
    static bool first_frame_ok = false;
    static char what[64];
    double now = tl_time_seconds();
    double dt = last_frame > 0 ? now - last_frame : 0;
    last_frame = now;
    if (now < hold_until) {
        if (dt > worst) worst = dt;
        return true;
    }
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        const char* src = getenv("TLENDER_MOCAP_SOURCE");
        if (src && src[0]) snprintf(app->prefs.mocap_source_dir, sizeof app->prefs.mocap_source_dir, "%s", src);
        const char* home = getenv("TLENDER_MOCAP_HOME");
        if (home && home[0]) snprintf(app->prefs.mocap_home_dir, sizeof app->prefs.mocap_home_dir, "%s", home);
        app_set_workspace(app, WS_MOCAP);
        t_click = now, worst = 0;
        stage++;
        return true;
    }
    case 1: { // the engine opening on its thread: the window keeps drawing (the tab's first frames are its own layout)
        static int nf = 0;
        static double first = 0;
        nf++;
        if (nf <= 3) first = dt > first ? dt : first;
        else if (dt > worst) worst = dt;
        if (ui_mocap_engine_opening() || now - t_click < 0.5) return true;
        sm_log("rgclique: aba aberta, motor aberto em %.1f s em %d quadros; o mais longo enquanto abria: %.0f ms (os 3 primeiros da aba: %.0f ms)",
               now - t_click, nf, worst * 1000, first * 1000);
        if (worst > 0.25) return rgclique_fail("a janela travou abrindo o motor");
    }
        stage++;
        return true;
    case 2: {
        MocapSession* ms = ui_mocap_engine_session();
        if (!ms->engine_ok) return rgclique_fail(ms->status);
        char v[1024];
        if (!rgclique_video(0, v, sizeof v)) return rgclique_fail("sem TLENDER_MOCAP_VIDEOS");
        ui_mocap_engine_open_video(app, v);
        const char* e = getenv("TLENDER_MOCAP_END");
        ui_mocap_engine_set_trim(0, e ? (float)atof(e) : 4.0f);
        sm_log("rgclique: vídeo aberto: %s", v);
        stage++;
        hold_until = now + 1.0;
        return true;
    }
    case 3: { // "Achar pessoas"
        MocapSession* ms = ui_mocap_engine_session();
        ms_set_video(ms, ms->video, 0, 4.0);
        double a = tl_time_seconds();
        bool ok = msp_find(ms);
        click_ms = (tl_time_seconds() - a) * 1000;
        if (!ok) return rgclique_fail(ms->status);
        snprintf(what, sizeof what, "Achar pessoas");
        t_click = tl_time_seconds(), worst = 0, frames_after = 0, first_frame_ok = false;
        stage = 10;
        return true;
    }
    case 10: // the frames after a click (shared by the three clicks): the bar on the very next one, no long frame
    case 20:
    case 30: {
        MocapSession* ms = ui_mocap_engine_session();
        frames_after++;
        if (frames_after > 2 && dt > worst) worst = dt; // the 2nd frame holds the picture's own time (PNG written)
        MprStatus st;
        mpr_status(ms_progress(ms), now, &st);
        if (frames_after == 1) {
            first_frame_ok = ms_busy(ms) && st.active;
            sm_log("rgclique: %s: clique em %.0f ms; no quadro seguinte: %s, \"Etapa %d de %d: %s\", tarefa na barra de status: %s", what, click_ms,
                   first_frame_ok ? "trabalhando" : "NADA", st.step, st.steps, st.label, task_count() > 0 ? "sim" : "não");
            char n[32];
            snprintf(n, sizeof n, "%d_clique", stage / 10);
            rgclique_shot(app, n);
            if (!first_frame_ok) return rgclique_fail("nada indicava trabalho logo depois do clique");
            return true;
        }
        if (now - t_click < 3.0 && ms_busy(ms)) return true;
        sm_log("rgclique: %s: quadro mais longo nos 3 s depois do clique: %.0f ms; agora \"Etapa %d de %d: %s\" (%s)", what, worst * 1000, st.step,
               st.steps, st.label, st.message);
        char n[32];
        snprintf(n, sizeof n, "%d_3s", stage / 10);
        rgclique_shot(app, n);
        if (worst > 0.25) return rgclique_fail("a janela travou depois do clique");
        stage++;
        return true;
    }
    case 11: { // Find person to the end
        MocapSession* ms = ui_mocap_engine_session();
        if (ms_busy(ms)) {
            if (now - t_click > 600) return rgclique_fail("Achar pessoas passou de 10 min");
            return true;
        }
        if (!ms->people || ms->people->count < 2) return rgclique_fail(ms->status);
        sm_log("rgclique: %d pessoas achadas em %.0f s", ms->people->count, now - t_click);
        // the second checked, and Reconstruct 3D at once (the edit still being written by Python)
        msp_set_checked(ms, ms->people->people[1].id, true);
        double a = tl_time_seconds();
        bool ok = ui_mocap_engine_reconstruct();
        click_ms = (tl_time_seconds() - a) * 1000;
        if (!ok) return rgclique_fail(ms->status);
        snprintf(what, sizeof what, "Reconstruir 3D com as pessoas");
        t_click = tl_time_seconds(), worst = 0, frames_after = 0;
        stage = 20;
        return true;
    }
    case 21: { // Cancelar
        MocapSession* ms = ui_mocap_engine_session();
        ms_cancel(ms);
        ui_mocap_engine_tick(app);
        sm_log("rgclique: cancelado: %s, tarefas %d", ms_busy(ms) ? "AINDA RODANDO" : "parado", task_count());
        if (ms_busy(ms)) return rgclique_fail("o Cancelar não parou");
        // one person: another video (or the same with the group forgotten)
        char v[1024];
        if (!rgclique_video(1, v, sizeof v)) rgclique_video(0, v, sizeof v);
        msp_clear(ms);
        ui_mocap_engine_open_video(app, v);
        ui_mocap_engine_set_trim(0, 3.0f);
        sm_log("rgclique: uma pessoa: %s", v);
        stage++;
        hold_until = now + 1.0;
        return true;
    }
    case 22: {
        MocapSession* ms = ui_mocap_engine_session();
        double a = tl_time_seconds();
        bool ok = ui_mocap_engine_reconstruct();
        click_ms = (tl_time_seconds() - a) * 1000;
        if (!ok) return rgclique_fail(ms->status);
        snprintf(what, sizeof what, "Reconstruir 3D (uma pessoa)");
        t_click = tl_time_seconds(), worst = 0, frames_after = 0;
        stage = 30;
        return true;
    }
    case 31: {
        MocapSession* ms = ui_mocap_engine_session();
        ms_cancel(ms);
        ui_mocap_engine_tick(app);
        if (ms_busy(ms)) return rgclique_fail("o Cancelar não parou");
        sm_log("rgclique: OK");
        stage = 99;
        return false;
    }
    default: return false;
    }
}

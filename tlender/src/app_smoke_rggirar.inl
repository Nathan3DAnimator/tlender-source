// TLENDER_SMOKE=rggirar (PC): turning the video and the progress bar of the Mocap tab, in the running program as a user
// does: the tab opened, a video opened (TLENDER_MOCAP_VIDEOS, the first one: one recorded on its side;
// TLENDER_MOCAP_END=<s> the trim's end, 4 by default), the look for a person on its side waited for (it must ask for
// TLENDER_SMOKE_ROTATE_EXPECT degrees, 90 by default; 0: no check), "Girar" clicked, Reconstruct 3D clicked and the bar
// watched: every step's label, the percentage never going back, the time left, the same bar as a background task in the
// status bar with the tab left (Layout) and back. Then the armature in the scene stands (the head over the hips) and the
// camera preview over the turned video. TLENDER_SMOKE_SHOT_DIR=<folder>: pictures rggirar_<n>.png (only while the window
// is in front); TLENDER_SMOKE_HOLD_S=<s> keeps each moment on screen. Ends "rggirar: OK" or "rggirar: FALHOU".
#include <GLFW/glfw3.h>
#include "bugreport.h"
#include "image.h"
#include "mocap_progress.h"
#include "mocap_session.h"
#include "tasks.h"
#include "ui_mocap_progress.h"

static void rggirar_shot(App* app, const char* name) {
    const char* dir = getenv("TLENDER_SMOKE_SHOT_DIR");
    if (!dir) return;
    if (!glfwGetWindowAttrib(app->window, GLFW_FOCUSED)) {
        sm_log("rggirar: a janela não está na frente: sem foto (%s)", name);
        return;
    }
    int w = 0, h = 0;
    // the window's own content (PrintWindow), never the screen: another window over it (the user's) must not be in it
    uint8_t* rgba = bugreport_capture_window_content(app->window, &w, &h);
    if (!rgba) return;
    char path[1200];
    snprintf(path, sizeof path, "%s/rggirar_%s.png", dir, name);
    png_write_rgba(path, rgba, w, h);
    free(rgba);
    sm_log("rggirar: foto %s", path);
}

static bool rggirar_fail(const char* why) {
    sm_log("rggirar: %s", why);
    sm_log("rggirar: FALHOU");
    return false;
}

static bool rggirar_step(App* app, int step) {
    (void)step;
    static int stage = 0, shots = 0, suggestion = -1, away = 0;
    static double hold_until = 0, hold_s = -1, t0 = 0;
    static float last_fraction = 0;
    static bool went_back = false, task_seen = false, remaining_seen = false;
    static char last_label[128];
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
        const char* home = getenv("TLENDER_MOCAP_HOME"); // only this run (the preferences are not saved)
        if (home && home[0]) snprintf(app->prefs.mocap_home_dir, sizeof app->prefs.mocap_home_dir, "%s", home);
        app_set_workspace(app, WS_MOCAP);
        sm_log("rggirar: aba Mocap aberta; RGB MoCap em %s", app->prefs.mocap_source_dir[0] ? app->prefs.mocap_source_dir : "(não indicado)");
        stage++;
        hold_until = tl_time_seconds() + 1.0;
        return true;
    }
    case 1: {
        if (!ms->engine_ok) return rggirar_fail(ms->status);
        const char* vids = getenv("TLENDER_MOCAP_VIDEOS");
        char path[1024] = "";
        if (vids) {
            snprintf(path, sizeof path, "%s", vids);
            char* semi = strchr(path, ';');
            if (semi) *semi = 0;
        }
        if (!path[0]) return rggirar_fail("sem TLENDER_MOCAP_VIDEOS");
        ui_mocap_engine_open_video(app, path);
        const char* e = getenv("TLENDER_MOCAP_END");
        ui_mocap_engine_set_trim(0, e ? (float)atof(e) : 4.0f);
        char d[1600];
        ui_mocap_engine_describe(d, sizeof d);
        sm_log("rggirar: vídeo aberto: %s", d);
        rggirar_shot(app, "1_aberto");
        t0 = tl_time_seconds();
        stage++;
        return true;
    }
    case 2: { // the look for a person on its side
        suggestion = ui_mocap_rotate_suggestion();
        if (suggestion < 0) {
            if (tl_time_seconds() - t0 > 180) return rggirar_fail("o olhar não terminou em 3 min");
            return true;
        }
        const char* ex = getenv("TLENDER_SMOKE_ROTATE_EXPECT");
        int expect = ex ? atoi(ex) : 90;
        sm_log("rggirar: o olhar sugere %d° em %.1f s (esperado %d°)", suggestion, tl_time_seconds() - t0, expect);
        rggirar_shot(app, "2_sugestao");
        if (expect && suggestion != expect) return rggirar_fail("sugestão errada");
        hold_until = tl_time_seconds() + hold_s;
        stage++;
        return true;
    }
    case 3: { // "Girar" clicked
        ui_mocap_rotate_set(app, ms, suggestion ? suggestion : 90);
        char d[1600];
        ui_mocap_engine_describe(d, sizeof d);
        sm_log("rggirar: girado: %s; motor recebe %s", d, ms->video);
        if (!ms->rotation || !strstr(ms->video, "cache")) return rggirar_fail("a rotação não ficou");
        stage++;
        hold_until = tl_time_seconds() + fmax(hold_s, 0.5); // a frame or two: the turned frame decoded
        return true;
    }
    case 4:
        rggirar_shot(app, "3_girado");
        if (!ui_mocap_engine_reconstruct()) return rggirar_fail(ms->status);
        t0 = tl_time_seconds();
        sm_log("rggirar: Reconstruir 3D (modelo %s, resultado %s)", ms->set.model, ms->kind);
        stage++;
        return true;
    case 5: { // the bar while it runs
        if (ms_busy(ms)) {
            MprStatus st;
            mpr_status(ms_progress(ms), tl_time_seconds(), &st);
            if (st.fraction + 1e-6f < last_fraction) went_back = true;
            last_fraction = st.fraction;
            remaining_seen |= st.remaining > 0 && st.remaining_total;
            task_seen |= task_count() > 0;
            if (strcmp(last_label, st.label)) {
                snprintf(last_label, sizeof last_label, "%s", st.label);
                char rt[48];
                task_format_remaining(st.remaining, rt, sizeof rt);
                sm_log("rggirar: etapa %d de %d: %s (%.0f%%, restante %s, %.0f s)", st.step, st.steps, st.label, st.fraction * 100, rt[0] ? rt : "?",
                       tl_time_seconds() - t0);
                if (shots < 6 && tl_time_seconds() - t0 > 0.5) {
                    char n[32];
                    snprintf(n, sizeof n, "4_barra_%d", ++shots);
                    rggirar_shot(app, n);
                }
            }
            // once, mid-run: the tab left for Layout (the bar in the status bar), then back
            if (!away && st.step >= 3 && tl_time_seconds() - t0 > 3) {
                app_set_workspace(app, WS_LAYOUT);
                away = 1;
                hold_until = tl_time_seconds() + 1.0;
                return true;
            }
            if (away == 1) {
                rggirar_shot(app, "5_barra_de_status");
                sm_log("rggirar: fora da aba: %d tarefa(s) em segundo plano", task_count());
                app_set_workspace(app, WS_MOCAP);
                away = 2;
            }
            if (tl_time_seconds() - t0 > 3600) {
                ms_cancel(ms);
                return rggirar_fail("passou de uma hora");
            }
            return true;
        }
        if (ms->state != MS_DONE) return rggirar_fail(ms->status);
        sm_log("rggirar: pronto em %.0f s (barra sem voltar: %s, restante estimado: %s, tarefa na barra de status: %s): %s", tl_time_seconds() - t0,
               went_back ? "NÃO" : "sim", remaining_seen ? "sim" : "não", task_seen ? "sim" : "não", ms->project);
        if (went_back || !task_seen) return rggirar_fail("a barra voltou ou a tarefa não apareceu");
        stage++;
        return true;
    }
    case 6: { // the tick puts the result in the scene
        int o = ui_mocap_engine_object();
        if (o < 0) {
            if (tl_time_seconds() - t0 > 3600) return rggirar_fail("a armature não apareceu");
            return true;
        }
        Object* ob = &app->scene.objects[o];
        const Armature* a = object_armature_c(&app->scene, ob);
        int head = a ? armature_find_bone(a, "Head") : -1, hips = a ? armature_find_bone(a, "Hips") : -1;
        Scene* s = &app->scene;
        int upright = 0, frames = 0;
        for (int f = s->frame_start; f <= s->frame_end && head >= 0 && hips >= 0; f += 10) {
            s->frame_current = f;
            app_evaluate(app);
            const Armature* ap = object_armature_c(s, &s->objects[o]);
            upright += ap->bones[head].pose.m[14] > ap->bones[hips].pose.m[14] + 0.3f; // armature space, Z up in Tlender
            frames++;
        }
        sm_log("rggirar: na cena: %s, %d ossos, de pé em %d de %d quadros", ob->name, a ? a->bone_count : 0, upright, frames);
        if (!a || a->bone_count != 52 || !frames || upright != frames) return rggirar_fail("a armature não está de pé");
        s->frame_current = s->frame_start + (s->frame_end - s->frame_start) / 2;
        app_evaluate(app);
        stage++;
        hold_until = tl_time_seconds() + fmax(hold_s, 0.6);
        return true;
    }
    case 7:
        rggirar_shot(app, "6_cena_e_previa"); // the armature beside, the bones over the turned video (camera preview)
        sm_log("rggirar: OK");
        stage++;
        return false;
    default: return false;
    }
}

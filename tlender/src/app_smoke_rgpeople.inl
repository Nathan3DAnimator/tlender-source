// TLENDER_SMOKE=rgpeople (RG4, PC): Find person and several people on the Mocap tab, in the running program as a user
// does: the tab opened, a video with two or more people opened (TLENDER_MOCAP_PEOPLE_VIDEO, else the first of
// TLENDER_MOCAP_VIDEOS; TLENDER_MOCAP_END=<s> the trim's end, 4 by default), "Find people" clicked and waited for, the
// list checked (each person's box over the video), everyone checked, "Reconstruct 3D" (the people queue: person, the
// batches, correct/export of each take, the shared scene), then one armature per person in the scene, each where RGB
// MoCap's shared scene puts it, and the animation played. TLENDER_MOCAP_SOURCE, TLENDER_SMOKE_SHOT_DIR (pictures
// rgpeople_<n>.png, only while the window is in front) and TLENDER_SMOKE_HOLD_S as in rgmocap. Ends "rgpeople: OK" or
// "rgpeople: FALHOU".
#include "mocap_people.h"
#include "ui_mocap_people.h"

static void rgpeople_shot(App* app, const char* name) {
    const char* dir = getenv("TLENDER_SMOKE_SHOT_DIR");
    if (!dir) return;
    if (!glfwGetWindowAttrib(app->window, GLFW_FOCUSED)) {
        sm_log("rgpeople: a janela não está na frente: sem foto (%s)", name);
        return;
    }
    int w = 0, h = 0;
    uint8_t* rgba = bugreport_capture_window(app->window, &w, &h);
    if (!rgba) return;
    char path[1200];
    snprintf(path, sizeof path, "%s/rgpeople_%s.png", dir, name);
    png_write_rgba(path, rgba, w, h);
    free(rgba);
    sm_log("rgpeople: foto %s", path);
}

static bool rgpeople_fail(const char* why) {
    sm_log("rgpeople: %s", why);
    sm_log("rgpeople: FALHOU");
    return false;
}

static bool rgpeople_step(App* app, int step) {
    (void)step;
    static int stage = 0, plays = 0;
    static double hold_until = 0, hold_s = -1, t0 = 0;
    static float trim1 = 4.0f;
    static char last_stage[64];
    if (hold_s < 0) {
        const char* h = getenv("TLENDER_SMOKE_HOLD_S");
        hold_s = h ? atof(h) : 0.0;
    }
    if (tl_time_seconds() < hold_until) return true;
    MocapSession* ms = ui_mocap_engine_session();
    MsPeople* p = ms->people;
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        const char* src = getenv("TLENDER_MOCAP_SOURCE");
        if (src && src[0]) snprintf(app->prefs.mocap_source_dir, sizeof app->prefs.mocap_source_dir, "%s", src);
        const char* home = getenv("TLENDER_MOCAP_HOME"); // only this run (the preferences are not saved)
        if (home && home[0]) snprintf(app->prefs.mocap_home_dir, sizeof app->prefs.mocap_home_dir, "%s", home);
        app_set_workspace(app, WS_MOCAP);
        sm_log("rgpeople: aba Mocap aberta; RGB MoCap em %s", app->prefs.mocap_source_dir[0] ? app->prefs.mocap_source_dir : "(não indicado)");
        stage++;
        hold_until = tl_time_seconds() + 1.0;
        return true;
    }
    case 1: {
        if (!ms->engine_ok) return rgpeople_fail(ms->status);
        char path[1024] = "";
        const char* v = getenv("TLENDER_MOCAP_PEOPLE_VIDEO");
        if (!v || !v[0]) v = getenv("TLENDER_MOCAP_VIDEOS");
        if (v) {
            snprintf(path, sizeof path, "%s", v);
            char* semi = strchr(path, ';');
            if (semi) *semi = 0;
        }
        if (!path[0]) return rgpeople_fail("sem TLENDER_MOCAP_PEOPLE_VIDEO");
        ui_mocap_engine_open_video(app, path);
        const char* e = getenv("TLENDER_MOCAP_END");
        trim1 = e ? (float)atof(e) : 4.0f;
        ui_mocap_engine_set_trim(0, trim1);
        sm_log("rgpeople: vídeo aberto: %s (0..%.1f s)", path, (double)trim1);
        rgpeople_shot(app, "1_video");
        hold_until = tl_time_seconds() + hold_s;
        stage++;
        return true;
    }
    case 2: // the "Find people" button
        ms_set_video(ms, ms->video, 0, trim1);
        if (!msp_find(ms)) return rgpeople_fail(ms->status);
        t0 = tl_time_seconds();
        sm_log("rgpeople: Achar pessoas (modelo %s)", ms->set.model);
        stage++;
        return true;
    case 3:
        if (strcmp(last_stage, ms->stage)) {
            snprintf(last_stage, sizeof last_stage, "%s", ms->stage);
            sm_log("rgpeople: etapa %s (%.0f s)", last_stage, tl_time_seconds() - t0);
        }
        if (ms_busy(ms)) return tl_time_seconds() - t0 < 1800 ? true : rgpeople_fail("Achar pessoas passou de 30 min");
        if (ms->state != MS_DONE || !msp_active(ms)) return rgpeople_fail(ms->status);
        if (p->finished != MSP_NONE) return true; // the tab's tick takes the run
        sm_log("rgpeople: %s (%.0f s): %d pessoa(s), %s", ms->status, tl_time_seconds() - t0, p->count, p->method);
        for (int i = 0; i < p->count; i++)
            sm_log("rgpeople:   %d %s %s %s quadros %d..%d", p->people[i].id, p->people[i].name, p->people[i].color,
                   p->people[i].checked ? "marcada" : "-", p->people[i].first, p->people[i].last);
        if (p->count < 2) return rgpeople_fail("o vídeo devia ter duas pessoas ou mais");
        rgpeople_shot(app, "2_pessoas");
        hold_until = tl_time_seconds() + hold_s;
        stage++;
        return true;
    case 4: // everyone checked, as the list's check boxes do (written to people.json by RGB MoCap's own code)
        for (int i = 0; i < p->count; i++)
            if (!p->people[i].checked) msp_set_checked(ms, p->people[i].id, true);
        msp_flush_edits(ms);
        rgpeople_shot(app, "3_marcadas");
        if (!ui_mocap_engine_reconstruct()) return rgpeople_fail(ms->status);
        t0 = tl_time_seconds();
        last_stage[0] = 0;
        sm_log("rgpeople: Reconstruir 3D das %d pessoas (resultado %s)", p->count, ms->kind);
        stage++;
        return true;
    case 5:
        if (strcmp(last_stage, ms->stage)) {
            snprintf(last_stage, sizeof last_stage, "%s", ms->stage);
            sm_log("rgpeople: etapa %s (%.0f s)", last_stage, tl_time_seconds() - t0);
            if (strstr(last_stage, "_batch")) rgpeople_shot(app, "4_rodando");
        }
        if (ms_busy(ms)) return tl_time_seconds() - t0 < 3600 ? true : rgpeople_fail("passou de uma hora");
        if (ms->state != MS_DONE) return rgpeople_fail(ms->status);
        if (p->finished != MSP_NONE) return true;
        sm_log("rgpeople: %s (%.0f s)", ms->status, tl_time_seconds() - t0);
        stage++;
        return true;
    case 6: {
        int objs[16];
        int n = ui_mocap_people_objects(app, objs, 16);
        if (n < p->count) return rgpeople_fail("faltam armatures na cena");
        float minx = 1e9f, maxx = -1e9f;
        for (int i = 0; i < n; i++) {
            Object* ob = &app->scene.objects[objs[i]];
            const Armature* a = object_armature_c(&app->scene, ob);
            int bones = a ? a->bone_count : 0;
            sm_log("rgpeople: na cena: %s, %d ossos, posição (%.2f, %.2f, %.2f)", ob->name, bones, (double)ob->loc.x, (double)ob->loc.y,
                   (double)ob->loc.z);
            if (bones != 52) return rgpeople_fail("armature sem os 52 ossos do Humanoid52");
            minx = fminf(minx, ob->loc.x), maxx = fmaxf(maxx, ob->loc.x);
        }
        if (maxx - minx < 0.3f) return rgpeople_fail("as pessoas não ficaram separadas na cena");
        sm_log("rgpeople: quadros %d..%d a %.0f qps", app->scene.frame_start, app->scene.frame_end, (double)app->scene.fps);
        rgpeople_shot(app, "5_na_cena");
        hold_until = tl_time_seconds() + hold_s;
        stage++;
        return true;
    }
    case 7:
        if (plays < 3) {
            Scene* s = &app->scene;
            s->frame_current = s->frame_start + (s->frame_end - s->frame_start) * (plays + 1) / 4;
            app_evaluate(app);
            char n[32];
            snprintf(n, sizeof n, "6_quadro_%d", s->frame_current);
            rgpeople_shot(app, n);
            plays++;
            hold_until = tl_time_seconds() + fmax(hold_s * 0.5, 0.3);
            return true;
        }
        sm_log("rgpeople: OK");
        stage++;
        return false;
    default: return false;
    }
}

// TLENDER_SMOKE=rgprevia (PC): the Mocap tab's video in real time (bug reported on 20/11/2026: "a preview não está sendo
// atualizada em tempo real, parece que ela demora um pouco"). A video (TLENDER_MOCAP_VIDEOS, the first: the phone's 4K
// portrait one shows it best) opened in the tab; the scene played at 30 a second for 5 s and dragged (8 jumps) right away
// (the original decoded) and again once the 720p preview copy is ready: how many of the video's frames the one shown is
// behind the one the scene asks for, and how long a jump takes. Ends "rgprevia: OK" or "rgprevia: FALHOU".
#include "ui_mocap_progress.h"

typedef struct RgpStat {
    int n, exact;
    double lag_sum, worst, jump_sum;
    int jumps;
} RgpStat;

static bool rgprevia_step(App* app, int step) {
    (void)step;
    static int stage = 0, jump = 0;
    static double t0 = 0, hold_until = 0, jump_t = 0;
    static RgpStat st[2];
    static int pass = 0; // 0: the original, 1: the preview copy
    double now = tl_time_seconds();
    if (now < hold_until) return true;
    Scene* s = &app->scene;
    int want = -1, shown = -1;
    ui_mocap_engine_preview_frames(&want, &shown);
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        const char* src = getenv("TLENDER_MOCAP_SOURCE");
        if (src && src[0]) snprintf(app->prefs.mocap_source_dir, sizeof app->prefs.mocap_source_dir, "%s", src);
        const char* home = getenv("TLENDER_MOCAP_HOME");
        if (home && home[0]) snprintf(app->prefs.mocap_home_dir, sizeof app->prefs.mocap_home_dir, "%s", home);
        app_set_workspace(app, WS_MOCAP);
        stage++;
        hold_until = now + 1.0;
        return true;
    }
    case 1: {
        MocapSession* ms = ui_mocap_engine_session();
        if (!ms->engine_ok) {
            sm_log("rgprevia: motor não abriu: %s", ms->status);
            sm_log("rgprevia: FALHOU");
            return false;
        }
        const char* vids = getenv("TLENDER_MOCAP_VIDEOS");
        char path[1024] = "";
        if (vids) snprintf(path, sizeof path, "%s", vids);
        char* semi = strchr(path, ';');
        if (semi) *semi = 0;
        ui_mocap_engine_open_video(app, path);
        s->fps = 30, s->frame_start = 1, s->frame_end = 30 * 30, s->frame_current = 1 + 60;
        sm_log("rgprevia: vídeo aberto: %s", path);
        stage++;
        hold_until = now + 2.0; // its first frame shown
        t0 = 0;
        return true;
    }
    case 2: // playing at 30 a second: the scene's frame by the clock, as the playback does
        if (t0 == 0) t0 = now;
        if (now - t0 < 5.0) {
            s->frame_current = 1 + 60 + (int)((now - t0) * 30.0);
            if (want >= 0) {
                double lag = shown < 0 ? want : abs(want - shown);
                st[pass].n++, st[pass].exact += lag == 0, st[pass].lag_sum += lag;
                if (lag > st[pass].worst) st[pass].worst = lag;
            }
            return true;
        }
        stage++, jump = 0, jump_t = 0;
        return true;
    case 3: // dragging: 8 jumps far apart, each waited for until it shows (2 s at most)
        if (jump_t > 0 && shown == want && want >= 0) st[pass].jump_sum += now - jump_t, st[pass].jumps++, jump_t = 0, jump++;
        else if (jump_t > 0 && now - jump_t > 2.0) st[pass].jump_sum += now - jump_t, st[pass].jumps++, jump_t = 0, jump++;
        if (jump >= 8) {
            const RgpStat* r = &st[pass];
            sm_log("rgprevia: %s: tocando %d quadros: atraso médio %.2f, pior %.0f, exato %.0f%%; arrastando: %.0f ms por salto",
                   pass ? "com a cópia de prévia" : "o original", r->n, r->n ? r->lag_sum / r->n : -1, r->worst, r->n ? 100.0 * r->exact / r->n : 0,
                   r->jumps ? r->jump_sum / r->jumps * 1000 : -1);
            stage++;
            t0 = now;
            return true;
        }
        if (jump_t == 0) {
            s->frame_current = 1 + (int)(((jump * 5) % 8 + 0.5) / 8.0 * 25 * 30);
            jump_t = now;
        }
        return true;
    case 4: // the copy: waited for, then the same again
        if (pass == 0) {
            if (!ui_mocap_preview_proxy_ready()) {
                if (now - t0 > 120) {
                    sm_log("rgprevia: a cópia de prévia não ficou pronta (vídeo pequeno?)");
                    sm_log("rgprevia: OK");
                    return false;
                }
                return true;
            }
            sm_log("rgprevia: cópia de prévia pronta em %.1f s", now - t0);
            pass = 1, stage = 2, t0 = 0;
            s->frame_current = 1 + 60;
            hold_until = now + 1.0;
            return true;
        }
        if (st[1].n && st[1].lag_sum / st[1].n > 0.5) {
            sm_log("rgprevia: FALHOU");
            return false;
        }
        sm_log("rgprevia: OK");
        stage = 99;
        return false;
    default: return false;
    }
}

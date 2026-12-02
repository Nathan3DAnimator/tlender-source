// TLENDER_SMOKE=rgnovo (PC): File > New brings back the interface saved in the preferences and starts the Mocap tab
// empty, as Blender does. In the running program: a tab added is shown but not saved (userpref.ini keeps the saved
// tabs); a video dropped on the Mocap tab and removed with the list's button leaves the tab without a video; File > New
// takes the tab away and empties the list; a video kept with a saved .tlend comes back when that file is opened, and
// File > New empties the list again. TLENDER_MOCAP_SOURCE / TLENDER_MOCAP_HOME: the RGB MoCap installation and the
// engine's folder (restored at the end); TLENDER_MOCAP_VIDEOS: a video (the first before a ';'). The recent files and
// the preferences of before are kept. Ends "rgnovo: OK" or "rgnovo: FALHOU".
#include "appstate.h"
#include "imagelib.h"
#include "mocap_session.h"
#include "ui_mocap_progress.h"
#include "ui_mocap_videos.h"
#include "workspace.h"

static bool rgnovo_fail(const char* why) {
    sm_log("rgnovo: %s", why);
    sm_log("rgnovo: FALHOU");
    return false;
}

static bool rgnovo_has_tab(const App* app, const char* name) {
    for (int t = 0; t < app->ws.count; t++)
        if (!strcmp(app->ws.tabs[t].name, name)) return true;
    return false;
}

static bool rgnovo_step(App* app, int step) {
    (void)step;
    static int stage = 0, saved_tabs = 0, shown_tabs = 0;
    static char old_source[1024], old_home[1024], video[1024], tlend[1100];
    static AppState* recent_before;
    MocapSession* ms = ui_mocap_engine_session();
    switch (stage) {
    case 0: {
        ui_splash_dismiss();
        snprintf(old_source, sizeof old_source, "%s", app->prefs.mocap_source_dir);
        snprintf(old_home, sizeof old_home, "%s", app->prefs.mocap_home_dir);
        const char* src = getenv("TLENDER_MOCAP_SOURCE");
        const char* home = getenv("TLENDER_MOCAP_HOME");
        if (src && src[0]) snprintf(app->prefs.mocap_source_dir, sizeof app->prefs.mocap_source_dir, "%s", src);
        if (home && home[0]) snprintf(app->prefs.mocap_home_dir, sizeof app->prefs.mocap_home_dir, "%s", home);
        const char* v = getenv("TLENDER_MOCAP_VIDEOS");
        snprintf(video, sizeof video, "%s", v ? v : "");
        char* semi = strchr(video, ';');
        if (semi) *semi = 0;
        if (!video[0]) return rgnovo_fail("TLENDER_MOCAP_VIDEOS sem vídeo");
        const char* tmp = getenv("TEMP");
        snprintf(tlend, sizeof tlend, "%s/tlender_smoke_rgnovo.tlend", tmp && tmp[0] ? tmp : ".");
        recent_before = malloc(sizeof *recent_before);
        if (recent_before) *recent_before = *app_state();
        app_set_workspace(app, WS_MOCAP);
        stage++;
        return true;
    }
    case 1: { // a tab added: on screen, not in the saved interface
        static double wait0 = 0;
        if (wait0 <= 0) wait0 = tl_time_seconds();
        if (!ms->engine_ok || ui_mocap_engine_opening()) {
            if (tl_time_seconds() - wait0 < 60) return true; // the engine opening on its thread
            return rgnovo_fail(ms->status);
        }
        saved_tabs = app->prefs.tab_count;
        shown_tabs = app->ws.count;
        if (workspace_add(&app->ws, WS_LAYOUT, "Teste rgnovo", -1) < 0) return rgnovo_fail("não deu para criar a aba");
        ui_layout_changed(app);
        bool ok = rgnovo_has_tab(app, "Teste rgnovo") && app->layout_unsaved && app->prefs.tab_count == saved_tabs;
        sm_log("rgnovo: aba nova na tela (%d abas, %d salvas), interface %s", app->ws.count, app->prefs.tab_count,
               app->layout_unsaved ? "não salva" : "SALVA SOZINHA");
        if (!ok) return rgnovo_fail("a aba nova foi para as preferências sem salvar");
        stage++;
        return true;
    }
    case 2: { // a video in, and out by the list's button
        const char* paths[1] = { video };
        if (!ui_mocap_videos_drop(app, ms, 1, paths) || ui_mocap_videos_count() != 1 || !ms->video[0]) return rgnovo_fail("o vídeo não entrou");
        ui_mocap_videos_remove(app, ms, 0);
        sm_log("rgnovo: vídeo removido: %d na lista, vídeo na aba: %s", ui_mocap_videos_count(), ms->video[0] ? ms->video : "nenhum");
        if (ui_mocap_videos_count() != 0 || ms->video[0]) return rgnovo_fail("remover não tirou o vídeo");
        if (!ui_mocap_videos_drop(app, ms, 1, paths) || ui_mocap_videos_count() != 1) return rgnovo_fail("o vídeo não entrou de novo");
        // "Ver o vídeo no Image Editor": a movie of the images' list, an Image Editor floating with it
        int img = ui_mocap_engine_video_to_image_editor(app);
        int floats = 0;
        for (int i = 0; i < TL_MAX_FLOATS; i++) floats += app->floats[i].used && app->floats[i].editor == ED_IMAGE;
        const SceneImage* si = img >= 0 ? &app->scene.images[img] : NULL;
        sm_log("rgnovo: vídeo no Image Editor: imagem %s (%s), começa no quadro %d com o quadro %d do vídeo, %d Image Editor flutuante",
               si ? si->name : "-", si && imagelib_source(si) == IMAGE_SOURCE_MOVIE ? "vídeo" : "NÃO É VÍDEO", si ? si->user.start : -1,
               si ? si->user.offset + 1 : -1, floats);
        if (!si || imagelib_source(si) != IMAGE_SOURCE_MOVIE || floats != 1) return rgnovo_fail("o vídeo não foi para o Image Editor");
        stage++;
        return true;
    }
    case 3: { // File > New: the saved interface, an empty Mocap tab
        app->modified = false;
        app_request(app, PENDING_NEW);
        bool tab_gone = !rgnovo_has_tab(app, "Teste rgnovo");
        sm_log("rgnovo: Arquivo > Novo: %d abas (antes %d), aba de teste %s, interface %s; %d vídeos, vídeo na aba: %s", app->ws.count, shown_tabs,
               tab_gone ? "fora" : "AINDA LÁ", app->layout_unsaved ? "NÃO SALVA" : "a salva", ui_mocap_videos_count(), ms->video[0] ? ms->video : "nenhum");
        if (!tab_gone || app->ws.count != shown_tabs || app->layout_unsaved) return rgnovo_fail("o Novo não voltou à interface salva");
        if (ui_mocap_videos_count() != 0 || ms->video[0]) return rgnovo_fail("o Novo não zerou o mocap");
        // the Retarget editor on an empty scene (no armature on either side): drawn the next frames (0.35 closed here)
        if (app_float_open(app, ED_RETARGET, NULL, NULL) < 0) return rgnovo_fail("não deu para abrir o Retarget");
        stage = 30;
        return true;
    }
    case 30: case 31: case 32: // a few frames with the Retarget drawn
        if (stage++ == 32) {
            sm_log("rgnovo: Retarget aberto numa cena sem armature: desenhado sem cair");
            for (int i = 0; i < TL_MAX_FLOATS; i++)
                if (app->floats[i].editor == ED_RETARGET) app->floats[i].used = false;
            stage = 4;
        }
        return true;
    case 4: { // the list goes with the file: saved, New, opened again
        const char* paths[1] = { video };
        if (!ui_mocap_videos_drop(app, ms, 1, paths)) return rgnovo_fail("o vídeo não entrou");
        snprintf(app->filepath, sizeof app->filepath, "%s", tlend);
        if (!app_save(app, false)) return rgnovo_fail("não deu para salvar o .tlend de teste");
        app->modified = false;
        app_request(app, PENDING_NEW);
        int after_new = ui_mocap_videos_count();
        if (!app_open_path(app, tlend)) return rgnovo_fail("não deu para abrir o .tlend de teste");
        int after_open = ui_mocap_videos_count();
        sm_log("rgnovo: salvo com 1 vídeo; Novo: %d; aberto de novo: %d, vídeo na aba: %s", after_new, after_open, ms->video[0] ? "sim" : "não");
        if (after_new != 0 || after_open != 1 || !ms->video[0]) return rgnovo_fail("a lista não acompanhou o arquivo");
        stage++;
        return true;
    }
    case 5: { // clean: the test file's list emptied, the file removed, a new scene, the recent files and the folders back
        ui_mocap_videos_clear(app, ms);
        app->modified = false;
        app_request(app, PENDING_NEW);
        tl_remove_file(tlend);
        if (recent_before) {
            AppState* st = app_state();
            st->recent_count = recent_before->recent_count;
            memcpy(st->recent, recent_before->recent, sizeof st->recent);
            app_state_changed();
            free(recent_before);
            recent_before = NULL;
        }
        snprintf(app->prefs.mocap_source_dir, sizeof app->prefs.mocap_source_dir, "%s", old_source);
        snprintf(app->prefs.mocap_home_dir, sizeof app->prefs.mocap_home_dir, "%s", old_home);
        sm_log("rgnovo: OK");
        stage++;
        return false;
    }
    default: return false;
    }
}

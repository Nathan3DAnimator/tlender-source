// TLENDER_SMOKE=camcutblend: the camera cuts of a .blend in the running program, by the way the user brings them in:
// File > Import > Blender with the window's options (appended to the open scene). The file is
// tests/data/blend_camera/cuts_501.blend (tools/gen_blend_cameras.py; TLENDER_CAMCUT_BLEND names another one, with its
// .json next to it): markers bound to cameras (one hidden from the render, one in an excluded collection, one of
// another scene, one linked from a library). Then the view goes through the camera (Numpad 0) and the timeline PLAYS:
// every frame drawn is checked before the next one starts (app_smoke_input, before the view is set again) — the view
// showed the camera of that frame (Blender's camera for it, from the JSON) with its eye on it. Ends "camcutblend: OK".
#include "blend_import.h"
#include "io_json.h"

static struct {
    int bad, base_pos, frames_seen, frames_wrong, first_wrong;
    int start_frame, end_frame;
    char wrong[200];
    JsonDoc doc;
    char* text;
    bool have, playing;
} g_cb;

static bool cb_find_file(char* blend, size_t cap) {
    const char* env = getenv("TLENDER_CAMCUT_BLEND");
    if (env && env[0]) {
        snprintf(blend, cap, "%s", env);
        return true;
    }
    char dir[900];
    snprintf(dir, sizeof dir, "tests/data/blend_camera");
    for (int up = 0; up < 6; up++) {
        char probe[1000];
        snprintf(probe, sizeof probe, "%s/cuts_501.blend", dir);
        FILE* f = tl_fopen(probe, "rb");
        if (f) {
            fclose(f);
            snprintf(blend, cap, "%s", probe);
            return true;
        }
        char next[900];
        snprintf(next, sizeof next, "../%.880s", dir);
        snprintf(dir, sizeof dir, "%s", next);
    }
    return false;
}

static const char* cb_want(int frame) {
    char k[16];
    snprintf(k, sizeof k, "%d", frame);
    return json_str(json_get(json_get(&g_cb.doc.root, "frames"), k), NULL);
}

// The frame just drawn (called before the view is set again for the next one): the view looked through its camera
void camcutblend_drawn(App* app) {
    if (!g_cb.playing) return;
    Scene* s = &app->scene;
    const char* want = cb_want(s->frame_current);
    if (!want) return;
    int cam = -1;
    for (int i = 0; i < s->object_count && cam < 0; i++)
        if (strcmp(s->objects[i].name, want) == 0) cam = i;
    float dist = 1e9f;
    if (cam >= 0) {
        vec3 pos, right, up, fwd;
        camera_world_frame(&s->objects[cam], &pos, &right, &up, &fwd);
        vec3 d = v3_sub(app->view.eye, pos);
        dist = sqrtf(v3_dot(d, d));
    }
    g_cb.frames_seen++;
    if (!(app->view.camera_view && cam >= 0 && dist < 1e-2f)) {
        if (!g_cb.frames_wrong++)
            snprintf(g_cb.wrong, sizeof g_cb.wrong, "quadro %d: esperado %s, o olho a %.3f m dela", s->frame_current, want, dist);
    }
}

static bool camcutblend_step(App* app, int step) {
    Scene* s = &app->scene;
    if (step == 0) {
        memset(&g_cb, 0, sizeof g_cb);
        sm_back_to_object(app);
        app_set_workspace(app, WS_LAYOUT);
        g_cb.base_pos = app->undo_pos;
        char blend[1000], json[1000];
        if (!cb_find_file(blend, sizeof blend)) {
            sm_log("camcutblend: sem tests/data/blend_camera/cuts_501.blend (TLENDER_CAMCUT_BLEND)  ERRADO");
            sm_log("camcutblend: FALHOU (1 coisa(s) fora do esperado)");
            return false;
        }
        snprintf(json, sizeof json, "%.*s.json", (int)strlen(blend) - 6, blend);
        FILE* f = tl_fopen(json, "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            g_cb.text = malloc((size_t)n + 1);
            char err[128];
            g_cb.have = g_cb.text && fread(g_cb.text, 1, (size_t)n, f) == (size_t)n &&
                        json_parse(g_cb.text, (size_t)n, &g_cb.doc, err, sizeof err);
            fclose(f);
        }
        // File > Import > Blender: the window's options (blend_import_options_default, appended)
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        opt.append = true;
        char report[1024] = "";
        bool ok = app_import_blend(app, blend, &opt, report, sizeof report) && g_cb.have;
        if (!ok) g_cb.bad++;
        sm_log("camcutblend: Arquivo > Importar > Blender (anexar) %s: %d objetos, %d marcadores com câmera%s", blend, s->object_count,
               markers_camera_count(s), ok ? "" : "  ERRADO");
        if (!ok) {
            sm_log("camcutblend: FALHOU (%d coisa(s) fora do esperado)", g_cb.bad);
            return false;
        }
        // the file's range (the import keeps the scene's own when appending)
        g_cb.start_frame = 1;
        g_cb.end_frame = json_get_int(&g_cb.doc.root, "frame_end", 100);
        s->frame_start = g_cb.start_frame;
        s->frame_end = g_cb.end_frame;
        s->use_preview = false;
        for (int i = 0; i < s->object_count; i++) s->objects[i].selected = false;
        app_set_frame(app, g_cb.start_frame);
        app_view_camera(app);
        return true;
    }
    if (step == 1) { // play (the frames are checked as they are drawn: camcutblend_drawn)
        g_cb.playing = true;
        app->playing = true;
        sm_log("camcutblend: play com a vista pela câmera");
        return true;
    }
    if (app->playing && s->frame_current < g_cb.end_frame && step < 4000) return true; // still playing
    app->playing = false;
    g_cb.playing = false;
    bool ok = g_cb.frames_seen >= 20 && g_cb.frames_wrong == 0;
    if (!ok) g_cb.bad++;
    sm_log("camcutblend: %d quadros desenhados no play, %d com a câmera errada%s%s", g_cb.frames_seen, g_cb.frames_wrong,
           g_cb.frames_wrong ? " — " : "", g_cb.wrong);
    // the cut by the timeline too (scrubbing: the frames set one by one)
    int scrub_bad = 0;
    for (int f = g_cb.start_frame; f <= g_cb.end_frame; f++) {
        s->frame_current = f;
        int c = render_find_camera(s);
        const char* want = cb_want(f);
        if (want && (c < 0 || strcmp(s->objects[c].name, want) != 0)) scrub_bad++;
    }
    if (scrub_bad) g_cb.bad++;
    sm_log("camcutblend: a câmera do render em cada um dos %d quadros é a do Blender (%d diferentes)%s", g_cb.end_frame, scrub_bad,
           scrub_bad ? "  ERRADO" : "");
    view3d_leave_camera(&app->view);
    app_undo_goto(app, g_cb.base_pos);
    json_free(&g_cb.doc);
    free(g_cb.text);
    g_cb.text = NULL;
    sm_log(g_cb.bad ? "camcutblend: FALHOU (%d coisa(s) fora do esperado)" : "camcutblend: OK (%d coisa(s) fora do esperado)", g_cb.bad);
    return false;
}

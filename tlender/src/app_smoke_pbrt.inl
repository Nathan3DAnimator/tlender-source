// TLENDER_SMOKE=pbrt: the playblast of a Rendered view of the Real-Time engine (sugestão #167). The startup cube turning
// over 4 frames, played blast twice into %TEMP% as PNG through the camera at 25%: once with the view in Solid (the
// rasterizer), once in Rendered with the Real-Time engine. The Rendered frames are written, have an image (not one
// colour) and are not the Solid ones (the engine drew them, not the Material Preview). Ends "pbrt: OK" or "pbrt: FALHOU".
#include "image.h"
#include "playblast.h"
static struct {
    int bad, stage, base_pos, frame_end, frame_start, shading;
    double t0;
    char dir[512];
    OutputSettings out;
    PlayblastSettings pb;
} g_pr;

static void pr_paths(int pass, char* out, size_t cap) { snprintf(out, cap, "%s\\pass%d_####", g_pr.dir, pass); }

static void pr_start(App* app, int pass) {
    Scene* s = &app->scene;
    pr_paths(pass, s->render.out.filepath, sizeof s->render.out.filepath);
    app->view.shading = pass == 0 ? VP_SOLID : VP_RENDERED;
    g_pr.t0 = tl_time_seconds();
    if (!app_playblast_start(app)) {
        g_pr.bad++;
        sm_log("pbrt: o playblast %d não começou  ERRADO", pass);
    }
}

// One frame of a pass: its pixels (NULL when the file is missing)
static uint8_t* pr_read(int pass, int frame, int* w, int* h) {
    char path[600], err[160];
    snprintf(path, sizeof path, "%s\\pass%d_%04d.png", g_pr.dir, pass, frame);
    return png_read_rgba(path, w, h, err, sizeof err);
}

static bool pbrt_step(App* app, int step) {
    Scene* s = &app->scene;
    if (step == 0) {
        memset(&g_pr, 0, sizeof g_pr);
        if (ui_splash_is_open()) ui_splash_dismiss();
        sm_back_to_object(app);
        app_set_workspace(app, WS_LAYOUT);
        g_pr.base_pos = app->undo_pos;
        const char* tmp = getenv("TEMP");
        snprintf(g_pr.dir, sizeof g_pr.dir, "%s\\tlender_smoke_pbrt", tmp ? tmp : ".");
        io_make_dir(g_pr.dir);
        g_pr.out = s->render.out;
        g_pr.pb = app->playblast;
        g_pr.frame_start = s->frame_start, g_pr.frame_end = s->frame_end;
        g_pr.shading = app->view.shading;
        s->render.engine = RENDER_ENGINE_REALTIME;
        s->render.out.file_format = IMF_PNG;
        s->frame_start = 1, s->frame_end = 4;
        app->playblast.format = PB_FORMAT_IMAGES;
        app->playblast.camera = true;
        app->playblast.percent = 25;
        app->playblast.preview = false;
        app->playblast.open_after = false;
        for (int i = 0; i < s->object_count; i++) // the cube turns a quarter over the 4 frames
            if (s->objects[i].type == OBJ_MESH) {
                for (int f = 1; f <= 4; f += 3) {
                    s->frame_current = f;
                    s->objects[i].rot.z = TL_DEG2RAD(30.0f * (float)(f - 1));
                    anim_key_object(s, i, (float)f, KEY_ROT, s->layer_active, 0);
                }
                break;
            }
        pr_start(app, 0);
        g_pr.stage = 1;
        return true;
    }
    if (g_pr.stage == 1 || g_pr.stage == 2) {
        if (app_playblast_running(app) && tl_time_seconds() - g_pr.t0 < 180.0) return true;
        sm_log("pbrt: playblast %s em %.1f s", g_pr.stage == 1 ? "Sólido" : "Renderizado (Tempo real)", tl_time_seconds() - g_pr.t0);
        if (g_pr.stage == 1) {
            pr_start(app, 1);
            g_pr.stage = 2;
            return true;
        }
        g_pr.stage = 3;
        return true;
    }
    if (g_pr.stage == 3) {
        int written = 0;
        double diff_sum = 0.0, spread = 0.0;
        for (int f = 1; f <= 4; f++) {
            int w0 = 0, h0 = 0, w1 = 0, h1 = 0;
            uint8_t* a = pr_read(0, f, &w0, &h0);
            uint8_t* b = pr_read(1, f, &w1, &h1);
            if (b) written++;
            if (a && b && w0 == w1 && h0 == h1) {
                size_t n = (size_t)w0 * h0;
                double d = 0.0, mn = 255.0, mx = 0.0;
                for (size_t i = 0; i < n; i++) {
                    for (int c = 0; c < 3; c++) d += fabs((double)a[i * 4 + c] - (double)b[i * 4 + c]);
                    double l = (b[i * 4] + b[i * 4 + 1] + b[i * 4 + 2]) / 3.0;
                    mn = fmin(mn, l), mx = fmax(mx, l);
                }
                diff_sum += d / (double)(n * 3);
                spread += mx - mn;
            }
            free(a);
            free(b);
        }
        bool ok_w = written == 4, ok_img = spread / 4.0 > 30.0, ok_diff = diff_sum / 4.0 > 4.0;
        if (!ok_w || !ok_img || !ok_diff) g_pr.bad++;
        sm_log("pbrt: Renderizado gravou %d de 4 quadros; claro-escuro médio %.0f; diferença para o Sólido %.1f níveis%s", written,
               spread / 4.0, diff_sum / 4.0, ok_w && ok_img && ok_diff ? "" : "  ERRADO");
        g_pr.stage = 4;
        return true;
    }
    s->render.out = g_pr.out;
    app->playblast = g_pr.pb;
    s->frame_start = g_pr.frame_start, s->frame_end = g_pr.frame_end;
    app->view.shading = g_pr.shading;
    app_undo_goto(app, g_pr.base_pos);
    sm_log(g_pr.bad ? "pbrt: FALHOU (%d coisa(s) fora do esperado)" : "pbrt: OK (%d coisa(s) fora do esperado)", g_pr.bad);
    return false;
}

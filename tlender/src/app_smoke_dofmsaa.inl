// TLENDER_SMOKE=dofmsaa: the camera's depth of field in the 3D view with the window's MSAA (or without: TLENDER_MSAA=1).
// Through the startup camera in Material Preview, its depth of field focused at 1 m with f/0.4 (the cube far behind,
// blurred): the 3D view shows the blurred image (renderer_dof_views), and the offscreen captures of the same frames (the
// MCP's capture_viewport and the virtual camera's monitor on the phone: the playblast's drawing, another size) and a
// playblast of 2 frames (PNG in %TEMP%/tlender_smoke_dofmsaa, through the camera at 50%) come out
// blurred against the same capture with the depth of field off (the edges' energy: the mean squared luminance step,
// which a blur lowers; the plain sum of the steps it keeps). TLENDER_DOFMSAA_PNG=<folder> saves the three images.
// Run with TLENDER_VALIDATION=1: 0 lines [Vulkan]. Ends "dofmsaa: OK" or "dofmsaa: FALHOU".
#include "camera_view.h"
#include "image.h"
#include "playblast.h"

// The mean squared luminance step between neighbor pixels (0..255 squared): a blurred image has less of it.
static double dm_sharpness(const uint8_t* px, int w, int h) {
    double sum = 0.0;
    long n = 0;
    for (int y = 0; y + 1 < h; y++)
        for (int x = 0; x + 1 < w; x++) {
            const uint8_t* p = px + ((size_t)y * w + x) * 4;
            const uint8_t* r = p + 4;
            const uint8_t* d = p + (size_t)w * 4;
            double l = p[0] * 0.3 + p[1] * 0.59 + p[2] * 0.11;
            double lr = r[0] * 0.3 + r[1] * 0.59 + r[2] * 0.11;
            double ld = d[0] * 0.3 + d[1] * 0.59 + d[2] * 0.11;
            sum += (lr - l) * (lr - l) + (ld - l) * (ld - l);
            n++;
        }
    return n ? sum / (double)n : 0.0;
}

static bool dofmsaa_step(App* app, int step) {
    (void)step;
    static int stage, bad, cam, waits, shading0, shot_kind, views_seen;
    static bool dof0, camview0;
    static float focus0, fstop0;
    static double sharp[4]; // 0 capture with depth of field, 1 the monitor's capture, 2 the capture without, 3 playblast
    static char dir[512];
    static OutputSettings out0;
    static PlayblastSettings pb0;
    static int fs0, fe0;
    static double t0;
    Scene* s = &app->scene;
    VkCtx* ctx = &app->vk;
    if (stage == 0) {
        bad = 0, waits = 0, shot_kind = 0, views_seen = 0;
        sm_back_to_object(app);
        app->playing = false;
        cam = render_find_camera(s);
        if (cam < 0) {
            sm_log("dofmsaa: a cena inicial não tem câmera");
            sm_log("dofmsaa: FALHOU (1 coisa(s) fora do esperado)");
            return false;
        }
        CameraSettings* c = &s->objects[cam].cam;
        dof0 = c->use_dof, focus0 = c->focus_distance, fstop0 = c->fstop;
        shading0 = app->view.shading;
        camview0 = app->view.camera_view;
        c->use_dof = true;
        c->focus_distance = 1.0f;
        c->fstop = 0.4f;
        app->view.shading = VP_MATERIAL;
        app->view.camera_view = true;
        view3d_camera_view_reset(&app->view);
        sm_log("dofmsaa: MSAA da janela %dx, pela câmera '%s' em Material Preview, foco a 1 m com f/0.4", (int)ctx->samples,
               s->objects[cam].name);
        stage = 1;
        return true;
    }
    if (stage == 1) { // the 3D view: its blurred image, every frame once Material Preview has its pipelines
        waits++;
        if (renderer_dof_views(&app->renderer, ctx->frame_number - 1) > 0) views_seen++;
        if (waits < 60 || (renderer_matpreview_waiting(&app->renderer, &app->view) && waits < 1200)) return true;
        sm_log("dofmsaa: a vista 3D mostrou o desfoque em %d de %d quadros", views_seen, waits);
        if (views_seen < 20) bad++;
        waits = 0;
        stage = 2;
        return true;
    }
    if (stage == 2) { // a capture: 0 the MCP's (with), 1 the phone's monitor (with), 2 the MCP's (without)
        char err[256] = "";
        bool ok = shot_kind == 1 ? app_viewshot_start_camera(app, 640, -1, err, sizeof err)
                                 : app_viewshot_start(app, 640, true, err, sizeof err);
        if (!ok) {
            sm_log("dofmsaa: a captura %d não começou: %s", shot_kind, err);
            bad++;
            stage = 9;
            return true;
        }
        waits = 0;
        stage = 3;
        return true;
    }
    if (stage == 3) {
        if (renderer_dof_views(&app->renderer, ctx->frame_number - 1) > 0) views_seen++;
        uint8_t* px = NULL;
        int w = 0, h = 0;
        char err[256] = "";
        int r = app_viewshot_poll(app, &px, &w, &h, err, sizeof err);
        if (r == 0) {
            if (++waits > 600) {
                sm_log("dofmsaa: a captura %d não ficou pronta", shot_kind);
                bad++;
                stage = 9;
            }
            return true;
        }
        if (r < 0) {
            sm_log("dofmsaa: a captura %d falhou: %s", shot_kind, err);
            bad++;
            stage = 9;
            return true;
        }
        sharp[shot_kind] = dm_sharpness(px, w, h);
        static const char* names[3] = { "captura do MCP com desfoque", "monitor do celular com desfoque", "captura do MCP sem desfoque" };
        sm_log("dofmsaa: %s: %dx%d, nitidez %.3f", names[shot_kind], w, h, sharp[shot_kind]);
        const char* pngdir = getenv("TLENDER_DOFMSAA_PNG");
        if (pngdir && *pngdir) {
            char path[TL_PATH_MAX];
            snprintf(path, sizeof path, "%s/dofmsaa_%d_msaa%d.png", pngdir, shot_kind, (int)ctx->samples);
            png_write_rgba(path, px, w, h);
        }
        free(px);
        shot_kind++;
        if (shot_kind == 2) s->objects[cam].cam.use_dof = false;
        stage = shot_kind < 3 ? 2 : 4;
        return true;
    }
    if (stage == 4) { // a playblast of frames 1-2 with the depth of field (the offscreen pass at the Output's 50%)
        const char* tmp = getenv("TEMP");
        snprintf(dir, sizeof dir, "%s\\tlender_smoke_dofmsaa", tmp ? tmp : ".");
        io_make_dir(dir);
        out0 = s->render.out;
        pb0 = app->playblast;
        fs0 = s->frame_start, fe0 = s->frame_end;
        s->objects[cam].cam.use_dof = true;
        s->render.out.file_format = IMF_PNG;
        snprintf(s->render.out.filepath, sizeof s->render.out.filepath, "%s\\pb_msaa%d_####", dir, (int)ctx->samples);
        s->frame_start = 1, s->frame_end = 2;
        app->playblast.format = PB_FORMAT_IMAGES;
        app->playblast.camera = true;
        app->playblast.percent = 50;
        app->playblast.preview = false;
        app->playblast.open_after = false;
        t0 = tl_time_seconds();
        if (!app_playblast_start(app)) {
            sm_log("dofmsaa: o playblast não começou");
            bad++;
            stage = 9;
            return true;
        }
        stage = 5;
        return true;
    }
    if (stage == 5) {
        if (renderer_dof_views(&app->renderer, ctx->frame_number - 1) > 0) views_seen++;
        if (app_playblast_running(app) && tl_time_seconds() - t0 < 60.0) return true;
        char path[600], err[160];
        snprintf(path, sizeof path, "%s\\pb_msaa%d_0001.png", dir, (int)ctx->samples);
        int w = 0, h = 0;
        uint8_t* px = png_read_rgba(path, &w, &h, err, sizeof err);
        sharp[3] = px ? dm_sharpness(px, w, h) : 0.0;
        sm_log("dofmsaa: playblast com desfoque em %.1f s: %dx%d, nitidez %.3f%s%s", tl_time_seconds() - t0, w, h, sharp[3],
               px ? "" : ", sem o arquivo: ", px ? "" : err);
        if (!px) bad++;
        free(px);
        s->render.out = out0;
        app->playblast = pb0;
        s->frame_start = fs0, s->frame_end = fe0;
        stage = 6;
        return true;
    }
    if (stage == 6) {
        // the blur takes most of the edges away (the cube 9 m behind a 1 m focus at f/0.4)
        bool mcp = sharp[2] > 0.0 && sharp[0] < sharp[2] * 0.8;
        bool phone = sharp[2] > 0.0 && sharp[1] < sharp[2] * 0.8;
        bool pb = sharp[2] > 0.0 && sharp[3] > 0.0 && sharp[3] < sharp[2] * 0.8; // another size: far below anyway
        sm_log("dofmsaa: nitidez com/sem desfoque: MCP %.0f%%, celular %.0f%%, playblast %.0f%%; a vista 3D com desfoque em %d quadros",
               sharp[2] > 0 ? 100.0 * sharp[0] / sharp[2] : 0.0, sharp[2] > 0 ? 100.0 * sharp[1] / sharp[2] : 0.0,
               sharp[2] > 0 ? 100.0 * sharp[3] / sharp[2] : 0.0, views_seen);
        if (!mcp) bad++;
        if (!phone) bad++;
        if (!pb) bad++;
        stage = 9;
        return true;
    }
    CameraSettings* c = &s->objects[cam].cam;
    c->use_dof = dof0, c->focus_distance = focus0, c->fstop = fstop0;
    app->view.shading = shading0;
    app->view.camera_view = camview0;
    sm_log(bad ? "dofmsaa: FALHOU (%d coisa(s) fora do esperado)" : "dofmsaa: OK (%d coisa(s) fora do esperado)", bad);
    stage = 0;
    return false;
}

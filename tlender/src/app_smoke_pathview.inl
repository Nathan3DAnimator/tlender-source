// TLENDER_SMOKE=pathview (render wave of 2026-11-13): the Rendered view of the two path tracers in the running program,
// with the file opened (tlender_tests lights-scene writes the many-lights scene). For each engine (Ray Tracing, then
// Render X): the 3D view goes to the camera and to Rendered, waits for 64 samples (at most 6000 frames: a cold kernel compiles first), and checks that the
// image is at the view's full resolution (no Pixel Size above 1: the blur of the first round), that the samples went up
// and that no error shows; the image the view shows is saved as pathview_<engine>.png (TLENDER_SMOKE_DIR or the current
// folder). The last line says "pathview: OK" or "pathview: FALHOU".
static bool pathview_step(App* app, int step) {
    static int engine = 0, frames = 0, bad = 0, first_samples = -1;
    Scene* s = &app->scene;
    if (step == 0) {
        engine = 0;
        frames = 0;
        bad = 0;
        first_samples = -1;
        app_set_workspace(app, WS_LAYOUT);
        return true;
    }
    if (engine >= 2) {
        sm_log("pathview: %s", bad ? "FALHOU" : "OK");
        app->view.shading = VP_SOLID;
        return false;
    }
    if (frames == 0) {
        s->render.engine = engine == 0 ? RENDER_ENGINE_RT : RENDER_ENGINE_X;
        if (!app->view.camera_view) app_view_camera(app);
        app->view.shading = VP_RENDERED;
        app->preview_samples = 64;
        first_samples = -1;
        sm_log("pathview: %s na vista Renderizada", engine == 0 ? "Ray Tracing" : "Render X");
    }
    frames++;
    // the 3D area in Rendered
    ViewportRender* r = NULL;
    const View3D* v = NULL;
    for (int i = 0; i < TL_MAX_VIEW3D && !r; i++)
        if (app->area3d[i].used && app_area_view(app, i)->shading == VP_RENDERED) {
            r = &app->area3d[i].vpr;
            v = app_area_view(app, i);
        }
    int samples = r ? r->image_samples : 0;
    if (r && samples > 0 && first_samples < 0) first_samples = samples;
    bool done = frames > 30 && r && samples >= 64 && r->divider <= 1; // (the first frames: the other engine's image)
    if (!done && frames < 6000) return true; // looked at again in a few frames
    int vw = v ? (int)(v->w * v->fb_scale_x) : 0, vh = v ? (int)(v->h * v->fb_scale_y) : 0;
    bool full = r && r->cam.width == vw && r->cam.height == vh && r->w == r->cam.width && r->h == r->cam.height;
    bool ok = r && done && full && !r->error[0];
    sm_log("pathview: %s: amostra %d (a primeira vista: %d), imagem %dx%d, job %dx%d, vista %dx%d, %d quadros%s%s -> %s",
           engine == 0 ? "Ray Tracing" : "Render X", samples, first_samples, r ? r->w : 0, r ? r->h : 0,
           r ? r->cam.width : 0, r ? r->cam.height : 0, vw, vh, frames, r && r->error[0] ? ", erro: " : "",
           r ? r->error : "", ok ? "OK" : "FALHOU");
    if (!ok) bad++;
    if (r && r->rgba && r->w > 0 && r->h > 0) { // the image the view shows (its rows are w + 1 wide when padded)
        int pw = r->w < r->cam.width ? r->w + 1 : r->w;
        uint8_t* img = malloc((size_t)r->w * r->h * 4);
        if (img) {
            for (int y = 0; y < r->h; y++) memcpy(img + (size_t)y * r->w * 4, r->rgba + (size_t)y * pw * 4, (size_t)r->w * 4);
            const char* dir = getenv("TLENDER_SMOKE_DIR");
            char path[1024];
            snprintf(path, sizeof path, "%s%spathview_%s.png", dir ? dir : "", dir ? "/" : "", engine == 0 ? "rt" : "x");
            sm_log("pathview: imagem %s %s", path, png_write_rgba(path, img, r->w, r->h) ? "gravada" : "não gravada");
            free(img);
        }
    }
    engine++;
    frames = 0;
    return true;
}

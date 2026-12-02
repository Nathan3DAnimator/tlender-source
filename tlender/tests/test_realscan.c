// RealScan camera tracking import (io_realscan.c): `tlender_tests realscan <tracking.json>` imports an export of the
// RealScan PC app (its synthetic shot: `realscan-cli selftest-e2e`, or a real one) and checks that
//   - the clip, the lens (Brown) and the solved camera of every frame came in, the scene was set up (the camera with
//     keys, the clip behind it) and the reference objects exist;
//   - the SCENE camera (keys + lens) projects the bundles onto their markers through the lens: under 0.5 px on average
//     (the RealScan's own solve error is the floor), and the clip's solution agrees (track_project);
//   - the .tlend round trip keeps the tracking.
// Included by test_core.c after test_tracking.c (it uses trk_scene_alignment).
#include "io_realscan.h"

static int realscan_check(const char* json) {
    printf("importar RealScan: %s\n", json);
    static Scene s;
    scene_init_default(&s);
    char err[512] = "";
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    CHECK(realscan_is_file(json), "o arquivo é do RealScan");
    bool ok = realscan_import_file(&s, json, NULL, &rep, err, sizeof err);
    CHECK(ok, "importar: %s", err);
    if (!ok) { scene_clear(&s); return 1; }
    CHECK(s.tracking && s.tracking->clip_count == 1, "um clipe");
    MovieClip* c = &s.tracking->clips[0];
    CHECK(c->frames > 10 && c->width > 0, "o vídeo abriu (%d quadros %dx%d)", c->frames, c->width, c->height);
    CHECK(c->camera.model == LENS_BROWN && c->camera.focal_mm > 1, "lente Brown, focal %.3f mm", c->camera.focal_mm);
    CHECK(c->objects[0].cam_count >= c->frames - 1, "câmera em todos os quadros (%d de %d)", c->objects[0].cam_count, c->frames);
    int cam = c->objects[0].scene_object;
    CHECK(cam >= 0 && cam < s.object_count && s.objects[cam].type == OBJ_CAMERA, "câmera da cena");
    int bundles = 0;
    for (int i = 0; i < c->track_count; i++) bundles += (c->tracks[i].flags & TRACK_HAS_BUNDLE) != 0;
    CHECK(bundles > 30, "trackers com ponto 3D: %d", bundles);
    double md = -1, wd = -1, mu = -1;
    if (cam >= 0) trk_scene_alignment(&s, 0, cam, 1, &md, &wd, &mu);
    printf("  câmera da cena x marcadores: pela lente %.3f px (sem a lente %.2f px, pior %.1f px), %d trackers, %d objetos\n", mu, md, wd,
           bundles, s.object_count);
    CHECK(mu >= 0 && mu < 0.5, "câmera da cena pela lente %.3f px (meta < 0,5)", mu);
    // R5: with the sensor's read-out time of the shot, line by line (what the render does without Motion Blur)
    if (c->camera.rolling_s > 0.0f && cam >= 0) {
        int rn = 0;
        double ru = trk_scene_alignment_rolling(&s, 0, cam, 1, &rn);
        printf("  rolling shutter: leitura %.4f s (%.3f quadro, eixo %d): câmera da cena x marcadores %.3f px em %d marcadores (sem o rolling: %.3f px)\n",
               c->camera.rolling_s, s.render.rolling_readout, s.render.rolling_axis, ru, rn, mu);
        CHECK(fabsf(s.render.rolling_readout - c->camera.rolling_s * c->fps) < 1e-4f, "a cena recebe o tempo de leitura do clipe (%.4f quadro)",
              s.render.rolling_readout);
        CHECK(ru >= 0 && ru <= 0.25, "com o rolling shutter a câmera da cena fica a %.3f px dos marcadores (meta: 0,25 ou menos)", ru);
    } else {
        printf("  (a tomada não informa o rolling shutter)\n");
    }
    // a solução do clipe (track_project) contra os marcadores
    double se = 0;
    int n = 0;
    for (int i = 0; i < c->track_count; i++) {
        const MovieTrack* t = &c->tracks[i];
        if (!(t->flags & TRACK_HAS_BUNDLE)) continue;
        for (int k = 0; k < t->marker_count; k++) {
            const TrackMarker* m = &t->markers[k];
            if (m->flags & MARKER_DISABLED) continue;
            float qx, qy, mx, my;
            if (!track_project(c, 0, m->frame, t->bundle, &qx, &qy)) continue;
            clip_norm_to_px(c, m->pos, &mx, &my);
            se += hypot(qx - mx, qy - my), n++;
        }
    }
    printf("  solução do clipe x marcadores: %.3f px em %d marcadores\n", n ? se / n : -1.0, n);
    CHECK(n > 100 && se / n < 0.5, "solução do clipe %.3f px", n ? se / n : -1.0);
    // .tlend ida e volta
    View3D v;
    view3d_init(&v);
    const char* tmp = "realscan_import_teste.tlend";
    CHECK(scene_save_file(&s, &v, tmp, err, sizeof err), "salvar: %s", err);
    static Scene l;
    View3D v2;
    bool lok = scene_load_file(&l, &v2, tmp, err, sizeof err);
    CHECK(lok && fabsf(l.render.rolling_readout - s.render.rolling_readout) < 1e-6f && l.render.rolling_axis == s.render.rolling_axis &&
              l.tracking && l.tracking->clip_count == 1 && fabsf(l.tracking->clips[0].camera.rolling_s - c->camera.rolling_s) < 1e-7f,
          "o rolling shutter vai e volta no .tlend (%.4f quadro)", lok ? l.render.rolling_readout : -1.0f);
    CHECK(lok && l.tracking && l.tracking->clip_count == 1 && l.tracking->clips[0].objects[0].cam_count == c->objects[0].cam_count,
          "ler o .tlend de volta");
    if (lok) scene_clear(&l);
    scene_clear(&s);
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

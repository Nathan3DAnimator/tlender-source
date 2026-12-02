// Motion tracking (movieclip.h, tracking.h, track_solve.h, track_scene.h, track_recon.h, track_light.h,
// render_layers.h, the compositor's Tracking nodes), 2026-10-27:
//   - the solver on synthetic projections (known camera path): known lens, unknown focal length, radial distortion,
//     a tripod pan, a moving object; the error and the recovered path after a similarity;
//   - the trackers on synthetic frames moved by known (sub-pixel, affine) motions, the feature detection;
//   - end to end: a textured scene rendered by the Tlender's own path tracer along a known camera path, tracked
//     automatically and solved (reprojection error under 0.5 px), the scene set up, the dense reconstruction against
//     the true surfaces, orientation, stabilization, the light and look estimates, the render layer passes, the
//     Tracking Composite node and the .tlend v80 round trip.
// Included by test_core.c after test_video.c.
#include "clip_io.h"
#include "comp_nodes.h"
#include "compositor.h"
#include "retopo.h"
#include "fileio.h"
#include "mesh_attr.h"
#include "movieclip.h"
#include "render_layers.h"
#include "tasks.h"
#include "track_internal.h"
#include "track_light.h"
#include "track_recon.h"
#include "track_scene.h"
#include "track_solve.h"
#include "tracking.h"

#define TRK_DIR "tracking_test"

static uint32_t trk_rng = 0x1234567u;
static double trk_uniform(void) {
    trk_rng ^= trk_rng << 13;
    trk_rng ^= trk_rng >> 17;
    trk_rng ^= trk_rng << 5;
    return (double)trk_rng / 4294967296.0;
}
static double trk_gauss(void) {
    double u = trk_uniform() + 1e-12, v = trk_uniform();
    return sqrt(-2 * log(u)) * cos(2 * M_PI * v);
}

// A camera looking from C at target (OpenCV: rows right, down, forward), with a roll.
static void trk_look(dvec3 C, dvec3 target, double roll, double* R) {
    dvec3 f = dv3_norm(dv3_sub(target, C));
    dvec3 r = dv3_norm(dv3_cross(dv3(0, 1, 0), f));
    dvec3 d = dv3_cross(f, r);
    double c = cos(roll), s = sin(roll);
    dvec3 r2 = dv3_add(dv3_scale(r, c), dv3_scale(d, s)), d2 = dv3_sub(dv3_scale(d, c), dv3_scale(r, s));
    R[0] = r2.x, R[1] = r2.y, R[2] = r2.z, R[3] = d2.x, R[4] = d2.y, R[5] = d2.z, R[6] = f.x, R[7] = f.y, R[8] = f.z;
}

typedef struct TrkTruth {
    int frames;
    double R[200][9];
    dvec3 C[200];
} TrkTruth;

// A clip with no file whose markers are the projections of random points along a known path.
static void trk_synth(MovieClip* c, TrkTruth* T, int w, int h, int frames, double f, double k1, bool tripod, double noise,
                      int npts, int object) {
    if (object == 0) {
        clip_init(c, "synth");
        c->width = w, c->height = h, c->frames = frames;
    }
    T->frames = frames;
    for (int i = 0; i < frames; i++) {
        double u = (double)i / (frames - 1);
        if (tripod) {
            T->C[i] = dv3(0, 0, 0);
            trk_look(T->C[i], dv3(-4 + 8 * u, 0.5 * sin(u * 3), 10), 0.05 * sin(u * 5), T->R[i]);
        } else {
            T->C[i] = dv3(-1.6 + 3.2 * u, 0.25 * sin(u * 4), 0.8 * u);
            trk_look(T->C[i], dv3(0.4 * sin(u * 2), 0.3, 10), 0.03 * sin(u * 6), T->R[i]);
        }
    }
    TkIntrinsics K = { { f, w * 0.5, h * 0.5, k1, 0, 0 } };
    for (int p = 0; p < npts; p++) {
        dvec3 X = tripod ? dv3_scale(dv3_norm(dv3(trk_uniform() * 2 - 1, (trk_uniform() * 2 - 1) * 0.6, 1)), 30)
                         : dv3(-5 + 10 * trk_uniform(), -2.5 + 5 * trk_uniform(), 6 + 9 * trk_uniform());
        if (object > 0) X = dv3(-0.5 + trk_uniform(), -0.5 + trk_uniform(), 7 + trk_uniform()); // a small object
        int start = (int)(trk_uniform() * frames * 0.5), len = 18 + (int)(trk_uniform() * frames);
        float pos[2] = { 0.5f, 0.5f };
        int t = -1;
        for (int i = start; i < frames && i < start + len; i++) {
            dvec3 Xc = dv3_add(m3_mul_v(T->R[i], X), dv3_scale(m3_mul_v(T->R[i], T->C[i]), -1));
            if (object > 0) { // the object turns and moves; the camera stays (frame 0's)
                double a = 0.6 * i / frames;
                double Ro[9];
                m3_from_rotvec(dv3(0, a, 0.2 * a), Ro);
                dvec3 c0 = dv3(0, 0, 7.5);
                dvec3 Xo = dv3_add(m3_mul_v(Ro, dv3_sub(X, c0)), dv3_add(c0, dv3(0.8 * sin(a * 3), 0, 0)));
                Xc = dv3_add(m3_mul_v(T->R[0], Xo), dv3_scale(m3_mul_v(T->R[0], T->C[0]), -1));
            }
            double uu, vv;
            if (!tk_project(&K, Xc, &uu, &vv) || uu < 4 || vv < 4 || uu > w - 4 || vv > h - 4) continue;
            uu += noise * trk_gauss(), vv += noise * trk_gauss();
            pos[0] = (float)(uu / w), pos[1] = (float)(1 - vv / h);
            if (t < 0) {
                t = clip_track_add(c, object, pos, i + 1);
                continue;
            }
            TrackMarker m;
            memset(&m, 0, sizeof m);
            m.frame = i + 1;
            m.pos[0] = pos[0], m.pos[1] = pos[1];
            m.flags = MARKER_TRACKED;
            clip_track_set_marker(&c->tracks[t], &m);
        }
    }
}

// Similarity from the solved camera centers to the truth (Umeyama); the RMS of the residuals over the path's extent.
static double trk_path_error(const MovieClip* c, int object, const TrkTruth* T) {
    const TrackObject* o = &c->objects[object];
    int n = 0;
    dvec3 A[200], B[200];
    for (int i = 0; i < o->cam_count && n < 200; i++) {
        const ReconCamera* rc = &o->cams[i];
        int f = rc->frame - 1;
        if (f < 0 || f >= T->frames) continue;
        double R[9];
        for (int k = 0; k < 9; k++) R[k] = rc->R[k];
        A[n] = dv3_scale(m3t_mul_v(R, dv3(rc->t.x, rc->t.y, rc->t.z)), -1);
        B[n] = T->C[f];
        n++;
    }
    if (n < 3) return 1e9;
    dvec3 ma = dv3(0, 0, 0), mb = dv3(0, 0, 0);
    for (int i = 0; i < n; i++) ma = dv3_add(ma, A[i]), mb = dv3_add(mb, B[i]);
    ma = dv3_scale(ma, 1.0 / n), mb = dv3_scale(mb, 1.0 / n);
    double S[9] = { 0 }, va = 0;
    for (int i = 0; i < n; i++) {
        dvec3 a = dv3_sub(A[i], ma), b = dv3_sub(B[i], mb);
        double av[3] = { a.x, a.y, a.z }, bv[3] = { b.x, b.y, b.z };
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 3; k++) S[r * 3 + k] += bv[r] * av[k];
        va += dv3_dot(a, a);
    }
    double U[9], s[3], V[9], Vt[9], R[9];
    tk_svd3(S, U, s, V);
    m3_transpose(V, Vt);
    m3_mul(U, Vt, R);
    double d = m3_det(R) < 0 ? -1 : 1;
    if (d < 0) {
        for (int r = 0; r < 3; r++) U[r * 3 + 2] = -U[r * 3 + 2];
        m3_mul(U, Vt, R);
    }
    double scale = va > 0 ? (s[0] + s[1] + d * s[2]) / va : 1;
    double err = 0, ext = 0;
    for (int i = 0; i < n; i++) {
        dvec3 p = dv3_add(dv3_scale(m3_mul_v(R, dv3_sub(A[i], ma)), scale), mb);
        dvec3 e = dv3_sub(p, B[i]);
        err += dv3_dot(e, e);
        ext = fmax(ext, dv3_len(dv3_sub(B[i], B[0])));
    }
    return sqrt(err / n) / (ext > 1e-9 ? ext : 1);
}

static void test_track_solver_synthetic(void) {
    printf("tracking: solver com projeções sintéticas\n");
    static TrkTruth T;
    MovieClip c;
    SolveReport r;
    SolveSettings s;
    // 1. known lens, 0.25 px noise
    trk_rng = 1;
    trk_synth(&c, &T, 1280, 720, 80, 1000, 0, false, 0.25, 220, 0);
    c.camera.focal_mm = 1000.0f * 36.0f / 1280.0f;
    solve_settings_default(&s);
    s.refine_focal = s.refine_k1 = s.refine_k2 = false;
    double t0 = tl_time_seconds();
    bool ok = track_solve(&c, &s, NULL, &r);
    double e = trk_path_error(&c, 0, &T);
    printf("  lente conhecida: %s (%.2f s, par %d-%d)\n  trajetória: erro relativo %.5f\n", r.message,
           tl_time_seconds() - t0, r.keyframe_a, r.keyframe_b, e);
    CHECK(ok && r.error < 0.5f, "erro de reprojeção %.3f px (máx. 0,5)", r.error);
    CHECK(r.cameras >= 76, "quadros resolvidos %d de 80", r.cameras);
    CHECK(e < 0.01, "trajetória recuperada (erro relativo %.4f)", e);
    float e2 = track_solve_error(&c, 0);
    CHECK(fabsf(e2 - r.error) < 0.05f, "erro recalculado %.3f = %.3f", e2, r.error);
    clip_free(&c);
    // 2. unknown focal length (the search + refinement)
    trk_rng = 2;
    trk_synth(&c, &T, 1280, 720, 80, 1150, 0, false, 0.2, 220, 0);
    c.camera.focal_mm = 0;
    solve_settings_default(&s);
    s.refine_k1 = s.refine_k2 = false;
    t0 = tl_time_seconds();
    ok = track_solve(&c, &s, NULL, &r);
    printf("  focal desconhecida: %s; focal %.1f px (real 1150), %.2f s\n", r.message, r.focal_px, tl_time_seconds() - t0);
    CHECK(ok && r.error < 0.5f, "erro %.3f px", r.error);
    CHECK(fabsf(r.focal_px - 1150) / 1150 < 0.02f, "focal %.1f (real 1150)", r.focal_px);
    CHECK(c.camera.focal_mm > 0, "a lente foi gravada no clipe");
    clip_free(&c);
    // 3. radial distortion k1 = -0.08 refined
    trk_rng = 3;
    trk_synth(&c, &T, 1280, 720, 80, 1000, -0.08, false, 0.2, 260, 0);
    c.camera.focal_mm = 1000.0f * 36.0f / 1280.0f;
    solve_settings_default(&s);
    s.refine_k2 = false;
    ok = track_solve(&c, &s, NULL, &r);
    printf("  distorção: %s; k1 %.4f (real -0.08)\n", r.message, r.k[0]);
    CHECK(ok && r.error < 0.5f, "erro %.3f px", r.error);
    CHECK(fabsf(r.k[0] + 0.08f) < 0.01f, "k1 %.4f", r.k[0]);
    clip_free(&c);
    // 4. tripod pan
    trk_rng = 4;
    trk_synth(&c, &T, 1280, 720, 60, 900, 0, true, 0.2, 200, 0);
    c.camera.focal_mm = 900.0f * 36.0f / 1280.0f;
    solve_settings_default(&s);
    s.refine_k1 = s.refine_k2 = false;
    ok = track_solve(&c, &s, NULL, &r);
    printf("  tripé: %s (tripé %d)\n", r.message, r.tripod);
    CHECK(ok && r.tripod, "tripé detectado");
    CHECK(r.error < 0.5f, "erro %.3f px", r.error);
    // the rotations against the truth (relative to the first solved frame)
    double worst = 0;
    const TrackObject* o = &c.objects[0];
    for (int i = 1; ok && i < o->cam_count; i++) {
        int fa = o->cams[0].frame - 1, fb = o->cams[i].frame - 1;
        double Ra[9], Rb[9], Rat[9], rel[9], tra[9], trb[9], tra_t[9], trel[9], d[9], relt[9];
        for (int k = 0; k < 9; k++) Ra[k] = o->cams[0].R[k], Rb[k] = o->cams[i].R[k];
        m3_transpose(Ra, Rat);
        m3_mul(Rb, Rat, rel);
        memcpy(tra, T.R[fa], sizeof tra), memcpy(trb, T.R[fb], sizeof trb);
        m3_transpose(tra, tra_t);
        m3_mul(trb, tra_t, trel);
        m3_transpose(rel, relt);
        m3_mul(trel, relt, d);
        double cosang = (d[0] + d[4] + d[8] - 1) * 0.5;
        double ang = acos(cosang > 1 ? 1 : cosang < -1 ? -1 : cosang) * 180 / M_PI;
        worst = fmax(worst, ang);
    }
    CHECK(worst < 0.1, "rotações do tripé (pior %.4f graus)", worst);
    clip_free(&c);
    // 5. a moving object seen by a still camera (object solve)
    trk_rng = 5;
    trk_synth(&c, &T, 1280, 720, 60, 1000, 0, false, 0.0, 0, 0);
    int ob = clip_object_add(&c, "Objeto");
    trk_synth(&c, &T, 1280, 720, 60, 1000, 0, false, 0.15, 160, ob);
    c.camera.focal_mm = 1000.0f * 36.0f / 1280.0f;
    solve_settings_default(&s);
    s.object = ob;
    ok = track_solve(&c, &s, NULL, &r);
    printf("  objeto: %s\n", r.message);
    CHECK(ok && r.error < 0.5f, "objeto: erro %.3f px", r.error);
    CHECK(c.objects[ob].cam_count >= 55, "objeto: %d quadros", c.objects[ob].cam_count);
    mat4 M;
    CHECK(track_object_world(&c, ob, 10, &M), "objeto: matriz no mundo");
    clip_free(&c);
}

// Tracks of random points along the path of T (trk_synth with npts 0 made it): each starts in [s0, s1] (frame indices)
// and lives len0..len1 frames.
static void trk_add_tracks(MovieClip* c, const TrkTruth* T, double f, double noise, int npts, int s0, int s1, int len0,
                           int len1) {
    int w = c->width, h = c->height;
    TkIntrinsics K = { { f, w * 0.5, h * 0.5, 0, 0, 0 } };
    for (int p = 0; p < npts; p++) {
        dvec3 X = dv3(-5 + 10 * trk_uniform(), -2.5 + 5 * trk_uniform(), 6 + 9 * trk_uniform());
        int start = s0 + (int)(trk_uniform() * (s1 - s0 + 1)), len = len0 + (int)(trk_uniform() * (len1 - len0 + 1));
        if (start < 0) len += start, start = 0; // already alive at the first frame
        int t = -1;
        for (int i = start; i < T->frames && i < start + len; i++) {
            dvec3 Xc = dv3_add(m3_mul_v(T->R[i], X), dv3_scale(m3_mul_v(T->R[i], T->C[i]), -1));
            double uu, vv;
            if (!tk_project(&K, Xc, &uu, &vv) || uu < 4 || vv < 4 || uu > w - 4 || vv > h - 4) continue;
            uu += noise * trk_gauss(), vv += noise * trk_gauss();
            float pos[2] = { (float)(uu / w), (float)(1 - vv / h) };
            if (t < 0) {
                t = clip_track_add(c, 0, pos, i + 1);
                continue;
            }
            TrackMarker m;
            memset(&m, 0, sizeof m);
            m.frame = i + 1;
            m.pos[0] = pos[0], m.pos[1] = pos[1];
            m.flags = MARKER_TRACKED;
            clip_track_set_marker(&c->tracks[t], &m);
        }
    }
}

// The bug of the 0.10 (the camera only moved from frame 70 on, still before it, no warning): the good tracks start in
// the middle of the clip and the first frames only have short tracks that hand over to each other. The whole clip
// must be solved (the solve grows backward and forward from the keyframe pair), the scene camera must follow it from
// the first frame, and a stretch that can't be solved must be reported with its frames.
static void test_track_solver_late_start(void) {
    printf("tracking: solver com as boas trilhas começando no meio do clipe\n");
    static TrkTruth T;
    MovieClip c;
    SolveReport r;
    SolveSettings s;
    const int NF = 160;
    trk_rng = 70;
    trk_synth(&c, &T, 1280, 720, NF, 1000, 0, false, 0, 0, 0);
    trk_add_tracks(&c, &T, 1000, 0.3, 220, 68, 74, NF, NF); // the good ones: frames 69..160
    trk_add_tracks(&c, &T, 1000, 0.3, 110, -20, 72, 10, 24); // the first 70 frames: short tracks, ~16 alive
    c.camera.focal_mm = 1000.0f * 36.0f / 1280.0f;
    solve_settings_default(&s);
    s.refine_k1 = s.refine_k2 = false;
    double t0 = tl_time_seconds();
    bool ok = track_solve(&c, &s, NULL, &r);
    double e = trk_path_error(&c, 0, &T);
    int first = c.objects[0].cam_count ? c.objects[0].cams[0].frame : -1;
    printf("  %s (%.2f s, par %d-%d, primeiro quadro resolvido %d)\n  trajetória: erro relativo %.5f\n", r.message,
           tl_time_seconds() - t0, r.keyframe_a, r.keyframe_b, first, e);
    CHECK(ok && r.error < 0.6f, "erro de reprojeção %.3f px", r.error);
    CHECK(r.cameras == NF, "quadros resolvidos %d de %d (o primeiro: %d)", r.cameras, NF, first);
    CHECK(r.unsolved_count == 0, "nenhum trecho sem solução (%d)", r.unsolved_count);
    CHECK(e < 0.02, "trajetória recuperada no clipe inteiro (erro relativo %.4f)", e);
    // the scene camera moves over the first 70 frames as the solution does (keys from the first frame)
    static Scene sc;
    memset(&sc, 0, sizeof sc);
    scene_init_empty(&sc);
    sc.tracking = tracking_ensure(&sc);
    if (sc.tracking) {
        sc.tracking->clips = calloc(1, sizeof(MovieClip));
        clip_copy(&sc.tracking->clips[0], &c);
        sc.tracking->clip_count = sc.tracking->clip_cap = 1;
        sc.tracking->active_clip = 0;
        track_orient_reset(&sc.tracking->clips[0], 0);
        TrackSetupOptions o;
        track_setup_defaults(&o);
        o.background = false;
        char err[256] = "";
        int cam = track_setup_scene(&sc, 0, &o, err, sizeof err);
        CHECK(cam >= 0, "cena montada (%s)", err);
        if (cam >= 0) {
            double worst = 0;
            vec3 p1 = v3(0, 0, 0);
            for (int fr = 1; fr <= 70; fr++) {
                anim_evaluate_scene(&sc, (float)fr);
                mat4 W;
                if (!track_camera_world(&sc.tracking->clips[0], (float)fr, &W)) continue;
                vec3 p = sc.objects[cam].loc;
                worst = fmax(worst, v3_len(v3_sub(p, v3(W.m[12], W.m[13], W.m[14]))));
                if (fr == 1) p1 = p;
                if (fr == 70) printf("  câmera da cena andou %.3f entre os quadros 1 e 70\n", v3_len(v3_sub(p, p1)));
            }
            CHECK(worst < 1e-3, "a câmera da cena segue a solução do quadro 1 ao 70 (pior %.5f)", worst);
        }
    }
    scene_clear(&sc);
    clip_free(&c);
    // the first 30 frames without any track: solved from 31 on and the gap reported
    trk_rng = 71;
    trk_synth(&c, &T, 1280, 720, 120, 1000, 0, false, 0, 0, 0);
    trk_add_tracks(&c, &T, 1000, 0.25, 200, 30, 40, 120, 120);
    trk_add_tracks(&c, &T, 1000, 0.25, 3, 0, 5, 30, 30); // two or three tracks: not enough to pose a frame
    c.camera.focal_mm = 1000.0f * 36.0f / 1280.0f;
    solve_settings_default(&s);
    s.refine_k1 = s.refine_k2 = false;
    ok = track_solve(&c, &s, NULL, &r);
    printf("  com um buraco: %s\n", r.message);
    CHECK(ok && r.unsolved_count >= 1, "trecho sem solução avisado (%d)", r.unsolved_count);
    if (r.unsolved_count >= 1)
        CHECK(r.unsolved[0][0] == 1 && r.unsolved[0][1] >= 30 && r.unsolved[0][1] <= 32, "trecho %d-%d (esperado 1-31)",
              r.unsolved[0][0], r.unsolved[0][1]);
    CHECK(strstr(r.message, "1") && r.unsolved_reason[0] != 0, "o motivo no aviso: %s", r.unsolved_reason);
    clip_free(&c);
}

// Where the scene camera (its keys, lens, sensor fit and shift: what the viewport and the renders use) puts a world
// point at a scene frame, in pixels of the render (y down); false behind it.
static bool trk_scene_project(Scene* s, int cam, float scene_frame, vec3 X, float* px, float* py) {
    anim_evaluate_scene(s, scene_frame);
    scene_update_world(s);
    const Object* o = &s->objects[cam];
    mat4 M = object_matrix(o), V;
    mat4_inverse(M, &V);
    vec3 q = mat4_mul_point(V, X);
    if (q.z > -1e-6f) return false;
    int w = s->render.res_x, h = s->render.res_y;
    CameraView cv;
    camera_view_params(&o->cam, o->cam_lens_mm, w, h, &cv);
    float tx = q.x / -q.z, ty = q.y / -q.z;
    float sx = (tx - cv.off_x) / cv.half_w, sy = (ty - cv.off_y) / cv.half_h;
    *px = (sx + 1) * 0.5f * w, *py = (1 - sy) * 0.5f * h;
    return true;
}

// The scene camera against the footage: the mean and worst distance (pixels) between the bundles it projects and
// the markers on the plate (a pinhole over the distorted footage), and with the lens applied to the projection.
static void trk_scene_alignment(Scene* s, int ci, int cam, int frame_step, double* mean_d, double* worst_d,
                                double* mean_u) {
    MovieClip* c = &s->tracking->clips[ci];
    double sd = 0, su = 0, wd = 0;
    int n = 0;
    float f = clip_focal_px(c), cx, cy;
    clip_principal(c, &cx, &cy);
    for (int cf = 1; cf <= c->frames; cf += frame_step) {
        if (!clip_object_camera(&c->objects[0], cf)) continue; // the frames left out are reported apart
        int sf = clip_clip_to_scene_frame(c, cf);
        for (int i = 0; i < c->track_count; i++) {
            const MovieTrack* t = &c->tracks[i];
            if (t->object != 0 || !(t->flags & TRACK_HAS_BUNDLE)) continue;
            const TrackMarker* m = clip_track_marker_c(t, cf);
            if (!m || (m->flags & MARKER_DISABLED)) continue;
            float px, py;
            if (!trk_scene_project(s, cam, sf, track_bundle_world(c, t, (float)cf), &px, &py)) continue;
            float mx, my, xn, yn;
            clip_norm_to_px(c, m->pos, &mx, &my);
            // the pinhole projection through the lens (forward: no iteration) against the marker
            clip_distort(&c->camera, f, cx, cy, (px - cx) / f, (py - cy) / f, &xn, &yn);
            double d = hypot(px - mx, py - my), du = hypot(xn - mx, yn - my);
            float qx, qy; // the solve's own outliers (a bundle it reprojects far from its marker) are not the camera's
            if (!track_project(c, 0, cf, t->bundle, &qx, &qy) || hypot(qx - mx, qy - my) > 5.0) continue;
            sd += d, su += du, n++;
            if (d > wd) wd = d;
        }
    }
    *mean_d = n ? sd / n : -1, *mean_u = n ? su / n : -1, *worst_d = wd;
}

// The same with the footage's rolling shutter (R5): each bundle projected by the scene camera at the moment the sensor
// read the line its marker is on (RenderSettings.rolling_readout frames around the frame, from rolling_axis), through
// the lens. What the render shows with the rolling shutter of the shot (render_motion.c), line by line.
static double trk_scene_alignment_rolling(Scene* s, int ci, int cam, int frame_step, int* count) {
    MovieClip* c = &s->tracking->clips[ci];
    double su = 0;
    int n = 0;
    float f = clip_focal_px(c), cx, cy;
    clip_principal(c, &cx, &cy);
    float readout = s->render.rolling_readout;
    int ax = s->render.rolling_axis;
    for (int cf = 1; cf <= c->frames; cf += frame_step) {
        if (!clip_object_camera(&c->objects[0], cf)) continue;
        int sf = clip_clip_to_scene_frame(c, cf);
        for (int i = 0; i < c->track_count; i++) {
            const MovieTrack* t = &c->tracks[i];
            if (t->object != 0 || !(t->flags & TRACK_HAS_BUNDLE)) continue;
            const TrackMarker* m = clip_track_marker_c(t, cf);
            if (!m || (m->flags & MARKER_DISABLED)) continue;
            float mx, my, px, py, xn, yn;
            clip_norm_to_px(c, m->pos, &mx, &my);
            // the sensor line of the marker, 0 at the first one read, 1 at the last
            float line = ax == ROLL_ROWS_TOP ? my / (float)c->height : ax == ROLL_ROWS_BOTTOM ? 1.0f - my / (float)c->height
                         : ax == ROLL_COLS_LEFT ? mx / (float)c->width : 1.0f - mx / (float)c->width;
            float when = (float)sf + (line - 0.5f) * readout;
            if (!trk_scene_project(s, cam, when, track_bundle_world(c, t, (float)cf), &px, &py)) continue;
            clip_distort(&c->camera, f, cx, cy, (px - cx) / f, (py - cy) / f, &xn, &yn);
            float qx, qy;
            if (!track_project(c, 0, cf, t->bundle, &qx, &qy) || hypot(qx - mx, qy - my) > 5.0) continue;
            su += hypot(xn - mx, yn - my), n++;
        }
    }
    if (count) *count = n;
    return n ? su / n : -1.0;
}

// A walk down a street between two walls (world Z up, the walk along +Y), a portrait phone clip whose camera starts
// looking a little down and tilts up to the buildings (the shape of the user's clip of the 0.10 bugs). R rows are the
// OpenCV camera axes (right, down, forward) in the world.
typedef struct TrkWalk {
    int frames, w, h;
    double f, k1;
    double R[200][9];
    dvec3 C[200];
    double pitch[200];
} TrkWalk;

static void trk_walk_make(TrkWalk* T, int frames, int w, int h, double f, double k1) {
    T->frames = frames, T->w = w, T->h = h, T->f = f, T->k1 = k1;
    for (int i = 0; i < frames; i++) {
        double u = (double)i / (frames - 1);
        double p = (-15.0 + 65.0 * u * u) * M_PI / 180.0, roll = 1.0 * M_PI / 180.0 * sin(u * 5), yaw = 0.05 * sin(u * 3);
        T->pitch[i] = p;
        T->C[i] = dv3(0.15 * sin(u * 4), 2.0 + 14.0 * u, 1.6 + 0.03 * sin(u * 20));
        dvec3 fw = dv3(sin(yaw) * cos(p), cos(yaw) * cos(p), sin(p));
        dvec3 rt = dv3(cos(yaw), -sin(yaw), 0);
        dvec3 dn = dv3_cross(fw, rt);
        // the roll about the forward axis
        dvec3 rt2 = dv3_add(dv3_scale(rt, cos(roll)), dv3_scale(dn, sin(roll)));
        dvec3 dn2 = dv3_sub(dv3_scale(dn, cos(roll)), dv3_scale(rt, sin(roll)));
        double* R = T->R[i];
        R[0] = rt2.x, R[1] = rt2.y, R[2] = rt2.z, R[3] = dn2.x, R[4] = dn2.y, R[5] = dn2.z, R[6] = fw.x, R[7] = fw.y, R[8] = fw.z;
    }
}

// Points on the walls (x = +-2.6, up to 12 m), a few on the floor; tracks of 15 to 60 frames; markers through the lens.
static void trk_walk_tracks(MovieClip* c, const TrkWalk* T, int npts, double noise) {
    clip_init(c, "rua");
    c->width = T->w, c->height = T->h, c->frames = T->frames;
    TkIntrinsics K = { { T->f, T->w * 0.5, T->h * 0.5, T->k1, 0, 0 } };
    for (int p = 0; p < npts; p++) {
        double r = trk_uniform();
        dvec3 X = r < 0.12 ? dv3(-2.4 + 4.8 * trk_uniform(), 3 + 40 * trk_uniform(), 0)
                           : dv3(r < 0.56 ? -2.6 : 2.6, 3 + 40 * trk_uniform(), 0.3 + 11.7 * trk_uniform());
        int start = (int)(trk_uniform() * T->frames) - 10, len = 15 + (int)(trk_uniform() * 45);
        if (start < 0) len += start, start = 0;
        int t = -1;
        for (int i = start; i < T->frames && i < start + len; i++) {
            dvec3 Xc = m3_mul_v(T->R[i], dv3_sub(X, T->C[i]));
            double uu, vv;
            if (!tk_project(&K, Xc, &uu, &vv) || uu < 4 || vv < 4 || uu > T->w - 4 || vv > T->h - 4) continue;
            uu += noise * trk_gauss(), vv += noise * trk_gauss();
            float pos[2] = { (float)(uu / T->w), (float)(1 - vv / T->h) };
            if (t < 0) {
                t = clip_track_add(c, 0, pos, i + 1);
                continue;
            }
            TrackMarker m;
            memset(&m, 0, sizeof m);
            m.frame = i + 1;
            m.pos[0] = pos[0], m.pos[1] = pos[1];
            m.flags = MARKER_TRACKED;
            clip_track_set_marker(&c->tracks[t], &m);
        }
    }
}

// The 0.10 bugs of the user's clip: (3) the scene set up looking down instead of ahead; (1) the solved points and
// geometry not lining up with the footage the camera shows (the background shown with the lens distortion the CG
// doesn't have, the frames, the sensor fit of a portrait clip); (2) the background of the Rendered view: shown from
// the footage itself, 1:1 (the remap is exact without distortion).
static void test_track_camera_match(void) {
    printf("tracking: orientação da cena e câmera × filmagem (rua em retrato)\n");
    static TrkWalk T;
    trk_rng = 90;
    trk_walk_make(&T, 120, 720, 1280, 900, -0.06);
    MovieClip c;
    trk_walk_tracks(&c, &T, 420, 0.25);
    c.camera.focal_mm = (float)(T.f * 36.0 / T.w);
    SolveSettings ss;
    solve_settings_default(&ss);
    ss.refine_focal = false;
    ss.refine_k2 = false;
    SolveReport r;
    bool ok = track_solve(&c, &ss, NULL, &r);
    printf("  %s; k1 %.4f (real %.2f)\n", r.message, c.camera.k[0], T.k1);
    CHECK(ok && r.cameras == T.frames, "solução do clipe inteiro (%d de %d)", r.cameras, T.frames);
    // 3. the orientation: Z up, the first camera ahead (+Y) at its true pitch and roll, the floor at z 0
    bool floor = track_orient_auto(&c, 1.6f);
    mat4 W0;
    track_camera_world(&c, (float)c.objects[0].cams[0].frame, &W0);
    vec3 fw = v3(-W0.m[8], -W0.m[9], -W0.m[10]), rt = v3(W0.m[0], W0.m[1], W0.m[2]);
    double pitch = asin(fw.z) * 180 / M_PI, roll = asin(rt.z) * 180 / M_PI, yaw = atan2(fw.x, fw.y) * 180 / M_PI;
    printf("  orientação: chão %s, primeira câmera a %.2f m, inclinação %.1f° (real %.1f°), rolagem %.1f°, rumo %.1f°\n",
           floor ? "achado" : "não achado", W0.m[14], pitch, T.pitch[0] * 180 / M_PI, roll, yaw);
    CHECK(fabs(pitch - T.pitch[0] * 180 / M_PI) < 3.0, "a primeira câmera olha à frente na inclinação real (%.1f°)", pitch);
    CHECK(fabs(roll) < 3.0, "sem rolagem (%.1f°)", roll);
    CHECK(fabs(yaw) < 5.0, "olhando para +Y (%.1f°)", yaw);
    CHECK(fabsf(W0.m[14] - 1.6f) < 0.25f, "a câmera a 1,6 m do chão (%.2f)", W0.m[14]);
    (void)floor;
    int nfl = 0, okfl = 0;
    for (int i = 0; i < c.track_count; i++) {
        if (!(c.tracks[i].flags & TRACK_HAS_BUNDLE)) continue;
        vec3 p = track_bundle_world(&c, &c.tracks[i], 1);
        if (fabsf(p.x) < 2.0f && p.z < 0.5f) nfl++, okfl += fabsf(p.z) < 0.08f; // the floor's points
    }
    CHECK(nfl > 5 && okfl > nfl * 8 / 10, "pontos do chão em z 0: %d de %d", okfl, nfl);
    // 1. the scene camera against the footage: keys from a clip that starts at scene frame 11, a portrait frame
    static Scene sc;
    memset(&sc, 0, sizeof sc);
    scene_init_empty(&sc);
    sc.tracking = tracking_ensure(&sc);
    sc.tracking->clips = calloc(1, sizeof(MovieClip));
    clip_copy(&sc.tracking->clips[0], &c);
    sc.tracking->clip_count = sc.tracking->clip_cap = 1;
    sc.tracking->active_clip = 0;
    MovieClip* sclip = &sc.tracking->clips[0];
    sclip->frame_start = 11;
    snprintf(sclip->path, sizeof sclip->path, "%s", "rua.mov"); // no file: the background's settings only
    TrackSetupOptions so;
    track_setup_defaults(&so);
    char err[256] = "";
    int cam = track_setup_scene(&sc, 0, &so, err, sizeof err);
    CHECK(cam >= 0 && sc.frame_start == 11 && sc.frame_end == 130, "cena montada nos quadros 11-130 (%s)", err);
    if (cam >= 0) {
        double md, wd, mu;
        trk_scene_alignment(&sc, 0, cam, 7, &md, &wd, &mu);
        printf("  câmera da cena × marcadores: %.2f px pela lente (o pinhole sobre a filmagem distorcida: %.2f px)\n", mu,
               md);
        CHECK(mu < 0.6, "a câmera da cena com a lente projeta os pontos nos marcadores (%.2f px)", mu);
        const RefImage* ref = &sc.objects[cam].ref[0];
        CHECK((ref->flags & (REF_UNDISTORT | REF_RENDERED)) == (REF_UNDISTORT | REF_RENDERED) && ref->alpha == 1.0f &&
                  sc.objects[cam].show_ref_images && scene_ref_active(&sc.objects[cam], 0),
              "o fundo da câmera: sem distorção e no renderizado");
        bool frames_ok = true;
        for (int sf = 11; sf <= 130; sf += 17) {
            ImageUser u = ref->user;
            u.frames = 120; // the movie's frames (no file here)
            frames_ok &= image_user_frame(&u, sf) == clip_scene_to_clip_frame(sclip, sf);
        }
        CHECK(frames_ok, "o fundo mostra o quadro do clipe que a câmera resolve em cada quadro da cena");
        RefLens lens;
        CHECK(scene_ref_lens(&sc, &sc.objects[cam], 0, &lens) && fabsf(lens.cam.k[0] - sclip->camera.k[0]) < 1e-6f,
              "o fundo usa a lente do clipe");
        // the footage of frame 40: a dot (Gaussian, 1.2 px) at each marker, through the lens; undistorted, the dots
        // must sit where the scene camera projects the bundles
        int W = T.w, H = T.h, cf = 40;
        uint32_t* plate = calloc((size_t)W * H, sizeof(uint32_t));
        uint32_t* und = calloc((size_t)W * H, sizeof(uint32_t));
        float* acc = calloc((size_t)W * H, sizeof(float));
        int ndots = 0;
        for (int i = 0; acc && i < sclip->track_count; i++) {
            const MovieTrack* t = &sclip->tracks[i];
            const TrackMarker* m = clip_track_marker_c(t, cf);
            if (!m || !(t->flags & TRACK_HAS_BUNDLE)) continue;
            float mx, my;
            clip_norm_to_px(sclip, m->pos, &mx, &my);
            for (int y = (int)my - 5; y <= (int)my + 5; y++)
                for (int x = (int)mx - 5; x <= (int)mx + 5; x++) {
                    if (x < 0 || y < 0 || x >= W || y >= H) continue;
                    float d2 = (x + 0.5f - mx) * (x + 0.5f - mx) + (y + 0.5f - my) * (y + 0.5f - my);
                    acc[(size_t)(H - 1 - y) * W + x] += expf(-d2 / (2 * 1.2f * 1.2f)); // texels bottom row first
                }
            ndots++;
        }
        for (size_t p = 0; plate && acc && p < (size_t)W * H; p++) {
            int v = (int)(fminf(1.0f, acc[p]) * 255.0f + 0.5f);
            plate[p] = 0xFF000000u | (uint32_t)v | (uint32_t)v << 8 | (uint32_t)v << 16;
        }
        if (plate && und) refimage_undistort(plate, W, H, &lens, und);
        double se = 0;
        int ne = 0;
        for (int i = 0; und && i < sclip->track_count; i++) {
            const MovieTrack* t = &sclip->tracks[i];
            const TrackMarker* m = clip_track_marker_c(t, cf);
            if (!m || !(t->flags & TRACK_HAS_BUNDLE)) continue;
            float px, py;
            if (!trk_scene_project(&sc, cam, clip_clip_to_scene_frame(sclip, cf), track_bundle_world(sclip, t, (float)cf),
                                   &px, &py))
                continue;
            double sw = 0, sx = 0, sy = 0;
            for (int y = (int)py - 4; y <= (int)py + 4; y++)
                for (int x = (int)px - 4; x <= (int)px + 4; x++) {
                    if (x < 0 || y < 0 || x >= W || y >= H) continue;
                    double v = (double)(und[(size_t)(H - 1 - y) * W + x] & 255);
                    sw += v, sx += v * (x + 0.5), sy += v * (y + 0.5);
                }
            if (sw < 100) continue; // a dot cut by the frame
            se += hypot(sx / sw - px, sy / sw - py), ne++;
        }
        printf("  fundo sem distorção × pontos projetados: %.2f px em %d pontos\n", ne ? se / ne : -1.0, ne);
        CHECK(ne > ndots / 2 && se / ne < 0.7, "o fundo sem distorção bate com a câmera da cena (%.2f px)",
              ne ? se / ne : -1.0);
        // 2. no distortion: the remap is the footage itself, texel for texel (no filter: sharp, 1:1)
        RefLens flat = lens;
        memset(flat.cam.k, 0, sizeof flat.cam.k);
        flat.cam.model = LENS_POLYNOMIAL;
        flat.cx = W * 0.5f, flat.cy = H * 0.5f;
        for (size_t p = 0; plate && p < (size_t)W * H; p++) plate[p] = (uint32_t)(p * 2654435761u) | 0xFF000000u;
        if (plate && und) refimage_undistort(plate, W, H, &flat, und);
        CHECK(plate && und && memcmp(plate, und, sizeof(uint32_t) * (size_t)W * H) == 0,
              "sem distorção o fundo é a filmagem pixel a pixel");
        free(plate), free(und), free(acc);
    }
    scene_clear(&sc);
    clip_free(&c);
}

// --- Trackers on synthetic frames -------------------------------------------------------------------------------------

// A smooth, rich texture (value noise octaves) sampled at continuous coordinates.
static float trk_tex(double x, double y) {
    double v = 0, a = 0.5, fq = 1.0 / 24.0;
    for (int o = 0; o < 4; o++) {
        double X = x * fq, Y = y * fq;
        int ix = (int)floor(X), iy = (int)floor(Y);
        double fx = X - ix, fy = Y - iy;
        fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy);
        double c[4];
        for (int k = 0; k < 4; k++) {
            uint32_t hsh = (uint32_t)(ix + (k & 1)) * 73856093u ^ (uint32_t)(iy + (k >> 1)) * 19349663u ^ (uint32_t)o * 83492791u;
            hsh ^= hsh >> 13;
            hsh *= 0x5bd1e995u;
            hsh ^= hsh >> 15;
            c[k] = (hsh & 0xffff) / 65535.0;
        }
        v += a * ((c[0] * (1 - fx) + c[1] * fx) * (1 - fy) + (c[2] * (1 - fx) + c[3] * fx) * fy);
        a *= 0.5, fq *= 2;
    }
    return (float)v;
}

// Frames of the texture moved by an affine map per frame: x_frame = A_i * x_tex + t_i (pixels, y down).
static void trk_affine(int i, double* A, double* t) {
    double ang = 0.004 * i, s = 1 + 0.003 * i;
    A[0] = s * cos(ang), A[1] = -s * sin(ang), A[2] = s * sin(ang), A[3] = s * cos(ang);
    t[0] = 1.37 * i + 0.3 * sin(i * 0.7), t[1] = -0.83 * i + 0.25 * cos(i * 0.5);
}

static bool trk_write_frames(const char* dir, int w, int h, int frames) {
    io_make_dir(dir);
    uint8_t* px = malloc((size_t)w * h * 4);
    if (!px) return false;
    for (int i = 0; i < frames; i++) {
        double A[4], t[2], det, Ai[4];
        trk_affine(i, A, t);
        det = A[0] * A[3] - A[1] * A[2];
        Ai[0] = A[3] / det, Ai[1] = -A[1] / det, Ai[2] = -A[2] / det, Ai[3] = A[0] / det;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                // 2x2 supersampled: the texture point of each sample
                float acc = 0;
                for (int s = 0; s < 4; s++) {
                    double fx = x + 0.25 + 0.5 * (s & 1) - t[0], fy = y + 0.25 + 0.5 * (s >> 1) - t[1];
                    acc += trk_tex(Ai[0] * fx + Ai[1] * fy, Ai[2] * fx + Ai[3] * fy);
                }
                uint8_t v = (uint8_t)fminf(255.0f, acc * 0.25f * 255.0f);
                uint8_t* p = px + ((size_t)y * w + x) * 4;
                p[0] = p[1] = p[2] = v, p[3] = 255;
            }
        char path[512];
        snprintf(path, sizeof path, "%s/frame_%04d.png", dir, i + 1);
        if (!png_write_rgba(path, px, w, h)) {
            free(px);
            return false;
        }
    }
    free(px);
    return true;
}

static void test_track_klt(void) {
    printf("tracking: trackers em quadros sintéticos (afim conhecido)\n");
    const int W = 480, H = 320, F = 24;
    char dir[256];
    snprintf(dir, sizeof dir, "%s/klt", TRK_DIR);
    io_make_dir(TRK_DIR);
    CHECK(trk_write_frames(dir, W, H, F), "quadros gravados");
    Scene s;
    scene_init_empty(&s);
    char path[512], err[256] = "";
    snprintf(path, sizeof path, "%s/frame_0001.png", dir);
    int ci = clip_open(&s, path, err, sizeof err);
    CHECK(ci >= 0, "abrir a sequência: %s", err);
    if (ci < 0) {
        scene_clear(&s);
        return;
    }
    MovieClip* c = &s.tracking->clips[ci];
    CHECK(c->width == W && c->height == H && c->frames == F, "tamanho %dx%d, %d quadros", c->width, c->height, c->frames);
    // detection
    float xy[400];
    int n = track_detect_corners(c, 1, 30, 30, 40, 0.02f, NULL, 0, xy);
    CHECK(n >= 20, "cantos detectados: %d", n);
    double mind = 1e9;
    for (int a = 0; a < n; a++)
        for (int b = a + 1; b < n; b++) mind = fmin(mind, hypot(xy[a * 2] - xy[b * 2], xy[a * 2 + 1] - xy[b * 2 + 1]));
    CHECK(mind >= 29.9, "distância mínima entre cantos %.1f", mind);
    // a tracker per corner for two models
    for (int model = 0; model < 2; model++) {
        int first = c->track_count;
        for (int k = 0; k < n && k < 20; k++) {
            float pos[2];
            clip_px_to_norm(c, xy[k * 2], xy[k * 2 + 1], pos);
            int t = clip_track_add(c, 0, pos, 1);
            c->tracks[t].motion = model == 0 ? TRACK_MOTION_LOC : TRACK_MOTION_AFFINE;
            c->tracks[t].pattern_px = 25;
            c->tracks[t].search_px = 61;
            clip_marker_square_corners(c, &c->tracks[t].markers[0], 25);
        }
        int idx[64], ni = 0;
        for (int t = first; t < c->track_count; t++) idx[ni++] = t;
        TrackRunStats st;
        double t0 = tl_time_seconds();
        int frames = track_run(c, idx, ni, 1, 1, 0, NULL, &st);
        double dt = tl_time_seconds() - t0;
        // the true positions: frame i maps texture point A0^-1 (x0 - t0) to A_i * . + t_i
        double worst = 0, sum = 0;
        int cnt = 0;
        for (int k = 0; k < ni; k++) {
            const MovieTrack* tr = &c->tracks[idx[k]];
            float x0, y0;
            clip_norm_to_px(c, tr->markers[0].pos, &x0, &y0);
            double A0[4], t0v[2];
            trk_affine(0, A0, t0v);
            double d0 = A0[0] * A0[3] - A0[1] * A0[2];
            double qx = (A0[3] * (x0 - t0v[0]) - A0[1] * (y0 - t0v[1])) / d0;
            double qy = (-A0[2] * (x0 - t0v[0]) + A0[0] * (y0 - t0v[1])) / d0;
            for (int m = 1; m < tr->marker_count; m++) {
                const TrackMarker* mk = &tr->markers[m];
                if (mk->flags & MARKER_DISABLED) continue;
                double A[4], tv[2];
                trk_affine(mk->frame - 1, A, tv);
                double ex = A[0] * qx + A[1] * qy + tv[0], ey = A[2] * qx + A[3] * qy + tv[1];
                float px, py;
                clip_norm_to_px(c, mk->pos, &px, &py);
                double e = hypot(px - ex, py - ey);
                worst = fmax(worst, e), sum += e, cnt++;
            }
        }
        printf("  %s: %d quadros, %d marcadores, %d perdidos, %.3f s; erro médio %.4f px, pior %.4f px\n",
               model == 0 ? "Loc" : "Afim", frames, st.tracked, st.lost, dt, cnt ? sum / cnt : 0, worst);
        // Loc only translates the pattern: the frames rotate and scale a little, so it is a few tenths of a pixel off
        CHECK(cnt > ni * (F - 1) * 7 / 10, "%s: marcadores rastreados %d", model == 0 ? "Loc" : "Afim", cnt);
        CHECK(cnt && sum / cnt < (model == 0 ? 0.35 : 0.05), "%s: erro médio %.4f px", model == 0 ? "Loc" : "Afim",
              cnt ? sum / cnt : 0);
    }
    scene_clear(&s);
}

// --- End to end: a scene rendered by the Tlender --------------------------------------------------------------------

static int trk_noise_material(Scene* s, const char* name, float scale, float tint) {
    int mi = scene_add_material(s, name);
    NodeTree* t = s->materials[mi].tree;
    int out = nodetree_output_node(t);
    int nz = nodetree_add_node(t, NODE_TEX_VORONOI, -400, 0); // cells: strong luminance contrast, corners at the centers
    int em = nodetree_add_node(t, NODE_EMISSION, -150, 0);
    t->nodes[nz].in[1][0] = scale;
    nodetree_link(t, nz, 0, em, 0);
    t->nodes[em].in[1][0] = tint;
    nodetree_link(t, em, 0, out, 0);
    return mi;
}

static int trk_prim(Scene* s, int type, vec3 at, vec3 scale, int mat) {
    int oi = scene_add_primitive(s, (PrimitiveType)type, at);
    Object* o = &s->objects[oi];
    o->scale = scale;
    o->mat_slots[0] = mat;
    o->slot_count = 1;
    return oi;
}

typedef struct TrkScene {
    Scene s;
    int cam;
    mat4 cam_world[64];
    int frames;
} TrkScene;

// The ground, boxes, a cylinder and a sphere with emissive noise; a camera dollying and panning around them.
static void trk_build_scene(TrkScene* T, int frames, int w, int h) {
    Scene* s = &T->s;
    scene_init_empty(s);
    s->render.world_color[0] = s->render.world_color[1] = s->render.world_color[2] = 0.0f;
    s->render.res_x = w, s->render.res_y = h, s->render.res_percent = 100;
    s->render.view_transform = VIEW_STANDARD;
    s->render.denoise = 0;
    int mg = trk_noise_material(s, "Chao", 40, 1.0f);
    int mb = trk_noise_material(s, "Caixa", 7, 1.2f);
    int mc = trk_noise_material(s, "Cilindro", 9, 1.1f);
    trk_prim(s, PRIM_PLANE, v3(0, 4, 0), v3(9, 9, 1), mg);
    trk_prim(s, PRIM_CUBE, v3(-1.6f, 4.5f, 0.6f), v3(0.6f, 0.6f, 0.6f), mb);
    trk_prim(s, PRIM_CUBE, v3(1.5f, 6.5f, 1.0f), v3(0.7f, 0.5f, 1.0f), mb);
    trk_prim(s, PRIM_CYLINDER, v3(0.3f, 8.0f, 1.0f), v3(0.6f, 0.6f, 1.0f), mc);
    trk_prim(s, PRIM_UV_SPHERE, v3(-0.4f, 3.0f, 0.4f), v3(0.4f, 0.4f, 0.4f), mc);
    trk_prim(s, PRIM_CUBE, v3(2.8f, 3.5f, 0.35f), v3(0.35f, 0.35f, 0.35f), mb);
    T->cam = scene_add_camera(s, v3(0, 0, 0), v3(0, 0, 0));
    s->objects[T->cam].cam_lens_mm = 30.0f;
    s->objects[T->cam].cam.sensor_w = 36.0f;
    s->objects[T->cam].cam.sensor_fit = CAM_FIT_HORIZONTAL;
    s->active = T->cam;
    T->frames = frames;
    for (int i = 0; i < frames; i++) {
        float u = (float)i / (float)(frames - 1);
        vec3 eye = v3(-2.2f + 3.6f * u, -1.8f + 0.6f * u, 1.7f + 0.15f * sinf(u * 3.0f));
        vec3 target = v3(0.4f * sinf(u * 2.0f), 5.5f, 0.6f);
        mat4 view = mat4_look_at(eye, target, v3(0, 0, 1));
        mat4 world;
        mat4_inverse(view, &world);
        T->cam_world[i] = world;
    }
}

static void trk_set_camera(TrkScene* T, int i) {
    Object* o = &T->s.objects[T->cam];
    vec3 loc, scale;
    mat4 rot;
    mat4_decompose(T->cam_world[i], &loc, &rot, &scale);
    o->loc = loc;
    o->rot = mat4_to_euler_xyz(rot);
    o->scale = v3(1, 1, 1);
    scene_update_world(&T->s);
}

static bool trk_render_frames(TrkScene* T, const char* dir, int spp) {
    io_make_dir(dir);
    int w = T->s.render.res_x, h = T->s.render.res_y;
    float* rgb = malloc(sizeof(float) * 3 * (size_t)w * h);
    uint8_t* px = malloc((size_t)w * h * 4);
    bool ok = rgb && px;
    // TLENDER_TRACK_REUSE=1: the frames of an earlier run (debugging); and the ones this run already rendered (the
    // reconstruction test and the end to end test share them)
    static char done_dir[256];
    if (getenv("TLENDER_TRACK_REUSE") || strcmp(done_dir, dir) == 0) {
        char last[512];
        snprintf(last, sizeof last, "%s/shot_%04d.png", dir, T->frames);
        FILE* f = fopen(last, "rb");
        if (f) {
            fclose(f);
            free(rgb), free(px);
            for (int i = 0; i < T->frames; i++) trk_set_camera(T, i);
            return true;
        }
    }
    for (int i = 0; ok && i < T->frames; i++) {
        trk_set_camera(T, i);
        char err[256] = "";
        bool done = false;
        if (g_gpu_ok) {
            GpuRenderJob* job = gpu_render_start_ex(&g_gpu, &T->s, NULL, spp, err, sizeof err);
            if (job) {
                gpu_render_wait(job);
                gpu_render_read(job, rgb, NULL, NULL);
                gpu_render_free(job);
                done = true;
            }
        }
        if (!done) {
            RenderJob* job = render_start_ex(&T->s, NULL, spp, 0, err, sizeof err);
            if (!job) {
                ok = false;
                break;
            }
            RenderStatus st;
            wait_render(job, &st);
            render_read(job, rgb, NULL, NULL);
            render_free(job);
        }
        for (size_t p = 0; p < (size_t)w * h; p++)
            for (int k = 0; k < 3; k++) {
                float v = rgb[p * 3 + k];
                v = v <= 0.0031308f ? 12.92f * v : 1.055f * powf(fmaxf(v, 0.0f), 1 / 2.4f) - 0.055f;
                px[p * 4 + k] = (uint8_t)fminf(255.0f, fmaxf(0.0f, v * 255.0f + 0.5f));
                px[p * 4 + 3] = 255;
            }
        char path[512];
        snprintf(path, sizeof path, "%s/shot_%04d.png", dir, i + 1);
        ok = png_write_rgba(path, px, w, h);
    }
    free(rgb), free(px);
    if (ok) snprintf(done_dir, sizeof done_dir, "%s", dir);
    return ok;
}

// The reconstruction on a worker thread, as the app runs it (app_tracking.c): bound to its task for the progress and
// the cancel.
typedef struct TrkBgRecon {
    MovieClip clip;
    ReconSettings rs;
    Mesh mesh;
    ReconReport rr;
    int task;
    bool ok;
    volatile int32_t done;
} TrkBgRecon;

static int trk_bg_recon_main(void* arg) {
    TrkBgRecon* j = arg;
    task_worker_bind(j->task);
    j->ok = track_reconstruct(&j->clip, &j->rs, &j->mesh, NULL, &j->rr);
    task_worker_bind(0);
    tl_atomic_store(&j->done, 1);
    return 0;
}

// The dense reconstruction alone against known geometry: the scene of the end to end test rendered along its path,
// the true cameras as the solution (no tracking error), bundles from the true surfaces for the depth ranges. Accuracy
// (the mesh's vertices near the true surfaces) and coverage (the true surfaces the cameras see, near the mesh).
static void test_track_recon_quality(void) {
    printf("tracking: reconstrução densa contra a geometria verdadeira\n");
    const int F = 40, W = 480, H = 270;
    static TrkScene T;
    trk_build_scene(&T, F, W, H);
    char dir[256];
    snprintf(dir, sizeof dir, "%s/shot", TRK_DIR);
    io_make_dir(TRK_DIR);
    bool rendered = trk_render_frames(&T, dir, 16);
    CHECK(rendered, "quadros renderizados");
    if (!rendered) {
        scene_clear(&T.s);
        return;
    }
    // the true surfaces (before the clip adds anything)
    Scene* s = &T.s;
    const Mesh** ms = malloc(sizeof *ms * (size_t)s->object_count);
    mat4* ws = malloc(sizeof *ws * (size_t)s->object_count);
    int nm = 0;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_MESH) ms[nm] = object_eval_mesh(s, &s->objects[i]), ws[nm++] = object_matrix(&s->objects[i]);
    RetopoSurface truth;
    memset(&truth, 0, sizeof truth);
    bool built = retopo_surface_build_many(&truth, ms, ws, nm);
    CHECK(built, "superfícies verdadeiras");
    char path[512], err[256] = "";
    snprintf(path, sizeof path, "%s/shot_0001.png", dir);
    int ci = clip_open(s, path, err, sizeof err);
    CHECK(ci >= 0, "clipe: %s", err);
    if (ci < 0 || !built) {
        retopo_surface_free(&truth);
        free(ms), free(ws);
        scene_clear(s);
        return;
    }
    MovieClip* c = &s->tracking->clips[ci];
    c->camera.focal_mm = 30.0f;
    c->camera.sensor_mm = 36.0f;
    TrackObject* o = &c->objects[0];
    o->orient = mat4_identity(); // the reconstruction space is the world
    const float fpx = 30.0f / 36.0f * W;
    for (int i = 0; i < F; i++) {
        const mat4* M = &T.cam_world[i];
        ReconCamera rc;
        memset(&rc, 0, sizeof rc);
        rc.frame = i + 1;
        float R[9] = { M->m[0], M->m[1], M->m[2], -M->m[4], -M->m[5], -M->m[6], -M->m[8], -M->m[9], -M->m[10] };
        memcpy(rc.R, R, sizeof R);
        vec3 C = v3(M->m[12], M->m[13], M->m[14]);
        rc.t = v3(-(R[0] * C.x + R[1] * C.y + R[2] * C.z), -(R[3] * C.x + R[4] * C.y + R[5] * C.z),
                  -(R[6] * C.x + R[7] * C.y + R[8] * C.z));
        clip_object_set_camera(o, &rc);
    }
    // bundles: the true surfaces through a grid of the first and last frames
    int nb = 0;
    for (int fi = 0; fi < F; fi += F - 1)
        for (int gy = 0; gy < 8; gy++)
            for (int gx = 0; gx < 12; gx++) {
                const mat4* M = &T.cam_world[fi];
                float px = (gx + 0.5f) * W / 12.0f, py = (gy + 0.5f) * H / 8.0f;
                vec3 dc = v3((px - W * 0.5f) / fpx, -(py - H * 0.5f) / fpx, -1.0f);
                vec3 rd = v3_norm(mat4_mul_dir(*M, dc)), hit, hn;
                uint32_t tri;
                if (retopo_surface_ray(&truth, v3(M->m[12], M->m[13], M->m[14]), rd, &hit, &hn, &tri) < 0) continue;
                float pos[2] = { px / W, 1 - py / H };
                int t = clip_track_add(c, 0, pos, fi + 1);
                if (t < 0) continue;
                c->tracks[t].bundle = hit;
                c->tracks[t].flags |= TRACK_HAS_BUNDLE;
                nb++;
            }
    CHECK(nb > 100, "pontos de referência das profundidades: %d", nb);
    ReconSettings rs;
    recon_settings_default(&rs);
    Mesh rm;
    memset(&rm, 0, sizeof rm);
    mesh_reset(&rm);
    ReconReport rr;
    bool rok = track_reconstruct(c, &rs, &rm, NULL, &rr);
    printf("  %s (%d profundidades nos mapas, %d confirmadas, %d faces de ruído tiradas)\n", rr.message, rr.points,
           rr.dense_points, rr.removed_faces);
    CHECK(rok && rr.faces > 2000, "malha reconstruída (%d faces)", rr.faces);
    if (rok) {
        // accuracy: every vertex's distance to the truth; depth error grows with the distance (the far floor at 15 m),
        // so also within 1.5% of the distance to the middle camera
        vec3 cmid = v3(T.cam_world[F / 2].m[12], T.cam_world[F / 2].m[13], T.cam_world[F / 2].m[14]);
        int n5 = 0, n10 = 0, nrel = 0, total = 0;
        double sum = 0;
        for (uint32_t v = 0; v < rm.vert_count; v += 3) {
            vec3 out, nn;
            uint32_t tri;
            total++;
            if (!retopo_surface_nearest(&truth, rm.co[v], 0.3f, &out, &nn, &tri)) {
                sum += 0.3;
                continue;
            }
            float d = v3_len(v3_sub(out, rm.co[v]));
            sum += d, n5 += d < 0.05f, n10 += d < 0.10f;
            nrel += d < fmaxf(0.05f, 0.015f * v3_len(v3_sub(rm.co[v], cmid)));
        }
        printf("  exatidão: %.1f%% dos vértices a menos de 5 cm, %.1f%% a menos de 10 cm, %.1f%% a menos de 1,5%% da "
               "distância, média %.1f cm\n",
               100.0 * n5 / total, 100.0 * n10 / total, 100.0 * nrel / total, 100.0 * sum / total);
        CHECK(n10 > total * 0.9, "vértices a menos de 10 cm da verdade: %.1f%%", 100.0 * n10 / total);
        CHECK(nrel > total * 0.95, "vértices a menos de 1,5%% da distância: %.1f%%", 100.0 * nrel / total);
        // coverage: what the cameras see of the true scene, near the mesh
        RetopoSurface rec;
        memset(&rec, 0, sizeof rec);
        const Mesh* rmp = &rm;
        mat4 I = mat4_identity();
        bool rb = retopo_surface_build_many(&rec, &rmp, &I, 1);
        int seen = 0, covered = 0, seen_obj = 0, covered_obj = 0;
        for (int fi = 0; rb && fi < F; fi += 6)
            for (int gy = 0; gy < 27; gy++)
                for (int gx = 0; gx < 48; gx++) {
                    const mat4* M = &T.cam_world[fi];
                    float px = (gx + 0.5f) * W / 48.0f, py = (gy + 0.5f) * H / 27.0f;
                    vec3 dc = v3((px - W * 0.5f) / fpx, -(py - H * 0.5f) / fpx, -1.0f);
                    vec3 ro = v3(M->m[12], M->m[13], M->m[14]), rd = v3_norm(mat4_mul_dir(*M, dc)), hit, hn;
                    uint32_t tri;
                    float t = retopo_surface_ray(&truth, ro, rd, &hit, &hn, &tri);
                    if (t < 0 || t > 14.0f) continue; // the far floor at grazing angles is out
                    vec3 out, nn;
                    uint32_t tr2;
                    bool near = retopo_surface_nearest(&rec, hit, 0.1f, &out, &nn, &tr2);
                    seen++, covered += near;
                    if (hit.z > 0.03f) seen_obj++, covered_obj += near; // the boxes, the cylinder, the sphere
                }
        retopo_surface_free(&rec);
        double cov = seen ? (double)covered / seen : 0, cov_obj = seen_obj ? (double)covered_obj / seen_obj : 0;
        printf("  cobertura: %.1f%% do que as câmeras veem a menos de 10 cm da malha (objetos: %.1f%%)\n", cov * 100,
               cov_obj * 100);
        CHECK(cov > 0.85, "cobertura da cena: %.1f%%", cov * 100);
        CHECK(cov_obj > 0.75, "cobertura dos objetos: %.1f%%", cov_obj * 100);
        // the colors come from the footage (not the gray of no view)
        const MeshAttr* ca = mesh_attr_find(&rm, "Col");
        const float* col = ca && ca->comps == 4 ? ca->data : NULL;
        double cs = 0, cs2 = 0;
        int cn = 0;
        for (uint32_t v = 0; col && v < rm.vert_count; v += 5) {
            double l = 0.2126 * col[v * 4] + 0.7152 * col[v * 4 + 1] + 0.0722 * col[v * 4 + 2];
            cs += l, cs2 += l * l, cn++;
        }
        double sd = cn ? sqrt(fmax(0.0, cs2 / cn - (cs / cn) * (cs / cn))) : 0;
        CHECK(col && sd > 0.02, "cores do vídeo nos vértices (desvio %.3f)", sd);
    }
    // On a thread of its own (the app's background work): over a copy of the clip, the progress seen from here, a
    // cancel stops it, and a whole run gives the same mesh
    for (int pass = 0; rok && pass < 2; pass++) {
        TrkBgRecon j;
        memset(&j, 0, sizeof j);
        clip_copy(&j.clip, c);
        j.rs = rs;
        j.task = task_begin("Reconstruindo a cena", TASK_CANCELLABLE);
        mesh_reset(&j.mesh);
        TlThread* th = tl_thread_start(trk_bg_recon_main, &j);
        float seen = 0, at = -1;
        double t_cancel = 0;
        int polls = 0;
        while (!tl_atomic_load(&j.done)) {
            TaskInfo ti;
            if (task_get(j.task, &ti) && ti.progress > seen) seen = ti.progress;
            if (pass == 0 && seen > 0.2f && at < 0) task_request_cancel(j.task), at = seen, t_cancel = tl_time_seconds();
            polls++;
            tl_sleep_seconds(0.005);
        }
        tl_thread_join(th);
        double stop = tl_time_seconds() - t_cancel;
        TaskInfo last;
        if (task_get(j.task, &last) && last.progress > seen) seen = last.progress;
        task_end(j.task);
        if (pass == 0) {
            printf("  em segundo plano, cancelado em %.0f%%: %s (parou em %.2f s)\n", at * 100, j.rr.message, stop);
            CHECK(!j.ok && at > 0.2f && at < 0.9f && stop < 3.0, "cancelar no meio (%.0f%%, %.2f s)", at * 100, stop);
        } else {
            printf("  em segundo plano: %s (%d leituras do progresso)\n", j.rr.message, polls);
            CHECK(j.ok && seen > 0.9f && polls > 3, "progresso visto de fora até %.0f%%", seen * 100);
            CHECK(j.rr.faces == rr.faces, "a mesma malha que a chamada direta (%d = %d faces)", j.rr.faces, rr.faces);
        }
        mesh_free(&j.mesh);
        clip_free(&j.clip);
    }
    mesh_free(&rm);
    retopo_surface_free(&truth);
    free(ms), free(ws);
    scene_clear(s);
}

// The run's frames (TrackFrames) on the rendered shot: a proxy at half size keeps the trackers and the solve within
// the full size's tolerance; a memory budget of one frame (the LRU drops and decodes again) gives the same tracks,
// marker for marker, as no limit.
static void trk_proxy_lru(const char* path, int F, int W, const TrkScene* T) {
    static Scene ps;
    scene_init_default(&ps);
    char err[256] = "";
    int ia = clip_open(&ps, path, err, sizeof err);
    int ib = clip_open(&ps, path, err, sizeof err);
    int ic = clip_open(&ps, path, err, sizeof err);
    CHECK(ia >= 0 && ib >= 0 && ic >= 0, "proxy/LRU: clipes: %s", err);
    if (ia < 0 || ib < 0 || ic < 0) {
        scene_clear(&ps);
        return;
    }
    MovieClip* run[3] = { &ps.tracking->clips[ia], &ps.tracking->clips[ib], &ps.tracking->clips[ic] };
    TrackRunStats st[3];
    int made[3];
    for (int k = 0; k < 3; k++) {
        AutoTrackSettings as;
        auto_track_defaults(&as);
        as.count = 150;
        if (k == 1) as.proxy_px = 320;   // 480x270 tracks at 240x135 (level 1)
        if (k == 2) as.frames_budget = 1; // keeps only the frame asked for
        made[k] = track_auto(run[k], 0, 1, F, &as, NULL, &st[k]);
    }
    printf("  proxy/LRU: cheio %d trackers, %d marcadores, %d quadros decodificados; proxy 320 %d trackers, %d marcadores; "
           "orçamento de 1 quadro %d trackers, %d marcadores, %d quadros decodificados\n",
           made[0], st[0].tracked, st[0].decoded, made[1], st[1].tracked, made[2], st[2].tracked, st[2].decoded);
    CHECK(st[0].decoded == F, "sem limite: cada quadro decodificado uma vez (%d de %d)", st[0].decoded, F);
    CHECK(st[2].decoded > F, "orçamento minúsculo: o LRU descartou e decodificou de novo (%d > %d)", st[2].decoded, F);
    // the LRU: the same tracks
    bool same = made[2] == made[0] && run[2]->track_count == run[0]->track_count;
    for (int i = 0; same && i < run[0]->track_count; i++) {
        const MovieTrack *a = &run[0]->tracks[i], *b = &run[2]->tracks[i];
        same = a->marker_count == b->marker_count;
        for (int m = 0; same && m < a->marker_count; m++)
            same = a->markers[m].frame == b->markers[m].frame && a->markers[m].flags == b->markers[m].flags &&
                   a->markers[m].pos[0] == b->markers[m].pos[0] && a->markers[m].pos[1] == b->markers[m].pos[1];
    }
    CHECK(same, "orçamento minúsculo: as mesmas trilhas, marcador por marcador");
    // the proxy: trackers and solve near the full size's
    CHECK(made[1] >= made[0] * 7 / 10 && made[1] <= made[0] * 13 / 10, "proxy: %d trackers (cheio %d)", made[1], made[0]);
    TrkTruth* truth = calloc(1, sizeof *truth);
    for (int k = 0; truth && k < 2; k++) {
        MovieClip* c = run[k];
        c->camera.focal_mm = 30.0f;
        SolveSettings ss;
        solve_settings_default(&ss);
        ss.refine_focal = ss.refine_k1 = ss.refine_k2 = false;
        SolveReport r;
        bool ok = track_solve(c, &ss, NULL, &r);
        truth->frames = F;
        for (int i = 0; i < F; i++)
            truth->C[i] = dv3(T->cam_world[i].m[12], T->cam_world[i].m[13], T->cam_world[i].m[14]);
        double pe = trk_path_error(c, 0, truth);
        printf("  proxy/LRU: %s: erro %.3f px, %d de %d quadros, trajetória %.5f\n", k ? "proxy 320" : "cheio", r.error,
               r.cameras, F, pe);
        CHECK(ok && r.error < 0.6f && r.cameras >= F - 2, "%s: solve %.3f px, %d quadros", k ? "proxy" : "cheio", r.error,
              r.cameras);
        CHECK(pe < 0.02, "%s: trajetória (erro relativo %.4f)", k ? "proxy" : "cheio", pe);
    }
    free(truth);
    (void)W;
    scene_clear(&ps);
}

// B3: MovieClip.detect_dense in the .tlend (" dense 1" at the end of the clipset line, only when on): saved as `text`
// (the file's contents) and loaded back; returns the loaded clip's flag (-1: not loaded) and its detect_count in *count
static int trk_dense_io(const MovieClip* src, bool dense, bool strip, int* count) {
    static Scene sc, ld;
    memset(&sc, 0, sizeof sc);
    scene_init_empty(&sc);
    sc.tracking = tracking_ensure(&sc);
    int res = -1;
    *count = -1;
    if (!sc.tracking) return -1;
    sc.tracking->clips = calloc(1, sizeof(MovieClip));
    clip_copy(&sc.tracking->clips[0], src);
    sc.tracking->clip_count = sc.tracking->clip_cap = 1;
    sc.tracking->active_clip = 0;
    sc.tracking->clips[0].detect_dense = dense;
    sc.tracking->clips[0].detect_count = 777;
    char fp[256];
    snprintf(fp, sizeof fp, "%s/dense_io.txt", TRK_DIR);
    FILE* f = fopen(fp, "wb");
    if (f) {
        tracking_save_tlend(f, &sc, fp);
        fclose(f);
    }
    // the whole file: whether the token is there, and an older version's file (the token taken out)
    f = fopen(fp, "rb");
    char* text = NULL;
    long n = 0;
    if (f) {
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fseek(f, 0, SEEK_SET);
        text = calloc((size_t)n + 1, 1);
        if (text) n = (long)fread(text, 1, (size_t)n, f);
        fclose(f);
    }
    bool has = text && strstr(text, " dense 1") != NULL;
    if (text && strip) {
        char* q = strstr(text, " dense 1");
        if (q) memmove(q, q + 8, strlen(q + 8) + 1), n -= 8;
        has = strstr(text, " dense 1") != NULL; // what the older file has (nothing)
        f = fopen(fp, "wb");
        if (f) {
            fwrite(text, 1, (size_t)n, f);
            fclose(f);
        }
    }
    memset(&ld, 0, sizeof ld);
    scene_init_empty(&ld);
    f = fopen(fp, "rb");
    size_t cap = 4096;
    char* line = malloc(cap);
    if (f && line && fgets(line, (int)cap, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (tracking_load_tlend(f, &line, &cap, &ld, fp) && ld.tracking && ld.tracking->clip_count == 1) {
            res = ld.tracking->clips[0].detect_dense ? 1 : 0;
            *count = ld.tracking->clips[0].detect_count;
        }
    }
    if (res >= 0) res |= has ? 2 : 0; // bit 1: the token was written
    free(line);
    free(text);
    if (f) fclose(f);
    scene_clear(&ld);
    scene_clear(&sc);
    return res;
}

// B3, the dense tracking (the RealScan's KLT): on the rendered video, twice (the same tracks, marker by marker: the
// points run in parallel), many more tracks than the pattern trackers, and the solve from them
static void trk_dense(const char* path, int F, const TrkScene* T, int sparse_made) {
    static Scene ds;
    scene_init_default(&ds);
    char err[256] = "";
    int ia = clip_open(&ds, path, err, sizeof err);
    int ib = clip_open(&ds, path, err, sizeof err);
    CHECK(ia >= 0 && ib >= 0, "denso: clipes: %s", err);
    if (ia < 0 || ib < 0) {
        scene_clear(&ds);
        return;
    }
    MovieClip* run[2] = { &ds.tracking->clips[ia], &ds.tracking->clips[ib] };
    TrackRunStats st[2];
    int made[2];
    double secs = 0;
    for (int k = 0; k < 2; k++) {
        AutoTrackSettings as;
        auto_track_defaults(&as);
        as.dense = true;
        double t0 = tl_time_seconds();
        made[k] = track_auto(run[k], 0, 1, F, &as, NULL, &st[k]);
        if (k == 0) secs = tl_time_seconds() - t0;
    }
    int auto_flag = 0, sel = 0;
    for (int i = 0; i < run[0]->track_count; i++) {
        auto_flag += (run[0]->tracks[i].flags & TRACK_AUTO) != 0;
        sel += (run[0]->tracks[i].flags & TRACK_SELECTED) != 0;
    }
    printf("  denso: %d trilhas, %d marcadores em %.2f s (padrão: %d trackers), %d quadros decodificados\n", made[0],
           st[0].tracked, secs, sparse_made, st[0].decoded);
    CHECK(made[0] >= sparse_made * 2, "denso: %d trilhas (o rastreio por padrão fez %d)", made[0], sparse_made);
    CHECK(auto_flag == made[0] && sel == made[0], "denso: trilhas automáticas e selecionadas (%d, %d de %d)", auto_flag, sel,
          made[0]);
    CHECK(st[0].decoded == F, "denso: cada quadro decodificado uma vez (%d de %d)", st[0].decoded, F);
    bool same = made[1] == made[0] && run[1]->track_count == run[0]->track_count;
    for (int i = 0; same && i < run[0]->track_count; i++) {
        const MovieTrack *a = &run[0]->tracks[i], *b = &run[1]->tracks[i];
        same = a->marker_count == b->marker_count;
        for (int m = 0; same && m < a->marker_count; m++)
            same = a->markers[m].frame == b->markers[m].frame && a->markers[m].flags == b->markers[m].flags &&
                   a->markers[m].pos[0] == b->markers[m].pos[0] && a->markers[m].pos[1] == b->markers[m].pos[1];
    }
    CHECK(same, "denso: duas rodadas, as mesmas trilhas marcador por marcador");
    // an ended track has a disabled marker after its last frame (not "estimated" past it)
    int ended = 0, closed = 0;
    for (int i = 0; i < run[0]->track_count; i++) {
        const MovieTrack* t = &run[0]->tracks[i];
        int a, b;
        if (!clip_track_range(t, &a, &b) || b >= F) continue;
        ended++;
        const TrackMarker* m = clip_track_marker_c(t, b + 1);
        closed += m && (m->flags & MARKER_DISABLED);
    }
    CHECK(closed == ended, "denso: as trilhas que acabam têm o marcador desligado depois (%d de %d)", closed, ended);
    TrkTruth* truth = calloc(1, sizeof *truth);
    if (truth) {
        MovieClip* c = run[0];
        c->camera.focal_mm = 30.0f;
        SolveSettings ss;
        solve_settings_default(&ss);
        ss.refine_focal = ss.refine_k1 = ss.refine_k2 = false;
        SolveReport r;
        double t0 = tl_time_seconds();
        bool ok = track_solve(c, &ss, NULL, &r);
        truth->frames = F;
        for (int i = 0; i < F; i++)
            truth->C[i] = dv3(T->cam_world[i].m[12], T->cam_world[i].m[13], T->cam_world[i].m[14]);
        double pe = trk_path_error(c, 0, truth);
        printf("  denso: solve %.3f px, %d de %d quadros, %d pontos, trajetória %.5f em %.2f s\n", r.error, r.cameras, F,
               r.bundles, pe, tl_time_seconds() - t0);
        CHECK(ok && r.error < 0.6f && r.cameras >= F - 2, "denso: solve %.3f px, %d quadros", r.error, r.cameras);
        CHECK(pe < 0.02, "denso: trajetória (erro relativo %.4f)", pe);
        free(truth);
    }
    scene_clear(&ds);
}

static void test_track_end_to_end(void) {
    printf("tracking: ponta a ponta (vídeo renderizado pelo Tlender)\n");
    const int F = 40, W = 480, H = 270;
    static TrkScene T;
    trk_build_scene(&T, F, W, H);
    char dir[256];
    snprintf(dir, sizeof dir, "%s/shot", TRK_DIR);
    io_make_dir(TRK_DIR);
    double t0 = tl_time_seconds();
    bool rendered = trk_render_frames(&T, dir, 16);
    printf("  %d quadros %dx%d renderizados em %.1f s (%s)\n", F, W, H, tl_time_seconds() - t0, g_gpu_ok ? "GPU" : "CPU");
    CHECK(rendered, "quadros renderizados");
    if (!rendered) {
        scene_clear(&T.s);
        return;
    }
    Scene* s = &T.s;
    char path[512], err[256] = "";
    snprintf(path, sizeof path, "%s/shot_0001.png", dir);
    int ci = clip_open(s, path, err, sizeof err);
    CHECK(ci >= 0, "clipe: %s", err);
    if (ci < 0) {
        scene_clear(s);
        return;
    }
    trk_proxy_lru(path, F, W, &T);
    MovieClip* c = &s->tracking->clips[ci];
    // the camera's lens is known (30 mm on 36): the first solve; then an unknown focal length
    AutoTrackSettings as;
    auto_track_defaults(&as);
    as.count = 150;
    TrackRunStats st;
    t0 = tl_time_seconds();
    int made = track_auto(c, 0, 1, F, &as, NULL, &st);
    double tt = tl_time_seconds() - t0;
    printf("  rastreamento automático: %d trackers, %d marcadores, %d recomeços de padrão em %.2f s\n", made, st.tracked,
           st.rekeyed, tt);
    CHECK(made >= 40, "trackers automáticos: %d", made);
    trk_dense(path, F, &T, made);
    { // the trackers against the truth: the ray of the true camera through the first marker hits the true scene; that
      // point projected by the true camera on the track's other frames
        Scene* ts = &T.s;
        const Mesh** ms = malloc(sizeof *ms * (size_t)ts->object_count);
        mat4* ws = malloc(sizeof *ws * (size_t)ts->object_count);
        int nm = 0;
        for (int i = 0; i < ts->object_count; i++)
            if (ts->objects[i].type == OBJ_MESH) ms[nm] = object_eval_mesh(ts, &ts->objects[i]), ws[nm++] = object_matrix(&ts->objects[i]);
        RetopoSurface surf;
        memset(&surf, 0, sizeof surf);
        bool built = retopo_surface_build_many(&surf, ms, ws, nm);
        const float fpx = 30.0f / 36.0f * W;
        double sum = 0, sx = 0, sy = 0, sr = 0;
        int cnt = 0;
        float* errs = malloc(sizeof(float) * 200000);
        for (int ti = 0; built && ti < c->track_count; ti++) {
            const MovieTrack* tr = &c->tracks[ti];
            if (tr->marker_count < 2) continue;
            const TrackMarker* m0 = &tr->markers[0];
            int f0 = m0->frame - 1;
            float px, py;
            clip_norm_to_px(c, m0->pos, &px, &py);
            mat4 Mw = T.cam_world[f0];
            vec3 dc = v3((px - W * 0.5f) / fpx, -(py - H * 0.5f) / fpx, -1.0f);
            vec3 ro = v3(Mw.m[12], Mw.m[13], Mw.m[14]);
            vec3 rd = v3(Mw.m[0] * dc.x + Mw.m[4] * dc.y + Mw.m[8] * dc.z, Mw.m[1] * dc.x + Mw.m[5] * dc.y + Mw.m[9] * dc.z,
                         Mw.m[2] * dc.x + Mw.m[6] * dc.y + Mw.m[10] * dc.z);
            vec3 hit, nn;
            uint32_t tri;
            if (retopo_surface_ray(&surf, ro, v3_norm(rd), &hit, &nn, &tri) < 0) continue;
            for (int k = 1; k < tr->marker_count; k++) {
                const TrackMarker* mk = &tr->markers[k];
                if (mk->flags & MARKER_DISABLED) continue;
                mat4 V;
                mat4_inverse(T.cam_world[mk->frame - 1], &V);
                vec3 q = mat4_mul_point(V, hit);
                if (q.z > -1e-3f) continue;
                float ux = W * 0.5f + fpx * q.x / -q.z, uy = H * 0.5f - fpx * q.y / -q.z;
                float tx, ty;
                clip_norm_to_px(c, mk->pos, &tx, &ty);
                double ex = tx - ux, ey = ty - uy;
                double e = sqrt(ex * ex + ey * ey);
                // radial component: positive = the marker farther from the center than the truth (a zoom)
                double rx = ux - W * 0.5, ry = uy - H * 0.5, rl = sqrt(rx * rx + ry * ry);
                if (rl > 1) sr += (ex * rx + ey * ry) / rl;
                sum += e, sx += ex, sy += ey;
                if (cnt < 200000) errs[cnt] = (float)e;
                cnt++;
            }
        }
        if (cnt) {
            int n = cnt < 200000 ? cnt : 200000;
            float med = 0;
            for (int pass = 0; pass < 1; pass++) {
                // median by counting
                float lo = 0, hi = 50;
                for (int it = 0; it < 40; it++) {
                    float mid = (lo + hi) * 0.5f;
                    int below = 0;
                    for (int i = 0; i < n; i++) below += errs[i] < mid;
                    if (below < n / 2) lo = mid;
                    else hi = mid;
                }
                med = lo;
            }
            printf("  trackers × verdade: %d marcadores, média %.3f px, mediana %.3f px, viés (%.3f, %.3f), radial %.3f px\n",
                   cnt, sum / cnt, med, sx / cnt, sy / cnt, sr / cnt);
            CHECK(med < 0.5f, "trackers perto da projeção verdadeira (mediana %.3f px)", med);
        }
        free(errs);
        retopo_surface_free(&surf);
        free(ms), free(ws);
    }
    c->camera.focal_mm = 30.0f;
    SolveSettings ss;
    solve_settings_default(&ss);
    ss.refine_focal = ss.refine_k1 = ss.refine_k2 = false;
    SolveReport r;
    t0 = tl_time_seconds();
    bool ok = track_solve(c, &ss, NULL, &r);
    printf("  solver: %s em %.2f s\n", r.message, tl_time_seconds() - t0);
    CHECK(ok && r.error < 0.5f, "erro de reprojeção %.3f px (máx. 0,5)", r.error);
    CHECK(r.cameras >= F - 2, "quadros resolvidos: %d de %d", r.cameras, F);
    // the path against the truth: the Tlender's camera centers as the truth
    TrkTruth* truth = calloc(1, sizeof *truth);
    truth->frames = F;
    for (int i = 0; i < F; i++) truth->C[i] = dv3(T.cam_world[i].m[12], T.cam_world[i].m[13], T.cam_world[i].m[14]);
    double pe = trk_path_error(c, 0, truth);
    printf("  trajetória: erro relativo %.5f\n", pe);
    CHECK(pe < 0.01, "trajetória (erro relativo %.4f)", pe);
    // unknown focal: 30 mm on 36 = 400 px
    SolveReport r2;
    float keep = c->camera.focal_mm;
    c->camera.focal_mm = 0;
    solve_settings_default(&ss);
    ss.refine_k1 = ss.refine_k2 = false;
    ok = track_solve(c, &ss, NULL, &r2);
    printf("  focal desconhecida: %s; focal %.1f px (real %.1f)\n", r2.message, r2.focal_px, 30.0f / 36.0f * W);
    CHECK(ok && r2.error < 0.5f, "focal desconhecida: erro %.3f", r2.error);
    CHECK(fabsf(r2.focal_px - 400.0f) / 400.0f < 0.03f, "focal recuperada %.1f px (real 400)", r2.focal_px);
    c->camera.focal_mm = keep;
    track_solve(c, &ss, NULL, &r);
    // orientation: the floor
    bool floor = track_orient_auto(c, 1.6f);
    CHECK(floor, "chão achado automaticamente");
    {
        // the bundles on the floor are near z 0, the cameras' mean height 1.6
        double hz = 0;
        for (int i = 0; i < c->objects[0].cam_count; i++) {
            mat4 M;
            track_camera_world(c, (float)c->objects[0].cams[i].frame, &M);
            hz += M.m[14];
        }
        hz /= c->objects[0].cam_count;
        CHECK(fabs(hz - 1.6) < 0.02, "altura média da câmera %.3f m", hz);
        int nb = 0, low = 0;
        for (int i = 0; i < c->track_count; i++) {
            if (!(c->tracks[i].flags & TRACK_HAS_BUNDLE)) continue;
            vec3 p = track_bundle_world(c, &c->tracks[i], 1);
            nb++;
            low += fabsf(p.z) < 0.05f;
            CHECK(p.z > -0.1f, "nenhum ponto abaixo do chão (%.3f)", p.z);
        }
        CHECK(low > nb / 6, "pontos no chão: %d de %d", low, nb); // most trackers are on the boxes
    }
    // the scene set up: the camera keys reproduce the solved cameras
    TrackSetupOptions so;
    track_setup_defaults(&so);
    int cam = track_setup_scene(s, ci, &so, err, sizeof err);
    CHECK(cam >= 0, "montar a cena: %s", err);
    if (cam >= 0) {
        anim_evaluate_scene(s, 10.0f);
        scene_update_world(s);
        mat4 M, K = object_matrix(&s->objects[cam]);
        track_camera_world(c, 10, &M);
        float d = 0;
        for (int k = 0; k < 16; k++) d = fmaxf(d, fabsf(M.m[k] - K.m[k]));
        CHECK(d < 1e-3f, "câmera da cena = câmera resolvida no quadro 10 (dif. %.5f)", d);
        CHECK(s->objects[cam].ref[0].path[0] && (s->objects[cam].ref[0].flags & REF_SHOW), "fundo da câmera = o clipe");
        CHECK(s->render.res_x == W && s->render.res_y == H, "resolução da cena = do clipe");
    }
    // dense reconstruction against the truth: the scene's surfaces at the solved scale (a similarity: the camera path)
    ReconSettings rs;
    recon_settings_default(&rs);
    rs.keyframes = 12;
    rs.width = 320;
    Mesh rm;
    memset(&rm, 0, sizeof rm);
    mesh_reset(&rm);
    ReconReport rr;
    t0 = tl_time_seconds();
    bool rok = track_reconstruct(c, &rs, &rm, NULL, &rr);
    printf("  reconstrução: %s (%d pontos)\n", rr.message, rr.points);
    CHECK(rok && rr.faces > 200, "malha reconstruída (%d faces)", rr.faces);
    if (rok) {
        // the true surfaces in the world, and the similarity from the solved world to the true one: through the
        // cameras (solved world centers -> true centers)
        Scene* ts = &T.s;
        const Mesh** ms = malloc(sizeof *ms * (size_t)ts->object_count);
        mat4* ws = malloc(sizeof *ws * (size_t)ts->object_count);
        int nm = 0;
        for (int i = 0; i < ts->object_count; i++) {
            const Object* o = &ts->objects[i];
            if (o->type != OBJ_MESH || o->is_shadow_catcher) continue;
            if (strncmp(o->name, "Pontos", 6) == 0 || strncmp(o->name, "Recons", 6) == 0) continue;
            ms[nm] = object_eval_mesh(ts, o);
            ws[nm++] = object_matrix(o);
        }
        RetopoSurface surf;
        memset(&surf, 0, sizeof surf);
        bool built = retopo_surface_build_many(&surf, ms, ws, nm);
        // the solved world -> true world similarity
        dvec3 A[64], B[64];
        int n = 0;
        for (int i = 0; i < c->objects[0].cam_count && n < 64; i++) {
            mat4 M;
            int f = c->objects[0].cams[i].frame;
            if (!track_camera_world(c, (float)f, &M)) continue;
            A[n] = dv3(M.m[12], M.m[13], M.m[14]);
            B[n] = dv3(T.cam_world[f - 1].m[12], T.cam_world[f - 1].m[13], T.cam_world[f - 1].m[14]);
            n++;
        }
        dvec3 ma = dv3(0, 0, 0), mb = dv3(0, 0, 0);
        for (int i = 0; i < n; i++) ma = dv3_add(ma, A[i]), mb = dv3_add(mb, B[i]);
        ma = dv3_scale(ma, 1.0 / n), mb = dv3_scale(mb, 1.0 / n);
        // the rotation from the cameras' orientations (the path is almost a line: its centers alone leave the roll
        // about it free), the scale and offset from the centers
        double S[9] = { 0 }, va = 0, cov = 0;
        for (int i = 0; i < c->objects[0].cam_count; i++) {
            mat4 M;
            int f = c->objects[0].cams[i].frame;
            if (!track_camera_world(c, (float)f, &M)) continue;
            const mat4* Tm = &T.cam_world[f - 1];
            double Rs[9], Rt[9], Rst[9], P[9];
            for (int r1 = 0; r1 < 3; r1++)
                for (int k = 0; k < 3; k++) Rs[r1 * 3 + k] = M.m[k * 4 + r1], Rt[r1 * 3 + k] = Tm->m[k * 4 + r1];
            double ls[3], lt[3];
            for (int k = 0; k < 3; k++) {
                ls[k] = sqrt(Rs[k] * Rs[k] + Rs[3 + k] * Rs[3 + k] + Rs[6 + k] * Rs[6 + k]);
                lt[k] = sqrt(Rt[k] * Rt[k] + Rt[3 + k] * Rt[3 + k] + Rt[6 + k] * Rt[6 + k]);
            }
            for (int r1 = 0; r1 < 3; r1++)
                for (int k = 0; k < 3; k++) Rs[r1 * 3 + k] /= ls[k], Rt[r1 * 3 + k] /= lt[k];
            m3_transpose(Rs, Rst);
            m3_mul(Rt, Rst, P);
            for (int k = 0; k < 9; k++) S[k] += P[k];
        }
        double R[9];
        tk_orthonormalize(S, R);
        for (int i = 0; i < n; i++) {
            dvec3 a = dv3_sub(A[i], ma), b = dv3_sub(B[i], mb);
            cov += dv3_dot(b, m3_mul_v(R, a));
            va += dv3_dot(a, a);
        }
        double sc = va > 0 ? cov / va : 1;
        int near = 0, total = 0;
        for (uint32_t v = 0; built && v < rm.vert_count; v += 7) {
            dvec3 p = dv3(rm.co[v].x, rm.co[v].y, rm.co[v].z);
            dvec3 q = dv3_add(dv3_scale(m3_mul_v(R, dv3_sub(p, ma)), sc), mb);
            vec3 out, nn;
            uint32_t tri;
            if (retopo_surface_nearest(&surf, v3((float)q.x, (float)q.y, (float)q.z), 0.15f, &out, &nn, &tri)) near++;
            total++;
        }
        // the bundles through the same similarity: the solve itself against the truth
        int bnear = 0, btotal = 0;
        for (int i = 0; built && i < c->track_count; i++) {
            if (!(c->tracks[i].flags & TRACK_HAS_BUNDLE)) continue;
            vec3 bw = track_bundle_world(c, &c->tracks[i], 1);
            dvec3 q = dv3_add(dv3_scale(m3_mul_v(R, dv3_sub(dv3(bw.x, bw.y, bw.z), ma)), sc), mb);
            vec3 out, nn;
            uint32_t tri;
            bnear += retopo_surface_nearest(&surf, v3((float)q.x, (float)q.y, (float)q.z), 0.05f, &out, &nn, &tri);
            btotal++;
        }
        printf("  pontos do solver: %d de %d a menos de 5 cm das superfícies reais\n", bnear, btotal);
        // the far ones (8-10 m with a 3.6 m path) have centimeters of depth error
        CHECK(btotal && bnear > btotal * 3 / 4, "pontos do solver nas superfícies: %d de %d", bnear, btotal);
        retopo_surface_free(&surf);
        free(ms), free(ws);
        double frac = total ? (double)near / total : 0;
        printf("  reconstrução: %.1f%% dos vértices a menos de 15 cm das superfícies reais (%.2f s)\n", frac * 100,
               rr.seconds);
        CHECK(frac > 0.85, "vértices perto das superfícies: %.1f%%", frac * 100);
    }
    mesh_free(&rm);
    // the ground plane and the light / look estimate from the footage
    int gp = track_ground_plane(s, ci);
    CHECK(gp >= 0 && s->objects[gp].is_shadow_catcher, "plano do chão (shadow catcher)");
    LookSettings ls;
    look_settings_default(&ls);
    snprintf(ls.hdri_dir, sizeof ls.hdri_dir, "%s", TRK_DIR);
    char msg[256];
    bool lok = track_estimate_look(s, ci, &ls, NULL, msg, sizeof msg);
    printf("  look: %s\n", msg);
    CHECK(lok && c->look.valid, "look estimado");
    CHECK(c->look.blur_px < 1.5f, "desfoque do render ~nítido: %.2f px", c->look.blur_px);
    CHECK(c->look.hdri_path[0], "HDRI gravado");
    CHECK(track_apply_light(s, ci), "luz aplicada");
    // .tlend v80: the clip, its tracks, the solution and the look come back
    {
        char fp[512];
        snprintf(fp, sizeof fp, "%s/tracking_scene.tlend", TRK_DIR);
        ViewLayers* vl = view_layers_ensure(s);
        view_layers_tracking_presets(vl);
        View3D vw;
        view3d_init(&vw);
        CHECK(scene_save_file(s, &vw, fp, err, sizeof err), "salvar: %s", err);
        Scene b;
        bool lo = scene_load_file(&b, &vw, fp, err, sizeof err);
        CHECK(lo, "abrir: %s", err);
        if (lo) {
            const MovieClip* c2 = b.tracking && b.tracking->clip_count ? &b.tracking->clips[0] : NULL;
            CHECK(c2 && c2->track_count == c->track_count, "trackers %d = %d", c2 ? c2->track_count : -1, c->track_count);
            CHECK(c2 && c2->objects[0].cam_count == c->objects[0].cam_count, "câmeras resolvidas");
            CHECK(c2 && strcmp(c2->path, c->path) == 0, "caminho do clipe");
            CHECK(c2 && fabsf(c2->camera.focal_mm - c->camera.focal_mm) < 1e-4f, "lente");
            CHECK(c2 && c2->look.valid && fabsf(c2->look.blur_px - c->look.blur_px) < 1e-4f, "look");
            if (c2) {
                float e1 = track_solve_error(c, 0), e2 = track_solve_error(c2, 0);
                CHECK(fabsf(e1 - e2) < 1e-3f, "mesmo erro de reprojeção (%.4f = %.4f)", e1, e2);
            }
            CHECK(b.view_layers && b.view_layers->count == 3, "camadas de render");
            int catchers = 0;
            for (int i = 0; i < b.object_count; i++) catchers += b.objects[i].is_shadow_catcher;
            CHECK(catchers >= 1, "shadow catcher salvo");
            scene_clear(&b);
        }
    }
    free(truth);
    scene_clear(s);
}

// --- Pieces ------------------------------------------------------------------------------------------------------------

static void test_track_look_pieces(void) {
    printf("tracking: grão, desfoque e direção do sol\n");
    // a step blurred by a known Gaussian
    const int W = 200, H = 120;
    float* g = malloc(sizeof(float) * W * H);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            double d = (x - 100) + 0.3 * (y - 60); // a slanted edge
            g[y * W + x] = (float)(0.2 + 0.5 * 0.5 * (1 + erf(d / (2.0 * sqrt(2.0)))));
        }
    float b = look_blur(g, W, H);
    printf("  desfoque estimado %.2f px (real 2,0)\n", b);
    CHECK(fabsf(b - 2.0f) < 0.4f, "desfoque %.2f", b);
    free(g);
    // grain: flat gray with Gaussian noise of sigma 0.02
    float* rgb = malloc(sizeof(float) * 3 * W * H);
    trk_rng = 9;
    for (int i = 0; i < W * H; i++)
        for (int k = 0; k < 3; k++) rgb[i * 3 + k] = 0.3f + 0.02f * (float)trk_gauss();
    float sig[3], size;
    look_grain(rgb, W, H, sig, &size);
    printf("  grão estimado %.4f %.4f %.4f (real 0,02), tamanho %.2f\n", sig[0], sig[1], sig[2], size);
    CHECK(fabsf(sig[1] - 0.02f) < 0.003f, "grão %.4f", sig[1]);
    CHECK(size < 1.5f, "grão fino: %.2f", size);
    free(rgb);
    // the sun: a box on a plane, the samples' shadows from a known direction
    vec3 sun = v3_norm(v3(0.5f, -0.3f, 0.8f));
    vec3 vtx[12] = { { -10, -10, 0 }, { 10, -10, 0 }, { 10, 10, 0 }, { -10, 10, 0 } };
    uint32_t tri[14][3] = { { 0, 1, 2 }, { 0, 2, 3 } };
    // box [-1, 1]^2 x [0, 2]: 8 corners
    for (int k = 0; k < 8; k++) vtx[4 + k] = v3((k & 1) ? 1.0f : -1.0f, (k & 2) ? 1.0f : -1.0f, (k & 4) ? 2.0f : 0.0f);
    static const int F6[6][4] = { { 0, 1, 3, 2 }, { 4, 6, 7, 5 }, { 0, 4, 5, 1 }, { 2, 3, 7, 6 }, { 0, 2, 6, 4 }, { 1, 5, 7, 3 } };
    int nt = 2;
    for (int f = 0; f < 6; f++) {
        tri[nt][0] = 4 + F6[f][0], tri[nt][1] = 4 + F6[f][1], tri[nt][2] = 4 + F6[f][2], nt++;
        tri[nt][0] = 4 + F6[f][0], tri[nt][1] = 4 + F6[f][2], tri[nt][2] = 4 + F6[f][3], nt++;
    }
    RetopoSurface rsf;
    memset(&rsf, 0, sizeof rsf);
    retopo_surface_build_raw(&rsf, vtx, 12, (const uint32_t(*)[3])tri, (uint32_t)nt);
    vec3 pts[900], nrm[900];
    bool shadow[900];
    int n = 0;
    for (int j = 0; j < 30; j++)
        for (int i = 0; i < 30; i++) {
            vec3 p = v3(-6 + 12 * (i + 0.5f) / 30, -6 + 12 * (j + 0.5f) / 30, 0);
            if (fabsf(p.x) < 1 && fabsf(p.y) < 1) continue;
            vec3 hit, hn;
            uint32_t tt;
            shadow[n] = retopo_surface_ray(&rsf, v3_add(p, v3(0, 0, 1e-3f)), sun, &hit, &hn, &tt) >= 0;
            pts[n] = p, nrm[n] = v3(0, 0, 1);
            n++;
        }
    retopo_surface_free(&rsf);
    vec3 est;
    float agree = look_sun_vote(pts, nrm, shadow, n, vtx, 12, (const uint32_t(*)[3])tri, nt, &est);
    float ang = acosf(fminf(1.0f, v3_dot(est, sun))) * 180.0f / (float)M_PI;
    printf("  sol: concordância %.3f, %.2f graus do real\n", agree, ang);
    CHECK(agree > 0.98f, "concordância das sombras %.3f", agree);
    CHECK(ang < 4.0f, "direção do sol a %.2f graus", ang);
}

static void test_track_stabilization(void) {
    printf("tracking: estabilização 2D\n");
    MovieClip c;
    clip_init(&c, "stab");
    c.width = 1000, c.height = 600, c.frames = 30;
    // two tracks moving by a known translation + rotation around the frame center
    for (int k = 0; k < 2; k++) {
        float p0[2] = { k ? 0.3f : 0.7f, 0.5f };
        int t = clip_track_add(&c, 0, p0, 1);
        c.tracks[t].flags |= TRACK_STAB_LOC | TRACK_STAB_ROT;
        for (int f = 2; f <= 30; f++) {
            float a = 0.01f * f, tx = 3.0f * f, ty = -2.0f * f;
            float x0 = p0[0] * 1000 - 500, y0 = (1 - p0[1]) * 600 - 300;
            float x = cosf(a) * x0 - sinf(a) * y0 + 500 + tx, y = sinf(a) * x0 + cosf(a) * y0 + 300 + ty;
            TrackMarker m;
            memset(&m, 0, sizeof m);
            m.frame = f;
            clip_px_to_norm(&c, x, y, m.pos);
            clip_track_set_marker(&c.tracks[t], &m);
        }
    }
    c.stab.enabled = true;
    c.stab.use_rotation = true;
    float tx, ty, ang, sc;
    clip_stabilization(&c, 20, &tx, &ty, &ang, &sc);
    printf("  quadro 20: deslocamento (%.2f, %.2f), rotação %.4f, escala %.4f\n", tx, ty, ang, sc);
    CHECK(fabsf(tx + 60) < 0.5f && fabsf(ty - 40) < 0.5f, "deslocamento (%.2f, %.2f) = (-60, 40)", tx, ty);
    CHECK(fabsf(ang + 0.2f) < 0.005f, "rotação %.4f = -0,2", ang);
    clip_free(&c);
}

static void test_track_passes(void) {
    printf("tracking: camadas de render (máscaras, sombra do shadow catcher, AO)\n");
    Scene s;
    scene_init_empty(&s);
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[pl].scale = v3(5, 5, 1);
    s.objects[pl].is_shadow_catcher = true;
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 1));
    s.objects[cube].scale = v3(0.5f, 0.5f, 0.5f);
    int li = scene_add_light_type(&s, v3(0, 0, 10), LIGHT_SUN);
    s.objects[li].rot = v3(0, 0, 0); // straight down
    s.objects[li].light_power_w = 3;
    s.objects[li].light_angle = 0.01f;
    int cam = scene_add_camera(&s, v3(0, 0, 12), v3(0, 0, 0)); // looking down -Z
    s.active = cam;
    s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 0.05f;
    scene_update_world(&s);
    RlPasses P;
    double t0 = tl_time_seconds();
    bool ok = render_layers_passes(&s, 160, 160, RLP_ALL, NULL, NULL, &P);
    printf("  passes 160x160 em %.3f s\n", tl_time_seconds() - t0);
    CHECK(ok, "passes calculados");
    if (ok) {
        // center: the cube (object matte 1); just outside it on the plane: catcher; the shadow straight under the cube
        // is hidden by it: sample a point the cube shades yet the camera sees? (a sun from above: the shadow is under
        // the cube only) -> use the AO near the cube's foot instead, and the catcher's shadow ratio far away is 1
        float om = P.object_matte[80 * 160 + 80], cm = P.catcher_matte[80 * 160 + 80];
        CHECK(om > 0.99f && cm < 0.01f, "centro: objeto (%.2f, %.2f)", om, cm);
        float far = P.shadow[10 * 160 + 10], cmf = P.catcher_matte[10 * 160 + 10];
        CHECK(cmf > 0.99f && far > 0.97f, "longe do cubo: catcher sem sombra (%.3f)", far);
        // edge pixels of the cube get fractional coverage
        int frac = 0;
        for (int p = 0; p < 160 * 160; p++) frac += P.object_matte[p] > 0.05f && P.object_matte[p] < 0.95f;
        CHECK(frac > 20, "borda com antialias: %d pixels", frac);
        rl_passes_free(&P);
    }
    // a slanted sun: the shadow falls beside the cube, visible to the camera
    s.objects[li].rot = v3(0.6f, 0, 0);
    scene_update_world(&s);
    ok = render_layers_passes(&s, 160, 160, RLP_SHADOW | RLP_CATCHER_MATTE | RLP_OBJECT_MATTE, NULL, NULL, &P);
    if (ok) {
        float minsh = 1;
        for (int p = 0; p < 160 * 160; p++)
            if (P.catcher_matte[p] > 0.99f) minsh = fminf(minsh, P.shadow[p]);
        printf("  sol inclinado: sombra mínima no catcher %.3f\n", minsh);
        CHECK(minsh < 0.3f, "sombra do cubo no catcher (%.3f)", minsh);
        rl_passes_free(&P);
    }
    // view layers: a collection excluded / held out
    ViewLayers* v = view_layers_ensure(&s);
    view_layers_tracking_presets(v);
    CHECK(v->count == 3, "predefinições: %d camadas", v->count);
    view_layer_apply(&s, &v->layers[1]); // Characters: the catchers held out
    CHECK(s.objects[pl].rl_holdout && !s.objects[cube].rl_holdout, "personagens: o catcher é holdout");
    view_layer_apply(&s, NULL);
    CHECK(!s.objects[pl].rl_holdout, "camada desfeita");
    scene_clear(&s);
}

static const CompClip* trk_clip_cb(void* user, const char* name, int frame) {
    (void)name, (void)frame;
    return user;
}

static void test_track_composite_node(void) {
    printf("tracking: node Mesclar com o clipe\n");
    const int W = 64, H = 48;
    float* plate = malloc(sizeof(float) * 4 * W * H);
    for (int p = 0; p < W * H; p++) plate[p * 4] = 0.5f, plate[p * 4 + 1] = 0.4f, plate[p * 4 + 2] = 0.3f, plate[p * 4 + 3] = 1;
    CompClip cl;
    memset(&cl, 0, sizeof cl);
    cl.width = W, cl.height = H, cl.rgba = plate, cl.revision = 1;
    cl.focal = 60, cl.cx = W * 0.5f, cl.cy = H * 0.5f;
    cl.white[0] = cl.white[1] = cl.white[2] = 1;
    float* comb = malloc(sizeof(float) * 3 * W * H);
    float* matte = malloc(sizeof(float) * W * H);
    float* shadow = malloc(sizeof(float) * W * H);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int p = y * W + x;
            comb[p * 3] = comb[p * 3 + 1] = comb[p * 3 + 2] = 0.9f;
            matte[p] = x < W / 2 ? 1.0f : 0.0f;  // the CG on the left half (rows from the top)
            shadow[p] = y < H / 2 ? 0.5f : 1.0f; // a shadow on the top half
        }
    CompPasses ps;
    memset(&ps, 0, sizeof ps);
    ps.width = W, ps.height = H, ps.combined = comb, ps.object_matte = matte, ps.shadow = shadow, ps.revision = 7;
    NodeTree t;
    nodetree_init(&t);
    int rl = nodetree_add_node(&t, CMP_NODE_RLAYERS, -300, 0);
    int tc = nodetree_add_node(&t, CMP_NODE_TRACK_COMPOSITE, 0, 0);
    int go = nodetree_add_node(&t, CMP_NODE_GROUP_OUTPUT, 300, 0);
    snprintf(t.nodes[tc].image, sizeof t.nodes[tc].image, "clip");
    nodetree_link(&t, rl, CMP_RL_IMAGE, tc, 0);
    nodetree_link(&t, rl, CMP_RL_OBJECT_MATTE, tc, 1);
    nodetree_link(&t, rl, CMP_RL_SHADOW, tc, 2);
    nodetree_link(&t, tc, 0, go, 0);
    t.nodes[tc].in[5][0] = 0; // no grain (exact values)
    t.nodes[tc].in[8][0] = 0; // no lens
    Compositor* cp = comp_create();
    CompInput in;
    memset(&in, 0, sizeof in);
    in.passes = &ps;
    in.render_w = W, in.render_h = H;
    in.clip = trk_clip_cb;
    in.clip_user = &cl;
    CompImage out, view;
    memset(&out, 0, sizeof out);
    memset(&view, 0, sizeof view);
    char err[256] = "";
    bool ok = comp_evaluate(cp, &t, &in, &out, &view, err, sizeof err);
    CHECK(ok && out.rgba, "avaliado: %s", err);
    if (ok && out.rgba) {
        // rows of the result from the bottom: top-left (y = H-1) is CG, top-right plate * 0.5, bottom-right plate
        const float* tl = out.rgba + ((size_t)(H - 5) * W + 5) * 4;
        const float* tr = out.rgba + ((size_t)(H - 5) * W + W - 5) * 4;
        const float* br = out.rgba + ((size_t)5 * W + W - 5) * 4;
        CHECK(fabsf(tl[0] - 0.9f) < 0.01f, "CG à esquerda (%.3f)", tl[0]);
        CHECK(fabsf(tr[0] - 0.25f) < 0.01f, "clipe com sombra (%.3f = 0,25)", tr[0]);
        CHECK(fabsf(br[0] - 0.5f) < 0.01f, "clipe sem sombra (%.3f)", br[0]);
    }
    free(out.rgba), free(view.rgba);
    comp_free(cp);
    free(plate), free(comb), free(matte), free(shadow);
}

// B2 (the quality of the solve, as the RealScan's): a burst of bad markers on frames 30-40 left out with Excluir trecho
// In-Out, and tracks with a big error hidden with Excluir pontos acima de N px. The solve gets better (or stays), the
// frames left out get no camera and are not "unsolved", the stretches go and come back through the .tlend.
static void test_track_quality(void) {
    printf("tracking: qualidade da solução (excluir trecho e pontos)\n");
    static TrkTruth T;
    MovieClip c;
    SolveReport r;
    SolveSettings s;
    // 1. a stretch with every marker off by 3-6 px
    trk_rng = 41;
    trk_synth(&c, &T, 1280, 720, 80, 1000, 0, false, 0.25, 220, 0);
    c.camera.focal_mm = 1000.0f * 36.0f / 1280.0f;
    for (int i = 0; i < c.track_count; i++)
        for (int k = 0; k < c.tracks[i].marker_count; k++) {
            TrackMarker* m = &c.tracks[i].markers[k];
            if (m->frame < 30 || m->frame > 40) continue;
            double a = trk_uniform() * 2 * M_PI, d = 3 + 3 * trk_uniform();
            m->pos[0] += (float)(d * cos(a) / 1280.0), m->pos[1] += (float)(d * sin(a) / 720.0);
        }
    solve_settings_default(&s);
    s.refine_focal = s.refine_k1 = s.refine_k2 = false;
    s.outlier_px = 50; // the bad markers stay in the solve (the case the user cleans by hand)
    bool ok = track_solve(&c, &s, NULL, &r);
    float e1 = r.error;
    double in_e = 0, out_e = 0;
    int in_n = 0, out_n = 0;
    for (int i = 0; i < c.objects[0].cam_count; i++) {
        const ReconCamera* rc = &c.objects[0].cams[i];
        if (rc->frame >= 30 && rc->frame <= 40) in_e += rc->error, in_n++;
        else out_e += rc->error, out_n++;
    }
    in_e /= in_n ? in_n : 1, out_e /= out_n ? out_n : 1;
    printf("  com o trecho ruim: %.3f px (quadros 30-40 %.3f px, os outros %.3f px)\n", e1, in_e, out_e);
    CHECK(ok && in_e > 2 * out_e, "o erro por quadro mostra o trecho ruim (%.3f contra %.3f px)", in_e, out_e);
    CHECK(clip_exclude_range(&c, 30, 40, true) && c.excl_count == 1, "excluir o trecho 30-40");
    CHECK(clip_exclude_range(&c, 60, 62, true) && clip_exclude_range(&c, 60, 62, false) && c.excl_count == 1,
          "incluir de volta um trecho excluído");
    CHECK(clip_exclude_range(&c, 35, 50, true) && clip_exclude_range(&c, 41, 50, false) && c.excl_count == 1 &&
              c.excl[0][0] == 30 && c.excl[0][1] == 40,
          "trechos juntados e cortados (%d: %d-%d)", c.excl_count, c.excl[0][0], c.excl[0][1]);
    CHECK(clip_frame_excluded(&c, 30) && clip_frame_excluded(&c, 40) && !clip_frame_excluded(&c, 29) && !clip_frame_excluded(&c, 41),
          "quadros dentro e fora do trecho");
    ok = track_solve(&c, &s, NULL, &r);
    double pe = trk_path_error(&c, 0, &T);
    int inside = 0;
    for (int f = 30; f <= 40; f++) inside += clip_object_camera(&c.objects[0], f) != NULL;
    int ur[8][2];
    int nu = track_unsolved_ranges(&c, 0, ur, 8, NULL, 0);
    char urs[96] = "";
    track_ranges_text((const int(*)[2])ur, nu < 8 ? nu : 8, urs, sizeof urs);
    printf("  sem o trecho: %.3f px, %d quadros resolvidos, trajetória %.5f, sem solução: %s\n", r.error, r.cameras, pe, urs);
    CHECK(ok && r.error <= e1 && r.error < 0.5f, "a solução melhora sem o trecho (%.3f <= %.3f px)", r.error, e1);
    CHECK(inside == 0, "os quadros excluídos ficam fora da solução (%d com câmera)", inside);
    CHECK(r.cameras >= 66, "os outros quadros continuam resolvidos (%d de 69)", r.cameras);
    bool excl_listed = false;
    for (int k = 0; k < nu && k < 8; k++) excl_listed |= ur[k][1] >= 30 && ur[k][0] <= 40;
    CHECK(!excl_listed, "o trecho excluído não conta como sem solução (%s)", nu ? urs : "nenhum");
    CHECK(pe < 0.01, "trajetória (erro relativo %.4f)", pe);
    // the stretches go and come back through the .tlend
    {
        static Scene sc;
        memset(&sc, 0, sizeof sc);
        scene_init_empty(&sc);
        sc.tracking = tracking_ensure(&sc);
        bool io_ok = false;
        if (sc.tracking) {
            sc.tracking->clips = calloc(1, sizeof(MovieClip));
            clip_copy(&sc.tracking->clips[0], &c);
            sc.tracking->clip_count = sc.tracking->clip_cap = 1;
            sc.tracking->active_clip = 0;
            clip_exclude_range(&sc.tracking->clips[0], 70, 72, true);
            char fp[256];
            snprintf(fp, sizeof fp, "%s/excl.txt", TRK_DIR);
            FILE* f = fopen(fp, "wb");
            if (f) {
                tracking_save_tlend(f, &sc, fp);
                fclose(f);
            }
            static Scene ld;
            memset(&ld, 0, sizeof ld);
            scene_init_empty(&ld);
            f = fopen(fp, "rb");
            size_t cap = 4096;
            char* line = malloc(cap);
            if (f && line && fgets(line, (int)cap, f)) {
                line[strcspn(line, "\r\n")] = 0;
                io_ok = tracking_load_tlend(f, &line, &cap, &ld, fp) && ld.tracking && ld.tracking->clip_count == 1 &&
                        ld.tracking->clips[0].excl_count == 2 && ld.tracking->clips[0].excl[0][0] == 30 &&
                        ld.tracking->clips[0].excl[0][1] == 40 && ld.tracking->clips[0].excl[1][0] == 70 &&
                        ld.tracking->clips[0].excl[1][1] == 72;
            }
            free(line);
            if (f) fclose(f);
            scene_clear(&ld);
        }
        CHECK(io_ok, "os trechos excluídos vão e voltam no .tlend");
        scene_clear(&sc);
    }
    { // B3: the dense flag in the .tlend
        int cnt;
        int on = trk_dense_io(&c, true, false, &cnt);
        CHECK(on == 3 && cnt == 777, "rastreio denso ligado: gravado (\" dense 1\") e volta ligado (%d, pontos %d)", on, cnt);
        int off = trk_dense_io(&c, false, false, &cnt);
        CHECK(off == 0 && cnt == 777, "rastreio denso desligado: sem o \" dense 1\" e volta desligado (%d, pontos %d)", off, cnt);
        int old = trk_dense_io(&c, true, true, &cnt);
        CHECK(old == 0 && cnt == 777, "arquivo antigo (sem o \" dense 1\"): volta desligado, o resto da linha lido (%d, pontos %d)",
              old, cnt);
    }
    clip_free(&c);
    // 2. tracks that wander (4 px of noise per marker) hidden by their error, then solved again
    trk_rng = 42;
    trk_synth(&c, &T, 1280, 720, 80, 1000, 0, false, 0.25, 220, 0);
    c.camera.focal_mm = 1000.0f * 36.0f / 1280.0f;
    int bad = 0;
    for (int i = 0; i < c.track_count && bad < 20; i += 7, bad++) {
        MovieTrack* t = &c.tracks[i];
        snprintf(t->name, sizeof t->name, "ruim_%d", bad);
        for (int k = 0; k < t->marker_count; k++)
            t->markers[k].pos[0] += (float)(4 * trk_gauss() / 1280.0), t->markers[k].pos[1] += (float)(4 * trk_gauss() / 720.0);
    }
    ok = track_solve(&c, &s, NULL, &r);
    e1 = r.error;
    int hidden = clip_tracks_hide_above(&c, 0, 1.0f), bad_hidden = 0, good_hidden = 0;
    for (int i = 0; i < c.track_count; i++) {
        if (!(c.tracks[i].flags & TRACK_HIDDEN)) continue;
        if (strncmp(c.tracks[i].name, "ruim_", 5) == 0) bad_hidden++;
        else good_hidden++;
    }
    bool ok2 = track_solve(&c, &s, NULL, &r);
    int hidden_bundles = 0;
    for (int i = 0; i < c.track_count; i++) hidden_bundles += (c.tracks[i].flags & TRACK_HIDDEN) && (c.tracks[i].flags & TRACK_HAS_BUNDLE);
    printf("  pontos ruins: %.3f px; %d ocultos acima de 1 px (%d dos %d ruins, %d bons); de novo %.3f px\n", e1, hidden, bad_hidden,
           bad, good_hidden, r.error);
    CHECK(ok && bad_hidden >= bad - 2 && good_hidden <= 3, "os pontos acima de 1 px são os ruins (%d de %d, %d bons)", bad_hidden, bad,
          good_hidden);
    CHECK(ok2 && r.error < e1 && r.error < 0.5f, "a solução melhora sem eles (%.3f < %.3f px)", r.error, e1);
    CHECK(hidden_bundles == 0, "os ocultos ficam fora da solução (%d com ponto 3D)", hidden_bundles);
    clip_free(&c);
}

// A camera that stays put and turns by `turn_deg` in all (a pan about the vertical): markers of points 30 m away.
static void trk_synth_still(MovieClip* c, int w, int h, int frames, double f, double turn_deg, double noise, int npts) {
    clip_init(c, "parada");
    c->width = w, c->height = h, c->frames = frames;
    static double R[200][9];
    for (int i = 0; i < frames; i++) {
        double a = turn_deg * M_PI / 180.0 * ((double)i / (frames - 1) - 0.5);
        trk_look(dv3(0, 0, 0), dv3(10 * sin(a), 0.3, 10 * cos(a)), 0, R[i]);
    }
    TkIntrinsics K = { { f, w * 0.5, h * 0.5, 0, 0, 0 } };
    for (int p = 0; p < npts; p++) {
        dvec3 X = dv3_scale(dv3_norm(dv3(trk_uniform() * 2 - 1, (trk_uniform() * 2 - 1) * 0.6, 1)), 30);
        int t = -1;
        for (int i = 0; i < frames; i++) {
            double uu, vv;
            if (!tk_project(&K, m3_mul_v(R[i], X), &uu, &vv) || uu < 4 || vv < 4 || uu > w - 4 || vv > h - 4) continue;
            uu += noise * trk_gauss(), vv += noise * trk_gauss();
            float pos[2] = { (float)(uu / w), (float)(1 - vv / h) };
            if (t < 0) {
                t = clip_track_add(c, 0, pos, i + 1);
                continue;
            }
            TrackMarker m;
            memset(&m, 0, sizeof m);
            m.frame = i + 1;
            m.pos[0] = pos[0], m.pos[1] = pos[1];
            m.flags = MARKER_TRACKED;
            clip_track_set_marker(&c->tracks[t], &m);
        }
    }
}

// The camera that doesn't move (the user's reference video: a still phone, a person walking): the solve says tripod
// mode and that the focal length could not be measured, and keeps the initial one (the unknown stays unknown, a given
// one stays); a shot with parallax stays as it was (no warning, the focal measured).
static void test_track_tripod_focal(void) {
    printf("tracking: câmera parada (tripé) e a focal não medida\n");
    MovieClip c;
    SolveReport r;
    SolveSettings s;
    // 1. still, turning 0.4 degree, focal unknown
    trk_rng = 61;
    trk_synth_still(&c, 1080, 1920, 120, 1450, 0.4, 0.2, 200);
    c.camera.focal_mm = 0;
    float f_init = clip_focal_px(&c);
    solve_settings_default(&s);
    bool ok = track_solve(&c, &s, NULL, &r);
    printf("  parada, focal desconhecida: %s\n  focal %.1f px (inicial %.1f, verdade 1450), giro %.2f°, focal_mm do clipe %.2f\n",
           r.message, r.focal_px, f_init, r.rotation_deg, c.camera.focal_mm);
    CHECK(ok && r.tripod, "modo tripé detectado");
    CHECK(r.focal_note == TRACK_FOCAL_TRIPOD && c.objects[0].focal_note == TRACK_FOCAL_TRIPOD, "a focal fica como não medida (%d)",
          r.focal_note);
    CHECK(fabsf(r.focal_px - f_init) < 0.01f, "a focal fica a inicial (%.1f = %.1f), não uma estimada", r.focal_px, f_init);
    CHECK(c.camera.focal_mm == 0.0f, "a focal do clipe continua desconhecida (%.2f mm)", c.camera.focal_mm);
    CHECK(fabsf(c.camera.k[0]) < 1e-6f && fabsf(c.camera.k[1]) < 1e-6f, "nem a distorção é estimada sem base (k1 %.4f k2 %.4f)",
          c.camera.k[0], c.camera.k[1]);
    CHECK(strstr(r.message, "Câmera parada ou só girando (modo tripé") != NULL, "a mensagem diz que é tripé");
    float turn = 0;
    CHECK(track_object_tripod(&c, 0, &turn) && turn > 0.2f && turn < 2.0f, "o painel reconhece o tripé (giro %.2f°, verdade 0,4)", turn);
    CHECK(r.error < 0.5f, "erro %.3f px", r.error);
    clip_free(&c);
    // 2. still with the focal the user gave: kept (even with Refine focal on)
    trk_rng = 62;
    trk_synth_still(&c, 1080, 1920, 120, 1450, 0.4, 0.2, 200);
    clip_set_focal_px(&c, 1450);
    float given = c.camera.focal_mm;
    solve_settings_default(&s);
    ok = track_solve(&c, &s, NULL, &r);
    printf("  parada, focal dada: focal %.1f px, %.3f mm (dada %.3f mm)\n", r.focal_px, c.camera.focal_mm, given);
    CHECK(ok && r.tripod && r.focal_note == TRACK_FOCAL_TRIPOD, "tripé com a focal dada");
    CHECK(fabsf(c.camera.focal_mm - given) < 1e-4f && fabsf(r.focal_px - 1450) < 0.5f, "a focal dada fica (%.1f px)", r.focal_px);
    clip_free(&c);
    // 3. a pan of 40 degrees with the focal given: tripod, but the focal is not touched as "unmeasured"
    trk_rng = 63;
    trk_synth_still(&c, 1280, 720, 80, 900, 40, 0.2, 260);
    clip_set_focal_px(&c, 900);
    solve_settings_default(&s);
    s.refine_k1 = s.refine_k2 = false;
    ok = track_solve(&c, &s, NULL, &r);
    printf("  panorâmica de 40°: %s\n", r.message);
    CHECK(ok && r.tripod && r.focal_note == TRACK_FOCAL_MEASURED && r.rotation_deg > 35, "panorâmica: tripé, giro %.1f°, focal medida",
          r.rotation_deg);
    CHECK(strstr(r.message, "Câmera só girando (modo tripé") != NULL, "a mensagem diz que é tripé");
    clip_free(&c);
    // 4. with parallax and the focal unknown: as before (no warning, the focal measured)
    static TrkTruth T;
    trk_rng = 2;
    trk_synth(&c, &T, 1280, 720, 80, 1150, 0, false, 0.2, 220, 0);
    c.camera.focal_mm = 0;
    solve_settings_default(&s);
    s.refine_k1 = s.refine_k2 = false;
    ok = track_solve(&c, &s, NULL, &r);
    printf("  com paralaxe: %s; focal %.1f px (verdade 1150)\n", r.message, r.focal_px);
    CHECK(ok && !r.tripod && r.focal_note == TRACK_FOCAL_MEASURED && !strstr(r.message, "trip"), "com paralaxe: sem aviso");
    CHECK(fabsf(r.focal_px - 1150) / 1150 < 0.02f && c.camera.focal_mm > 0, "com paralaxe a focal é medida (%.1f)", r.focal_px);
    clip_free(&c);
}

// Track names: the smallest free number (as before the one-pass search), and thousands of tracks fast (the
// automatic tracking adds them one by one; the search was quadratic in each: 20 s on the 4K corridor)
static void test_track_names(void) {
    printf("tracking: nomes dos trackers\n");
    MovieClip c;
    clip_init(&c, "nomes");
    c.width = 640, c.height = 360, c.frames = 10;
    float pos[2] = { 0.5f, 0.5f };
    for (int i = 0; i < 5; i++) clip_track_add(&c, 0, pos, 1);
    CHECK(c.track_count == 5 && strcmp(c.tracks[0].name, "Track") == 0 && strcmp(c.tracks[4].name, "Track.004") == 0,
          "nomes em ordem: %s ... %s", c.tracks[0].name, c.tracks[c.track_count - 1].name);
    clip_track_remove(&c, 2); // Track.002 goes
    clip_track_add(&c, 0, pos, 1);
    CHECK(strcmp(c.tracks[c.track_count - 1].name, "Track.002") == 0, "o número livre volta: %s",
          c.tracks[c.track_count - 1].name);
    clip_track_remove(&c, 0); // Track goes
    clip_track_add(&c, 0, pos, 1);
    CHECK(strcmp(c.tracks[c.track_count - 1].name, "Track") == 0, "o nome sem número volta: %s",
          c.tracks[c.track_count - 1].name);
    double t0 = tl_time_seconds();
    for (int i = 0; i < 4000; i++) clip_track_add(&c, 0, pos, 1);
    double dt = tl_time_seconds() - t0;
    printf("  4000 trackers novos em %.3f s; o último: %s\n", dt, c.tracks[c.track_count - 1].name);
    CHECK(strcmp(c.tracks[c.track_count - 1].name, "Track.4004") == 0, "numeração seguida: %s",
          c.tracks[c.track_count - 1].name);
    CHECK(dt < 10.0, "4000 trackers em %.3f s (a busca era quadrática: minutos)", dt);
    clip_free(&c);
}

// --- B1: rolling shutter, p1 p2 and priors in the solve, with a known truth -------------------------------------------

// The camera of a continuous time i (frames, the middle line's): a walk sideways and forward turning to the left and
// right with a hand-held shake (the rolling shutter shows on turns whose speed changes: a still structure cannot
// take it in).
static void trk_rs_pose(double i, int frames, double* R, dvec3* C) {
    double u = i / (frames - 1);
    *C = dv3(-1.6 + 3.2 * u, 0.25 * sin(u * 4), 0.8 * u);
    trk_look(*C, dv3(2.5 * sin(u * 3) + 0.8 * sin(u * 17), 0.3 + 0.6 * sin(u * 13), 10), 0.03 * sin(u * 6) + 0.02 * sin(u * 11), R);
}

// Markers of random points through a rolling shutter: each marker is where the point lands when its line is read
// (the line depends on the landing itself: a few passes), through the Brown lens K; truth: the middle lines' poses.
static void trk_synth_rs(MovieClip* c, TrkTruth* T, int w, int h, int frames, const TkIntrinsics* K, double readout,
                         int axis, double noise, int npts) {
    clip_init(c, "rolling");
    c->width = w, c->height = h, c->frames = frames, c->fps = 30.0f;
    T->frames = frames;
    for (int i = 0; i < frames; i++) trk_rs_pose(i, frames, T->R[i], &T->C[i]);
    for (int p = 0; p < npts; p++) {
        dvec3 X = dv3(-6 + 12 * trk_uniform(), -2.5 + 5 * trk_uniform(), 5 + 10 * trk_uniform());
        int start = (int)(trk_uniform() * frames * 0.5), len = 18 + (int)(trk_uniform() * frames);
        int t = -1;
        for (int i = start; i < frames && i < start + len; i++) {
            double uu = w * 0.5, vv = h * 0.5;
            bool in = true;
            for (int pass = 0; pass < 6 && in; pass++) {
                double tau = tk_line_time(readout, axis, uu, vv, w, h), R[9];
                dvec3 C;
                trk_rs_pose(i + tau, frames, R, &C);
                in = tk_project(K, m3_mul_v(R, dv3_sub(X, C)), &uu, &vv);
            }
            if (!in || uu < 4 || vv < 4 || uu > w - 4 || vv > h - 4) continue;
            uu += noise * trk_gauss(), vv += noise * trk_gauss();
            float pos[2] = { (float)(uu / w), (float)(1 - vv / h) };
            if (t < 0) {
                t = clip_track_add(c, 0, pos, i + 1);
                continue;
            }
            TrackMarker m;
            memset(&m, 0, sizeof m);
            m.frame = i + 1;
            m.pos[0] = pos[0], m.pos[1] = pos[1];
            m.flags = MARKER_TRACKED;
            clip_track_set_marker(&c->tracks[t], &m);
        }
    }
}

// The solved cameras against the truth in the world itself (no similarity: the pose priors give the world): the RMS
// distance of the centers and the worst rotation.
static void trk_world_error(const MovieClip* c, const TrkTruth* T, double* pos_rms, double* rot_max) {
    const TrackObject* o = &c->objects[0];
    double s = 0, worst = 0;
    int n = 0;
    for (int i = 0; i < o->cam_count; i++) {
        const ReconCamera* rc = &o->cams[i];
        int f = rc->frame - 1;
        if (f < 0 || f >= T->frames) continue;
        double R[9], Tt[9], D[9];
        for (int k = 0; k < 9; k++) R[k] = rc->R[k];
        dvec3 C = dv3_scale(m3t_mul_v(R, dv3(rc->t.x, rc->t.y, rc->t.z)), -1);
        dvec3 e = dv3_sub(C, T->C[f]);
        s += dv3_dot(e, e), n++;
        m3_transpose(T->R[f], Tt);
        m3_mul(R, Tt, D);
        worst = fmax(worst, dv3_len(m3_log(D)) * 180.0 / M_PI);
    }
    *pos_rms = n ? sqrt(s / n) : 1e9;
    *rot_max = worst;
}

// The heap left full of v (what freed buffers leave for the next malloc): uninitialized memory then shows.
static void trk_heap_junk(double v) {
    for (int k = 0; k < 8; k++) {
        double* junk = malloc(sizeof(double) * 300000);
        if (!junk) return;
        for (int q = 0; q < 300000; q++) junk[q] = v * (q % 7 + 1);
        free(junk);
    }
}

// How far two solves of the same clip are apart: the camera object's poses and errors, the bundles, the lens (0: the
// same solution; 1e9 when the solved frames or bundles differ).
static double trk_solution_diff(const MovieClip* a, const MovieClip* b) {
    const TrackObject *oa = &a->objects[0], *ob = &b->objects[0];
    if (oa->cam_count != ob->cam_count || a->track_count != b->track_count) return 1e9;
    double d = fabs(a->camera.focal_mm - b->camera.focal_mm);
    for (int k = 0; k < 3; k++) d = fmax(d, fabs(a->camera.k[k] - b->camera.k[k]));
    d = fmax(d, fabs(a->camera.rolling_s - b->camera.rolling_s));
    for (int i = 0; i < oa->cam_count; i++) {
        if (oa->cams[i].frame != ob->cams[i].frame) return 1e9;
        for (int k = 0; k < 9; k++) d = fmax(d, fabs(oa->cams[i].R[k] - ob->cams[i].R[k]));
        d = fmax(d, fabs(oa->cams[i].t.x - ob->cams[i].t.x));
        d = fmax(d, fabs(oa->cams[i].t.y - ob->cams[i].t.y));
        d = fmax(d, fabs(oa->cams[i].t.z - ob->cams[i].t.z));
        d = fmax(d, fabs(oa->cams[i].error - ob->cams[i].error));
    }
    for (int i = 0; i < a->track_count; i++) {
        const MovieTrack *ta = &a->tracks[i], *tb = &b->tracks[i];
        if ((ta->flags & TRACK_HAS_BUNDLE) != (tb->flags & TRACK_HAS_BUNDLE)) return 1e9;
        if (!(ta->flags & TRACK_HAS_BUNDLE)) continue;
        d = fmax(d, fabs(ta->bundle.x - tb->bundle.x));
        d = fmax(d, fabs(ta->bundle.y - tb->bundle.y));
        d = fmax(d, fabs(ta->bundle.z - tb->bundle.z));
    }
    return d;
}

static void test_track_rolling_lens(void) {
    printf("tracking: rolling shutter, p1 p2 e priors no solve (B1)\n");
    static TrkTruth T;
    MovieClip c;
    SolveReport r;
    SolveSettings s;
    const double fps = 30.0, readout_s = 0.018, readout = readout_s * fps; // the RealScan's synthetic takes: 18 ms
    TkIntrinsics K;
    memset(&K, 0, sizeof K);
    K.v[TKI_F] = 1000, K.v[TKI_CX] = 640, K.v[TKI_CY] = 360;
    // 1. the clip's read-out time known, the lens known: global shutter against the rolling shutter in the solve
    double e_glob = 0, path_glob = 0, path_rs = 0;
    for (int pass = 0; pass < 2; pass++) {
        trk_rng = 71;
        trk_synth_rs(&c, &T, 1280, 720, 90, &K, readout, ROLL_ROWS_TOP, 0.2, 240);
        clip_set_focal_px(&c, 1000);
        c.camera.rolling_s = (float)readout_s, c.camera.rolling_axis = ROLL_ROWS_TOP;
        solve_settings_default(&s);
        s.refine_focal = s.refine_k1 = s.refine_k2 = false;
        s.rolling = pass == 0 ? -1 : 1;
        bool ok = track_solve(&c, &s, NULL, &r);
        double pe = trk_path_error(&c, 0, &T);
        float re = track_solve_error(&c, 0);
        printf("  leitura conhecida (18 ms), %s: %s; trajetória %.5f, erro recalculado %.3f\n",
               pass == 0 ? "obturador global" : "rolling shutter no solve", r.message, pe, re);
        if (pass == 0) e_glob = r.error, path_glob = pe;
        else {
            path_rs = pe;
            CHECK(ok && r.error < 0.3f, "com o rolling shutter: erro %.3f px (ruído 0,2; global %.3f)", r.error, e_glob);
            CHECK(r.error < 0.8 * e_glob, "o rolling shutter baixa o erro (%.3f contra %.3f px)", r.error, e_glob);
            CHECK(path_rs < 0.5 * path_glob && path_rs < 0.003, "trajetória com o rolling shutter %.5f (global %.5f)", path_rs,
                  path_glob);
            CHECK(fabsf(re - r.error) < 0.05f, "track_project com o rolling shutter: %.3f = %.3f px", re, r.error);
            CHECK(fabsf(r.rolling_s - (float)readout_s) < 1e-6f && !r.rolling_estimated, "a leitura do clipe fica (%.4f s)", r.rolling_s);
        }
        clip_free(&c);
    }
    // 2. the read-out time unknown: estimated (time and direction), landscape and portrait (the sensor's lines are the
    // video's columns, from the right), the focal unknown too
    for (int pass = 0; pass < 2; pass++) {
        bool portrait = pass == 1;
        int w = portrait ? 720 : 1280, h = portrait ? 1280 : 720, axis = portrait ? ROLL_COLS_RIGHT : ROLL_ROWS_TOP;
        TkIntrinsics Kp = K;
        Kp.v[TKI_CX] = w * 0.5, Kp.v[TKI_CY] = h * 0.5;
        trk_rng = 72 + pass;
        trk_synth_rs(&c, &T, w, h, 90, &Kp, readout, axis, 0.2, 260);
        c.camera.focal_mm = 0;
        solve_settings_default(&s);
        s.refine_k1 = s.refine_k2 = false;
        double t0 = tl_time_seconds();
        bool ok = track_solve(&c, &s, NULL, &r);
        double pe = trk_path_error(&c, 0, &T);
        printf("  leitura desconhecida, %s: %s\n    focal %.1f (verdade 1000), leitura %.1f ms sentido %d (verdade 18, %d), trajetória %.5f, %.1f s\n",
               portrait ? "retrato" : "paisagem", r.message, r.focal_px, r.rolling_s * 1000, r.rolling_axis, axis, pe,
               tl_time_seconds() - t0);
        CHECK(ok && r.rolling_estimated && r.rolling_axis == axis && fabsf(r.rolling_s * 1000 - 18) <= 6.5f,
              "%s: leitura estimada %.1f ms, sentido %d (verdade 18 ms, %d)", portrait ? "retrato" : "paisagem", r.rolling_s * 1000,
              r.rolling_axis, axis);
        CHECK(fabsf(c.camera.rolling_s - r.rolling_s) < 1e-6f && c.camera.rolling_axis == axis, "a leitura estimada vai para o clipe");
        CHECK(fabsf(r.focal_px - 1000) < 15, "%s: focal %.1f (verdade 1000)", portrait ? "retrato" : "paisagem", r.focal_px);
        CHECK(r.error < 0.3f && pe < 0.003, "%s: erro %.3f px, trajetória %.5f", portrait ? "retrato" : "paisagem", r.error, pe);
        CHECK(strstr(r.message, "Rolling shutter estimado") != NULL, "a mensagem diz a leitura estimada");
        clip_free(&c);
    }
    // 3. a global shutter clip: no rolling shutter invented
    trk_rng = 74;
    trk_synth_rs(&c, &T, 1280, 720, 90, &K, 0, ROLL_ROWS_TOP, 0.2, 240);
    clip_set_focal_px(&c, 1000);
    solve_settings_default(&s);
    s.refine_k1 = s.refine_k2 = false;
    bool ok = track_solve(&c, &s, NULL, &r);
    printf("  obturador global: %s\n", r.message);
    CHECK(ok && !r.rolling_estimated && c.camera.rolling_s == 0.0f, "sem rolling shutter na filmagem: nenhum estimado (%.1f ms)",
          r.rolling_s * 1000);
    clip_free(&c);
    // 4. Brown's tangential p1 p2 in the adjustment (a phone's lens, a little off center)
    TkIntrinsics Kb = K;
    Kb.v[TKI_K1] = -0.06, Kb.v[TKI_K2] = 0.02, Kb.v[TKI_P1] = 0.0015, Kb.v[TKI_P2] = -0.0010;
    Kb.v[TKI_CX] = 641.7, Kb.v[TKI_CY] = 357.8;
    float e_nop = 0;
    for (int pass = 0; pass < 2; pass++) {
        trk_rng = 75;
        trk_synth_rs(&c, &T, 1280, 720, 90, &Kb, 0, ROLL_ROWS_TOP, 0.15, 280);
        clip_set_focal_px(&c, 1000);
        c.camera.model = LENS_BROWN;
        c.camera.principal[0] = 641.7f, c.camera.principal[1] = 357.8f;
        solve_settings_default(&s);
        s.refine_tangential = pass == 1;
        ok = track_solve(&c, &s, NULL, &r);
        printf("  Brown %s p1 p2: %s; k1 %.4f k2 %.4f p1 %.5f p2 %.5f (verdade -0,06 0,02 0,0015 -0,0010)\n",
               pass ? "com" : "sem", r.message, c.camera.k[0], c.camera.k[1], c.camera.p[0], c.camera.p[1]);
        if (pass == 0) e_nop = r.error;
        else {
            // (k1 k2 and the center take in most of a small tangential term: the error barely moves, the lens is right)
            CHECK(ok && r.error < 0.25f && r.error <= e_nop + 0.002f, "p1 p2 no ajuste: erro %.3f px (sem eles %.3f)", r.error, e_nop);
            CHECK(fabsf(c.camera.p[0] - 0.0015f) < 0.0003f && fabsf(c.camera.p[1] + 0.0010f) < 0.0003f, "p1 %.5f p2 %.5f (verdade 0,0015 -0,0010)",
                  c.camera.p[0], c.camera.p[1]);
            CHECK(fabsf(c.camera.k[0] + 0.06f) < 0.01f, "k1 %.4f (verdade -0,06)", c.camera.k[0]);
            CHECK(fabsf(track_solve_error(&c, 0) - r.error) < 0.05f, "track_project com a lente Brown: %.3f = %.3f px",
                  track_solve_error(&c, 0), r.error);
        }
        clip_free(&c);
    }
    // 5. pose priors (an ARCore take: every 5th frame with a pose 0.5 degree / 2 cm off): the solve in their world,
    // metric, with the rolling shutter known
    trk_rng = 76;
    trk_synth_rs(&c, &T, 1280, 720, 90, &K, readout, ROLL_ROWS_TOP, 0.2, 240);
    clip_set_focal_px(&c, 1000);
    c.camera.rolling_s = (float)readout_s;
    static TrackPosePrior pri[40];
    int np = 0;
    for (int i = 0; i < 90 && np < 40; i += 5) {
        TrackPosePrior* q = &pri[np++];
        q->frame = i + 1;
        double dR[9], R[9];
        m3_from_rotvec(dv3(0.5 * M_PI / 180 * trk_gauss(), 0.5 * M_PI / 180 * trk_gauss(), 0.5 * M_PI / 180 * trk_gauss()), dR);
        m3_mul(dR, T.R[i], R);
        for (int k = 0; k < 9; k++) q->R[k] = (float)R[k];
        q->C = v3((float)(T.C[i].x + 0.02 * trk_gauss()), (float)(T.C[i].y + 0.02 * trk_gauss()), (float)(T.C[i].z + 0.02 * trk_gauss()));
    }
    solve_settings_default(&s);
    s.refine_k1 = s.refine_k2 = false;
    s.pose_priors = pri, s.pose_prior_count = np;
    ok = track_solve(&c, &s, NULL, &r);
    double prms, prot;
    trk_world_error(&c, &T, &prms, &prot);
    printf("  priors de pose: %s; %d usados; no mundo deles: centros a %.2f cm RMS, rotação pior %.3f°\n", r.message, r.priors_used,
           prms * 100, prot);
    CHECK(ok && r.priors_used == np, "priors usados %d de %d", r.priors_used, np);
    CHECK(prms < 0.015 && prot < 0.35, "câmera no mundo dos priors (métrica): %.2f cm, %.3f° (priors a 2 cm, 0,5°)", prms * 100, prot);
    CHECK(r.error < 0.3f, "com os priors: erro %.3f px", r.error);
    clip_free(&c);
    // 6. the lens prior holds a given focal (a tight one keeps the given 1040 against the truth 1000; without it the
    // adjustment finds the truth)
    for (int pass = 0; pass < 2; pass++) {
        trk_rng = 77;
        trk_synth_rs(&c, &T, 1280, 720, 90, &K, 0, ROLL_ROWS_TOP, 0.2, 240);
        clip_set_focal_px(&c, 1040);
        solve_settings_default(&s);
        s.refine_k1 = s.refine_k2 = false;
        s.rolling = -1;
        s.prior_focal = pass ? 0.0005f : 0.0f;
        ok = track_solve(&c, &s, NULL, &r);
        printf("  prior da focal %s: focal %.1f px\n", pass ? "apertado" : "desligado", r.focal_px);
        if (pass == 0) CHECK(ok && fabsf(r.focal_px - 1000) < 10, "sem prior a focal vai à verdade (%.1f)", r.focal_px);
        else CHECK(ok && r.focal_px > 1020, "com o prior a focal fica mais perto da dada que da verdade (%.1f)", r.focal_px);
        clip_free(&c);
    }
    // 7. regression (B1): an observation behind the camera adds nothing to the adjustment. Its W / Wk blocks were
    // left as malloc gave them and went into the Schur products: the corridor clip solved differently run to run.
    // The same problem with such an observation (on a heap left full of large numbers) and without it (on zeros), three
    // iterations (far from the convergence test, that the observation's constant cost moves), must end the same.
    {
        static TkCam cams0[3];
        static TkPoint pts0[41];
        static TkObs obs0[200];
        int nobs = 0;
        trk_rng = 78;
        for (int k = 0; k < 3; k++) {
            m3_identity(cams0[k].R);
            cams0[k].t = dv3(-(-0.5 + 0.5 * k), 0, 0);
            cams0[k].fixed = k == 0;
        }
        TkIntrinsics Kt = K;
        for (int j = 0; j < 40; j++) {
            dvec3 X = dv3(-2 + 4 * trk_uniform(), -1 + 2 * trk_uniform(), 4 + 4 * trk_uniform());
            for (int k = 0; k < 3; k++) {
                double u, v;
                if (!tk_project(&Kt, dv3_add(X, cams0[k].t), &u, &v)) continue;
                obs0[nobs++] = (TkObs){ k, j, u + 0.3 * trk_gauss(), v + 0.3 * trk_gauss(), 1.0, 0 };
            }
            pts0[j].X = dv3_add(X, dv3(0.05 * trk_gauss(), 0.05 * trk_gauss(), 0.05 * trk_gauss())); // off a little
        }
        pts0[40].X = dv3(0.2, 0.1, -3); // behind every camera, seen by the second one
        obs0[nobs] = (TkObs){ 1, 40, 700, 400, 1.0, 0 };
        TkCam ca[3], cb[3];
        TkPoint pa[41], pb[41];
        TkObs oa[200], ob[200];
        double fa = 0, fb = 0;
        for (int run = 0; run < 2; run++) {
            for (int k = 0; k < 8; k++) { // the heap left with large numbers, then with zeros (what freed buffers leave)
                double* junk = malloc(sizeof(double) * 300000);
                if (!junk) break;
                for (int q = 0; q < 300000; q++) junk[q] = run ? 0.0 : 1e30 * (q % 7 + 1);
                free(junk);
            }
            TkProblem P;
            memset(&P, 0, sizeof P);
            TkCam* cc = run ? cb : ca;
            TkPoint* pp = run ? pb : pa;
            TkObs* oo = run ? ob : oa;
            memcpy(cc, cams0, sizeof cams0), memcpy(pp, pts0, sizeof pts0), memcpy(oo, obs0, sizeof obs0);
            P.cams = cc, P.ncam = 3, P.pts = pp, P.npt = run ? 40 : 41, P.obs = oo, P.nobs = run ? nobs : nobs + 1;
            P.K = Kt, P.K.v[TKI_F] = 1010;
            P.refine[TKI_F] = true;
            P.huber = 1.5;
            TkBaResult br;
            tk_bundle_adjust(&P, 3, NULL, &br);
            if (run) fb = P.K.v[TKI_F];
            else fa = P.K.v[TKI_F];
        }
        double worst = fabs(fa - fb);
        for (int k = 0; k < 3; k++) worst = fmax(worst, dv3_len(dv3_sub(ca[k].t, cb[k].t)));
        for (int j = 0; j < 40; j++) worst = fmax(worst, dv3_len(dv3_sub(pa[j].X, pb[j].X)));
        printf("  BA com uma observação atrás da câmera: diferença máxima %.3g (focal %.4f / %.4f)\n", worst, fa, fb);
        CHECK(fabs(fb - 1010) > 0.01, "o ajuste sem a observação andou (focal %.4f de 1010)", fb);
        CHECK(isfinite(worst) && worst < 1e-6, "a observação atrás da câmera não mexe no ajuste (diferença %.3g)", worst);
    }
    // 8. regression (B1, the S23 clip solved in the process: 272, 243 and 237 of 272 frames run to run): the same clip
    // solved three times in one process, the heap left different each time, gives the same solution. The clip has
    // wrong markers (a tracker jumping to another corner for a while, as the real ones) so that observations land
    // behind cameras on the way, the focal and the rolling shutter unknown (every stage runs).
    {
        trk_rng = 79;
        MovieClip base;
        trk_synth_rs(&base, &T, 1280, 720, 90, &K, readout, ROLL_ROWS_TOP, 0.25, 240);
        for (int i = 0; i < base.track_count; i += 4) { // a quarter of the trackers slip for 8 frames
            MovieTrack* t = &base.tracks[i];
            for (int k = t->marker_count / 3; k < t->marker_count / 3 + 8 && k < t->marker_count; k++) {
                t->markers[k].pos[0] = (float)trk_uniform();
                t->markers[k].pos[1] = (float)trk_uniform();
            }
        }
        base.camera.focal_mm = 0;
        MovieClip runs[3];
        static const double junk[3] = { 1e30, 0.0, -3.7e12 };
        for (int k = 0; k < 3; k++) {
            clip_copy(&runs[k], &base);
            trk_heap_junk(junk[k]);
            solve_settings_default(&s);
            track_solve(&runs[k], &s, NULL, &r);
            printf("  rodada %d: %s\n", k + 1, r.message);
        }
        double d1 = trk_solution_diff(&runs[0], &runs[1]), d2 = trk_solution_diff(&runs[0], &runs[2]);
        CHECK(runs[0].objects[0].cam_count > 60, "o clipe com marcadores errados resolve (%d de 90)", runs[0].objects[0].cam_count);
        CHECK(d1 == 0 && d2 == 0, "três solves iguais no mesmo processo dão a mesma solução (diferenças %.3g e %.3g)", d1, d2);
        for (int k = 0; k < 3; k++) clip_free(&runs[k]);
        clip_free(&base);
    }
}

static void test_tracking_all(void) {
    io_make_dir(TRK_DIR);
    // TLENDER_TRACK_ONLY=solver|late|quality|tripod|rolling|match|klt|names|stab|look|passes|node|recon|e2e runs one part
    const char* only = getenv("TLENDER_TRACK_ONLY");
#define TRK_PART(name, fn) if (!only || strstr(only, name)) fn()
    TRK_PART("solver", test_track_solver_synthetic);
    TRK_PART("late", test_track_solver_late_start);
    TRK_PART("quality", test_track_quality);
    TRK_PART("tripod", test_track_tripod_focal);
    TRK_PART("rolling", test_track_rolling_lens);
    TRK_PART("match", test_track_camera_match);
    TRK_PART("klt", test_track_klt);
    TRK_PART("names", test_track_names);
    TRK_PART("stab", test_track_stabilization);
    TRK_PART("look", test_track_look_pieces);
    TRK_PART("passes", test_track_passes);
    TRK_PART("node", test_track_composite_node);
    TRK_PART("recon", test_track_recon_quality);
    TRK_PART("e2e", test_track_end_to_end);
#undef TRK_PART
}


// tlender_tests tracking-scene <first frame or video> <file.tlend>: the cube scene with the clip opened (the app's UI
// test: the Movie Clip Editor, Everything automatic)
static int tracking_scene(const char* clip, const char* out) {
    Scene s;
    scene_init_default(&s);
    char err[256] = "";
    int ci = clip_open(&s, clip, err, sizeof err);
    if (ci < 0) {
        printf("clipe: %s\n", err);
        return 1;
    }
    MovieClip* c = &s.tracking->clips[ci];
    s.frame_start = 1, s.frame_end = c->frames, s.frame_current = 1;
    s.render.res_x = c->width, s.render.res_y = c->height, s.render.res_percent = 100;
    View3D vw;
    view3d_init(&vw);
    bool ok = scene_save_file(&s, &vw, out, err, sizeof err);
    printf("%s: %s (%d x %d, %d quadros)\n", out, ok ? "ok" : err, c->width, c->height, c->frames);
    scene_clear(&s);
    return ok ? 0 : 1;
}
// tlender_tests tracking-auto <video> <file.tlend>: the chain of Tudo automático on a clip without the UI (track,
// solve, orient, the scene, the floor, the reconstruction, the light), with what it found: the solve, the frames left
// out, the orientation (the floor, the first camera's view) and the scene camera against the plate.
static int tracking_auto(const char* clip, const char* out) {
    static Scene s;
    scene_init_default(&s);
    char err[256] = "";
    // a .tlend of an earlier run: its clip and trackers, solved again (the tracking takes the longest)
    size_t cl = strlen(clip);
    bool again = cl > 6 && strcmp(clip + cl - 6, ".tlend") == 0;
    int ci = -1;
    if (again) {
        static Scene ld;
        View3D v0;
        if (!scene_load_file(&ld, &v0, clip, err, sizeof err) || !ld.tracking || ld.tracking->active_clip < 0) {
            printf("arquivo: %s\n", err);
            return 1;
        }
        s.tracking = ld.tracking;
        ld.tracking = NULL;
        scene_clear(&ld);
        ci = s.tracking->active_clip;
        MovieClip* c0 = &s.tracking->clips[ci];
        for (int o = 0; o < TL_TRACK_OBJECTS; o++) c0->objects[o].scene_object_name[0] = 0;
    } else {
        ci = clip_open(&s, clip, err, sizeof err);
    }
    if (ci < 0) {
        printf("clipe: %s\n", err);
        return 1;
    }
    MovieClip* c = &s.tracking->clips[ci];
    s.tracking->active_clip = ci;
    printf("clipe: %d x %d, %d quadros, %.3f fps, aspecto do pixel %.3f, início %d, deslocamento %d\n", c->width,
           c->height, c->frames, c->fps, c->camera.pixel_aspect, c->frame_start, c->frame_offset);
    double t0 = tl_time_seconds();
    if (!again) {
        AutoTrackSettings as;
        auto_track_defaults(&as);
        TrackRunStats st;
        // TLENDER_TRACK_LAST=<n>: only the first n frames (timing a long clip)
        const char* lastq = getenv("TLENDER_TRACK_LAST");
        int last = lastq && atoi(lastq) > 1 && atoi(lastq) < c->frames ? atoi(lastq) : c->frames;
        int made = track_auto(c, 0, 1, last, &as, NULL, &st);
        printf("rastreamento: %d trackers, %d marcadores em %.1f s\n", made, st.tracked, tl_time_seconds() - t0);
        // TLENDER_TRACK_SAVE=<file.tlend>: the tracked clip saved before the solve (B1: a long tracking done once, the
        // solver run again on it with `tracking-auto <file.tlend>`, even when this solve fails)
        const char* save = getenv("TLENDER_TRACK_SAVE");
        if (save && *save) {
            View3D vs;
            view3d_init(&vs);
            bool sv = scene_save_file(&s, &vs, save, err, sizeof err);
            printf("marcadores gravados em %s: %s\n", save, sv ? "ok" : err);
        }
    } else {
        c->camera.focal_mm = 0; // solved again from scratch
        for (int k = 0; k < 3; k++) c->camera.k[k] = 0;
        c->camera.principal[0] = c->camera.principal[1] = -1;
        c->camera.rolling_s = 0;
        printf("%d trackers do arquivo\n", c->track_count);
    }
    // TLENDER_TRACK_FOCAL_PX=<px>: the focal given (the B1 corridor runs: a phone's known lens against the search)
    const char* gf = getenv("TLENDER_TRACK_FOCAL_PX");
    if (gf && atof(gf) > 0) {
        clip_set_focal_px(c, (float)atof(gf));
        printf("focal dada: %.1f px\n", atof(gf));
    }
    printf("câmera antes do solve: focal %.2f mm (sensor %.1f), modelo %d, k %.4f %.4f %.4f, centro (%.1f, %.1f), rolling %.4f s eixo %d, fps %.3f\n",
           c->camera.focal_mm, c->camera.sensor_mm, c->camera.model, c->camera.k[0], c->camera.k[1], c->camera.k[2],
           c->camera.principal[0], c->camera.principal[1], c->camera.rolling_s, c->camera.rolling_axis, c->fps);
    SolveSettings ss;
    solve_settings_default(&ss);
    SolveReport r;
    // TLENDER_TRACK_REPEAT=<n>: the same trackers solved n more times in this process (B1: the solve must not change
    // run to run); the clip as it is now, kept for them
    const char* rep_env = getenv("TLENDER_TRACK_REPEAT");
    int repeat = rep_env ? atoi(rep_env) : 0;
    MovieClip pristine;
    if (repeat > 0) clip_copy(&pristine, c);
    t0 = tl_time_seconds();
    bool ok = track_solve(c, &ss, NULL, &r);
    int differ = 0;
    for (int k = 0; k < repeat; k++) {
        MovieClip again;
        clip_copy(&again, &pristine);
        trk_heap_junk(k % 2 ? 0.0 : 1e30);
        SolveReport r2;
        track_solve(&again, &ss, NULL, &r2);
        double d = trk_solution_diff(c, &again);
        differ += d != 0;
        printf("repetição %d: %d de %d quadros, %.4f px, %d pontos; diferença da primeira %.3g\n", k + 1, r2.cameras, r2.frames,
               r2.error, r2.bundles, d);
        clip_free(&again);
    }
    if (repeat > 0) {
        printf("repetições: %s\n", differ ? "SOLUÇÕES DIFERENTES (não determinístico)" : "todas iguais à primeira");
        clip_free(&pristine);
    }
    printf("solver (%.1f s): %s\n  focal %.1f px (%.2f mm), k1 %.4f k2 %.4f, centro (%.1f, %.1f)\n",
           tl_time_seconds() - t0, r.message, r.focal_px, c->camera.focal_mm, c->camera.k[0], c->camera.k[1],
           c->camera.principal[0], c->camera.principal[1]);
    printf("  movimento: %s (giro %.2f°); focal %s\n", r.tripod ? "MODO TRIPÉ (sem paralaxe)" : "com translação", r.rotation_deg,
           r.focal_note == TRACK_FOCAL_TRIPOD ? "NÃO MEDIDA (tripé com giro pequeno): ficou a inicial"
           : r.focal_note == TRACK_FOCAL_WEAK ? "NÃO MEDIDA (varredura plana, paralaxe fraca): ficou a inicial"
                                              : "medida");
    if (!ok || differ) {
        scene_clear(&s);
        return 1;
    }
    {   // B1: the frames under 1 px (and 0.5 px) of the clip's frames
        const TrackObject* o0 = &c->objects[0];
        int u1 = 0, u05 = 0;
        for (int i = 0; i < o0->cam_count; i++) u1 += o0->cams[i].error < 1.0f, u05 += o0->cams[i].error < 0.5f;
        printf("  quadros com erro abaixo de 1 px: %d de %d (abaixo de 0,5 px: %d); rolling shutter %.1f ms%s\n", u1, c->frames,
               u05, r.rolling_s * 1000, r.rolling_estimated ? " (estimado)" : "");
    }
    // TLENDER_TRACK_FRAMES=<folder>: a few frames with the markers (green: with a 3D point; red: without; yellow: the
    // bundle reprojected by the solve)
    const char* fdir = getenv("TLENDER_TRACK_FRAMES");
    for (int k = 0; fdir && k < 6; k++) {
        int cf = 1 + k * (c->frames - 1) / 5, w, h;
        uint8_t* px = clip_frame_rgba(c, cf, &w, &h);
        if (!px) continue;
        for (int i = 0; i < c->track_count; i++) {
            const MovieTrack* t = &c->tracks[i];
            const TrackMarker* m = clip_track_marker_c(t, cf);
            if (!m || (m->flags & MARKER_DISABLED)) continue;
            float mx, my;
            clip_norm_to_px(c, m->pos, &mx, &my);
            bool b = (t->flags & TRACK_HAS_BUNDLE) != 0;
            for (int pass = 0; pass < 2; pass++) {
                float qx = mx, qy = my;
                if (pass == 1 && (!b || !track_project(c, 0, cf, t->bundle, &qx, &qy))) break;
                uint8_t col[3] = { (uint8_t)(pass ? 255 : b ? 0 : 255), (uint8_t)(pass ? 230 : b ? 255 : 0), 0 };
                for (int dy = -3; dy <= 3; dy++)
                    for (int dx = -3; dx <= 3; dx++) {
                        int x = (int)qx + dx, y = (int)qy + dy;
                        if ((pass == 0 && abs(dx) != 3 && abs(dy) != 3) || (pass == 1 && dx != 0 && dy != 0)) continue;
                        if (x < 0 || y < 0 || x >= w || y >= h) continue;
                        memcpy(px + ((size_t)y * w + x) * 4, col, 3);
                    }
            }
        }
        char p[600];
        snprintf(p, sizeof p, "%s/quadro_%03d.png", fdir, cf);
        png_write_rgba(p, px, w, h);
        free(px);
    }
    bool floor = track_orient_auto(c, 1.6f);
    mat4 W0;
    track_camera_world(c, (float)c->objects[0].cams[0].frame, &W0);
    vec3 fwd = v3(-W0.m[8], -W0.m[9], -W0.m[10]), up = v3(W0.m[4], W0.m[5], W0.m[6]);
    printf("orientação: chão %s; primeira câmera em (%.2f, %.2f, %.2f) olhando (%.2f, %.2f, %.2f), cima (%.2f, %.2f, %.2f)\n",
           floor ? "achado" : "não achado", W0.m[12], W0.m[13], W0.m[14], fwd.x, fwd.y, fwd.z, up.x, up.y, up.z);
    TrackSetupOptions so;
    track_setup_defaults(&so);
    int cam = track_setup_scene(&s, ci, &so, err, sizeof err);
    track_ground_plane(&s, ci);
    // the floor's grid (z 0, a line a meter) through the scene camera and the lens over a few frames
    for (int k = 0; fdir && cam >= 0 && k < 6; k++) {
        int cf = 1 + k * (c->frames - 1) / 5, w, h;
        uint8_t* px = clip_frame_rgba(c, cf, &w, &h);
        if (!px) continue;
        float f = clip_focal_px(c), pcx, pcy;
        clip_principal(c, &pcx, &pcy);
        for (int axis = 0; axis < 2; axis++)
            for (int l = -10; l <= 10; l++)
                for (int st = 0; st <= 2000; st++) {
                    float u = -10.0f + 20.0f * st / 2000.0f;
                    vec3 X = axis ? v3((float)l, u, 0) : v3(u, (float)l, 0);
                    float qx, qy;
                    if (!trk_scene_project(&s, cam, clip_clip_to_scene_frame(c, cf), X, &qx, &qy)) continue;
                    float dx, dy;
                    clip_distort(&c->camera, f, pcx, pcy, (qx - pcx) / f, (qy - pcy) / f, &dx, &dy);
                    int x = (int)dx, y = (int)dy;
                    if (x < 0 || y < 0 || x >= w || y >= h) continue;
                    uint8_t* q = px + ((size_t)y * w + x) * 4;
                    q[0] = 0, q[1] = 230, q[2] = 255;
                }
        char p[600];
        snprintf(p, sizeof p, "%s/chao_%03d.png", fdir, cf);
        png_write_rgba(p, px, w, h);
        free(px);
    }
    double md, wd, mu;
    trk_scene_alignment(&s, ci, cam, c->frames > 60 ? c->frames / 30 : 1, &md, &wd, &mu);
    printf("câmera da cena × filmagem: média %.2f px (pior %.1f), pela lente %.2f px\n", md, wd,
           mu);
    ReconSettings rs;
    recon_settings_default(&rs);
    ReconReport rr;
    int ro = track_reconstruct_object(&s, ci, &rs, NULL, &rr);
    printf("%s\n", rr.message);
    LookSettings ls;
    look_settings_default(&ls);
    char msg[256] = "";
    if (track_estimate_look(&s, ci, &ls, NULL, msg, sizeof msg)) track_apply_light(&s, ci);
    printf("%s\n", msg);
    (void)ro;
    View3D vw;
    view3d_init(&vw);
    ok = scene_save_file(&s, &vw, out, err, sizeof err);
    printf("%s: %s\n", out, ok ? "gravado" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// tlender_tests bench-tracking: the solver on a long synthetic shot (400 frames, 600 tracks).
static int bench_tracking(void) {
    static TrkTruth T;
    MovieClip c;
    trk_rng = 77;
    for (int frames = 100; frames <= 200; frames += 100) {
        trk_synth(&c, &T, 1920, 1080, frames, 1500, -0.05, false, 0.3, frames * 3, 0);
        c.camera.focal_mm = 1500.0f * 36.0f / 1920.0f;
        SolveSettings s;
        solve_settings_default(&s);
        SolveReport r;
        double t0 = tl_time_seconds();
        track_solve(&c, &s, NULL, &r);
        int obs = 0;
        for (int i = 0; i < c.track_count; i++) obs += c.tracks[i].marker_count;
        printf("%d quadros, %d trackers, %d observações: %.2f s, erro %.3f px, %d quadros resolvidos\n", frames,
               c.track_count, obs, tl_time_seconds() - t0, r.error, r.cameras);
        clip_free(&c);
    }
    return 0;
}

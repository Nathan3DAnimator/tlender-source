// The Mocap tab: turning the video (mocap_rotate.h, `tlender_tests mocap-rotate`) and the progress bar
// (mocap_progress.h, `tlender_tests mocap-progress`).
// mocap-rotate without an installation: the pixels in the 4 turns (rows top first and bottom first), the copy's path, the
// session's video and project when the turn changes, "@rotate" first in the queue only when the copy is missing, the
// standing-up score and the suggestion. With an installation (TLENDER_MOCAP_SOURCE or the one found: tl_test_mocap_source; the test
// home %TEMP%/tlender_mocap_engine_home or TLENDER_MOCAP_HOME): a small video with a red corner turned 90/180/270 by the
// helper (the corner where it must be, the size, the frames, the date of the original), the copy reused, a file that keeps
// a phone's turn (its own turn applied first), and RGB MoCap's `prepare` making another project per turn and the same
// one again. TLENDER_MOCAP_ROTATE_VIDEO=<video> (TLENDER_MOCAP_ROTATE_DEG, TLENDER_MOCAP_SESSION_END, TLENDER_MOCAP_ROTATE_REF
// = an upright project of the same trim): Reconstruct 3D of the turned video end to end with the progress followed.
// mocap-progress: estimates from earlier projects, a worker's events (the ExMR run as measured: 0/N and nothing else)
// through the steps, the fraction, the time left; the session's queue as steps (one person and several people); with an
// installation, a fake worker process emitting those events.
#include "mocap_progress.h"
#include "mocap_rotate.h"
#include "mocap_session.h"
#include "mocap_people.h"
#include "mocap_engine_scene.h"
#include "video_in.h"

static void mrt_tmp(char* out, size_t cap, const char* name) {
    const char* t = getenv("TEMP");
    snprintf(out, cap, "%s/%s", t && t[0] ? t : ".", name);
}

// --- Pixels and scores ---------------------------------------------------------------------------------------------------
static void test_mrot_pixels(void) {
    // 3 x 2, top first: a b c / d e f
    const uint32_t s[6] = { 'a', 'b', 'c', 'd', 'e', 'f' };
    uint32_t t[6];
    mrot_pixels(s, 3, 2, 90, false, t); // clockwise: d a / e b / f c
    CHECK(t[0] == 'd' && t[1] == 'a' && t[2] == 'e' && t[3] == 'b' && t[4] == 'f' && t[5] == 'c', "girar: 90° no sentido horário");
    mrot_pixels(s, 3, 2, 180, false, t);
    CHECK(t[0] == 'f' && t[2] == 'd' && t[3] == 'c' && t[5] == 'a', "girar: 180°");
    mrot_pixels(s, 3, 2, 270, false, t); // c f / b e / a d
    CHECK(t[0] == 'c' && t[1] == 'f' && t[4] == 'a' && t[5] == 'd', "girar: 270°");
    // bottom first (TlImage): the same picture stored upside down gives the same picture turned
    const uint32_t b[6] = { 'd', 'e', 'f', 'a', 'b', 'c' };
    mrot_pixels(b, 3, 2, 90, true, t); // rows bottom first: f c / e b / d a
    CHECK(t[0] == 'f' && t[1] == 'c' && t[4] == 'd' && t[5] == 'a', "girar: texels de baixo para cima");
    int w, h;
    mrot_size(1920, 1080, 90, &w, &h);
    CHECK(w == 1080 && h == 1920, "girar: tamanho trocado a 90°");
    CHECK(mrot_normalize(-90) == 270 && mrot_normalize(450) == 90 && mrot_normalize(360) == 0, "girar: graus normalizados");
    TlImage im;
    memset(&im, 0, sizeof im);
    im.width = 3, im.height = 2, im.texels = malloc(sizeof s);
    memcpy(im.texels, b, sizeof b);
    mrot_image(&im, 270);
    CHECK(im.width == 2 && im.height == 3 && im.revision == 1, "girar: TlImage no lugar");
    free(im.texels);

    // standing up: a body (COCO 17) standing, then the same picture turned
    float kp[17][2], c[17];
    for (int i = 0; i < 17; i++) c[i] = 0.9f;
    const float up[17][2] = { { 50, 10 }, { 47, 8 }, { 53, 8 }, { 44, 10 }, { 56, 10 }, { 40, 25 }, { 60, 25 }, { 36, 40 }, { 64, 40 },
                              { 34, 55 }, { 66, 55 }, { 44, 60 }, { 56, 60 }, { 44, 80 }, { 56, 80 }, { 44, 98 }, { 56, 98 } };
    float sc[4];
    for (int r = 0; r < 4; r++) { // a picture turned r*90 clockwise: the person as seen in it (100 x 100)
        for (int i = 0; i < 17; i++) {
            float x = up[i][0], y = up[i][1];
            for (int k = 0; k < r; k++) {
                float nx = 100 - y, ny = x; // one turn clockwise of a 100 x 100 picture
                x = nx, y = ny;
            }
            kp[i][0] = x, kp[i][1] = y;
        }
        sc[r] = mrot_upright_score((const float(*)[2])kp, c);
    }
    CHECK(sc[0] > 0.8f && sc[1] < 0.1f && sc[2] < 0.01f && sc[3] < 0.1f, "girar: em pé %.2f, de lado %.2f / %.2f, de cabeça para baixo %.2f",
          sc[0], sc[1], sc[3], sc[2]);
    // a video that shows the person turned 90° clockwise asks for 270° (the candidates are the picture turned more)
    float as[4] = { sc[1], sc[2], sc[3], sc[0] };
    CHECK(mrot_suggest(as) == 270, "girar: de lado pede 270° (%d)", mrot_suggest(as));
    float upside[4] = { sc[2], sc[3], sc[0], sc[1] };
    CHECK(mrot_suggest(upside) == 180, "girar: de cabeça para baixo pede 180°");
    CHECK(mrot_suggest(sc) == 0, "girar: em pé não pede nada");
    float unsure[4] = { 0.3f, 0.4f, 0, 0 };
    CHECK(mrot_suggest(unsure) == 0, "girar: sem um claro vencedor não pede");
    c[11] = c[12] = 0; // no hips
    CHECK(mrot_upright_score((const float(*)[2])up, c) == 0, "girar: sem o quadril não há nota");
}

static void test_mrot_session(void) {
    char home[1024], video[1100], copy90[1200], copy180[1200], again[1200];
    mrt_tmp(home, sizeof home, "tlender_mrot_home");
    snprintf(video, sizeof video, "%s/clip de teste.mp4", home);
    tl_make_dirs(home);
    FILE* f = tl_fopen(video, "wb");
    if (f) fputs("not a video", f), fclose(f);
    mrot_copy_path(home, video, 90, copy90, sizeof copy90);
    mrot_copy_path(home, video, 180, copy180, sizeof copy180);
    mrot_copy_path(home, video, 90, again, sizeof again);
    CHECK(strstr(copy90, "/cache/rotated/") && strstr(copy90, "clip de teste_r90.mp4") && strcmp(copy90, copy180) && !strcmp(copy90, again),
          "girar: a cópia por rotação (%s)", copy90);
    static MocapSession ms;
    ms_init(&ms);
    snprintf(ms.eng.home, sizeof ms.eng.home, "%s", home);
    ms.engine_ok = true;
    ms.start = 1, ms.end = 3;
    ms_set_rotation(&ms, video, 0);
    CHECK(!strcmp(ms.video, video) && !ms.rotation && !strcmp(ms_preview_video(&ms), video), "girar: 0° é o próprio vídeo");
    snprintf(ms.root, sizeof ms.root, "%s/x_project", home); // as a run leaves it
    ms_set_rotation(&ms, video, 90);
    CHECK(!strcmp(ms.video, copy90) && ms.rotation == 90 && !ms.root[0] && !strcmp(ms_preview_video(&ms), video) && ms.start == 1 && ms.end == 3,
          "girar: 90° troca o vídeo do motor pela cópia (outro projeto), a prévia fica no original, o corte fica");
    ms_set_rotation(&ms, ms_preview_video(&ms), 90 + 270);
    CHECK(!strcmp(ms.video, video) && !ms.rotation, "girar: voltar a 0° volta ao original");
    ms_set_rotation(&ms, video, 180);
    ms_build_reconstruct(&ms);
    int n0 = ms.njobs;
    tl_remove_file(copy180);
    ms_rotate_prepend(&ms);
    CHECK(ms.njobs == n0 + 1 && !strcmp(ms.jobs[0].stage, "@rotate") && !strcmp(ms.jobs[0].args[1], "180") && !strcmp(ms.jobs[0].args[2], copy180) &&
              !strcmp(ms.jobs[1].stage, "prepare"),
          "girar: \"@rotate\" antes do prepare quando a cópia falta");
    // the copy there: reused, no job
    char dir[1200];
    snprintf(dir, sizeof dir, "%s", copy180);
    *strrchr(dir, '/') = 0;
    tl_make_dirs(dir);
    f = tl_fopen(copy180, "wb");
    if (f) fputs("x", f), fclose(f);
    ms_build_reconstruct(&ms);
    n0 = ms.njobs;
    ms_rotate_prepend(&ms);
    CHECK(ms.njobs == n0 && !strcmp(ms.jobs[0].stage, "prepare"), "girar: a cópia que já existe é reaproveitada");
    ms_free(&ms);
}

// --- With the installation: the copies made by FFmpeg ------------------------------------------------------------------
static bool mrt_run_argv(const char* const* argv, int n, const char* cwd, char* out, size_t cap, bool* cached) {
    char err[512];
    MocapJob* j = mocap_engine_start_argv(argv, n, cwd, err, sizeof err);
    if (!j) {
        snprintf(out, cap, "%s", err);
        return false;
    }
    int code = -1;
    double t0 = tl_time_seconds();
    MocapEvent ev;
    bool ok = false;
    out[0] = 0;
    for (;;) {
        bool done = mocap_job_done(j, &code);
        while (mocap_job_next(j, &ev)) {
            if (ev.kind == MEV_COMPLETE) ok = true, snprintf(out, cap, "%s", ev.output), *cached = strstr(ev.json, "\"cached\": true") != NULL;
            if (ev.kind == MEV_FAILED) snprintf(out, cap, "%s", ev.message);
        }
        if (done || tl_time_seconds() - t0 > 300) break;
        tl_sleep_seconds(0.02);
    }
    if (!out[0]) snprintf(out, cap, "%s", mocap_job_log_tail(j));
    mocap_job_free(j);
    return ok && code == 0;
}

// The red square's center in a frame (top first), -1 when none
static bool mrt_red(const char* video, int* cx, int* cy, int* w, int* h) {
    uint8_t* px = video_in_read_rgba(video, VIDEO_MOVIE, 1, w, h);
    if (!px) return false;
    double sx = 0, sy = 0, n = 0;
    for (int y = 0; y < *h; y++)
        for (int x = 0; x < *w; x++) {
            const uint8_t* p = px + ((size_t)y * *w + x) * 4;
            if (p[0] > 160 && p[1] < 90 && p[2] < 90) sx += x, sy += y, n++;
        }
    free(px);
    *cx = n ? (int)(sx / n) : -1, *cy = n ? (int)(sy / n) : -1;
    return n > 0;
}

static void test_mrot_real(void) {
    char source[1024];
    tl_test_mocap_source(source, sizeof source);
    if (!mocap_engine_is_install(source)) {
        printf("  (girar: sem instalação do RGB MoCap: as cópias de verdade foram puladas)\n");
        return;
    }
    char home[1024];
    const char* eh = getenv("TLENDER_MOCAP_HOME");
    if (eh && eh[0]) snprintf(home, sizeof home, "%s", eh);
    else mrt_tmp(home, sizeof home, "tlender_mocap_engine_home");
    static MocapSession ms;
    ms_init(&ms);
    double topen = tl_time_seconds();
    bool ok = ms_open_engine(&ms, source, home);
    printf("  girar: abrir o motor (montagem conferida + instalação conferida) levou %.2f s\n", tl_time_seconds() - topen);
    CHECK(ok, "girar: motor aberto (%s)", ms.status);
    if (!ok) return;
    char dir[1200], base[1300], disp[1300], ffmpeg[1200], python[1200], script[1200], out[1400];
    snprintf(dir, sizeof dir, "%s/testes/girar", ms.eng.home);
    tl_make_dirs(dir);
    snprintf(base, sizeof base, "%s/quadrado.mp4", dir);
    snprintf(disp, sizeof disp, "%s/retrato.mp4", dir);
    snprintf(ffmpeg, sizeof ffmpeg, "%s/tools/bin/ffmpeg.exe", ms.eng.home);
    snprintf(python, sizeof python, "%s/runtime/python.exe", ms.eng.home);
    snprintf(script, sizeof script, "%s/_tlender/tlender_rotate.py", ms.eng.home);
    // 1 s, 320 x 180 at 30 a second, a red square at the top left; and the same file marked "turned 90° counterclockwise"
    // as a phone writes its portrait video (display matrix only)
    bool cached = false;
    {
        const char* a[] = { ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", "color=c=black:s=320x180:d=1:r=30",
                            "-vf", "drawbox=x=0:y=0:w=40:h=40:color=red:t=fill", "-c:v", "libx264", "-pix_fmt", "yuv420p", base };
        mrt_run_argv(a, (int)(sizeof a / sizeof a[0]), dir, out, sizeof out, &cached);
        const char* b[] = { ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-display_rotation", "90", "-i", base, "-c", "copy", disp };
        mrt_run_argv(b, (int)(sizeof b / sizeof b[0]), dir, out, sizeof out, &cached);
    }
    int cx, cy, w, h;
    bool red = mrt_red(base, &cx, &cy, &w, &h);
    CHECK(red && w == 320 && h == 180 && cx < 40 && cy < 40, "girar: o vídeo de teste (%dx%d, vermelho em %d,%d)", w, h, cx, cy);
    if (!red) {
        ms_free(&ms);
        return;
    }
    const VideoInfo* vi = video_info(disp, VIDEO_MOVIE);
    // the display matrix of a phone's portrait video (a phone portrait video has the same: "rotation 90", turn it 90°
    // counterclockwise to show it): FFmpeg shows the red corner at the bottom left, and so must video_in
    int pw = 0, ph = 0;
    bool pred = mrt_red(disp, &cx, &cy, &pw, &ph);
    CHECK(vi && vi->rotation == 270 && vi->width == 180 && vi->height == 320 && pred && pw == 180 && ph == 320 && cx < 60 && cy > 260,
          "girar: a rotação que o arquivo guarda (%d°, %dx%d; o quadro %dx%d com o vermelho em %d,%d)", vi ? vi->rotation : -1, vi ? vi->width : 0,
          vi ? vi->height : 0, pw, ph, cx, cy);
    // the helper, the 4 turns: where the red corner goes (clockwise: top left -> top right -> bottom right -> bottom left)
    static const int ex[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    for (int r = 1; r < 4; r++) {
        char copy[1200], deg[8];
        mrot_copy_path(ms.eng.home, base, r * 90, copy, sizeof copy);
        tl_remove_file(copy);
        snprintf(deg, sizeof deg, "%d", r * 90);
        const char* a[] = { python, "-I", "-X", "utf8", "-u", "-B", script, "--input", base, "--rotate", deg, "--output", copy };
        double t0 = tl_time_seconds();
        ok = mrt_run_argv(a, 13, ms.eng.home, out, sizeof out, &cached);
        double took = tl_time_seconds() - t0;
        video_in_reload(copy);
        int rw = 0, rh = 0;
        bool got = ok && mrt_red(copy, &cx, &cy, &rw, &rh);
        int ew, eh2;
        mrot_size(320, 180, r * 90, &ew, &eh2);
        bool corner = got && (cx > ew / 2) == (ex[r][0] == 1) && (cy > eh2 / 2) == (ex[r][1] == 1);
        const VideoInfo* ci = got ? video_info(copy, VIDEO_MOVIE) : NULL;
        uint64_t s1, s2;
        int64_t m1 = 0, m2 = 1;
        bool d;
        tl_file_stat(base, &s1, &m1, &d), tl_file_stat(copy, &s2, &m2, &d);
        CHECK(corner && rw == ew && rh == eh2 && !cached && ci && ci->frame_count == 30 && ci->rotation == 0 && m1 == m2,
              "girar: cópia %d° (%dx%d, vermelho em %d,%d, %d quadros, data do original %s) em %.1f s (%s)", r * 90, rw, rh, cx, cy,
              ci ? ci->frame_count : 0, m1 == m2 ? "sim" : "não", took, ok ? "" : out);
        if (r == 1) { // the second time: reused
            t0 = tl_time_seconds();
            ok = mrt_run_argv(a, 13, ms.eng.home, out, sizeof out, &cached);
            CHECK(ok && cached && tl_time_seconds() - t0 < 10, "girar: a cópia reaproveitada (%.1f s)", tl_time_seconds() - t0);
        }
    }
    // a file with a phone's turn: its own (270° clockwise) first, then ours (90°): back to the square as recorded
    {
        char copy[1200];
        mrot_copy_path(ms.eng.home, disp, 90, copy, sizeof copy);
        tl_remove_file(copy);
        const char* a[] = { python, "-I", "-X", "utf8", "-u", "-B", script, "--input", disp, "--rotate", "90", "--output", copy };
        ok = mrt_run_argv(a, 13, ms.eng.home, out, sizeof out, &cached);
        int rw = 0, rh = 0;
        bool got = ok && mrt_red(copy, &cx, &cy, &rw, &rh);
        CHECK(got && rw == 320 && rh == 180 && cx < 60 && cy < 60, "girar: a rotação do arquivo vem antes da nossa (%dx%d, vermelho em %d,%d)", rw, rh,
              cx, cy);
    }
    // RGB MoCap's prepare: another project per turn, the same one again (its key is the copy's path, size and date)
    char roots[3][1100];
    static const int turns[3] = { 90, 180, 90 };
    for (int k = 0; k < 3; k++) {
        roots[k][0] = 0;
        ms_set_rotation(&ms, base, turns[k]);
        ms.start = 0, ms.end = 1;
        ms_build_reconstruct(&ms);
        ms.njobs = 1; // prepare only (the queue ends with no rig: the session then fails asking for one, as it should)
        ms.stage[0] = 0;
        ok = ms_start_queue(&ms);
        double t0 = tl_time_seconds();
        while (ok && ms_busy(&ms) && strcmp(ms.stage, "rig") && tl_time_seconds() - t0 < 240) ms_poll(&ms), tl_sleep_seconds(0.05);
        if (ms_busy(&ms)) ms_cancel(&ms);
        snprintf(roots[k], sizeof roots[k], "%s", ms.root);
        char pj[1300];
        snprintf(pj, sizeof pj, "%s/input.mp4", ms.project);
        int iw = 0, ih = 0;
        const VideoInfo* pi = ms.project[0] ? video_info(pj, VIDEO_MOVIE) : NULL;
        if (pi) iw = pi->width, ih = pi->height;
        int ew, eh2;
        mrot_size(320, 180, turns[k], &ew, &eh2);
        CHECK(strstr(ms.root, "_r") && ms.project[0] && iw == ew && ih == eh2, "girar: prepare do vídeo girado %d° (%s; input.mp4 %dx%d)", turns[k], ms.root,
              iw, ih);
    }
    CHECK(roots[0][0] && strcmp(roots[0], roots[1]) && !strcmp(roots[0], roots[2]), "girar: outro projeto por rotação, o mesmo de novo");
    ms_free(&ms);
}

// The real thing: Reconstruct 3D of a turned video, the progress followed
static void test_mrot_reconstruct(void) {
    const char* video = getenv("TLENDER_MOCAP_ROTATE_VIDEO");
    char source[1024];
    tl_test_mocap_source(source, sizeof source);
    if (!video || !video[0] || !mocap_engine_is_install(source)) {
        printf("  (girar: sem TLENDER_MOCAP_ROTATE_VIDEO: a reconstrução girada de verdade foi pulada)\n");
        return;
    }
    const char* d = getenv("TLENDER_MOCAP_ROTATE_DEG");
    int deg = d && d[0] ? atoi(d) : 90;
    const char* end = getenv("TLENDER_MOCAP_SESSION_END");
    static MocapSession ms;
    ms_init(&ms);
    bool ok = ms_open_engine(&ms, source, getenv("TLENDER_MOCAP_HOME"));
    CHECK(ok, "girar real: motor aberto (%s)", ms.status);
    if (!ok) return;
    // the look for a person on its side
    const VideoInfo* vi = video_info(video, VIDEO_MOVIE);
    MrotGuess* g = mrot_guess_start(video, vi ? vi->frame_count : 0);
    int sug = -1;
    float sc[4] = { 0 };
    char note[256] = "";
    double t0 = tl_time_seconds();
    while (g && !mrot_guess_done(g, &sug, sc, note, sizeof note) && tl_time_seconds() - t0 < 120) tl_sleep_seconds(0.05);
    mrot_guess_free(g);
    printf("  girar real: o olhar: 0° %.2f, 90° %.2f, 180° %.2f, 270° %.2f -> %d° em %.1f s %s\n", sc[0], sc[1], sc[2], sc[3], sug,
           tl_time_seconds() - t0, note);
    CHECK(sug == deg, "girar real: o olhar sugere %d° (pediu %d°; notas 0° %.2f 90° %.2f 180° %.2f 270° %.2f; %.1f s) %s", sug, deg, sc[0], sc[1],
          sc[2], sc[3], tl_time_seconds() - t0, note);
    ms.start = 0, ms.end = end ? atof(end) : 4.0;
    ms_set_rotation(&ms, video, deg);
    ok = ms_reconstruct(&ms);
    CHECK(ok, "girar real: Reconstruir 3D começou (%s)", ms.status);
    t0 = tl_time_seconds();
    char last[128] = "";
    float lastf = 0;
    bool mono = true, rem_known = false, step_moved = false;
    int max_steps = 0;
    while (ok && ms_busy(&ms) && tl_time_seconds() - t0 < 3600) {
        ms_poll(&ms);
        MprStatus st;
        mpr_status(ms_progress(&ms), tl_time_seconds(), &st);
        if (!st.active) break; // ended: the bar went away
        mono &= st.fraction + 1e-6f >= lastf;
        lastf = st.fraction;
        rem_known |= st.remaining > 0 && st.remaining_total;
        if (st.steps > max_steps) max_steps = st.steps;
        if (strcmp(last, st.label)) {
            snprintf(last, sizeof last, "%s", st.label);
            char rt[48];
            task_format_remaining(st.remaining, rt, sizeof rt);
            printf("  girar real: etapa %d de %d: %s (%.0f%%, restante %s, %.0f s)\n", st.step, st.steps, st.label, st.fraction * 100, rt[0] ? rt : "?",
                   tl_time_seconds() - t0);
            step_moved |= st.step > 1;
        }
        tl_sleep_seconds(0.05);
    }
    printf("  girar real: pronto em %.0f s, %d etapas, barra sem voltar %s, restante estimado %s\n", tl_time_seconds() - t0, max_steps, mono ? "sim" : "não",
           rem_known ? "sim" : "não");
    CHECK(ms.state == MS_DONE && mono && rem_known && step_moved && max_steps >= 7,
          "girar real: pronto em %.0f s (%d etapas, barra sem voltar %s, restante estimado %s; %s)", tl_time_seconds() - t0, max_steps,
          mono ? "sim" : "não", rem_known ? "sim" : "não", ms.status);
    CHECK(strstr(ms.root, "_r") != NULL, "girar real: o projeto é o do vídeo girado (%s)", ms.root);
    MocapRigMotion m;
    char err[512];
    ok = ms.state == MS_DONE && mocap_rig_motion_load(ms.project, ms.kind, &m, err, sizeof err);
    CHECK(ok && m.frames > 30 && m.bones == 52, "girar real: o resultado (%d quadros, %d ossos) %s", ok ? m.frames : 0, ok ? m.bones : 0, ok ? "" : err);
    // standing: the head over the hips in RGB MoCap's axes (Y up) along the motion
    if (ok) {
        int head = -1, hips = 0;
        for (int b = 0; b < m.bones; b++)
            if (!strcmp(m.names[b], "Head")) head = b;
        int upright = 0;
        for (int f = 0; f < m.frames && head >= 0; f++) upright += m.world[((size_t)f * m.bones + head) * 16 + 7] > m.world[((size_t)f * m.bones + hips) * 16 + 7] + 0.3f;
        printf("  girar real: a cabeça acima do quadril em %d de %d quadros (%s)\n", upright, m.frames, ms.root);
        CHECK(upright == m.frames, "girar real: a cabeça acima do quadril em %d de %d quadros", upright, m.frames);
        const char* ref = getenv("TLENDER_MOCAP_ROTATE_REF");
        MocapRigMotion r;
        if (ref && ref[0] && mocap_rig_motion_load(ref, ms.kind, &r, err, sizeof err)) { // the same trim from the upright video
            int n = r.frames < m.frames ? r.frames : m.frames;
            double sum = 0, worst = 0;
            int cnt = 0;
            for (int f = 0; f < n; f++)
                for (int b = 0; b < m.bones && b < r.bones; b++) {
                    double dd = 0;
                    for (int k = 0; k < 3; k++) {
                        int at = 3 + 4 * k;
                        double a = m.world[((size_t)f * m.bones + b) * 16 + at] - m.world[((size_t)f * m.bones) * 16 + at];
                        double c = r.world[((size_t)f * r.bones + b) * 16 + at] - r.world[((size_t)f * r.bones) * 16 + at];
                        dd += (a - c) * (a - c);
                    }
                    dd = sqrt(dd);
                    sum += dd, cnt++;
                    if (dd > worst) worst = dd;
                }
            printf("  girar real: contra o vídeo de pé: juntas a %.1f mm em média do quadril (pior %.1f mm), %d quadros\n", cnt ? sum / cnt * 1000 : -1,
                   worst * 1000, n);
            CHECK(cnt && sum / cnt < 0.03, "girar real: contra o vídeo de pé (%s): juntas a %.1f mm em média do quadril (pior %.1f mm)", ref,
                  cnt ? sum / cnt * 1000 : -1, worst * 1000);
            mocap_rig_motion_free(&r);
        }
        mocap_rig_motion_free(&m);
    }
    ms_free(&ms);
}

static void test_mocap_rotate(void) {
    test_mrot_pixels();
    test_mrot_session();
    test_mrot_real();
    test_mrot_reconstruct();
}

// --- Progress --------------------------------------------------------------------------------------------------------------
static void mrt_ev(MocapEvent* ev, MocapEventKind kind, const char* type, const char* stage, double cur, double tot, const char* json) {
    memset(ev, 0, sizeof *ev);
    ev->kind = kind;
    snprintf(ev->type, sizeof ev->type, "%s", type);
    snprintf(ev->stage, sizeof ev->stage, "%s", stage);
    ev->current = cur, ev->total = tot;
    snprintf(ev->json, sizeof ev->json, "%s", json ? json : "{}");
}

static void test_mpr_estimates(void) {
    static MocapProgress p;
    mpr_init(&p);
    // nothing known: the table measured on the user's PC
    double e = mpr_estimate(&p, "exmr", "track", 120, 1);
    CHECK(e > 40 && e < 70, "progresso: estimativa padrão do track %.0f s", e);
    CHECK(mpr_estimate(&p, "exmr", "nao_existe", 120, 1) < 0, "progresso: etapa desconhecida sem estimativa");
    // earlier projects: two lengths make a line
    char root[1100], dir[1300], file[1400];
    mrt_tmp(root, sizeof root, "tlender_mpr/projects");
    static const int frames[2] = { 120, 240 };
    static const double secs[2] = { 110, 200 };
    for (int k = 0; k < 2; k++) {
        snprintf(dir, sizeof dir, "%s/V%d_project/exmr%s", root, k, k ? "/clips/abc" : "");
        tl_make_dirs(dir);
        snprintf(file, sizeof file, "%s/project.json", dir);
        FILE* f = tl_fopen(file, "wb");
        if (f) {
            fprintf(f, "{\"version\": 1, \"frames\": %d, \"pipeline\": {\"model\": \"exmr\"}, \"stages\": {\"exmr_preprocess\": {\"status\": \"complete\", "
                       "\"elapsed\": %.1f}, \"track\": {\"status\": \"failed\", \"elapsed\": 999}}}",
                    frames[k], secs[k]);
            fclose(f);
        }
        snprintf(dir, sizeof dir, "%s/V%d_project/exmr/exmr_frames", root, k); // a frames folder: not walked
        tl_make_dirs(dir);
    }
    int n = mpr_learn_projects(&p, root);
    e = mpr_estimate(&p, "exmr", "exmr_preprocess", 360, 1);
    // elapsed + 4 s each: 114 at 120, 204 at 240 -> 24 + 0.75 f -> 294 at 360
    CHECK(n == 2 && fabs(e - 294) < 1, "progresso: aprendeu %d tempos dos projetos; 360 quadros ~%.0f s (esperado 294)", n, e);
    CHECK(mpr_estimate(&p, "exmr", "track", 120, 1) > 40, "progresso: etapa que falhou não conta");
    CHECK(mpr_learn_projects(&p, root) == 0, "progresso: a pasta é lida uma vez por sessão");
    CHECK(fabs(mpr_estimate(&p, "exmr", "exmr_preprocess", 120, 2) - 2 * 114) < 1, "progresso: um lote de 2 takes leva o dobro");
    CHECK(mpr_estimate(&p, "flowhmr", "exmr_preprocess", 120, 1) != mpr_estimate(&p, "exmr", "exmr_preprocess", 120, 1) ||
              mpr_estimate(&p, "flowhmr", "exmr_preprocess", 120, 1) > 0,
          "progresso: tempos por modelo");
}

// The ExMR run as measured on the user's PC (Todos.mp4, 3 s, 20/11/2026): what the worker says, when
static void test_mpr_events(void) {
    static MocapProgress p;
    mpr_init(&p);
    mpr_reset(&p, 0, "exmr");
    MprStep q[8];
    static const char* const st[8] = { "prepare", "track", "exmr_preprocess", "exmr_features", "exmr", "correct", "export", "@fit" };
    for (int i = 0; i < 8; i++) memset(&q[i], 0, sizeof q[i]), snprintf(q[i].stage, 48, "%s", st[i]), q[i].frames = 90, q[i].items = 1;
    mpr_begin(&p, 0, &q[0]);
    mpr_set_queued(&p, q + 1, 7);
    MprStatus s;
    mpr_status(&p, 5, &s);
    CHECK(s.step == 1 && s.steps == 8 && !strcmp(s.label, mpr_stage_label("prepare")) && s.step_fraction < 0 && s.remaining > 0 && s.remaining_total,
          "progresso: etapa 1 de 8 \"%s\", sem fração do worker (barra animada), restante %.0f s", s.label, s.remaining);
    float f0 = s.fraction;
    mpr_end(&p, 11.7, true);
    mpr_status(&p, 11.8, &s); // the next job not started yet: the bar stays, the next step shows
    CHECK(s.step == 2 && s.steps == 8 && !strcmp(s.label, mpr_stage_label("track")) && s.fraction >= f0 && s.remaining > 0 && s.step_fraction < 0,
          "progresso: entre duas etapas a barra fica (etapa %d \"%s\", %.0f%%)", s.step, s.label, s.fraction * 100);
    mpr_begin(&p, 11.7, &q[1]);
    mpr_set_queued(&p, q + 2, 6);
    mpr_status(&p, 40, &s);
    CHECK(s.step == 2 && s.step_fraction < 0 && s.fraction >= f0, "progresso: track carregando o modelo: animada");
    MocapEvent ev;
    for (int k = 1; k <= 90; k += 10) { // 1/90 at 57.7 s, 90/90 at 64.8 s
        mrt_ev(&ev, MEV_PROGRESS, "progress", "track", k, 90, "{\"type\": \"progress\", \"stage\": \"track\"}");
        mpr_event(&p, &ev, 57.7 + (k - 1) * 0.08);
    }
    mpr_status(&p, 57.7 + 81 * 0.08, &s);
    CHECK(s.step_fraction > 0.85f && s.step_fraction < 0.95f && p.rate > 10, "progresso: track com a contagem do worker %.2f (%.0f/s)", s.step_fraction, p.rate);
    float f1 = s.fraction;
    mpr_end(&p, 67.4, true);
    // exmr_batch: one job, three steps
    mpr_begin(&p, 67.4, &q[2]);
    mpr_set_queued(&p, q + 3, 5);
    mrt_ev(&ev, MEV_OTHER, "batch_item_start", "exmr_preprocess", 0, 0, "{\"type\": \"batch_item_start\", \"stage\": \"exmr_preprocess\", \"index\": 1, \"count\": 1}");
    mpr_event(&p, &ev, 81.1);
    mrt_ev(&ev, MEV_PROGRESS, "progress", "", 0, 90, "{\"type\": \"progress\", \"phase\": \"exmr_preprocess:1:ExMR: body\", \"current\": 0, \"total\": 90}");
    mpr_event(&p, &ev, 101.3);
    mpr_status(&p, 150, &s);
    CHECK(s.step == 3 && s.steps == 8 && s.step_fraction < 0 && s.fraction > f1 && s.remaining > 0,
          "progresso: \"0/90\" do ExMR é carregando (animada), a barra geral anda pelo tempo (%.0f%%, restante %.0f s)", s.fraction * 100, s.remaining);
    mrt_ev(&ev, MEV_OTHER, "batch_item_start", "exmr_features", 0, 0, "{\"type\": \"batch_item_start\", \"stage\": \"exmr_features\", \"phase\": \"body\", \"index\": 1, \"count\": 1}");
    mpr_event(&p, &ev, 232.5);
    mpr_status(&p, 240, &s);
    CHECK(s.step == 4 && s.steps == 8 && !strcmp(p.step.stage, "exmr_features") && !strcmp(s.label, mpr_stage_label("exmr_features")),
          "progresso: batch_item_start passa para a etapa 4 (%s)", s.label);
    double learned = mpr_estimate(&p, "exmr", "exmr_preprocess", 90, 1);
    CHECK(fabs(learned - (232.5 - 67.4)) < 1, "progresso: o tempo da etapa feita é aprendido (%.0f s)", learned);
    mrt_ev(&ev, MEV_OTHER, "batch_item_start", "exmr_features", 0, 0, "{\"type\": \"batch_item_start\", \"stage\": \"exmr_features\", \"phase\": \"hand\", \"index\": 1, \"count\": 1}");
    mpr_event(&p, &ev, 295.8);
    mpr_status(&p, 300, &s);
    CHECK(s.step == 4, "progresso: a fase das mãos continua a mesma etapa");
    mrt_ev(&ev, MEV_OTHER, "batch_item_start", "exmr", 0, 0, "{\"type\": \"batch_item_start\", \"stage\": \"exmr\", \"index\": 1, \"count\": 1}");
    mpr_event(&p, &ev, 336);
    mrt_ev(&ev, MEV_COMPLETE, "complete", "exmr", 0, 0, "{\"type\": \"complete\", \"stage\": \"exmr\", \"cached\": true}");
    mpr_event(&p, &ev, 375);
    CHECK(p.cached, "progresso: etapa do cache não ensina tempo");
    mpr_end(&p, 393, true);
    mpr_begin(&p, 393, &q[5]);
    mpr_set_queued(&p, q + 6, 2);
    mpr_status(&p, 400, &s);
    float f2 = s.fraction;
    CHECK(s.step == 6 && f2 > 0.6f && f2 < 0.99f, "progresso: etapa 6 de 8, %.0f%%", f2 * 100);
    // a stall: the old rate must not keep promising
    mrt_ev(&ev, MEV_PROGRESS, "progress", "correct", 10, 90, "{}");
    mpr_event(&p, &ev, 401);
    mrt_ev(&ev, MEV_PROGRESS, "progress", "correct", 20, 90, "{}");
    mpr_event(&p, &ev, 403);
    mpr_status(&p, 404, &s);
    double fresh = s.remaining;
    mpr_status(&p, 430, &s);
    CHECK(fresh > 0 && s.fraction >= f2, "progresso: barra nunca volta (%.0f%% -> %.0f%%)", f2 * 100, s.fraction * 100);
    // a people batch of 2 takes: take 2 of 2 is half the step
    MprStep b = q[2];
    b.items = 2;
    mpr_end(&p, 431, true);
    mpr_begin(&p, 431, &b);
    mrt_ev(&ev, MEV_OTHER, "batch_item_start", "exmr_preprocess", 0, 0, "{\"type\": \"batch_item_start\", \"stage\": \"exmr_preprocess\", \"index\": 2, \"count\": 2}");
    mpr_event(&p, &ev, 500);
    mpr_status(&p, 501, &s);
    CHECK(s.items == 2 && s.item == 2 && fabs(s.step_fraction - 0.5f) < 1e-3f, "progresso: lote de pessoas, take 2 de 2 = metade da etapa");
    mpr_finish(&p);
    mpr_status(&p, 502, &s);
    CHECK(!s.active, "progresso: some ao terminar");
}

// The session's queue as steps: one person, the people workflow, a turned video
static void test_mpr_session(void) {
    static MocapSession ms;
    ms_init(&ms);
    ms.engine_ok = true;
    char home[1100];
    mrt_tmp(home, sizeof home, "tlender_mpr_home");
    snprintf(ms.eng.home, sizeof ms.eng.home, "%s", home);
    ms_set_video(&ms, "C:/x/video.mp4", 0, 4);
    ms_build_reconstruct(&ms);
    ms_progress_start(&ms);
    MprStatus s;
    MocapProgress* p = ms_progress(&ms);
    mpr_status(p, tl_time_seconds(), &s);
    CHECK(s.steps == 8 && !strcmp(p->title, "Mocap: reconstruindo em 3D"), "progresso: uma pessoa ExMR = 8 etapas (%d)", s.steps);
    ms.head = 1;
    ms_progress_job(&ms, 0);
    mpr_status(p, tl_time_seconds(), &s);
    CHECK(s.step == 1 && !strcmp(p->step.stage, "prepare") && p->step.frames == 120 && s.steps == 8, "progresso: prepare é a etapa 1 de %d", s.steps);
    ms.head = 2;
    ms_progress_job(&ms, 1);
    ms.head = 5; // exmr_batch: three jobs joined in one process
    ms_progress_job(&ms, 2);
    mpr_status(p, tl_time_seconds(), &s);
    CHECK(s.step == 3 && s.steps == 8 && !strcmp(p->step.stage, "exmr_preprocess") && p->nqueued == 5, "progresso: o lote do ExMR são 3 etapas (%d na fila)",
          p->nqueued);
    ms.head = 6;
    ms_progress_job(&ms, 5); // correct
    ms.head = 7;
    ms_progress_job(&ms, 6); // export: "Ajustar à imagem" still comes after it
    mpr_status(p, tl_time_seconds(), &s);
    CHECK(s.steps == s.step + 1 && p->nqueued == 1 && !strcmp(p->queued[0].stage, "@fit"), "progresso: no export (etapa %d de %d) o ajuste vem depois",
          s.step, s.steps);
    ms_progress_finish(&ms, true);
    // a turned video whose copy is missing: "Girar o vídeo" first
    ms_set_rotation(&ms, "C:/x/video.mp4", 90);
    ms_build_reconstruct(&ms);
    ms_rotate_prepend(&ms);
    ms_progress_start(&ms);
    mpr_status(p, tl_time_seconds(), &s);
    CHECK(s.steps == 9 && !strcmp(ms.jobs[0].stage, "@rotate"), "progresso: vídeo girado = 9 etapas, girar primeiro");
    ms_progress_finish(&ms, false);
    // several people: options (not a step), a person each, then what queue_takes adds, the shared scene
    ms_set_rotation(&ms, "C:/x/video.mp4", 0);
    MsPeople* pe = msp_get(&ms);
    char root[1100];
    mrt_tmp(root, sizeof root, "tlender_mpr_people");
    tl_make_dirs(root);
    mpt_group(root);
    char err[256];
    msp_load(&ms, root, err, sizeof err);
    for (int i = 0; i < pe->count; i++) pe->people[i].checked = true;
    ms.start = 1, ms.end = 7;
    if (msp_build_reconstruct(&ms)) {
        ms_progress_start(&ms);
        mpr_status(p, tl_time_seconds(), &s);
        // 2 people: 2 person + 3 ExMR batches + 2 x (correct + export) + scene = 10
        CHECK(s.steps == 10, "progresso: 2 pessoas ExMR = 10 etapas antes de o lote existir (%d)", s.steps);
        ms.head = 1;
        ms_progress_job(&ms, 0); // "@people options": not a step
        mpr_status(p, tl_time_seconds(), &s);
        CHECK(s.step == 1 && s.steps == 10, "progresso: as opções das pessoas não contam como etapa (%d de %d)", s.step, s.steps);
        ms_progress_finish(&ms, false);
    } else CHECK(false, "progresso: a fila das pessoas (%s)", ms.status);
    pe->mode = MSP_NONE;
    ms_free(&ms);
}

// A fake worker process emitting the measured ExMR events (tests/data/mocap_engine/fake_progress.py), through the
// session's queue: steps, fraction, time left
static void test_mpr_fake_worker(void) {
    char source[1024];
    tl_test_mocap_source(source, sizeof source);
    char python[1100], script[1200];
    snprintf(python, sizeof python, "%s/runtime/python.exe", source);
    snprintf(script, sizeof script, "%s/tests/data/mocap_engine/fake_progress.py", TLENDER_SOURCE_DIR);
    uint64_t sz;
    int64_t mt;
    bool d;
    if (!mocap_engine_is_install(source) || !tl_file_stat(script, &sz, &mt, &d)) {
        printf("  (progresso: sem instalação: o worker falso foi pulado)\n");
        return;
    }
    static MocapProgress p;
    mpr_init(&p);
    mpr_reset(&p, tl_time_seconds(), "exmr");
    MprStep q[3];
    static const char* const st[3] = { "exmr_preprocess", "exmr_features", "exmr" };
    for (int i = 0; i < 3; i++) memset(&q[i], 0, sizeof q[i]), snprintf(q[i].stage, 48, "%s", st[i]), q[i].frames = 30, q[i].items = 1;
    mpr_learn(&p, "exmr", "exmr_preprocess", 30, 2.0);
    mpr_learn(&p, "exmr", "exmr_features", 30, 1.0);
    mpr_learn(&p, "exmr", "exmr", 30, 1.0);
    mpr_begin(&p, tl_time_seconds(), &q[0]);
    mpr_set_queued(&p, q + 1, 2);
    const char* argv[] = { python, "-I", "-u", script };
    char err[256];
    MocapJob* j = mocap_engine_start_argv(argv, 4, NULL, err, sizeof err);
    CHECK(j != NULL, "progresso: worker falso começou (%s)", j ? "" : err);
    if (!j) return;
    int code = -1, max_step = 0, steps = 0;
    bool counted = false, animated = false, rem = false;
    float last = 0;
    bool mono = true;
    double t0 = tl_time_seconds();
    for (;;) {
        bool done = mocap_job_done(j, &code);
        MocapEvent ev;
        while (mocap_job_next(j, &ev)) mpr_event(&p, &ev, tl_time_seconds());
        MprStatus s;
        mpr_status(&p, tl_time_seconds(), &s);
        if (s.step > max_step) max_step = s.step;
        steps = s.steps;
        counted |= s.step_fraction > 0.3f && s.step_fraction < 1;
        animated |= s.step_fraction < 0 && s.step >= 2;
        rem |= s.remaining > 0 && s.remaining_total;
        mono &= s.fraction + 1e-6f >= last;
        last = s.fraction;
        if (done || tl_time_seconds() - t0 > 60) break;
        tl_sleep_seconds(0.02);
    }
    mocap_job_free(j);
    mpr_end(&p, tl_time_seconds(), code == 0);
    CHECK(code == 0 && max_step == 3 && steps == 3 && counted && animated && rem && mono && p.completed == 3,
          "progresso: worker falso: 3 etapas pelo batch_item_start, fração contada %s, animada %s, restante %s, barra sem voltar %s (%.0f%%)",
          counted ? "sim" : "não", animated ? "sim" : "não", rem ? "sim" : "não", mono ? "sim" : "não", last * 100);
}

static void test_mocap_progress(void) {
    test_mpr_estimates();
    test_mpr_events();
    test_mpr_session();
    test_mpr_fake_worker();
}

// --- The preview in real time (mocap_preview.h): `tlender_tests mocap-preview` -------------------------------------------
// TLENDER_MOCAP_PREVIEW_VIDEOS="a.mp4;b.mp4" (required; e.g. a body video and a phone's 4K portrait video) and an
// installation for the preview copy: the scene played at 30 a second for 6 s and a drag along the timeline,
// the old way and the new (with and without the copy); how many of the video's frames the shown one is behind the wanted.
#include "mocap_preview.h"

typedef struct MpvStat {
    double mean_lag, worst_lag, exact, jump_ms;
} MpvStat;

static MpvStat mpv_measure(MocapPreview* p, bool legacy) {
    MpvStat st = { 0, 0, 0, 0 };
    video_in_reload(mpv_path(p));
    TlImage img;
    memset(&img, 0, sizeof img);
    snprintf(img.path, sizeof img.path, "mocap-preview-test://frame");
    double fps = p->fps > 0 ? p->fps : 30, start = 2.0;
    // play: a scene frame every 1/30 s, the video's frame at its time (as the tab: k = floor(t * fps))
    int ticks = 180, exact = 0;
    double lag_sum = 0, worst = 0;
    { // the video opened and its first frame shown, then play (as the user does)
        int k0 = (int)(start * fps + 1e-6);
        double a = tl_time_seconds();
        while (mpv_shown(&img) != k0 && tl_time_seconds() - a < 10) mpv_show(p, k0, tl_time_seconds(), &img, legacy), tl_sleep_seconds(0.01);
        tl_sleep_seconds(0.3);
    }
    double t0 = tl_time_seconds();
    for (int i = 0; i < ticks; i++) {
        double due = t0 + i / 30.0;
        while (tl_time_seconds() < due) tl_sleep_seconds(0.001);
        int k = (int)((start + i / 30.0) * fps + 1e-6);
        mpv_show(p, k, tl_time_seconds(), &img, legacy);
        int shown = mpv_shown(&img);
        double lag = shown < 0 ? k : k - shown;
        if (lag < 0) lag = -lag;
        lag_sum += lag, exact += lag == 0;
        if (lag > worst) worst = lag;
    }
    st.mean_lag = lag_sum / ticks, st.worst_lag = worst, st.exact = (double)exact / ticks;
    // drag: 12 jumps to places far apart, how long until the wanted frame shows (the main loop at 60 a second)
    double jsum = 0;
    int jumps = 12;
    for (int j = 0; j < jumps; j++) {
        int k = (int)(((j * 7) % 12 + 0.5) / 12.0 * (p->frames > 0 ? p->frames - 1 : 100));
        double a = tl_time_seconds();
        while (mpv_shown(&img) != k && tl_time_seconds() - a < 2.0) {
            mpv_show(p, k, tl_time_seconds(), &img, legacy);
            tl_sleep_seconds(1.0 / 60.0);
        }
        jsum += tl_time_seconds() - a;
    }
    st.jump_ms = jsum / jumps * 1000;
    image_data_free(&img);
    return st;
}

static void test_mocap_preview(void) {
    char list[4096] = "";
    const char* env = getenv("TLENDER_MOCAP_PREVIEW_VIDEOS");
    if (env && env[0]) snprintf(list, sizeof list, "%s", env); // no default: the videos are the user's
    if (!list[0]) {
        printf("  (prévia: sem vídeos: a medida foi pulada)\n");
        return;
    }
    char home[1024] = "";
    const char* eh = getenv("TLENDER_MOCAP_HOME");
    if (eh && eh[0]) snprintf(home, sizeof home, "%s", eh);
    for (char* v = strtok(list, ";"); v; v = strtok(NULL, ";")) {
        const VideoInfo* vi = video_info(v, VIDEO_MOVIE);
        if (!vi || vi->frame_count <= 0) continue;
        int frames = vi->frame_count, w = vi->width, h = vi->height;
        double fps = vi->fps;
        static MocapPreview p;
        mpv_init(&p);
        mpv_open(&p, v, frames, fps, w, h, NULL); // the original only
        MpvStat old = mpv_measure(&p, true);
        MpvStat neu = mpv_measure(&p, false);
        printf("  prévia %s (%dx%d, %.2f qps, %d quadros):\n", v, w, h, fps, frames);
        printf("    antes (um quadro por vez):  atraso médio %.2f quadros, pior %.0f, exato %.0f%%, salto %.0f ms\n", old.mean_lag, old.worst_lag,
               old.exact * 100, old.jump_ms);
        printf("    pedindo à frente:           atraso médio %.2f quadros, pior %.0f, exato %.0f%%, salto %.0f ms\n", neu.mean_lag, neu.worst_lag,
               neu.exact * 100, neu.jump_ms);
        CHECK(neu.mean_lag <= old.mean_lag + 0.05, "prévia: pedir à frente não piora (%.2f contra %.2f)", neu.mean_lag, old.mean_lag);
        if (home[0]) {
            double t0 = tl_time_seconds();
            mpv_open(&p, v, frames, fps, w, h, home);
            while (p.job && tl_time_seconds() - t0 < 600) mpv_poll(&p), tl_sleep_seconds(0.05);
            double made = tl_time_seconds() - t0;
            if (p.proxy_ready) {
                MpvStat px = mpv_measure(&p, false);
                const VideoInfo* pi = video_info(p.proxy, VIDEO_MOVIE);
                printf("    com a cópia de prévia %dx%d (feita em %.1f s): atraso médio %.2f quadros, pior %.0f, exato %.0f%%, salto %.0f ms\n",
                       pi ? pi->width : 0, pi ? pi->height : 0, made, px.mean_lag, px.worst_lag, px.exact * 100, px.jump_ms);
                CHECK(px.mean_lag < 0.5 && pi && pi->frame_count == frames, "prévia: com a cópia o vídeo acompanha (%.2f quadros)", px.mean_lag);
            } else if (w * h > 1280 * 720) CHECK(false, "prévia: a cópia de prévia não ficou pronta");
        }
        mpv_free(&p);
    }
}

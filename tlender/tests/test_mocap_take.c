// Mocap by video, MC1 (`tlender_tests mocap-take`): the take and its sources (mocap_take.h), the .tlmocap file and the
// scene's block in the .tlend (v98, older files still opening), the NTP-style common clock (mocap_clock.h), and two
// synthetic sources recorded at once and reopened: one through the camera recorder like a webcam, the other through
// the phone link on this machine (mocap_link.h: discovery, the clock exchange, the preview, the file sent over TCP),
// with a variable frame rate. The frames are read back from the files and their drawn numbers checked against the
// frame times (the file and the times one to one). The webcams of this PC are listed (none is fine on a test machine).
// Included by test_core.c.
#include "mocap_cam.h"
#include "mocap_clock.h"
#include "mocap_link.h"
#include "mocap_take.h"
#include "platform_files.h"
#include "video_in.h"

int mocap_synth_read_number(const uint8_t* rgba, int w, int h); // mocap_cam.c

#define MT_DIR "mocap_take_test"

static void mt_source_times(MocapSource* s, int n, double fps, int drop_every) {
    double* t = malloc((size_t)n * sizeof *t);
    int k = 0;
    for (int i = 0; k < n; i++) {
        if (drop_every && i % drop_every == drop_every - 1) continue;
        t[k++] = i / fps;
    }
    mocap_source_set_times(s, t, n);
    free(t);
}

static void test_mocap_take_pure(void) {
    printf("mocap: take, fontes, tempos\n");
    MocapSource s;
    mocap_source_init(&s);
    mt_source_times(&s, 100, 30.0, 0);
    s.sync_offset = 1.5;
    CHECK(mocap_source_frame_at(&s, 1.5) == 0 && mocap_source_frame_at(&s, 1.49) == -1, "quadro 0 no início do take");
    CHECK(mocap_source_frame_at(&s, 1.5 + 10.0 / 30.0) == 10, "quadro 10 no seu próprio tempo: %d", mocap_source_frame_at(&s, 1.5 + 10.0 / 30.0));
    CHECK(mocap_source_frame_at(&s, 1.5 + 10.4 / 30.0) == 10 && mocap_source_frame_nearest(&s, 1.5 + 10.6 / 30.0) == 11,
          "quadro anterior e o mais próximo");
    CHECK(mocap_source_frame_at(&s, 100.0) == 99, "depois do fim: o último");
    CHECK(fabs(mocap_source_measured_fps(&s) - 30.0) < 1e-6 && !mocap_source_variable_rate(&s), "30 qps constante");
    // a phone's take: every 7th frame dropped, and the scale of a drifting clock
    MocapSource p;
    mocap_source_init(&p);
    mt_source_times(&p, 120, 30.0, 7);
    p.sync_scale = 1.0001;
    CHECK(mocap_source_variable_rate(&p), "quadros perdidos: fps variável");
    double tt = mocap_source_take_time(&p, 50);
    CHECK(mocap_source_frame_at(&p, tt) == 50 && fabs(mocap_source_local_time(&p, tt) - p.frame_time[50]) < 1e-12,
          "ida e volta do tempo do take com escala");
    CHECK(!mocap_source_set_times(&p, (const double[]){ 0.0, 0.1, 0.05 }, 3) && p.frame_count == 120, "tempos que voltam são recusados");

    MocapTake k;
    mocap_take_init(&k);
    snprintf(k.name, sizeof k.name, "Pulo com giro");
    mocap_path_resolve("cam_a.mp4", MT_DIR, s.path, sizeof s.path);
    snprintf(s.name, sizeof s.name, "Webcam: C920");
    s.kind = MOCAP_SRC_WEBCAM;
    s.role = MOCAP_ROLE_FACE;
    s.width = 1920;
    s.height = 1080;
    s.fps_nominal = 30.0;
    s.sync_method = MOCAP_SYNC_CLOCK;
    s.sync_confidence = 0.95f;
    s.clock_error = 0.0012;
    snprintf(p.path, sizeof p.path, "D:/outra pasta/drone.mov"); // outside the take's folder: stays absolute
    p.kind = MOCAP_SRC_FILE;
    p.role = MOCAP_ROLE_BOTH;
    p.rotation = 90;
    p.has_audio = true;
    CHECK(mocap_take_add_source(&k, &s) == 0 && mocap_take_add_source(&k, &p) == 1, "duas fontes no take");
    int t2 = mocap_take_add_track(&k, "body133", MOCAP_TRACK_2D, 1, p.frame_count, 133, 3);
    int t3 = mocap_take_add_track(&k, "body3d", MOCAP_TRACK_3D, -1, 90, 24, 4);
    CHECK(t2 >= 0 && t3 >= 0, "faixas de resultado");
    float* pt = mocap_track_at(&k.tracks[t2], 17, 40);
    pt[0] = 640.25f;
    pt[1] = 360.5f;
    pt[2] = 0.875f;
    mocap_track_at(&k.tracks[t3], 89, 23)[2] = 1.75f;
    // a chunk of a later Tlender: kept as it was
    k.extra = calloc(1, sizeof *k.extra);
    memcpy(k.extra[0].tag, "CALB", 4);
    k.extra[0].version = 3;
    k.extra[0].size = 5;
    k.extra[0].data = malloc(5);
    memcpy(k.extra[0].data, "lente", 5);
    k.extra_count = 1;
    mocap_take_update_duration(&k);
    CHECK(fabs(k.duration - (1.5 + 100.0 / 30.0)) < 1e-9, "duração do take: %.6f", k.duration);

    tl_make_dirs(MT_DIR);
    char path[256], err[256] = "";
    snprintf(path, sizeof path, "%s/pulo%s", MT_DIR, MOCAP_TAKE_EXT);
    CHECK(mocap_take_save(&k, path, err, sizeof err), "salvar o .tlmocap: %s", err);
    MocapTake r;
    mocap_take_init(&r);
    CHECK(mocap_take_load(&r, path, err, sizeof err), "abrir o .tlmocap: %s", err);
    CHECK(strcmp(r.name, k.name) == 0 && r.source_count == 2 && r.track_count == 2 && r.extra_count == 1, "take relido");
    if (r.source_count == 2) {
        const MocapSource *a = &r.sources[0], *b = &r.sources[1];
        CHECK(strcmp(a->path, s.path) == 0 && strcmp(b->path, p.path) == 0, "caminhos: '%s', '%s'", a->path, b->path);
        CHECK(a->kind == MOCAP_SRC_WEBCAM && a->role == MOCAP_ROLE_FACE && a->width == 1920 && a->sync_method == MOCAP_SYNC_CLOCK &&
                  a->sync_offset == 1.5 && fabs(a->clock_error - 0.0012) < 1e-15 && strcmp(a->name, s.name) == 0,
              "campos da fonte 1");
        CHECK(b->rotation == 90 && b->has_audio && b->sync_scale == 1.0001 && b->frame_count == 120 &&
                  memcmp(b->frame_time, p.frame_time, 120 * sizeof(double)) == 0,
              "fonte 2: tempos idênticos, bit a bit");
    }
    if (r.track_count == 2) {
        float* q = mocap_track_at(&r.tracks[0], 17, 40);
        CHECK(q && q[0] == 640.25f && q[1] == 360.5f && q[2] == 0.875f && r.tracks[0].source == 1, "ponto 2D relido");
        CHECK(mocap_track_at(&r.tracks[1], 89, 23)[2] == 1.75f && r.tracks[1].source == -1, "junta 3D relida");
    }
    if (r.extra_count == 1)
        CHECK(memcmp(r.extra[0].tag, "CALB", 4) == 0 && r.extra[0].version == 3 && r.extra[0].size == 5 &&
                  memcmp(r.extra[0].data, "lente", 5) == 0,
              "pedaço desconhecido mantido");
    // the source's path is stored relative: the take moved with its videos still finds them
    FILE* f = tl_fopen(path, "rb");
    char raw[4096] = "";
    size_t got = f ? fread(raw, 1, sizeof raw, f) : 0;
    if (f) fclose(f);
    bool rel = false;
    for (size_t i = 1; i + 9 < got && !rel; i++) rel = memcmp(raw + i, "cam_a.mp4", 9) == 0 && raw[i - 1] != '/' && raw[i - 1] != '\\';
    CHECK(rel, "caminho relativo dentro do arquivo");
    // a removed source takes its tracks along, the later ones are renumbered
    MocapTake c;
    CHECK(mocap_take_copy(&c, &r), "cópia do take");
    mocap_take_remove_source(&c, 0);
    CHECK(c.source_count == 1 && c.track_count == 2 && c.tracks[0].source == 0, "fonte removida, faixas renumeradas");
    mocap_take_remove_source(&c, 0);
    CHECK(c.track_count == 1 && c.tracks[0].source == -1, "só a faixa do take fica");
    mocap_take_free(&c);
    // broken files
    FILE* w = tl_fopen(MT_DIR "/cortado.tlmocap", "wb");
    if (w) {
        fwrite(raw, 1, got > 60 ? got - 40 : got / 2, w);
        fclose(w);
    }
    MocapTake bad;
    mocap_take_init(&bad);
    CHECK(!mocap_take_load(&bad, MT_DIR "/cortado.tlmocap", err, sizeof err) && err[0], "arquivo cortado recusado: %s", err);
    CHECK(!mocap_take_load(&bad, TLENDER_SOURCE_DIR "/VERSION", err, sizeof err), "arquivo de outro tipo recusado");
    mocap_take_free(&bad);
    mocap_take_free(&r);
    mocap_take_free(&k);
    mocap_source_free(&s);
    mocap_source_free(&p);
}

static void test_mocap_take_tlend(void) {
    printf("mocap: takes no .tlend (v98)\n");
    static Scene a, b;
    scene_init_default(&a);
    char abs_take[1024];
    snprintf(abs_take, sizeof abs_take, "%s", MT_DIR "/pulo" MOCAP_TAKE_EXT);
    CHECK(mocap_refs_add(&a.mocap_takes, "Pulo com giro", abs_take) == 0, "take na cena");
    CHECK(mocap_refs_add(&a.mocap_takes, "", "D:/capturas/corrida.tlmocap") == 1 && mocap_refs_add(&a.mocap_takes, "x", abs_take) == 0,
          "segundo take; o mesmo arquivo não repete");
    a.mocap_takes->active = 1;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    CHECK(scene_save_file(&a, &v, "tlender_test_mocap.tlend", err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, &v, "tlender_test_mocap.tlend", err, sizeof err), "abrir: %s", err);
    CHECK(b.mocap_takes && b.mocap_takes->count == 2 && b.mocap_takes->active == 1, "lista relida");
    if (b.mocap_takes && b.mocap_takes->count == 2) {
        CHECK(strcmp(b.mocap_takes->items[0].name, "x") == 0 && strcmp(b.mocap_takes->items[1].name, "corrida.tlmocap") == 0,
              "nomes: '%s', '%s'", b.mocap_takes->items[0].name, b.mocap_takes->items[1].name);
        CHECK(strcmp(b.mocap_takes->items[1].path, "D:/capturas/corrida.tlmocap") == 0, "caminho absoluto fora da pasta");
        // the first one is under the file's folder (".", the tests' folder): relative in the file, the same file again
        CHECK(strstr(b.mocap_takes->items[0].path, "pulo" MOCAP_TAKE_EXT) != NULL, "caminho relativo resolvido: %s", b.mocap_takes->items[0].path);
    }
    FILE* f = tl_fopen("tlender_test_mocap.tlend", "rb");
    char head[32] = "";
    if (f) {
        if (!fgets(head, sizeof head, f)) head[0] = 0;
        fclose(f);
    }
    int head_version = 0;
    sscanf(head, "%*s %d", &head_version);
    CHECK(head_version >= 98, "versão 98 ou mais nova no cabeçalho (o bloco dos takes): %s", head);
    scene_clear(&b);
    // an older file (v92, before the block) opens with no takes
    CHECK(scene_load_file(&b, &v, TLENDER_SOURCE_DIR "/rt_final_v87.tlend", err, sizeof err), "arquivo antigo abre: %s", err);
    CHECK(b.mocap_takes == NULL, "arquivo antigo: sem takes de mocap");
    scene_clear(&b);
    scene_clear(&a);
}

static void test_mocap_take_clock(void) {
    printf("mocap: relógio comum (estilo NTP)\n");
    // the phone's clock: 1234.5 s ahead and 40 ppm fast; Wi-Fi delays of 2..60 ms, unequal ways, a few very late
    static MocapClock c; // 128 KB: not on the stack
    mocap_clock_reset(&c);
    uint32_t rng = 7;
    double offset = 1234.5, drift = 40e-6;
    for (int i = 0; i < 400; i++) {
        double t0 = 100.0 + i * 1.0; // one exchange a second over almost 7 minutes
        rng = rng * 1664525u + 1013904223u;
        double out = 0.001 + (rng >> 8) % 1000 * 0.00003, back = 0.001 + (rng >> 18) % 1000 * 0.00005;
        if (i % 37 == 5) out += 0.3;
        double t1 = t0 + out + offset + drift * (t0 + out - 100.0), t2 = t1 + 0.0004;
        double t3 = t0 + out + 0.0004 * (1.0 / (1.0 + drift)) + back;
        mocap_clock_add(&c, t0, t1, t2, t3);
    }
    CHECK(mocap_clock_solve(&c), "estimativa");
    double at = 300.0, want = at + offset + drift * (at - 100.0);
    double e1 = fabs(mocap_clock_to_remote(&c, at) - want);
    double e2 = fabs(mocap_clock_to_remote(&c, 499.0) - (499.0 + offset + drift * 399.0));
    CHECK(e1 < 0.002 && e2 < 0.002, "erro do relógio %.2f ms e %.2f ms (< 2 ms)", e1 * 1000.0, e2 * 1000.0);
    CHECK(fabs(c.drift - drift) < 15e-6, "deriva %.1f ppm (40)", c.drift * 1e6);
    CHECK(c.error > 0.0 && c.error < 0.005, "incerteza %.2f ms", c.error * 1000.0);
    CHECK(fabs(mocap_clock_to_local(&c, mocap_clock_to_remote(&c, 123.0)) - 123.0) < 1e-9, "ida e volta");
    static MocapClock d;
    mocap_clock_reset(&d);
    CHECK(!mocap_clock_add(&d, 10.0, 0.0, 0.0, 9.0), "resposta antes da pergunta recusada");
}

// The frames of a recorded source: each file frame's drawn number, in order
static int mt_read_numbers(const MocapSource* s, int* out, int cap) {
    int n = 0;
    for (int i = 0; i < s->frame_count && n < cap; i++) {
        int w = 0, h = 0;
        uint8_t* px = video_in_read_rgba(s->path, VIDEO_MOVIE, i + 1, &w, &h);
        if (!px) break;
        out[n++] = mocap_synth_read_number(px, w, h);
        free(px);
    }
    return n;
}

// The file's frames and the times stay one to one: the gap between two frames' drawn numbers (frames the camera
// made) matches the gap between their times
static void mt_check_file(const char* what, const MocapSource* s, double fps) {
    static int num[2048];
    int n = mt_read_numbers(s, num, 2048);
    CHECK(n == s->frame_count, "%s: %d quadros lidos do arquivo, %d tempos", what, n, s->frame_count);
    int bad = 0, back = 0;
    for (int i = 1; i < n; i++) {
        if (num[i] <= num[i - 1]) back++;
        double dt = s->frame_time[i] - s->frame_time[i - 1], dn = (num[i] - num[i - 1]) / fps;
        if (fabs(dt - dn) > 0.6 / fps) bad++;
    }
    CHECK(back == 0, "%s: números dos quadros sempre crescentes (%d voltas)", what, back);
    CHECK(bad <= n / 20, "%s: tempos batem com os quadros do arquivo (%d de %d fora)", what, bad, n);
}

static void test_mocap_take_record(void) {
    printf("mocap: gravar 2 fontes sintéticas (webcam + celular pela rede local) e reabrir o take\n");
    char err[256] = "";
    char media[256];
    snprintf(media, sizeof media, "%s/gravado_fontes", MT_DIR);
    tl_remove_tree(media);
    tl_make_dirs(media);
    // the PC listens; the "phone" finds it and connects with its synthetic camera (24 fps, dropping frames)
    MocapLinkServer* srv = mocap_link_server_start(0, media, err, sizeof err);
    CHECK(srv != NULL, "servidor do PC: %s", err);
    if (!srv) return;
    int port = mocap_link_server_port(srv);
    MocapLinkPeer peers[4];
    int found = mocap_link_discover("127.0.0.1", port, peers, 4, 2.0);
    CHECK(found >= 1 && peers[0].port == port, "o celular acha o PC (%d, porta %d)", found, found ? peers[0].port : 0);
    MocapLinkClient* cl = mocap_link_client_start("127.0.0.1", port, "synth:128x96@24:drop", 0, 0, 0.0, MT_DIR "/no_celular",
                                                  "Celular de teste", err, sizeof err);
    CHECK(cl != NULL, "cliente: %s", err);
    // the local "webcam": 30 fps with a jittery clock
    MocapCam* cam = mocap_cam_open("synth:160x120@30:jitter", 0, 0, 0.0, err, sizeof err);
    CHECK(cam != NULL, "câmera sintética: %s", err);
    double until = tl_time_seconds() + 10.0;
    MocapPhoneInfo info = { 0 };
    while (tl_time_seconds() < until) { // ready: the clock known and a preview in
        if (mocap_link_phone_info(srv, 0, &info) && info.state == MOCAP_PHONE_READY && info.preview_serial > 0) break;
        tl_sleep_seconds(0.02);
    }
    CHECK(info.state == MOCAP_PHONE_READY, "celular pronto (estado %d: %s)", info.state, info.status);
    CHECK(strcmp(info.name, "Celular de teste") == 0 && info.width == 128 && info.height == 96, "apresentação: %s %dx%d",
          info.name, info.width, info.height);
    CHECK(info.clock_valid && fabs(info.clock_offset) < 0.002 && info.clock_error < 0.002,
          "relógio (mesma máquina: ~0): %+.3f ms ± %.3f ms", info.clock_offset * 1000.0, info.clock_error * 1000.0);
    uint8_t* pv = NULL;
    int pw = 0, ph = 0, ps = 0;
    CHECK(mocap_link_phone_preview(srv, 0, &pv, &pw, &ph, &ps) && pw == 128 && ph == 96, "prévia ao vivo %dx%d", pw, ph);
    free(pv);

    MocapTake k;
    mocap_take_init(&k);
    snprintf(k.name, sizeof k.name, "Duas fontes");
    k.clock_origin = tl_time_seconds();
    char cam_path[256];
    snprintf(cam_path, sizeof cam_path, "%s/webcam.avi", media);
    CHECK(cam && mocap_cam_record_start(cam, cam_path, err, sizeof err), "gravar a webcam: %s", err);
    CHECK(mocap_link_record_start(srv, 0, 0, 0.0) == 1, "gravar o celular");
    tl_sleep_seconds(2.0);
    MocapSource web;
    mocap_source_init(&web);
    double first = 0.0;
    CHECK(cam && mocap_cam_record_stop(cam, &web, &first, err, sizeof err), "parar a webcam: %s", err);
    mocap_link_record_stop(srv);
    web.kind = MOCAP_SRC_WEBCAM;
    web.sync_method = MOCAP_SYNC_CLOCK;
    web.sync_offset = first - k.clock_origin;
    web.sync_confidence = 1.0f;
    CHECK(mocap_take_add_source(&k, &web) == 0, "webcam no take");
    until = tl_time_seconds() + 20.0;
    int got = 0;
    while (tl_time_seconds() < until && got == 0) {
        got = mocap_link_collect(srv, &k, k.clock_origin);
        if (!got) tl_sleep_seconds(0.02);
    }
    mocap_link_phone_info(srv, 0, &info);
    CHECK(got == 1 && k.source_count == 2, "vídeo do celular chegou (estado %d: %s)", info.state, info.status);
    CHECK(mocap_link_collect(srv, &k, k.clock_origin) == 0, "a mesma gravação não entra duas vezes");
    mocap_link_client_stop(cl);
    mocap_link_server_stop(srv);
    mocap_cam_close(cam);

    if (k.source_count == 2) {
        const MocapSource *a = &k.sources[0], *b = &k.sources[1];
        CHECK(a->frame_count > 45 && a->frame_count < 75 && a->width == 160 && a->height == 120,
              "webcam: %d quadros (~60) %dx%d", a->frame_count, a->width, a->height);
        CHECK(b->kind == MOCAP_SRC_PHONE && b->sync_method == MOCAP_SYNC_CLOCK && b->width == 128 && b->frame_count > 30 &&
                  b->frame_count < 50,
              "celular: %d quadros (~43 de 48) %dx%d", b->frame_count, b->width, b->height);
        CHECK(mocap_source_variable_rate(b), "celular: fps variável (quadros perdidos)");
        printf("  webcam: %d quadros em %.3f s, início %+.3f s; celular: %d quadros em %.3f s, início %+.3f s, relógio ± %.3f ms\n",
               a->frame_count, a->frame_time[a->frame_count - 1], a->sync_offset, b->frame_count, b->frame_time[b->frame_count - 1],
               b->sync_offset, b->clock_error * 1000.0);
        CHECK(fabs(a->sync_offset) < 0.3 && fabs(b->sync_offset) < 0.5, "as duas começam juntas: %.3f s e %.3f s",
              a->sync_offset, b->sync_offset);
        CHECK(fabs(b->sync_scale - 1.0) < 1e-3 && b->clock_error < 0.002, "escala %.6f, erro %.3f ms", b->sync_scale,
              b->clock_error * 1000.0);
        mt_check_file("webcam", a, 30.0);
        mt_check_file("celular", b, 24.0);
        // the same moment on the two: a frame of each at a take time in the middle shows the same instant within a frame
        double mid = k.duration * 0.5;
        int fa = mocap_source_frame_nearest(a, mid), fb = mocap_source_frame_nearest(b, mid);
        CHECK(fabs(mocap_source_take_time(a, fa) - mid) < 0.5 / 30.0 + 0.004 && fabs(mocap_source_take_time(b, fb) - mid) < 1.5 / 24.0,
              "quadros do mesmo instante: %.3f e %.3f s (take %.3f)", mocap_source_take_time(a, fa), mocap_source_take_time(b, fb), mid);
        // the file source reads the same frames from the webcam's file
        MocapSource fs;
        mocap_source_init(&fs);
        CHECK(mocap_source_from_video(&fs, a->path, err, sizeof err) && fs.frame_count == a->frame_count,
              "a gravação aberta como arquivo de vídeo: %d quadros (%s)", fs.frame_count, err);
        mocap_source_free(&fs);
        // saved and reopened
        char path[256];
        snprintf(path, sizeof path, "%s/gravado%s", MT_DIR, MOCAP_TAKE_EXT);
        mocap_take_update_duration(&k);
        CHECK(mocap_take_save(&k, path, err, sizeof err), "salvar: %s", err);
        MocapTake r;
        mocap_take_init(&r);
        CHECK(mocap_take_load(&r, path, err, sizeof err) && r.source_count == 2, "reabrir: %s", err);
        if (r.source_count == 2) {
            bool same = true;
            for (int i = 0; i < 2; i++) {
                const MocapSource *x = &k.sources[i], *y = &r.sources[i];
                same = same && x->frame_count == y->frame_count && x->sync_offset == y->sync_offset && x->kind == y->kind &&
                       x->sync_scale == y->sync_scale && strcmp(x->path, y->path) == 0 &&
                       memcmp(x->frame_time, y->frame_time, (size_t)x->frame_count * sizeof(double)) == 0;
            }
            CHECK(same, "take reaberto igual ao gravado");
            CHECK(fabs(r.clock_origin - k.clock_origin) < 1e-9 && fabs(r.duration - k.duration) < 1e-12, "origem e duração");
            mt_check_file("celular reaberto", &r.sources[1], 24.0);
        }
        mocap_take_free(&r);
    }
    mocap_source_free(&web);
    mocap_take_free(&k);
}

// The phone's synthetic camera alone, recorded here: how many frames it drops by design (about 1 in 9)
static void test_mocap_take_synth_drop(void) {
    char err[256] = "";
    MocapCam* c = mocap_cam_open("synth:128x96@24:drop", 0, 0, 0.0, err, sizeof err);
    CHECK(c != NULL, "câmera sintética: %s", err);
    if (!c) return;
    tl_sleep_seconds(0.2);
    CHECK(mocap_cam_record_start(c, MT_DIR "/sozinha.avi", err, sizeof err), "gravar: %s", err);
    tl_sleep_seconds(2.0);
    MocapSource s;
    mocap_source_init(&s);
    int dropped = mocap_cam_frames_dropped(c);
    CHECK(mocap_cam_record_stop(c, &s, NULL, err, sizeof err), "parar: %s", err);
    printf("  sintética 24 qps com perdas: %d quadros em 2 s, %d perdidos pelo gravador\n", s.frame_count, dropped);
    CHECK(dropped == 0 && s.frame_count > 36 && s.frame_count < 48, "%d quadros (~43), %d perdidos pelo gravador", s.frame_count, dropped);
    mocap_source_free(&s);
    mocap_cam_close(c);
}

static void test_mocap_take_webcams(void) {
    printf("mocap: câmeras deste PC\n");
    MocapCamDevice* d = calloc(12, sizeof *d);
    int n = mocap_cam_list(d, 12, true);
    CHECK(n >= 1 && strncmp(d[n - 1].id, "synth:", 6) == 0, "a câmera sintética vem por último");
    for (int i = 0; i < n; i++) {
        printf("  %s: %d modos", d[i].name, d[i].mode_count);
        if (d[i].mode_count) printf(" (o maior: %d x %d @ %.0f %s)", d[i].modes[0].width, d[i].modes[0].height, d[i].modes[0].fps, d[i].modes[0].format);
        printf("\n");
        CHECK(d[i].name[0] && d[i].id[0], "câmera %d com nome e id", i);
    }
    if (n > 0) {
        int m = mocap_cam_pick_mode(&d[n - 1], 640, 480, 30.0);
        CHECK(m >= 0 && d[n - 1].modes[m].width == 640, "modo mais próximo de 640x480");
    }
    free(d);
}

// `tlender_tests mocap-webcam` (not in the suite: needs a camera): the first real webcam at 1080p30 (or the closest),
// 2 s recorded to MP4 through the Media Foundation, the file read back with as many frames as times
static void test_mocap_webcam_real(void) {
    printf("mocap: webcam de verdade\n");
    MocapCamDevice* d = calloc(12, sizeof *d);
    int n = mocap_cam_list(d, 12, false);
    CHECK(n > 0, "alguma webcam ligada");
    if (n <= 0) {
        free(d);
        return;
    }
    int m = mocap_cam_pick_mode(&d[0], 1920, 1080, 30.0);
    printf("  %s: modo %d x %d @ %.0f %s\n", d[0].name, d[0].modes[m].width, d[0].modes[m].height, d[0].modes[m].fps, d[0].modes[m].format);
    char err[256] = "";
    double t0 = tl_time_seconds();
    MocapCam* c = mocap_cam_open(d[0].id, d[0].modes[m].width, d[0].modes[m].height, d[0].modes[m].fps, err, sizeof err);
    CHECK(c != NULL, "abrir: %s", err);
    if (!c) {
        free(d);
        return;
    }
    printf("  aberta em %.2f s\n", tl_time_seconds() - t0);
    uint8_t* px = NULL;
    int w = 0, h = 0, serial = 0;
    bool seen = false;
    for (double until = tl_time_seconds() + 4.0; !seen && tl_time_seconds() < until;) { // the first exposure can take a while
        tl_sleep_seconds(0.05);
        seen = mocap_cam_preview(c, 320, &px, &w, &h, &serial, NULL);
    }
    printf("  primeira imagem em %.2f s\n", tl_time_seconds() - t0);
    tl_sleep_seconds(1.0);
    CHECK(seen && w == 320, "prévia %dx%d, %.1f qps chegando", w, h, mocap_cam_rate(c));
    free(px);
    tl_make_dirs(MT_DIR);
    t0 = tl_time_seconds();
    CHECK(mocap_cam_record_start(c, MT_DIR "/webcam_real", err, sizeof err), "gravar: %s", err);
    printf("  gravação começou em %.2f s\n", tl_time_seconds() - t0);
    tl_sleep_seconds(2.0);
    MocapSource s;
    mocap_source_init(&s);
    int dropped = mocap_cam_frames_dropped(c);
    CHECK(mocap_cam_record_stop(c, &s, NULL, err, sizeof err), "parar: %s", err);
    mocap_cam_close(c);
    printf("  %s: %d quadros, %.2f qps medido, %d perdidos, fps variável: %s\n", s.path, s.frame_count, mocap_source_measured_fps(&s),
           dropped, mocap_source_variable_rate(&s) ? "sim" : "não");
    CHECK(s.frame_count >= 20, "quadros gravados: %d", s.frame_count);
    MocapSource f;
    mocap_source_init(&f);
    CHECK(mocap_source_from_video(&f, s.path, err, sizeof err) && f.frame_count == s.frame_count,
          "o MP4 tem os mesmos %d quadros (%d) %s", s.frame_count, f.frame_count, err);
    mocap_source_free(&f);
    mocap_source_free(&s);
    free(d);
    video_in_shutdown();
}

static void test_mocap_take_all(void) {
    test_mocap_take_pure();
    test_mocap_take_tlend();
    test_mocap_take_clock();
    test_mocap_take_webcams();
    test_mocap_take_synth_drop();
    test_mocap_take_record();
    video_in_shutdown();
}

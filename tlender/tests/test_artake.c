// B4: the ARCore take (artake.h, the RealScan's take format). tlender_tests artake [take folder]
//   - a synthetic take written and read back (tomada.json, quadros.bin, imu.bin, profundidade.bin, planos.json), the
//     sensor -> video rotation (a world point projected both ways lands on the same video pixel), the pose priors,
//     the one-file pack for the Wi-Fi and back (byte for byte; a cut pack and a name with a path refused), the clip's
//     "artake" flag in the .tlend;
//   - with a take folder (the RealScan's selftest-e2e takes carry ARCore-like poses, verdade.json the truth): opened as
//     a clip (the lens and the rolling shutter from the take), tracked and solved with the poses as priors and without,
//     the cameras against the truth (after a similarity and directly, in meters).
#include "artake.h"
#include "mocap_link.h"

#define ATK_DIR "artake_tmp"

static void atk_view(int i, int n, float view[16], double Rr[9], double tr[3]) {
    // a camera walking along x and turning a little, looking down -z of ARCore's world (Y up); OpenCV camera
    double a = 0.3 * sin(i * 0.05), u = (double)i / (n > 1 ? n - 1 : 1);
    double C[3] = { -0.5 + u, 1.4 + 0.05 * sin(i * 0.2), 0.3 * u };
    // R = rotation about Y by a, then the OpenCV flip (y down, z forward = -Z of the world)
    double ca = cos(a), sa = sin(a);
    double Ry[9] = { ca, 0, sa, 0, 1, 0, -sa, 0, ca };     // camera -> world (GL camera: looks -Z)
    double F[9] = { 1, 0, 0, 0, -1, 0, 0, 0, -1 };         // GL camera -> OpenCV camera
    double R[9];                                            // world -> OpenCV camera = F Ry^T
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) {
            double s = 0;
            for (int k = 0; k < 3; k++) s += F[r * 3 + k] * Ry[c * 3 + k];
            R[r * 3 + c] = s;
        }
    double t[3];
    for (int r = 0; r < 3; r++) t[r] = -(R[r * 3] * C[0] + R[r * 3 + 1] * C[1] + R[r * 3 + 2] * C[2]);
    if (view) {
        memset(view, 0, sizeof(float) * 16);
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) view[c * 4 + r] = (float)R[r * 3 + c];
            view[12 + r] = (float)t[r];
        }
        view[15] = 1;
    }
    if (Rr) memcpy(Rr, R, sizeof R);
    if (tr) memcpy(tr, t, sizeof t);
}

static bool atk_same_file(const char* a, const char* b) {
    FILE* fa = tl_fopen(a, "rb");
    FILE* fb = tl_fopen(b, "rb");
    bool same = fa && fb;
    while (same) {
        int x = fgetc(fa), y = fgetc(fb);
        if (x != y) same = false;
        if (x == EOF || y == EOF) break;
    }
    if (fa) fclose(fa);
    if (fb) fclose(fb);
    return same;
}

// --- B4: the blocks of the security review of the take received over the Wi-Fi (falha da revisão em 25/11/2026) -----
static void atk_count_one(void* user, const char* name) {
    (void)name;
    (*(int*)user)++;
}
static int atk_count(const char* dir) { // files and folders in a folder (0 when there is none)
    int n = 0;
    tl_list_dir(dir, atk_count_one, &n); // files only
    tl_list_subdirs(dir, atk_count_one, &n);
    return n;
}
// A pack with one file: its name, its declared size and the n bytes that follow
static void atk_pack_one(const char* path, const char* name, uint64_t declared, const char* data, size_t n) {
    FILE* b = tl_fopen(path, "wb");
    if (!b) return;
    fwrite("TLTAKE\0\0", 1, 8, b);
    uint32_t v[2] = { 1, 1 };
    fwrite(v, 4, 2, b);
    uint32_t nl = (uint32_t)strlen(name);
    fwrite(&nl, 4, 1, b);
    fwrite(name, 1, nl, b);
    fwrite(&declared, 8, 1, b);
    if (n) fwrite(data, 1, n, b);
    fclose(b);
}
static uint8_t* atk_slurp(const char* path, size_t* n) {
    *n = 0;
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* p = sz > 0 ? malloc((size_t)sz) : NULL;
    if (p && fread(p, 1, (size_t)sz, f) == (size_t)sz) *n = (size_t)sz;
    fclose(f);
    return p;
}

static void atk_security(const char* pk) {
    char err[256] = "", out[1024] = "", recv[256], evil[256];
    snprintf(recv, sizeof recv, "%s/recebidas_seg", ATK_DIR);
    tl_remove_tree(recv);
    tl_make_dirs(recv);
    snprintf(evil, sizeof evil, "%s/reservado%s", ATK_DIR, ARTAKE_PACK_EXT);
    // 2. Windows' reserved names (with or without an extension, any case) and a final dot or space: refused, nothing
    // made (fopen("CON") writes to the console and "NUL" swallows the file on Windows)
    static const char* bad[] = { "CON", "nul.txt", "Aux", "PRN.json", "COM1", "com9.bin", "LPT1", "lpt9.x", "CONIN$",
                                 "tomada.json.", "video.mp4 ", "COM\xc2\xb9", "a<b", "a|b", "a?b", "a*b", "a\"b", "x\x01" };
    int nbad = (int)(sizeof bad / sizeof *bad), refused = 0;
    for (int i = 0; i < nbad; i++) {
        atk_pack_one(evil, bad[i], 2, "oi", 2);
        bool un = artake_unpack(evil, recv, out, sizeof out, err, sizeof err);
        if (!un && !artake_safe_name(bad[i])) refused++;
        else printf("    aceito: \"%s\"\n", bad[i]);
    }
    CHECK(refused == nbad && atk_count(recv) == 0,
          "nomes reservados do Windows e finais com ponto/espaço recusados: %d de %d, %d pasta(s) deixada(s)", refused, nbad,
          atk_count(recv));
    tl_remove_tree(recv);
    tl_make_dirs(recv);
    static const char* good[] = { "tomada.json", "quadros.bin", "CONTA.txt", "console.log", "com10", "lpt", "nuls.bin" };
    bool all_good = true;
    for (int i = 0; i < (int)(sizeof good / sizeof *good); i++) all_good = all_good && artake_safe_name(good[i]);
    CHECK(all_good, "os nomes comuns continuam aceitos (CONTA.txt, com10, nuls.bin...)");
    // 1. the limits: the whole take, one file, a .json; the folder made for it is deleted
    CHECK(!artake_unpack_ex(pk, recv, 100, 0, out, sizeof out, err, sizeof err) && atk_count(recv) == 0,
          "tomada acima do teto total recusada e apagada (%s)", err);
    CHECK(!artake_unpack_ex(pk, recv, 0, 100, out, sizeof out, err, sizeof err) && atk_count(recv) == 0,
          "arquivo acima do teto por arquivo recusado e apagado (%s)", err);
    atk_pack_one(evil, "planos.json", ARTAKE_MAX_META_BYTES + 1, NULL, 0);
    CHECK(!artake_unpack(evil, recv, out, sizeof out, err, sizeof err) && strstr(err, "limite") && atk_count(recv) == 0,
          ".json acima de %d MB recusado pelo tamanho declarado (%s)", (int)(ARTAKE_MAX_META_BYTES >> 20), err);
    atk_pack_one(evil, "video.mp4", 1000, "abc", 3); // declares more than the pack has
    CHECK(!artake_unpack(evil, recv, out, sizeof out, err, sizeof err) && atk_count(recv) == 0,
          "pacote cortado não deixa a pasta parcial (%s)", err);
    CHECK(artake_unpack_ex(pk, recv, 0, 0, out, sizeof out, err, sizeof err) && atk_count(recv) == 1,
          "a tomada boa ainda desempacota com os tetos padrão (%s)", err);
    // 1 + 4. over the link: the PC's take server (local network only, takes only)
    char media[256], tomadas[300], lerr[256] = "", msg[600] = "";
    snprintf(media, sizeof media, "%s/pc_midia_seg", ATK_DIR);
    snprintf(tomadas, sizeof tomadas, "%s/tomadas", media);
    tl_remove_tree(media);
    MocapServerOpts op;
    memset(&op, 0, sizeof op);
    op.local_only = op.takes_only = true;
    op.take_max_bytes = 1000;
    MocapLinkServer* srv = mocap_link_server_start_ex(0, media, &op, lerr, sizeof lerr);
    CHECK(srv != NULL, "servidor das tomadas com tetos: %s", lerr);
    if (srv) {
        int port = mocap_link_server_port(srv);
        bool sent = mocap_link_send_take("127.0.0.1", port, pk, "celular", NULL, NULL, msg, sizeof msg);
        CHECK(!sent && atk_count(tomadas) == 0 && atk_count(media) <= 1,
              "tomada maior que o teto do PC (1000 bytes) recusada e apagada: \"%s\" (%d na mídia)", msg, atk_count(media));
        mocap_link_server_stop(srv);
    }
    size_t pn = 0;
    uint8_t* pdata = atk_slurp(pk, &pn);
    op.take_max_bytes = 0; // the defaults
    srv = mocap_link_server_start_ex(0, media, &op, lerr, sizeof lerr);
    if (srv && pdata) {
        int port = mocap_link_server_port(srv);
        bool lied = mocap_link_test_send_take_raw("127.0.0.1", port, ARTAKE_PACK_EXT, 64, pdata, pn, msg, sizeof msg);
        CHECK(!lied && msg[0] && atk_count(tomadas) == 0 && atk_count(media) <= 1,
              "dados além do tamanho declarado (64 de %d bytes) recusados e apagados: \"%s\"", (int)pn, msg);
        bool garbage = mocap_link_test_send_take_raw("127.0.0.1", port, ARTAKE_PACK_EXT, 5, "lixo!", 5, msg, sizeof msg);
        CHECK(!garbage && msg[0] && atk_count(tomadas) == 0 && atk_count(media) <= 1,
              "pacote que não desempacota é apagado e o celular sabe: \"%s\"", msg);
        bool video = mocap_link_test_send_take_raw("127.0.0.1", port, ".mp4", 5, "video", 5, msg, sizeof msg);
        CHECK(!video && msg[0] && atk_count(media) <= 1, "o servidor das tomadas não grava vídeos: \"%s\"", msg);
        bool huge = mocap_link_test_send_take_raw("127.0.0.1", port, ARTAKE_PACK_EXT, ARTAKE_MAX_TAKE_BYTES + 1, "x", 1,
                                                  msg, sizeof msg);
        CHECK(!huge && msg[0] && atk_count(media) <= 1, "tamanho declarado acima de 8 GB recusado de cara: \"%s\"", msg);
        bool ok = mocap_link_send_take("127.0.0.1", port, pk, "celular", NULL, NULL, msg, sizeof msg);
        CHECK(ok && atk_count(tomadas) == 1, "a tomada boa chega pelo servidor restrito (127.0.0.1 é local): %s", msg);
        MocapPhoneInfo info;
        bool ip = false;
        for (int i = 0; i < mocap_link_phone_count(srv); i++)
            if (mocap_link_phone_info(srv, i, &info) && info.take && strcmp(info.address, "127.0.0.1") == 0) ip = true;
        CHECK(ip, "o PC guarda o IP de quem enviou (127.0.0.1)");
        char last[64];
        CHECK(mocap_link_server_refused(srv, last, sizeof last) == 0, "nenhuma conexão local recusada");
    }
    if (srv) mocap_link_server_stop(srv);
    free(pdata);
    // 6. the mocap's and the VCam's servers (no opts: every origin) refuse a take (falha do tester em 25/11/2026: they
    // unpacked it, the VCam's in ./tomadas of the current folder)
    {
        char mm[256], mt[300];
        snprintf(mm, sizeof mm, "%s/pc_midia_mocap", ATK_DIR);
        snprintf(mt, sizeof mt, "%s/tomadas", mm);
        tl_remove_tree(mm);
        MocapLinkServer* ms = mocap_link_server_start(0, mm, lerr, sizeof lerr);
        CHECK(ms != NULL, "servidor do mocap: %s", lerr);
        if (ms) {
            bool sent = mocap_link_send_take("127.0.0.1", mocap_link_server_port(ms), pk, "celular", NULL, NULL, msg, sizeof msg);
            CHECK(!sent && atk_count(mt) == 0 && atk_count(mm) <= 1,
                  "o servidor do mocap recusa a tomada (só a porta das tomadas aceita): \"%s\" (%d na mídia)", msg,
                  atk_count(mm));
            mocap_link_server_stop(ms);
        }
    }
    // 4. the local network
    static const char* local[] = { "127.0.0.1", "10.0.0.5", "172.16.0.1", "172.31.255.254", "192.168.1.20", "169.254.3.4" };
    static const char* outside[] = { "8.8.8.8", "172.32.0.1", "172.15.255.255", "192.169.0.1", "100.64.0.1", "1.2.3.4",
                                     "11.0.0.1", "0.0.0.0", "255.255.255.255", "224.0.0.1", "lixo", "" };
    int lok = 0, ook = 0;
    for (int i = 0; i < 6; i++) lok += mocap_link_addr_is_local(local[i]);
    for (int i = 0; i < 12; i++) ook += !mocap_link_addr_is_local(outside[i]);
    CHECK(lok == 6 && ook == 12, "rede local: %d de 6 aceitos, %d de 12 de fora recusados", lok, ook);
}

// The clip's flag after a .tlend trip; strip: the file without the " artake 1" (a .tlend from before the B4)
static int atk_tlend_artake(bool flag, bool strip) {
    static Scene sc, ld;
    memset(&sc, 0, sizeof sc);
    scene_init_empty(&sc);
    sc.tracking = tracking_ensure(&sc);
    int got = -1;
    if (sc.tracking) {
        sc.tracking->clips = calloc(1, sizeof(MovieClip));
        MovieClip* c = &sc.tracking->clips[0];
        clip_init(c, "tomada");
        c->width = 1080, c->height = 1920, c->frames = 10, c->fps = 30;
        c->artake = flag;
        c->detect_dense = true; // another flag on the same line (" dense 1")
        sc.tracking->clip_count = sc.tracking->clip_cap = 1;
        char fp[256];
        snprintf(fp, sizeof fp, "%s/artake_flag.txt", ATK_DIR);
        FILE* o = tl_fopen(fp, "wb");
        if (o) {
            tracking_save_tlend(o, &sc, fp);
            fclose(o);
        }
        if (strip) {
            size_t n = 0;
            uint8_t* t = atk_slurp(fp, &n);
            if (t && n) {
                char* s = realloc(t, n + 1);
                if (s) {
                    t = (uint8_t*)s;
                    t[n] = 0;
                    char* hit = strstr(s, " artake 1");
                    if (hit) memmove(hit, hit + 9, strlen(hit + 9) + 1);
                    o = tl_fopen(fp, "wb");
                    if (o) fputs(s, o), fclose(o);
                }
            }
            free(t);
        }
        memset(&ld, 0, sizeof ld);
        scene_init_empty(&ld);
        FILE* i2 = tl_fopen(fp, "rb");
        size_t cap = 4096;
        char* line = malloc(cap);
        if (i2 && line && fgets(line, (int)cap, i2)) {
            line[strcspn(line, "\r\n")] = 0;
            if (tracking_load_tlend(i2, &line, &cap, &ld, fp) && ld.tracking && ld.tracking->clip_count == 1)
                got = ld.tracking->clips[0].artake ? 1 : 0;
        }
        free(line);
        if (i2) fclose(i2);
        scene_clear(&ld);
    }
    scene_clear(&sc);
    return got;
}

static void atk_synthetic(void) {
    printf("artake: tomada sintética, ida e volta\n");
    char dir[256];
    snprintf(dir, sizeof dir, "%s/tomada_sint", ATK_DIR);
    tl_make_dirs(dir);
    const int N = 60, SW = 1920, SH = 1080;
    ArTakeInfo in;
    artake_info_default(&in);
    snprintf(in.name, sizeof in.name, "tomada_sint");
    snprintf(in.created, sizeof in.created, "2026-11-25 12:00:00");
    snprintf(in.device, sizeof in.device, "samsung SM-S918B \"teste\"");
    snprintf(in.app, sizeof in.app, "Tlender Mobile");
    snprintf(in.encoder, sizeof in.encoder, "c2.qti.avc.encoder");
    in.sensor_w = SW, in.sensor_h = SH, in.rotation = 90;
    artake_rot_size(in.rotation, SW, SH, &in.width, &in.height);
    in.sensor_orientation = 90, in.fps = 30, in.bitrate = 40000000, in.frames = N, in.duration = N / 30.0;
    in.focus_locked = 1, in.depth = 1, in.depth_maps = 3, in.imu_samples = 1000, in.gyro_hz = 400, in.accel_hz = 400;
    in.planes = 2;
    snprintf(in.warnings[0], sizeof in.warnings[0], "exposição automática (o ARCore não deixa travar)");
    in.warning_count = 1;
    CHECK(artake_write_info(dir, &in), "tomada.json gravado");
    char p[512];
    snprintf(p, sizeof p, "%s/quadros.bin", dir);
    FILE* f = tl_fopen(p, "wb");
    ArTakeFrame* fr = calloc((size_t)N, sizeof *fr);
    for (int i = 0; f && fr && i < N; i++) {
        ArTakeFrame* q = &fr[i];
        q->index = (uint32_t)i;
        q->flags = i == 7 ? 0 : ARTAKE_TRACKING | ARTAKE_EXPOSURE | (i % 20 == 0 ? ARTAKE_DEPTH : 0);
        q->timestamp_ns = 1000000000LL + (int64_t)i * 33333333LL;
        q->pts_us = (int64_t)i * 33333;
        atk_view(i, N, q->view, NULL, NULL);
        q->fx = 1450.5f, q->fy = 1451.0f, q->cx = 962.0f, q->cy = 538.5f;
        q->exposure_ns = 8000000, q->frame_duration_ns = 33333333, q->rs_skew_ns = i % 3 ? 16000000 : 17000000;
        q->iso = 200, q->ois = 1, q->eis = 0, q->af_state = 255, q->ae_state = 2, q->features = (uint16_t)(100 + i);
        q->ang_speed = 12.5f, q->lin_speed = 0.4f, q->blur_px = 1.2f, q->luma = 110;
    }
    if (f && fr) fwrite(fr, sizeof *fr, (size_t)N, f);
    if (f) fclose(f);
    snprintf(p, sizeof p, "%s/imu.bin", dir);
    f = tl_fopen(p, "wb");
    for (int i = 0; f && i < 1000; i++) {
        ArTakeImu m = { 1000000000LL + (int64_t)i * 2500000LL, (uint32_t)(i & 1), { 0.01f * i, -0.02f, 9.81f } };
        fwrite(&m, sizeof m, 1, f);
    }
    if (f) fclose(f);
    snprintf(p, sizeof p, "%s/profundidade.bin", dir);
    f = tl_fopen(p, "wb");
    for (int k = 0; f && k < 3; k++) {
        ArTakeDepth d;
        memset(&d, 0, sizeof d);
        d.t_ns = fr ? fr[k * 20].timestamp_ns : 0, d.frame = (uint32_t)(k * 20), d.w = 16, d.h = 12;
        d.fx = 12.1f, d.fy = 12.1f, d.cx = 8, d.cy = 6, d.has_conf = k != 1;
        atk_view(k * 20, N, d.view, NULL, NULL);
        fwrite(&d, sizeof d, 1, f);
        uint16_t mm[16 * 12];
        uint8_t cf[16 * 12];
        for (int i = 0; i < 16 * 12; i++) mm[i] = (uint16_t)(1000 + i), cf[i] = (uint8_t)i;
        fwrite(mm, 2, 16 * 12, f);
        if (d.has_conf) fwrite(cf, 1, 16 * 12, f);
    }
    if (f) fclose(f);
    snprintf(p, sizeof p, "%s/planos.json", dir);
    f = tl_fopen(p, "wb");
    if (f) {
        fprintf(f, "{\"planos\": [\n  {\"tipo\": \"chao\", \"pose\": [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1], \"extensao\": [2, 3], \"poligono\": [0,0, 1,0, 1,1]},\n");
        fprintf(f, "  {\"tipo\": \"parede\", \"pose\": [1,0,0,0, 0,0,1,0, 0,-1,0,0, 0,1,-2,1], \"extensao\": [1, 2], \"poligono\": []}\n]}\n");
        fclose(f);
    }
    // read back
    ArTake t;
    char err[256] = "";
    bool rd = artake_read(dir, &t, err, sizeof err);
    CHECK(rd, "tomada lida: %s", err);
    if (rd) {
        CHECK(t.frame_count == N && t.tracked == N - 1, "quadros %d (com pose %d)", t.frame_count, t.tracked);
        CHECK(fr && memcmp(t.frames, fr, sizeof *fr * (size_t)N) == 0, "quadros.bin igual byte a byte");
        CHECK(t.imu_count == 1000 && t.depth_count == 3 && t.plane_count == 2, "IMU %d, profundidade %d, planos %d",
              t.imu_count, t.depth_count, t.plane_count);
        const ArTakeInfo* r = &t.info;
        CHECK(r->rotation == 90 && r->width == SH && r->height == SW && r->sensor_w == SW && r->sensor_h == SH &&
                  fabs(r->fps - 30) < 1e-6 && r->frames == N && r->focus_locked == 1 && r->depth == 1 &&
                  r->imu_samples == 1000 && strcmp(r->device, in.device) == 0 && strcmp(r->encoder, in.encoder) == 0 &&
                  strcmp(r->orientation, "retrato") == 0 && r->warning_count == 1 && strcmp(r->warnings[0], in.warnings[0]) == 0,
              "tomada.json ida e volta (%dx%d, rotação %d, %s, '%s')", r->width, r->height, r->rotation, r->orientation,
              r->device);
        // the rotation: a world point through the sensor camera and its intrinsics, the pixel turned by 90 degrees
        // clockwise (the video), against the video camera and its intrinsics
        double worst = 0;
        for (int i = 0; i < N; i++) {
            double R[9], tr[3], C[3], Rs[9], ts[3];
            if (!artake_frame_camera(&t, i, R, tr, C)) continue;
            atk_view(i, N, NULL, Rs, ts);
            double X[3] = { 0.2 + 0.01 * i, 1.1, -2.5 };
            double xs[3], xv[3];
            for (int r2 = 0; r2 < 3; r2++) {
                xs[r2] = ts[r2] + Rs[r2 * 3] * X[0] + Rs[r2 * 3 + 1] * X[1] + Rs[r2 * 3 + 2] * X[2];
                xv[r2] = tr[r2] + R[r2 * 3] * X[0] + R[r2 * 3 + 1] * X[1] + R[r2 * 3 + 2] * X[2];
            }
            const ArTakeFrame* q = &t.frames[i];
            double us = q->fx * xs[0] / xs[2] + q->cx, vs = q->fy * xs[1] / xs[2] + q->cy;
            double uv_ = SH - vs, vv_ = us; // 90 degrees clockwise: (u, v) -> (sh - v, u)
            float vi[4];
            artake_frame_intr(&t, i, vi);
            double uv = vi[0] * xv[0] / xv[2] + vi[2], vv = vi[1] * xv[1] / xv[2] + vi[3];
            double e = hypot(uv - uv_, vv - vv_);
            if (e > worst) worst = e;
            double c2 = hypot(hypot(C[0] - (-0.5 + (double)i / (N - 1)), C[1] - (1.4 + 0.05 * sin(i * 0.2))), C[2] - 0.3 * i / (N - 1));
            if (c2 > 1e-4) worst = 1e9;
        }
        CHECK(worst < 1e-3, "sensor -> vídeo: o mesmo pixel pelos dois caminhos e o centro certo (pior %.6f px)", worst);
        int axis = -1;
        float rs = artake_rolling(&t, &axis);
        CHECK(fabsf(rs - 0.016f) < 1e-6f && axis == ROLL_COLS_RIGHT, "rolling shutter: mediana %.4f s, sentido %d (colunas da direita)",
              rs, axis);
        TrackPosePrior* pr = NULL;
        int np = artake_priors(&t, &pr);
        bool pok = np == N - 1 && pr;
        for (int k = 0; pok && k < np; k++) {
            int i = pr[k].frame - 1;
            double R[9], tr[3], C[3];
            pok = artake_frame_camera(&t, i, R, tr, C) && fabs(pr[k].R[4] - R[4]) < 1e-6 && fabs(pr[k].C.x - C[0]) < 1e-5;
        }
        CHECK(pok && pr[7].frame == 9, "priors: %d (sem o quadro 8, que não rastreou), quadro do clipe = índice + 1", np);
        free(pr);
        // the clip's lens from the take (a video of the same size)
        MovieClip c;
        memset(&c, 0, sizeof c);
        c.width = SH, c.height = SW, c.camera.sensor_mm = 36;
        artake_apply_clip(&t, &c);
        float fpx = c.camera.focal_mm * c.width / 36.0f;
        CHECK(c.artake && fabsf(fpx - 1451.0f) < 0.01f && fabsf(c.camera.principal[0] - (SH - 538.5f)) < 0.01f &&
                  fabsf(c.camera.principal[1] - 962.0f) < 0.01f && fabsf(c.camera.rolling_s - 0.016f) < 1e-6f &&
                  c.camera.rolling_axis == ROLL_COLS_RIGHT,
              "lente do clipe: focal %.1f px, centro (%.1f, %.1f), rolling %.3f s", fpx, c.camera.principal[0],
              c.camera.principal[1], c.camera.rolling_s);
        artake_free(&t);
    }
    free(fr);
    // the pack for the Wi-Fi and back
    char pk[256], recv[256], out[1024] = "";
    snprintf(pk, sizeof pk, "%s/tomada_sint%s", ATK_DIR, ARTAKE_PACK_EXT);
    snprintf(recv, sizeof recv, "%s/recebidas", ATK_DIR);
    tl_make_dirs(recv);
    bool packed = artake_pack(dir, pk, err, sizeof err);
    CHECK(packed, "empacotada: %s", err);
    bool un = packed && artake_unpack(pk, recv, out, sizeof out, err, sizeof err);
    CHECK(un, "desempacotada em %s: %s", out, err);
    if (un) {
        static const char* files[] = { "tomada.json", "quadros.bin", "imu.bin", "profundidade.bin", "planos.json" };
        bool same = true;
        for (int i = 0; i < 5; i++) {
            char a[600], b[1200];
            snprintf(a, sizeof a, "%s/%s", dir, files[i]);
            snprintf(b, sizeof b, "%s/%s", out, files[i]);
            same = same && atk_same_file(a, b);
        }
        CHECK(same, "os 5 arquivos iguais byte a byte depois do Wi-Fi");
        ArTake t2;
        CHECK(artake_read(out, &t2, err, sizeof err) && t2.frame_count == N, "a tomada recebida abre (%s)", err);
        artake_free(&t2);
        char out2[1024] = "";
        CHECK(artake_unpack(pk, recv, out2, sizeof out2, err, sizeof err) && strcmp(out2, out) != 0,
              "a segunda vez vai para outra pasta (%s)", out2);
    }
    // over the link (127.0.0.1): the phone sends the pack, the PC unpacks it in media_dir/tomadas and says so
    if (packed) {
        char media[256], lerr[256] = "";
        snprintf(media, sizeof media, "%s/pc_midia", ATK_DIR);
        MocapServerOpts op = { 0 };
        op.local_only = op.takes_only = true; // the take server's (ui_artake.c)
        MocapLinkServer* srv = mocap_link_server_start_ex(0, media, &op, lerr, sizeof lerr);
        CHECK(srv != NULL, "servidor das tomadas: %s", lerr);
        if (srv) {
            volatile int prog = 0;
            char msg[600] = "";
            double t0 = tl_time_seconds();
            bool sent = mocap_link_send_take("127.0.0.1", mocap_link_server_port(srv), pk, "celular de teste", &prog, NULL,
                                             msg, sizeof msg);
            CHECK(sent && prog == 100, "enviada pelo link e confirmada pelo PC em %.2f s (%s)", tl_time_seconds() - t0, msg);
            MocapPhoneInfo info;
            memset(&info, 0, sizeof info);
            bool got = false;
            for (int i = 0; i < mocap_link_phone_count(srv) && !got; i++)
                if (mocap_link_phone_info(srv, i, &info) && info.take && info.take_dir[0]) got = true;
            CHECK(got && info.state == MOCAP_PHONE_DONE, "o PC registrou a tomada recebida (%s)", info.take_dir);
            if (got) {
                char a[600], b[1200];
                snprintf(a, sizeof a, "%s/quadros.bin", dir);
                snprintf(b, sizeof b, "%s/quadros.bin", info.take_dir);
                bool same = atk_same_file(a, b);
                snprintf(a, sizeof a, "%s/profundidade.bin", dir);
                snprintf(b, sizeof b, "%s/profundidade.bin", info.take_dir);
                same = same && atk_same_file(a, b);
                CHECK(same && artake_is_dir(info.take_dir), "a tomada recebida pelo link é igual à do celular");
            }
            mocap_link_server_stop(srv);
        }
    }
    // a cut pack and a name with a path are refused
    {
        char cut[256];
        snprintf(cut, sizeof cut, "%s/cortada%s", ATK_DIR, ARTAKE_PACK_EXT);
        FILE* a = tl_fopen(pk, "rb");
        FILE* b = tl_fopen(cut, "wb");
        for (int k = 0; a && b && k < 3000; k++) {
            int ch = fgetc(a);
            if (ch == EOF) break;
            fputc(ch, b);
        }
        if (a) fclose(a);
        if (b) fclose(b);
        CHECK(!artake_unpack(cut, recv, out, sizeof out, err, sizeof err), "pacote cortado recusado (%s)", err);
        char evil[256];
        snprintf(evil, sizeof evil, "%s/mal%s", ATK_DIR, ARTAKE_PACK_EXT);
        b = tl_fopen(evil, "wb");
        if (b) {
            fwrite("TLTAKE\0\0", 1, 8, b);
            uint32_t v[2] = { 1, 1 };
            fwrite(v, 4, 2, b);
            const char* nm = "../fora.txt";
            uint32_t nl = (uint32_t)strlen(nm);
            fwrite(&nl, 4, 1, b);
            fwrite(nm, 1, nl, b);
            uint64_t sz = 2;
            fwrite(&sz, 8, 1, b);
            fwrite("oi", 1, 2, b);
            fclose(b);
        }
        uint64_t fsz;
        int64_t mt;
        bool isd;
        CHECK(!artake_unpack(evil, recv, out, sizeof out, err, sizeof err) && !tl_file_stat(ATK_DIR "/fora.txt", &fsz, &mt, &isd),
              "nome com caminho (../) recusado");
    }
    // the clip's flag in the .tlend (" artake 1" at the end of clipset, like " dense 1")
    {
        static Scene sc, ld;
        memset(&sc, 0, sizeof sc);
        scene_init_empty(&sc);
        sc.tracking = tracking_ensure(&sc);
        bool ok = false;
        if (sc.tracking) {
            sc.tracking->clips = calloc(1, sizeof(MovieClip));
            MovieClip* c = &sc.tracking->clips[0];
            clip_init(c, "tomada");
            c->width = 1080, c->height = 1920, c->frames = 10, c->fps = 30;
            c->artake = true;
            sc.tracking->clip_count = sc.tracking->clip_cap = 1;
            char fp[256];
            snprintf(fp, sizeof fp, "%s/artake_io.txt", ATK_DIR);
            FILE* o = tl_fopen(fp, "wb");
            if (o) {
                tracking_save_tlend(o, &sc, fp);
                fclose(o);
            }
            memset(&ld, 0, sizeof ld);
            scene_init_empty(&ld);
            FILE* i2 = tl_fopen(fp, "rb");
            size_t cap = 4096;
            char* line = malloc(cap);
            if (i2 && line && fgets(line, (int)cap, i2)) {
                line[strcspn(line, "\r\n")] = 0;
                ok = tracking_load_tlend(i2, &line, &cap, &ld, fp) && ld.tracking && ld.tracking->clip_count == 1 &&
                     ld.tracking->clips[0].artake;
            }
            free(line);
            if (i2) fclose(i2);
            scene_clear(&ld);
        }
        CHECK(ok, "o clipe aberto de uma tomada continua marcado no .tlend");
        scene_clear(&sc);
    }
    // 5. without the line the flag stays false (a clip that is no take, a .tlend from before the B4)
    {
        int plain = atk_tlend_artake(false, false), old = atk_tlend_artake(true, true), kept = atk_tlend_artake(true, false);
        CHECK(plain == 0 && old == 0 && kept == 1,
              "artake falso sem a linha \" artake 1\" no .tlend (clipe comum %d, .tlend antigo %d, tomada %d)", plain, old,
              kept);
    }
    if (packed) atk_security(pk);
}

// The solved cameras against the truth directly (no alignment: the poses' world, meters) and the path's length ratio
static void atk_metric(const RscPoses* A, const RscPoses* T, double* rms_m, double* scale) {
    double s = 0, la = 0, lt = 0;
    int n = 0, prev = -1;
    for (int i = 0; i < A->n && i < T->n; i++) {
        if (!A->ok[i] || !T->ok[i]) continue;
        dvec3 d = dv3_sub(A->C[i], T->C[i]);
        s += dv3_dot(d, d), n++;
        if (prev >= 0) la += dv3_len(dv3_sub(A->C[i], A->C[prev])), lt += dv3_len(dv3_sub(T->C[i], T->C[prev]));
        prev = i;
    }
    *rms_m = n ? sqrt(s / n) : 1e9;
    *scale = lt > 0 ? la / lt : 0;
}

static void atk_take(const char* dir) {
    printf("artake: a tomada %s aberta como clipe, resolvida com as poses do ARCore\n", dir);
    static Scene s;
    scene_init_default(&s);
    ArTake t;
    char err[256] = "";
    int ci = artake_open(&s, dir, &t, err, sizeof err);
    CHECK(ci >= 0, "abrir a tomada: %s", err);
    if (ci < 0) {
        scene_clear(&s);
        return;
    }
    MovieClip* c = &s.tracking->clips[ci];
    float fpx = clip_focal_px(c);
    printf("  %d x %d, %d quadros (%d com a pose do ARCore); lente da tomada: focal %.1f px, centro (%.1f, %.1f), rolling %.1f ms sentido %d\n",
           c->width, c->height, c->frames, t.tracked, fpx, c->camera.principal[0], c->camera.principal[1],
           c->camera.rolling_s * 1000, c->camera.rolling_axis);
    CHECK(c->artake && t.tracked >= 2 && fpx > 0 && c->camera.rolling_s > 0, "o clipe tem a lente e o rolling shutter da tomada");
    // the truth (selftest-e2e: the RealScan's synth_pose)
    RscPoses truth;
    memset(&truth, 0, sizeof truth);
    char p[1200];
    snprintf(p, sizeof p, "%s/verdade.json", dir);
    JsonDoc vd;
    bool have = rsc_json(p, &vd);
    if (have) {
        json_free(&vd);
        rsc_poses_alloc(&truth, c->frames);
        for (int i = 0; i < c->frames; i++) {
            rsc_synth_pose(i, c->frames, truth.R[i], &truth.C[i]);
            truth.ok[i] = true;
        }
    }
    // the ARCore poses themselves against the truth
    if (have) {
        RscPoses ap;
        rsc_poses_alloc(&ap, c->frames);
        for (int i = 0; i < t.frame_count && i < c->frames; i++) {
            double R[9], tr[3], C[3];
            if (!artake_frame_camera(&t, i, R, tr, C)) continue;
            memcpy(ap.R[i], R, sizeof R);
            ap.C[i] = dv3(C[0], C[1], C[2]);
            ap.ok[i] = true;
        }
        double rm, sc;
        atk_metric(&ap, &truth, &rm, &sc);
        RscCmp m = rsc_compare(&ap, &truth);
        printf("  poses do ARCore × verdade: %.1f mm direto, caminho %.4f; depois da semelhança %.3f%%, rotação %.3f°\n", rm * 1000,
               sc, m.pos_rel, m.rot_rms);
        rsc_poses_free(&ap);
    }
    AutoTrackSettings as;
    auto_track_defaults(&as);
    TrackRunStats st;
    int made = track_auto(c, 0, 1, c->frames, &as, NULL, &st);
    printf("  rastreamento automático: %d trackers\n", made);
    for (int k = 0; k < 2; k++) {
        MovieClip cc;
        clip_copy(&cc, c);
        if (k == 1) cc.artake = false; // without the poses
        SolveSettings ss;
        solve_settings_default(&ss);
        SolveReport r;
        double t0 = tl_time_seconds();
        bool ok = track_solve(&cc, &ss, NULL, &r);
        RscPoses P;
        rsc_from_clip(&cc, &P);
        printf("  %s: %s %.3f px, %d de %d quadros, focal %.1f px, %d priors, %.1f s\n", k ? "sem as poses" : "com as poses do ARCore",
               ok ? "resolvido" : "FALHOU", r.error, r.cameras, cc.frames, r.focal_px, r.priors_used, tl_time_seconds() - t0);
        if (have && ok) {
            RscCmp m = rsc_compare(&P, &truth);
            double rm, sc;
            atk_metric(&P, &truth, &rm, &sc);
            printf("    câmera × verdade: %.3f%% do caminho depois da semelhança, rotação %.4f°; direto %.1f mm, escala %.4f\n", m.pos_rel,
                   m.rot_rms, rm * 1000, sc);
            if (k == 0) {
                CHECK(r.priors_used >= 2, "o solve usou as poses do ARCore (%d)", r.priors_used);
                CHECK(fabs(sc - 1) < 0.02 && rm < 0.05, "com as poses: escala em metros (%.4f) e a câmera a %.1f mm da verdade", sc,
                      rm * 1000);
                CHECK(m.pos_rel < 0.5, "com as poses: trajetória a %.3f%% da verdade", m.pos_rel);
            }
        }
        if (k == 0) CHECK(ok && r.error < 1.0f, "com as poses: resolvido (%.3f px)", r.error);
        rsc_poses_free(&P);
        clip_free(&cc);
    }
    if (have) rsc_poses_free(&truth);
    artake_free(&t);
    scene_clear(&s);
}

#include "test_artake_b5.c"

static int artake_test(const char* dir) {
    tl_make_dirs(ATK_DIR);
    atk_synthetic();
    atk_b5();
    if (dir && dir[0]) atk_take(dir);
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

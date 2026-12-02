// The automatic roto's speed (26/11/2026, roto_auto.h "Speed"): the quality presets, the job on its own thread against
// the synchronous run (the same mattes), cancel, a layer that goes away, SAM 2's embedding cache, the two passes
// (preview, then the fine matte) and the early stop of a repropagation.
//   tlender_tests roto-speed                 these checks (also inside `roto` and the whole suite)
//   tlender_tests roto-speed-video <folder>  the reference video (TLENDER_KEY_VIDEO): a pin's latency, the preview of
//                                            the whole clip, the fine pass, a correction repropagated, before x after
// Included by test_core.c after test_key.c (roto_new_mask, roto_blob_frame, key_video_pins).

// The blob clip of test_roto.c as a PNG sequence (the job reads its frames from files, as the editor's clip)
static bool rs_write_blob_clip(const char* dir, int frames, char* first, size_t cap) {
    tl_make_dirs(dir);
    uint8_t* px = malloc((size_t)RA_W * RA_H * 4);
    bool ok = px != NULL;
    for (int f = 1; ok && f <= frames; f++) {
        RotoRGB img = { 0 };
        ok = roto_blob_frame(NULL, f, &img);
        for (int y = 0; ok && y < RA_H; y++)
            for (int x = 0; x < RA_W; x++) {
                const float* c = img.p + ((size_t)y * RA_W + x) * 3;
                uint8_t* o = px + ((size_t)(RA_H - 1 - y) * RA_W + x) * 4;
                for (int k = 0; k < 3; k++) o[k] = (uint8_t)lrintf(fminf(fmaxf(c[k], 0.0f), 1.0f) * 255.0f);
                o[3] = 255;
            }
        roto_rgb_free(&img);
        char p[1100];
        snprintf(p, sizeof p, "%s/blob_%04d.png", dir, f);
        if (ok) ok = png_write_rgba(p, px, RA_W, RA_H);
        if (f == 1) snprintf(first, cap, "%s", p);
    }
    free(px);
    return ok;
}

static bool rs_clip(RotoClip* c, const char* first) {
    memset(c, 0, sizeof *c);
    snprintf(c->path, sizeof c->path, "%s", first);
    c->kind = VIDEO_SEQUENCE;
    const VideoInfo* vi = video_info(first, VIDEO_SEQUENCE);
    if (!vi || vi->kind != VIDEO_SEQUENCE) return false;
    image_user_for_video(&c->user, vi);
    return true;
}

// The largest difference between two layers' mattes over frames 1..n (16 bits), the frames both have, the mean IoU.
static int rs_compare(const MaskLayer* a, const MaskLayer* b, int n, int* both, double* iou) {
    int worst = 0;
    *both = 0, *iou = 0;
    for (int f = 1; f <= n; f++) {
        int w, h, w2, h2;
        uint16_t* x = mask_matte_get16(a, f, &w, &h);
        uint16_t* y = mask_matte_get16(b, f, &w2, &h2);
        if (x && y && w == w2 && h == h2) {
            (*both)++;
            uint8_t* x8 = mask_matte_get(a, f, &w, &h);
            uint8_t* y8 = mask_matte_get(b, f, &w, &h);
            *iou += x8 && y8 ? roto_iou(x8, y8, w, h) : 0;
            free(x8), free(y8);
            for (size_t i = 0; i < (size_t)w * h; i++) {
                int d = abs((int)x[i] - (int)y[i]);
                if (d > worst) worst = d;
            }
        }
        free(x), free(y);
    }
    if (*both) *iou /= *both;
    return worst;
}

static void rs_seed_box(MaskLayer* l) {
    MaskSeed sd = { 1, { 30.0f / RA_W, 40.0f / RA_H, 132.0f / RA_W, 122.0f / RA_H }, 0, NULL };
    mask_seed_set(l, &sd);
}

static void test_roto_speed_quality(void) {
    RotoAutoParams p;
    roto_auto_params_default(&p);
    RotoQuality q0 = roto_auto_params_quality_of(&p);
    roto_auto_params_quality(&p, ROTO_QUALITY_FAST);
    RotoQuality q1 = roto_auto_params_quality_of(&p);
    int m1 = p.matting;
    roto_auto_params_quality(&p, ROTO_QUALITY_GOOD);
    RotoQuality q2 = roto_auto_params_quality_of(&p);
    roto_auto_params_quality(&p, ROTO_QUALITY_MAX);
    CHECK(q0 == ROTO_QUALITY_MAX && q1 == ROTO_QUALITY_FAST && m1 == ROTO_MATTING_EDGE && q2 == ROTO_QUALITY_GOOD &&
              roto_auto_params_quality_of(&p) == ROTO_QUALITY_MAX && p.matting == ROTO_MATTING_AUTO && p.key_hq,
          "roto-speed: qualidade Rápida/Boa/Máxima nos parâmetros (padrão Máxima)");
}

// The own engine (no SAM): the job's mattes are the synchronous run's, bit for bit; cancel; a layer renamed meanwhile.
static void test_roto_speed_job_own(const char* first) {
    MaskSet set;
    Mask* m = roto_new_mask(&set, RA_W, RA_H);
    m->frame_start = 1, m->frame_end = 16;
    int ls = mask_add_layer(m, "Síncrona", MASK_LAYER_MATTE), lj = mask_add_layer(m, "Trabalho", MASK_LAYER_MATTE);
    rs_seed_box(&m->layers[ls]);
    rs_seed_box(&m->layers[lj]);
    RotoClip clip;
    bool ok = rs_clip(&clip, first);
    CHECK(ok, "roto-speed: a sequência do teste abre como clipe");
    if (!ok) {
        mask_set_free(&set);
        return;
    }
    RotoAutoParams p;
    roto_auto_params_default(&p);
    p.engine = ROTO_ENGINE_OWN;
    char err[256] = "";
    int ns = roto_auto_run(m, ls, 1, 16, false, roto_clip_color, &clip, &p, err, sizeof err);
    m->active_layer = lj;
    ok = roto_job_start(m, lj, ROTO_JOB_PROPAGATE, 1, 16, false, &clip, &p, err, sizeof err);
    RotoJobInfo ji;
    roto_job_wait(&set, &ji);
    int both = 0;
    double iou = 0;
    int worst = rs_compare(&m->layers[ls], &m->layers[lj], 16, &both, &iou);
    CHECK(ok && ns == 16 && ji.finished && ji.made == 16 && both == 16 && worst == 0,
          "roto-speed: trabalho na thread = execução síncrona (próprio, 16 quadros: %d/%d, diferença máx. %d, %s)", ji.made,
          both, worst, ji.err);
    // cancel: a longer run stopped after its first frames
    int lc = mask_add_layer(m, "Cancelada", MASK_LAYER_MATTE);
    rs_seed_box(&m->layers[lc]);
    m->frame_end = 16;
    ok = roto_job_start(m, lc, ROTO_JOB_PROPAGATE, 1, 16, false, &clip, &p, err, sizeof err);
    double t0 = tl_time_seconds();
    int got = 0;
    while (ok && got < 2 && tl_time_seconds() - t0 < 30) {
        got += roto_job_poll(&set, &ji);
        tl_sleep_seconds(0.002);
    }
    roto_job_cancel();
    roto_job_wait(&set, &ji);
    int frames = mask_matte_frames(&m->layers[lc]), contiguous = 0;
    while (contiguous < 16 && mask_matte_has(&m->layers[lc], contiguous + 1)) contiguous++;
    CHECK(ok && ji.cancelled && frames >= 2 && frames < 16 && contiguous == frames,
          "roto-speed: cancelar para no meio e o que já veio fica (%d quadro(s), seguidos %d)", frames, contiguous);
    // the layer renamed while the job runs: its frames are dropped, the job cancelled
    int lr = mask_add_layer(m, "Renomeada", MASK_LAYER_MATTE);
    rs_seed_box(&m->layers[lr]);
    ok = roto_job_start(m, lr, ROTO_JOB_PROPAGATE, 1, 16, false, &clip, &p, err, sizeof err);
    snprintf(m->layers[lr].name, sizeof m->layers[lr].name, "Outro nome");
    roto_job_wait(&set, &ji);
    CHECK(ok && mask_matte_frames(&m->layers[lr]) == 0 && !roto_job_running(),
          "roto-speed: camada que mudou durante o trabalho não recebe quadros (%d)", mask_matte_frames(&m->layers[lr]));
    mask_set_free(&set);
}

// SAM 2: the embedding cache (the same logits without the encoder), the two passes against the single one, Fast is 8
// bits, the early stop of a repropagation.
static void test_roto_speed_sam(const char* first) {
    char why[512] = "";
    if (!roto_sam_available(why, sizeof why)) {
        printf("    roto-speed: SAM 2 pulado: %s\n", why);
        return;
    }
    RotoClip clip;
    if (!rs_clip(&clip, first)) return;
    RotoSam* sam = roto_sam_get(why, sizeof why);
    RotoRGB img = { 0 };
    bool ok = sam && roto_clip_color(&clip, 3, &img);
    if (ok) { // the cache: a frame prompted twice, the second without the encoder, the same logits
        float pts[1][3] = { { 80.0f, 80.0f, 1 } };
        RotoSeedPx sp = { { 1, 0, 0, 0 }, 1, (const float(*)[3])pts, 6.0f, NULL };
        float* l1 = malloc(sizeof(float) * ROTO_SAM_LOW * ROTO_SAM_LOW);
        float* l2 = malloc(sizeof(float) * ROTO_SAM_LOW * ROTO_SAM_LOW);
        float s1 = 0, s2 = 0;
        int hits, misses;
        roto_sam_embed_stats(NULL, NULL, true);
        RotoSamVideo* v1 = roto_sam_video_begin(sam, img.w, img.h, 16, false);
        bool a = v1 && roto_sam_video_prompt(v1, 3, &img, &sp, l1, &s1, why, sizeof why);
        double t1[5], t2[5];
        roto_sam_video_times(v1, t1);
        roto_sam_video_end(v1);
        RotoSamVideo* v2 = roto_sam_video_begin(sam, img.w, img.h, 16, false);
        bool b = v2 && roto_sam_video_prompt(v2, 3, &img, &sp, l2, &s2, why, sizeof why);
        roto_sam_video_times(v2, t2);
        roto_sam_video_end(v2);
        roto_sam_embed_stats(&hits, &misses, true);
        bool same = a && b && s1 == s2 && memcmp(l1, l2, sizeof(float) * ROTO_SAM_LOW * ROTO_SAM_LOW) == 0;
        CHECK(same && hits == 1 && misses == 1 && t2[0] == 0 && t2[4] == 0,
              "roto-speed: cache do SAM: o 2º pin no mesmo quadro sem codificador (%d acerto, %d falta; codificador %.0f -> %.0f ms; decodificador %.0f ms)",
              hits, misses, t1[0] * 1000, t2[0] * 1000, t2[2] * 1000);
        free(l1), free(l2);
    }
    roto_rgb_free(&img);
    MaskSet set;
    Mask* m = roto_new_mask(&set, RA_W, RA_H);
    m->frame_start = 1, m->frame_end = 16;
    int ls = mask_add_layer(m, "Síncrona", MASK_LAYER_MATTE), lj = mask_add_layer(m, "Duas passadas", MASK_LAYER_MATTE);
    int lf = mask_add_layer(m, "Rápida", MASK_LAYER_MATTE);
    rs_seed_box(&m->layers[ls]);
    rs_seed_box(&m->layers[lj]);
    rs_seed_box(&m->layers[lf]);
    RotoAutoParams p;
    roto_auto_params_default(&p);
    p.engine = ROTO_ENGINE_SAM;
    char err[512] = "";
    int ns = roto_auto_run(m, ls, 1, 16, false, roto_clip_color, &clip, &p, err, sizeof err);
    RotoJobInfo ji;
    ok = roto_job_start(m, lj, ROTO_JOB_PROPAGATE, 1, 16, false, &clip, &p, err, sizeof err);
    roto_job_wait(&set, &ji);
    int both = 0;
    double iou = 0;
    int worst = rs_compare(&m->layers[ls], &m->layers[lj], 16, &both, &iou);
    CHECK(ok && ns == 16 && ji.made == 16 && both == 16 && iou > 0.999 && worst <= 1024 &&
              mask_matte_bits(&m->layers[lj], 8) == mask_matte_bits(&m->layers[ls], 8),
          "roto-speed: prévia + recorte fino = passada única de antes (SAM, 16 quadros, IoU %.5f, diferença máx. %d/65535, %s)", iou,
          worst, ji.err);
    // Fast: the preview is the result (8 bits, the soft edge)
    RotoAutoParams pf = p;
    roto_auto_params_quality(&pf, ROTO_QUALITY_FAST);
    ok = roto_job_start(m, lf, ROTO_JOB_PROPAGATE, 1, 16, false, &clip, &pf, err, sizeof err);
    roto_job_wait(&set, &ji);
    int eight = 0;
    for (int f = 1; f <= 16; f++) eight += mask_matte_bits(&m->layers[lf], f) == 8;
    worst = rs_compare(&m->layers[ls], &m->layers[lf], 16, &both, &iou);
    CHECK(ok && eight == 16 && iou > 0.97, "roto-speed: Rápida = só a prévia (8 bits em %d/16, IoU contra a fina %.4f)", eight, iou);
    // a repropagation from frame 6 with nothing changed: it stops early, the frames after stay
    int before = mask_matte_frames(&m->layers[lj]);
    ok = roto_job_start(m, lj, ROTO_JOB_PROPAGATE, 6, 16, false, &clip, &p, err, sizeof err);
    roto_job_wait(&set, &ji);
    worst = rs_compare(&m->layers[ls], &m->layers[lj], 16, &both, &iou);
    CHECK(ok && ji.made > 0 && ji.made < 11 && ji.stopped_at != INT_MIN && mask_matte_frames(&m->layers[lj]) == before &&
              iou > 0.995,
          "roto-speed: repropagar sem mudança para cedo (refez %d de 11, parou no %d; IoU contra o de antes %.4f)", ji.made,
          ji.stopped_at, iou);
    // a pin (the job's segment): the preview first, the fine matte after
    int lp = mask_add_layer(m, "Pin", MASK_LAYER_MATTE);
    float pts[1][3] = { { 80.0f / RA_W, 80.0f / RA_H, 1 } };
    MaskSeed sc = { 1, { 1, 0, 0, 0 }, 1, pts };
    mask_seed_set(&m->layers[lp], &sc);
    ok = roto_job_start(m, lp, ROTO_JOB_SEGMENT, 1, 1, true, &clip, &p, err, sizeof err);
    double t0 = tl_time_seconds(), first_at = -1;
    int bits_first = 0;
    for (;;) {
        int n = roto_job_poll(&set, &ji);
        if (n > 0 && first_at < 0) first_at = tl_time_seconds() - t0, bits_first = mask_matte_bits(&m->layers[lp], 1);
        if (!ji.running) break;
        tl_sleep_seconds(0.002);
    }
    roto_job_poll(&set, &ji);
    CHECK(ok && first_at >= 0 && bits_first == 8 && mask_matte_bits(&m->layers[lp], 1) == 16,
          "roto-speed: pin: prévia em %.0f ms (8 bits), depois o recorte fino (16 bits)", first_at * 1000);
    mask_set_free(&set);
}

// Falha do smoke de UI em 26/11/2026 (roto-fix item 1): o recorte fino da Boa parou num quadro (137/227) e o Esc não
// cancelava. A interface troca a lista de pedidos do decodificador a cada quadro (app_video_tick -> video_in_prefetch
// com os quadros da agulha): o quadro que a thread do trabalho pediu saía da lista e ela esperava para sempre. Aqui a
// "interface" é este laço: a agulha parada no quadro 1, o prefetch dela de 1 em 1 ms, enquanto o trabalho propaga; e um
// segundo trabalho cancelado no meio tem que terminar logo.
static bool rs_ui_loop(MaskSet* set, const RotoClip* clip, double limit, int cancel_after, RotoJobInfo* last) {
    static const int ph[4] = { 1, 2, 3, 4 };
    double t0 = tl_time_seconds(), tc = -1;
    int got = 0;
    memset(last, 0, sizeof *last);
    for (;;) {
        video_in_prefetch(clip->path, clip->kind, ph, 4);
        RotoJobInfo ji;
        got += roto_job_poll(set, &ji);
        if (ji.finished) *last = ji;
        if (!ji.running) return true;
        if (cancel_after > 0 && got >= cancel_after && tc < 0) roto_job_cancel(), tc = tl_time_seconds();
        double now = tl_time_seconds();
        if (now - t0 > limit || (tc >= 0 && now - tc > 3.0)) return false;
        tl_sleep_seconds(0.001);
    }
}

// The same at the decoder (video_in.h): a blocking read (video_in_read_rgba, what the job, the mocap's threads and the
// renders use) while another thread replaces the wish list as fast as it can (the interface's prefetch). Before the fix
// the reader's frame left the list and it waited for good.
typedef struct RsBlocked {
    const char* path;
    int frame;
    volatile int32_t done;
    bool ok;
} RsBlocked;

static int rs_blocked_read(void* arg) {
    RsBlocked* b = arg;
    int w = 0, h = 0;
    uint8_t* px = video_in_read_rgba(b->path, VIDEO_SEQUENCE, b->frame, &w, &h);
    b->ok = px && w == RA_W && h == RA_H;
    free(px);
    tl_atomic_store(&b->done, 1);
    return 0;
}

static void test_roto_fix_video_in_wait(void) {
    char first[1200] = "";
    bool ok = rs_write_blob_clip("roto_fix_wait_tmp", 40, first, sizeof first);
    CHECK(ok, "roto-fix: sequência do teste da espera gravada");
    if (!ok) return;
    static const int ph[4] = { 1, 2, 3, 4 };
    int stuck = 0, reads = 0;
    for (int run = 0; run < 8; run++) {
        video_in_reload(first); // nothing in the cache
        video_in_prefetch(first, VIDEO_SEQUENCE, ph, 4);
        RsBlocked b = { first, 10 + run * 3, 0, false };
        TlThread* t = tl_thread_start(rs_blocked_read, &b);
        if (!t) continue;
        double t0 = tl_time_seconds();
        while (!tl_atomic_load(&b.done) && tl_time_seconds() - t0 < 5.0) video_in_prefetch(first, VIDEO_SEQUENCE, ph, 4);
        if (!tl_atomic_load(&b.done)) { // stuck: its frame asked for again so the thread ends
            stuck++;
            int fr = b.frame;
            while (!tl_atomic_load(&b.done)) video_in_prefetch(first, VIDEO_SEQUENCE, &fr, 1), tl_sleep_seconds(0.01);
        }
        tl_thread_join(t);
        reads += b.ok;
    }
    CHECK(stuck == 0 && reads == 8,
          "roto-fix: leitura que espera o quadro sobrevive ao prefetch trocando a lista (%d de 8 travaram, %d lidas)", stuck,
          reads);
}

static void test_roto_speed_ui_prefetch(void) {
    char first[1200] = "";
    bool ok = rs_write_blob_clip("roto_fix_prefetch_tmp", 24, first, sizeof first);
    RotoClip clip;
    ok = ok && rs_clip(&clip, first);
    CHECK(ok, "roto-fix: sequência do teste do prefetch gravada");
    if (!ok) return;
    MaskSet set;
    Mask* m = roto_new_mask(&set, RA_W, RA_H);
    m->frame_start = 1, m->frame_end = 24;
    RotoAutoParams p;
    roto_auto_params_default(&p);
    p.engine = ROTO_ENGINE_OWN;
    char err[256] = "";
    int total = 0, stuck = 0;
    for (int run = 0; run < 6; run++) { // each run reads the frames again (the source reloaded: nothing in the cache)
        video_in_reload(clip.path);
        int l = mask_add_layer(m, "Prefetch", MASK_LAYER_MATTE);
        rs_seed_box(&m->layers[l]);
        RotoJobInfo ji;
        bool st = roto_job_start(m, l, ROTO_JOB_PROPAGATE, 1, 24, false, &clip, &p, err, sizeof err);
        bool ended = st && rs_ui_loop(&set, &clip, 20.0, 0, &ji);
        if (!ended) { // stuck: the frames asked for again so the reader gets its own, then the next run
            stuck++;
            int all[24];
            for (int f = 0; f < 24; f++) all[f] = f + 1;
            roto_job_cancel();
            for (double t = tl_time_seconds(); roto_job_running() && tl_time_seconds() - t < 10;) {
                video_in_prefetch(clip.path, clip.kind, all, 24);
                roto_job_poll(&set, &ji);
                tl_sleep_seconds(0.01);
            }
        }
        total += mask_matte_frames(&m->layers[l]);
    }
    CHECK(stuck == 0 && total == 6 * 24,
          "roto-fix: propagar com a interface pedindo os quadros da agulha não trava (%d de 6 travaram, %d/%d quadros)", stuck,
          total, 6 * 24);
    // Esc (roto_job_cancel) in the middle, the playhead's prefetch going on: the job ends within 3 s
    video_in_reload(clip.path);
    int lc = mask_add_layer(m, "Esc", MASK_LAYER_MATTE);
    rs_seed_box(&m->layers[lc]);
    RotoJobInfo ji;
    ok = roto_job_start(m, lc, ROTO_JOB_PROPAGATE, 1, 24, false, &clip, &p, err, sizeof err);
    bool ended = ok && rs_ui_loop(&set, &clip, 20.0, 3, &ji);
    CHECK(ended && ji.cancelled && !ji.err[0], "roto-fix: Esc no meio termina o trabalho logo, sem erro (%d quadro(s) ficaram)",
          mask_matte_frames(&m->layers[lc]));
    if (!ended) {
        int all[24];
        for (int f = 0; f < 24; f++) all[f] = f + 1;
        for (double t = tl_time_seconds(); roto_job_running() && tl_time_seconds() - t < 10;) {
            video_in_prefetch(clip.path, clip.kind, all, 24);
            roto_job_poll(&set, &ji);
            tl_sleep_seconds(0.01);
        }
    }
    mask_set_free(&set);
}

// Smoke de UI de 26/11/2026, itens 2 e 3 do roto-fix: exportar travava a interface (~6 min na thread principal, sem
// progresso nem cancelar) e gravava o intervalo da máscara (250 quadros para um vídeo de 243, só 45 recortados).
static void test_roto_fix_export(void) {
    char first[1200] = "";
    bool ok = rs_write_blob_clip("roto_fix_export_clip", 24, first, sizeof first);
    RotoClip clip;
    ok = ok && rs_clip(&clip, first);
    CHECK(ok, "roto-fix: sequência do teste de exportar gravada");
    if (!ok) return;
    MaskSet set;
    Mask* m = roto_new_mask(&set, RA_W, RA_H);
    m->frame_start = 1, m->frame_end = 30; // the scene's range, longer than the clip
    int l = mask_add_layer(m, "Recorte", MASK_LAYER_MATTE);
    rs_seed_box(&m->layers[l]);
    RotoAutoParams p;
    roto_auto_params_default(&p);
    p.engine = ROTO_ENGINE_OWN;
    char err[256] = "";
    int made = roto_auto_run(m, l, 1, 16, false, roto_clip_color, &clip, &p, err, sizeof err);
    int a = 0, b = 0;
    bool r = roto_export_range(m, &clip, &a, &b);
    int uncut = roto_export_uncut(m, a, b);
    CHECK(made == 16 && r && a == 1 && b == 24 && uncut == 8,
          "roto-fix: o intervalo exportado segue o clipe (%d a %d de 1 a 30) e conta os sem recorte (%d de 24)", a, b, uncut);
    // the cut on its own threads: the call returns at once, the files come, it says where
    tl_make_dirs("roto_fix_export_out");
    RotoCutoutParams cp;
    roto_cutout_params_default(&cp);
    double t0 = tl_time_seconds();
    ok = roto_export_start(m, &clip, a, b, "roto_fix_export_out/recorte_####", ROTO_EXPORT_RGBA16, &cp, err, sizeof err);
    double t_start = tl_time_seconds() - t0;
    RotoExportInfo xi;
    roto_export_wait(&xi);
    int64_t size = 0, mtime = 0;
    bool f1 = tl_file_info("roto_fix_export_out/recorte_0001.png", &size, &mtime) && size > 0;
    bool f24 = tl_file_info("roto_fix_export_out/recorte_0024.png", &size, &mtime) && size > 0;
    bool f25 = tl_file_info("roto_fix_export_out/recorte_0025.png", &size, &mtime);
    CHECK(ok && t_start < 0.2 && xi.finished && !xi.cancelled && xi.written == 24 && xi.uncut == 8 && f1 && f24 && !f25 &&
              strstr(xi.file, "roto_fix_export_out") && strstr(xi.file, "recorte_0001.png"),
          "roto-fix: exportar recorte fora da thread principal (início %.0f ms, %d imagens em %.2f s, em \"%s\", %s)",
          t_start * 1000, xi.written, xi.seconds, xi.file, xi.err);
    // Cancelar: a big alpha export stopped after its first frames ends soon; what was written stays
    m->width = m->height = 3000;
    ok = roto_export_start(m, &clip, a, b, "roto_fix_export_out/alfa_####", ROTO_EXPORT_ALPHA16, NULL, err, sizeof err);
    for (double t = tl_time_seconds(); ok && tl_time_seconds() - t < 60;) {
        roto_export_poll(&xi);
        if (xi.done >= 1 || !xi.running) break;
        tl_sleep_seconds(0.002);
    }
    roto_export_cancel();
    double tc = tl_time_seconds();
    roto_export_wait(&xi);
    double t_cancel = tl_time_seconds() - tc;
    CHECK(ok && xi.cancelled && xi.written >= 1 && xi.written < 24 && t_cancel < 5.0 && !xi.err[0],
          "roto-fix: cancelar a exportação para logo (%d de 24 gravadas, %.2f s depois do cancelar)", xi.written, t_cancel);
    mask_set_free(&set);
}

// Smoke de UI de 26/11/2026, itens 4 a 6 do roto-fix: o clique que fechava a tela de abertura virava pin; o passo Qualidade
// nunca ficava pronto e a vista dizia "Passo N de 4" contra os 5 do painel; "Automático" virava "Automatic Easing" e as
// dicas falavam do painel "Cut" com a aba chamada "Clip".
extern const I18nEntry g_i18n_entries[]; // i18n_table.c
extern const int g_i18n_entry_count;

static void test_roto_fix_guide(void) {
    RotoGuide g;
    roto_guide(true, 1, 1, true, false, &g);
    bool q = g.done[4] && g.next == 3;
    roto_guide(true, 1, 24, true, true, &g);
    bool all = g.done[1] && g.done[2] && g.done[3] && g.done[4] && g.done[5] && g.next == 5;
    roto_guide(true, 1, 24, false, false, &g);
    bool missing = !g.done[4] && g.next == 4;
    CHECK(ROTO_GUIDE_STEPS == 5 && q && all && missing,
          "roto-fix: o guia tem 5 passos, a Qualidade fica pronta com os modelos e vira o próximo passo sem eles");
    bool was = false;
    bool c1 = roto_click_gate(&was, true);  // the splash open: its click closes it
    bool c2 = roto_click_gate(&was, false); // the frame after (the splash was drawn first and already closed)
    bool c3 = roto_click_gate(&was, false);
    CHECK(!c1 && !c2 && c3, "roto-fix: o clique que fecha a tela de abertura não chega aos pins (%d %d %d)", c1, c2, c3);
    i18n_set_language(LANG_EN);
    const char* aut = tr("Automático");
    const char* tab = tr("Recortar");
    char step[128];
    snprintf(step, sizeof step, tr("Passo %d de %d: %s"), 3, ROTO_GUIDE_STEPS, "x");
    int cut_named = 0;
    for (int i = 0; i < g_i18n_entry_count; i++) {
        const char* en = g_i18n_entries[i].text[0];
        if (en && strstr(g_i18n_entries[i].msgid, "Recortar") && (strstr(en, "Cut panel") || strstr(en, "(Cut >") ||
                                                                strstr(en, "in Cut >")))
            cut_named++;
    }
    bool ok = strcmp(aut, "Automatic") == 0 && strcmp(tab, "Clip") == 0 && strcmp(step, "Step 3 of 5: x") == 0 && cut_named == 0;
    i18n_set_language(LANG_PT_BR);
    CHECK(ok, "roto-fix: inglês: \"Automático\" = \"%s\", a aba \"%s\", \"%s\", %d dica(s) com o painel \"Cut\"", aut, tab, step,
          cut_named);
}

static void test_roto_speed_all(void) {
    test_roto_speed_quality();
    test_roto_fix_guide();
    test_roto_fix_export();
    char dir[1100], first[1200] = "";
    snprintf(dir, sizeof dir, "roto_speed_tmp");
    bool ok = rs_write_blob_clip(dir, 16, first, sizeof first);
    CHECK(ok, "roto-speed: sequência de teste gravada");
    if (!ok) return;
    test_roto_speed_job_own(first);
    test_roto_fix_video_in_wait();
    test_roto_speed_ui_prefetch();
    test_roto_speed_sam(first);
}

// --- The reference video: before x after -------------------------------------------------------------------------------------

static double rs_now(void) { return tl_time_seconds(); }

// Polls a job to its end: the seconds to the first frame, to the end of the preview pass, in all.
static void rs_run(MaskSet* set, double* first, double* preview, double* total, RotoJobInfo* out) {
    double t0 = rs_now();
    *first = *preview = -1;
    RotoJobInfo ji;
    for (;;) {
        int n = roto_job_poll(set, &ji);
        if (n > 0 && *first < 0) *first = rs_now() - t0;
        if (ji.pass == 2 && *preview < 0) *preview = rs_now() - t0;
        if (ji.finished) *out = ji;
        if (!ji.running) break;
        tl_sleep_seconds(0.003);
    }
    roto_job_poll(set, &ji);
    *total = rs_now() - t0;
    if (*preview < 0) *preview = *total;
}

// A correction at frame `mid` of a layer already propagated to `last`: the matte there loses the top 4% of the person
// (what a fix with a pin changes), then the propagation again from it. Before, it redid every frame to the end.
static void rs_correction(MaskSet* set, Mask* m, int layer, int mid, int last, const RotoClip* clip, const RotoAutoParams* p,
                          const char* what, int cut_pct) {
    MaskLayer* l = &m->layers[layer];
    int w, h;
    uint16_t* a = mask_matte_get16(l, mid, &w, &h);
    if (!a) return;
    int top = -1, bot = -1; // rows from the bottom: the person's highest and lowest
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (a[(size_t)y * w + x] >= 32768) {
                if (bot < 0) bot = y;
                top = y;
                break;
            }
    int cut = cut_pct > 0 ? top - (top - bot) * cut_pct / 100 : h; // 0: nothing changed
    for (int y = cut; top >= 0 && y < h; y++) memset(a + (size_t)y * w, 0, sizeof *a * (size_t)w);
    mask_matte_set16(l, mid, a, w, h);
    free(a);
    // the frames after, as they were (the IoU of the result against them)
    MaskLayer old;
    mask_layer_copy(&old, l);
    char err[256] = "";
    RotoJobInfo ji;
    double c1, cp, ct;
    roto_job_start(m, layer, ROTO_JOB_PROPAGATE, mid, last, false, clip, p, err, sizeof err);
    rs_run(set, &c1, &cp, &ct, &ji);
    int both = 0;
    double iou = 0;
    rs_compare(&old, l, last, &both, &iou);
    double lo = 1, sum = 0; // frame by frame after the correction (the first 30)
    int nf = 0;
    for (int f = mid + 1; f <= last && f <= mid + 30; f++) {
        int w2, h2;
        uint8_t* x = mask_matte_get(&old, f, &w2, &h2);
        uint8_t* y = mask_matte_get(l, f, &w2, &h2);
        if (x && y) {
            double v = roto_iou(x, y, w2, h2);
            lo = v < lo ? v : lo, sum += v, nf++;
        }
        free(x), free(y);
    }
    printf("    quadros %d..%d contra os de antes: IoU média %.4f, pior %.4f\n", mid + 1, mid + nf, nf ? sum / nf : 0, lo);
    mask_layer_free(&old);
    printf("  %s: quadro %d com %d%% de cima tirado e propagar de novo: %.1f s, refez %d de %d quadro(s)%s%d; IoU contra o de antes %.4f\n",
           what, mid, cut_pct, ct, ji.made, last - mid, ji.stopped_at != INT_MIN ? ", parou cedo no " : ", até o fim ",
           ji.stopped_at != INT_MIN ? ji.stopped_at : last, iou);
}

// tlender_tests roto-speed-fix [last]: the correction alone on the Fast preview (a couple of minutes).
static int roto_speed_fix(int last) {
    const char* path = getenv("TLENDER_KEY_VIDEO");
    const VideoInfo* vi = path && path[0] ? video_info(path, VIDEO_MOVIE) : NULL;
    if (!vi || vi->kind != VIDEO_MOVIE) {
        printf("AVISO: TLENDER_KEY_VIDEO não definida ou ilegível: pulado\n");
        return 0;
    }
    if (last <= 0 || last > vi->frame_count) last = vi->frame_count;
    RotoClip clip;
    memset(&clip, 0, sizeof clip);
    snprintf(clip.path, sizeof clip.path, "%s", path);
    clip.kind = VIDEO_MOVIE;
    image_user_for_video(&clip.user, vi);
    MaskSet set;
    Mask* m = roto_new_mask(&set, vi->width, vi->height);
    m->frame_start = 1, m->frame_end = last;
    float pts[16][3], rad[16];
    int np = key_video_pins(pts, rad, 16);
    MaskSeed sd;
    memset(&sd, 0, sizeof sd);
    sd.frame = 1, sd.box[0] = 1, sd.box[2] = 0, sd.count = np, sd.pts = pts, sd.radius = rad;
    int lf = mask_add_layer(m, "Rápida", MASK_LAYER_MATTE);
    mask_seed_set(&m->layers[lf], &sd);
    RotoAutoParams p;
    roto_auto_params_default(&p);
    roto_auto_params_quality(&p, ROTO_QUALITY_FAST);
    char err[256] = "";
    RotoJobInfo ji;
    double a, b, t;
    roto_job_start(m, lf, ROTO_JOB_PROPAGATE, 1, last, false, &clip, &p, err, sizeof err);
    rs_run(&set, &a, &b, &t, &ji);
    printf("roto-speed-fix: prévia de %d quadros em %.1f s\n", last, t);
    rs_correction(&set, m, lf, (last + 1) / 2, last, &clip, &p, "Rápida", 0);
    rs_correction(&set, m, lf, (last + 1) / 2, last, &clip, &p, "Rápida", 4);
    mask_set_free(&set);
    return 0;
}

static int roto_speed_video(const char* dir, int last) {
    const char* path = getenv("TLENDER_KEY_VIDEO");
    if (!path || !path[0]) {
        printf("AVISO: TLENDER_KEY_VIDEO não definida: o vídeo de referência foi pulado\n");
        return 0;
    }
    const VideoInfo* vi = video_info(path, VIDEO_MOVIE);
    if (!vi || vi->kind != VIDEO_MOVIE) {
        printf("roto-speed-video: não consegui ler o vídeo\n");
        return 1;
    }
    if (last <= 0 || last > vi->frame_count) last = vi->frame_count;
    tl_make_dirs(dir);
    RotoClip clip;
    memset(&clip, 0, sizeof clip);
    snprintf(clip.path, sizeof clip.path, "%s", path);
    clip.kind = VIDEO_MOVIE;
    image_user_for_video(&clip.user, vi);
    printf("roto-speed-video: %dx%d, %d quadros (até o %d)\n", vi->width, vi->height, vi->frame_count, last);
    MaskSet set;
    Mask* m = roto_new_mask(&set, vi->width, vi->height);
    m->frame_start = 1, m->frame_end = last;
    float pts[16][3], rad[16];
    int np = key_video_pins(pts, rad, 16);
    MaskSeed sd;
    memset(&sd, 0, sizeof sd);
    sd.frame = 1, sd.box[0] = 1, sd.box[2] = 0, sd.count = np, sd.pts = pts, sd.radius = rad;
    RotoAutoParams p;
    roto_auto_params_default(&p);
    char err[512] = "";
    // the models loaded first (what the preload does when the tool is chosen)
    roto_job_preload(&p);
    RotoJobInfo ji;
    double t0 = rs_now();
    roto_job_wait(&set, &ji);
    printf("  carregar os modelos (antes do 1º pin): %.2f s\n", rs_now() - t0);
    // a pin, before: the synchronous run of one frame (what each click did, the UI frozen)
    int lb = mask_add_layer(m, "Antes", MASK_LAYER_MATTE);
    mask_seed_set(&m->layers[lb], &sd);
    double tb = 0;
    for (int k = 0; k < 2; k++) {
        roto_sam_embed_clear(); // each click of before ran the encoder
        t0 = rs_now();
        roto_auto_run(m, lb, 1, 1, true, roto_clip_color, &clip, &p, err, sizeof err);
        tb = rs_now() - t0;
    }
    // a pin, after: the job (the preview, then the fine matte); the 2nd and 3rd pins find the frame's embedding cached
    int la = mask_add_layer(m, "Depois", MASK_LAYER_MATTE);
    m->active_layer = la;
    double pf[3], pt[3], dummy;
    roto_sam_embed_clear();
    for (int k = 0; k < 3; k++) {
        MaskSeed s2 = sd;
        s2.count = np - 2 + k < 1 ? 1 : np - 2 + k; // a pin more each time
        mask_seed_set(&m->layers[la], &s2);
        roto_job_start(m, la, ROTO_JOB_SEGMENT, 1, 1, true, &clip, &p, err, sizeof err);
        rs_run(&set, &pf[k], &dummy, &pt[k], &ji);
    }
    mask_seed_set(&m->layers[la], &sd);
    roto_job_start(m, la, ROTO_JOB_SEGMENT, 1, 1, true, &clip, &p, err, sizeof err);
    rs_run(&set, &dummy, &dummy, &dummy, &ji);
    printf("  pin: antes %.0f ms com a interface parada; depois prévia em %.0f / %.0f / %.0f ms, recorte fino em %.0f / %.0f / %.0f ms (interface livre)\n",
           tb * 1000, pf[0] * 1000, pf[1] * 1000, pf[2] * 1000, pt[0] * 1000, pt[1] * 1000, pt[2] * 1000);
    // the preview of the whole clip (Fast) and the fine one (Max, the defaults: preview first, then the fine pass)
    int lf = mask_add_layer(m, "Rápida", MASK_LAYER_MATTE);
    mask_seed_set(&m->layers[lf], &sd);
    RotoAutoParams pfast = p;
    roto_auto_params_quality(&pfast, ROTO_QUALITY_FAST);
    double f1, fp, ft;
    roto_job_start(m, lf, ROTO_JOB_PROPAGATE, 1, last, false, &clip, &pfast, err, sizeof err);
    rs_run(&set, &f1, &fp, &ft, &ji);
    printf("  prévia (Rápida) de %d quadros: %.1f s (%.0f ms/quadro; 1º quadro em %.0f ms) [%d feitos%s%s]\n", last, ft,
           ft * 1000 / last, f1 * 1000, ji.made, ji.err[0] ? ", " : "", ji.err);
    double g1, gp, gt;
    roto_job_start(m, la, ROTO_JOB_PROPAGATE, 1, last, false, &clip, &p, err, sizeof err);
    rs_run(&set, &g1, &gp, &gt, &ji);
    printf("  Máxima de %d quadros: prévia pronta em %.1f s (%.0f ms/quadro), recorte fino em %.1f s, total %.1f s (%.0f ms/quadro) [%d feitos]\n",
           last, gp, gp * 1000 / last, gt - gp, gt, gt * 1000 / last, ji.made);
    int both = 0;
    double iou = 0;
    rs_compare(&m->layers[lf], &m->layers[la], last, &both, &iou);
    printf("  IoU da prévia contra o recorte fino: %.4f (%d quadros)\n", iou, both);
    rs_correction(&set, m, la, (last + 1) / 2, last, &clip, &p, "Máxima", 0);
    rs_correction(&set, m, la, (last + 1) / 2, last, &clip, &p, "Máxima", 4);
    // the job against the synchronous run on the first frames (the same mattes)
    int n30 = last < 30 ? last : 30;
    int ls = mask_add_layer(m, "Síncrona", MASK_LAYER_MATTE), lj = mask_add_layer(m, "Trabalho 30", MASK_LAYER_MATTE);
    mask_seed_set(&m->layers[ls], &sd);
    mask_seed_set(&m->layers[lj], &sd);
    m->frame_end = n30;
    t0 = rs_now();
    roto_auto_run(m, ls, 1, n30, false, roto_clip_color, &clip, &p, err, sizeof err);
    double tsync = rs_now() - t0;
    roto_job_start(m, lj, ROTO_JOB_PROPAGATE, 1, n30, false, &clip, &p, err, sizeof err);
    double j1, jp, jt;
    rs_run(&set, &j1, &jp, &jt, &ji);
    int worst = rs_compare(&m->layers[ls], &m->layers[lj], n30, &both, &iou);
    printf("  %d quadros, Máxima: síncrono %.1f s (%.0f ms/quadro) x trabalho %.1f s (%.0f ms/quadro; prévia em %.1f s): IoU %.5f, diferença máx. %d/65535\n",
           n30, tsync, tsync * 1000 / n30, jt, jt * 1000 / n30, jp, iou, worst);
    mask_set_free(&set);
    return 0;
}

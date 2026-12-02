// Movies and image sequences (video_in.h) and reference images (refimage.h), 2026-10-24: videos written by videoout.c
// (AVI uncompressed / PNG / MJPEG through our reader, MP4 H.264 through Media Foundation) read back frame by frame and
// in random order, a sequence with gaps, Blender's ImageUser, the image list's Source, the cache budget, prefetching, a
// material with a movie rendered on the CPU and the GPU at two frames, the reference geometry and the .tlend v71 lines.
// Included by test_core.c after test_udim.c (its helpers).
#include "refimage.h"
#include "video_in.h"
#include "videoout.h"

#define VIDEO_DIR "video_test"
#define VW 96
#define VH 64

static void test_video_blend(void);

// Frame i (0-based) of the test videos: a background color of its own, a white bar that moves, a red top-left and a
// blue bottom-right block (orientation).
static void video_frame_rgba(int i, uint8_t* px, int w, int h) {
    uint8_t r = (uint8_t)(30 + (i * 37) % 200), g = (uint8_t)(30 + (i * 91) % 200), b = (uint8_t)(60 + (i * 53) % 150);
    int bar = 4 + (i * 5) % 20;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t* p = px + ((size_t)y * w + x) * 4;
            p[0] = r, p[1] = g, p[2] = b, p[3] = 255;
            if (x >= bar && x < bar + 4) p[0] = p[1] = p[2] = 255;
            if (x < w / 4 && y < h / 4) p[0] = 230, p[1] = 20, p[2] = 20;
            if (x >= w - w / 4 && y >= h - h / 4) p[0] = 20, p[1] = 20, p[2] = 230;
        }
}

static bool video_write_test(const char* path, int container, int codec, int quality, int frames, int w, int h, double fps) {
    OutputSettings o;
    output_settings_default(&o);
    o.video_container = container;
    o.video_codec = codec;
    o.video_quality = quality;
    char err[256] = "";
    VideoWriter* v = video_open(path, &o, w, h, fps, err, sizeof err);
    if (!v) {
        printf("    (não gravou %s: %s)\n", path, err);
        return false;
    }
    uint8_t* px = malloc((size_t)w * h * 4);
    bool ok = px != NULL;
    for (int i = 0; ok && i < frames; i++) {
        video_frame_rgba(i, px, w, h);
        ok = video_write_frame(v, px, err, sizeof err);
    }
    free(px);
    ok = video_close(v, err, sizeof err) && ok;
    if (!ok) printf("    (erro gravando %s: %s)\n", path, err);
    return ok;
}

// Mean absolute difference (0..255) between a decoded frame and the original frame i.
static double video_frame_diff(const uint8_t* a, int w, int h, int i) {
    uint8_t* ref = malloc((size_t)w * h * 4);
    if (!ref) return 1e9;
    video_frame_rgba(i, ref, w, h);
    double sum = 0;
    for (size_t k = 0; k < (size_t)w * h; k++)
        for (int c = 0; c < 3; c++) sum += fabs((double)a[k * 4 + c] - ref[k * 4 + c]);
    free(ref);
    return sum / ((double)w * h * 3);
}

// The original frame a decoded one looks most like.
static int video_best_match(const uint8_t* a, int w, int h, int frames, double* diff) {
    int best = -1;
    double bd = 1e18;
    for (int i = 0; i < frames; i++) {
        double d = video_frame_diff(a, w, h, i);
        if (d < bd) bd = d, best = i;
    }
    if (diff) *diff = bd;
    return best;
}

static void test_video_paths(void) {
    printf("\n[vídeo: caminhos, sequências e o ImageUser do Blender]\n");
    CHECK(video_path_is_movie("C:/a/b.MP4") && video_path_is_movie("x.mov") && video_path_is_movie("y.avi") &&
              !video_path_is_movie("z.png") && !video_path_is_movie("mp4"),
          "extensões de vídeo");
    char head[64], tail[64];
    int n = -1, d = -1;
    CHECK(video_sequence_split("C:/r/shot_0012.png", head, sizeof head, tail, sizeof tail, &n, &d) && n == 12 && d == 4 &&
              strcmp(head, "C:/r/shot_") == 0 && strcmp(tail, ".png") == 0,
          "shot_0012.png: cabeça, 12, 4 dígitos, cauda (%s %d %d %s)", head, n, d, tail);
    CHECK(video_sequence_split("r/f####.exr", head, sizeof head, tail, sizeof tail, &n, &d) && d == 4 && n == 0,
          "f####.exr: o número em '#'");
    CHECK(!video_sequence_split("C:/9/sem_numero.png", NULL, 0, NULL, 0, NULL, NULL), "sem número no nome: não é sequência");
    char f[64];
    video_sequence_file("r/shot_0001.png", 37, f, sizeof f);
    CHECK(strcmp(f, "r/shot_0037.png") == 0, "arquivo 37 (%s)", f);
    video_sequence_file("r/a1.png", 123, f, sizeof f);
    CHECK(strcmp(f, "r/a123.png") == 0, "número maior que os dígitos (%s)", f);

    ImageUser u;
    image_user_default(&u);
    CHECK(u.frames == 100 && u.start == 1 && u.offset == 0 && !u.cyclic && u.auto_refresh, "padrões do Blender");
    u.frames = 10;
    CHECK(image_user_frame(&u, 1) == 1 && image_user_frame(&u, 10) == 10 && image_user_frame(&u, 11) == 10 &&
              image_user_frame(&u, 0) == 0 && image_user_frame(&u, -5) == 0,
          "10 quadros: 1..10, presos nas pontas");
    u.start = 5;
    CHECK(image_user_frame(&u, 5) == 1 && image_user_frame(&u, 14) == 10, "quadro inicial 5");
    u.start = 1;
    u.cyclic = true;
    CHECK(image_user_frame(&u, 11) == 1 && image_user_frame(&u, 20) == 10 && image_user_frame(&u, 21) == 1 &&
              image_user_frame(&u, 0) == 10 && image_user_frame(&u, -1) == 9,
          "ciclar (%d %d %d %d %d)", image_user_frame(&u, 11), image_user_frame(&u, 20), image_user_frame(&u, 21),
          image_user_frame(&u, 0), image_user_frame(&u, -1));
    u.offset = 5;
    CHECK(image_user_frame(&u, 1) == 6 && image_user_frame(&u, 10) == 15, "deslocamento depois do ciclo (frames 6..15)");
    u.frames = 0;
    CHECK(image_user_frame(&u, 7) == 0, "0 quadros: o quadro 0");
}

// Reads every frame in order and some at random; exact codecs must match exactly.
static void video_check_file(const char* label, const char* path, int frames, double fps, double tol, bool exact, int ew, int eh) {
    video_in_reload(path);
    const VideoInfo* in = video_info(path, VIDEO_MOVIE);
    CHECK(in && in->kind == VIDEO_MOVIE, "%s: abriu (%s)", label, in ? in->error : "?");
    if (!in || in->kind != VIDEO_MOVIE) return;
    CHECK(in->width == ew && in->height == eh, "%s: %d x %d (esperado %d x %d)", label, in->width, in->height, ew, eh);
    CHECK(in->frame_count == frames, "%s: %d quadros (esperado %d)", label, in->frame_count, frames);
    CHECK(fabs(in->fps - fps) < 0.01, "%s: %.3f qps (%s, %s)", label, in->fps, in->codec, in->backend);
    video_in_decode_stats(NULL, NULL, true);
    double t0 = tl_time_seconds(), worst = 0;
    int wrong = 0;
    for (int i = 1; i <= frames; i++) { // in order
        int w = 0, h = 0;
        uint8_t* px = video_in_read_rgba(path, VIDEO_MOVIE, i, &w, &h);
        if (!px) {
            wrong++;
            continue;
        }
        double d = video_frame_diff(px, w, h, i - 1);
        if (d > worst) worst = d;
        if (exact ? d != 0.0 : video_best_match(px, w, h, frames, NULL) != i - 1) wrong++;
        free(px);
    }
    double t_seq = tl_time_seconds() - t0;
    double dec_s = 0;
    int dec_n = 0;
    video_in_decode_stats(&dec_s, &dec_n, false);
    printf("  %s (%s, %s): em ordem %.2f ms/quadro (decodificar %.2f ms), diferença máxima %.2f níveis\n", label, in->codec,
           in->backend, t_seq * 1000.0 / frames, dec_n ? dec_s * 1000.0 / dec_n : 0.0, worst);
    CHECK(wrong == 0 && worst <= tol, "%s: os %d quadros em ordem (%d errados, diferença máxima %.2f níveis, %.1f ms/quadro)",
          label, frames, wrong, worst, t_seq * 1000.0 / frames);
    static const int RANDOM[] = { 37, 3, 45, 12, 46, 1, 30, 31, 2, 48, 20, 20, 9 };
    wrong = 0;
    t0 = tl_time_seconds();
    int n = 0;
    for (size_t k = 0; k < sizeof RANDOM / sizeof *RANDOM; k++) {
        int fr = RANDOM[k];
        if (fr > frames) continue;
        video_in_reload(path); // no cache: a real seek every time
        int w = 0, h = 0;
        uint8_t* px = video_in_read_rgba(path, VIDEO_MOVIE, fr, &w, &h);
        n++;
        if (!px) {
            wrong++;
            continue;
        }
        double diff = 0;
        int best = video_best_match(px, w, h, frames, &diff);
        if (best != fr - 1 || diff > tol) {
            wrong++;
            if (getenv("TLENDER_VIDEO_VERBOSE")) printf("    quadro %d: parece o %d (diferença %.2f)\n", fr, best + 1, diff);
        }
        free(px);
    }
    printf("  %s: busca aleatória sem cache %.1f ms\n", label, (tl_time_seconds() - t0) * 1000.0 / (n ? n : 1));
    CHECK(wrong == 0, "%s: busca exata em ordem aleatória (%d de %d errados, %.1f ms por busca sem cache)", label, wrong, n,
          (tl_time_seconds() - t0) * 1000.0 / (n ? n : 1));
    // the same seeks on an open source (what scrubbing costs): frames not decoded yet, out of order
    video_in_reload(path);
    video_info(path, VIDEO_MOVIE);
    static const int SCRUB[] = { 40, 8, 26, 44, 15, 33 };
    video_in_decode_stats(NULL, NULL, true);
    t0 = tl_time_seconds();
    wrong = 0;
    for (size_t k = 0; k < sizeof SCRUB / sizeof *SCRUB; k++) {
        int sw = 0, sh = 0;
        uint8_t* px = SCRUB[k] <= frames ? video_in_read_rgba(path, VIDEO_MOVIE, SCRUB[k], &sw, &sh) : NULL;
        if (px && video_best_match(px, sw, sh, frames, NULL) != SCRUB[k] - 1) wrong++;
        free(px);
    }
    video_in_decode_stats(&dec_s, &dec_n, false);
    printf("  %s: busca aleatória com o arquivo aberto %.1f ms (decodificando %.1f ms)\n", label,
           (tl_time_seconds() - t0) * 1000.0 / (sizeof SCRUB / sizeof *SCRUB), dec_s * 1000.0 / (sizeof SCRUB / sizeof *SCRUB));
    CHECK(wrong == 0, "%s: busca com o arquivo aberto exata (%d errados)", label, wrong);
    // past the end: the last frame
    int w = 0, h = 0;
    uint8_t* px = video_in_read_rgba(path, VIDEO_MOVIE, frames + 10, &w, &h);
    CHECK(px && video_best_match(px, w, h, frames, NULL) == frames - 1, "%s: depois do fim, o último quadro", label);
    free(px);
}

static void test_video_decode(void) {
    printf("\n[vídeo: decodificar o que o Tlender grava (AVI próprio e Media Foundation)]\n");
    io_make_dir(VIDEO_DIR);
    const int frames = 48;
    struct { const char* label; const char* file; int container, codec, quality; double tol; bool exact; int w, h; } cases[] = {
        { "AVI sem compressão", VIDEO_DIR "/raw.avi", VID_AVI, VCODEC_RAW, VQ_MEDIUM, 0.0, true, VW, VH },
        { "AVI PNG", VIDEO_DIR "/png.avi", VID_AVI, VCODEC_PNG, VQ_MEDIUM, 0.0, true, VW, VH },
        { "AVI Motion JPEG", VIDEO_DIR "/mjpeg.avi", VID_AVI, VCODEC_MJPEG, VQ_LOSSLESS, 3.0, false, VW, VH },
        { "MP4 H.264", VIDEO_DIR "/h264.mp4", VID_MPEG4, VCODEC_H264, VQ_HIGH, 4.0, false, VW, VH },
        // a height that is not a multiple of 16: the decoder pads the planes (the chroma plane starts after the padding)
        { "MP4 H.264 96 x 72", VIDEO_DIR "/h264_72.mp4", VID_MPEG4, VCODEC_H264, VQ_HIGH, 4.0, false, VW, 72 },
    };
    for (size_t c = 0; c < sizeof cases / sizeof *cases; c++) {
        bool ok = video_write_test(cases[c].file, cases[c].container, cases[c].codec, cases[c].quality, frames, cases[c].w, cases[c].h, 24.0);
        CHECK(ok, "%s gravado pelo videoout", cases[c].label);
        if (ok) video_check_file(cases[c].label, cases[c].file, frames, 24.0, cases[c].tol, cases[c].exact, cases[c].w, cases[c].h);
    }
    const VideoInfo* in = video_info(VIDEO_DIR "/raw.avi", VIDEO_MOVIE);
    CHECK(in && strcmp(in->backend, "AVI") == 0, "os AVI do Tlender pelo leitor próprio (%s)", in ? in->backend : "?");
    in = video_info(VIDEO_DIR "/h264.mp4", VIDEO_MOVIE);
    CHECK(in && strcmp(in->backend, "Media Foundation") == 0, "o MP4 pelo Media Foundation (%s)", in ? in->backend : "?");
    // A file that is not a video: an error, nothing breaks
    FILE* f = fopen(VIDEO_DIR "/lixo.mp4", "wb");
    if (f) {
        fputs("isto nao e um video", f);
        fclose(f);
    }
    in = video_info(VIDEO_DIR "/lixo.mp4", VIDEO_MOVIE);
    CHECK(in && in->kind == VIDEO_NONE && in->error[0], "arquivo inválido: erro (%s)", in ? in->error : "?");
    TlImage im;
    memset(&im, 0, sizeof im);
    im.anim_frame = -1;
    CHECK(!video_in_show(VIDEO_DIR "/lixo.mp4", VIDEO_MOVIE, 3, true, &im) && !im.texels, "e nenhum quadro");
    in = video_info(VIDEO_DIR "/nao_existe.mov", VIDEO_MOVIE);
    CHECK(in && in->kind == VIDEO_NONE, "arquivo que não existe: erro");
}

static void test_video_sequence(void) {
    printf("\n[vídeo: sequência de imagens com lacunas]\n");
    io_make_dir(VIDEO_DIR);
    io_make_dir(VIDEO_DIR "/seq");
    uint8_t* px = malloc(VW * VH * 4);
    for (int i = 1; i <= 10; i++) {
        char p[128];
        snprintf(p, sizeof p, VIDEO_DIR "/seq/shot_%04d.png", i);
        tl_remove_file(p);
        if (i == 4 || i == 5) continue; // the gaps
        video_frame_rgba(i, px, VW, VH);
        png_write_rgba(p, px, VW, VH);
    }
    free(px);
    int first = 0, last = 0, count = 0, digits = 0;
    CHECK(video_sequence_scan(VIDEO_DIR "/seq/shot_0007.png", &first, &last, &count, &digits) && first == 1 && last == 10 &&
              count == 8 && digits == 4,
          "a pasta: 1 a 10, 8 arquivos, 4 dígitos (%d %d %d %d)", first, last, count, digits);
    const char* path = VIDEO_DIR "/seq/shot_0001.png";
    video_in_reload(path);
    const VideoInfo* in = video_info(path, VIDEO_SEQUENCE);
    CHECK(in && in->kind == VIDEO_SEQUENCE && in->frame_count == 10 && in->file_count == 8 && in->width == VW,
          "info da sequência (%d quadros, %d arquivos)", in ? in->frame_count : -1, in ? in->file_count : -1);
    CHECK(video_in_resolve(path, VIDEO_SEQUENCE, 4) == 3 && video_in_resolve(path, VIDEO_SEQUENCE, 5) == 3 &&
              video_in_resolve(path, VIDEO_SEQUENCE, 6) == 6 && video_in_resolve(path, VIDEO_SEQUENCE, 0) == 1 &&
              video_in_resolve(path, VIDEO_SEQUENCE, 99) == 10,
          "lacuna mostra o arquivo de antes; fora das pontas, a ponta");
    bool all = true;
    for (int i = 1; i <= 10; i++) {
        int w = 0, h = 0;
        uint8_t* q = video_in_read_rgba(path, VIDEO_SEQUENCE, i, &w, &h);
        int want = i == 4 || i == 5 ? 3 : i;
        all &= q && video_frame_diff(q, w, h, want) == 0.0;
        free(q);
    }
    CHECK(all, "cada quadro igual ao PNG (as lacunas mostram o 3)");

    // The image list: Open detects it, the timeline picks the frame
    Scene s;
    scene_init_empty(&s);
    int k = imagelib_open_media(&s, VIDEO_DIR "/seq/shot_0006.png", IMAGE_COLORSPACE_SRGB);
    CHECK(k >= 0 && imagelib_source(&s.images[k]) == IMAGE_SOURCE_SEQUENCE && strstr(s.images[k].path, "shot_0001.png"),
          "Abrir um arquivo numerado: sequência com o 1º arquivo (%s)", k >= 0 ? s.images[k].path : "?");
    CHECK(k >= 0 && s.images[k].user.frames == 10 && s.images[k].user.offset == 0, "quadros e deslocamento do Blender");
    const char* key = k >= 0 ? s.images[k].path : path;
    image_cache_animated_entry(key, VIDEO_SEQUENCE);
    s.frame_current = 7;
    imagelib_update_frames(&s, s.frame_current, true, 0);
    const TlImage* e = image_cache_peek(key);
    CHECK(e && e->anim_frame == 7, "quadro 7 da cena = arquivo 7 (%d)", e ? e->anim_frame : -1);
    int rev = e ? e->revision : 0;
    imagelib_update_frames(&s, 7, true, 0);
    CHECK(e && e->revision == rev, "o mesmo quadro não muda nada");
    s.images[k].user.offset = 2;
    imagelib_update_frames(&s, 3, true, 0); // 3 + 2 = 5: a gap, shows 3
    CHECK(e && e->anim_frame == 3 && e->revision != rev, "deslocamento 2 no quadro 3: arquivo 5 é lacuna, mostra o 3 (%d)",
          e ? e->anim_frame : -1);
    // Out of sight it does not follow the timeline while playing (20/11/2026: the lag): no textured view and no editor
    // showing it; an editor showing it (imagelib_cache_get) or a textured view, it does; a render always does
    if (k >= 0) {
        imagelib_tick(false);
        imagelib_tick(false);
        imagelib_tick(false);
        bool hidden = !imagelib_in_sight(&s.images[k]);
        imagelib_cache_get(&s, k);
        bool editor = imagelib_in_sight(&s.images[k]);
        for (int t = 0; t < 3; t++) imagelib_tick(false);
        bool left = !imagelib_in_sight(&s.images[k]);
        imagelib_tick(true);
        bool textured = imagelib_in_sight(&s.images[k]);
        imagelib_tick(false);
        imagelib_tick(false);
        imagelib_tick(false);
        int before = e ? e->anim_frame : -1;
        imagelib_update_frames(&s, 9, true, 0); // a render: decoded now, in sight or not
        CHECK(hidden && editor && left && textured && e && e->anim_frame != before,
              "fora da vista não toca com a timeline; num editor ou numa vista com textura, sim; o render sempre (%d %d %d %d, %d)", hidden,
              editor, left, textured, e ? e->anim_frame : -1);
        imagelib_tick(true); // the tests after: as out of the app
    }
    // A single numbered file stays a still; a sequence set as Single Image is a still again
    CHECK(imagelib_set_source(&s, k, IMAGE_SOURCE_FILE) && e && e->anim_kind == 0 && e->texels, "Origem: Imagem única de volta");
    CHECK(imagelib_set_source(&s, k, IMAGE_SOURCE_SEQUENCE) && imagelib_video_kind(&s.images[k]) == VIDEO_SEQUENCE,
          "e Sequência de novo");
    int g = imagelib_new_generated(&s, "gerada", IMAGE_GEN_BLANK, 8, 8, NULL);
    CHECK(!imagelib_set_source(&s, g, IMAGE_SOURCE_MOVIE), "imagem gerada não vira vídeo");
    scene_clear(&s);
}

static void test_video_cache(void) {
    printf("\n[vídeo: cache com orçamento e pré-carregamento]\n");
    const char* path = VIDEO_DIR "/big.avi";
    bool ok = video_write_test(path, VID_AVI, VCODEC_RAW, VQ_MEDIUM, 40, 512, 512, 24.0);
    CHECK(ok, "AVI de 512 x 512, 40 quadros");
    if (!ok) return;
    video_in_shutdown();
    size_t budget = video_in_budget();
    video_in_set_budget((size_t)16 << 20);
    size_t peak = 0;
    double t0 = tl_time_seconds();
    for (int i = 1; i <= 40; i++) {
        int w, h;
        uint8_t* px = video_in_read_rgba(path, VIDEO_MOVIE, i, &w, &h);
        free(px);
        if (video_in_memory() > peak) peak = video_in_memory();
    }
    double ms = (tl_time_seconds() - t0) * 1000.0 / 40;
    printf("  512 x 512 sem compressão: %.2f ms/quadro, pico do cache %.1f MB (orçamento 16)\n", ms, peak / 1048576.0);
    size_t frame = (size_t)512 * 512 * 4 + 256;
    CHECK(peak <= ((size_t)16 << 20) + frame, "40 MB de quadros num orçamento de 16 MB (pico %.1f MB, %.1f ms/quadro)",
          peak / 1048576.0, ms);
    CHECK(video_in_cached_frames() <= 16, "ficaram %d quadros", video_in_cached_frames());
    // Prefetch: asked for, decoded on the source's thread
    int list[12];
    for (int i = 0; i < 12; i++) list[i] = 20 + i;
    TlImage im;
    memset(&im, 0, sizeof im);
    im.anim_frame = -1;
    video_in_prefetch(path, VIDEO_MOVIE, list, 12);
    bool ready = false;
    t0 = tl_time_seconds();
    while (!ready && tl_time_seconds() - t0 < 10.0) { // the thread decodes them in order: the last one shows all are in
        ready = true;
        for (int i = 20; i <= 31 && ready; i++) ready = video_in_show(path, VIDEO_MOVIE, i, false, &im);
        if (!ready) tl_sleep_seconds(0.002);
    }
    CHECK(ready && im.anim_frame == 31, "pré-carregado na thread (12 quadros prontos em %.0f ms, sem esperar)",
          (tl_time_seconds() - t0) * 1000.0);
    bool all = true;
    for (int i = 20; i < 31; i++) all &= video_in_show(path, VIDEO_MOVIE, i, false, &im);
    CHECK(all, "os outros quadros pedidos também já estão no cache");
    image_data_free(&im);
    video_in_set_budget(budget);
    video_in_shutdown();
    CHECK(video_in_memory() == 0, "fechar libera tudo");
    tl_remove_file(path);
}

// A unit plane (UV 0..1) with an Image Texture of `key` -> Emission.
static int video_scene(Scene* s, const char* key) {
    empty_scene(s);
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    m->refcount = 1;
    uint32_t b = mesh_add_vert(m, v3(0, 0, 0));
    mesh_add_vert(m, v3(1, 0, 0));
    mesh_add_vert(m, v3(1, 1, 0));
    mesh_add_vert(m, v3(0, 1, 0));
    uint32_t q[4] = { b, b + 1, b + 2, b + 3 };
    float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    mesh_add_face_uv(m, q, (const float(*)[2])uv, 4);
    mesh_rebuild(m);
    Object* o = scene_new_object(s, OBJ_MESH, "Plano", v3(0, 0, 0));
    o->mesh = mi;
    int mat = mat_new(s, "Video");
    NodeTree* t = s->materials[mat].tree;
    int out = nadd(t, NODE_OUTPUT_MATERIAL), em = nadd(t, NODE_EMISSION), im = nadd(t, NODE_TEX_IMAGE);
    snprintf(t->nodes[im].image, sizeof t->nodes[im].image, "%s", key);
    t->nodes[im].prop[0] = IMAGE_INTERP_CLOSEST;
    t->nodes[im].prop[2] = IMAGE_COLORSPACE_SRGB;
    nlink(t, im, 0, em, 0);
    nlink(t, em, 0, out, 0);
    object_set_material(o, mat);
    scene_update_world(s);
    imagelib_sync(s);
    return mat;
}

static float video_srgb_lin(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

static void test_video_render(void) {
    printf("\n[vídeo: material com vídeo no render, CPU x GPU, em dois quadros]\n");
    const char* path = VIDEO_DIR "/raw.avi";
    static Scene s;
    video_scene(&s, path);
    int k = imagelib_find(&s, path);
    CHECK(k >= 0 && imagelib_source(&s.images[k]) == IMAGE_SOURCE_MOVIE && s.images[k].user.frames == 48,
          "o node com um AVI: a imagem entrou como Vídeo com os 48 quadros");
    RenderCamera cam = cam_down(v3(0.5f, 0.5f, 5), 0.5f, 32, 32);
    for (int pass = 0; pass < 2; pass++) {
        int frame = pass ? 31 : 3;
        s.frame_current = frame;
        uint8_t ref[VW * VH * 4];
        video_frame_rgba(frame - 1, ref, VW, VH);
        const uint8_t* c = ref + ((size_t)(VH / 2) * VW + VW / 2 + 8) * 4; // right of the center (the bar is on the left)
        float want[3] = { video_srgb_lin(c[0] / 255.0f), video_srgb_lin(c[1] / 255.0f), video_srgb_lin(c[2] / 255.0f) };
        float* imgs[2] = { cpu_image(&s, &cam, 4), gpu_image(&s, &cam, 4, NULL) };
        for (int d = 0; d < 2; d++) {
            if (!imgs[d]) continue;
            const float* p = imgs[d] + ((size_t)16 * 32 + 19) * 3;
            const float* tl = imgs[d] + ((size_t)3 * 32 + 3) * 3; // the red top-left block
            CHECK(fabsf(p[0] - want[0]) < 0.01f && fabsf(p[1] - want[1]) < 0.01f && fabsf(p[2] - want[2]) < 0.01f,
                  "%s, quadro %d: a cor do quadro %d do vídeo (%.3f %.3f %.3f, esperado %.3f %.3f %.3f)", d ? "GPU" : "CPU",
                  frame, frame, p[0], p[1], p[2], want[0], want[1], want[2]);
            CHECK(tl[0] > 0.6f && tl[1] < 0.05f, "%s, quadro %d: o canto de cima à esquerda vermelho (orientação)",
                  d ? "GPU" : "CPU", frame);
        }
        if (imgs[0] && imgs[1]) {
            double worst = 0;
            for (int i = 0; i < 32 * 32 * 3; i++) worst = fmax(worst, fabs(imgs[0][i] - imgs[1][i]));
            CHECK(worst < 0.01, "quadro %d: CPU x GPU pixel a pixel (máxima %.5f)", frame, worst);
        }
        free(imgs[0]);
        free(imgs[1]);
    }
    // Offset, Start and Cyclic through the node's image
    s.images[k].user.offset = 10;
    s.frame_current = 3;
    imagelib_update_frames(&s, 3, true, 0);
    const TlImage* e = image_cache_peek(path);
    CHECK(e && e->anim_frame == 13, "deslocamento 10: quadro 3 mostra o 13 (%d)", e ? e->anim_frame : -1);
    s.images[k].user.offset = 0;
    s.images[k].user.start = 20;
    s.images[k].user.frames = 10;
    s.images[k].user.cyclic = true;
    imagelib_update_frames(&s, 35, true, 0); // 35 - 20 + 1 = 16 -> 6
    CHECK(e && e->anim_frame == 6, "início 20, 10 quadros, ciclar: o quadro 35 mostra o 6 (%d)", e ? e->anim_frame : -1);
    s.images[k].user.auto_refresh = false;
    imagelib_update_frames(&s, 21, true, 0);
    CHECK(e && e->anim_frame == 6, "sem Atualizar sozinho o quadro fica");
    scene_clear(&s);
}

static void test_video_refs(void) {
    printf("\n[vídeo: imagens de referência (fundo da câmera, empty de imagem)]\n");
    // Geometry
    RefImage r;
    refimage_default_camera(&r);
    CHECK(r.alpha == 0.5f && r.scale == 1.0f && (r.flags & REF_SHOW) && r.depth == 0, "fundo da câmera: padrões do Blender");
    float q[4][2];
    refimage_camera_quad(&r, 2.0f, 1.0f, 0.5f, q); // a 2:1 image in a 2:1 frame: the frame
    CHECK(fabsf(q[0][0] + 1) < 1e-5f && fabsf(q[0][1] + 0.5f) < 1e-5f && fabsf(q[2][0] - 1) < 1e-5f && fabsf(q[2][1] - 0.5f) < 1e-5f,
          "Esticar: o quadro inteiro");
    r.frame_method = REF_FRAME_FIT;
    refimage_camera_quad(&r, 1.0f, 1.0f, 0.5f, q); // square image: fits the height
    CHECK(fabsf(q[2][0] - 0.5f) < 1e-5f && fabsf(q[2][1] - 0.5f) < 1e-5f, "Encaixar: quadrada na altura");
    r.frame_method = REF_FRAME_CROP;
    refimage_camera_quad(&r, 1.0f, 1.0f, 0.5f, q); // square image: covers the width
    CHECK(fabsf(q[2][0] - 1.0f) < 1e-5f && fabsf(q[2][1] - 1.0f) < 1e-5f, "Cortar: quadrada cobre a largura");
    r.frame_method = REF_FRAME_STRETCH;
    r.flags |= REF_FLIP_X;
    r.offset[0] = 0.25f;
    r.rotation = 0.0f;
    r.scale = 0.5f;
    refimage_camera_quad(&r, 2.0f, 1.0f, 0.5f, q);
    CHECK(fabsf(q[0][0] - 0.75f) < 1e-5f && fabsf(q[1][0] + 0.25f) < 1e-5f, "espelhar X, escala e deslocamento (%.3f %.3f)",
          q[0][0], q[1][0]);
    r.flags &= (uint16_t)~REF_FLIP_X;
    r.offset[0] = 0;
    r.scale = 1;
    r.rotation = 1.5707963f;
    refimage_camera_quad(&r, 2.0f, 1.0f, 0.5f, q); // Blender turns by -rotation
    CHECK(fabsf(q[0][0] + 0.5f) < 1e-4f && fabsf(q[0][1] - 1.0f) < 1e-4f, "rotação de 90° (o -rotation do Blender: %.3f %.3f)",
          q[0][0], q[0][1]);
    vec3 eq[4];
    float off[2] = { -0.5f, -0.5f };
    refimage_empty_quad(5.0f, 2.0f, off, eq);
    CHECK(fabsf(eq[0].x + 2.5f) < 1e-5f && fabsf(eq[0].y + 1.25f) < 1e-5f && fabsf(eq[2].x - 2.5f) < 1e-5f,
          "empty: o lado maior com o tamanho, centrado");
    RefImage e;
    refimage_default_empty(&e, true);
    CHECK(e.depth == REF_DEPTH_BACK && (e.flags & REF_HIDE_PERSP) && (e.flags & REF_AXIS_ALIGNED), "Fundo: atrás, só ortográfica alinhada");
    CHECK(refimage_empty_visible(&e, v3(0, 0, 1), v3(0, 0, -1), true) && !refimage_empty_visible(&e, v3(0, 0, 1), v3(0, 0, -1), false) &&
              !refimage_empty_visible(&e, v3(0, 0, 1), v3_norm(v3(0.3f, 0, -1)), true),
          "Fundo: aparece só olhando reto na ortográfica");
    refimage_default_empty(&e, false);
    e.side = REF_SIDE_FRONT;
    CHECK(refimage_empty_visible(&e, v3(0, 0, 1), v3(0, 0, -1), false) && !refimage_empty_visible(&e, v3(0, 0, 1), v3(0, 0, 1), false),
          "Lado Frente: some pelas costas");

    // Scene: an image empty with a movie, a camera with two backgrounds; frames per user
    static Scene s;
    scene_init_default(&s);
    const char* movie = VIDEO_DIR "/raw.avi";
    int ei = scene_add_image_empty(&s, movie, v3(1, 2, 3), v3(0.1f, 0.2f, 0.3f), false);
    CHECK(ei >= 0 && object_is_image_empty(&s.objects[ei]) && s.objects[ei].empty_size == 5.0f, "Adicionar > Imagem > Referência");
    int cam = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_CAMERA) cam = i;
    Object* co = &s.objects[cam];
    int b0 = camera_ref_add(co), b1 = camera_ref_add(co);
    scene_ref_set_image(&s, co, b0, movie);
    snprintf(co->ref[b1].path, sizeof co->ref[b1].path, "%s", VIDEO_DIR "/seq/shot_0001.png");
    co->ref[b0].user.offset = 5;
    co->ref[b1].depth = 1;
    co->ref[b1].alpha = 0.25f;
    co->ref[b1].frame_method = REF_FRAME_CROP;
    imagelib_sync(&s);
    int si = imagelib_find(&s, VIDEO_DIR "/seq/shot_0001.png");
    if (si >= 0) imagelib_set_source(&s, si, IMAGE_SOURCE_SEQUENCE);
    co = &s.objects[cam];
    CHECK(b0 == 0 && b1 == 1 && camera_ref_count(co) == 2 && co->show_ref_images, "a câmera com 2 fundos");
    s.frame_current = 4;
    scene_refimages_update(&s, 4, true, 0);
    const TlImage* te = scene_ref_texture(&s, &s.objects[ei], 0);
    const TlImage* tb = scene_ref_texture(&s, co, b0);
    const TlImage* ts = scene_ref_texture(&s, co, b1);
    CHECK(te && te->anim_frame == 4 && tb && tb->anim_frame == 9 && ts && ts->anim_frame == 3,
          "cada referência com o seu quadro: empty 4, fundo com deslocamento 5 = 9, sequência 4 = lacuna 3 (%d %d %d)",
          te ? te->anim_frame : -1, tb ? tb->anim_frame : -1, ts ? ts->anim_frame : -1);
    CHECK(refimage_runtime_count() == 3 && te != tb, "um quadro por referência (%d)", refimage_runtime_count());
    vec3 c4[4];
    scene_image_empty_corners(&s, &s.objects[ei], c4);
    vec3 mid = v3_scale(v3_add(c4[0], c4[2]), 0.5f);
    CHECK(fabsf(mid.x - 1) < 1e-4f && fabsf(mid.y - 2) < 1e-4f && fabsf(mid.z - 3) < 1e-4f, "o quadro do empty centrado nele");
    imagelib_sync(&s);
    int mv = imagelib_find(&s, movie);
    CHECK(mv >= 0 && s.images[mv].users == 2, "as referências são usuários da imagem (%d)", mv >= 0 ? s.images[mv].users : -1);

    // .tlend v71 there and back
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* file = VIDEO_DIR "/refs.tlend";
    s.images[mv].user.cyclic = true;
    s.images[mv].user.start = 7;
    CHECK(scene_save_file(&s, &v, file, err, sizeof err), "gravar .tlend: %s", err);
    static Scene l;
    scene_init_empty(&l);
    CHECK(scene_load_file(&l, &v, file, err, sizeof err), "abrir .tlend: %s", err);
    int le = -1, lc = -1;
    for (int i = 0; i < l.object_count; i++) {
        if (object_is_image_empty(&l.objects[i])) le = i;
        if (l.objects[i].type == OBJ_CAMERA) lc = i;
    }
    CHECK(le >= 0 && strcmp(l.objects[le].ref[0].path, movie) == 0 && l.objects[le].empty_size == 5.0f,
          "o empty de imagem de volta");
    if (lc >= 0) {
        const Object* a = &s.objects[cam];
        const Object* b = &l.objects[lc];
        CHECK(b->show_ref_images && camera_ref_count(b) == 2 && memcmp(&a->ref[0], &b->ref[0], sizeof a->ref[0]) == 0 &&
                  memcmp(&a->ref[1], &b->ref[1], sizeof a->ref[1]) == 0,
              "os fundos da câmera iguais, campo a campo");
    }
    int lm = imagelib_find(&l, movie), ls = imagelib_find(&l, VIDEO_DIR "/seq/shot_0001.png");
    CHECK(lm >= 0 && imagelib_source(&l.images[lm]) == IMAGE_SOURCE_MOVIE && l.images[lm].user.cyclic &&
              l.images[lm].user.start == 7 && l.images[lm].user.frames == 48,
          "a imagem Vídeo com os quadros do node");
    CHECK(ls >= 0 && imagelib_source(&l.images[ls]) == IMAGE_SOURCE_SEQUENCE, "a imagem Sequência");
    scene_clear(&l);
    // Removing the image clears the references
    imagelib_remove(&s, mv);
    CHECK(!s.objects[ei].ref[0].path[0] && !s.objects[cam].ref[0].path[0], "excluir a imagem tira das referências");
    scene_refimages_update(&s, 4, true, 0);
    CHECK(refimage_runtime_count() == 1, "a referência sem imagem solta o quadro (%d)", refimage_runtime_count());
    camera_ref_remove(&s.objects[cam], 0);
    CHECK(camera_ref_count(&s.objects[cam]) == 1 && s.objects[cam].ref[0].alpha == 0.25f, "Remover sobe o próximo fundo");
    scene_clear(&s);
    refimage_free_all();
    tl_remove_file(file);
}

// --- A variable frame rate: the frames numbered by the file's sample table (stts / ctts) ----------------------------

static uint32_t vfr_be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void vfr_put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24), p[1] = (uint8_t)(v >> 16), p[2] = (uint8_t)(v >> 8), p[3] = (uint8_t)v; }

// The child box `type` of [at, end): its offset in the file (the box header's), -1 without one.
static long vfr_box(const uint8_t* d, long at, long end, const char* type) {
    while (at + 8 <= end) {
        long size = (long)vfr_be32(d + at);
        if (size < 8 || at + size > end) return -1;
        if (memcmp(d + at + 4, type, 4) == 0) return at;
        at += size;
    }
    return -1;
}

// Rewrites an MP4 the Tlender wrote (constant rate, the moov box after the mdat) as a phone would have recorded it with
// frames dropped: every frame from the (gap1 + 1)th on shows one frame time later, from the (gap2 + 1)th on two. The
// pictures and their order stay. With B-frames (a ctts entry per sample) only the composition offsets change, in
// place; without, the stts box grows from one entry to five (the boxes around it resized: they are the file's last).
static bool vfr_make(const char* src, const char* dst, int gap1, int gap2, int* frames_out) {
    FILE* f = tl_fopen(src, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* d = malloc((size_t)n + 64);
    bool ok = d && n > 16 && fread(d, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    long moov = ok ? vfr_box(d, 0, n, "moov") : -1, trak = -1, mdia = -1, minf = -1, stbl = -1, stts = -1, ctts = -1;
    if (moov >= 0) trak = vfr_box(d, moov + 8, moov + (long)vfr_be32(d + moov), "trak");
    if (trak >= 0) mdia = vfr_box(d, trak + 8, trak + (long)vfr_be32(d + trak), "mdia");
    if (mdia >= 0) minf = vfr_box(d, mdia + 8, mdia + (long)vfr_be32(d + mdia), "minf");
    if (minf >= 0) stbl = vfr_box(d, minf + 8, minf + (long)vfr_be32(d + minf), "stbl");
    if (stbl >= 0) stts = vfr_box(d, stbl + 8, stbl + (long)vfr_be32(d + stbl), "stts");
    if (stbl >= 0) ctts = vfr_box(d, stbl + 8, stbl + (long)vfr_be32(d + stbl), "ctts");
    ok = ok && stts >= 0 && vfr_be32(d + stts + 12) == 1 && moov + (long)vfr_be32(d + moov) == n;
    if (!ok) {
        free(d);
        return false;
    }
    int count = (int)vfr_be32(d + stts + 16);
    uint32_t delta = vfr_be32(d + stts + 20);
    *frames_out = count;
    ok = count > gap2 && gap2 > gap1 + 1 && gap1 > 0;
    if (ok && ctts >= 0) {
        // presentation = decode + offset: the frames at or after the gaps get a frame time (or two) more
        ok = (int)vfr_be32(d + ctts + 12) == count;
        for (int i = 0; ok && i < count; i++) ok = vfr_be32(d + ctts + 16 + i * 8) == 1;
        for (int i = 0; ok && i < count; i++) {
            uint8_t* e = d + ctts + 20 + i * 8;
            int64_t pts = (int64_t)i * delta + (int32_t)vfr_be32(e);
            int order = (int)((pts - (int32_t)vfr_be32(d + ctts + 20)) / (int64_t)delta); // 0-based, the first sample shows first
            uint32_t more = order >= gap2 ? 2 * delta : order >= gap1 ? delta : 0;
            vfr_put32(e, vfr_be32(e) + more);
        }
    } else if (ok) {
        // no reordering: the decode deltas are the frame times. (gap1 - 1, d) (1, 2d) (gap2 - gap1 - 1, d) (1, 2d) (rest, d)
        const long grow = 4 * 8, tail = stts + 24;
        memmove(d + tail + grow, d + tail, (size_t)(n - tail));
        uint32_t e[5][2] = { { (uint32_t)gap1 - 1, delta }, { 1, 2 * delta }, { (uint32_t)(gap2 - gap1) - 1, delta },
                             { 1, 2 * delta }, { (uint32_t)(count - gap2), delta } };
        vfr_put32(d + stts + 12, 5);
        for (int i = 0; i < 5; i++) vfr_put32(d + stts + 16 + i * 8, e[i][0]), vfr_put32(d + stts + 20 + i * 8, e[i][1]);
        long boxes[] = { stts, stbl, minf, mdia, trak, moov };
        for (size_t i = 0; i < sizeof boxes / sizeof *boxes; i++) vfr_put32(d + boxes[i], vfr_be32(d + boxes[i]) + (uint32_t)grow);
        n += grow;
    }
    if (ok) {
        f = tl_fopen(dst, "wb");
        ok = f && fwrite(d, 1, (size_t)n, f) == (size_t)n;
        if (f) fclose(f);
    }
    free(d);
    return ok;
}

static void test_video_variable_rate(void) {
    printf("\n[vídeo: taxa variável (quadros numerados pela tabela do MP4) e espera limitada na interface]\n");
    const char* cfr = VIDEO_DIR "/h264.mp4";
    const char* path = VIDEO_DIR "/h264_vfr.mp4";
    const int gap1 = 10, gap2 = 30; // the 11th frame shows a frame late, the 31st two
    int frames = 0;
    bool made = vfr_make(cfr, path, gap1, gap2, &frames);
    CHECK(made && frames == 48, "MP4 de taxa variável: 2 quadros perdidos na gravação (%d quadros)", frames);
    if (!made) return;
    video_in_reload(path);
    const VideoInfo* in = video_info(path, VIDEO_MOVIE);
    CHECK(in && in->kind == VIDEO_MOVIE, "abriu (%s)", in ? in->error : "?");
    if (!in || in->kind != VIDEO_MOVIE) return;
    CHECK(in->timed && in->variable_rate, "numerado pela tabela de amostras, taxa variável (timed %d, variável %d)", in->timed,
          in->variable_rate);
    CHECK(in->frame_count == frames, "os %d quadros do arquivo, não a duração x qps (%d)", frames, in->frame_count);
    const VideoInfo* ic = video_info(cfr, VIDEO_MOVIE);
    CHECK(ic && ic->timed && !ic->variable_rate && ic->frame_count == frames, "o de taxa constante: tabela, sem taxa variável");
    // every frame is the Nth picture, in order and seeking
    int wrong = 0;
    for (int i = 1; i <= frames; i++) {
        int w = 0, h = 0;
        uint8_t* px = video_in_read_rgba(path, VIDEO_MOVIE, i, &w, &h);
        if (!px || video_best_match(px, w, h, frames, NULL) != i - 1) wrong++;
        free(px);
    }
    CHECK(wrong == 0, "em ordem: o quadro N é a N-ésima imagem, antes e depois dos quadros perdidos (%d errados)", wrong);
    static const int SEEK[] = { 31, 10, 11, 48, 12, 30, 1, 32, 29, 9 };
    wrong = 0;
    for (size_t k = 0; k < sizeof SEEK / sizeof *SEEK; k++) {
        video_in_reload(path); // no cache: a real seek
        int w = 0, h = 0;
        uint8_t* px = video_in_read_rgba(path, VIDEO_MOVIE, SEEK[k], &w, &h);
        int best = px ? video_best_match(px, w, h, frames, NULL) : -1;
        if (best != SEEK[k] - 1) {
            wrong++;
            if (getenv("TLENDER_VIDEO_VERBOSE")) printf("    quadro %d: parece o %d\n", SEEK[k], best + 1);
        }
        free(px);
    }
    CHECK(wrong == 0, "busca sem cache em volta dos quadros perdidos (%d errados)", wrong);
    double t10 = video_in_frame_seconds(path, VIDEO_MOVIE, gap1), t11 = video_in_frame_seconds(path, VIDEO_MOVIE, gap1 + 1),
           t31 = video_in_frame_seconds(path, VIDEO_MOVIE, gap2 + 1);
    CHECK(fabs(t10 - 9.0 / 24.0) < 1e-3 && fabs(t11 - 11.0 / 24.0) < 1e-3 && fabs(t31 - 32.0 / 24.0) < 1e-3,
          "o tempo de cada quadro é o do arquivo (%.4f %.4f %.4f s)", t10, t11, t31);

    // The interface never waits more than it is told: a frame that is not decoded yet leaves the image as it was
    video_in_reload(path);
    TlImage im;
    memset(&im, 0, sizeof im);
    im.anim_frame = -1;
    double t0 = tl_time_seconds();
    bool got = video_in_show_within(path, VIDEO_MOVIE, 40, 0.0, &im);
    double dt = tl_time_seconds() - t0;
    CHECK(!got && !im.texels && im.anim_frame == -1, "sem espera: o quadro ainda não decodificado não vem, a imagem fica como estava");
    for (int i = 0; i < 400 && !got; i++) {
        tl_sleep_seconds(0.01);
        got = video_in_show_within(path, VIDEO_MOVIE, 40, 0.0, &im);
    }
    CHECK(got && im.anim_frame == 40 && im.texels, "e vem numa chamada seguinte, decodificado pela thread (quadro %d)", im.anim_frame);
    image_data_free(&im);
    printf("  pedido sem espera: %.2f ms\n", dt * 1000.0);

    // The camera background follows the timeline (what app_video_tick does): scrubbing and playing, the frame shown is
    // the scene's, or the one it had (counted as late) until the decoder delivers
    static Scene s;
    scene_init_default(&s);
    int cam = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_CAMERA) cam = i;
    if (cam < 0) {
        scene_clear(&s);
        return;
    }
    Object* co = &s.objects[cam];
    int b0 = camera_ref_add(co);
    scene_ref_set_image(&s, co, b0, path);
    co = &s.objects[cam];
    s.fps = 24.0f;
    static const int SCRUB[] = { 5, 31, 11, 44, 10, 30 };
    int bad = 0, never = 0, slow = 0;
    for (size_t k = 0; k < sizeof SCRUB / sizeof *SCRUB + 24; k++) {
        // the scrub positions, then 24 frames played in order
        int fr = k < sizeof SCRUB / sizeof *SCRUB ? SCRUB[k] : 8 + (int)(k - sizeof SCRUB / sizeof *SCRUB);
        bool playing = k >= sizeof SCRUB / sizeof *SCRUB;
        s.frame_current = fr;
        int late = 1, before = -1;
        const TlImage* t = scene_ref_texture(&s, co, b0);
        if (t) before = t->anim_frame;
        for (int tries = 0; tries < 400 && late; tries++) {
            double a = tl_time_seconds();
            scene_refimages_follow(&s, fr, playing, &late);
            if (tl_time_seconds() - a > 1.0 / 24.0 + 0.1) slow++; // one frame, and the scheduler's slack
            t = scene_ref_texture(&s, co, b0);
            // late: still the frame it had; in time: the scene's
            if (late ? (t ? t->anim_frame : -1) != before : !t || t->anim_frame != fr) bad++;
            if (late) tl_sleep_seconds(0.005);
        }
        if (late) never++;
        int w = 0, h = 0;
        uint8_t* px = video_in_read_rgba(path, VIDEO_MOVIE, fr, &w, &h);
        if (!px || video_best_match(px, w, h, frames, NULL) != fr - 1) bad++;
        free(px);
    }
    CHECK(bad == 0 && never == 0, "o fundo da câmera no quadro da timeline em scrub e play (%d errados, %d sem chegar)", bad, never);
    CHECK(slow == 0, "cada atualização segura a interface no máximo 1 quadro (%d acima)", slow);
    scene_clear(&s);
    refimage_free_all();
    tl_remove_file(path);
}

static void test_video_all(void) {
    test_video_paths();
    test_video_decode();
    test_video_sequence();
    test_video_render();
    test_video_refs();
    test_video_variable_rate();
    test_video_blend();
    test_video_cache();
    refimage_free_all();
    video_in_shutdown();
}

// The .blend files of tools/video_blend_ref.py (Blender 4.2 and 5.1): a movie in an Image Texture node, a sequence in an
// image empty and two camera backgrounds, with their ImageUsers.
static void video_check_blend_scene(const Scene* s, const char* what) {
    int clip = -1, shots = -1;
    for (int i = 0; i < s->image_count; i++) {
        if (strstr(s->images[i].path, "clip.avi")) clip = i;
        if (strstr(s->images[i].path, "shots_0001.png")) shots = i;
    }
    CHECK(clip >= 0 && imagelib_source(&s->images[clip]) == IMAGE_SOURCE_MOVIE, "%s: o vídeo como Vídeo", what);
    CHECK(shots >= 0 && imagelib_source(&s->images[shots]) == IMAGE_SOURCE_SEQUENCE, "%s: a sequência como Sequência", what);
    if (clip >= 0) {
        const ImageUser* u = &s->images[clip].user;
        CHECK(u->frames == 20 && u->start == 3 && u->offset == 4 && u->cyclic && u->auto_refresh,
              "%s: o ImageUser do node (%d %d %d %d %d)", what, u->frames, u->start, u->offset, u->cyclic, u->auto_refresh);
    }
    const Object *cam = NULL, *ref = NULL;
    for (int i = 0; i < s->object_count; i++) {
        if (s->objects[i].type == OBJ_CAMERA) cam = &s->objects[i];
        if (object_is_image_empty(&s->objects[i])) ref = &s->objects[i];
    }
    CHECK(ref != NULL, "%s: o empty de imagem", what);
    if (ref) {
        const RefImage* r = &ref->ref[0];
        CHECK(strstr(r->path, "shots_0001.png") && fabsf(ref->empty_size - 3.0f) < 1e-4f && fabsf(r->offset[0] + 0.3f) < 1e-4f &&
                  fabsf(r->offset[1] + 0.6f) < 1e-4f,
              "%s: imagem, tamanho e deslocamento do empty", what);
        CHECK(r->depth == REF_DEPTH_FRONT && r->side == REF_SIDE_FRONT && (r->flags & REF_HIDE_ORTHO) && !(r->flags & REF_HIDE_PERSP) &&
                  (r->flags & REF_AXIS_ALIGNED) && (r->flags & REF_USE_ALPHA) && fabsf(r->alpha - 0.4f) < 1e-4f,
              "%s: profundidade, lado, visibilidade e opacidade do empty (flags %d)", what, r->flags);
        CHECK(r->user.frames == 8 && r->user.start == 2 && r->user.offset == 1 && !r->user.cyclic && r->user.auto_refresh,
              "%s: o ImageUser do empty (%d %d %d)", what, r->user.frames, r->user.start, r->user.offset);
    }
    CHECK(cam && cam->show_ref_images && camera_ref_count(cam) == 2, "%s: a câmera com os 2 fundos ligados", what);
    if (cam) {
        const RefImage* a = &cam->ref[0];
        const RefImage* b = &cam->ref[1];
        CHECK(strstr(a->path, "shots_0001.png") && fabsf(a->alpha - 0.7f) < 1e-4f && a->depth == 1 && a->frame_method == REF_FRAME_CROP &&
                  fabsf(a->offset[0] - 0.1f) < 1e-4f && fabsf(a->offset[1] + 0.2f) < 1e-4f && fabsf(a->rotation - 0.3f) < 1e-4f &&
                  fabsf(a->scale - 1.5f) < 1e-4f && (a->flags & REF_FLIP_X) && !(a->flags & REF_FLIP_Y) && (a->flags & REF_SHOW),
              "%s: o 1º fundo (flags %d)", what, a->flags);
        CHECK(a->user.frames == 10 && a->user.start == 0 && a->user.offset == 2 && !a->user.cyclic, "%s: o ImageUser do 1º fundo", what);
        CHECK(strstr(b->path, "clip.avi") && fabsf(b->alpha - 0.5f) < 1e-4f && b->depth == 0 && b->frame_method == REF_FRAME_FIT &&
                  (b->flags & REF_FLIP_Y) && !(b->flags & REF_SHOW),
              "%s: o 2º fundo, desligado (flags %d)", what, b->flags);
        CHECK(b->user.frames == 48 && b->user.start == 5 && b->user.cyclic && b->user.auto_refresh, "%s: o ImageUser do 2º fundo", what);
    }
}

static void test_video_blend(void) {
    printf("\n[vídeo: .blend (Blender 4.2 e 5.1)]\n");
    static const int versions[2] = { 402, 501 };
    for (int v = 0; v < 2; v++) {
        char path[600], what[32];
        snprintf(path, sizeof path, "%s/tests/data/video/video_v%d.blend", TLENDER_SOURCE_DIR, versions[v]);
        snprintf(what, sizeof what, ".blend %d.%d", versions[v] / 100, versions[v] % 100);
        static Scene s;
        scene_init_empty(&s);
        BlendImportOptions o;
        blend_import_options_default(&o);
        BlendImport imp;
        char err[256] = "";
        bool ok = blend_import_file(&s, path, &o, &imp, err, sizeof err);
        CHECK(ok, "%s: importado (%s)", what, err);
        if (ok) {
            imagelib_sync(&s);
            video_check_blend_scene(&s, what);
            blend_import_free(&imp);
        }
        if (ok && versions[v] == 501) { // exported to every target and read back
            io_make_dir(VIDEO_DIR);
            for (int t = 0; t < blend_export_target_count(); t++) {
                const BlendTarget* bt = blend_export_target(t);
                char out[128], w2[64];
                snprintf(out, sizeof out, VIDEO_DIR "/video_export_%d.blend", bt->version);
                snprintf(w2, sizeof w2, "exportar .blend %d", bt->version);
                BlendExportOptions eo;
                blend_export_options_default(&eo);
                eo.target_version = bt->version;
                BlendExportReport rep;
                CHECK(blend_export_file(&s, out, &eo, &rep, err, sizeof err), "%s: %s", w2, err);
                static Scene back;
                scene_init_empty(&back);
                BlendImport imp2;
                if (blend_import_file(&back, out, &o, &imp2, err, sizeof err)) {
                    imagelib_sync(&back);
                    video_check_blend_scene(&back, w2);
                    blend_import_free(&imp2);
                } else {
                    CHECK(false, "%s: lido de volta (%s)", w2, err);
                }
                scene_clear(&back);
                if (!getenv("TLENDER_VIDEO_KEEP")) tl_remove_file(out);
            }
        }
        scene_clear(&s);
    }
}

// tlender_tests bench-video: a 1080p H.264 MP4 and Motion JPEG AVI (120 frames at 24 fps) decoded in order (the
// playback: the decoder thread reads ahead, the caller asks without waiting), frame by frame waiting (Ctrl+F12), and
// scrubbed (random frames on the open file).
static void bench_video_one(const char* label, const char* path, int frames) {
    video_in_shutdown();
    const VideoInfo* inp = video_info(path, VIDEO_MOVIE);
    VideoInfo info0 = inp ? *inp : (VideoInfo){ 0 }, *in = &info0; // a copy: the sources are closed below
    if (in->kind != VIDEO_MOVIE) {
        printf("  %s: não abriu\n", label);
        return;
    }
    TlImage im;
    memset(&im, 0, sizeof im);
    im.anim_frame = -1;
    video_in_decode_stats(NULL, NULL, true);
    double t0 = tl_time_seconds();
    for (int f = 1; f <= frames; f++) video_in_show(path, VIDEO_MOVIE, f, true, &im);
    double wait_ms = (tl_time_seconds() - t0) * 1000.0 / frames, dec_s;
    int dec_n;
    video_in_decode_stats(&dec_s, &dec_n, true);
    // playback: 24 fps, a second ahead asked for; how many frames were not there yet when shown
    video_in_shutdown();
    video_info(path, VIDEO_MOVIE);
    im.anim_frame = -1;
    int late = 0;
    t0 = tl_time_seconds();
    for (int f = 1; f <= frames; f++) {
        while (tl_time_seconds() - t0 < (f - 1) / 24.0) tl_sleep_seconds(0.001);
        int list[25];
        for (int k = 0; k < 25; k++) list[k] = f + k;
        video_in_prefetch(path, VIDEO_MOVIE, list, 25);
        if (!video_in_show(path, VIDEO_MOVIE, f, false, &im) || im.anim_frame != f) late++;
    }
    // scrub
    video_in_shutdown();
    video_info(path, VIDEO_MOVIE);
    static const int SCRUB[] = { 90, 12, 60, 110, 35, 75, 5, 100 };
    t0 = tl_time_seconds();
    for (size_t k = 0; k < sizeof SCRUB / sizeof *SCRUB; k++) video_in_show(path, VIDEO_MOVIE, SCRUB[k], true, &im);
    double scrub_ms = (tl_time_seconds() - t0) * 1000.0 / (sizeof SCRUB / sizeof *SCRUB);
    printf("  %s %dx%d: esperando %.1f ms/quadro (decodificar %.1f ms), play a 24 qps %d de %d quadros atrasados, busca %.1f ms, "
           "cache %.0f MB\n",
           label, in->width, in->height, wait_ms, dec_n ? dec_s * 1000.0 / dec_n : 0.0, late, frames, scrub_ms,
           video_in_memory() / 1048576.0);
    image_data_free(&im);
}

static int bench_video(void) {
    printf("[bench-video: 1920 x 1080, 120 quadros]\n");
    io_make_dir(VIDEO_DIR);
    const int frames = 120;
    double t0 = tl_time_seconds();
    bool h = video_write_test(VIDEO_DIR "/b1080.mp4", VID_MPEG4, VCODEC_H264, VQ_HIGH, frames, 1920, 1080, 24.0);
    bool m = video_write_test(VIDEO_DIR "/b1080.avi", VID_AVI, VCODEC_MJPEG, VQ_HIGH, frames, 1920, 1080, 24.0);
    printf("  (gravados em %.1f s)\n", tl_time_seconds() - t0);
    if (h) bench_video_one("MP4 H.264", VIDEO_DIR "/b1080.mp4", frames);
    if (m) bench_video_one("AVI Motion JPEG", VIDEO_DIR "/b1080.avi", frames);
    video_in_shutdown();
    tl_remove_file(VIDEO_DIR "/b1080.mp4");
    tl_remove_file(VIDEO_DIR "/b1080.avi");
    return 0;
}

// tlender_tests video-scene <folder>: a 640 x 360 MP4 (H.264, 96 frames, a frame number you can read: the moving bar)
// and video_scene.tlend: the default scene with the movie on the cube's material, an image empty with it (offset 10)
// and as the camera's background (Front, half opacity), for the UI tests.
static int make_video_scene(const char* dir) {
    io_make_dir(dir);
    char movie[512], file[512];
    snprintf(movie, sizeof movie, "%s/referencia.mp4", dir);
    snprintf(file, sizeof file, "%s/video_scene.tlend", dir);
    if (!video_write_test(movie, VID_MPEG4, VCODEC_H264, VQ_HIGH, 96, 640, 360, 24.0)) return 1;
    static Scene s;
    scene_init_default(&s);
    s.frame_end = 96;
    int cube = -1, cam = -1;
    for (int i = 0; i < s.object_count; i++) {
        if (s.objects[i].type == OBJ_MESH) cube = i;
        if (s.objects[i].type == OBJ_CAMERA) cam = i;
    }
    if (cube >= 0) {
        int m = object_active_material(&s, &s.objects[cube]);
        if (m < 0) {
            m = scene_add_material(&s, "Video");
            object_set_material(&s.objects[cube], m);
        }
        NodeTree* t = s.materials[m].tree;
        int im = nodetree_add_node(t, NODE_TEX_IMAGE, -400.0f, 200.0f);
        snprintf(t->nodes[im].image, sizeof t->nodes[im].image, "%s", movie);
        for (int n = 0; n < t->node_count; n++)
            if (t->nodes[n].type == NODE_BSDF_PRINCIPLED) nodetree_link(t, im, 0, n, 0);
    }
    imagelib_sync(&s);
    int e = scene_add_image_empty(&s, movie, v3(0, 3, 2), v3(1.5707963f, 0, 0), false);
    if (e >= 0) s.objects[e].ref[0].user.offset = 10;
    if (cam >= 0) {
        int k = camera_ref_add(&s.objects[cam]);
        scene_ref_set_image(&s, &s.objects[cam], k, movie);
        s.objects[cam].ref[k].depth = 1;
        s.objects[cam].ref[k].alpha = 0.5f;
    }
    imagelib_sync(&s);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, file, err, sizeof err);
    printf("%s %s %s\n", ok ? "gravado" : "erro", file, err);
    scene_clear(&s);
    video_in_shutdown();
    return ok ? 0 : 1;
}

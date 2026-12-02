// Stability (session Z1, wave 0.08): the importers' fuzz (every file of tests/data and a few .tlend scenes, damaged on
// purpose: bytes flipped, cut, zeroed, chunks repeated, counts made huge, numbers of the text formats replaced), the GPU
// running out of memory (allocations failing on purpose: the render job refuses, nothing crashes) and the regressions of
// what the review found. tlender_tests estabilidade [importadores [mutações] [semente] [extensão] | gpu | regressoes].
// Included by test_core.c.
#include "light.h"

void test_walk_files(const char* root, void (*fn)(void* user, const char* path), void* user); // test_crash_proc.c
bool test_temp_folder(const char* name, char* out, size_t cap);
void test_remove_tree(const char* dir);

static uint64_t g_est_rng;
static const char* g_est_pick; // only the files whose path holds this (the regressions)
static uint32_t est_rand(void) {
    g_est_rng ^= g_est_rng << 13;
    g_est_rng ^= g_est_rng >> 7;
    g_est_rng ^= g_est_rng << 17;
    return (uint32_t)(g_est_rng >> 11);
}

static const char* est_ext(const char* path) {
    const char* dot = strrchr(path, '.');
    const char* slash = strrchr(path, '/');
    return dot && (!slash || dot > slash) ? dot + 1 : "";
}

static bool est_ext_is(const char* ext, const char* list) { // list: "png;jpg"
    char buf[256];
    snprintf(buf, sizeof buf, "%s", list);
    for (char* t = strtok(buf, ";"); t; t = strtok(NULL, ";"))
        if (_stricmp(t, ext) == 0) return true;
    return false;
}

static const char* const EST_EXTS = "blend;blend1;tlend;png;jpg;hdr;exr;wav;flac;mp3;ogg;aac;ies;vdb;fbx;glb;gltf;usd;usda;usdc;"
                                    "usdz;abc;obj;ply;stl";

typedef struct EstFiles {
    char (*path)[600];
    int count, cap;
    const char* only; // one extension, or NULL
} EstFiles;

static void est_collect(void* user, const char* path) {
    EstFiles* f = user;
    const char* ext = est_ext(path);
    if (!est_ext_is(ext, EST_EXTS) || (f->only && _stricmp(ext, f->only) != 0)) return;
    if (strstr(path, "/estab_crash/")) return; // already damaged (the regressions open them as they are)
    if (test_file_size(path) > 6 * 1024 * 1024) return; // the fuzz rereads each file many times
    if (f->count == f->cap) {
        int cap = f->cap ? f->cap * 2 : 256;
        void* p = realloc(f->path, sizeof *f->path * (size_t)cap);
        if (!p) return;
        f->path = p;
        f->cap = cap;
    }
    snprintf(f->path[f->count++], 600, "%s", path);
}

static uint8_t* est_read(const char* path, size_t* n) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* b = malloc((size_t)(len > 0 ? len : 1) + 64);
    if (b && len > 0 && fread(b, 1, (size_t)len, f) != (size_t)len) len = 0;
    fclose(f);
    *n = len > 0 ? (size_t)len : 0;
    return b;
}

// One damaged copy of the bytes (out has room for n + 64 KB)
static size_t est_mutate(const uint8_t* in, size_t n, uint8_t* out, int kind) {
    memcpy(out, in, n);
    if (n < 4) return n;
    switch (kind % 7) {
    case 0: { // random bytes
        int flips = 1 + (int)(est_rand() % 16);
        for (int i = 0; i < flips; i++) out[est_rand() % n] = (uint8_t)est_rand();
        return n;
    }
    case 1: return est_rand() % n; // cut
    case 2: { // a run zeroed or set to 0xff
        size_t at = est_rand() % n, len = 1 + est_rand() % 256;
        if (at + len > n) len = n - at;
        memset(out + at, est_rand() & 1 ? 0xff : 0x00, len);
        return n;
    }
    case 3: { // a chunk repeated (shifts everything after it)
        size_t at = est_rand() % n, len = 1 + est_rand() % 4096;
        if (at + len > n) len = n - at;
        if (len > 60000) len = 60000;
        memcpy(out + at + len, in + at, n - at);
        return n + len;
    }
    case 4: { // 32-bit values made huge or negative (counts, sizes, offsets)
        static const uint32_t big[] = { 0x7fffffffu, 0xffffffffu, 0x80000000u, 0x00ffffffu, 0x10000000u, 0 };
        int k = 1 + (int)(est_rand() % 6);
        for (int i = 0; i < k; i++) {
            size_t at = (est_rand() % (n - 3)) & ~(size_t)3;
            uint32_t v = big[est_rand() % 6];
            memcpy(out + at, &v, 4);
        }
        return n;
    }
    case 5: { // text formats: a number changed (a digit, or a huge or negative one)
        for (int tries = 0; tries < 64; tries++) {
            size_t at = est_rand() % n;
            if (out[at] < '0' || out[at] > '9') continue;
            static const char* const nums[] = { "9", "0", "-1", "99999999", "-2147483648", "1e30", "nan", "4294967295" };
            const char* s = nums[est_rand() % 8];
            size_t sl = strlen(s);
            memcpy(out + at + sl, in + at + 1, n - at - 1);
            memcpy(out + at, s, sl);
            return n - 1 + sl;
        }
        return n;
    }
    default: { // two halves swapped
        size_t at = est_rand() % n;
        memcpy(out, in + at, n - at);
        memcpy(out + n - at, in, at);
        return n;
    }
    }
}

// Imports a file as the app would and uses what came in (frames evaluated, the render scene built)
static void est_import(const char* path) {
    const char* ext = est_ext(path);
    char err[512] = "";
    if (est_ext_is(ext, "png;jpg;hdr;exr")) {
        TlImage im;
        memset(&im, 0, sizeof im);
        image_load_file(&im, path);
        image_data_free(&im);
        return;
    }
    if (est_ext_is(ext, "wav;flac;mp3;ogg;aac")) {
        AudioPcm p;
        memset(&p, 0, sizeof p);
        if (audio_decode_file(path, &p, err, sizeof err)) audio_pcm_free(&p);
        return;
    }
    if (est_ext_is(ext, "ies")) {
        IesProfile p;
        memset(&p, 0, sizeof p);
        if (ies_load(path, &p, err, sizeof err)) {
            ies_eval(&p, v3(0, 0, -1));
            ies_free(&p);
        }
        return;
    }
    if (est_ext_is(ext, "vdb")) {
        VolumeGridSet set;
        memset(&set, 0, sizeof set);
        if (vdb_read(path, &set, NULL, 0, err, (int)sizeof err)) volume_set_free(&set);
    }
    double t_read = tl_time_seconds();
    static Scene d;
    scene_init_default(&d);
    if (est_ext_is(ext, "blend;blend1")) {
        BlendImportOptions bi;
        blend_import_options_default(&bi);
        BlendImport rep;
        memset(&rep, 0, sizeof rep);
        blend_import_file(&d, path, &bi, &rep, err, sizeof err);
        blend_import_free(&rep);
    } else if (est_ext_is(ext, "tlend")) {
        View3D v;
        view3d_init(&v);
        scene_clear(&d);
        if (!scene_load_file(&d, &v, path, err, sizeof err)) {
            scene_init_default(&d);
            if (getenv("TLENDER_ESTAB_VERBOSE")) printf("   não abriu: %s\n", err);
        }
    } else {
        const IoFormat* f = io_format_for_path(path);
        if (f && f->can_import && f->import_file) {
            IoImportOptions io;
            IoExportOptions eo;
            io_import_options_default(&io);
            io_export_options_default(&eo);
            io_format_defaults(f, &io, &eo);
            f->import_file(&d, path, &io, NULL, err, sizeof err);
        }
    }
    double t_imp = tl_time_seconds();
    for (int fr = 1; fr <= 2; fr++) {
        d.frame_current = fr;
        anim_evaluate_scene(&d, (float)fr);
        scene_evaluate(&d, -1);
    }
    double t_eval = tl_time_seconds();
    RenderScene rs;
    if (render_scene_build(&d, &rs, err, sizeof err)) render_scene_free(&rs);
    scene_clear(&d);
    double t_end = tl_time_seconds();
    if (t_end - t_read > 2.0)
        printf("   etapas: importar %.1f s, avaliar %.1f s, cena do render %.1f s (%s)\n", t_imp - t_read, t_eval - t_imp,
               t_end - t_eval, err);
}

// A few .tlend scenes written here (the default, with hair, curves, an armature and particles) to damage too
static void est_make_scenes(const char* dir, EstFiles* files) {
    static Scene s;
    for (int k = 0; k < 3; k++) {
        scene_init_default(&s);
        if (k >= 1) {
            int mesh = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(2, 0, 0));
            scene_add_hair(&s, mesh, HAIR_PRESET_FUR);
            scene_add_curve(&s, 0, v3(0, 2, 0));
        }
        if (k >= 2) {
            scene_add_armature(&s, v3(-2, 0, 0));
            int o = scene_add_primitive(&s, PRIM_CUBE, v3(0, -2, 0));
            if (o >= 0) particles_add_system(&s, o);
        }
        char path[700], err[256];
        snprintf(path, sizeof path, "%s/cena_%d.tlend", dir, k);
        View3D v;
        view3d_init(&v);
        if (scene_save_file(&s, &v, path, err, sizeof err)) est_collect(files, path);
        scene_clear(&s);
    }
}

static const char* est_data_dir(void) {
    static char dir[600];
    const char* cands[] = { "../../tests/data", "../tests/data", "tests/data", "../../../tests/data" };
    for (int i = 0; i < 4; i++)
        if (test_file_size(cands[i]) >= 0) {
            snprintf(dir, sizeof dir, "%s", cands[i]);
            return dir;
        }
    return "../../tests/data";
}

// per_file damaged copies of each file; verbose: each case printed before it runs (a crash shows the last one, and the
// damaged file stays in the temporary folder)
static void test_estab_importers(int per_file, uint64_t seed, const char* only) {
    printf("estabilidade: importadores com arquivos danificados (%d por arquivo, semente %llu)\n", per_file,
           (unsigned long long)seed);
    char tmp[600];
    if (!test_temp_folder("tlender_estab_fuzz", tmp, sizeof tmp)) {
        CHECK(false, "pasta temporária");
        return;
    }
    EstFiles files = { 0 };
    files.only = only;
    test_walk_files(est_data_dir(), est_collect, &files);
    if (!only || _stricmp(only, "tlend") == 0) est_make_scenes(tmp, &files);
    bool verbose = getenv("TLENDER_ESTAB_VERBOSE") != NULL;
    int cases = 0, slow = 0;
    double slow_limit = getenv("TLENDER_ESTAB_SLOW") ? atof(getenv("TLENDER_ESTAB_SLOW")) : 5.0; // ASan: 30
    double t0 = tl_time_seconds(), worst = 0.0;
    char worst_case[700] = "";
    for (int i = 0; i < files.count; i++) {
        const char* pick = g_est_pick ? g_est_pick : getenv("TLENDER_ESTAB_FILE"); // one file (its cases keep their seeds)
        if (pick && !strstr(files.path[i], pick)) continue;
        size_t n = 0;
        uint8_t* in = est_read(files.path[i], &n);
        if (!in || n == 0) {
            free(in);
            continue;
        }
        uint8_t* out = malloc(n + 65536);
        if (!out) {
            free(in);
            continue;
        }
        for (int k = 0; k < per_file; k++) {
            g_est_rng = (seed + 1) * 0x9E3779B97F4A7C15ull ^ ((uint64_t)i << 32) ^ (uint64_t)(k + 1) * 0xBF58476D1CE4E5B9ull;
            for (int w = 0; w < 4; w++) est_rand();
            size_t m = est_mutate(in, n, out, (int)(est_rand() % 7));
            char path[700];
            snprintf(path, sizeof path, "%s/fuzz.%s", tmp, est_ext(files.path[i]));
            FILE* f = tl_fopen(path, "wb");
            if (!f) continue;
            fwrite(out, 1, m, f);
            fclose(f);
            if (verbose) printf("   %s #%d\n", files.path[i], k);
            double c0 = tl_time_seconds();
            est_import(path);
            double dt = tl_time_seconds() - c0;
            if (dt > worst) {
                worst = dt;
                snprintf(worst_case, sizeof worst_case, "%s #%d", files.path[i], k);
            }
            if (dt > slow_limit) {
                slow++;
                printf("   lento (%.1f s): %s #%d\n", dt, files.path[i], k);
                if (getenv("TLENDER_ESTAB_KEEP")) { // the damaged file kept to reproduce it
                    char keep[800];
                    snprintf(keep, sizeof keep, "%s_lento_%d_%d.%s", tmp, i, k, est_ext(files.path[i]));
                    tl_replace_file(path, keep);
                    printf("   guardado em %s\n", keep);
                }
            }
            cases++;
        }
        free(in);
        free(out);
    }
    CHECK(files.count > 50 || only, "arquivos achados (%d)", files.count);
    CHECK(slow == 0, "%d casos em %.1f s, nenhum acima de %.0f s (pior %.2f s: %s)", cases, tl_time_seconds() - t0, slow_limit, worst,
          worst_case);
    free(files.path);
    test_remove_tree(tmp);
}

// The GPU without memory: every buffer above a size, then 1 allocation in N, fails on purpose. The render job is
// refused with a message or renders; nothing crashes, and with the memory back the same scene renders.
static void test_estab_gpu_oom(void) {
    printf("estabilidade: GPU sem memória (alocações falhando de propósito)\n");
    char err[256] = "";
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("  (pulado: %s)\n", err);
        return;
    }
    static Scene s;
    scene_init_default(&s);
    int mesh = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(1.5f, 0, 0));
    scene_add_hair(&s, mesh, HAIR_PRESET_FUR);
    s.render.res_percent = 10;
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), 64, 36, &cam);
    struct {
        uint64_t above;
        uint32_t one_in;
    } cases[] = { { 1, 0 }, { 4096, 0 }, { 65536, 0 }, { 1 << 20, 0 }, { 0, 2 }, { 0, 3 }, { 0, 5 }, { 0, 7 }, { 0, 13 } };
    int refused = 0, rendered = 0;
    for (size_t c = 0; c < sizeof cases / sizeof cases[0]; c++) {
        vk_debug_alloc_fail_set(cases[c].above, cases[c].one_in);
        err[0] = 0;
        GpuRenderJob* j = gpu_render_start_ex(&g_gpu, &s, &cam, 4, err, sizeof err);
        if (!j) {
            refused++;
            CHECK(err[0] != 0, "sem memória (acima de %llu B, 1 em %u): recusado com mensagem (%s)",
                  (unsigned long long)cases[c].above, cases[c].one_in, err);
            continue;
        }
        gpu_render_set_guides(j, true);
        gpu_render_wait(j);
        float* img = malloc(sizeof(float) * 3 * 64 * 36);
        if (img) gpu_render_read(j, img, NULL, NULL);
        free(img);
        gpu_render_free(j);
        rendered++;
    }
    vk_debug_alloc_fail_set(0, 0);
    err[0] = 0;
    GpuRenderJob* j = gpu_render_start_ex(&g_gpu, &s, &cam, 4, err, sizeof err);
    CHECK(j != NULL, "com a memória de volta a cena renderiza (%s)", err);
    if (j) {
        gpu_render_wait(j);
        RenderStatus st;
        gpu_render_get_status(j, &st);
        CHECK(st.samples_done == 4, "4 amostras (%d)", st.samples_done);
        gpu_render_free(j);
    }
    CHECK(refused > 0, "%d recusados, %d renderizados sem falhar", refused, rendered);
    scene_clear(&s);
}

static void test_estab_regressions(void);
static void test_estab_texstroke_gone(void);
static void test_estab_connect_path_big(void);
static void test_estab_hair_surface_grows(void);
static void test_estab_granular_oom(void);
static void test_estab_psys_nan_root(void);

static void test_estabilidade_all(void) {
    test_estab_regressions();
    test_estab_importers(2, 1, NULL);
    test_estab_gpu_oom();
    test_estab_granular_oom();
}

static int test_estabilidade_main(int argc, char** argv) {
    const char* what = argc > 2 ? argv[2] : "";
    if (strcmp(what, "importadores") == 0)
        test_estab_importers(argc > 3 ? atoi(argv[3]) : 20, argc > 4 ? strtoull(argv[4], NULL, 10) : 1, argc > 5 ? argv[5] : NULL);
    else if (strcmp(what, "arquivo") == 0 && argc > 3) est_import(argv[3]); // one file, as the fuzz imports it
    else if (strcmp(what, "cenas") == 0 && argc > 3) { // the .tlend scenes the fuzz damages, undamaged, into a folder
        EstFiles files = { 0 };
        est_make_scenes(argv[3], &files);
        free(files.path);
    }
    else if (strcmp(what, "gpu") == 0) test_estab_gpu_oom(), test_estab_granular_oom();
    else if (strcmp(what, "regressoes") == 0) test_estab_regressions();
    else test_estabilidade_all();
    return 0;
}

// --- Regressions of the review ---------------------------------------------------------------------------------------

static void test_estab_regressions(void) {
    printf("estabilidade: regressões\n");
    // a NaN weight (a damaged glTF): mesh_update_influences counted "> 0" and wrote "not <= 0", past the end
    Mesh m;
    memset(&m, 0, sizeof m);
    for (int i = 0; i < 4; i++) mesh_add_vert(&m, v3((float)i, 0, 0));
    int g = mesh_vgroup_add(&m, "Bone");
    if (g >= 0) {
        m.vgroups[g].w[0] = 1.0f;
        m.vgroups[g].w[1] = NAN;
        m.vgroups[g].w[2] = 0.5f;
        m.weight_revision++;
        mesh_update_influences(&m);
        CHECK(m.infl_start && m.infl_start[4] == 2, "peso NaN fora das influências (%u)", m.infl_start ? m.infl_start[4] : 0);
    }
    mesh_free(&m);
    // the damaged files that crashed (blend_close on a half-read SDNA; the NaN weight of a glTF; a USD crate)
    g_est_pick = "blend/v402/scene.blend";
    test_estab_importers(6, 2, NULL);
    g_est_pick = "gltf/v400/scene.glb";
    test_estab_importers(12, 3, NULL);
    // a crate whose "references" field holds another type (a token list read as UsdRefs: a garbage asset pointer)
    g_est_pick = "usd/comp/compose.usdc";
    test_estab_importers(6, 4, NULL);
    // a .blend whose bone list links back into itself (the walk never ended: bones added without end)
    g_est_pick = "blend/rigify/rigify_v503.blend";
    test_estab_importers(2, 5, NULL);
    g_est_pick = NULL;
    test_estab_psys_nan_root();
    test_estab_texstroke_gone();
    test_estab_connect_path_big();
    test_estab_hair_surface_grows();
}

// Falha do tester em 25/11/2026 (suíte inteira, estabilidade importadores 2 1, psys_v400.blend #1): a key of a hair
// particle damaged into NaN; hair_closest_on_mesh found no triangle closer than FLT_MAX but said it did, and add_guide
// read triangle UINT32_MAX (0xC0000005). The damaged file opens with the bad strand left out.
static void test_estab_psys_nan_root(void) {
    printf("estabilidade: partícula de hair com chave NaN (.blend danificado)\n");
    Mesh m;
    memset(&m, 0, sizeof m);
    mesh_add_vert(&m, v3(0, 0, 0)), mesh_add_vert(&m, v3(1, 0, 0)), mesh_add_vert(&m, v3(0, 1, 0));
    uint32_t vs[3] = { 0, 1, 2 };
    mesh_add_face(&m, vs, 3);
    mesh_rebuild(&m);
    uint32_t tri = UINT32_MAX;
    float bary[2] = { 0, 0 };
    bool found = hair_closest_on_mesh(&m, v3(NAN, 0, 0), &tri, bary);
    CHECK(!found && tri == UINT32_MAX, "raiz NaN sem triângulo (achou %d, tri %u)", found, tri);
    CHECK(hair_closest_on_mesh(&m, v3(0.2f, 0.2f, 1), &tri, bary) && tri == 0, "raiz comum no triângulo 0 (%u)", tri);
    mesh_free(&m);
    char path[700];
    snprintf(path, sizeof path, "%s/estab_crash/psys_v400_dano_s1.blend", est_data_dir());
    CHECK(test_file_size(path) > 0, "arquivo danificado em tests/data (%s)", path);
    static Scene d;
    scene_init_default(&d);
    BlendImportOptions bi;
    blend_import_options_default(&bi);
    BlendImport rep;
    memset(&rep, 0, sizeof rep);
    char err[256] = "";
    blend_import_file(&d, path, &bi, &rep, err, sizeof err);
    blend_import_free(&rep);
    int hairs = 0, bad = 0;
    uint32_t guides = 0;
    for (int i = 0; i < d.object_count; i++) {
        const Object* o = &d.objects[i];
        if (o->type != OBJ_HAIR || o->hair < 0 || o->hair >= d.hair_cap) continue;
        const Hair* h = &d.hairs[o->hair];
        int si = hair_surface_object(&d, h);
        const Mesh* sm = si >= 0 ? &d.meshes[d.objects[si].mesh] : NULL;
        hairs++;
        guides += h->guides.count;
        for (uint32_t c = 0; c < h->guides.count; c++) {
            if (h->guides.tri[c] != UINT32_MAX && (!sm || h->guides.tri[c] >= sm->tri_count)) bad++;
            for (uint32_t k = h->guides.start[c]; k < h->guides.start[c + 1]; k++) {
                vec3 q = h->guides.pts[k];
                if (!isfinite(q.x) || !isfinite(q.y) || !isfinite(q.z)) {
                    bad++;
                    break;
                }
            }
        }
    }
    CHECK(hairs > 0 && guides > 0 && bad == 0, "abriu sem cair: %d hair(s), %u fios, %d fio(s) com NaN ou triângulo fora", hairs,
          guides, bad);
    scene_clear(&d);
}

// A texture paint stroke whose set goes away (the app opened another file, or an undo step restored other projects,
// in the middle of the stroke: texstroke_end wrote into the freed set; found by the UI fuzz). The app drops the stroke
// with texstroke_abandon, which frees only what the stroke owns (ASan checks the reads).
static void test_estab_texstroke_gone(void) {
    printf("estabilidade: traço de textura sem o seu texture set\n");
    Scene s;
    TexProject* p = tt_cube_project(&s, 128, NULL);
    TexSet* t = p && p->set_count ? &p->sets[0] : NULL;
    if (!t) {
        CHECK(false, "projeto de textura no cubo");
        scene_clear(&s);
        return;
    }
    int li = texset_add_layer(texpaint_data(&s), t, TLT_PAINT, NULL);
    t->active = li;
    TexView v = tt_view(v3(6, 0, 0), 120, 120);
    TexDepth depth;
    memset(&depth, 0, sizeof depth);
    const Mesh* m = texcomp_mesh(&s, p, NULL);
    texdepth_build(&depth, m, v.mvp, v.width, v.height);
    TexBrush b;
    texbrush_default(&b);
    b.size = 20.0f;
    TexPaintData* other = texpaint_data_copy(s.tex);
    TexStroke st;
    bool began = texstroke_begin(&st, &s, p, t, TT_PAINT, &b, &v, &depth);
    CHECK(began, "começa o traço");
    if (began) {
        texstroke_dab(&st, 60, 60, 1.0f);
        texpaint_data_restore(&s, other); // the projects the stroke points into are freed
        other = NULL;
        texstroke_abandon(&st);
        CHECK(st.t == NULL, "o traço abandonado não aponta mais para o set");
    }
    texpaint_data_free(other);
    texdepth_free(&depth);
    scene_clear(&s);
}

// Connect Vertex Path (J) with a big mesh selected: every pair walked every face and made cut points off the segment
// (the UI fuzz froze the app for hours on a heavy scene). A 150 x 150 grid with the vertices in shuffled order: every
// pair needs the walk.
static void test_estab_connect_path_big(void) {
    printf("estabilidade: conectar caminho de vértices numa malha grande\n");
    Mesh m;
    memset(&m, 0, sizeof m);
    const int N = 150;
    for (int y = 0; y <= N; y++)
        for (int x = 0; x <= N; x++) mesh_add_vert(&m, v3((float)x / N, (float)y / N, 0));
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            uint32_t a = (uint32_t)(y * (N + 1) + x), q[4] = { a, a + 1, a + (uint32_t)N + 2, a + (uint32_t)N + 1 };
            mesh_add_face(&m, q, 4);
        }
    mesh_rebuild(&m);
    uint32_t n = m.vert_count;
    uint32_t* order = malloc(sizeof *order * n);
    if (!order) {
        mesh_free(&m);
        return;
    }
    for (uint32_t i = 0; i < n; i++) order[i] = i;
    uint32_t rng = 12345u;
    for (uint32_t i = n - 1; i > 0; i--) {
        rng = rng * 1664525u + 1013904223u;
        uint32_t j = rng % (i + 1), t = order[i];
        order[i] = order[j];
        order[j] = t;
    }
    double t0 = tl_time_seconds();
    mesh_connect_vert_path(&m, order, n);
    double dt = tl_time_seconds() - t0;
    double limit = 4.0 * (getenv("TLENDER_ESTAB_SLOW") ? atof(getenv("TLENDER_ESTAB_SLOW")) : 5.0); // ASan: 30
    CHECK(dt < limit, "%u vértices embaralhados em %.2f s (limite %.0f s)", n, dt, limit);
    free(order);
    mesh_free(&m);
}

// Hair dynamics on a surface whose vertex count changes mid-animation (Edit Mode on the body of a furry character):
// the surface's vertex normals were cached once and read past their end (found by the UI fuzz; ASan sees the read).
static void test_estab_hair_surface_grows(void) {
    printf("estabilidade: hair com dinâmica numa superfície que ganha vértices\n");
    Scene s;
    scene_init_empty(&s);
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0)), ho;
    Hair* h = th_hair(&s, pl, HAIR_PRESET_EMPTY, &ho);
    if (!h) {
        CHECK(false, "hair no plano");
        scene_clear(&s);
        return;
    }
    hair_grow_guides(h, th_rest(&s, h), 20, 0.5f, 8, -1.0f, 0.3f, 3u);
    h->children = false;
    h->dyn.on = true;
    snprintf(h->dyn.solver, sizeof h->dyn.solver, "%s", "strand");
    hair_changed(h);
    for (int f = 1; f <= 4; f++) th_eval_frame(&s, f);
    Mesh* m = &s.meshes[s.objects[pl].mesh];
    uint32_t before = m->vert_count;
    for (int i = 0; i < 2000; i++) mesh_add_vert(m, v3(0.001f * (float)i, 0, -1));
    mesh_rebuild(m);
    for (int f = 5; f <= 8; f++) th_eval_frame(&s, f);
    CHECK(m->vert_count == before + 2000, "a superfície ganhou vértices e a animação seguiu");
    scene_clear(&s);
}

// The deformable terrain on the GPU with allocations failing on purpose (several terrains at once ran out of GPU memory;
// a column buffer left null was copied from next step and the driver crashed): every step refuses or runs, no crash
static void test_estab_granular_oom(void) {
    printf("estabilidade: terreno na GPU sem memória\n");
    char err[256] = "";
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok || !granular_gpu_attach(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family, err, sizeof err)) {
        printf("  (pulado: %s)\n", err);
        return;
    }
    static const uint32_t rates[] = { 2, 3, 4, 5, 7, 11 };
    int steps = 0;
    for (size_t r = 0; r < sizeof rates / sizeof rates[0]; r++) {
        GranularDomain* d = tg_flat(0.8f, 0.02f, GRAN_SAND);
        if (!d) continue;
        gd_set_use_gpu(d, true);
        gd_spawn_cylinder(d, 0, 0, 0.1f, 0.0f, 0.12f);
        vk_debug_alloc_fail_set(0, rates[r]);
        for (int f = 0; f < 6; f++, steps++) gd_step_frame(d, 1.0f / 24.0f, NULL);
        vk_debug_alloc_fail_set(0, 0);
        for (int f = 0; f < 2; f++, steps++) gd_step_frame(d, 1.0f / 24.0f, NULL); // with the memory back
        bool finite = true;
        for (int k = 0; k < d->nx * d->ny; k++) finite &= isfinite(gd_heights(d)[k]) != 0;
        CHECK(finite, "1 alocação em %u falhando: alturas finitas", rates[r]);
        gd_free(d);
    }
    CHECK(steps == 48, "%d passos sem crash", steps);
    granular_gpu_detach();
}

// Kernels by the hash of the scene's node programs (gpu_render.h, N2d).
//   tlender_tests kernel-cache   also measures, with a GPU: the scene's kernel the first time (compiled) and the second
//                                time with the files of the first (from the disk), and the request before converting.
static int kc_scene(Scene* s, int extra_nodes) {
    scene_init_default(s);
    int mi = scene_add_material(s, "Nodes");
    NodeTree* t = s->materials[mi].tree;
    static const int types[] = { NODE_TEX_NOISE, NODE_TEX_VORONOI, NODE_TEX_CHECKER, NODE_MATH, NODE_MIX, NODE_COLOR_RAMP };
    int made = 0;
    for (int k = 0; k < extra_nodes && k < 6; k++) made += nodetree_add_node(t, types[k], -300.0f, 100.0f * (float)k) >= 0;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_MESH) {
            s->objects[i].mat_slots[0] = mi;
            if (s->objects[i].slot_count < 1) s->objects[i].slot_count = 1;
        }
    return mi + made * 0;
}

static void test_kernel_cache_hash(void) {
    printf("kernels: hash dos programas da cena e o índice em disco\n");
    static Scene s;
    int mi = kc_scene(&s, 0);
    uint64_t h0 = gpu_scene_program_hash(&s);
    CHECK(h0 != 0 && gpu_scene_program_hash(&s) == h0, "o mesmo hash para a mesma cena");
    NodeTree* t = s.materials[mi].tree;
    int out = -1, bsdf = -1;
    for (int i = 0; i < t->node_count; i++) {
        if (t->nodes[i].type == NODE_OUTPUT_MATERIAL) out = i;
        if (t->nodes[i].type == NODE_BSDF_PRINCIPLED) bsdf = i;
    }
    CHECK(out >= 0 && bsdf >= 0, "o material novo tem Principled e saída");
    if (bsdf >= 0) t->nodes[bsdf].in[0][0] = 0.123f; // the base color's red
    CHECK(gpu_scene_program_hash(&s) == h0, "mudar uma cor não muda o hash (o kernel é o mesmo)");
    int noise = nodetree_add_node(t, NODE_TEX_NOISE, -300, 0);
    bool linked = noise >= 0 && bsdf >= 0 && nodetree_link(t, noise, 0, bsdf, 0);
    uint64_t h1 = gpu_scene_program_hash(&s);
    CHECK(linked && h1 != h0, "ligar um node novo no material muda o hash");
    scene_add_light(&s, v3(3, 3, 3));
    CHECK(gpu_scene_program_hash(&s) == h1, "mais um objeto de um tipo que já existe não muda");
    s.render.engine = s.render.engine == 0 ? 1 : 0;
    CHECK(gpu_scene_program_hash(&s) != h1, "trocar o motor muda o hash");
    scene_clear(&s);
    // the index file
    char dir[900], cache[1000];
    const char* tmp = getenv("TEMP");
    snprintf(dir, sizeof dir, "%s/tlender_kernel_index_teste", tmp ? tmp : ".");
    tl_remove_tree(dir);
    tl_make_dirs(dir);
    snprintf(cache, sizeof cache, "%s/gpu_pipelines.bin", dir);
    int v = -1;
    bool rc = true;
    uint32_t g = 0;
    CHECK(!gpu_kernel_index_find(cache, 0x1234, &v, &rc, &g) && !gpu_kernel_index_find("", 0x1234, &v, &rc, &g), "índice vazio: nada conhecido");
    CHECK(gpu_kernel_index_store(cache, 0x1234, 22, false, 0x0FFF) && gpu_kernel_index_store(cache, 0x9999, 30, true, 0x0003) &&
          gpu_kernel_index_find(cache, 0x1234, &v, &rc, &g) && v == 22 && !rc && g == 0x0FFF &&
          gpu_kernel_index_find(cache, 0x9999, &v, &rc, &g) && v == 30 && rc && g == 0x0003,
          "dois hashes guardados e achados com o kernel de cada um");
    CHECK(gpu_kernel_index_store(cache, 0x1234, 20, false, 0x0001) && gpu_kernel_index_find(cache, 0x1234, &v, &rc, &g) && v == 20 && g == 1,
          "o mesmo hash com outro kernel: fica o novo");
    for (int i = 0; i < GPU_KERNEL_INDEX_MAX + 5; i++) gpu_kernel_index_store(cache, 0x100000u + (uint64_t)i, 4, false, (uint32_t)i);
    CHECK(!gpu_kernel_index_find(cache, 0x1234, &v, &rc, &g) && !gpu_kernel_index_find(cache, 0x100000u + 4, &v, &rc, &g) &&
          gpu_kernel_index_find(cache, 0x100000u + 5, &v, &rc, &g) && g == 5 &&
          gpu_kernel_index_find(cache, 0x100000u + GPU_KERNEL_INDEX_MAX + 4, &v, &rc, &g),
          "o índice guarda só os %d mais novos", GPU_KERNEL_INDEX_MAX);
    tl_remove_tree(dir);
}

static void kc_count_pc(void* user, const char* name) {
    size_t n = strlen(name);
    if (n > 3 && strcmp(name + n - 3, ".pc") == 0) (*((int**)user)[0])++;
}

static int kernel_cache_main(void) {
    test_kernel_cache_hash();
    char dir[900], cache[1000], err[256] = "";
    const char* tmp = getenv("TEMP");
    snprintf(dir, sizeof dir, "%s/tlender_kernel_cache_teste", tmp ? tmp : ".");
    tl_remove_tree(dir);
    tl_make_dirs(dir);
    snprintf(cache, sizeof cache, "%s/gpu_pipelines.bin", dir);
    static GpuDevice d;
    static Scene s;
    kc_scene(&s, 6);
    NodeTree* t = s.materials[s.material_count - 1].tree;
    int bsdf = -1;
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == NODE_BSDF_PRINCIPLED) bsdf = i;
    for (int i = 0, sock = 0; bsdf >= 0 && i < t->node_count && sock < 4; i++) // every extra node into the Principled
        if (i != bsdf && t->nodes[i].type != NODE_OUTPUT_MATERIAL && nodetree_link(t, i, 0, bsdf, sock == 0 ? 0 : sock + 1)) sock++;
    if (!gpu_device_create_headless(&d, err, sizeof err)) {
        printf("kernels: sem GPU (%s): a parte que compila foi pulada\n", err);
        scene_clear(&s);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    printf("kernels: primeira e segunda abertura da mesma cena (cache em %s)\n", dir);
    FILE* legacy = tl_fopen(cache, "wb"); // the one cache file of every kernel of older versions
    if (legacy) fputs("cache antigo", legacy), fclose(legacy);
    double times[2] = { 0, 0 }, known_s = 0;
    int v[2] = { -1, -1 };
    uint32_t g[2] = { 0, 0 };
    bool known[2] = { false, false };
    for (int run = 0; run < 2; run++) {
        if (run) {
            if (!gpu_device_create_headless(&d, err, sizeof err)) break;
        }
        gpu_device_set_pipeline_cache(&d, cache);
        double t0 = tl_time_seconds();
        int kv = -1;
        uint32_t kg = 0;
        known[run] = gpu_device_prefetch_known(&d, &s, &kv, &kg);
        if (run) known_s = tl_time_seconds() - t0;
        bool ok = gpu_device_prefetch_scene(&d, &s, &v[run], &g[run]);
        while (ok && gpu_device_pipelines_pending(&d) > 0) tl_sleep_seconds(0.01);
        times[run] = tl_time_seconds() - t0;
        if (run) CHECK(known[1] && kv == v[0] && kg == g[0], "segunda abertura: o kernel é pedido pelo hash antes de converter a cena");
        gpu_device_destroy(&d);
    }
    printf("  kernel da cena: variante %d, grupos 0x%05x; primeira abertura %.2f s, segunda %.2f s (pedido pelo hash em %.4f s)\n", v[0], g[0],
           times[0], times[1], known_s);
    CHECK(!known[0] && v[0] >= 0 && v[1] == v[0] && g[1] == g[0], "primeira abertura: hash desconhecido; as duas dão o mesmo kernel");
    CHECK(times[1] < 3.0 && (times[0] < 3.0 || times[1] < times[0] * 0.5), "segunda abertura sem a espera da primeira (%.2f s contra %.2f s)", times[1],
          times[0]);
    // one driver cache per pipeline (pipeline_store.h): the old single file is gone, the kernel has its own; after an
    // "update" that changes one kernel (another node group) only that one compiles, the others come from their files
    char kdir[1100];
    snprintf(kdir, sizeof kdir, "%s/kernels", dir);
    int pc_files = 0;
    struct PcCount { int* n; } pcn = { &pc_files };
    tl_list_dir(kdir, kc_count_pc, &pcn);
    CHECK(!tl_file_info(cache, NULL, NULL) && pc_files > 0, "o arquivo único antigo saiu; %d kernel(s) com o próprio cache", pc_files);
    if (gpu_device_create_headless(&d, err, sizeof err)) {
        gpu_device_set_pipeline_cache(&d, cache);
        double t0 = tl_time_seconds();
        bool a = gpu_device_prepare_pipeline_groups(&d, v[0], g[0]); // unchanged: from its file
        double same = tl_time_seconds() - t0;
        _putenv("TLENDER_COLD_PIPES=1"); // the changed kernel compiles for real (the driver's own cache would answer)
        t0 = tl_time_seconds();
        bool b = gpu_device_prepare_pipeline_groups(&d, v[0], g[0] | ((g[0] & SVMG_RAMP) ? SVMG_CURVES : SVMG_RAMP));
        double changed = tl_time_seconds() - t0;
        _putenv("TLENDER_COLD_PIPES=");
        printf("  kernel que não mudou: %.2f s; kernel que mudou (um grupo a mais): %.2f s\n", same, changed);
        CHECK(a && b && same < 1.0 && changed > 2.0 * same, "só o kernel que mudou compila (%.2f s contra %.2f s)", changed, same);
        gpu_device_destroy(&d);
    }
    // An image at once: F12 while the scene's kernel compiles renders with a variant without nodes (the materials as
    // their constant Principled), then starts over with its own; the final image is the one of a job that waited.
    printf("kernels: imagem com materiais simplificados enquanto o kernel da cena compila\n");
    s.render.res_x = 160;
    s.render.res_y = 90;
    s.render.res_percent = 100;
    size_t px = 160 * 90;
    float* want = calloc(px * 4, sizeof(float));
    float* got = calloc(px * 4, sizeof(float));
    bool ok_ref = false, ok_simpl = false, saw_simpl = false, saw_image_early = false;
    if (gpu_device_create_headless(&d, err, sizeof err)) { // the reference: waits for its own kernel
        d.async_pipelines = true;
        _putenv("TLENDER_NO_SIMPLIFIED=1");
        GpuRenderJob* j = gpu_render_create(&d, &s, NULL, 16, err, sizeof err);
        while (j && gpu_render_step(j)) tl_sleep_seconds(0.001);
        if (j) gpu_render_read(j, want, NULL, NULL), gpu_render_free(j), ok_ref = true;
        _putenv("TLENDER_NO_SIMPLIFIED=");
        gpu_device_destroy(&d);
    }
    if (ok_ref && gpu_device_create_headless(&d, err, sizeof err)) {
        d.async_pipelines = true;
        _putenv("TLENDER_COLD_PIPES=1"); // the scene's kernel compiles for real (seconds): the simplified one renders first
        gpu_device_prepare_pipeline(&d, v[0] & ~2); // what the start-up warm-up has ready: the variant without nodes
        GpuRenderJob* j = gpu_render_create(&d, &s, NULL, 16, err, sizeof err);
        RenderStatus st;
        while (j && gpu_render_step(j)) {
            gpu_render_get_status(j, &st);
            if (st.simplified) saw_simpl = true;
            if (st.simplified && st.samples_done > 0) saw_image_early = true;
            tl_sleep_seconds(0.001);
        }
        _putenv("TLENDER_COLD_PIPES=");
        if (j) {
            gpu_render_get_status(j, &st);
            ok_simpl = !st.simplified && !st.cancelled;
            gpu_render_read(j, got, NULL, NULL);
            gpu_render_free(j);
        }
        gpu_device_destroy(&d);
    }
    double md = 0.0;
    for (size_t i = 0; ok_ref && ok_simpl && i < px * 3; i++) md = fmax(md, fabs(want[i] - got[i]));
    CHECK(saw_simpl && saw_image_early, "o F12 mostrou amostras com os materiais simplificados enquanto o kernel compilava");
    CHECK(ok_ref && ok_simpl && md < 1e-4, "e terminou com a imagem do próprio kernel (diferença máxima %g)", md);
    free(want);
    free(got);
    // the material changes: the hash is another, nothing known for it
    int more = nodetree_add_node(t, NODE_TEX_WAVE, -500, 0);
    bool linked = more >= 0 && bsdf >= 0 && nodetree_link(t, more, 0, bsdf, 7);
    int kv = -1;
    bool rc = false;
    uint32_t kg = 0;
    CHECK(linked && !gpu_kernel_index_find(cache, gpu_scene_program_hash(&s), &kv, &rc, &kg), "material mudado: o hash muda e não há kernel guardado para ele");
    scene_clear(&s);
    if (!getenv("TLENDER_KERNEL_CACHE_KEEP")) tl_remove_tree(dir);
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// kernel-cache-scene <arquivo.tlend>: the scene of the test above (six nodes into a Principled on every mesh), saved with
// the 3D view in Rendered: opened cold in the app it shows the simplified materials while its kernel compiles.
static int kernel_cache_scene_main(int argc, char** argv) {
    if (argc < 3) {
        printf("uso: tlender_tests kernel-cache-scene <arquivo.tlend>\n");
        return 1;
    }
    static Scene s;
    kc_scene(&s, 6);
    NodeTree* t = s.materials[s.material_count - 1].tree;
    int bsdf = -1;
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == NODE_BSDF_PRINCIPLED) bsdf = i;
    for (int i = 0, sock = 0; bsdf >= 0 && i < t->node_count && sock < 4; i++)
        if (i != bsdf && t->nodes[i].type != NODE_OUTPUT_MATERIAL && nodetree_link(t, i, 0, bsdf, sock == 0 ? 0 : sock + 1)) sock++;
    scene_evaluate(&s, -1);
    static View3D v;
    view3d_init(&v);
    v.shading = VP_RENDERED;
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, argv[2], err, sizeof err);
    printf("%s: %s\n", argv[2], ok ? "gravado" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

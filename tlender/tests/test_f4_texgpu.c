// The Texture Graph on the GPU (texgraph_gpu.h), included by test_f4_tex.c: every node type against the CPU's
// texgraph_eval_node (the largest difference and how many values differ by more than 1/1000), the wall graph's two
// outputs, a node sent to the CPU inside a GPU evaluation, the per-node hashes (an edit redoes only that node and the
// ones after it), the packed texels against the image cache's, and the benchmark (bench-texgraph-gpu).
#include "texgraph_gpu.h"

typedef struct F4gDiff {
    float max;
    double mean;
    size_t over, count; // values off by more than 1e-3
    int where;          // pixel of the largest
} F4gDiff;

static F4gDiff f4g_diff(const TexImage* a, const TexImage* b) {
    F4gDiff d = { 0 };
    d.where = -1;
    if (a->width != b->width || a->height != b->height || a->channels != b->channels || !a->data || !b->data) {
        d.max = 1e9f;
        return d;
    }
    size_t n = (size_t)a->width * a->height * a->channels;
    for (size_t i = 0; i < n; i++) {
        float e = fabsf(a->data[i] - b->data[i]);
        if (!(e == e)) e = 1e9f; // NaN
        d.mean += e;
        if (e > 1e-3f) d.over++;
        if (e > d.max) d.max = e, d.where = (int)(i / (size_t)a->channels);
    }
    d.count = n;
    d.mean /= (double)(n ? n : 1);
    return d;
}

// A node compared: CPU and GPU images of `node`. Returns the difference (max 1e9 when either failed).
static F4gDiff f4g_node(TexGraphGpu* g, uint64_t key, NodeTree* t, int node, int size, char* why, size_t cap) {
    TexGraphCtx ctx = { size, size, NULL, 3 };
    TexImage c = { 0 }, gi = { 0 };
    char e1[256] = "", e2[256] = "";
    F4gDiff d = { 1e9f };
    bool okc = texgraph_eval_node(t, node, &ctx, &c, e1, sizeof e1);
    bool okg = texgraph_gpu_eval(g, key, t, &ctx, &node, 1, NULL, e2, sizeof e2) && texgraph_gpu_read(g, key, node, &gi);
    if (okc && okg) d = f4g_diff(&c, &gi);
    snprintf(why, cap, "%s%s%s", okc ? "" : e1, okc && okg ? "" : " / ", okg ? "" : (e2[0] ? e2 : texgraph_gpu_error(g)));
    teximage_free(&c);
    teximage_free(&gi);
    return d;
}

// The sources of the filters: a gray height (Perlin x bricks), a color (a uniform color x Perlin) and a normal.
typedef struct F4gSrc {
    int gray, color, normal;
} F4gSrc;
static F4gSrc f4g_sources(NodeTree* t) {
    F4gSrc s;
    int perlin = nodetree_add_node(t, texnode_kernel_type("perlin_noise"), 0, 0);
    int bricks = nodetree_add_node(t, texnode_kernel_type("pattern_bricks"), 0, 200);
    s.gray = nodetree_add_node(t, TEXG_NODE_BLEND, 200, 0);
    t->nodes[s.gray].in[3][0] = TGBL_MULTIPLY;
    nodetree_link(t, perlin, 0, s.gray, 0);
    nodetree_link(t, bricks, 0, s.gray, 1);
    int uni = nodetree_add_node(t, TEXG_NODE_UNIFORM, 0, 400);
    t->nodes[uni].in[0][0] = 1.0f;
    t->nodes[uni].in[1][0] = 0.8f, t->nodes[uni].in[1][1] = 0.35f, t->nodes[uni].in[1][2] = 0.2f, t->nodes[uni].in[1][3] = 0.75f;
    s.color = nodetree_add_node(t, TEXG_NODE_BLEND, 200, 400);
    t->nodes[s.color].in[3][0] = TGBL_SCREEN;
    t->nodes[s.color].in[4][0] = 0.7f;
    nodetree_link(t, uni, 0, s.color, 1);
    nodetree_link(t, perlin, 0, s.color, 0);
    nodetree_link(t, bricks, 0, s.color, 2);
    s.normal = nodetree_add_node(t, texnode_kernel_type("normal_from_height"), 400, 0);
    f4t_set(t, s.normal, "strength", 4.0f);
    nodetree_link(t, s.gray, 0, s.normal, 0);
    return s;
}

static bool f4g_report(const char* what, F4gDiff d, const char* why, float tol_max, double tol_over) {
    double frac = d.count ? (double)d.over / (double)d.count : 1.0;
    bool ok = d.max < tol_max || (d.max < 1e8f && frac <= tol_over);
    printf("  %-34s dif. máx. %.2e (pixel %d), média %.1e, %.3f%% acima de 1e-3 %s%s\n", what, d.max >= 1e8f ? -1.0 : d.max, d.where,
           d.mean, frac * 100.0, ok ? "" : "  <-- ", why && why[0] ? why : "");
    return ok;
}

static void test_f4_gpu(void) {
    printf("I33: grafo de texturas na GPU contra a CPU\n");
    char err[256] = "";
    if (!g_gpu_ok) g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) {
        printf("  sem GPU (%s): pulado\n", err);
        return;
    }
    TexGraphGpu* g = texgraph_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
    F4T_CHECK(texgraph_gpu_ok(g), "GPU: avaliador criado (%s)", texgraph_gpu_error(g));
    if (!texgraph_gpu_ok(g)) {
        texgraph_gpu_destroy(g);
        return;
    }
    const int S = 256;
    static NodeTree t;
    char why[512];
    // 1. every kernel: procedurals and generators alone, filters on the color, the gray and (normal filters) the normal
    int bad = 0, done = 0, worst_i = -1;
    float worst = 0.0f;
    for (int i = 0; i < texgen_count(); i++) {
        const TexGenDef* k = texgen_def(i);
        for (int variant = 0; variant < (k->kind == TEXGEN_FILTER ? 2 : 1); variant++) {
            nodetree_init(&t);
            F4gSrc src = f4g_sources(&t);
            int n = nodetree_add_node(&t, texnode_kernel_type(k->id), 600, 0);
            bool normal_in = strcmp(k->id, "height_from_normal") == 0 || strcmp(k->id, "combine_normals") == 0;
            if (k->kind == TEXGEN_FILTER) nodetree_link(&t, normal_in ? src.normal : (variant ? src.gray : src.color), 0, n, 0);
            if (variant == 1 && strcmp(k->id, "slope_blur") == 0) f4t_set(&t, n, "source", 1.0f); // the slope of the image
            if (variant == 1 && strcmp(k->id, "mask_blur") == 0) f4t_set(&t, n, "invert", 1.0f);
            if (strcmp(k->id, "curves") == 0) t.nodes[n].in[texnode_param_socket(t.nodes[n].type, "p2")][1] = 0.72f;
            if (strcmp(k->id, "hsl") == 0) f4t_set(&t, n, "hue", 0.2f), f4t_set(&t, n, "saturation", 0.3f);
            if (strcmp(k->id, "levels") == 0) f4t_set(&t, n, "gamma", 1.7f);
            F4gDiff d = f4g_node(g, 1000 + (uint64_t)i * 2 + variant, &t, n, S, why, sizeof why);
            char what[96];
            snprintf(what, sizeof what, "%s%s", k->id, k->kind == TEXGEN_FILTER ? (normal_in ? " (normal)" : variant ? " (cinza)" : " (cor)") : "");
            // the GPU's sin / cos / exp / pow are not the C library's: values off by a few 1e-6; a value next to a
            // threshold (a cell border, a crack, a hard step) can fall on the other side at a few pixels
            if (!f4g_report(what, d, why, 2e-3f, 0.002)) bad++;
            if (d.max > worst && d.max < 1e8f) worst = d.max, worst_i = i;
            done++;
            if (normal_in) break;
        }
    }
    F4T_CHECK(bad == 0, "GPU: %d imagens de %d kernels iguais à CPU (dif. < 2e-3 ou <= 0,2%% dos valores; pior %s %.2e)", done - bad,
              texgen_count(), worst_i >= 0 ? texgen_def(worst_i)->id : "-", worst);
    // 2. the graph's own nodes: Uniform (gray / color) and Blend in every mode, with and without a mask
    bad = 0;
    for (int mode = 0; mode < TGBL_COUNT; mode++)
        for (int masked = 0; masked < 2; masked++) {
            nodetree_init(&t);
            F4gSrc src = f4g_sources(&t);
            int b = nodetree_add_node(&t, TEXG_NODE_BLEND, 600, 0);
            t.nodes[b].in[3][0] = (float)mode, t.nodes[b].in[4][0] = 0.65f;
            nodetree_link(&t, src.gray, 0, b, 0);
            nodetree_link(&t, masked ? src.color : src.normal, 0, b, 1);
            if (masked) nodetree_link(&t, src.normal, 0, b, 2);
            F4gDiff d = f4g_node(g, 5000 + (uint64_t)mode * 2 + masked, &t, b, S, why, sizeof why);
            char what[64];
            snprintf(what, sizeof what, "misturar modo %d%s", mode, masked ? " com máscara" : "");
            if (!f4g_report(what, d, why, 1e-5f, 0.0)) bad++;
        }
    F4T_CHECK(bad == 0, "GPU: Misturar nos %d modos, com e sem máscara, igual à CPU (dif. < 1e-5)", TGBL_COUNT);
    // 3. the wall (the I33 graph): both outputs, whole, at 256 and 1024 (more levels of the blur)
    int oc, on;
    f4t_build_wall(&t, &oc, &on);
    for (int sz = 256; sz <= 1024; sz *= 4) {
        TexGraphCtx ctx = { sz, sz, NULL, 0 };
        int outs[2] = { oc, on };
        bool ok = texgraph_gpu_eval(g, 7, &t, &ctx, outs, 2, NULL, err, sizeof err);
        TexImage c = { 0 }, gi = { 0 };
        float mx = 0;
        for (int k = 0; k < 2 && ok; k++) {
            ok = texgraph_eval_node(&t, outs[k], &ctx, &c, err, sizeof err) && texgraph_gpu_read(g, 7, outs[k], &gi);
            F4gDiff d = ok ? f4g_diff(&c, &gi) : (F4gDiff){ 1e9f };
            mx = d.max > mx ? d.max : mx;
            teximage_free(&c), teximage_free(&gi);
        }
        F4T_CHECK(ok && mx < 2e-3f, "GPU: o grafo da parede %dx%d (cor e normal) igual à CPU: dif. máx. %.2e (%s)", sz, sz, mx, err);
    }
    // 4. the hashes: the same graph again runs nothing; an edit of Levels redoes it and what comes after it
    TexGraphCtx c256 = { 256, 256, NULL, 0 };
    int outs[2] = { oc, on };
    TexGraphGpuStats st;
    texgraph_gpu_eval(g, 8, &t, &c256, outs, 2, NULL, err, sizeof err);
    texgraph_gpu_eval(g, 8, &t, &c256, outs, 2, NULL, err, sizeof err);
    texgraph_gpu_stats(g, &st);
    F4T_CHECK(st.nodes_run == 0 && st.dispatches == 0, "GPU: grafo parado: %d nodes refeitos, %d despachos (%d reaproveitados)", st.nodes_run,
              st.dispatches, st.nodes_reused);
    int levels = -1;
    for (int i = 0; i < t.node_count; i++)
        if (texnode_kernel(t.nodes[i].type) && strcmp(texnode_kernel(t.nodes[i].type)->id, "levels") == 0) levels = i;
    f4t_set(&t, levels, "in_high", 0.7f);
    texgraph_gpu_eval(g, 8, &t, &c256, outs, 2, NULL, err, sizeof err);
    texgraph_gpu_stats(g, &st);
    // Levels, the multiply after it, the normal, the copy by mask and the two outputs; not Perlin, bricks, the blur
    F4T_CHECK(st.nodes_run == 6, "GPU: Níveis editado: %d nodes refeitos (Níveis, Multiplicar, Normal, Misturar, 2 Saídas = 6)", st.nodes_run);
    {
        TexImage c = { 0 }, gi = { 0 };
        bool ok = texgraph_eval_node(&t, on, &c256, &c, err, sizeof err) && texgraph_gpu_read(g, 8, on, &gi);
        F4gDiff d = ok ? f4g_diff(&c, &gi) : (F4gDiff){ 1e9f };
        F4T_CHECK(d.max < 2e-3f, "GPU: depois da edição a normal segue a CPU (dif. %.2e)", d.max);
        teximage_free(&c), teximage_free(&gi);
    }
    // 5. a node the GPU does not do goes to the CPU inside the evaluation
    texgraph_gpu_force_cpu(g, "blur");
    {
        TexImage c = { 0 }, gi = { 0 };
        bool ok = texgraph_gpu_eval(g, 9, &t, &c256, outs, 2, NULL, err, sizeof err) && texgraph_gpu_read(g, 9, on, &gi) &&
                  texgraph_eval_node(&t, on, &c256, &c, err, sizeof err);
        texgraph_gpu_stats(g, &st);
        F4gDiff d = ok ? f4g_diff(&c, &gi) : (F4gDiff){ 1e9f };
        F4T_CHECK(ok && st.nodes_cpu == 1 && texgraph_gpu_warning(g)[0] && d.max < 2e-3f,
                  "GPU: Desfoque forçado na CPU: %d node na CPU, aviso \"%s\", normal igual (dif. %.2e)", st.nodes_cpu, texgraph_gpu_warning(g), d.max);
        teximage_free(&c), teximage_free(&gi);
    }
    texgraph_gpu_force_cpu(g, NULL);
    // 6. packed texels: RGBA8 the image cache's (the 16-bit provider's samples to 8 bits, color times alpha); RGBA16
    {
        int packs[2] = { KIMG_FORMAT_RGBA8, KIMG_FORMAT_RGBA16 };
        bool ok = texgraph_gpu_eval(g, 10, &t, &c256, outs, 2, packs, err, sizeof err);
        TexImage c = { 0 };
        ok = ok && texgraph_eval_node(&t, oc, &c256, &c, err, sizeof err);
        uint32_t* w = malloc(sizeof(uint32_t) * 256 * 256 * 2);
        int off8 = 0, off16 = 0;
        ok = ok && w && texgraph_gpu_read_packed(g, 10, oc, w, 256 * 256);
        for (int i = 0; ok && i < 256 * 256; i++) {
            const float* p = c.data + (size_t)i * c.channels;
            float v[4] = { p[0], c.channels > 1 ? p[1] : p[0], c.channels > 1 ? p[2] : p[0], c.channels >= 4 ? p[3] : 1.0f };
            uint32_t q[4];
            for (int k = 0; k < 4; k++) q[k] = ((uint32_t)((v[k] < 0 ? 0 : v[k] > 1 ? 1 : v[k]) * 65535.0f + 0.5f) * 255u + 32767u) / 65535u;
            if (q[3] < 255)
                for (int k = 0; k < 3; k++) q[k] = (q[k] * q[3] + 127) / 255;
            uint32_t want = q[0] | q[1] << 8 | q[2] << 16 | q[3] << 24;
            for (int k = 0; k < 4; k++) off8 += abs((int)((w[i] >> (8 * k)) & 255u) - (int)((want >> (8 * k)) & 255u)) > 1;
        }
        TexImage nn = { 0 };
        ok = ok && texgraph_eval_node(&t, on, &c256, &nn, err, sizeof err) && texgraph_gpu_read_packed(g, 10, on, w, 256 * 256 * 2);
        for (int i = 0; ok && i < 256 * 256; i++)
            for (int k = 0; k < 3; k++) {
                float v = nn.data[(size_t)i * 3 + k];
                uint32_t want = (uint32_t)((v < 0 ? 0 : v > 1 ? 1 : v) * 65535.0f + 0.5f);
                uint32_t got = (w[i * 2 + k / 2] >> (16 * (k & 1))) & 65535u;
                off16 += abs((int)got - (int)want) > 64; // 1e-3
            }
        TexGraphGpuPacked pk;
        bool have = texgraph_gpu_packed(g, 10, on, &pk);
        F4T_CHECK(ok && off8 == 0 && off16 == 0 && have && pk.format == KIMG_FORMAT_RGBA16 && pk.bytes == 256 * 256 * 8,
                  "GPU: saídas empacotadas: cor RGBA8 igual à do cache (%d canais fora de 1 degrau), normal RGBA16 (%d fora de 1e-3), %d bytes",
                  off8, off16, have ? (int)pk.bytes : 0);
        free(w);
        teximage_free(&c), teximage_free(&nn);
    }
    texgraph_gpu_destroy(g);
}

// tlender_tests bench-texgraph-gpu [tamanho...]: the wall on the GPU per size: everything, then animated (Perlin's
// contrast changing every frame: Perlin and everything after it), then only the color at the end (the uniform color)
static int bench_texgraph_gpu(int argc, char** argv) {
    char err[256] = "";
    if (!test_gpu_device(err, sizeof err)) {
        printf("bench-texgraph-gpu: sem GPU (%s)\n", err);
        return 1;
    }
    TexGraphGpu* g = texgraph_gpu_create(g_gpu.gpu, g_gpu.device, g_gpu.queue, g_gpu.family);
    if (!texgraph_gpu_ok(g)) {
        printf("bench-texgraph-gpu: %s\n", texgraph_gpu_error(g));
        return 1;
    }
    // the default budget (2 GB), as in the program
    static NodeTree t;
    int oc, on;
    if (!f4t_build_wall(&t, &oc, &on)) return 1;
    int perlin = 0, uni = -1;
    for (int i = 0; i < t.node_count; i++)
        if (t.nodes[i].type == TEXG_NODE_UNIFORM) uni = i;
    int sizes[8] = { 1024, 2048, 4096, 8192 }, ns = 4;
    if (argc > 2) {
        ns = 0;
        for (int i = 2; i < argc && ns < 8; i++) sizes[ns++] = atoi(argv[i]);
    }
    int outs[2] = { oc, on }, packs[2] = { KIMG_FORMAT_RGBA8, KIMG_FORMAT_RGBA16 };
    { // the pipelines (made on first use)
        TexGraphCtx w = { 256, 256, NULL, 0 };
        double t0 = tl_time_seconds();
        texgraph_gpu_eval(g, 1, &t, &w, outs, 2, packs, err, sizeof err);
        texgraph_gpu_wait(g);
        printf("bench-texgraph-gpu: pipelines e primeira avaliação 256: %.1f ms\n", (tl_time_seconds() - t0) * 1000.0);
        texgraph_gpu_forget(g, 1);
    }
    int csock = texnode_param_socket(t.nodes[perlin].type, "contrast");
    for (int k = 0; k < ns; k++) {
        TexGraphCtx ctx = { sizes[k], sizes[k], NULL, 0 };
        TexGraphGpuStats st;
        double t0 = tl_time_seconds();
        bool ok = texgraph_gpu_eval(g, 2, &t, &ctx, outs, 2, packs, err, sizeof err);
        texgraph_gpu_wait(g);
        double wall = (tl_time_seconds() - t0) * 1000.0;
        texgraph_gpu_stats(g, &st);
        printf("bench-texgraph-gpu: %d x %d inteiro: GPU %.2f ms (relógio %.1f ms, %d despachos, %d nodes)%s%s\n", sizes[k], sizes[k], st.gpu_ms, wall,
               st.dispatches, st.nodes_run, ok ? "" : " FALHOU: ", ok ? "" : err);
        for (int mode = 0; mode < 2; mode++) {
            double gsum = 0, csum = 0, gmax = 0;
            int frames = 12, run = 0;
            for (int f = 0; f < frames; f++) {
                if (mode == 0) t.nodes[perlin].in[csock][0] = 0.02f * (float)(f + 1);
                else t.nodes[uni].in[1][0] = 0.3f + 0.04f * (float)f;
                ok = texgraph_gpu_eval(g, 2, &t, &ctx, outs, 2, packs, err, sizeof err);
                texgraph_gpu_wait(g);
                texgraph_gpu_stats(g, &st);
                gsum += st.gpu_ms, csum += st.cpu_ms, run = st.nodes_run;
                gmax = st.gpu_ms > gmax ? st.gpu_ms : gmax;
            }
            printf("bench-texgraph-gpu: %d x %d animado (%s): GPU %.2f ms por quadro (máx. %.2f), CPU %.2f ms, %d nodes refeitos, pool %.0f MB, guardados %.0f MB\n", sizes[k], sizes[k],
                   mode == 0 ? "Perlin e o que vem depois" : "só a cor uniforme", gsum / frames, gmax, csum / frames, run, (double)st.pool_bytes / 1048576.0, (double)st.kept_bytes / 1048576.0);
        }
        t.nodes[perlin].in[csock][0] = 0.0f;
        texgraph_gpu_forget(g, 2);
        texgraph_gpu_trim(g, 0);
    }
    texgraph_gpu_destroy(g);
    return 0;
}

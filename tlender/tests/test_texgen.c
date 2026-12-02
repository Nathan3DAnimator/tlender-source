// Generators, procedurals and filters (texgen*.c): every definition finite, in range and deterministic; ids unique;
// procedurals tileable in UV and seamless in triplanar; filters' properties (blur keeps the mean, identities,
// normal <-> height); generators against their maps. bench-texgen: ms per definition at 2K and 4K.
// Included by test_core.c.
#include "texgen.h"

static void tg_fill_maps(MeshMapSet* ms, int W, int H) {
    // synthetic maps: AO falls toward the bottom, curvature a sine, position = (u, v, 0.5 + 0.2 sin), normal tilted
    for (int t = 0; t < MESHMAP_COUNT; t++) teximage_alloc(&ms->map[t], W, H, meshmaps_channels((MeshMapType)t));
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            float u = (x + 0.5f) / W, v = (y + 0.5f) / H;
            size_t p = (size_t)y * W + x;
            ms->map[MESHMAP_AO].data[p] = 0.3f + 0.7f * v;
            ms->map[MESHMAP_CURVATURE].data[p] = 0.5f + 0.4f * sinf(u * 12.566f);
            ms->map[MESHMAP_THICKNESS].data[p] = u;
            ms->map[MESHMAP_HEIGHT].data[p] = 0.5f;
            ms->map[MESHMAP_OPACITY].data[p] = (u > 0.2f && u < 0.8f && v > 0.2f && v < 0.8f) ? 1.0f : 0.0f;
            float* q = ms->map[MESHMAP_POSITION].data + p * 3;
            q[0] = u, q[1] = v, q[2] = 0.5f + 0.2f * sinf(u * 6.283f);
            vec3 n = v3_norm(v3(sinf(u * 3.0f) * 0.5f, 0.2f, 1.0f - v));
            float* w = ms->map[MESHMAP_WORLD_NORMAL].data + p * 3;
            w[0] = n.x * 0.5f + 0.5f, w[1] = n.y * 0.5f + 0.5f, w[2] = n.z * 0.5f + 0.5f;
            float* nn = ms->map[MESHMAP_NORMAL].data + p * 3;
            nn[0] = 0.5f, nn[1] = 0.5f, nn[2] = 1.0f;
            float* id = ms->map[MESHMAP_ID].data + p * 3;
            id[0] = u, id[1] = v, id[2] = 0;
            float* b = ms->map[MESHMAP_BENT_NORMAL].data + p * 3;
            b[0] = w[0], b[1] = w[1], b[2] = w[2];
        }
}

static void tg_src_image(TexImage* im, int W, int H, int ch) {
    teximage_alloc(im, W, H, ch);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            for (int c = 0; c < ch; c++) {
                float u = (x + 0.5f) / W, v = (y + 0.5f) / H;
                im->data[((size_t)y * W + x) * ch + c] =
                    0.5f + 0.25f * sinf(6.2831853f * (u * (c + 1) + v)) + 0.2f * cosf(6.2831853f * 3.0f * v + c);
            }
}

static double tg_mean(const TexImage* im, int c) {
    double s = 0;
    for (size_t p = 0; p < (size_t)im->width * im->height; p++) s += im->data[p * im->channels + c];
    return s / ((double)im->width * im->height);
}

static void test_texgen_table(void) {
    printf("\n[geradores e procedurais: tabela, todos finitos, no intervalo e determinísticos]\n");
    int n = texgen_count(), gens = 0, procs = 0, filts = 0;
    int dup = 0;
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (strcmp(texgen_def(i)->id, texgen_def(j)->id) == 0) dup++;
    CHECK(dup == 0, "ids únicos (%d repetidos)", dup);
    MeshMapSet ms = { 0 };
    tg_fill_maps(&ms, 96, 96);
    TexImage src3 = { 0 }, src1 = { 0 };
    tg_src_image(&src3, 96, 96, 3);
    tg_src_image(&src1, 96, 96, 1);
    int bad_range = 0, bad_det = 0, bad_seed = 0, bad_err = 0;
    for (int i = 0; i < n; i++) {
        const TexGenDef* d = texgen_def(i);
        gens += d->kind == TEXGEN_GENERATOR, procs += d->kind == TEXGEN_PROCEDURAL, filts += d->kind == TEXGEN_FILTER;
        CHECK(texgen_find(d->id) == d, "texgen_find(%s)", d->id);
        int pdup = 0;
        for (int a = 0; a < d->param_count; a++)
            for (int b = a + 1; b < d->param_count; b++)
                if (strcmp(d->params[a].id, d->params[b].id) == 0) pdup++;
        CHECK(pdup == 0, "%s: parâmetros com ids únicos", d->id);
        float p[4 * 32];
        texgen_params_default(d, p);
        for (int a = 0; a < d->param_count; a++)
            if (d->params[a].type == TGP_FLOAT || d->params[a].type == TGP_INT)
                CHECK(p[4 * a] >= d->params[a].min && p[4 * a] <= d->params[a].max, "%s.%s: padrão no intervalo", d->id,
                      d->params[a].id);
        for (int srcs = 0; srcs < (d->kind == TEXGEN_FILTER ? 2 : 1); srcs++) {
            TexGenInput in = { 96, 96, &ms, srcs ? &src1 : &src3, 7u, 1.0f, false };
            TexImage a = { 0 }, b = { 0 }, c = { 0 };
            char err[256] = "";
            bool ok = texgen_eval(d, p, &in, &a, err, sizeof err) && texgen_eval(d, p, &in, &b, err, sizeof err);
            in.seed = 8u;
            ok = ok && texgen_eval(d, p, &in, &c, err, sizeof err);
            if (!ok) {
                bad_err++;
                printf("  %s: erro %s\n", d->id, err);
                continue;
            }
            int expect_ch = d->out_channels == 4 ? in.src->channels : d->out_channels;
            CHECK(a.channels == expect_ch, "%s: %d canais (esperados %d)", d->id, a.channels, expect_ch);
            size_t cnt = (size_t)a.width * a.height * a.channels;
            bool range = true;
            for (size_t k = 0; k < cnt; k++) {
                float v = a.data[k];
                if (!(v == v) || v < -1e-5f || v > 1.0f + 1e-5f) range = false;
            }
            if (!range && strcmp(d->id, "sharpen") != 0) {
                bad_range++;
                printf("  %s: fora de 0..1 ou não finito\n", d->id);
            }
            if (memcmp(a.data, b.data, sizeof(float) * cnt) != 0) {
                bad_det++;
                printf("  %s: não determinístico\n", d->id);
            }
            if (d->kind == TEXGEN_PROCEDURAL && memcmp(a.data, c.data, sizeof(float) * cnt) == 0) {
                const char* fixed[] = { "pattern_checker", "pattern_waves", "pattern_weave", "pattern_stripes", "pattern_dots", "pattern_hexagon",
                                        "gradient_linear", "gradient_radial", "gradient_angular", "gradient_mirror" };
                bool is_fixed = false;
                for (size_t f = 0; f < sizeof fixed / sizeof fixed[0]; f++) is_fixed |= strcmp(fixed[f], d->id) == 0;
                if (!is_fixed) {
                    bad_seed++;
                    printf("  %s: a semente não muda nada\n", d->id);
                }
            }
            teximage_free(&a), teximage_free(&b), teximage_free(&c);
        }
    }
    printf("  %d definições: %d geradores, %d procedurais, %d filtros\n", n, gens, procs, filts);
    CHECK(gens >= 14 && procs >= 30 && filts >= 18, "cobertura da tabela (%d / %d / %d)", gens, procs, filts);
    CHECK(bad_err == 0, "todas avaliam (%d erros)", bad_err);
    CHECK(bad_range == 0, "todas finitas e em 0..1 (%d)", bad_range);
    CHECK(bad_det == 0, "todas determinísticas (%d)", bad_det);
    CHECK(bad_seed == 0, "a semente muda os procedurais aleatórios (%d)", bad_seed);
    const TexGenDef* d = texgen_find("perlin_noise");
    CHECK(d && texgen_param_index(d, "roughness") == 2 && texgen_param_index(d, "nada") == -1, "texgen_param_index");
    CHECK(texgen_find("nada") == NULL, "id desconhecido = NULL");
    teximage_free(&src3), teximage_free(&src1);
    meshmaps_free(&ms);
}

// Tileable, exactly: f(u + 1, v) = f(u, v) = f(u, v + 1) at random points (texgen_sample evaluates past the square),
// and texgen_sample = the pixels of texgen_eval. Triplanar: two pixels with the same position and normal get the same
// value.
static void test_texgen_tiling(void) {
    printf("\n[procedurais: repetição sem costura em UV, triplanar sem costura]\n");
    int n = texgen_count(), W = 128, H = 128, bad = 0, bad_tri = 0, bad_sample = 0;
    MeshMapSet ms = { 0 };
    tg_fill_maps(&ms, W, H);
    for (int y = 0; y < H; y++)
        for (int x = W / 2; x < W; x++)
            for (int t = 0; t < MESHMAP_COUNT; t++) {
                int ch = ms.map[t].channels;
                memcpy(ms.map[t].data + ((size_t)y * W + x) * ch, ms.map[t].data + ((size_t)y * W + (W - 1 - x)) * ch, sizeof(float) * ch);
            }
    for (int i = 0; i < n; i++) {
        const TexGenDef* d = texgen_def(i);
        if (d->kind != TEXGEN_PROCEDURAL) continue;
        float p[4 * 32];
        texgen_params_default(d, p);
        TexGenInput in = { W, H, &ms, NULL, 3u, 1.0f, false };
        TexImage a = { 0 };
        char err[128];
        if (!texgen_eval(d, p, &in, &a, err, sizeof err)) continue;
        float worst_s = 0.0f;
        for (int k = 0; k < 64; k++) {
            int x = (k * 37) % W, y = (k * 53 + 11) % H;
            worst_s = fmaxf(worst_s, fabsf(texgen_sample(d, p, &in, (x + 0.5f) / W, (y + 0.5f) / H) - a.data[y * W + x]));
        }
        if (worst_s > 1e-6f) bad_sample++, printf("  %s: texgen_sample difere do pixel (%.6f)\n", d->id, worst_s);
        if (strncmp(d->id, "gradient_", 9) != 0) {
            double mean = 0.0;
            float worst = 0.0f;
            uint32_t h = 12345u;
            for (int k = 0; k < 2000; k++) {
                h = h * 1664525u + 1013904223u;
                float u = (float)(h >> 8) / 16777216.0f;
                h = h * 1664525u + 1013904223u;
                float v = (float)(h >> 8) / 16777216.0f;
                float f0 = texgen_sample(d, p, &in, u, v);
                float f1 = texgen_sample(d, p, &in, u + 1.0f, v), f2 = texgen_sample(d, p, &in, u, v + 1.0f);
                float f3 = texgen_sample(d, p, &in, u - 1.0f, v - 1.0f);
                float dv = fmaxf(fmaxf(fabsf(f1 - f0), fabsf(f2 - f0)), fabsf(f3 - f0));
                mean += dv, worst = fmaxf(worst, dv);
            }
            mean /= 2000.0;
            if (mean > 2e-3 || worst > 0.5f) bad++, printf("  %s: não repete no quadrado (média %.5f, pior %.4f)\n", d->id, mean, worst);
        }
        // triplanar: same position + normal = same value
        in.triplanar = true;
        if (strncmp(d->id, "gradient_", 9) == 0) { // gradients are in UV only
            teximage_free(&a);
            continue;
        }
        if (texgen_eval(d, p, &in, &a, err, sizeof err)) {
            float worst = 0.0f;
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W / 2; x++) worst = fmaxf(worst, fabsf(a.data[y * W + x] - a.data[y * W + W - 1 - x]));
            if (worst > 1e-5f) {
                bad_tri++;
                printf("  %s: triplanar depende da UV (%.5f)\n", d->id, worst);
            }
        }
        teximage_free(&a);
    }
    CHECK(bad == 0, "procedurais repetem sem costura no quadrado UV (%d com costura)", bad);
    CHECK(bad_sample == 0, "texgen_sample = texgen_eval (%d)", bad_sample);
    CHECK(bad_tri == 0, "triplanar só depende da posição e da normal (%d)", bad_tri);
    meshmaps_free(&ms);
}

static void test_texgen_filters(void) {
    printf("\n[filtros: desfoque conserva a média, identidades, normal <-> altura, combinar normais]\n");
    int W = 128, H = 128;
    TexImage src = { 0 }, out = { 0 }, out2 = { 0 };
    tg_src_image(&src, W, H, 3);
    char err[128];
    TexGenInput in = { W, H, NULL, &src, 1u, 1.0f, false };
    float p[4 * 32];
    const TexGenDef* d = texgen_find("blur");
    texgen_params_default(d, p);
    p[0] = 12.0f;
    CHECK(texgen_eval(d, p, &in, &out, err, sizeof err), "desfoque avaliou");
    double dm = 0;
    for (int c = 0; c < 3; c++) dm = fmax(dm, fabs(tg_mean(&out, c) - tg_mean(&src, c)));
    CHECK(dm < 1e-5, "desfoque conserva a média (%.2e)", dm);
    double var0 = 0, var1 = 0, m0 = tg_mean(&src, 0), m1 = tg_mean(&out, 0);
    for (size_t k = 0; k < (size_t)W * H; k++) {
        var0 += (src.data[k * 3] - m0) * (src.data[k * 3] - m0);
        var1 += (out.data[k * 3] - m1) * (out.data[k * 3] - m1);
    }
    CHECK(var1 < var0 * 0.9, "desfoque suaviza (variância %.3f -> %.3f)", var0, var1);
    // identities
    const char* ident[] = { "levels", "curves", "clamp", "hsl" };
    for (int k = 0; k < 4; k++) {
        d = texgen_find(ident[k]);
        texgen_params_default(d, p);
        texgen_eval(d, p, &in, &out, err, sizeof err);
        float worst = 0;
        for (size_t q = 0; q < (size_t)W * H * 3; q++) worst = fmaxf(worst, fabsf(out.data[q] - src.data[q]));
        CHECK(worst < 2e-3f, "%s com os padrões = identidade (%.4f)", ident[k], worst);
    }
    d = texgen_find("invert");
    texgen_eval(d, NULL, &in, &out, err, sizeof err);
    TexGenInput in2 = in;
    in2.src = &out;
    texgen_eval(d, NULL, &in2, &out2, err, sizeof err);
    float worst = 0;
    for (size_t q = 0; q < (size_t)W * H * 3; q++) worst = fmaxf(worst, fabsf(out2.data[q] - src.data[q]));
    CHECK(worst < 1e-6f, "inverter duas vezes = identidade");
    d = texgen_find("posterize");
    texgen_params_default(d, p);
    texgen_eval(d, p, &in, &out, err, sizeof err);
    int off = 0;
    for (size_t q = 0; q < (size_t)W * H * 3; q++) {
        float v = out.data[q] * 3.0f;
        if (fabsf(v - floorf(v + 0.5f)) > 1e-4f) off++;
    }
    CHECK(off == 0, "posterizar em 4 níveis dá só 0, 1/3, 2/3, 1 (%d fora)", off);

    // normal from height: flat = up; a ramp in u tilts toward -X; height from normal gives the height back
    TexImage h = { 0 };
    teximage_alloc(&h, W, H, 1);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            h.data[y * W + x] = 0.5f + 0.25f * sinf(6.2831853f * (x + 0.5f) / W) * cosf(6.2831853f * 2.0f * (y + 0.5f) / H);
    in.src = &h;
    d = texgen_find("normal_from_height");
    texgen_params_default(d, p);
    CHECK(texgen_eval(d, p, &in, &out, err, sizeof err) && out.channels == 3, "normal a partir da altura avaliou");
    // at x = 0 (u ~ 0) the slope in u is positive: the normal leans to -X
    CHECK(out.data[(size_t)(H / 8 * 0) * W * 3 + 0] < 0.5f, "a normal se inclina contra a subida (%.3f)", out.data[0]);
    TexImage hb = { 0 };
    in2 = in;
    in2.src = &out;
    d = texgen_find("height_from_normal");
    texgen_params_default(d, p);
    CHECK(texgen_eval(d, p, &in2, &hb, err, sizeof err), "altura a partir da normal avaliou");
    double sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
    int N = W * H;
    for (int k = 0; k < N; k++) {
        double a = h.data[k], b = hb.data[k];
        sx += a, sy += b, sxx += a * a, syy += b * b, sxy += a * b;
    }
    double corr = (N * sxy - sx * sy) / sqrt((N * sxx - sx * sx) * (N * syy - sy * sy));
    printf("  altura -> normal -> altura: correlação %.5f\n", corr);
    CHECK(corr > 0.995, "altura -> normal -> altura devolve a altura (correlação %.5f)", corr);

    // combine normals: with a flat baked normal, the layer's normal comes out unchanged
    MeshMapSet ms = { 0 };
    tg_fill_maps(&ms, W, H);
    in2.maps = &ms;
    d = texgen_find("combine_normals");
    texgen_params_default(d, p);
    texgen_eval(d, p, &in2, &out2, err, sizeof err);
    worst = 0;
    for (size_t q = 0; q < (size_t)W * H * 3; q++) worst = fmaxf(worst, fabsf(out2.data[q] - out.data[q]));
    CHECK(worst < 1e-3f, "combinar com a normal assada plana = a normal da camada (%.5f)", worst);

    // a source of another size is resampled
    in.src = &src;
    in.width = 64, in.height = 64;
    d = texgen_find("blur");
    texgen_params_default(d, p);
    CHECK(texgen_eval(d, p, &in, &out, err, sizeof err) && out.width == 64, "filtro numa saída de outro tamanho");
    CHECK(!texgen_eval(d, p, &(TexGenInput){ 64, 64, NULL, NULL, 0, 1, false }, &out, err, sizeof err) && err[0],
          "filtro sem imagem: erro");
    meshmaps_free(&ms);
    teximage_free(&src), teximage_free(&out), teximage_free(&out2), teximage_free(&h), teximage_free(&hb);
}

static float tg_at(const TexImage* im, float u, float v) {
    int x = (int)(u * im->width), y = (int)(v * im->height);
    return im->data[(size_t)y * im->width + x];
}

static void test_texgen_generators(void) {
    printf("\n[geradores: respondem aos mapas]\n");
    int W = 128, H = 128;
    MeshMapSet ms = { 0 };
    tg_fill_maps(&ms, W, H);
    TexGenInput in = { W, H, &ms, NULL, 5u, 1.0f, false };
    TexImage o = { 0 };
    char err[128];
    float p[4 * 32];
    const TexGenDef* d = texgen_find("ambient_occlusion");
    texgen_params_default(d, p);
    texgen_eval(d, p, &in, &o, err, sizeof err);
    CHECK(tg_at(&o, 0.5f, 0.05f) > tg_at(&o, 0.5f, 0.95f), "gerador de AO: mais onde a oclusão é maior");
    d = texgen_find("position_gradient");
    texgen_params_default(d, p);
    p[0] = 0; // X
    texgen_eval(d, p, &in, &o, err, sizeof err);
    CHECK(fabsf(tg_at(&o, 0.25f, 0.5f) - 0.25f) < 0.01f && fabsf(tg_at(&o, 0.75f, 0.5f) - 0.75f) < 0.01f,
          "gradiente 3D em X = a posição (%.3f, %.3f)", tg_at(&o, 0.25f, 0.5f), tg_at(&o, 0.75f, 0.5f));
    d = texgen_find("curvature");
    texgen_params_default(d, p);
    texgen_eval(d, p, &in, &o, err, sizeof err);
    // curvature = 0.5 + 0.4 sin(4 pi u): convex at u = 1/8, concave at 3/8
    CHECK(tg_at(&o, 0.125f, 0.5f) > 0.9f && tg_at(&o, 0.375f, 0.5f) < 0.01f, "curvatura convexa: bordas sim, cavidades não");
    d = texgen_find("metal_edge_wear");
    texgen_params_default(d, p);
    texgen_eval(d, p, &in, &o, err, sizeof err);
    double convex = 0, concave = 0;
    for (int y = 0; y < H; y++) convex += tg_at(&o, 0.125f, (y + 0.5f) / H), concave += tg_at(&o, 0.375f, (y + 0.5f) / H);
    CHECK(convex > concave + 10.0, "desgaste de borda nas bordas convexas (%.1f contra %.1f)", convex, concave);
    d = texgen_find("uv_border");
    texgen_params_default(d, p);
    p[0] = 8;
    texgen_eval(d, p, &in, &o, err, sizeof err);
    // island 0.2..0.8: at its border 1, 4 px in 0.5ish, 20 px in 0
    float b0 = o.data[64 * W + 26], b4 = o.data[64 * W + 30], b20 = o.data[64 * W + 50];
    CHECK(b0 > 0.9f && b4 > 0.3f && b4 < 0.7f && b20 == 0.0f, "distância da borda de UV (%.2f, %.2f, %.2f)", b0, b4, b20);
    d = texgen_find("dust");
    texgen_params_default(d, p);
    p[4 * 5] = 0.0f; // no grunge
    texgen_eval(d, p, &in, &o, err, sizeof err);
    // the synthetic normal faces +Z at the bottom rows (z = 1 - v) and turns away at the top
    CHECK(tg_at(&o, 0.5f, 0.02f) > tg_at(&o, 0.5f, 0.98f), "poeira nas faces para cima");
    // missing maps: neutral, no failure
    TexGenInput none = { 64, 64, NULL, NULL, 1u, 1.0f, false };
    d = texgen_find("mask_builder");
    texgen_params_default(d, p);
    CHECK(texgen_eval(d, p, &none, &o, err, sizeof err), "gerador sem mapas usa neutros");
    teximage_free(&o);
    meshmaps_free(&ms);
}

static void test_texgen_all(void) {
    test_texgen_table();
    test_texgen_tiling();
    test_texgen_filters();
    test_texgen_generators();
}

// bench-texgen [size...]: each definition at 2K and 4K (ms), with the maps of a synthetic bake.
static int bench_texgen(int argc, char** argv) {
    int sizes[4] = { 2048, 4096 }, ns = 2;
    if (argc > 2) {
        ns = 0;
        for (int i = 2; i < argc && ns < 4; i++) sizes[ns++] = atoi(argv[i]);
    }
    printf("bench-texgen: %d threads\n", tl_pool_threads());
    printf("  %-26s", "id");
    for (int k = 0; k < ns; k++) printf(" %7d px", sizes[k]);
    printf("\n");
    MeshMapSet ms[4];
    TexImage src[4];
    memset(ms, 0, sizeof ms);
    memset(src, 0, sizeof src);
    for (int k = 0; k < ns; k++) {
        tg_fill_maps(&ms[k], sizes[k], sizes[k]);
        tg_src_image(&src[k], sizes[k], sizes[k], 3);
    }
    double worst2k = 0;
    const char* worst_id = "";
    for (int i = 0; i < texgen_count(); i++) {
        const TexGenDef* d = texgen_def(i);
        float p[4 * 32];
        texgen_params_default(d, p);
        printf("  %-26s", d->id);
        for (int k = 0; k < ns; k++) {
            TexGenInput in = { sizes[k], sizes[k], &ms[k], &src[k], 1u, 1.0f, false };
            TexImage o = { 0 };
            char err[128];
            texgen_eval(d, p, &in, &o, err, sizeof err); // allocation outside the timing
            double best = 1e9;
            for (int rep = 0; rep < 3; rep++) {
                double t = tl_time_seconds();
                texgen_eval(d, p, &in, &o, err, sizeof err);
                best = fmin(best, tl_time_seconds() - t);
            }
            printf(" %8.1f ms", best * 1000.0);
            if (sizes[k] == 2048 && best > worst2k) worst2k = best, worst_id = d->id;
            teximage_free(&o);
        }
        if (d->kind == TEXGEN_PROCEDURAL) { // triplanar at the first size
            TexGenInput in = { sizes[0], sizes[0], &ms[0], NULL, 1u, 1.0f, true };
            TexImage o = { 0 };
            char err[128];
            texgen_eval(d, p, &in, &o, err, sizeof err);
            double t = tl_time_seconds();
            texgen_eval(d, p, &in, &o, err, sizeof err);
            printf("   (triplanar %d px: %.1f ms)", sizes[0], (tl_time_seconds() - t) * 1000.0);
            teximage_free(&o);
        }
        printf("\n");
    }
    if (worst2k > 0) printf("  pior em 2K: %s, %.1f ms\n", worst_id, worst2k * 1000.0);
    for (int k = 0; k < ns; k++) meshmaps_free(&ms[k]), teximage_free(&src[k]);
    return 0;
}

static int tg_prof(void);
static int test_texgen_main(int argc, char** argv) {
    if (strcmp(argv[1], "bench-texgen") == 0) return bench_texgen(argc, argv);
    if (strcmp(argv[1], "tg-prof") == 0) return tg_prof();
    test_texgen_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

// tg-prof: cost of one sample on one thread (texgen_sample) against texgen_eval on the pool, for a few definitions.
static int tg_prof(void) {
    MeshMapSet ms = { 0 };
    tg_fill_maps(&ms, 2048, 2048);
    const char* ids[] = { "perlin_noise", "ambient_occlusion", "cellular", "grunge_rust", "pattern_bricks" };
    for (int k = 0; k < 5; k++) {
        const TexGenDef* d = texgen_find(ids[k]);
        float p[4 * 32];
        texgen_params_default(d, p);
        TexGenInput in = { 2048, 2048, &ms, NULL, 1u, 1.0f, false };
        double t = tl_time_seconds();
        float acc = 0;
        for (int i = 0; i < 1000000; i++) acc += texgen_sample(d, p, &in, (i % 1000) / 1000.0f, (i / 1000) / 1000.0f);
        double one = (tl_time_seconds() - t) / 1e6 * 1e9;
        TexImage o = { 0 };
        char err[64];
        texgen_eval(d, p, &in, &o, err, sizeof err);
        t = tl_time_seconds();
        texgen_eval(d, p, &in, &o, err, sizeof err);
        double all = tl_time_seconds() - t;
        printf("  %-20s amostra %.1f ns (1 thread), 2K inteiro %.1f ms = %.1f ns/pixel x %d threads (%.0f)\n", ids[k], one,
               all * 1e3, all * 1e9 / (2048.0 * 2048.0) * tl_pool_threads(), tl_pool_threads(), acc);
        teximage_free(&o);
    }
    meshmaps_free(&ms);
    return 0;
}

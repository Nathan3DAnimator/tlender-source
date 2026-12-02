// View transforms (2026-10-22): every view / look / exposure / gamma of tests/data/colormgmt/ref.bin (Blender 5.1's
// Image.save_render, tools/colormgmt_ref.py) within one 8-bit level, the fast path within one level of the exact one,
// names, CPU x GPU renders through AgX. Included by test_core.c.
#include "colormgmt.h"

static uint8_t* cm_read_file(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* d = n > 0 ? malloc((size_t)n) : NULL;
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) {
        free(d);
        d = NULL;
    }
    fclose(f);
    *len = d ? (size_t)n : 0;
    return d;
}

static void test_colormgmt_reference(void) {
    printf("\n[gerenciamento de cor: contra o Blender 5.1]\n");
    CHECK(cm_ready(), "LUTs embutidas lidas");
    char path[512];
    snprintf(path, sizeof path, "%s/tests/data/colormgmt/ref.bin", TLENDER_SOURCE_DIR);
    size_t len = 0;
    uint8_t* d = cm_read_file(path, &len);
    CHECK(d && len > 12 && memcmp(d, "TLCM", 4) == 0, "referência lida (%s)", path);
    if (!d || len < 12) {
        free(d);
        return;
    }
    uint32_t n;
    memcpy(&n, d + 4, 4);
    const float* in = (const float*)(d + 8);
    size_t pos = 8 + (size_t)n * 12;
    uint32_t nconf;
    memcpy(&nconf, d + pos, 4);
    pos += 4;
    float* out = malloc((size_t)n * 3 * sizeof(float));
    double worst_all = 0;
    for (uint32_t c = 0; c < nconf && pos < len; c++) {
        int nl = d[pos++];
        char name[256];
        memcpy(name, d + pos, (size_t)nl);
        name[nl] = '\0';
        pos += nl;
        const uint8_t* ref = d + pos;
        pos += (size_t)n * 6;
        char vname[64] = "", lname[96] = "";
        float exposure = 0, gamma = 1;
        char* bar1 = strchr(name, '|');
        char* bar2 = bar1 ? strchr(bar1 + 1, '|') : NULL;
        char* bar3 = bar2 ? strchr(bar2 + 1, '|') : NULL;
        if (!bar3) continue;
        snprintf(vname, sizeof vname, "%.*s", (int)(bar1 - name), name);
        snprintf(lname, sizeof lname, "%.*s", (int)(bar2 - bar1 - 1), bar1 + 1);
        exposure = (float)atof(bar2 + 1);
        gamma = (float)atof(bar3 + 1);
        ColorView v = { cm_view_from_name(vname), cm_look_from_name(lname), exposure, gamma };
        CHECK(v.transform >= 0 && v.look >= 0, "nomes do Blender reconhecidos: %s / %s", vname, lname);
        CHECK(strcmp(cm_look_name(v.transform, v.look), lname) == 0, "nome do look volta igual: %s",
              cm_look_name(v.transform, v.look));
        double worst = 0, sum = 0;
        int worst_i = 0;
        for (uint32_t i = 0; i < n; i++) {
            cm_display(&v, in + i * 3, out + i * 3);
            for (int k = 0; k < 3; k++) {
                uint16_t r;
                memcpy(&r, ref + (i * 3 + k) * 2, 2);
                double diff = fabs(out[i * 3 + k] - r / 65535.0) * 255.0;
                sum += diff;
                if (diff > worst) {
                    worst = diff;
                    worst_i = (int)i;
                }
            }
        }
        if (v.transform == VIEW_ACES13 || v.transform == VIEW_ACES20) {
            // baked lattices of OCIO's output transforms (colormgmt.c): the scene colors without a negative component;
            // most within a level, the most saturated ones a few levels off
            double asum = 0, aworst = 0;
            int an = 0, aover = 0;
            for (uint32_t i = 0; i < n; i++) {
                if (in[i * 3] < 0 || in[i * 3 + 1] < 0 || in[i * 3 + 2] < 0) continue;
                for (int k = 0; k < 3; k++) {
                    uint16_t r;
                    memcpy(&r, ref + (i * 3 + k) * 2, 2);
                    double diff = fabs(out[i * 3 + k] - r / 65535.0) * 255.0;
                    asum += diff;
                    an++;
                    aover += diff >= 1.0;
                    if (diff > aworst) aworst = diff;
                }
            }
            // (a display gamma other than 1 stretches the darkest saturated colors, where a channel sits at the gamut's edge)
            CHECK(an > 0 && asum / an < 0.2 && aover <= an / 100 && aworst < (gamma == 1.0f ? 4.0 : 16.0),
                  "%-44s média %.4f nível, %d de %d canais acima de 1 nível, máx %.3f", name, an ? asum / an : 0.0, aover, an, aworst);
            continue;
        }
        if (worst > worst_all && v.transform != VIEW_FALSE_COLOR) worst_all = worst;
        if (v.transform == VIEW_FALSE_COLOR) { // a stepped ramp: OCIO resamples it, colors at its steps may differ
            int over = 0;
            for (uint32_t i = 0; i < n * 3; i++) {
                uint16_t r;
                memcpy(&r, ref + i * 2, 2);
                over += fabs(out[i] - r / 65535.0) * 255.0 >= 1.0;
            }
            CHECK(over <= (int)(n * 3 / 200) && sum / (n * 3.0) < 0.01, "%-44s %d de %u canais acima de 1 nível (média %.4f)",
                  name, over, n * 3, sum / (n * 3.0));
            continue;
        }
        CHECK(worst < 1.0, "%-44s máx %.3f nível (média %.4f; cor %d: %g %g %g)", name, worst, sum / (n * 3.0),
              worst_i, in[worst_i * 3], in[worst_i * 3 + 1], in[worst_i * 3 + 2]);
    }
    printf("  pior diferença de todas: %.3f nível de 8 bits\n", worst_all);
    free(out);
    free(d);
}

static void test_colormgmt_fast(void) {
    printf("\n[gerenciamento de cor: caminho rápido]\n");
    enum { N = 4096 };
    static float c[N * 3];
    static uint8_t fast[N * 4], exact[N * 4];
    for (int i = 0; i < N * 3; i++) c[i] = powf(10.0f, -6.0f + 9.0f * (float)((i * 7919) % (N * 3)) / (N * 3));
    int worst = 0;
    for (int vt = 0; vt < VIEW_COUNT; vt++)
        for (int look = 0; look < LOOK_COUNT; look++) {
            if (!cm_view_has_look(vt, look)) continue;
            ColorView v = { vt, look, 0.7f, look == 2 ? 1.3f : 1.0f };
            cm_display_image_u8(&v, c, N, 1, fast, N, true);
            cm_display_image_u8(&v, c, N, 1, exact, N, false);
            for (int i = 0; i < N * 4; i++) worst = abs(fast[i] - exact[i]) > worst ? abs(fast[i] - exact[i]) : worst;
        }
    CHECK(worst <= 1, "tabela das codificações finais: diferença máxima %d nível", worst);
    // speed of the viewport's path (1 MP through AgX)
    int w = 1280, h = 800;
    float* img = malloc((size_t)w * h * 12);
    uint8_t* rgba = malloc((size_t)w * h * 4);
    for (int i = 0; i < w * h * 3; i++) img[i] = c[i % (N * 3)];
    ColorView v = { VIEW_AGX, LOOK_NONE, 0.0f, 1.0f };
    double t0 = tl_time_seconds();
    cm_display_image_u8(&v, img, w, h, rgba, w, true);
    double t1 = tl_time_seconds();
    v.look = LOOK_PUNCHY;
    cm_display_image_u8(&v, img, w, h, rgba, w, true);
    double t2 = tl_time_seconds();
    printf("  1 MP: AgX %.1f ms, AgX Punchy %.1f ms (%d threads)\n", (t1 - t0) * 1000, (t2 - t1) * 1000,
           tl_pool_threads());
    double t3 = tl_time_seconds();
    float o3[3];
    v.look = LOOK_NONE;
    for (int i = 0; i < w * h; i += 4) cm_display(&v, img + (size_t)i * 3, o3);
    printf("  1/4 MP numa thread: %.1f ms\n", (tl_time_seconds() - t3) * 1000);
    free(img);
    free(rgba);
}

static void test_colormgmt_names(void) {
    printf("\n[gerenciamento de cor: nomes e looks]\n");
    CHECK(cm_view_from_name("AgX") == VIEW_AGX && cm_view_from_name("Khronos PBR Neutral") == VIEW_KHRONOS &&
              cm_view_from_name("ACES 2.0") == VIEW_ACES20 && cm_view_from_name("ACES 1.3") == VIEW_ACES13 &&
              cm_view_from_name("Nao existe") == -1 && !cm_view_has_look(VIEW_ACES20, LOOK_HIGH),
          "nomes das vistas");
    CHECK(cm_view_has_look(VIEW_AGX, LOOK_PUNCHY) && !cm_view_has_look(VIEW_FILMIC, LOOK_PUNCHY) &&
              cm_view_has_look(VIEW_STANDARD, LOOK_LOW) && cm_view_has_look(VIEW_RAW, LOOK_NONE),
          "looks por vista (como o Blender lista)");
    CHECK(strcmp(cm_look_name(VIEW_AGX, LOOK_MEDIUM), "AgX - Base Contrast") == 0 &&
              strcmp(cm_look_name(VIEW_FILMIC, LOOK_MEDIUM), "Medium Contrast") == 0 &&
              strcmp(cm_look_name(VIEW_FILMIC, LOOK_PUNCHY), "None") == 0,
          "identificadores dos looks");
    Scene s;
    scene_init_empty(&s);
    CHECK(s.render.view_transform == VIEW_AGX && s.render.look == LOOK_NONE && s.render.gamma == 1.0f,
          "cena nova em AgX (padrão do Blender 4+)");
    // AgX on a mid grey: 0.18 lands at the LUT's middle grey (about 0.46 sRGB in Blender)
    ColorView v = { VIEW_AGX, LOOK_NONE, 0.0f, 1.0f };
    float g[3] = { 0.18f, 0.18f, 0.18f }, o[3];
    cm_display(&v, g, o);
    CHECK(o[0] > 0.4f && o[0] < 0.55f && fabsf(o[0] - o[2]) < 1e-3f, "cinza médio no AgX: %.4f", o[0]);
}

// The same scene rendered on the CPU and the GPU and shown through AgX with a look: the same 8-bit image.
static void test_colormgmt_cpu_gpu(void) {
    printf("\n[gerenciamento de cor: CPU x GPU pelo AgX]\n");
    if (!g_gpu_ok) {
        printf("  (pulado: sem GPU)\n");
        return;
    }
    static Scene s;
    scene_init_default(&s);
    s.render.res_percent = 10; // 192 x 108
    s.render.samples = 64;
    s.render.denoise = 0;
    s.render.view_transform = VIEW_AGX;
    s.render.look = LOOK_HIGH;
    s.render.exposure = 0.5f;
    char err[256] = "";
    RenderJob* cj = render_start(&s, 0, err, sizeof err);
    GpuRenderJob* gj = gpu_render_start(&g_gpu, &s, err, sizeof err);
    CHECK(cj && gj, "renders iniciaram: %s", err);
    if (!cj || !gj) {
        render_free(cj);
        gpu_render_free(gj);
        return;
    }
    gpu_render_wait(gj);
    RenderStatus st;
    do {
        tl_sleep_seconds(0.01);
        render_get_status(cj, &st);
    } while (!st.finished);
    int w = st.width, h = st.height;
    float* a = malloc((size_t)w * h * 12);
    float* b = malloc((size_t)w * h * 12);
    uint8_t* ra = malloc((size_t)w * h * 4);
    uint8_t* rb = malloc((size_t)w * h * 4);
    render_read(cj, a, NULL, NULL);
    gpu_render_read(gj, b, NULL, NULL);
    // compare the mean of 8x8 blocks (noise) in display space
    ColorView v = render_color_view(&s.render);
    render_tonemap_view(a, w, h, &v, ra, w, false);
    render_tonemap_view(b, w, h, &v, rb, w, false);
    double worst = 0;
    for (int by = 0; by + 8 <= h; by += 8)
        for (int bx = 0; bx + 8 <= w; bx += 8)
            for (int k = 0; k < 3; k++) {
                double sa = 0, sb = 0;
                for (int y = by; y < by + 8; y++)
                    for (int x = bx; x < bx + 8; x++) {
                        sa += ra[((size_t)y * w + x) * 4 + k];
                        sb += rb[((size_t)y * w + x) * 4 + k];
                    }
                double d = fabs(sa - sb) / 64.0;
                if (d > worst) worst = d;
            }
    CHECK(worst < 4.0, "blocos 8x8 em AgX High Contrast: diferença máxima %.2f nível", worst);
    free(a);
    free(b);
    free(ra);
    free(rb);
    render_free(cj);
    gpu_render_free(gj);
}

static void test_colormgmt_all(void) {
    test_colormgmt_names();
    test_colormgmt_reference();
    test_colormgmt_fast();
    test_colormgmt_cpu_gpu();
}

// colormgmt-pixel <r> <g> <b> <view> <look> [exposure] [gamma]: one color through a view (debugging against OCIO)
static int cm_debug_pixel(int argc, char** argv) {
    if (argc < 7) return 1;
    float in[3] = { (float)atof(argv[2]), (float)atof(argv[3]), (float)atof(argv[4]) }, out[3];
    ColorView v = { cm_view_from_name(argv[5]), cm_look_from_name(argv[6]), argc > 7 ? (float)atof(argv[7]) : 0.0f,
                    argc > 8 ? (float)atof(argv[8]) : 1.0f };
    cm_display(&v, in, out);
    printf("%.9g %.9g %.9g\n", out[0], out[1], out[2]);
    return 0;
}

// Deep EXR (P5): the samples of a scene, the render's color shared among them, the file there and back.
// Included by test_core.c after test_cryptomatte.c (shares its scene: cm_scene).
#include "deep_exr.h"

// A render-like color for the scene's pixels and the alpha a transparent film would give (the meshes' coverage).
static void dp_fake_render(const DeepImage* d, float* rgb, float* alpha) {
    size_t np = (size_t)d->w * d->h;
    for (size_t p = 0; p < np; p++) {
        float geo = 0.0f;
        for (uint32_t i = d->offset[p]; i < d->offset[p + 1]; i++)
            if (d->z[i] < DEEP_FAR) geo += d->a[i];
        alpha[p] = geo;
        for (int k = 0; k < 3; k++) rgb[p * 3 + k] = geo * (0.15f + 0.2f * (float)k + 0.4f * (float)(p % 97) / 97.0f);
    }
}

static double dp_flat_diff(const DeepImage* d, const float* rgb, const float* alpha) {
    size_t np = (size_t)d->w * d->h;
    float* flat = malloc(np * 4 * sizeof(float));
    if (!flat) return 1e9;
    deep_flatten(d, flat);
    double worst = 0.0;
    for (size_t p = 0; p < np; p++) {
        for (int k = 0; k < 3; k++) worst = fmax(worst, fabs((double)flat[p * 4 + k] - rgb[p * 3 + k]));
        worst = fmax(worst, fabs((double)flat[p * 4 + 3] - (alpha ? alpha[p] : 1.0f)));
    }
    free(flat);
    return worst;
}

static void test_deep_exr_all(void) {
    printf("== Deep EXR (P5) ==\n");
    static Scene s;
    int cube, sphere, floor_o, root, W = 160, H = 90;
    cm_scene(&s, W, H, &cube, &sphere, &floor_o, &root);
    s.objects[floor_o].hide_render = true; // the sky behind the objects: pixels with no mesh
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), W, H, &cam);
    size_t np = (size_t)W * H;
    DeepImage d;
    bool ok = deep_from_scene(&s, &cam, 4, NULL, &d);
    CHECK(ok, "deep: amostras da cena");
    if (!ok) {
        scene_clear(&s);
        return;
    }
    // every pixel is covered once in all: its samples' coverages add up to 1, nearest first
    uint32_t one = 0, many = 0, maxs = 0;
    double worst_sum = 0.0;
    bool sorted = true;
    for (size_t p = 0; p < np; p++) {
        uint32_t n = d.offset[p + 1] - d.offset[p];
        one += n == 1, many += n > 1;
        if (n > maxs) maxs = n;
        double sum = 0.0;
        for (uint32_t i = d.offset[p]; i < d.offset[p + 1]; i++) {
            sum += d.a[i];
            if (i > d.offset[p] && d.z[i] < d.z[i - 1]) sorted = false;
        }
        worst_sum = fmax(worst_sum, fabs(sum - 1.0));
    }
    printf("  %u amostras em %zu pixels: %u pixels com 1, %u com mais (até %u)\n", d.total, np, one, many, maxs);
    CHECK(one > np / 2 && many > 100 && maxs >= 3 && worst_sum < 1e-5 && sorted,
          "deep: 1 amostra no interior, mais nas bordas, coberturas somam 1 (erro %.6f), da frente para trás", worst_sum);
    // the sphere's center: its sample at the sphere's distance; a pixel of sky: the far sample
    vec3 c = mat4_mul_point(object_matrix(&s.objects[sphere]), v3(0, 0, 0)), rel = v3_sub(c, cam.pos);
    float zc = v3_dot(rel, cam.fwd);
    int px = (int)((v3_dot(rel, cam.right) / zc / cam.half_w * 0.5f + 0.5f) * W), py = (int)((0.5f - v3_dot(rel, cam.up) / zc / cam.half_h * 0.5f) * H);
    uint32_t si = d.offset[(size_t)py * W + px];
    CHECK(fabsf(d.z[si] - (zc - 0.7f)) < 0.02f && d.z[d.offset[0]] >= DEEP_FAR, "deep: Z do centro da esfera %.3f (esperado %.3f) e amostra distante no céu",
          d.z[si], zc - 0.7f);
    float* rgb = malloc(np * 3 * sizeof(float));
    float* alpha = malloc(np * sizeof(float));
    DeepImage keep = d; // the coverages before shading
    keep.z = malloc(sizeof(float) * d.total), keep.a = malloc(sizeof(float) * d.total);
    memcpy(keep.z, d.z, sizeof(float) * d.total);
    memcpy(keep.a, d.a, sizeof(float) * d.total);
    dp_fake_render(&d, rgb, alpha);
    // opaque film: flattening the samples gives the render back, alpha 1
    for (size_t p = 0; p < np * 3; p++) rgb[p] += 0.05f; // the sky has a color too
    CHECK(deep_shade(&d, rgb, NULL), "deep: cor do render nas amostras");
    double df = dp_flat_diff(&d, rgb, NULL);
    CHECK(df < 1e-5, "deep: filme opaco, achatado = render (diferença %.7f)", df);
    // the file there and back: 32-bit floats exactly, half floats within their precision
    const char* path = "test_deep.exr";
    char err[200] = "";
    for (int full = 1; full >= 0; full--) {
        DeepImage back;
        bool wrote = deep_exr_write(path, &d, full != 0, err, sizeof err), read = wrote && deep_exr_read(path, &back, err, sizeof err);
        bool same = read && back.w == W && back.h == H && back.total == d.total && memcmp(back.offset, d.offset, sizeof(uint32_t) * (np + 1)) == 0 &&
                    memcmp(back.z, d.z, sizeof(float) * d.total) == 0;
        double worst = 0.0;
        for (uint32_t i = 0; same && i < d.total; i++) {
            worst = fmax(worst, fabs((double)back.a[i] - d.a[i]));
            for (int k = 0; k < 3; k++) worst = fmax(worst, fabs((double)back.rgb[i * 3 + k] - d.rgb[i * 3 + k]));
        }
        CHECK(same && worst <= (full ? 0.0 : 2e-3), "deep: arquivo %s volta com as mesmas amostras (%s; diferença %.6f)", full ? "float" : "half",
              wrote ? (read ? (same ? "ok" : "contagens ou Z diferentes") : err) : err, worst);
        if (read) {
            double bf = dp_flat_diff(&back, rgb, NULL);
            CHECK(bf < (full ? 1e-5 : 3e-3), "deep: arquivo %s achatado = render (diferença %.6f)", full ? "float" : "half", bf);
            deep_free(&back);
        }
    }
    remove(path);
    // transparent film: the far samples take nothing; the flattened alpha is the render's
    memcpy(d.z, keep.z, sizeof(float) * d.total);
    memcpy(d.a, keep.a, sizeof(float) * d.total);
    dp_fake_render(&d, rgb, alpha);
    CHECK(deep_shade(&d, rgb, alpha), "deep: filme transparente");
    df = dp_flat_diff(&d, rgb, alpha);
    CHECK(df < 1e-5, "deep: filme transparente, achatado = render com o alfa (diferença %.7f)", df);
    free(keep.z), free(keep.a);
    free(rgb), free(alpha);
    deep_free(&d);
    scene_clear(&s);
}

// `tlender_tests deep-exr <out.exr> <samples.raw>`: the test scene's deep EXR (half floats) and, as raw data, W, H
// (int32), the sample count of each pixel (uint32, top row first) and the flattened RGBA (float32), for
// tools/oiio_deep_exr.py (OpenImageIO reads the file).
static int deep_exr_file(const char* exr_path, const char* raw_path) {
    static Scene s;
    int cube, sphere, floor_o, root, W = 160, H = 90;
    cm_scene(&s, W, H, &cube, &sphere, &floor_o, &root);
    RenderCamera cam;
    render_camera_from_scene(&s, render_find_camera(&s), W, H, &cam);
    size_t np = (size_t)W * H;
    DeepImage d;
    if (!deep_from_scene(&s, &cam, 4, NULL, &d)) return 1;
    float* rgb = malloc(np * 3 * sizeof(float));
    float* alpha = malloc(np * sizeof(float));
    float* flat = malloc(np * 4 * sizeof(float));
    dp_fake_render(&d, rgb, alpha);
    deep_shade(&d, rgb, NULL);
    deep_flatten(&d, flat);
    char err[200] = "";
    bool ok = deep_exr_write(exr_path, &d, false, err, sizeof err);
    FILE* f = ok ? tl_fopen(raw_path, "wb") : NULL;
    if (f) {
        int32_t wh[2] = { W, H };
        fwrite(wh, sizeof wh, 1, f);
        for (size_t p = 0; p < np; p++) {
            uint32_t n = d.offset[p + 1] - d.offset[p];
            fwrite(&n, sizeof n, 1, f);
        }
        fwrite(flat, sizeof(float), np * 4, f);
        fclose(f);
    }
    printf("deep-exr: %s (%s), %u amostras; dados em %s\n", exr_path, ok ? "ok" : err, d.total, raw_path);
    free(rgb), free(alpha), free(flat);
    deep_free(&d);
    scene_clear(&s);
    return ok && f ? 0 : 1;
}

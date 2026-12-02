// Image formats in (image_read.h, session V1 of wave 0.08): every file of tests/data/imgfmt (written by Blender 5.1's
// writers, by its OpenImageIO and by small writers in tools/imgformats_ref.py) decoded by Tlender's readers and
// compared with the pixels OpenImageIO decodes (<file>.ref) or Blender shows (<file>.bref: DPX, Cineon); the files of
// Tlender's own writers read back; damaged files refused without crashing. Included by test_core.c.
#include "image_read.h"
#include "imageout.h"

typedef struct ImgRef {
    int w, h, is_float;
    uint8_t* b; // 8-bit RGBA
    float* f;   // float RGBA
} ImgRef;

static bool imgref_load(const char* path, ImgRef* r) {
    memset(r, 0, sizeof *r);
    FILE* fp = tl_fopen(path, "rb");
    if (!fp) return false;
    char magic[4];
    int hdr[3];
    bool ok = fread(magic, 1, 4, fp) == 4 && !memcmp(magic, "TLIR", 4) && fread(hdr, 4, 3, fp) == 3;
    if (ok) {
        r->w = hdr[0], r->h = hdr[1], r->is_float = hdr[2];
        size_t n = (size_t)r->w * r->h * 4;
        if (r->is_float) {
            r->f = malloc(n * sizeof(float));
            ok = r->f && fread(r->f, sizeof(float), n, fp) == n;
        } else {
            r->b = malloc(n);
            ok = r->b && fread(r->b, 1, n, fp) == n;
        }
    }
    fclose(fp);
    return ok;
}

static void imgref_free(ImgRef* r) { free(r->b), free(r->f); }

static float srgb_enc(float v) {
    v = v < 0 ? 0 : v > 1 ? 1 : v;
    return v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1.0f / 2.4f) - 0.055f;
}

// The tolerance of a file: 8-bit levels (8-bit results) or relative (float results), and whether to compare by the
// mean error (lossy codecs whose decoders round differently) instead of the worst sample.
typedef struct FmtRule {
    const char* prefix;
    float tol;
    bool mean;
} FmtRule;

static const FmtRule FMT_RULES[] = {
    { "webp_q", 1.5f, true },  // libwebp's own rounding of the in-loop filter; the mean over every sample
    { "jp2_q90", 1.0f, true },  { "j2k_q60", 1.0f, true }, { "jp2_ycc", 1.0f, true }, { "jp2_bw", 1.0f, true },
    { "j2k_irrev", 1.0f, true }, { "exr_dwa", 0.004f, false }, { "dds_bc5", 12.0f, false } /* blue rebuilt from x, y: steep near the unit circle */, { "exr_b44", 0.002f, false },
    { "exr_pxr24", 0.002f, false }, { "dds_bc6h", 0.002f, false }, { "dpx", 0.002f, false }, { "cineon", 0.02f, false },
    { "hdr", 0.01f, false },   { "", 1.0f, false },
};

typedef struct ImgCase {
    char names[160][64];
    int n;
} ImgCase;

static void imgfmt_list(void* user, const char* name) {
    ImgCase* c = user;
    size_t l = strlen(name);
    if (c->n < 160 && l > 4 && !strcmp(name + l - 4, ".ref")) {
        snprintf(c->names[c->n], sizeof c->names[0], "%.*s", (int)(l - 4), name);
        c->n++;
    }
}

static void test_imgformats_files(void) {
    printf("\n[formatos de imagem: arquivos do Blender 5.1 e do OpenImageIO]\n");
    char dir[512];
    snprintf(dir, sizeof dir, "%s/tests/data/imgfmt", TLENDER_SOURCE_DIR);
    ImgCase* cs = calloc(1, sizeof *cs);
    tl_list_dir(dir, imgfmt_list, cs);
    CHECK(cs->n >= 60, "arquivos de teste (%d)", cs->n);
    for (int i = 0; i < cs->n; i++) {
        const char* name = cs->names[i];
        char path[700], refp[720];
        snprintf(path, sizeof path, "%s/%s", dir, name);
        bool blender_ref = !strncmp(name, "dpx", 3) || !strncmp(name, "cineon", 6) || !strncmp(name, "hdr", 3);
        snprintf(refp, sizeof refp, "%s.%s", path, blender_ref ? "bref" : "ref");
        ImgRef ref;
        if (!imgref_load(refp, &ref)) {
            CHECK(false, "%s: referência ilegível", name);
            continue;
        }
        ImageDecoded d = { 0 };
        char err[200] = "";
        double t0 = tl_time_seconds();
        bool ok = image_read_file(path, &d, err, sizeof err);
        double ms = (tl_time_seconds() - t0) * 1000.0;
        if (!ok || d.w != ref.w || d.h != ref.h) {
            CHECK(false, "%s: não abriu (%s) ou tamanho %dx%d em vez de %dx%d", name, err, d.w, d.h, ref.w, ref.h);
            image_decoded_free(&d);
            imgref_free(&ref);
            continue;
        }
        const FmtRule* rule = FMT_RULES;
        while (rule->prefix[0] && strncmp(name, rule->prefix, strlen(rule->prefix))) rule++;
        size_t n = (size_t)d.w * d.h;
        double worst = 0, sum = 0;
        int wx = 0, wy = 0, wc = 0;
        float got_w = 0, want_w = 0;
        bool as_float = d.rgbaf && ref.is_float;
        for (size_t p = 0; p < n; p++)
            for (int c = 0; c < 4; c++) {
                float got, want, e;
                if (as_float) {
                    got = d.rgbaf[p * 4 + c], want = ref.f[p * 4 + c];
                    e = fabsf(got - want) / fmaxf(fabsf(want), 0.05f);
                } else {
                    // 8-bit levels; a float result through sRGB, a float reference of a 16-bit file at 8 bits
                    got = d.rgba8 ? d.rgba8[p * 4 + c] : (c == 3 ? d.rgbaf[p * 4 + c] : srgb_enc(d.rgbaf[p * 4 + c])) * 255.0f;
                    want = ref.b ? ref.b[p * 4 + c] : ref.f[p * 4 + c] * 255.0f;
                    if (!d.rgba8) got = floorf(got + 0.5f);
                    if (!ref.b) want = floorf(fminf(fmaxf(want, 0), 255) + 0.5f);
                    e = fabsf(got - want);
                }
                // fully transparent pixels: the color is free (premultiplied writers zero it)
                float a = as_float ? ref.f[p * 4 + 3] : (ref.b ? ref.b[p * 4 + 3] / 255.0f : ref.f[p * 4 + 3]);
                if (c < 3 && a <= 0.0f) e = 0;
                sum += e;
                if (e > worst) worst = e, wx = (int)(p % d.w), wy = (int)(p / d.w), wc = c, got_w = got, want_w = want;
            }
        double mean = sum / (double)(n * 4);
        double measure = rule->mean ? mean : worst;
        CHECK(measure <= rule->tol, "%s (%s): %s %.4g > %.4g (x %d y %d canal %d: %.4f, esperado %.4f)", name, d.format,
              rule->mean ? "erro médio" : "pior", measure, rule->tol, wx, wy, wc, got_w, want_w);
        if (measure <= rule->tol && getenv("TLENDER_IMGFMT_VERBOSE"))
            printf("  %-26s %-10s pior %.4g, médio %.4g, %.2f ms\n", name, d.format, worst, mean, ms);
        image_decoded_free(&d);
        imgref_free(&ref);
    }
    free(cs);
}

// Tlender's own writers read back (the source image is known).
static void test_imgformats_roundtrip(void) {
    printf("\n[formatos de imagem: o que o Tlender grava, lido de volta]\n");
    const int w = 53, h = 37;
    float* lin = malloc(sizeof(float) * w * h * 3);
    float* disp = malloc(sizeof(float) * w * h * 3);
    float* alpha = malloc(sizeof(float) * w * h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int i = y * w + x;
            float u = x / (float)(w - 1), v = y / (float)(h - 1);
            float c[3] = { u, 0.5f + 0.4f * sinf(x * 0.7f + y * 0.3f), v * (((x / 5 + y / 5) & 1) ? 1.0f : 0.4f) };
            for (int k = 0; k < 3; k++) disp[i * 3 + k] = c[k], lin[i * 3 + k] = c[k] * c[k] * 2.0f;
            alpha[i] = x < w / 2 ? 1.0f : v;
        }
    OutImage im = { w, h, lin, disp, alpha, "ViewLayer" };
    struct {
        int fmt, mode, depth, opt, quality;
        const char* ext;
        bool flt;
        float tol;
    } cases[] = {
        { IMF_JPEG2000, IMC_RGBA, 8, JP2_JP2, 100, "jp2", false, 0.51f },
        { IMF_JPEG2000, IMC_RGB, 16, JP2_J2K, 100, "j2k", false, 0.51f },
        { IMF_JPEG2000, IMC_BW, 8, JP2_JP2, 100, "jp2", false, 0.51f },
        { IMF_JPEG2000, IMC_RGB, 8, JP2_JP2, 70, "jp2", false, 24.0f }, // the writer drops bit planes
        { IMF_WEBP, IMC_RGBA, 8, 0, 100, "webp", false, 0.51f },
        { IMF_WEBP, IMC_RGB, 8, 0, 100, "webp", false, 0.51f },
        { IMF_TIFF, IMC_RGBA, 8, TIFF_LZW, 0, "tif", false, 0.51f },
        { IMF_TIFF, IMC_RGBA, 8, TIFF_PACKBITS, 0, "tif", false, 0.51f },
        { IMF_TARGA, IMC_RGBA, 8, 0, 0, "tga", false, 0.51f },
        { IMF_BMP, IMC_RGB, 8, 0, 0, "bmp", false, 0.51f },
        { IMF_IRIS, IMC_RGBA, 8, 0, 0, "rgb", false, 0.51f },
        { IMF_OPEN_EXR, IMC_RGBA, 32, EXR_PIZ, 0, "exr", true, 1e-6f },
        { IMF_OPEN_EXR, IMC_RGBA, 16, EXR_ZIPS, 0, "exr", true, 2e-3f },
        { IMF_OPEN_EXR, IMC_RGBA, 16, EXR_RLE, 0, "exr", true, 2e-3f },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        OutputSettings o;
        output_settings_default(&o);
        o.file_format = cases[i].fmt, o.color_mode = cases[i].mode, o.color_depth = cases[i].depth;
        o.tiff_codec = cases[i].opt, o.exr_codec = cases[i].opt, o.jpeg2k_codec = cases[i].opt;
        o.quality = cases[i].quality;
        char path[64], err[160] = "";
        snprintf(path, sizeof path, "tlender_test_imgfmt_%d.%s", (int)i, cases[i].ext);
        bool ok = image_write(path, &im, &o, err, sizeof err);
        ImageDecoded d = { 0 };
        if (ok) ok = image_read_file(path, &d, err, sizeof err);
        if (!ok || d.w != w || d.h != h) {
            CHECK(false, "%s %d: %s", cases[i].ext, (int)i, err);
            image_decoded_free(&d);
            continue;
        }
        bool bw = cases[i].mode == IMC_BW, has_a = cases[i].mode == IMC_RGBA;
        double worst = 0;
        for (int p = 0; p < w * h; p++)
            for (int c = 0; c < 4; c++) {
                float want, got;
                if (c == 3) want = has_a ? alpha[p] : 1.0f;
                else if (bw) {
                    const float* s = cases[i].flt ? lin : disp;
                    want = 0.2126f * s[p * 3] + 0.7152f * s[p * 3 + 1] + 0.0722f * s[p * 3 + 2];
                } else want = (cases[i].flt ? lin : disp)[p * 3 + c];
                if (cases[i].flt) {
                    got = d.rgbaf ? d.rgbaf[p * 4 + c] : -1;
                    worst = fmax(worst, fabs(got - want) / fmax(fabs(want), 0.05));
                } else {
                    got = d.rgba8 ? (float)d.rgba8[p * 4 + c] : -999.0f;
                    want = fminf(fmaxf(want, 0), 1) * 255.0f;
                    worst = fmax(worst, fabs(got - want));
                }
            }
        CHECK(worst <= cases[i].tol, "%s %d (%s): pior %.4g > %.4g", cases[i].ext, (int)i, d.format, worst, cases[i].tol);
        image_decoded_free(&d);
        remove(path);
    }
    free(lin), free(disp), free(alpha);
}

static uint8_t* imgfmt_read(const char* path, size_t* n) {
    FILE* fp = tl_fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long len = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    uint8_t* d = len > 0 ? malloc((size_t)len) : NULL;
    if (d && fread(d, 1, (size_t)len, fp) != (size_t)len) free(d), d = NULL;
    fclose(fp);
    *n = d ? (size_t)len : 0;
    return d;
}

// Damaged files: truncated and with bytes changed, refused or decoded, never a crash.
static void test_imgformats_damaged(void) {
    printf("\n[formatos de imagem: arquivos danificados]\n");
    const char* files[] = { "webp_q90_rgba.webp", "webp_q100_rgba.webp", "jp2_q90.jp2", "jp2_16.jp2", "exr_dwaa.exr",
                            "exr_b44.exr", "tiff8_lzw.tif", "dds_bc7.dds", "dds_bc6h_uf16.dds", "psd8_rgba_rle.psd",
                            "tga_rle.tga", "iris_rgba.rgb", "dpx10.dpx", "cineon.cin", "bmp_rgb.bmp" };
    int runs = 0;
    for (size_t f = 0; f < sizeof files / sizeof files[0]; f++) {
        char path[600];
        snprintf(path, sizeof path, "%s/tests/data/imgfmt/%s", TLENDER_SOURCE_DIR, files[f]);
        size_t n = 0;
        uint8_t* d = imgfmt_read(path, &n);
        if (!d) continue;
        uint32_t seed = 77u + (uint32_t)f;
        for (int k = 0; k < 24; k++) {
            uint8_t* c = malloc(n);
            memcpy(c, d, n);
            size_t len = n;
            if (k < 8) len = n * (size_t)(k + 1) / 9;
            else
                for (int j = 0; j < 6; j++) {
                    seed = seed * 1664525u + 1013904223u;
                    c[(seed >> 8) % n] = (uint8_t)(seed >> 3);
                }
            ImageDecoded o = { 0 };
            char err[160];
            image_decode_bytes(c, len, files[f], &o, err, sizeof err);
            image_decoded_free(&o);
            free(c);
            runs++;
        }
        free(d);
    }
    CHECK(runs >= 300, "arquivos danificados sem falhar (%d)", runs);
}

static void test_imgformats_all(void) {
    test_imgformats_files();
    test_imgformats_roundtrip();
    test_imgformats_damaged();
}

// bench-imgformats [lado]: the readers on a large image written by Tlender's writers (and the Blender 5.1 files of
// tests/data/imgfmt repeated), best of 3.
static int bench_imgformats(int side) {
    if (side < 64) side = 2048;
    size_t np = (size_t)side * side;
    float* lin = malloc(sizeof(float) * np * 3);
    float* disp = malloc(sizeof(float) * np * 3);
    float* alpha = malloc(sizeof(float) * np);
    for (size_t i = 0; i < np; i++) {
        int x = (int)(i % side), y = (int)(i / side);
        float c[3] = { x / (float)side, 0.5f + 0.4f * sinf(x * 0.05f) * cosf(y * 0.07f), y / (float)side };
        for (int k = 0; k < 3; k++) disp[i * 3 + k] = c[k], lin[i * 3 + k] = c[k] * c[k];
        alpha[i] = 1.0f;
    }
    OutImage im = { side, side, lin, disp, alpha, "ViewLayer" };
    struct {
        int fmt, mode, depth, opt, quality;
        const char* ext;
        const char* label;
    } cases[] = {
        { IMF_JPEG2000, IMC_RGB, 8, JP2_JP2, 100, "jp2", "JPEG 2000 sem perdas" },
        { IMF_JPEG2000, IMC_RGB, 8, JP2_JP2, 80, "jp2", "JPEG 2000 com perdas" },
        { IMF_WEBP, IMC_RGBA, 8, 0, 100, "webp", "WebP sem perdas" },
        { IMF_TIFF, IMC_RGBA, 8, TIFF_LZW, 0, "tif", "TIFF LZW" },
        { IMF_TIFF, IMC_RGBA, 16, TIFF_DEFLATE, 0, "tif", "TIFF 16 Deflate" },
        { IMF_OPEN_EXR, IMC_RGBA, 16, EXR_PIZ, 0, "exr", "EXR PIZ half" },
        { IMF_TARGA, IMC_RGBA, 8, 0, 0, "tga", "Targa RLE" },
    };
    printf("%d x %d\n", side, side);
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        OutputSettings o;
        output_settings_default(&o);
        o.file_format = cases[i].fmt, o.color_mode = cases[i].mode, o.color_depth = cases[i].depth;
        o.tiff_codec = cases[i].opt, o.exr_codec = cases[i].opt, o.jpeg2k_codec = cases[i].opt, o.quality = cases[i].quality;
        char path[64], err[160] = "";
        snprintf(path, sizeof path, "tlender_bench_imgfmt.%s", cases[i].ext);
        if (!image_write(path, &im, &o, err, sizeof err)) {
            printf("  %-22s não gravou: %s\n", cases[i].label, err);
            continue;
        }
        double best = 1e9;
        for (int r = 0; r < 3; r++) {
            ImageDecoded d = { 0 };
            double t0 = tl_time_seconds();
            bool ok = image_read_file(path, &d, err, sizeof err);
            double t = tl_time_seconds() - t0;
            image_decoded_free(&d);
            if (ok && t < best) best = t;
        }
        printf("  %-22s %8.1f ms\n", cases[i].label, best * 1000.0);
        remove(path);
    }
    free(lin), free(disp), free(alpha);
    return 0;
}

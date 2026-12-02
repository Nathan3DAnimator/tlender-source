// The key (rotoscoping without a green screen, phase A1, 25/11/2026): pins -> segmentation -> adaptive trimap ->
// matting (roto_matte.h). Synthetic scenes with their true alpha, composited exactly (I = alpha F + (1 - alpha) B) over
// textured backgrounds, never a flat color: a head with hair strands, an object with a wide soft edge (motion blur),
// a fur ball with fine radial strands. Each scene runs through roto_auto_run from pins only, with the matting of
// before (the guided filter's soft edge), the new own matting and ViTMatte, and is measured against the truth with
// the matting benchmarks' SAD, MSE and gradient error. ViTMatte is installed from external/matte/downloads (the same
// files as the official download, tools/fetch_matte_models.ps1) and checked against the PyTorch model on the committed
// reference (tests/data/matte, tools/matte_ref.py); without it those parts are skipped with a warning.
//   tlender_tests key                 the checks
//   tlender_tests key-ref <folder>    writes the reference's input (image and trimap) for tools/matte_ref.py
//   tlender_tests key-video <folder> [last frame]   the real-world video (TLENDER_KEY_VIDEO): times and captures
// Included by test_core.c (after test_roto.c: roto_new_mask).
#include "mocap_models.h"
#include "roto_matte.h"
#include "video_in.h"

static void test_key_video_check(void); // the reference video (at the end)
static void test_key_a2_all(bool vit); // A2: edge color, screen, steadiness, export (test_key_a2.c)

// --- Synthetic scenes ------------------------------------------------------------------------------------------------

static uint32_t key_hash(uint32_t x) {
    x ^= x >> 16, x *= 0x7feb352du, x ^= x >> 15, x *= 0x846ca68bu, x ^= x >> 16;
    return x;
}
static float key_rand(uint32_t* s) {
    *s = key_hash(*s + 0x9e3779b9u);
    return (float)(*s >> 8) / 16777216.0f;
}
static float key_lattice(int x, int y, int seed) {
    return (float)(key_hash((uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)seed * 83492791u) >> 8) / 16777216.0f;
}
static float key_noise(float x, float y, int seed) {
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float fx = x - (float)xi, fy = y - (float)yi;
    fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy);
    float a = key_lattice(xi, yi, seed), b = key_lattice(xi + 1, yi, seed), c = key_lattice(xi, yi + 1, seed),
          d = key_lattice(xi + 1, yi + 1, seed);
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy;
}
static float key_fbm(float x, float y, int seed, int oct) {
    float s = 0, amp = 0.5f, sum = 0;
    for (int i = 0; i < oct; i++) {
        s += key_noise(x, y, seed + i * 17) * amp;
        sum += amp;
        x *= 2.03f, y *= 2.03f, amp *= 0.5f;
    }
    return s / sum;
}
static float key_clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

// Textured backgrounds (none flat): 0 a wall with colored noise and stripes, 1 foliage, 2 tiles with noise.
static void key_background(int kind, float x, float y, float* c) {
    if (kind == 0) {
        float n = key_fbm(x / 45.0f, y / 45.0f, 1, 4), m = key_fbm(x / 8.0f, y / 8.0f, 2, 3);
        float st = 0.5f + 0.5f * sinf(x * 0.09f + 2.0f * n);
        c[0] = 0.35f + 0.35f * n + 0.15f * st, c[1] = 0.30f + 0.30f * m + 0.10f * st, c[2] = 0.25f + 0.25f * n * m + 0.2f * (1 - st);
    } else if (kind == 1) {
        float n = key_fbm(x / 14.0f, y / 14.0f, 5, 4), m = key_fbm(x / 3.5f, y / 3.5f, 6, 2);
        c[0] = 0.10f + 0.25f * m * n, c[1] = 0.22f + 0.40f * n, c[2] = 0.08f + 0.15f * m;
    } else {
        int cx = (int)floorf(x / 32.0f), cy = (int)floorf(y / 32.0f);
        float t = ((cx + cy) & 1) ? 0.75f : 0.45f;
        float n = key_fbm(x / 6.0f, y / 6.0f, 9, 3);
        float gx = fabsf(fmodf(x, 32.0f) - 16.0f) > 15.0f || fabsf(fmodf(y, 32.0f) - 16.0f) > 15.0f ? 0.6f : 1.0f; // grout
        c[0] = (t * 0.9f + 0.15f * n) * gx, c[1] = (t * 0.85f + 0.12f * n) * gx, c[2] = (t * 0.7f + 0.2f * n) * gx;
    }
    for (int k = 0; k < 3; k++) c[k] = key_clamp01(c[k]);
}

typedef struct KeyScene {
    const char* name;
    int w, h;
    float* rgb;   // 3 * w * h, row 0 at the bottom
    float* truth; // w * h
    int npins;
    float pins[4][3]; // pixels, label
    float radius[4];  // pixels
} KeyScene;

static void key_scene_free(KeyScene* s) {
    free(s->rgb), free(s->truth);
    s->rgb = s->truth = NULL;
}

// An antialiased stroke along a polyline (n points) of half width hw and opacity o, over-composited into a (w * h).
static void key_stroke(float* a, int w, int h, const float (*p)[2], int n, float hw, float o) {
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int i = 0; i < n; i++) x0 = fminf(x0, p[i][0]), y0 = fminf(y0, p[i][1]), x1 = fmaxf(x1, p[i][0]), y1 = fmaxf(y1, p[i][1]);
    int bx0 = (int)floorf(x0 - hw - 2), by0 = (int)floorf(y0 - hw - 2), bx1 = (int)ceilf(x1 + hw + 2), by1 = (int)ceilf(y1 + hw + 2);
    if (bx0 < 0) bx0 = 0;
    if (by0 < 0) by0 = 0;
    if (bx1 > w - 1) bx1 = w - 1;
    if (by1 > h - 1) by1 = h - 1;
    for (int y = by0; y <= by1; y++)
        for (int x = bx0; x <= bx1; x++) {
            float px = (float)x + 0.5f, py = (float)y + 0.5f, best = 1e9f;
            for (int i = 0; i + 1 < n; i++) {
                float ax = p[i][0], ay = p[i][1], dx = p[i + 1][0] - ax, dy = p[i + 1][1] - ay;
                float l2 = dx * dx + dy * dy, t = l2 > 0 ? ((px - ax) * dx + (py - ay) * dy) / l2 : 0;
                t = key_clamp01(t);
                float ex = px - (ax + t * dx), ey = py - (ay + t * dy);
                best = fminf(best, ex * ex + ey * ey);
            }
            float c = o * key_clamp01(hw + 0.5f - sqrtf(best));
            if (c > 0) a[(size_t)y * w + x] = a[(size_t)y * w + x] + c * (1 - a[(size_t)y * w + x]);
        }
}

// A strand from (x, y) going out along angle `ang` with length len and a curl: 9 points.
static void key_strand(float* a, int w, int h, float x, float y, float ang, float len, float curl, float hw, float o) {
    float p[9][2];
    for (int i = 0; i < 9; i++) {
        float t = (float)i / 8.0f, an = ang + curl * t * t;
        p[i][0] = x + cosf(an) * len * t, p[i][1] = y + sinf(an) * len * t;
    }
    key_stroke(a, w, h, (const float(*)[2])p, 9, hw, o);
}

// The scene `which` (0 hair, 1 soft edge, 2 fur) at w x h (the shapes scale with the size).
static bool key_scene(KeyScene* s, int which, int w, int h) {
    memset(s, 0, sizeof *s);
    s->w = w, s->h = h;
    size_t n = (size_t)w * h;
    s->rgb = malloc(sizeof(float) * n * 3);
    s->truth = calloc(n, sizeof(float));
    float* body = calloc(n, sizeof(float)); // the body's coverage (under the strands)
    float* hair = calloc(n, sizeof(float)); // the strands' coverage
    if (!s->rgb || !s->truth || !body || !hair) {
        free(body), free(hair), key_scene_free(s);
        return false;
    }
    float k = (float)w / 640.0f; // scale
    float L = (float)(w > h ? w : h);
    uint32_t seed = 1234u + (uint32_t)which * 77u;
    float cx = 0.5f * (float)w, cy = 0.5f * (float)h;
    int bgk = which == 0 ? 0 : (which == 1 ? 2 : 1);
    if (which == 0) { // a head and shoulders with hair
        s->name = "cabelo";
        float hx = cx, hy = cy + 20 * k, rx = 92 * k, ry = 118 * k;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int in = 0;
                for (int sy = 0; sy < 4; sy++)
                    for (int sx = 0; sx < 4; sx++) {
                        float px = (float)x + ((float)sx + 0.5f) / 4.0f, py = (float)y + ((float)sy + 0.5f) / 4.0f;
                        float dx = (px - hx) / rx, dy = (py - hy) / ry;
                        float ex = (px - cx) / (230 * k), ey = (py - (-30 * k)) / (150 * k);
                        in += dx * dx + dy * dy <= 1 || ex * ex + ey * ey <= 1;
                    }
                body[(size_t)y * w + x] = (float)in / 16.0f;
            }
        for (int i = 0; i < 300; i++) { // strands from the top of the head
            float a = 0.25f + 2.64f * key_rand(&seed);
            float bx = hx + rx * 0.97f * cosf(a), by = hy + ry * 0.97f * sinf(a);
            float len = (12 + 60 * key_rand(&seed)) * k, curl = (key_rand(&seed) - 0.5f) * 1.6f;
            key_strand(hair, w, h, bx, by, a + (key_rand(&seed) - 0.5f) * 0.6f, len, curl,
                       (0.35f + 0.45f * key_rand(&seed)) * k, 0.55f + 0.45f * key_rand(&seed));
        }
        s->npins = 4; // the head and the shoulders (two parts: a pin on each)
        s->pins[0][0] = hx, s->pins[0][1] = hy, s->pins[0][2] = 1, s->radius[0] = 0.06f * L;
        s->pins[3][0] = cx, s->pins[3][1] = 40 * k, s->pins[3][2] = 1, s->radius[3] = 0.05f * L;
    } else if (which == 1) { // an object with a wide soft edge
        s->name = "borda suave";
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                float dx = (float)x + 0.5f - cx, dy = (float)y + 0.5f - cy, th = atan2f(dy, dx);
                float r = (120 + 20 * sinf(3 * th) + 10 * cosf(5 * th)) * k, ramp = (6 + 8 * (0.5f + 0.5f * sinf(2 * th))) * k;
                body[(size_t)y * w + x] = key_clamp01((r - sqrtf(dx * dx + dy * dy)) / ramp + 0.5f);
            }
        s->npins = 3;
        s->pins[0][0] = cx, s->pins[0][1] = cy, s->pins[0][2] = 1, s->radius[0] = 0.06f * L;
    } else { // a fur ball
        s->name = "pelo";
        float R = 85 * k;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int in = 0;
                for (int sy = 0; sy < 4; sy++)
                    for (int sx = 0; sx < 4; sx++) {
                        float px = (float)x + ((float)sx + 0.5f) / 4.0f - cx, py = (float)y + ((float)sy + 0.5f) / 4.0f - cy;
                        in += px * px + py * py <= R * R;
                    }
                body[(size_t)y * w + x] = (float)in / 16.0f;
            }
        for (int i = 0; i < 520; i++) {
            float a = 6.2831853f * key_rand(&seed);
            float bx = cx + R * 0.9f * cosf(a), by = cy + R * 0.9f * sinf(a);
            float len = (8 + 40 * key_rand(&seed)) * k, curl = (key_rand(&seed) - 0.5f) * 0.9f;
            key_strand(hair, w, h, bx, by, a + (key_rand(&seed) - 0.5f) * 0.5f, len, curl,
                       (0.3f + 0.35f * key_rand(&seed)) * k, 0.4f + 0.5f * key_rand(&seed));
        }
        s->npins = 3;
        s->pins[0][0] = cx, s->pins[0][1] = cy, s->pins[0][2] = 1, s->radius[0] = 0.06f * L;
    }
    // two exclude pins in the background's corners
    s->pins[1][0] = 50 * k, s->pins[1][1] = 50 * k, s->pins[1][2] = 0, s->radius[1] = 0.05f * L;
    s->pins[2][0] = (float)w - 50 * k, s->pins[2][1] = (float)h - 50 * k, s->pins[2][2] = 0, s->radius[2] = 0.05f * L;
    // compositing: the strands over the body over the background (premultiplied)
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            float B[3], Cb[3], Ch[3];
            key_background(bgk, (float)x, (float)y, B);
            float px = (float)x * 640.0f / (float)w, py = (float)y * 640.0f / (float)w; // textures at the scene's scale
            float n = key_fbm(px / 20.0f, py / 20.0f, 40 + which, 3);
            if (which == 0) {
                bool hair_cap = py > (cy * 640.0f / (float)w) + 40;
                if (hair_cap) Cb[0] = 0.22f + 0.1f * n, Cb[1] = 0.13f + 0.06f * n, Cb[2] = 0.07f + 0.04f * n;
                else if (py < (cy * 640.0f / (float)w) - 90) Cb[0] = 0.15f + 0.1f * n, Cb[1] = 0.3f + 0.1f * n, Cb[2] = 0.65f + 0.1f * n;
                else Cb[0] = 0.85f - 0.1f * n, Cb[1] = 0.62f - 0.08f * n, Cb[2] = 0.5f - 0.08f * n;
                Ch[0] = 0.25f + 0.12f * n, Ch[1] = 0.15f + 0.07f * n, Ch[2] = 0.08f + 0.05f * n;
            } else if (which == 1) {
                Cb[0] = 0.9f - 0.3f * n, Cb[1] = 0.35f + 0.2f * n, Cb[2] = 0.12f + 0.1f * n;
                Ch[0] = Ch[1] = Ch[2] = 0;
            } else {
                Cb[0] = 0.92f - 0.1f * n, Cb[1] = 0.86f - 0.1f * n, Cb[2] = 0.74f - 0.1f * n;
                Ch[0] = 0.95f - 0.12f * n, Ch[1] = 0.9f - 0.12f * n, Ch[2] = 0.8f - 0.12f * n;
            }
            float ah = hair[i], ab = body[i];
            float a = ah + ab * (1 - ah);
            s->truth[i] = a;
            for (int c = 0; c < 3; c++) s->rgb[i * 3 + c] = key_clamp01(ah * Ch[c] + (1 - ah) * ab * Cb[c] + (1 - a) * B[c]);
        }
    // what the clips give: 8 bits per channel
    for (size_t i = 0; i < n * 3; i++) s->rgb[i] = (float)lrintf(s->rgb[i] * 255.0f) / 255.0f;
    free(body), free(hair);
    return true;
}

// --- Runs ------------------------------------------------------------------------------------------------------------

static bool key_frame(void* user, int frame, RotoRGB* out) {
    (void)frame;
    const KeyScene* s = user;
    out->w = s->w, out->h = s->h;
    out->p = malloc(sizeof(float) * 3 * (size_t)s->w * s->h);
    if (!out->p) return false;
    memcpy(out->p, s->rgb, sizeof(float) * 3 * (size_t)s->w * s->h);
    return true;
}

// The scene through roto_auto_run from its pins (one frame): the stored matte as floats. False with err.
static bool key_run(const KeyScene* s, int engine, int matting, float* alpha, double* ms, int* bits, char* err, size_t cap) {
    MaskSet set;
    Mask* m = roto_new_mask(&set, s->w, s->h);
    m->frame_start = m->frame_end = 1;
    int li = mask_add_layer(m, "Key", MASK_LAYER_MATTE);
    float pts[4][3], rad[4];
    float L = (float)(s->w > s->h ? s->w : s->h);
    for (int i = 0; i < s->npins; i++)
        pts[i][0] = s->pins[i][0] / (float)s->w, pts[i][1] = s->pins[i][1] / (float)s->h, pts[i][2] = s->pins[i][2],
        rad[i] = s->radius[i] / L;
    MaskSeed sd;
    memset(&sd, 0, sizeof sd);
    sd.frame = 1, sd.box[0] = 1, sd.box[2] = 0, sd.count = s->npins, sd.pts = pts, sd.radius = rad;
    mask_seed_set(&m->layers[li], &sd);
    RotoAutoParams p;
    roto_auto_params_default(&p);
    p.engine = engine, p.matting = matting;
    double t0 = tl_time_seconds();
    int n = roto_auto_run(m, li, 1, 1, true, key_frame, (void*)s, &p, err, cap);
    if (ms) *ms = (tl_time_seconds() - t0) * 1000.0;
    int w = 0, h = 0;
    uint16_t* a = n == 1 ? mask_matte_get16(&m->layers[li], 1, &w, &h) : NULL;
    if (bits) *bits = mask_matte_bits(&m->layers[li], 1);
    bool ok = a && w == s->w && h == s->h;
    for (size_t i = 0; ok && i < (size_t)w * h; i++) alpha[i] = (float)a[i] / 65535.0f;
    free(a);
    mask_set_free(&set);
    return ok;
}

// --- Checks -----------------------------------------------------------------------------------------------------------

static void key_setenv(const char* k, const char* v) {
#ifdef _WIN32
    _putenv_s(k, v);
#else
    setenv(k, v, 1);
#endif
}

// The data: the 16-bit mattes, the .tlroto TLROTO2 / TLROTO1, the pins' radii in the .tlend (v103).
static void test_key_files(void) {
    MaskLayer l;
    memset(&l, 0, sizeof l);
    mask_layer_defaults(&l);
    l.kind = MASK_LAYER_MATTE;
    enum { W = 70, H = 50 };
    uint16_t* a = malloc(sizeof *a * W * H);
    for (int i = 0; i < W * H; i++) a[i] = (uint16_t)((i % W) * 937 + (i / W) * 3);
    bool ok = mask_matte_set16(&l, 4, a, W, H);
    int w = 0, h = 0;
    uint16_t* b = ok ? mask_matte_get16(&l, 4, &w, &h) : NULL;
    uint8_t* b8 = mask_matte_get(&l, 4, &w, &h);
    bool same = b && w == W && h == H && memcmp(a, b, sizeof *a * W * H) == 0;
    bool round8 = b8 != NULL;
    for (int i = 0; round8 && i < W * H; i++) round8 = abs((int)b8[i] - (int)lrintf((float)a[i] / 257.0f)) <= 1;
    CHECK(same && round8 && mask_matte_bits(&l, 4) == 16, "key: matte de 16 bits (ida e volta, e a leitura em 8 bits)");
    free(b), free(b8);
    // an 8-bit matte read as 16 bits: exact (v * 257)
    uint8_t c8[W * H];
    for (int i = 0; i < W * H; i++) c8[i] = (uint8_t)(i * 7);
    mask_matte_set(&l, 5, c8, W, H);
    b = mask_matte_get16(&l, 5, &w, &h);
    bool wide = b != NULL;
    for (int i = 0; wide && i < W * H; i++) wide = b[i] == c8[i] * 257;
    CHECK(wide && mask_matte_bits(&l, 5) == 8, "key: matte de 8 bits lido em 16 (exato)");
    free(b);
    mask_layer_free(&l);
    // the scene's file: a 16-bit matte goes to TLROTO2, the pins' radii to "mlpins"
    Scene s;
    scene_init_empty(&s);
    MaskSet* set = scene_masks(&s);
    int mi = mask_set_add(set, "Key");
    Mask* m = &set->masks[mi];
    m->width = W, m->height = H, m->frame_start = 1, m->frame_end = 10;
    int ml = mask_add_layer(m, "Recorte", MASK_LAYER_MATTE);
    mask_matte_set16(&m->layers[ml], 2, a, W, H);
    mask_matte_set(&m->layers[ml], 3, c8, W, H);
    float pts[3][3] = { { 0.5f, 0.5f, 1 }, { 0.1f, 0.1f, 0 }, { 0.9f, 0.8f, 0 } };
    float rad[3] = { 0.07f, 0.0f, 0.033f };
    MaskSeed sd = { 2, { 1, 0, 0, 0 }, 3, pts, rad };
    mask_seed_set(&m->layers[ml], &sd);
    MaskSeed sd2 = { 3, { 0.1f, 0.1f, 0.6f, 0.6f }, 1, pts, NULL }; // a seed of before (no radii)
    mask_seed_set(&m->layers[ml], &sd2);
    char path[1100], err[256] = "", side[1200];
    snprintf(path, sizeof path, "%s/tests/data/tlender_key_test.tlend", TLENDER_SOURCE_DIR);
    snprintf(side, sizeof side, "%s.tlroto", path);
    View3D view;
    view3d_init(&view);
    bool saved = scene_save_file(&s, &view, path, err, sizeof err);
    char magic[9] = "";
    FILE* f = tl_fopen(side, "rb");
    if (f) {
        if (fread(magic, 1, 8, f) != 8) magic[0] = 0;
        fclose(f);
    }
    CHECK(saved && strncmp(magic, "TLROTO2", 7) == 0, "key: .tlroto TLROTO2 com um matte de 16 bits (%s)", err);
    Scene r;
    scene_init_empty(&r);
    bool loaded = scene_load_file(&r, &view, path, err, sizeof err);
    bool radii = false, mattes = false;
    if (loaded && r.masks && r.masks->count == 1) {
        MaskLayer* q = &r.masks->masks[0].layers[ml];
        const MaskSeed* g = mask_seed_get(q, 2);
        const MaskSeed* g2 = mask_seed_get(q, 3);
        radii = g && g->radius && g->count == 3 && fabsf(g->radius[0] - 0.07f) < 1e-6f && fabsf(g->radius[2] - 0.033f) < 1e-6f &&
                fabsf(mask_seed_radius(g, 1) - MASK_PIN_RADIUS_DEFAULT) < 1e-7f && g2 && !g2->radius && g2->count == 1 &&
                fabsf(mask_seed_radius(g2, 0) - MASK_PIN_RADIUS_DEFAULT) < 1e-7f;
        uint16_t* r16 = mask_matte_get16(q, 2, &w, &h);
        uint8_t* r8 = mask_matte_get(q, 3, &w, &h);
        mattes = r16 && r8 && memcmp(r16, a, sizeof *a * W * H) == 0 && memcmp(r8, c8, W * H) == 0 &&
                 mask_matte_bits(q, 2) == 16 && mask_matte_bits(q, 3) == 8;
        free(r16), free(r8);
    }
    CHECK(loaded && radii, "key: raios dos pins no .tlend v103 (e a semente sem raios, como antes) (%s)", err);
    CHECK(mattes, "key: mattes de 16 e de 8 bits lidos do TLROTO2");
    scene_clear(&r);
    // only 8-bit mattes: TLROTO1 (what the builds before v103 read)
    mask_matte_set(&m->layers[ml], 2, c8, W, H);
    scene_save_file(&s, &view, path, err, sizeof err);
    f = tl_fopen(side, "rb");
    magic[0] = 0;
    if (f) {
        if (fread(magic, 1, 8, f) != 8) magic[0] = 0;
        fclose(f);
    }
    scene_init_empty(&r);
    loaded = scene_load_file(&r, &view, path, err, sizeof err);
    uint8_t* r8 = loaded && r.masks ? mask_matte_get(&r.masks->masks[0].layers[ml], 2, &w, &h) : NULL;
    CHECK(strncmp(magic, "TLROTO1", 7) == 0 && r8 && memcmp(r8, c8, W * H) == 0, "key: só mattes de 8 bits continuam no TLROTO1");
    free(r8);
    scene_clear(&r);
    scene_masks_free(&s);
    scene_save_file(&s, &view, path, err, sizeof err);
    tl_remove_file(path);
    tl_remove_file(side);
    scene_clear(&s);
    free(a);
}

// The trimap on a known edge: a clean disk (a narrow band) and the same disk with strands (a wider band where they
// are), the pins stamped, the measures of the benchmarks against a known case.
static void test_key_trimap(void) {
    enum { W = 200, H = 160 };
    RotoRGB img = { W, H, malloc(sizeof(float) * 3 * W * H) };
    uint8_t* coarse = malloc(W * H);
    uint8_t* tri = malloc(W * H);
    float* hair = calloc(W * H, sizeof(float));
    if (!img.p || !coarse || !tri || !hair) {
        free(img.p), free(coarse), free(tri), free(hair);
        return;
    }
    // strands on the right half
    uint32_t seed = 7;
    for (int i = 0; i < 60; i++) {
        float a = -1.2f + 2.4f * key_rand(&seed);
        key_strand(hair, W, H, 100 + 50 * cosf(a), 80 + 50 * sinf(a), a, 10 + 20 * key_rand(&seed), 0.4f, 0.5f, 0.9f);
    }
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            float dx = (float)x + 0.5f - 100, dy = (float)y + 0.5f - 80;
            bool in = dx * dx + dy * dy <= 50 * 50;
            coarse[i] = in ? 255 : 0;
            float B[3];
            key_background(1, (float)x, (float)y, B);
            float a = in ? 1.0f : hair[i];
            img.p[i * 3] = a * 0.95f + (1 - a) * B[0], img.p[i * 3 + 1] = a * 0.9f + (1 - a) * B[1], img.p[i * 3 + 2] = a * 0.8f + (1 - a) * B[2];
        }
    RotoMatteParams p;
    roto_matte_params_default(&p);
    p.band = 3.0f / 200.0f; // 3 px
    float pins[2][3] = { { 100, 80, 1 }, { 10, 10, 0 } };
    float radii[2] = { 20, 8 };
    RotoSeedPx sp = { { 1, 0, 0, 0 }, 2, (const float(*)[3])pins, 6, radii };
    bool ok = roto_trimap(&img, coarse, NULL, &sp, &p, tri);
    // the band's width on the left (clean) and on the right (strands), along the middle row
    int left = 0, right = 0;
    for (int x = 0; x < 100; x++) left += tri[80 * W + x] == ROTO_TRI_UNKNOWN;
    for (int x = 100; x < W; x++) right += tri[80 * W + x] == ROTO_TRI_UNKNOWN;
    long strands = 0, covered = 0;
    for (int i = 0; i < W * H; i++)
        if (hair[i] > 0.05f && coarse[i] == 0) strands++, covered += tri[i] == ROTO_TRI_UNKNOWN;
    double rec = strands ? (double)covered / (double)strands : 0;
    CHECK(ok && left >= 4 && left <= 12 && right > left + 8,
          "key: trimap adaptativo: faixa estreita na borda limpa (%d px) e larga nos fios (%d px)", left, right);
    CHECK(rec > 0.9, "key: trimap cobre os fios para fora da máscara (%.1f%%)", rec * 100);
    CHECK(tri[80 * W + 100] == ROTO_TRI_FG && tri[80 * W + 115] == ROTO_TRI_FG && tri[10 * W + 10] == ROTO_TRI_BG &&
              tri[10 * W + 15] == ROTO_TRI_BG,
          "key: os pins (círculo inteiro) ficam conhecidos no trimap");
    // the measures: a perfect alpha has no error; one off by 0.1 everywhere: SAD = 0.1 * n / 1000, MSE = 0.01
    float* t = malloc(sizeof(float) * W * H);
    float* u = malloc(sizeof(float) * W * H);
    for (int i = 0; i < W * H; i++) t[i] = hair[i], u[i] = hair[i] + 0.1f;
    RotoMatteError e0, e1;
    roto_matte_error(t, t, W, H, NULL, &e0);
    roto_matte_error(u, t, W, H, NULL, &e1);
    CHECK(e0.sad == 0 && e0.mse == 0 && e0.grad == 0 && fabs(e1.sad - 0.1 * W * H / 1000.0) < 1e-3 && fabs(e1.mse - 0.01) < 1e-6 &&
              e1.grad < 1e-6,
          "key: medidas SAD / MSE / gradiente (%.4f %.6f %.6f)", e1.sad, e1.mse, e1.grad);
    free(t), free(u);
    free(img.p), free(coarse), free(tri), free(hair);
}

// m (w * h, 0/1) eroded in place by a square of side 2e+1 (a pixel stays when its whole square is inside).
static bool key_erode(uint8_t* m, int w, int h, int e) {
    int W = w + 1;
    int* I = calloc((size_t)W * (h + 1), sizeof(int)); // the integral of "outside"
    if (!I) return false;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            I[(size_t)(y + 1) * W + x + 1] = !m[(size_t)y * w + x] + I[(size_t)y * W + x + 1] + I[(size_t)(y + 1) * W + x] -
                                             I[(size_t)y * W + x];
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int x0 = x - e, y0 = y - e, x1 = x + e + 1, y1 = y + e + 1;
            bool keep = x0 >= 0 && y0 >= 0 && x1 <= w && y1 <= h &&
                        I[(size_t)y1 * W + x1] - I[(size_t)y0 * W + x1] - I[(size_t)y1 * W + x0] + I[(size_t)y0 * W + x0] == 0;
            m[(size_t)y * w + x] = keep;
        }
    free(I);
    return true;
}

// The object's inside stays sure (regression: the tester's failure of 25/11/2026 on the reference video, alpha 203..244
// on the shirt and the shorts). There SAM 2's probability sat between 0.1 and 0.9 over the dark shorts (dark like the
// wardrobe behind), and the trimap grew its unknown band through those pixels up to 20 bands (150 px at 1080p) INTO the
// object; ViTMatte, given the clothes as unknown, let the background through. The scene: a large person-like object
// (a gray textured shirt over dark textured shorts) over a textured background with a dark band behind the shorts,
// the segmentation sure on the shirt and unsure (0.6) on the shorts. The trimap must keep the object's inside (the
// mask eroded by 2% of the larger side) as sure object, and the matting (ViTMatte when vit, and the own) leave alpha
// >= 0.99 there.
// The scene of the interior tests (W x H = 480 x 640, row 0 at the bottom): a torso (rounded box, supersampled edge)
// with dark shorts below y = 300 over a textured background with a dark wardrobe behind the shorts, the segmentation
// sure on the shirt and unsure (0.6) on the shorts. With holes (the tester's failure of 25/11/2026, frame 1 of the
// reference video: SAM 2 left holes at 0.3..0.4 over the waistband and the hem): a waistband the segmentation drops
// (coarse 0, prob 0.35: still the shorts in the image), a real hole in the shirt (the background through it, prob 0.01)
// and a gap between the legs from the bottom edge (the background, prob 0.02). kind (n, optional): 1 waistband, 2 real
// hole, 3 leg gap, 0 elsewhere.
enum { KEY_IN_W = 480, KEY_IN_H = 640 };
static void key_interior_scene(bool holes, RotoRGB* img, uint8_t* coarse, float* prob, float* truth, uint8_t* kind) {
    for (int y = 0; y < KEY_IN_H; y++)
        for (int x = 0; x < KEY_IN_W; x++) {
            int in = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    float px = (float)x + ((float)sx + 0.5f) / 4.0f, py = (float)y + ((float)sy + 0.5f) / 4.0f;
                    float dx = fmaxf(fabsf(px - 240) - 80, 0), dy = fmaxf(fabsf(py - 330) - 210, 0);
                    bool o = dx * dx + dy * dy <= 30.0f * 30.0f;
                    if (holes) {
                        float hx = px - 240, hy = py - 450;
                        o = o && hx * hx + hy * hy > 25.0f * 25.0f && !(px > 230 && px < 250 && py < 170);
                    }
                    in += o;
                }
            size_t i = (size_t)y * KEY_IN_W + x;
            float a = (float)in / 16.0f;
            int k = 0;
            if (holes) {
                float hx = (float)x + 0.5f - 240, hy = (float)y + 0.5f - 450;
                if (x >= 190 && x < 290 && y >= 200 && y < 216) k = 1;
                else if (hx * hx + hy * hy < 30.0f * 30.0f) k = 2;
                else if (x >= 226 && x < 254 && y < 175) k = 3;
            }
            if (kind) kind[i] = (uint8_t)k;
            truth[i] = a;
            float B[3], F[3];
            key_background(0, (float)x, (float)y, B);
            float nb = key_fbm((float)x / 7.0f, (float)y / 7.0f, 31, 3);
            if (y < 330) B[0] = 0.10f + 0.12f * nb, B[1] = 0.10f + 0.10f * nb, B[2] = 0.13f + 0.12f * nb; // the wardrobe
            float nf = key_fbm((float)x / 9.0f, (float)y / 9.0f, 33, 3), st = 0.5f + 0.5f * sinf((float)y * 0.35f);
            if (y < 300) F[0] = 0.08f + 0.12f * nf, F[1] = 0.08f + 0.11f * nf, F[2] = 0.10f + 0.12f * nf; // the shorts
            else F[0] = 0.40f + 0.15f * nf + 0.05f * st, F[1] = 0.40f + 0.14f * nf + 0.05f * st, F[2] = 0.42f + 0.15f * nf + 0.05f * st;
            for (int c = 0; c < 3; c++) img->p[i * 3 + c] = (float)lrintf((a * F[c] + (1 - a) * B[c]) * 255.0f) / 255.0f;
            coarse[i] = a >= 0.5f ? 255 : 0;
            prob[i] = a < 0.5f ? 0.02f : (y < 300 ? 0.6f : 0.98f); // SAM sure on the shirt, unsure on the shorts
            if (k == 1) coarse[i] = 0, prob[i] = 0.35f;          // the waistband SAM drops
            if (k == 2 && a < 0.5f) prob[i] = 0.01f;              // the background seen through the shirt
        }
}

static void test_key_interior(bool vit) {
    enum { W = KEY_IN_W, H = KEY_IN_H };
    size_t n = (size_t)W * H;
    RotoRGB img = { W, H, malloc(sizeof(float) * 3 * n) };
    uint8_t* coarse = malloc(n);
    uint8_t* inner = malloc(n);
    uint8_t* tri = malloc(n);
    float* prob = malloc(sizeof(float) * n);
    float* truth = malloc(sizeof(float) * n);
    uint16_t* out = malloc(sizeof(uint16_t) * n);
    if (!img.p || !coarse || !inner || !tri || !prob || !truth || !out) {
        free(img.p), free(coarse), free(inner), free(tri), free(prob), free(truth), free(out);
        return;
    }
    key_interior_scene(false, &img, coarse, prob, truth, NULL);
    for (size_t i = 0; i < n; i++) inner[i] = coarse[i] != 0;
    int e = (int)lrintf(0.02f * (float)H);
    key_erode(inner, W, H, e);
    long nin = 0, notfg = 0;
    RotoMatteParams p;
    roto_matte_params_default(&p);
    bool ok = roto_trimap(&img, coarse, prob, NULL, &p, tri);
    for (size_t i = 0; i < n; i++)
        if (inner[i]) nin++, notfg += tri[i] != ROTO_TRI_FG;
    CHECK(ok && nin > 0 && notfg == 0,
          "key: interior: o trimap deixa o interior do objeto como frente certa (%ld de %ld px fora da frente, máscara "
          "erodida %d px) [falha do tester 25/11/2026]", notfg, nin, e);
    // through the whole chain: the own matting, and ViTMatte when installed
    for (int k = 0; k < 2; k++) {
        if (k == 1 && !vit) break;
        RotoMatteParams mp = p;
        mp.matting = k == 0 ? ROTO_MATTING_OWN : ROTO_MATTING_VITMATTE;
        mp.high_quality = false;
        RotoAutoParams ap;
        roto_auto_params_default(&ap);
        char err[512] = "";
        bool ran = roto_matte_frame(&img, coarse, prob, NULL, &mp, &ap, out, err, sizeof err);
        long low = 0;
        int mn = 65535;
        double sad_edge = 0;
        for (size_t i = 0; ran && i < n; i++) {
            if (inner[i]) {
                low += out[i] < 64880; // 0.99
                if (out[i] < mn) mn = out[i];
            }
            sad_edge += fabs((double)out[i] / 65535.0 - truth[i]);
        }
        CHECK(ran && low == 0, "key: interior: %s deixa alfa >= 0,99 no interior (%ld px abaixo, mínimo %.3f; SAD %.2f) %s",
              k == 0 ? "recorte próprio" : "ViTMatte", low, (double)mn / 65535.0, sad_edge / 1000.0, err);
    }
    free(img.p), free(coarse), free(inner), free(tri), free(prob), free(truth), free(out);
}

// The segmentation's holes (regression: the tester's failure of 25/11/2026 on frame 1 of the reference video, the
// shorts' waistband and hem at 227..251): a hole where SAM 2 was only unsure (0.35) becomes sure object in the trimap
// and alpha >= 0.99 after the matting; a real hole (SAM sure of the background) and the gap between the legs (open to
// the frame's edge) stay background.
static void test_key_holes(bool vit) {
    enum { W = KEY_IN_W, H = KEY_IN_H };
    size_t n = (size_t)W * H;
    RotoRGB img = { W, H, malloc(sizeof(float) * 3 * n) };
    uint8_t* coarse = malloc(n);
    uint8_t* kind = malloc(n);
    uint8_t* tri = malloc(n);
    float* prob = malloc(sizeof(float) * n);
    float* truth = malloc(sizeof(float) * n);
    uint16_t* out = malloc(sizeof(uint16_t) * n);
    if (!img.p || !coarse || !kind || !tri || !prob || !truth || !out) {
        free(img.p), free(coarse), free(kind), free(tri), free(prob), free(truth), free(out);
        return;
    }
    key_interior_scene(true, &img, coarse, prob, truth, kind);
    RotoMatteParams p;
    roto_matte_params_default(&p);
    bool ok = roto_trimap(&img, coarse, prob, NULL, &p, tri);
    // the real hole's and the leg gap's middles: never filled (they may be unknown: the band reaches into them)
    long nw = 0, wfg = 0, nr = 0, rfg = 0, ng = 0, gfg = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            size_t i = (size_t)y * W + x;
            float hx = (float)x + 0.5f - 240, hy = (float)y + 0.5f - 450;
            if (kind[i] == 1) nw++, wfg += tri[i] == ROTO_TRI_FG;
            if (hx * hx + hy * hy < 15.0f * 15.0f) nr++, rfg += tri[i] == ROTO_TRI_FG;
            if (x >= 236 && x < 244 && y < 150) ng++, gfg += tri[i] == ROTO_TRI_FG;
        }
    CHECK(ok && nw > 0 && wfg == nw && nr > 0 && rfg == 0 && ng > 0 && gfg == 0,
          "key: buracos: o buraco incerto do SAM vira frente certa (%ld de %ld px); o buraco real (%ld de %ld px) e o vão "
          "das pernas (%ld de %ld px) não viram frente [falha do tester 25/11/2026]", wfg, nw, rfg, nr, gfg, ng);
    for (int k = 0; k < 2; k++) {
        if (k == 1 && !vit) break;
        RotoMatteParams mp = p;
        mp.matting = k == 0 ? ROTO_MATTING_OWN : ROTO_MATTING_VITMATTE;
        mp.high_quality = false;
        RotoAutoParams ap;
        roto_auto_params_default(&ap);
        char err[512] = "";
        bool ran = roto_matte_frame(&img, coarse, prob, NULL, &mp, &ap, out, err, sizeof err);
        long low = 0, no = 0;
        double open = 0;
        int mn = 65535;
        for (int y = 0; ran && y < H; y++)
            for (int x = 0; x < W; x++) {
                size_t i = (size_t)y * W + x;
                float hx = (float)x + 0.5f - 240, hy = (float)y + 0.5f - 450;
                if (kind[i] == 1) {
                    low += out[i] < 64880; // 0.99
                    if (out[i] < mn) mn = out[i];
                }
                if (hx * hx + hy * hy < 15.0f * 15.0f || (x >= 236 && x < 244 && y < 150)) no++, open += out[i] / 65535.0;
            }
        open = no ? open / (double)no : 1;
        CHECK(ran && low == 0 && open < 0.25,
              "key: buracos: %s deixa alfa >= 0,99 no buraco incerto (%ld px abaixo, mínimo %.3f) e os vãos reais abertos "
              "(alfa médio %.3f no meio deles) %s",
              k == 0 ? "recorte próprio" : "ViTMatte", low, (double)mn / 65535.0, open, err);
    }
    free(img.p), free(coarse), free(kind), free(tri), free(prob), free(truth), free(out);
}

// Dark clothes over a dark background and a narrow gap between the legs (regression: the tester's failure of
// 25/11/2026 on frame 1 of the reference video). The shorts' sides: SAM 2 unsure there (0.2..0.45, so its mask at 0.5
// left an 18 px strip of the shorts out) in front of a dark wardrobe of the shorts' own colors, a bright hand just
// above the side (its colors leaked into the object's colors carried over the crop); the trimap's band around the
// wrong edge reached 45 px into the shorts and ViTMatte gave them 0.6..0.98. The gap: 26 px of a blue wall between the
// calves, SAM sure of it (0.005), a smear of SAM's low resolution (0.2) on the wall beside the other leg; the whole gap
// was unknown and ViTMatte filled it (alpha > 0.5 on 31% of it). Measured on the whole clothes (the true mask of the
// shirt and the shorts eroded 6 px: at most 1% under 250 / 255) and on the gap (at most 2% over 0.5), with the own
// matting and with ViTMatte when installed. Row 0 at the bottom.
enum { KEY_DK_W = 480, KEY_DK_H = 640 };
// The object's part at (px, py): 0 none, 1 shirt, 2 shorts, 3 skin (legs, arm and hand).
static int key_dark_part(float px, float py) {
    float dx = fmaxf(fabsf(px - 240) - 70, 0), dy = fmaxf(fabsf(py - 465) - 115, 0);
    if (py >= 200 && py < 335 && px >= 160 && px < 320) return 2;                         // the shorts
    if (dx * dx + dy * dy <= 20.0f * 20.0f) return 1;                                     // the shirt
    if (py < 205 && ((px >= 172 && px < 228) || (px >= 254 && px < 310))) return 3;        // the legs (gap 228..254)
    if ((px >= 328 && px < 352 && py >= 300 && py < 540) || (px - 340) * (px - 340) + (py - 300) * (py - 300) < 400)
        return 3; // the arm and the hand, over the shorts' right side
    return 0;
}
static void key_dark_scene(RotoRGB* img, uint8_t* coarse, float* prob, float* truth, uint8_t* cloth) {
    for (int y = 0; y < KEY_DK_H; y++)
        for (int x = 0; x < KEY_DK_W; x++) {
            int cnt[4] = { 0 };
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++)
                    cnt[key_dark_part((float)x + ((float)sx + 0.5f) / 4.0f, (float)y + ((float)sy + 0.5f) / 4.0f)]++;
            size_t i = (size_t)y * KEY_DK_W + x;
            float a = (float)(16 - cnt[0]) / 16.0f;
            int part = cnt[1] >= cnt[2] && cnt[1] >= cnt[3] ? 1 : (cnt[2] >= cnt[3] ? 2 : 3);
            truth[i] = a;
            cloth[i] = cnt[0] == 0 && (cnt[1] == 16 || cnt[2] == 16);
            float n = key_fbm((float)x / 7.0f, (float)y / 7.0f, 41, 3), m = key_fbm((float)x / 30.0f, (float)y / 30.0f, 43, 3);
            float B[3], F[3];
            B[0] = 0.10f + 0.10f * n, B[1] = 0.22f + 0.15f * n, B[2] = 0.50f + 0.20f * m; // a blue textured wall
            if (x >= 300 && y >= 150 && y < 350) // a dark wardrobe behind the shorts' right side: the shorts' own colors
                B[0] = 0.07f + 0.05f * n, B[1] = 0.08f + 0.04f * n, B[2] = 0.09f + 0.05f * n;
            else if (x < 175 && y >= 190 && y < 345) // the wall's shadow behind the left side
                B[0] = 0.08f + 0.05f * n, B[1] = 0.11f + 0.05f * n, B[2] = 0.22f + 0.08f * m;
            float nf = key_fbm((float)x / 5.0f, (float)y / 5.0f, 45, 3);
            if (part == 1) F[0] = F[1] = 0.38f + 0.12f * nf, F[2] = 0.40f + 0.12f * nf;
            else if (part == 2) F[0] = 0.06f + 0.06f * nf, F[1] = 0.07f + 0.06f * nf, F[2] = 0.08f + 0.06f * nf;
            else F[0] = 0.58f + 0.10f * nf, F[1] = 0.40f + 0.08f * nf, F[2] = 0.31f + 0.07f * nf;
            for (int c = 0; c < 3; c++) img->p[i * 3 + c] = (float)lrintf((a * F[c] + (1 - a) * B[c]) * 255.0f) / 255.0f;
            // SAM 2: sure of the shirt, the skin and the background; unsure over the shorts (0.55..0.85) and more so on
            // their sides (0.2..0.45 within 18 px of the edge: out of its mask)
            float p = a >= 0.5f ? 0.95f : 0.01f;
            if (part == 2 && a >= 0.5f) {
                float side = fminf((float)x + 0.5f - 160, 320 - ((float)x + 0.5f));
                p = side < 18 ? 0.2f + 0.25f * n : 0.55f + 0.3f * n;
            }
            if (a < 0.5f && x >= 228 && x < 254 && y < 200) p = 0.005f;            // the gap between the calves
            if (a < 0.5f && x >= 310 && x < 322 && y >= 20 && y < 180) p = 0.2f;  // a smear beside the other leg
            prob[i] = p;
            coarse[i] = p >= 0.5f ? 255 : 0;
        }
}

static void test_key_dark_and_gap(bool vit) {
    enum { W = KEY_DK_W, H = KEY_DK_H };
    size_t n = (size_t)W * H;
    RotoRGB img = { W, H, malloc(sizeof(float) * 3 * n) };
    uint8_t* coarse = malloc(n);
    uint8_t* cloth = malloc(n);
    float* prob = malloc(sizeof(float) * n);
    float* truth = malloc(sizeof(float) * n);
    uint16_t* out = malloc(sizeof(uint16_t) * n);
    if (!img.p || !coarse || !cloth || !prob || !truth || !out) {
        free(img.p), free(coarse), free(cloth), free(prob), free(truth), free(out);
        return;
    }
    key_dark_scene(&img, coarse, prob, truth, cloth);
    key_erode(cloth, W, H, 6);
    for (int k = 0; k < 2; k++) {
        if (k == 1 && !vit) break;
        RotoMatteParams mp;
        roto_matte_params_default(&mp);
        mp.matting = k == 0 ? ROTO_MATTING_OWN : ROTO_MATTING_VITMATTE;
        mp.high_quality = false;
        RotoAutoParams ap;
        roto_auto_params_default(&ap);
        char err[512] = "";
        bool ran = roto_matte_frame(&img, coarse, prob, NULL, &mp, &ap, out, err, sizeof err);
        long nc = 0, low = 0, ng = 0, open = 0;
        int mn = 65535;
        for (int y = 0; ran && y < H; y++)
            for (int x = 0; x < W; x++) {
                size_t i = (size_t)y * W + x;
                if (cloth[i]) {
                    nc++, low += out[i] < 250 * 257;
                    if (out[i] < mn) mn = out[i];
                }
                if (x >= 228 && x < 254 && y >= 10 && y < 195 && truth[i] == 0) ng++, open += out[i] > 32768;
            }
        double pl = nc ? (double)low / (double)nc : 1, pg = ng ? (double)open / (double)ng : 1;
        CHECK(ran && nc > 0 && ng > 0 && pl <= 0.01 && pg <= 0.02,
              "key: roupa escura e vão: %s deixa %.2f%% da roupa (erodida 6 px, %ld px) abaixo de 250 (mínimo %.3f) e "
              "%.2f%% do vão (%ld px) acima de 0,5 [falha do tester 25/11/2026, quadro 1] %s",
              k == 0 ? "recorte próprio" : "ViTMatte", 100 * pl, nc, (double)mn / 65535.0, 100 * pg, ng, err);
        if (getenv("TLENDER_KEY_DUMP")) { // the scene, the alpha and the trimap
            int tw = 0, th = 0;
            const uint8_t* tri = roto_matte_last_trimap(&tw, &th);
            uint8_t* px = malloc(n * 4 * 3);
            for (int y = 0; px && y < H; y++)
                for (int x = 0; x < W; x++) {
                    size_t i = (size_t)y * W + x;
                    for (int p = 0; p < 3; p++) {
                        uint8_t* o = px + ((size_t)(H - 1 - y) * W * 3 + (size_t)p * W + x) * 4;
                        for (int c = 0; c < 3; c++)
                            o[c] = p == 0 ? (uint8_t)lrintf(img.p[i * 3 + c] * 255) : p == 1 ? (uint8_t)(out[i] >> 8) : (tri && tw == W ? tri[i] : 0);
                        o[3] = 255;
                    }
                }
            char fp[64];
            snprintf(fp, sizeof fp, "key_dump_escuro_%d.png", k);
            if (px) png_write_rgba(fp, px, W * 3, H);
            free(px);
        }
    }
    free(img.p), free(coarse), free(cloth), free(prob), free(truth), free(out);
}

// The catalog and the installer: the key's models, size and SHA-256 checked; installs ViTMatte from
// external/matte/downloads into a folder of the test (never the user's). True when ViTMatte-S is ready.
static bool test_key_models(void) {
    const MocapModelInfo* list[4];
    int n = mocap_model_set(MOCAP_SET_KEY, list, 4);
    const MocapModelInfo* hq[4];
    int nh = mocap_model_set(MOCAP_SET_KEY_HQ, hq, 4);
    const MocapModelInfo* live[16];
    int nl = mocap_model_set(MOCAP_SET_LIVE, live, 16);
    bool mocap_clean = true;
    for (int i = 0; i < nl; i++) mocap_clean &= live[i]->kind != MOCAP_MODEL_MATTE;
    CHECK(n == 1 && strcmp(list[0]->id, "matte-vitmatte-s") == 0 && nh == 1 && strcmp(hq[0]->id, "matte-vitmatte-b") == 0 &&
              strcmp(list[0]->license, "Apache 2.0") == 0 && strlen(list[0]->sha256) == 64 && mocap_clean,
          "key: catálogo com o ViTMatte S e B (licença, SHA-256), fora dos conjuntos do mocap");
    char models[1100], dl[1100];
    snprintf(models, sizeof models, "%s/tests/data/key_models_tmp", TLENDER_SOURCE_DIR);
    key_setenv("TLENDER_MATTE_MODELS", models);
    char md[1100];
    matte_models_dir(md, sizeof md);
    CHECK(strcmp(md, models) == 0, "key: TLENDER_MATTE_MODELS muda a pasta dos modelos do recorte");
    snprintf(dl, sizeof dl, "%s/external/matte/downloads", TLENDER_SOURCE_DIR);
    // a file with the right name and size but other bytes is refused
    char bad[1100], p[1200];
    snprintf(bad, sizeof bad, "%s/tests/data/key_bad_tmp", TLENDER_SOURCE_DIR);
    tl_make_dirs(bad);
    const MocapModelInfo* s = mocap_model_find("matte-vitmatte-s");
    snprintf(p, sizeof p, "%s/%s", bad, s->file);
    FILE* f = tl_fopen(p, "wb");
    if (f) {
        static uint8_t junk[1 << 16];
        for (uint64_t k = 0; k < s->size; k += sizeof junk) fwrite(junk, 1, s->size - k < sizeof junk ? (size_t)(s->size - k) : sizeof junk, f);
        fclose(f);
    }
    char err[512] = "", badm[1100];
    snprintf(badm, sizeof badm, "%s/models", bad);
    key_setenv("TLENDER_MATTE_MODELS", badm); // an empty folder: nothing installed there before
    bool ok = mocap_model_install(s, bad, NULL, NULL, err, sizeof err);
    CHECK(!ok && strstr(err, "SHA-256") && !mocap_model_installed(s), "key: arquivo errado recusado (%s)", err);
    key_setenv("TLENDER_MATTE_MODELS", models);
    tl_remove_file(p);
    char probe[1200];
    snprintf(probe, sizeof probe, "%s/%s", dl, s->file);
    int64_t size = 0, mt = 0;
    if (!tl_file_info(probe, &size, &mt)) {
        printf("    AVISO: ViTMatte não está em external/matte/downloads (tools/fetch_matte_models.ps1): as partes com ele foram puladas\n");
        return false;
    }
    if (!mocap_model_installed(s)) {
        double t0 = tl_time_seconds();
        ok = mocap_model_install(s, dl, NULL, NULL, err, sizeof err);
        CHECK(ok, "key: instalar o ViTMatte-S pelo catálogo (%s)", err);
        printf("    ViTMatte-S instalado em %.1f s\n", tl_time_seconds() - t0);
    }
    const MocapModelInfo* b = mocap_model_find("matte-vitmatte-b");
    snprintf(probe, sizeof probe, "%s/%s", dl, b->file);
    if (tl_file_info(probe, &size, &mt) && !mocap_model_installed(b)) {
        ok = mocap_model_install(b, dl, NULL, NULL, err, sizeof err);
        CHECK(ok, "key: instalar o ViTMatte-B pelo catálogo (%s)", err);
    }
    return mocap_model_installed(s);
}

// ViTMatte against the PyTorch model (hustvl's weights through transformers, tools/matte_ref.py) on the committed
// reference: the same pipeline as the official processor.
static void test_key_vitmatte_ref(void) {
    char dir[1100], p[1200], err[512] = "";
    snprintf(dir, sizeof dir, "%s/tests/data/matte", TLENDER_SOURCE_DIR);
    int w = 0, h = 0, tw = 0, th = 0;
    snprintf(p, sizeof p, "%s/key_ref_rgb.png", dir);
    uint8_t* rgba = png_read_rgba(p, &w, &h, err, sizeof err);
    snprintf(p, sizeof p, "%s/key_ref_tri.png", dir);
    uint8_t* trgba = png_read_rgba(p, &tw, &th, err, sizeof err);
    snprintf(p, sizeof p, "%s/key_ref_alpha_s.u16", dir);
    FILE* f = tl_fopen(p, "rb");
    uint16_t* ref = rgba && f ? malloc(sizeof *ref * (size_t)w * h) : NULL;
    bool have = rgba && trgba && tw == w && th == h && ref && fread(ref, sizeof *ref, (size_t)w * h, f) == (size_t)w * h;
    if (f) fclose(f);
    if (!have) {
        printf("    AVISO: sem a referência do ViTMatte em tests/data/matte (tools/matte_ref.py): pulada\n");
        free(rgba), free(trgba), free(ref);
        return;
    }
    RotoRGB img = { 0 };
    roto_rgb_from_rgba(&img, rgba, w, h);
    uint8_t* tri = malloc((size_t)w * h);
    float* a = malloc(sizeof(float) * (size_t)w * h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) tri[(size_t)y * w + x] = trgba[((size_t)(h - 1 - y) * w + x) * 4];
    RotoMatteNet* net = roto_matte_get(false, err, sizeof err);
    bool ok = net && roto_matte_vitmatte_raw(net, &img, tri, a, err, sizeof err);
    double mx = 0, mean = 0;
    for (int y = 0; ok && y < h; y++)
        for (int x = 0; x < w; x++) {
            double d = fabs((double)a[(size_t)y * w + x] - ref[(size_t)(h - 1 - y) * w + x] / 65535.0);
            mx = d > mx ? d : mx, mean += d;
        }
    mean /= (double)w * h;
    CHECK(ok && mean < 0.002 && mx < 0.05, "key: ViTMatte-S igual ao PyTorch (média %.5f, pior %.4f; %s) %s", mean, mx,
          net ? roto_matte_device(net) : "-", err);
    free(rgba), free(trgba), free(ref), free(tri), free(a);
    roto_rgb_free(&img);
}

// The scenes: the matting of before against the key's (own and ViTMatte), SAD / MSE / gradient against the truth.
static void test_key_scenes(bool vit) {
    char why[512] = "";
    bool sam = roto_sam_available(why, sizeof why);
    if (!sam) printf("    AVISO: SAM 2 não instalado (%s): a segmentação é a própria\n", why);
    int engine = sam ? ROTO_ENGINE_SAM : ROTO_ENGINE_OWN;
    const char* mname[4] = { "auto", "ViTMatte", "próprio", "antes (borda)" };
    for (int sc = 0; sc < 3; sc++) {
        KeyScene s;
        if (!key_scene(&s, sc, 640, 480)) continue;
        size_t n = (size_t)s.w * s.h;
        float* a = malloc(sizeof(float) * n);
        RotoMatteError e[4];
        bool ran[4] = { false };
        double ms[4] = { 0 };
        const int order[3] = { ROTO_MATTING_EDGE, ROTO_MATTING_OWN, ROTO_MATTING_VITMATTE };
        for (int k = 0; k < 3 && a; k++) {
            int mt = order[k];
            if (mt == ROTO_MATTING_VITMATTE && !vit) continue;
            char err[512] = "";
            int bits = 0;
            ran[mt] = key_run(&s, engine, mt, a, &ms[mt], &bits, err, sizeof err);
            CHECK(ran[mt], "key: %s / %s rodou (%s)", s.name, mname[mt], err);
            if (!ran[mt]) continue;
            roto_matte_error(a, s.truth, s.w, s.h, NULL, &e[mt]);
            if (getenv("TLENDER_KEY_DUMP")) { // the alpha of each matting
                uint8_t* px = malloc(n * 4);
                for (int y = 0; px && y < s.h; y++)
                    for (int x = 0; x < s.w; x++) {
                        size_t o = ((size_t)(s.h - 1 - y) * s.w + x) * 4;
                        px[o] = px[o + 1] = px[o + 2] = (uint8_t)lrintf(a[(size_t)y * s.w + x] * 255), px[o + 3] = 255;
                    }
                char fp[300];
                snprintf(fp, sizeof fp, "key_dump_%d_alpha_%d.png", sc, mt);
                if (px) png_write_rgba(fp, px, s.w, s.h);
                free(px);
            }
            if (mt != ROTO_MATTING_EDGE) { // the chain's trimap: how much of the true edge it covers
                int tw = 0, th = 0;
                const uint8_t* tri = roto_matte_last_trimap(&tw, &th);
                long edge = 0, cov = 0, unk = 0;
                if (tri && tw == s.w && th == s.h) {
                    for (size_t i = 0; i < n; i++) {
                        bool t = s.truth[i] > 0.1f && s.truth[i] < 0.9f; // the true edge (its faintest fringes aside)
                        edge += t, cov += t && tri[i] == ROTO_TRI_UNKNOWN, unk += tri[i] == ROTO_TRI_UNKNOWN;
                    }
                    double rec = edge ? (double)cov / (double)edge : 1;
                    printf("    %-12s trimap: %.1f%% do quadro desconhecido, cobre %.1f%% da borda verdadeira\n", s.name,
                           100.0 * (double)unk / (double)n, 100.0 * rec);
                    if (mt == ROTO_MATTING_VITMATTE) // (the own matting's band is narrower on purpose)
                        CHECK(rec > 0.7, "key: %s: o trimap cobre a borda verdadeira (alfa de 0,1 a 0,9: %.1f%%)", s.name, 100.0 * rec);
                    if (getenv("TLENDER_KEY_DUMP")) { // the scene, its truth and the trimap as PNGs
                        uint8_t* px = malloc(n * 4);
                        char fp[300];
                        for (int img = 0; px && img < 3; img++) {
                            for (int y = 0; y < s.h; y++)
                                for (int x = 0; x < s.w; x++) {
                                    size_t i = (size_t)y * s.w + x, o = ((size_t)(s.h - 1 - y) * s.w + x) * 4;
                                    for (int c = 0; c < 3; c++)
                                        px[o + c] = img == 0 ? (uint8_t)lrintf(s.rgb[i * 3 + c] * 255)
                                                  : img == 1 ? (uint8_t)lrintf(s.truth[i] * 255) : tri[i];
                                    px[o + 3] = 255;
                                }
                            snprintf(fp, sizeof fp, "key_dump_%d_%d.png", sc, img);
                            png_write_rgba(fp, px, s.w, s.h);
                        }
                        free(px);
                    }
                }
            }
            if (mt != ROTO_MATTING_EDGE) CHECK(bits == 16, "key: %s / %s guardado em 16 bits", s.name, mname[mt]);
            const RotoAutoReport* r = roto_auto_last_report();
            printf("    %-12s %-14s SAD %8.3f  MSE %.5f  grad %8.3f  %6.0f ms  %s%s\n", s.name, mname[mt], e[mt].sad, e[mt].mse,
                   e[mt].grad, ms[mt], r->matte_device[0] ? r->matte_device : "", r->sam ? " (SAM 2)" : " (próprio)");
        }
        if (ran[ROTO_MATTING_EDGE] && ran[ROTO_MATTING_OWN])
            CHECK(e[ROTO_MATTING_OWN].sad < e[ROTO_MATTING_EDGE].sad && e[ROTO_MATTING_OWN].mse < e[ROTO_MATTING_EDGE].mse,
                  "key: %s: o recorte próprio novo abaixo do de antes (SAD %.2f < %.2f, MSE %.5f < %.5f)", s.name,
                  e[ROTO_MATTING_OWN].sad, e[ROTO_MATTING_EDGE].sad, e[ROTO_MATTING_OWN].mse, e[ROTO_MATTING_EDGE].mse);
        if (ran[ROTO_MATTING_EDGE] && ran[ROTO_MATTING_VITMATTE])
            CHECK(e[ROTO_MATTING_VITMATTE].sad < e[ROTO_MATTING_EDGE].sad && e[ROTO_MATTING_VITMATTE].mse < e[ROTO_MATTING_EDGE].mse &&
                      e[ROTO_MATTING_VITMATTE].grad < e[ROTO_MATTING_EDGE].grad,
                  "key: %s: a cadeia nova (ViTMatte) abaixo do caminho de antes (SAD %.2f < %.2f, MSE %.5f < %.5f, grad %.2f < %.2f)",
                  s.name, e[ROTO_MATTING_VITMATTE].sad, e[ROTO_MATTING_EDGE].sad, e[ROTO_MATTING_VITMATTE].mse,
                  e[ROTO_MATTING_EDGE].mse, e[ROTO_MATTING_VITMATTE].grad, e[ROTO_MATTING_EDGE].grad);
        free(a);
        key_scene_free(&s);
    }
    if (!vit) printf("    AVISO: ViTMatte não instalado: a comparação da cadeia nova com ele foi pulada\n");
}

// Regression (the Lead's report of 25/11/2026: `key` without SAM 2 failed on main): with the own segmentation (GrabCut,
// no probability) the trimap's band went only 1.5 bands into the mask, which overshoots the hair and the soft edges, and
// the own matting came out worse than the edge's softening (hair SAD 6.61 > 6.52, soft edge 9.33 > 9.15). Without SAM
// installed test_key_scenes already checks this; with it, this runs the own segmentation on purpose.
static void test_key_scenes_grabcut(void) {
    char why[512] = "";
    if (!roto_sam_available(why, sizeof why)) return; // (test_key_scenes ran with the own segmentation)
    for (int sc = 0; sc < 3; sc++) {
        KeyScene s;
        if (!key_scene(&s, sc, 640, 480)) continue;
        float* a = malloc(sizeof(float) * (size_t)s.w * s.h);
        RotoMatteError eo, ee;
        char err[512] = "";
        bool ok = a && key_run(&s, ROTO_ENGINE_OWN, ROTO_MATTING_EDGE, a, NULL, NULL, err, sizeof err);
        if (ok) roto_matte_error(a, s.truth, s.w, s.h, NULL, &ee);
        ok = ok && key_run(&s, ROTO_ENGINE_OWN, ROTO_MATTING_OWN, a, NULL, NULL, err, sizeof err);
        if (ok) roto_matte_error(a, s.truth, s.w, s.h, NULL, &eo);
        CHECK(ok && eo.sad < ee.sad && eo.mse < ee.mse,
              "key: %s sem SAM (GrabCut): o recorte próprio abaixo do de antes (SAD %.2f < %.2f, MSE %.5f < %.5f) %s", s.name,
              ok ? eo.sad : 0, ok ? ee.sad : 0, ok ? eo.mse : 0, ok ? ee.mse : 0, err);
        free(a);
        key_scene_free(&s);
    }
}

static void test_key_all(void) {
    test_key_files();
    test_key_trimap();
    bool vit = test_key_models();
    char why[512] = "";
    if (vit && !roto_matte_available(false, why, sizeof why)) { // the model is there, the runtime is not
        printf("    AVISO: ViTMatte instalado, mas sem o ONNX Runtime (%s): as partes com ele foram puladas\n", why);
        vit = false;
    }
    if (vit) test_key_vitmatte_ref();
    test_key_interior(vit);
    test_key_holes(vit);
    test_key_dark_and_gap(vit);
    test_key_scenes(vit);
    test_key_scenes_grabcut();
    test_key_a2_all(vit);
    roto_matte_release_all();
    test_key_video_check();
}

// tlender_tests key-ref <folder>: the reference's input, the hair scene at 320 x 240 with a trimap from its truth
// (unknown where 0 < alpha < 1, grown 4 px): key_ref_rgb.png, key_ref_tri.png (tools/matte_ref.py writes
// key_ref_alpha_s.u16 next to them).
static int make_key_ref(const char* dir) {
    KeyScene s;
    const char* sc = getenv("TLENDER_KEY_REF_SCENE"); // another scene (a look at the model on it), 0: the reference's
    if (!key_scene(&s, sc ? atoi(sc) : 0, sc ? 640 : 320, sc ? 480 : 240)) return 1;
    int w = s.w, h = s.h;
    uint8_t* rgba = malloc((size_t)w * h * 4);
    uint8_t* trgba = malloc((size_t)w * h * 4);
    uint8_t* u = calloc((size_t)w * h, 1);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            if (s.truth[i] > 0.004f && s.truth[i] < 0.996f)
                for (int dy = -4; dy <= 4; dy++)
                    for (int dx = -4; dx <= 4; dx++)
                        if (x + dx >= 0 && y + dy >= 0 && x + dx < w && y + dy < h) u[(size_t)(y + dy) * w + x + dx] = 1;
        }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x, o = ((size_t)(h - 1 - y) * w + x) * 4;
            for (int c = 0; c < 3; c++) rgba[o + c] = (uint8_t)lrintf(s.rgb[i * 3 + c] * 255.0f);
            rgba[o + 3] = 255;
            uint8_t t = u[i] ? 128 : (s.truth[i] >= 0.5f ? 255 : 0);
            trgba[o] = trgba[o + 1] = trgba[o + 2] = t, trgba[o + 3] = 255;
        }
    char p[1200];
    tl_make_dirs(dir);
    snprintf(p, sizeof p, "%s/key_ref_rgb.png", dir);
    bool ok = png_write_rgba(p, rgba, w, h);
    snprintf(p, sizeof p, "%s/key_ref_tri.png", dir);
    ok = png_write_rgba(p, trgba, w, h) && ok;
    printf("key-ref: %s (%dx%d) %s\n", dir, w, h, ok ? "ok" : "ERRO");
    free(rgba), free(trgba), free(u);
    key_scene_free(&s);
    return ok ? 0 : 1;
}

// tlender_tests bench-key [tile]: the hair scene at 1920 x 1080 from its true mask (binary, as a segmentation gives it): ms of
// the trimap, of the own matting and of ViTMatte on the GPU and on the CPU (the second run: the first loads the
// model), and their SAD. The models from tests/data/key_models_tmp (the key test installs them there).
static int bench_key(int tile) {
    char models[1100];
    snprintf(models, sizeof models, "%s/tests/data/key_models_tmp", TLENDER_SOURCE_DIR);
    if (!getenv("TLENDER_MATTE_MODELS")) key_setenv("TLENDER_MATTE_MODELS", models);
    KeyScene s;
    if (!key_scene(&s, 0, 1920, 1080)) return 1;
    size_t n = (size_t)s.w * s.h;
    uint8_t* coarse = malloc(n);
    uint8_t* tri = malloc(n);
    float* a = malloc(sizeof(float) * n);
    if (!coarse || !tri || !a) return 1;
    for (size_t i = 0; i < n; i++) coarse[i] = s.truth[i] >= 0.5f ? 255 : 0;
    RotoRGB img = { s.w, s.h, s.rgb };
    RotoMatteParams p;
    roto_matte_params_default(&p);
    if (tile >= 256) p.tile = tile;
    double t0 = tl_time_seconds();
    roto_trimap(&img, coarse, NULL, NULL, &p, tri);
    double t1 = tl_time_seconds();
    long unk = 0;
    for (size_t i = 0; i < n; i++) unk += tri[i] == ROTO_TRI_UNKNOWN;
    printf("bench-key 1920x1080 (cabelo): trimap %.0f ms, %.1f%% desconhecido\n", (t1 - t0) * 1000, 100.0 * (double)unk / (double)n);
    RotoMatteError e;
    t0 = tl_time_seconds();
    roto_matte_own(&img, tri, coarse, a);
    t1 = tl_time_seconds();
    roto_matte_error(a, s.truth, s.w, s.h, NULL, &e);
    printf("  próprio: %.0f ms, SAD %.2f, MSE %.5f\n", (t1 - t0) * 1000, e.sad, e.mse);
    for (int cpu = 0; cpu < 2; cpu++) {
        key_setenv("TLENDER_NN_CPU", cpu ? "1" : "0");
        roto_matte_release_all();
        char err[512] = "";
        RotoMatteNet* net = roto_matte_get(false, err, sizeof err);
        if (!net) {
            printf("  ViTMatte: %s\n", err);
            break;
        }
        double best = 1e30;
        for (int r = 0; r < 2; r++) {
            t0 = tl_time_seconds();
            bool ok = roto_matte_vitmatte(net, &img, tri, &p, a, err, sizeof err);
            t1 = tl_time_seconds();
            if (!ok) printf("  ViTMatte: %s\n", err);
            if (r > 0 || !ok) best = t1 - t0;
            if (!ok) break;
        }
        roto_matte_error(a, s.truth, s.w, s.h, NULL, &e);
        printf("  %s (%s): %.0f ms, SAD %.2f, MSE %.5f\n", roto_matte_model(net), roto_matte_device(net), best * 1000, e.sad, e.mse);
    }
    key_setenv("TLENDER_NN_CPU", "");
    roto_matte_release_all();
    free(coarse), free(tri), free(a);
    key_scene_free(&s);
    return 0;
}


// --- The real-world video (the visual proof; the synthetic scenes are the numeric one) -------------------------------
// TLENDER_KEY_VIDEO: a movie (the user's reference: a person walking in a room, a textured blue wall, a dark wardrobe;
// never a path in the code). The pins of its first frame come from TLENDER_KEY_PINS ("x,y,label,r;..." normalized,
// x right and y DOWN from the top-left as in an image viewer, r a fraction of the larger side), else the reference
// video's own (a person in the middle of a 1080x1920 portrait). The run: SAM 2 (or the own path) from the pins on the
// first frame, propagated, with the matting of before (soft edge) and with the key's (ViTMatte when installed), the time
// per frame of each; captures of chosen frames into a folder.

typedef struct KeyVideo {
    const char* path;
    int w, h;
} KeyVideo;

static bool key_video_frame(void* user, int frame, RotoRGB* out) {
    const KeyVideo* kv = user;
    int w = 0, h = 0;
    uint8_t* px = video_in_read_rgba(kv->path, VIDEO_MOVIE, frame, &w, &h);
    bool ok = px && w == kv->w && h == kv->h && roto_rgb_from_rgba(out, px, w, h);
    free(px);
    return ok;
}

// The pins (normalized, y up) of the first frame: from TLENDER_KEY_PINS or the reference video's.
static int key_video_pins(float (*pts)[3], float* rad, int cap) {
    const char* env = getenv("TLENDER_KEY_PINS");
    static const float ref[8][4] = {
        { 0.626f, 0.370f, 1, 0.025f }, { 0.620f, 0.500f, 1, 0.035f }, { 0.596f, 0.635f, 1, 0.025f }, { 0.547f, 0.730f, 1, 0.010f },
        { 0.185f, 0.417f, 0, 0.050f }, { 0.870f, 0.310f, 0, 0.050f }, { 0.870f, 0.780f, 0, 0.050f }, { 0.460f, 0.920f, 0, 0.030f },
    };
    int n = 0;
    if (env && env[0]) {
        const char* q = env;
        while (*q && n < cap) {
            float x, y, l, r;
            int used = 0;
            if (sscanf(q, "%f,%f,%f,%f%n", &x, &y, &l, &r, &used) != 4) break;
            pts[n][0] = x, pts[n][1] = 1 - y, pts[n][2] = l, rad[n] = r, n++;
            q += used;
            while (*q == ';' || *q == ' ') q++;
        }
        return n;
    }
    for (int i = 0; i < 8 && n < cap; i++) pts[n][0] = ref[i][0], pts[n][1] = 1 - ref[i][1], pts[n][2] = ref[i][2], rad[n] = ref[i][3], n++;
    return n;
}

// Runs the clip frames 1..last with the given matting into a matte layer of m; returns ms per frame (-1 on failure).
static double key_video_run(Mask* m, int li, KeyVideo* kv, int last, int engine, int matting, RotoAutoReport* rep) {
    RotoAutoParams p;
    roto_auto_params_default(&p);
    p.engine = engine, p.matting = matting;
    char err[512] = "";
    double t0 = tl_time_seconds();
    int n = roto_auto_run(m, li, 1, last, true, key_video_frame, kv, &p, err, sizeof err);
    double ms = (tl_time_seconds() - t0) * 1000.0 / (n > 0 ? n : 1);
    *rep = *roto_auto_last_report();
    if (n < last) printf("  key-video: %d de %d quadros (%s)\n", n, last, err);
    return n > 0 ? ms : -1;
}

// A capture: the person over a flat color (straight alpha, the clip's colors: no despill yet) into rgba (top row first).
static void key_comp(const RotoRGB* img, const uint16_t* a, int x0, int y0, int cw, int ch, int scale, uint8_t* out, int ow, int ox) {
    static const float bgc[3] = { 0.15f, 0.75f, 0.3f };
    for (int y = 0; y < ch / scale; y++)
        for (int x = 0; x < cw / scale; x++) {
            int sx = x0 + x * scale, sy = y0 + y * scale; // sy: from the top
            size_t gi = (size_t)(img->h - 1 - sy) * img->w + sx;
            float al = a ? (float)a[gi] / 65535.0f : 1.0f;
            uint8_t* o = out + ((size_t)y * ow + ox + x) * 4;
            for (int c = 0; c < 3; c++) o[c] = (uint8_t)lrintf((img->p[gi * 3 + c] * al + bgc[c] * (1 - al)) * 255.0f);
            o[3] = 255;
        }
}
static void key_alpha_img(const uint16_t* a, int w, int h, int x0, int y0, int cw, int ch, uint8_t* out, int ow, int ox) {
    for (int y = 0; y < ch; y++)
        for (int x = 0; x < cw; x++) {
            size_t gi = (size_t)(h - 1 - (y0 + y)) * w + x0 + x;
            uint8_t v = (uint8_t)(a[gi] >> 8);
            uint8_t* o = out + ((size_t)y * ow + ox + x) * 4;
            o[0] = o[1] = o[2] = v, o[3] = 255;
        }
}

// The crops of a frame (top-left corner, from the top): the top of the head (hair) and, at the arms' height, the edge
// with the darkest background next to it (the arm against the wardrobe).
static void key_video_crops(const RotoRGB* img, const uint16_t* a, int cw, int ch, int* hx, int* hy, int* dx, int* dy) {
    int w = img->w, h = img->h;
    int top = -1, topx = w / 2;
    for (int y = h - 1; y >= 0 && top < 0; y--) // the highest row with the person (rows bottom first)
        for (int x = 0; x < w; x++)
            if (a[(size_t)y * w + x] > 32768) {
                top = h - 1 - y, topx = x;
                break;
            }
    *hx = topx - cw / 2, *hy = top - ch / 4;
    double best = 1e9;
    int bx = w / 2, by = h / 2;
    for (int y = 40; y < h - 40; y += 4)
        for (int x = 40; x < w - 40; x += 4) {
            size_t i = (size_t)y * w + x;
            if (a[i] < 16384 || a[i] > 49152) continue; // on the edge
            int fy = h - 1 - y; // from the top
            if (fy < top + h / 10 || fy > top + h * 4 / 10) continue; // the arms' height (below the head, above the hips)
            double lum = 0;
            int cnt = 0;
            for (int k = -24; k <= 24; k += 6)
                for (int j = -24; j <= 24; j += 6) {
                    size_t q = (size_t)(y + k) * w + x + j;
                    if (a[q] < 2000) lum += img->p[q * 3] + img->p[q * 3 + 1] + img->p[q * 3 + 2], cnt++;
                }
            if (cnt < 8) continue;
            lum /= cnt;
            if (lum < best) best = lum, bx = x, by = h - 1 - y;
        }
    *dx = bx - cw / 2, *dy = by - ch / 2;
    *hx = *hx < 0 ? 0 : (*hx > w - cw ? w - cw : *hx), *hy = *hy < 0 ? 0 : (*hy > h - ch ? h - ch : *hy);
    *dx = *dx < 0 ? 0 : (*dx > w - cw ? w - cw : *dx), *dy = *dy < 0 ? 0 : (*dy > h - ch ? h - ch : *dy);
}

// The object's inside: the pixels of the union of `ref` and the key's alpha `a` (>= 0.5 in either: the segmentation's
// holes over the waistband and the hem are in the key's mask, not in the one of before) whose whole square of side
// 2e+1 (e = 1.5% of the larger side) is inside too; how many of them `a` leaves under 255 (the background showing
// through the clothes: the tester's failures of 25/11/2026, alpha 203..244 on the shirt and the shorts, then 227..251
// over the shorts' holes).
typedef struct KeyInterior {
    int erode, min8;
    long n;
    double below255, below250;
} KeyInterior;
static KeyInterior key_interior(const uint16_t* ref, const uint16_t* a, int w, int h) {
    KeyInterior r = { 0 };
    r.erode = (int)lrintf(0.015f * (float)(w > h ? w : h));
    r.min8 = 255;
    size_t n = (size_t)w * h;
    uint8_t* in = malloc(n);
    for (size_t i = 0; in && i < n; i++) in[i] = ref[i] >= 32768 || a[i] >= 32768;
    if (!in || !key_erode(in, w, h, r.erode)) {
        free(in);
        return r;
    }
    long lo255 = 0, lo250 = 0;
    for (size_t i = 0; i < n; i++) {
        if (!in[i]) continue;
        int v = a[i] >> 8;
        r.n++, lo255 += v < 255, lo250 += v < 250;
        if (v < r.min8) r.min8 = v;
    }
    free(in);
    r.below255 = r.n ? (double)lo255 / (double)r.n : 0;
    r.below250 = r.n ? (double)lo250 / (double)r.n : 0;
    return r;
}

// The true masks of frame 1 (TLENDER_KEY_TRUTH: a PNG of the frame's size, rows from the top, outside the repository:
// the user's own body), the oracle of the tester's failure of 25/11/2026: red the shirt, blue the shorts (each eroded 6
// px: at most 1% under 250 / 255), green the wall between the legs (at most 2% over 0.5). Prints the numbers and a
// PNG of the failures (magenta: clothes under 250, yellow: wall over 0.5) next to the captures; false off the oracle.
static bool key_video_truth(const char* path, const RotoRGB* img, const uint16_t* a, int w, int h, int f, const char* dir) {
    int tw = 0, th = 0;
    char err[256] = "";
    uint8_t* t = png_read_rgba(path, &tw, &th, err, sizeof err);
    if (!t || tw != w || th != h) {
        printf("  quadro %d: máscara verdadeira ilegível ou de outro tamanho (%dx%d) %s\n", f, tw, th, err);
        free(t);
        return false;
    }
    size_t n = (size_t)w * h;
    uint8_t* m = malloc(n);
    uint8_t* bad8 = calloc(n, 1); // 1 clothes under 250, 2 wall over 0.5
    double pct[3] = { 0 };
    long cnt[3] = { 0 };
    for (int k = 0; m && k < 3; k++) { // 0 shirt (red), 1 shorts (blue), 2 the gap (green)
        int ch = k == 0 ? 0 : (k == 1 ? 2 : 1);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) m[(size_t)(h - 1 - y) * w + x] = t[((size_t)y * w + x) * 4 + ch] > 127;
        if (k < 2) key_erode(m, w, h, 6);
        long bad = 0;
        for (size_t i = 0; i < n; i++)
            if (m[i]) {
                bool b = k < 2 ? a[i] < 250 * 257 : a[i] > 32768;
                cnt[k]++, bad += b;
                if (b && bad8) bad8[i] = k < 2 ? 1 : 2;
            }
        pct[k] = cnt[k] ? 100.0 * (double)bad / (double)cnt[k] : 100.0;
    }
    // the proof: the frame inside the masks' box (40 px around), magenta and yellow where the matte fails
    int bx0 = w, by0 = h, bx1 = -1, by1 = -1;
    for (int y = 0; y < h; y++) // y from the top
        for (int x = 0; x < w; x++) {
            const uint8_t* q = t + ((size_t)y * w + x) * 4;
            if (q[0] > 127 || q[1] > 127 || q[2] > 127)
                bx0 = x < bx0 ? x : bx0, by0 = y < by0 ? y : by0, bx1 = x > bx1 ? x : bx1, by1 = y > by1 ? y : by1;
        }
    if (bx1 >= 0 && bad8) {
        bx0 = bx0 > 40 ? bx0 - 40 : 0, by0 = by0 > 40 ? by0 - 40 : 0;
        bx1 = bx1 + 40 < w ? bx1 + 40 : w - 1, by1 = by1 + 40 < h ? by1 + 40 : h - 1;
        int pw = bx1 - bx0 + 1, ph = by1 - by0 + 1;
        uint8_t* px = malloc((size_t)pw * ph * 4);
        for (int y = 0; px && y < ph; y++)
            for (int x = 0; x < pw; x++) {
                size_t gi = (size_t)(h - 1 - (y + by0)) * w + x + bx0;
                uint8_t* o = px + ((size_t)y * pw + x) * 4;
                for (int c = 0; c < 3; c++) o[c] = (uint8_t)lrintf(key_clamp01(img->p[gi * 3 + c]) * 255.0f);
                if (bad8[gi] == 1) o[0] = 255, o[1] = 0, o[2] = 255;
                if (bad8[gi] == 2) o[0] = 255, o[1] = 255, o[2] = 0;
                o[3] = 255;
            }
        char fp[1200];
        snprintf(fp, sizeof fp, "%s/medida_roupa_e_vao_q%03d.png", dir, f);
        if (px) png_write_rgba(fp, px, pw, ph);
        free(px);
    }
    free(m), free(t), free(bad8);
    bool ok = cnt[0] > 0 && cnt[1] > 0 && cnt[2] > 0 && pct[0] <= 1.0 && pct[1] <= 1.0 && pct[2] <= 2.0;
    printf("  quadro %d (máscara verdadeira): camiseta %.2f%% abaixo de 250 (%ld px), short %.2f%% (%ld px), parede entre as "
           "pernas %.2f%% acima de 0,5 (%ld px): %s\n",
           f, pct[0], cnt[0], pct[1], cnt[1], pct[2], cnt[2], ok ? "ok" : "FORA DO ORÁCULO");
    return ok;
}

// tlender_tests key-video <folder> [last frame]: the whole run and the captures (the frames 1, 61, 121, 181, 241 that
// exist), the ms per frame of each path.
static int key_video(const char* dir, int last) {
    const char* path = getenv("TLENDER_KEY_VIDEO");
    if (!path || !path[0]) {
        printf("AVISO: TLENDER_KEY_VIDEO não definida: o vídeo de referência do key foi pulado\n");
        return 0;
    }
    const VideoInfo* vi = video_info(path, VIDEO_MOVIE);
    if (!vi || vi->kind != VIDEO_MOVIE) {
        printf("key-video: não consegui ler o vídeo de TLENDER_KEY_VIDEO\n");
        return 1;
    }
    char models[1100];
    snprintf(models, sizeof models, "%s/tests/data/key_models_tmp", TLENDER_SOURCE_DIR);
    if (!getenv("TLENDER_MATTE_MODELS")) key_setenv("TLENDER_MATTE_MODELS", models);
    if (last <= 0 || last > vi->frame_count) last = vi->frame_count;
    KeyVideo kv = { path, vi->width, vi->height };
    printf("key-video: %dx%d, %.2f fps, %d quadros (até o %d)\n", vi->width, vi->height, vi->fps, vi->frame_count, last);
    char why[512];
    int engine = roto_sam_available(why, sizeof why) ? ROTO_ENGINE_SAM : ROTO_ENGINE_OWN;
    if (engine == ROTO_ENGINE_OWN) printf("  AVISO: sem SAM 2 (%s): segmentação própria\n", why);
    MaskSet set;
    Mask* m = roto_new_mask(&set, kv.w, kv.h);
    m->frame_start = 1, m->frame_end = last;
    int lo = mask_add_layer(m, "Antes", MASK_LAYER_MATTE), ln = mask_add_layer(m, "Key", MASK_LAYER_MATTE);
    float pts[16][3], rad[16];
    int np = key_video_pins(pts, rad, 16);
    MaskSeed sd;
    memset(&sd, 0, sizeof sd);
    sd.frame = 1, sd.box[0] = 1, sd.box[2] = 0, sd.count = np, sd.pts = pts, sd.radius = rad;
    mask_seed_set(&m->layers[lo], &sd);
    mask_seed_set(&m->layers[ln], &sd);
    RotoAutoReport ro, rn;
    double mso = key_video_run(m, lo, &kv, last, engine, ROTO_MATTING_EDGE, &ro);
    double msn = key_video_run(m, ln, &kv, last, engine, ROTO_MATTING_AUTO, &rn);
    printf("  antes (borda suave): %.0f ms/quadro (%s)\n", mso, ro.sam ? ro.device : "próprio");
    printf("  key: %.0f ms/quadro, recorte fino %.0f ms/quadro (%s)%s%s\n", msn, rn.t_matte * 1000.0 / (rn.frames > 0 ? rn.frames : last),
           rn.matting == ROTO_MATTING_VITMATTE ? rn.matte_device : "próprio", rn.matte_note[0] ? ": " : "", rn.matte_note);
    tl_make_dirs(dir);
    int ok = mso > 0 && msn > 0;
    { // the last frame's trimap (black = background, gray = unknown, white = object)
        int tw = 0, th = 0;
        const uint8_t* tri = roto_matte_last_trimap(&tw, &th);
        uint8_t* px = tri ? malloc((size_t)tw * th * 4) : NULL;
        for (int y = 0; px && y < th; y++)
            for (int x = 0; x < tw; x++) {
                uint8_t* o = px + ((size_t)(th - 1 - y) * tw + x) * 4;
                o[0] = o[1] = o[2] = tri[(size_t)y * tw + x], o[3] = 255;
            }
        char p[1200];
        snprintf(p, sizeof p, "%s/quadro_%03d_trimap.png", dir, last);
        if (px) png_write_rgba(p, px, tw, th);
        free(px);
    }
    static const int shots[5] = { 1, 61, 121, 181, 241 };
    for (int k = 0; k < 5 && ok; k++) {
        int f = shots[k];
        if (f > last) break;
        RotoRGB img = { 0 };
        int w = 0, h = 0, w2 = 0, h2 = 0;
        uint16_t* ao = mask_matte_get16(&m->layers[lo], f, &w, &h);
        uint16_t* an = mask_matte_get16(&m->layers[ln], f, &w2, &h2);
        if (!ao || !an || !key_video_frame(&kv, f, &img)) {
            free(ao), free(an), roto_rgb_free(&img);
            continue;
        }
        // the frame at half size: the clip | before | the key
        int hw = w / 2, hh = h / 2, ow = hw * 3;
        uint8_t* full = malloc((size_t)ow * hh * 4);
        key_comp(&img, NULL, 0, 0, w, h, 2, full, ow, 0);
        key_comp(&img, ao, 0, 0, w, h, 2, full, ow, hw);
        key_comp(&img, an, 0, 0, w, h, 2, full, ow, 2 * hw);
        char p[1200];
        snprintf(p, sizeof p, "%s/quadro_%03d_clipe_antes_key.png", dir, f);
        png_write_rgba(p, full, ow, hh);
        free(full);
        // the crops at full size: alpha before | alpha key | before | key
        enum { CW = 360, CH = 360 };
        int hx, hy, dx, dy;
        key_video_crops(&img, an, CW, CH, &hx, &hy, &dx, &dy);
        const int cx[2] = { hx, dx }, cy[2] = { hy, dy };
        const char* nm[2] = { "cabelo", "borda_escura" };
        for (int c = 0; c < 2; c++) {
            int ow2 = CW * 4;
            uint8_t* cr = malloc((size_t)ow2 * CH * 4);
            key_alpha_img(ao, w, h, cx[c], cy[c], CW, CH, cr, ow2, 0);
            key_alpha_img(an, w, h, cx[c], cy[c], CW, CH, cr, ow2, CW);
            key_comp(&img, ao, cx[c], cy[c], CW, CH, 1, cr, ow2, 2 * CW);
            key_comp(&img, an, cx[c], cy[c], CW, CH, 1, cr, ow2, 3 * CW);
            snprintf(p, sizeof p, "%s/quadro_%03d_%s_alfa-antes_alfa-key_antes_key.png", dir, f, nm[c]);
            png_write_rgba(p, cr, ow2, CH);
            free(cr);
        }
        // how much of the frame and how much of it is fractional (the fine edge)
        long in = 0, frac = 0;
        for (size_t i = 0; i < (size_t)w * h; i++) in += an[i] >= 32768, frac += an[i] > 655 && an[i] < 64880;
        printf("  quadro %d: pessoa %.1f%% do quadro, borda fracionária %.2f%%; recortes em (%d, %d) e (%d, %d)\n", f,
               100.0 * (double)in / ((double)w * h), 100.0 * (double)frac / ((double)w * h), hx, hy, dx, dy);
        KeyInterior ki = key_interior(ao, an, w, h);
        printf("  quadro %d: interior (união de antes e key erodida %d px, %ld px): alfa do key mínimo %d, %.2f%% abaixo de 255, "
               "%.2f%% abaixo de 250\n",
               f, ki.erode, ki.n, ki.min8, 100.0 * ki.below255, 100.0 * ki.below250);
        const char* tp = getenv("TLENDER_KEY_TRUTH");
        if (f == 1 && tp && tp[0]) ok = key_video_truth(tp, &img, an, w, h, f, dir) && ok;
        free(ao), free(an);
        roto_rgb_free(&img);
    }
    printf("key-video: capturas em %s\n", dir);
    mask_set_free(&set);
    roto_matte_release_all();
    return ok ? 0 : 1;
}

// The check inside tlender_tests key: the first 12 frames of the video through the chain (skipped without the
// variable): the person found (5..60% of the frame), a continuous edge, the time per frame.
static void test_key_video_check(void) {
    const char* path = getenv("TLENDER_KEY_VIDEO");
    if (!path || !path[0]) {
        printf("    AVISO: TLENDER_KEY_VIDEO não definida: o vídeo de referência foi pulado\n");
        return;
    }
    const VideoInfo* vi = video_info(path, VIDEO_MOVIE);
    CHECK(vi && vi->kind == VIDEO_MOVIE, "key: vídeo de referência legível (TLENDER_KEY_VIDEO)");
    if (!vi || vi->kind != VIDEO_MOVIE) return;
    KeyVideo kv = { path, vi->width, vi->height };
    char why[512];
    int engine = roto_sam_available(why, sizeof why) ? ROTO_ENGINE_SAM : ROTO_ENGINE_OWN;
    MaskSet set;
    Mask* m = roto_new_mask(&set, kv.w, kv.h);
    int last = vi->frame_count < 12 ? vi->frame_count : 12;
    m->frame_start = 1, m->frame_end = last;
    int li = mask_add_layer(m, "Key", MASK_LAYER_MATTE);
    float pts[16][3], rad[16];
    MaskSeed sd;
    memset(&sd, 0, sizeof sd);
    sd.frame = 1, sd.box[0] = 1, sd.box[2] = 0, sd.count = key_video_pins(pts, rad, 16), sd.pts = pts, sd.radius = rad;
    mask_seed_set(&m->layers[li], &sd);
    RotoAutoReport r;
    double ms = key_video_run(m, li, &kv, last, engine, ROTO_MATTING_AUTO, &r);
    int w = 0, h = 0;
    uint16_t* a = mask_matte_get16(&m->layers[li], last, &w, &h);
    long in = 0, frac = 0;
    for (size_t i = 0; a && i < (size_t)w * h; i++) in += a[i] >= 32768, frac += a[i] > 655 && a[i] < 64880;
    double share = a ? (double)in / ((double)w * h) : 0;
    CHECK(ms > 0 && share > 0.05 && share < 0.6 && frac > 0 && mask_matte_bits(&m->layers[li], last) == 16,
          "key: vídeo de referência, %d quadros: pessoa %.1f%% do quadro, borda fracionária %ld px, %.0f ms/quadro (%s)", last,
          100 * share, frac, ms, r.matting == ROTO_MATTING_VITMATTE ? r.matte_device : "próprio");
    printf("    vídeo de referência: %d quadros, %.0f ms/quadro (%s, %s)\n", last, ms, r.sam ? "SAM 2" : "próprio",
           r.matting == ROTO_MATTING_VITMATTE ? r.matte_device : "recorte próprio");
    free(a);
    mask_set_free(&set);
}

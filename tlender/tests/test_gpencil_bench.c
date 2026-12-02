// Grease Pencil bench without a window (tlender_tests gpencil-bench; notas-dev/grease-pencil-auditoria-qualidade.md,
// section 11): synthetic deterministic scenes of 1 000 and 10 000 strokes of 100 points (100 000 only with
// TLENDER_GP_BENCH_BIG=1), CPU only but for the viewport's layer (gpb_layer). It prints a table of times and bytes; the checks are only that each measured path
// did its work, plus the budgets each fix brought (gpb_goal: Onda 1). Not part of the whole suite. Included by test_core.c
// after test_gpencil.c.
//
// app_gpencil.c and app.c are not linked into the tests, so the app's sequences are repeated here with the same calls:
// - release (app_gpencil_release): gp_stroke_commit, then undo_push's GP part (gp_undo_capture and, the ring being
//   full, gp_undo_free of the oldest step); next frame, gp_view_prepare's CPU half (gpb_view_frame): the draw list's key and,
//   for each block of what shows that has no entry, gp_build_block, its rebase and the copy into one piece.
//   The rest of undo_capture (the other data of the app) and the upload to the GPU are not measured.
// - an eraser frame (erase_at): one gp_erase_sweep over the drag, then the rebuild of the next frame.
// - F12 (app_render_beauty): gp_render_snapshot and gp_render_composite; the app's copies RGB + alpha <-> RGBA are not
//   measured.

#include "gpencil_internal.h"
#include "gpencil_edit.h"

#define GPB_POINTS 100
#define GPB_W 1920
#define GPB_H 1080
#define GPB_UNDO_STEPS 32 // prefs.c's default
#define GPB_TARGETS 5     // the strokes the eraser's drag crosses, alone in the band at the top
#define GPB_CLICKS 100

static uint32_t g_gpb_rng;
static float gpb_rand(void) { // 0..1, xorshift32: the same scene on every machine
    g_gpb_rng ^= g_gpb_rng << 13;
    g_gpb_rng ^= g_gpb_rng >> 17;
    g_gpb_rng ^= g_gpb_rng << 5;
    return (float)(g_gpb_rng >> 8) * (1.0f / 16777216.0f);
}

enum { GPB_SINE = 0, GPB_HATCH, GPB_CIRCLE, GPB_KINDS };

// One stroke of GPB_POINTS points on the front plane around (cx, cz): a sine, a back and forth hatching (10 passes) or
// a closed circle; about half a pixel of jitter, as a hand's
static void gpb_make(GpPoint* p, int kind, float cx, float cz) {
    float size = 0.25f + 0.15f * gpb_rand(), phase = 6.2831853f * gpb_rand();
    for (int i = 0; i < GPB_POINTS; i++) {
        float t = (float)i / (float)(GPB_POINTS - 1), x, z;
        if (kind == GPB_SINE) {
            x = cx + size * (2.0f * t - 1.0f);
            z = cz + 0.3f * size * sinf(phase + 12.566371f * t);
        } else if (kind == GPB_HATCH) {
            float u = t * 10.0f, f = u - floorf(u);
            x = cx + size * (((int)u & 1) ? 1.0f - 2.0f * f : 2.0f * f - 1.0f);
            z = cz + size * (t - 0.5f);
        } else {
            float a = phase + 6.2831853f * (float)i / (float)GPB_POINTS;
            x = cx + size * cosf(a);
            z = cz + size * sinf(a);
        }
        p[i].co = v3(x + 0.004f * (gpb_rand() - 0.5f), 0.0f, z + 0.004f * (gpb_rand() - 0.5f));
        p[i].radius = 0.01f;
        p[i].opacity = 0.6f;
    }
}

static void gpb_view(View3D* v) { // 1920 x 1080 orthographic front view
    gpt_front_view(v);
    view3d_set_rect(v, 0, 0, GPB_W, GPB_H, 1, 1);
    v->ortho = true;
    v->dist = 2.5f / tanf(v->fov * 0.5f); // 5 m of height (216 px a meter): every stroke on screen
    view3d_update(v);
}

// n strokes spread under z = 1.3 plus GPB_TARGETS vertical ones at z 1.75..2.15, 60 px apart (the first 35 px right of
// the drag's start)
static int gpb_scene(Scene* s, const View3D* v, int n, float* drag_x, float* drag_y) {
    scene_init_empty(s);
    int o = scene_add_gpencil(s, v3(0, 0, 0));
    scene_update_world(s);
    s->frame_current = 1;
    GpData* g = object_gpencil(s, &s->objects[o]);
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    GpDrawing* d = g->layers[0].frames[0].drawing;
    g_gpb_rng = 0x2545F491u;
    GpPoint p[GPB_POINTS];
    for (int k = 0; k < n; k++) {
        int kind = k % GPB_KINDS;
        float cx = -3.8f + 7.6f * gpb_rand(), cz = -1.9f + 2.7f * gpb_rand();
        gpb_make(p, kind, cx, cz);
        gp_drawing_add_stroke(d, p, GPB_POINTS, 0, kind == GPB_CIRCLE);
    }
    float ppm = 1.0f / view3d_pixel_size(v, v3(0, 0, 0));
    view3d_project(v, v3(0, 0, 1.95f), drag_x, drag_y);
    *drag_x -= 155.0f;
    for (int k = 0; k < GPB_TARGETS; k++) {
        float x = (-155.0f + 35.0f + 60.0f * (float)k) / ppm;
        for (int i = 0; i < GPB_POINTS; i++) {
            p[i].co = v3(x, 0.0f, 1.75f + 0.4f * (float)i / (float)(GPB_POINTS - 1));
            p[i].radius = 0.01f;
            p[i].opacity = 0.6f;
        }
        gp_drawing_add_stroke(d, p, GPB_POINTS, 0, false);
    }
    return o;
}

static GpDrawing* gpb_shown(Scene* s, int o) {
    return object_gpencil(s, &s->objects[o])->layers[0].frames[0].drawing;
}

static void gpb_material_fill(Scene* s, int o, bool fill) {
    int m = object_material(&s->objects[o], 0);
    s->materials[m].gp.show_fill = fill;
    s->materials[m].gp.fill_rgba[0] = 0.2f, s->materials[m].gp.fill_rgba[1] = 0.4f;
    s->materials[m].gp.fill_rgba[2] = 0.8f, s->materials[m].gp.fill_rgba[3] = 1.0f;
}

// The CPU half of renderer_gpencil.c's prepare (not linked here without a device): which blocks already have their data
// (revision + the object's style), and the others built, placed and copied
typedef struct GpbCache {
    uint64_t *rev, *style;
    int count, cap;
    uint64_t key;
    int built;     // by the last frame
    double bytes;  // sent by the last frame
} GpbCache;

typedef struct GpbWalk {
    Scene* s;
    int object;
    uint64_t style;
    GpbCache* c;
} GpbWalk;

static bool gpb_view_range(void* arg, int layer, int side, float ghost_alpha, GpDrawing* d) {
    (void)layer, (void)side, (void)ghost_alpha;
    GpbWalk* w = arg;
    GpbCache* c = w->c;
    for (int j = 0; j < d->block_count; j++) {
        GpBlock* bk = d->blocks[j];
        int i = 0;
        while (i < c->count && !(c->rev[i] == bk->revision && c->style[i] == w->style)) i++;
        if (i < c->count) continue;
        GpBuild b;
        if (!gp_build_block(w->s, &w->s->objects[w->object], bk, 0, &b)) return false;
        gp_build_rebase(&b, 48);
        size_t pb = (size_t)b.pt_count * sizeof(GpGpuPoint), ib = (size_t)b.idx_count * sizeof(uint32_t);
        uint8_t* data = malloc(pb + ib + 1);
        if (data) memcpy(data, b.pts, pb), memcpy(data + pb, b.idx, ib);
        c->bytes += (double)(pb + ib);
        c->built++;
        free(data);
        gp_build_free(&b);
        if (c->count == c->cap) {
            int cap = c->cap ? c->cap * 2 : 1024;
            uint64_t* r = realloc(c->rev, sizeof *r * (size_t)cap);
            if (r) c->rev = r;
            uint64_t* t = realloc(c->style, sizeof *t * (size_t)cap);
            if (t) c->style = t;
            if (!r || !t) return false;
            c->cap = cap;
        }
        c->rev[c->count] = bk->revision;
        c->style[c->count++] = w->style;
    }
    return true;
}

static bool gpb_view_frame(Scene* s, int o, GpbCache* c) {
    c->built = 0;
    c->bytes = 0;
    uint64_t key = gp_build_key(s, o, 1, true);
    if (key == c->key) return true;
    GpbWalk w = { s, o, gp_object_style_key(s, &s->objects[o]), c };
    bool ok = gp_walk_ranges(object_gpencil_c(s, &s->objects[o]), 1, true, gpb_view_range, &w);
    c->key = ok ? key : 0;
    return ok;
}

static void gpb_view_free(GpbCache* c) {
    free(c->rev);
    free(c->style);
    memset(c, 0, sizeof *c);
}

// A finished live stroke, as the pointer leaves it before the release
static bool gpb_live(GpLiveStroke* ls, int o, int seed) {
    if (ls->cap < GPB_POINTS) {
        GpPoint* p = realloc(ls->pts, sizeof *p * GPB_POINTS);
        if (!p) return false;
        ls->pts = p;
        ls->cap = GPB_POINTS;
    }
    ls->object = o;
    ls->mat = 0;
    gpb_make(ls->pts, seed % GPB_KINDS, -3.0f + 0.7f * (float)(seed % 9), -1.0f);
    ls->count = GPB_POINTS;
    ls->serial++;
    return true;
}

static int gpb_cmp(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y ? 1 : 0;
}
static double gpb_median(double* t, int n) {
    qsort(t, (size_t)n, sizeof *t, gpb_cmp);
    return n & 1 ? t[n / 2] : 0.5 * (t[n / 2 - 1] + t[n / 2]);
}

static void gpb_row(int n, const char* what, double value, const char* unit) {
    printf("GPBENCH %7d | %-52s | %10.2f %s\n", n, what, value, unit);
}

// A fix's budget: printed with its row and checked
static void gpb_goal(int n, const char* what, double value, double limit, const char* unit) {
    printf("GPBENCH %7d | META %-47s | %10.2f %s <= %g: %s\n", n, what, value, unit, limit, value <= limit ? "OK" : "FORA");
    CHECK(value <= limit, "meta %s: %.2f %s > %g", what, value, unit, limit);
}

// The shown drawing's fill triangles made, and how many strokes have one
static void gpb_fill_count(const GpDrawing* d, int* tris, int* made) {
    *tris = *made = 0;
    for (int j = 0; j < d->block_count; j++) {
        const GpBlock* bk = d->blocks[j];
        for (int k = 0; bk->fill_state && k < bk->stroke_count; k++)
            if (bk->fill_state[k] != GP_FILL_NONE) {
                (*made)++;
                *tris += bk->strokes[k].count - 2;
            }
    }
}

// A drawing with the same strokes in blocks of its own (a clone shares them, and their caches)
static GpDrawing* gpb_deep_copy(const GpDrawing* src) {
    GpDrawing* d = gp_drawing_new();
    for (int j = 0; d && j < src->block_count; j++) {
        const GpBlock* bk = src->blocks[j];
        for (int k = 0; k < bk->stroke_count; k++)
            gp_drawing_add_stroke(d, bk->points + bk->strokes[k].first, bk->strokes[k].count, bk->strokes[k].mat,
                                  bk->strokes[k].cyclic != 0);
    }
    return d;
}

// A live stroke as the app makes it (Onda 2): 1000 input samples along one of the shapes, through gp_live_feed
static bool gpb_live_fed(GpLiveStroke* ls, Scene* s, int o, int seed) {
    enum { SAMPLES = 1000 };
    static GpInputSample in[SAMPLES];
    GpPoint shape[GPB_POINTS];
    View3D v;
    gpb_view(&v);
    gpb_make(shape, seed % GPB_KINDS, -3.0f + 0.7f * (float)(seed % 9), -1.0f);
    mat4 m = object_matrix(&s->objects[o]);
    for (int i = 0; i < SAMPLES; i++) {
        float at = (float)i / (float)(SAMPLES - 1) * (float)(GPB_POINTS - 1);
        int k = (int)at < GPB_POINTS - 2 ? (int)at : GPB_POINTS - 2;
        vec3 q = v3_add(shape[k].co, v3_scale(v3_sub(shape[k + 1].co, shape[k].co), at - (float)k));
        view3d_project(&v, mat4_mul_point(m, q), &in[i].x, &in[i].y);
        in[i].pressure = 0.5f + 0.4f * sinf(0.012f * (float)i), in[i].t = 0.001f * (float)i;
    }
    gp_live_clear(ls);
    ls->object = o;
    ls->mat = 0;
    const GpToolSettings* t = scene_gp_tool(s);
    return t && gp_live_feed(ls, &v, s, t, in, SAMPLES) > 2;
}

// Release of a stroke with its undo step, then the next frame's build
static void gpb_release(Scene* s, int o, int n, bool fill, int reps) {
    gpb_material_fill(s, o, fill);
    GpLiveStroke ls;
    memset(&ls, 0, sizeof ls);
    GpUndo prev;
    GpBuild b;
    CHECK(gp_undo_capture(&prev, s), "captura");
    GpbCache shown = { 0 };
    CHECK(gpb_view_frame(s, o, &shown), "o quadro na tela antes"); // its blocks are resident, with their fills
    double sent = 0;
    double finish[5], commit[5], capture[5], drop[5], cold[5], warm[5], total[5];
    View3D view;
    gpb_view(&view);
    int fed = 0, left = 0;
    reps = reps > 5 ? 5 : reps;
    for (int r = 0; r < reps; r++) {
        CHECK(gpb_live_fed(&ls, s, o, r), "traço vivo");
        fed = ls.count;
        int before = gpb_shown(s, o)->stroke_count, why = -1;
        double ta = tl_time_seconds();
        CHECK(gp_live_finish(&ls, &view, s, scene_gp_tool(s)), "pós-processamento");
        left = ls.count;
        double t0 = tl_time_seconds();
        int at = gp_stroke_commit(s, &ls, 1, false, false, &why);
        double t1 = tl_time_seconds();
        GpUndo next;
        bool captured = gp_undo_capture(&next, s);
        double t2 = tl_time_seconds();
        gp_undo_free(&prev); // the oldest step goes, with the drawing only it held
        double t3 = tl_time_seconds();
        bool built = gpb_view_frame(s, o, &shown);
        double t4 = tl_time_seconds();
        CHECK(at == before && why == GP_OK && captured && built, "soltar: %d %d", at, before);
        CHECK(shown.built == 1, "um traço novo refaz um bloco: %d", shown.built);
        sent = shown.bytes;
        double t5 = tl_time_seconds();
        built = gp_build_object(s, o, 1, true, &b);
        double t6 = tl_time_seconds();
        CHECK(built, "build quente");
        gp_build_free(&b);
        prev = next;
        finish[r] = (t0 - ta) * 1e3;
        commit[r] = (t1 - t0) * 1e3, capture[r] = (t2 - t1) * 1e3, drop[r] = (t3 - t2) * 1e3;
        cold[r] = (t4 - t3) * 1e3, warm[r] = (t6 - t5) * 1e3, total[r] = (t4 - ta) * 1e3;
    }
    const char* m = fill ? "com preench." : "sem preench.";
    char what[96];
#define GPB_ROW(label, arr) \
    do { \
        snprintf(what, sizeof what, "%s (%s)", label, m); \
        gpb_row(n, what, gpb_median(arr, reps), "ms"); \
    } while (0)
    GPB_ROW("soltar: finish (suavizar e simplificar)", finish);
    GPB_ROW("soltar: commit (COW + traço)", commit);
    GPB_ROW("soltar: captura do undo (GP)", capture);
    GPB_ROW("soltar: soltar o passo mais antigo", drop);
    GPB_ROW("soltar: build da GPU na CPU (blocos mudados)", cold);
    GPB_ROW("soltar: TOTAL", total);
    GPB_ROW("build do objeto inteiro (F12), preench. em cache", warm);
#undef GPB_ROW
    snprintf(what, sizeof what, "soltar: pontos de 1000 amostras (%d antes do finish)", fed);
    gpb_row(n, what, (double)left, "pontos");
    snprintf(what, sizeof what, "soltar: bytes enviados à GPU (%s)", m);
    gpb_row(n, what, sent / 1048576.0, "MiB");
    gpb_view_free(&shown);
    if (n == 10000 && !fill) {
        gpb_goal(n, "soltar: commit (10 mil)", gpb_median(commit, reps), 0.3, "ms");
        gpb_goal(n, "soltar: TOTAL sem preench. (10 mil)", gpb_median(total, reps), 8.0, "ms");
    }
    gp_undo_free(&prev);
    gp_live_free(&ls);
}

static void gpb_fill_and_build(Scene* s, int o, int n) {
    gpb_material_fill(s, o, false);
    GpDrawing* c = gpb_deep_copy(gpb_shown(s, o));
    CHECK(c != NULL, "cópia");
    if (!c) return;
    double t0 = tl_time_seconds();
    bool ok = gp_drawing_fill(c);
    gpb_row(n, "preenchimento do desenho inteiro (gp_drawing_fill)", (tl_time_seconds() - t0) * 1e3, "ms");
    int tris = 0, made = 0;
    gpb_fill_count(c, &tris, &made);
    CHECK(ok && tris == c->point_count - 2 * c->stroke_count, "triângulos %d", tris);
    gp_drawing_release(c);
    // by kind of stroke: 100 of each
    static const char* names[GPB_KINDS] = { "senoide", "hachura", "círculo" };
    for (int kind = 0; kind < GPB_KINDS; kind++) {
        GpDrawing* d = gp_drawing_new();
        if (!d) return;
        GpPoint p[GPB_POINTS];
        for (int k = 0; k < 100; k++) {
            gpb_make(p, kind, 0.0f, 0.0f);
            gp_drawing_add_stroke(d, p, GPB_POINTS, 0, kind == GPB_CIRCLE);
        }
        double t1 = tl_time_seconds();
        gp_drawing_fill(d);
        char what[96];
        snprintf(what, sizeof what, "preenchimento por traço de 100 pontos: %s", names[kind]);
        gpb_row(n, what, (tl_time_seconds() - t1) * 1e6 / 100.0, "us");
        gp_drawing_release(d);
    }
    for (int fill = 0; fill < 2; fill++) {
        gpb_material_fill(s, o, fill != 0);
        GpBuild b;
        CHECK(gp_build_object(s, o, 1, true, &b), "build");
        double bytes = (double)b.pt_count * sizeof(GpGpuPoint) + (double)b.idx_count * sizeof(uint32_t);
        gpb_row(n, fill ? "bytes enviados à GPU por rebuild (com preench.)" : "bytes enviados à GPU por rebuild (sem preench.)",
                bytes / 1048576.0, "MiB");
        gp_build_free(&b);
    }
}

// One frame of the eraser's drag from (x0, y) to (x1, y): app_gpencil.c's erase_at
static int gpb_erase_frame(Scene* s, int o, const View3D* v, float x0, float x1, float y) {
    const GpToolSettings* t = scene_gp_tool(s);
    return gp_erase_sweep(s, o, v, 1, x0, y, x1, y, t->erase_radius_px, t->erase_mode);
}

static void gpb_eraser(Scene* s, int o, const View3D* v, int n, float x, float y, int reps) {
    gpb_material_fill(s, o, false);
    GpUndo base; // the last undo step: it shares the drawing, as during a drag (the app pushes only on release)
    CHECK(gp_undo_capture(&base, s), "captura");
    reps = reps > 5 ? 5 : reps;
    double miss[5], erase[5], build[5], total[5];
    GpbCache shown = { 0 };
    CHECK(gpb_view_frame(s, o, &shown), "o quadro na tela antes");
    int strokes0 = gpb_shown(s, o)->stroke_count;
    for (int r = 0; r < reps; r++) {
        double t0 = tl_time_seconds();
        int changed = gpb_erase_frame(s, o, v, x, x + 310.0f, y - 90.0f); // above the targets
        miss[r] = (tl_time_seconds() - t0) * 1e3;
        CHECK(changed == 0, "arrasto no vazio: %d", changed);
        double t1 = tl_time_seconds();
        changed = gpb_erase_frame(s, o, v, x, x + 310.0f, y);
        double t2 = tl_time_seconds();
        bool built = gpb_view_frame(s, o, &shown);
        double t3 = tl_time_seconds();
        CHECK(built && changed == GPB_TARGETS && gpb_shown(s, o)->stroke_count == strokes0 + GPB_TARGETS,
              "os %d traços cortados em dois: %d -> %d", GPB_TARGETS, strokes0, gpb_shown(s, o)->stroke_count);
        erase[r] = (t2 - t1) * 1e3, build[r] = (t3 - t2) * 1e3, total[r] = (t3 - t1) * 1e3;
        CHECK(gp_undo_restore(&base, s), "volta");
    }
    double m = gpb_median(miss, reps), e = gpb_median(erase, reps);
    gpb_row(n, "borracha: quadro de 310 px sem tocar nada", m, "ms");
    gpb_row(n, "borracha: quadro de 310 px tocando 5 traços", e, "ms");
    gpb_row(n, "borracha: rebuild da GPU na CPU no quadro", gpb_median(build, reps), "ms");
    gpb_row(n, "borracha: QUADRO de arrasto (TOTAL)", gpb_median(total, reps), "ms");
    if (n == 10000) {
        gpb_goal(n, "borracha tocando 5 traços (10 mil)", e, 3.0, "ms");
        gpb_goal(n, "borracha sem tocar nada (10 mil)", m, 1.0, "ms");
        gpb_goal(n, "borracha: quadro total (10 mil)", gpb_median(total, reps), 8.0, "ms");
    }
    gp_undo_free(&base);
    gpb_view_free(&shown);
}

static void gpb_pick(Scene* s, int o, const View3D* v, int n) {
    g_gpb_rng = 0x9E3779B9u;
    double sum = 0.0, worst = 0.0;
    int hits = 0;
    for (int i = 0; i < GPB_CLICKS; i++) {
        float mx = (float)GPB_W * gpb_rand(), my = (float)GPB_H * gpb_rand();
        double t0 = tl_time_seconds();
        float d = gp_pick_px(s, &s->objects[o], v, 1, mx, my, 10.0f);
        double dt = (tl_time_seconds() - t0) * 1e3;
        sum += dt;
        worst = dt > worst ? dt : worst;
        hits += d >= 0.0f ? 1 : 0;
    }
    CHECK(hits > 0 && hits < GPB_CLICKS, "cliques que acertam: %d", hits);
    gpb_row(n, "clique (gp_pick_px), média de 100", sum / GPB_CLICKS, "ms");
    gpb_row(n, "clique (gp_pick_px), pior de 100", worst, "ms");
    if (n == 10000) {
        gpb_goal(n, "clique, média (10 mil)", sum / GPB_CLICKS, 1.0, "ms");
        gpb_goal(n, "clique, pior (10 mil)", worst, 2.0, "ms");
    }
}

// G / R / S (slice M2): one step of the transform (gp_edit_xform_set) plus the next frame's rebuild of the changed blocks
// (CPU half of the upload: the build and the copy into one piece; the GPU's own copy is measured in gpencil-gpu). With 100
// strokes side by side in the drawing (their blocks only), with 100 spread over it, and with every stroke.
static void gpb_xform(Scene* s, int o, int n, int reps, bool fill) {
    static const char* const which[3] = { "100 vizinhos", "100 espalhados", "todos" };
    gpb_material_fill(s, o, fill);
    GpUndo base;
    CHECK(gp_undo_capture(&base, s), "captura");
    reps = reps < 5 ? 5 : reps > 21 ? 21 : reps;
    for (int w = 0; w < 3; w++) {
        GpFrame* f = &object_gpencil(s, &s->objects[o])->layers[0].frames[0];
        int total = f->drawing->stroke_count, count = w == 2 ? total : total < 100 ? total : 100;
        gp_edit_select_all(s, o, 1, 1);
        GpDrawing* d = gp_frame_drawing_sel_mutable(f);
        for (int i = 0; i < count; i++) gp_drawing_sel_set(d, w == 1 ? i * (total / count) : i, true);
        GpbCache shown = { 0 };
        CHECK(gpb_view_frame(s, o, &shown), "o quadro na tela antes");
        vec3 c = v3(0, 0, 0);
        CHECK(gp_edit_selection_center(s, o, 1, &c), "pivô");
        GpEditXform x;
        double t0 = tl_time_seconds();
        CHECK(gp_edit_xform_begin(&x, s, o, 1), "começa");
        double begin = (tl_time_seconds() - t0) * 1e3;
        static double set[32], total_ms[32];
        double bytes = 0.0;
        int built = 0;
        for (int r = 0; r < reps; r++) {
            mat4 xf = mat4_translate(v3(0.001f * (float)(r + 1), 0, 0));
            t0 = tl_time_seconds();
            CHECK(gp_edit_xform_set(&x, s, &xf), "passo");
            double t1 = tl_time_seconds();
            CHECK(gpb_view_frame(s, o, &shown), "rebuild");
            set[r] = (t1 - t0) * 1e3;
            total_ms[r] = (tl_time_seconds() - t0) * 1e3;
            bytes = shown.bytes, built = shown.built;
        }
        t0 = tl_time_seconds();
        gp_edit_xform_end(&x, s, false);
        double cancel = (tl_time_seconds() - t0) * 1e3;
        char name[128];
        const char* with = fill ? "com preench." : "sem preench.";
        printf("    G/R/S %s (%s): começo %.3f ms, set %.3f ms, passo %.3f ms, cancelar %.3f ms, %d blocos, %.2f MiB\n",
               which[w], with, begin, gpb_median(set, reps), gpb_median(total_ms, reps), cancel, built, bytes / 1048576.0);
        snprintf(name, sizeof name, "G/R/S %s, %s: passo (set + rebuild na CPU)", which[w], with);
        if (n == 10000 && !fill && w != 1)
            gpb_goal(n, name, gpb_median(total_ms, reps), w == 2 ? 50.0 : 3.0, "ms");
        else
            gpb_row(n, name, gpb_median(total_ms, reps), "ms");
        gpb_view_free(&shown);
        CHECK(gp_undo_restore(&base, s), "volta");
    }
    gp_undo_free(&base);
}

// Interpolate (slice I1): `count` pairs of strokes between two keys of a layer of their own. begin (resample + the first
// in-between), a modal step (gp_interp_set) and, apart, the next frame's rebuild of the new blocks (CPU half of the upload)
static void gpb_interp(Scene* s, int o, int n, int count, int reps) {
    gpb_material_fill(s, o, false);
    GpUndo base;
    CHECK(gp_undo_capture(&base, s), "captura");
    GpData* g = object_gpencil(s, &s->objects[o]);
    int li = gp_layer_add(g, "interp");
    CHECK(li >= 0 && gp_layer_frame_insert(&g->layers[li], 1, GP_KEY_KEYFRAME, NULL) == 0 &&
              gp_layer_frame_insert(&g->layers[li], 11, GP_KEY_KEYFRAME, NULL) == 1,
          "camada");
    const GpDrawing* src = g->layers[0].frames[0].drawing;
    static GpPoint moved[GPB_POINTS];
    bool ok = true;
    for (int k = 0; ok && k < count && k < src->stroke_count; k++) {
        const GpPoint* p = NULL;
        const GpStroke* st = gp_drawing_stroke(src, k, &p);
        ok = gp_drawing_append_stroke(g->layers[li].frames[0].drawing, st, p, st->count) >= 0;
        for (int i = 0; i < st->count && i < GPB_POINTS; i++) moved[i] = p[i], moved[i].co.x += 0.1f, moved[i].co.z += 0.05f;
        ok = ok && gp_drawing_append_stroke(g->layers[li].frames[1].drawing, st, moved,
                                            st->count < GPB_POINTS ? st->count : GPB_POINTS) >= 0;
    }
    CHECK(ok, "traços");
    GpInterpOptions opt;
    gp_interp_options_default(&opt);
    reps = reps < 5 ? 5 : reps > 21 ? 21 : reps;
    static double begin[32], set[32], rebuild[32];
    static GpInterp it;
    double bytes = 0.0;
    int built = 0, points = 0;
    for (int r = 0; r < reps; r++) {
        GpbCache shown = { 0 };
        CHECK(gpb_view_frame(s, o, &shown), "o quadro na tela antes");
        double t0 = tl_time_seconds();
        int res = gp_interp_begin(&it, s, o, 6, &opt);
        begin[r] = (tl_time_seconds() - t0) * 1e3;
        CHECK(res == GP_INTERP_OK && it.layers[0].pairs == count, "começa: %d", res);
        CHECK(gpb_view_frame(s, o, &shown), "o primeiro quadro");
        t0 = tl_time_seconds();
        CHECK(gp_interp_set(&it, s, 0.01f * (float)(r + 1)), "passo");
        double t1 = tl_time_seconds();
        CHECK(gpb_view_frame(s, o, &shown), "rebuild");
        set[r] = (t1 - t0) * 1e3;
        rebuild[r] = (tl_time_seconds() - t1) * 1e3;
        bytes = shown.bytes, built = shown.built;
        points = it.layers[0].first[it.layers[0].pairs];
        gp_interp_end(&it, s, false);
        gpb_view_free(&shown);
    }
    printf("    interpolar %d pares (%d pontos): rebuild %.3f ms, %d blocos, %.2f MiB por passo\n", count, points,
           gpb_median(rebuild, reps), built, bytes / 1048576.0);
    char name[128];
    snprintf(name, sizeof name, "interpolar %d pares: começo", count);
    if (n == 10000) gpb_goal(n, name, gpb_median(begin, reps), count == 200 ? 3.0 : 60.0, "ms");
    else gpb_row(n, name, gpb_median(begin, reps), "ms");
    snprintf(name, sizeof name, "interpolar %d pares: passo (set)", count);
    if (n == 10000) gpb_goal(n, name, gpb_median(set, reps), count == 200 ? 1.0 : 25.0, "ms");
    else gpb_row(n, name, gpb_median(set, reps), "ms");
    CHECK(gp_undo_restore(&base, s), "volta");
    gp_undo_free(&base);
}

// The sequence (slice I2): 10 Breakdowns between two keys of 200 strokes of their own layer (one Ctrl+Shift+E)
static void gpb_interp_seq(Scene* s, int o, int n, int reps) {
    gpb_material_fill(s, o, false);
    GpUndo base, keyed;
    CHECK(gp_undo_capture(&base, s), "captura");
    GpData* g = object_gpencil(s, &s->objects[o]);
    int li = gp_layer_add(g, "sequencia");
    CHECK(li >= 0 && gp_layer_frame_insert(&g->layers[li], 1, GP_KEY_KEYFRAME, NULL) == 0 &&
              gp_layer_frame_insert(&g->layers[li], 12, GP_KEY_KEYFRAME, NULL) == 1,
          "camada");
    const GpDrawing* src = g->layers[0].frames[0].drawing;
    bool ok = src->stroke_count >= 200;
    for (int k = 0; ok && k < 200; k++) {
        const GpPoint* p = NULL;
        const GpStroke* st = gp_drawing_stroke(src, k, &p);
        for (int f = 0; ok && f < 2; f++)
            ok = gp_drawing_append_stroke(g->layers[li].frames[f].drawing, st, p, st->count) >= 0;
    }
    CHECK(ok && gp_undo_capture(&keyed, s), "traços");
    GpInterpOptions opt;
    gp_interp_options_default(&opt);
    reps = reps < 5 ? 5 : reps > 21 ? 21 : reps;
    static double run[32];
    for (int r = 0; r < reps; r++) {
        int made = 0;
        double t0 = tl_time_seconds();
        int res = gp_interp_sequence(s, o, 1, &opt, &made);
        run[r] = (tl_time_seconds() - t0) * 1e3;
        CHECK(res == GP_INTERP_OK && made == 10, "sequência: %d, %d", res, made);
        CHECK(gp_undo_restore(&keyed, s), "volta");
    }
    if (n == 10000) gpb_goal(n, "interpolar sequência: 10 quadros x 200 traços", gpb_median(run, reps), 15.0, "ms");
    else gpb_row(n, "interpolar sequência: 10 quadros x 200 traços", gpb_median(run, reps), "ms");
    CHECK(gp_undo_restore(&base, s), "volta");
    gp_undo_free(&keyed);
    gp_undo_free(&base);
}

// Edit Mode's selection (slice M1): a click, a box over everything and A (all, then none), the strokes' boxes already made
// by the picks. Every action starts from an undo step holding the drawing, as in the app.
static void gpb_select(Scene* s, int o, const View3D* v, int n, int reps) {
    static double click[64], box[64], all[64];
    reps = reps < 3 ? 3 : reps > 21 ? 21 : reps;
    GpUndo u = { 0 };
    int total = gpb_shown(s, o)->stroke_count;
    int64_t cap = gp_debug_point_cap();
    float mx = 0, my = 0;
    const GpPoint* p = NULL;
    gp_drawing_stroke(gpb_shown(s, o), total - 1, &p); // one of the targets, alone at the top
    view3d_project(v, p[GPB_POINTS / 2].co, &mx, &my);
    for (int r = 0; r < reps; r++) {
        gp_undo_free(&u);
        CHECK(gp_undo_capture(&u, s), "captura");
        double t0 = tl_time_seconds();
        int a = gp_edit_select_pick(s, o, v, 1, mx, my, 10.0f, GP_SEL_SET);
        click[r] = (tl_time_seconds() - t0) * 1e3;
        gp_undo_free(&u);
        CHECK(gp_undo_capture(&u, s), "captura");
        t0 = tl_time_seconds();
        int b = gp_edit_select_box(s, o, v, 1, 0.0f, 0.0f, (float)GPB_W, (float)GPB_H, GP_SEL_SET);
        box[r] = (tl_time_seconds() - t0) * 1e3;
        CHECK(a == 1 && b == total - 1 && gp_edit_selected_count(s, o, 1) == total, "seleção: %d %d", a, b);
        gp_undo_free(&u);
        CHECK(gp_undo_capture(&u, s), "captura");
        t0 = tl_time_seconds();
        int c = gp_edit_select_all(s, o, 1, 1);
        all[r] = (tl_time_seconds() - t0) * 1e3;
        CHECK(c == total && gp_edit_select_all(s, o, 1, 1) == 0, "nada: %d", c);
    }
    gp_undo_free(&u);
    CHECK(gp_debug_point_cap() == cap, "selecionar não copia pontos");
    if (n == 10000) {
        gpb_goal(n, "modo edição: clique (10 mil)", gpb_median(click, reps), 2.0, "ms");
        gpb_goal(n, "modo edição: caixa em tudo (10 mil)", gpb_median(box, reps), 10.0, "ms");
        gpb_goal(n, "modo edição: A / Alt+A (10 mil)", gpb_median(all, reps), 1.0, "ms");
    } else {
        gpb_row(n, "modo edição: clique", gpb_median(click, reps), "ms");
        gpb_row(n, "modo edição: caixa em tudo", gpb_median(box, reps), "ms");
        gpb_row(n, "modo edição: A / Alt+A", gpb_median(all, reps), "ms");
    }
}

// Delete, duplicate and material of every stroke selected (slice M3), each from an undo step holding the drawing
static void gpb_edit_ops(Scene* s, int o, int n, int reps) {
    static const char* const which[3] = { "excluir", "duplicar", "atribuir material" };
    static const double goals[3] = { 15.0, 40.0, 30.0 };
    static double t[32];
    reps = reps < 5 ? 5 : reps > 21 ? 21 : reps;
    gpx_new_material(s, o, GPX_MAT_COPY);
    int slot = s->objects[o].slot_count - 1;
    GpUndo base = { 0 };
    CHECK(gp_undo_capture(&base, s), "captura");
    for (int w = 0; w < 3; w++) {
        for (int r = 0; r < reps; r++) {
            CHECK(gp_undo_restore(&base, s), "volta");
            gp_edit_select_all(s, o, 1, 0);
            int total = gp_edit_selected_count(s, o, 1);
            GpUndo u = { 0 };
            CHECK(gp_undo_capture(&u, s), "captura");
            double t0 = tl_time_seconds();
            int got = w == 0   ? gp_edit_delete_selected(s, o, 1)
                      : w == 1 ? gp_edit_duplicate_selected(s, o, 1)
                               : gp_edit_set_material_selected(s, o, 1, slot);
            t[r] = (tl_time_seconds() - t0) * 1e3;
            CHECK(total > 0 && got == total, "%s: %d de %d", which[w], got, total);
            gp_undo_free(&u);
        }
        char name[96];
        snprintf(name, sizeof name, "modo edição: %s tudo", which[w]);
        if (n == 10000) gpb_goal(n, name, gpb_median(t, reps), goals[w], "ms");
        else gpb_row(n, name, gpb_median(t, reps), "ms");
    }
    CHECK(gp_undo_restore(&base, s), "volta");
    gp_undo_free(&base);
}

static void gpb_render(Scene* s, int o, const View3D* v, int n) {
    float* rgba = malloc(sizeof(float) * 4 * GPB_W * GPB_H);
    CHECK(rgba != NULL, "memória do F12");
    if (!rgba) return;
    RenderCamera cam;
    gpt_view_camera(v, GPB_W, GPB_H, &cam);
    for (int fill = 0; fill < 2; fill++) {
        gpb_material_fill(s, o, fill != 0);
        for (int i = 0; i < GPB_W * GPB_H * 4; i++) rgba[i] = 0.0f;
        double t0 = tl_time_seconds();
        bool oom = false;
        GpRenderSnap* snap = gp_render_snapshot(s, 1, &oom);
        double t1 = tl_time_seconds();
        int drawn = snap ? gp_render_composite(snap, &cam, rgba, GPB_W, GPB_H, NULL) : 0;
        double t2 = tl_time_seconds();
        CHECK(snap && !oom && drawn == gpb_shown(s, o)->stroke_count, "F12: %d traços", drawn);
        gp_render_snapshot_free(snap);
        gpb_row(n, fill ? "F12 1080p: snapshot (com preench.)" : "F12 1080p: snapshot (sem preench.)", (t1 - t0) * 1e3, "ms");
        char what[96];
        snprintf(what, sizeof what, "F12 1080p: composição, %d threads (%s)", tl_pool_threads(),
                 fill ? "com preench." : "sem preench.");
        gpb_row(n, what, (t2 - t1) * 1e3, "ms");
        if (n == 10000)
            gpb_goal(n, fill ? "F12 1080p com preench. (10 mil)" : "F12 1080p sem preench. (10 mil)", (t2 - t1) * 1e3,
                     fill ? 450.0 : 150.0, "ms");
    }
    free(rgba);
}

// The viewport's layer per view (slice C) at 1920 x 1080: its memory, a frame that redraws it (the camera moved) against
// a still one (only the composite; the test's window is 320 x 240, so the composite itself is not the full screen's).
// Wall time of record + submit + the GPU finishing, medians of 15.
static int gpb_time_cmp(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y;
}

static void gpb_layer(Scene* s, const View3D* v, int n) {
    gpb_material_fill(s, 0, false);
    if (!gpt_gpu_init()) {
        printf("    (sem placa com fila gráfica: camada não medida)\n");
        gpt_gpu_shutdown();
        return;
    }
    GpView* gv = gp_view_create(NULL, &G.ctx, G.pass);
    CHECK(gv != NULL, "vista do bench");
    if (gv) {
        View3D view = *v;
        for (int i = 0; i < 4; i++) gpt_frame(gv, s, &view, NULL, false, NULL);
        vkQueueWaitIdle(G.ctx.queue);
        double times[2][15];
        int passes[2] = { 0, 0 };
        for (int still = 0; still < 2; still++)
            for (int i = 0; i < 15; i++) {
                if (!still) {
                    view.target.x = v->target.x + 0.001f * (float)(1 + (i & 1));
                    view3d_update(&view);
                }
                double t0 = tl_time_seconds();
                gpt_frame(gv, s, &view, NULL, false, NULL);
                vkQueueWaitIdle(G.ctx.queue);
                times[still][i] = (tl_time_seconds() - t0) * 1e3;
                int p = 0;
                gp_view_layer_stats(gv, &p, NULL, NULL);
                passes[still] += p;
            }
        qsort(times[0], 15, sizeof(double), gpb_time_cmp);
        qsort(times[1], 15, sizeof(double), gpb_time_cmp);
        uint64_t bytes = 0;
        int targets = 0;
        gp_view_layer_memory(gv, &bytes, &targets);
        CHECK(passes[0] == 15 && passes[1] == 0 && targets == 1, "camada: %d e %d passes, %d alvos", passes[0], passes[1],
              targets);
        gpb_row(n, "camada 1080p: memória por vista com GP", (double)bytes / 1048576.0, "MiB");
        gpb_row(n, "camada 1080p: quadro que a refaz (CPU + GPU)", times[0][7], "ms");
        gpb_row(n, "camada 1080p: quadro com a tela parada (CPU + GPU)", times[1][7], "ms");
        vkDeviceWaitIdle(G.ctx.device);
        gp_view_destroy(gv, &G.ctx);
    }
    gpt_gpu_shutdown();
}

static void gpb_undo_memory(Scene* s, int o, int n, int steps) {
    gpb_material_fill(s, o, false);
    static GpUndo ring[GPB_UNDO_STEPS];
    memset(ring, 0, sizeof ring);
    GpLiveStroke ls;
    memset(&ls, 0, sizeof ls);
    double t0 = tl_time_seconds();
    bool ok = true;
    for (int i = 0; i < steps && ok; i++) {
        int why = -1;
        ok = gpb_live(&ls, o, i) && gp_stroke_commit(s, &ls, 1, false, false, &why) >= 0 && gp_undo_capture(&ring[i], s);
    }
    double dt = (tl_time_seconds() - t0) * 1e3;
    CHECK(ok, "%d passos", steps);
    // every live block is the ring's or the scene's (which equals the last step)
    double p = (double)gpb_shown(s, o)->point_count;
    double ratio = (double)gp_debug_point_cap() / p, mib = (double)gp_block_memory() / 1048576.0;
    char what[96];
    snprintf(what, sizeof what, "undo %d passos: blocos distintos", steps);
    gpb_row(n, what, gp_debug_live_blocks(), "");
    snprintf(what, sizeof what, "undo %d passos: pontos reservados / pontos do quadro", steps);
    gpb_row(n, what, ratio, "x P");
    snprintf(what, sizeof what, "undo %d passos: blocos (cena + passos, com caches)", steps);
    gpb_row(n, what, mib, "MiB");
    snprintf(what, sizeof what, "undo %d passos: só os passos (gp_undo_bytes)", steps);
    gpb_row(n, what, (double)gp_undo_bytes(s) / 1048576.0, "MiB");
    snprintf(what, sizeof what, "undo %d passos: um traço + captura (média)", steps);
    gpb_row(n, what, dt / steps, "ms");
    if (n == 10000) {
        gpb_goal(n, "undo 32 passos: pontos / P (10 mil)", ratio, 1.5, "x P");
        gpb_goal(n, "undo 32 passos: memória dos blocos (10 mil)", mib, 40.0, "MiB");
    }
    for (int i = 0; i < steps; i++) gp_undo_free(&ring[i]);
    gp_live_free(&ls);
}

// The Fill tool (slice F1): a closed box in the free band at the top, right of the eraser's targets, clicked in; the
// whole scene is boundary. Last: it adds strokes.
static void gpb_balde(Scene* s, int o, const View3D* v, int n, int reps) {
    GpDrawing* d = gp_frame_drawing_mutable(&object_gpencil(s, &s->objects[o])->layers[0].frames[0]);
    static const float c[4][2] = { { 1.2f, 1.6f }, { 4.1f, 1.6f }, { 4.1f, 2.35f }, { 1.2f, 2.35f } };
    GpPoint p[4];
    for (int i = 0; i < 4; i++) p[i] = (GpPoint){ v3(c[i][0], 0.0f, c[i][1]), 0.01f, 1.0f };
    CHECK(d && gp_drawing_add_stroke(d, p, 4, 0, true) >= 0, "balde: caixa");
    float mx = 0, my = 0;
    view3d_project(v, v3(2.6f, 0.0f, 1.97f), &mx, &my);
    const GpToolSettings* t = scene_gp_tool(s);
    double total[8], raster[8], flood[8], outline[8], commit[8];
    int points = 0;
    for (int i = 0; i < reps; i++) {
        GpFillStats st;
        double t0 = tl_time_seconds();
        int r = gp_fill_at(s, o, v, 1, mx, my, t, false, false, NULL, NULL, &st);
        total[i] = (tl_time_seconds() - t0) * 1000.0;
        CHECK(r == GP_FILLR_OK && st.area_px > 50000, "balde: preencheu: %d %d", r, st.area_px);
        raster[i] = st.ms_raster, flood[i] = st.ms_flood, outline[i] = st.ms_outline, commit[i] = st.ms_commit;
        points = st.points;
        // (the fill's own line is a boundary of the next one: its material shows the stroke; it goes before the next)
        d = gp_frame_drawing_mutable(&object_gpencil(s, &s->objects[o])->layers[0].frames[0]);
        if (d && r == GP_FILLR_OK) gp_drawing_remove_stroke(d, d->stroke_count - 1);
    }
    gpb_row(n, "balde: pontos de contorno", points, "pontos");
    gpb_row(n, "balde: raster", gpb_median(raster, reps), "ms");
    gpb_row(n, "balde: flood + dilatar", gpb_median(flood, reps), "ms");
    gpb_row(n, "balde: contorno + simplificar", gpb_median(outline, reps), "ms");
    gpb_row(n, "balde: commit", gpb_median(commit, reps), "ms");
    double all = gpb_median(total, reps);
    if (n == 10000) gpb_goal(n, "balde 1080p (10 mil)", all, 60.0, "ms");
    else if (n == 1000) gpb_goal(n, "balde 1080p (1 mil)", all, 15.0, "ms");
    else gpb_row(n, "balde: TOTAL", all, "ms");
    double t0 = tl_time_seconds(); // the worst flood: the open area of the whole view's top
    view3d_project(v, v3(-3.0f, 0.0f, 2.2f), &mx, &my);
    int r = gp_fill_at(s, o, v, 1, mx, my, t, false, false, NULL, NULL, NULL);
    gpb_row(n, "balde: área aberta (recusa)", (tl_time_seconds() - t0) * 1000.0, "ms");
    CHECK(r == GP_FILLR_OPEN, "balde: aberta: %d", r);
}

static void gpb_run(int n, int reps, int undo_steps) {
    int live0 = gp_debug_live_drawings();
    static Scene s;
    View3D v;
    gpb_view(&v);
    float x = 0, y = 0;
    double t0 = tl_time_seconds();
    int o = gpb_scene(&s, &v, n, &x, &y);
    printf("\ncena de %d traços (+%d da borracha), %d pontos\n", n, GPB_TARGETS, gpb_shown(&s, o)->point_count);
    CHECK(gpb_shown(&s, o)->stroke_count == n + GPB_TARGETS, "cena");
    gpb_fill_and_build(&s, o, n);
    gpb_eraser(&s, o, &v, n, x, y, reps);
    gpb_pick(&s, o, &v, n);
    gpb_select(&s, o, &v, n, reps);
    gpb_edit_ops(&s, o, n, reps);
    gpb_xform(&s, o, n, reps, false);
    gpb_xform(&s, o, n, reps, true);
    gpb_interp(&s, o, n, 200, reps);
    if (n == 10000) gpb_interp(&s, o, n, 10000, reps);
    gpb_interp_seq(&s, o, n, reps);
    gpb_render(&s, o, &v, n);
    gpb_layer(&s, &v, n);
    gpb_release(&s, o, n, false, reps);
    gpb_release(&s, o, n, true, reps);
    gpb_undo_memory(&s, o, n, undo_steps); // it adds strokes
    gpb_balde(&s, o, &v, n, reps);
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0 && !gp_debug_live_blocks(), "vazados: %d desenhos, %d blocos",
          gp_debug_live_drawings() - live0, gp_debug_live_blocks());
    printf("cena de %d traços: %.1f s\n", n, tl_time_seconds() - t0);
}

static int test_gpencil_bench_main(void) {
    printf("grease pencil: bench sem tela (tempos em ms, medianas)\n");
    double t0 = tl_time_seconds();
    gpb_run(1000, 5, GPB_UNDO_STEPS);
    gpb_run(10000, 3, GPB_UNDO_STEPS);
    const char* big = getenv("TLENDER_GP_BENCH_BIG");
    if (big && strcmp(big, "1") == 0) gpb_run(100000, 1, 4); // 32 steps would hold ~7 GB: 4, the cost per step is flat
    printf("\ntotal %.1f s\n%d verificações, %d falha(s)\n", tl_time_seconds() - t0, g_checks, g_failed);
    return g_failed ? 1 : 0;
}

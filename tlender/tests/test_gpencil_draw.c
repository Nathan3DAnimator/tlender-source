// Grease Pencil's Draw Mode, the pure half (gpencil_draw.c), and Blender's defaults. Included by test_gpencil.c.
#include "keymap.h"

// A stroke of pointer samples through world points (at the view's pixels)
static void gpt_sample(GpLiveStroke* ls, const View3D* v, const Scene* s, const GpToolSettings* t, vec3 world, float pressure) {
    float x = 0, y = 0;
    view3d_project(v, world, &x, &y);
    gp_live_add(ls, v, s, t, x, y, pressure);
}

static void gpt_px_view(View3D* v) { // 800 x 600 orthographic front view: 5 m of height
    gpt_front_view(v);
    v->ortho = true;
    v->dist = 5.0f;
    view3d_update(v);
}

static void test_gpencil_drawing(void) {
    printf("grease pencil: modo desenho\n");
    int live0 = gp_debug_live_drawings();
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_gpencil(&s, v3(0, 2.0f, 0));
    s.objects[o].scale = v3(2, 2, 2);
    scene_update_world(&s);
    GpToolSettings* t = scene_gp_tool(&s);
    CHECK(t && s.gp_tool == t, "ferramenta");
    View3D v;
    gpt_px_view(&v);
    GpLiveStroke ls;
    memset(&ls, 0, sizeof ls);
    ls.object = o;

    // the Front plane through the object's origin: y = 2 in the world, so 0 in the object
    vec3 w;
    CHECK(gp_pointer_to_world(&v, &s, &s.objects[o], t, 400, 300, &w) && fabsf(w.y - 2.0f) < 1e-4f, "plano Frente: y %g", w.y);
    t->placement = GP_PLACE_CURSOR;
    s.cursor = v3(0, -1.5f, 0);
    CHECK(gp_pointer_to_world(&v, &s, &s.objects[o], t, 400, 300, &w) && fabsf(w.y + 1.5f) < 1e-4f, "Cursor 3D");
    t->placement = GP_PLACE_ORIGIN;
    t->plane = GP_PLANE_TOP;
    CHECK(!gp_pointer_to_world(&v, &s, &s.objects[o], t, 400, 350, &w), "plano visto de perfil recusa");
    t->plane = GP_PLANE_VIEW;
    CHECK(gp_pointer_to_world(&v, &s, &s.objects[o], t, 100, 100, &w) && fabsf(w.y - 2.0f) < 1e-4f, "plano da vista");
    t->plane = GP_PLANE_FRONT;

    // radius by pressure (object units: the scale 2), opacity, the spacing and the mouse
    float px = view3d_pixel_size(&v, v3(0, 2, 0));
    gpt_sample(&ls, &v, &s, t, v3(0, 2, 0), -1.0f);
    CHECK(ls.count == 1 && fabsf(ls.pts[0].radius - 20.0f * px / 2.0f) < 1e-5f && fabsf(ls.pts[0].opacity - 0.6f) < 1e-6f &&
              v3_len(ls.pts[0].co) < 1e-4f,
          "mouse: raio %g (%g), força %g", ls.pts[0].radius, 20.0f * px / 2.0f, ls.pts[0].opacity);
    uint64_t serial = ls.serial;
    CHECK(!gp_live_add(&ls, &v, &s, t, 400.5f, 300, -1) && ls.count == 1 && ls.serial == serial, "menos que o espaçamento");
    gpt_sample(&ls, &v, &s, t, v3(1, 2, 0), 0.25f);
    CHECK(ls.count == 2 && fabsf(ls.pts[1].radius - 5.0f * px / 2.0f) < 1e-5f && fabsf(ls.pts[1].opacity - 0.15f) < 1e-6f &&
              fabsf(ls.pts[1].co.x - 0.5f) < 1e-4f && ls.serial != serial,
          "pressão no raio e na força: %g %g", ls.pts[1].radius, ls.pts[1].opacity);
    t->pressure_radius = false, t->pressure_strength = false;
    gpt_sample(&ls, &v, &s, t, v3(1, 2, 1), 0.25f);
    CHECK(fabsf(ls.pts[2].radius - 20.0f * px / 2.0f) < 1e-5f && fabsf(ls.pts[2].opacity - 0.6f) < 1e-6f, "pressão desligada");

    // commit and the keyframe rules (Blender's), the refusals
    int why = -1;
    CHECK(gp_stroke_commit(&s, &ls, 3, false, false, &why) == 0 && why == GP_OK && ls.count == 0, "traço");
    GpData* g = object_gpencil(&s, &s.objects[o]);
    CHECK(g->layers[0].frame_count == 1 && g->layers[0].frames[0].frame == 3 &&
              g->layers[0].frames[0].drawing->point_count == 3,
          "chave no quadro atual");
    gpt_sample(&ls, &v, &s, t, v3(0, 2, -1), -1);
    CHECK(gp_stroke_commit(&s, &ls, 8, false, false, &why) == 1 && g->layers[0].frame_count == 1, "sem Auto Key: na mostrada");
    gpt_sample(&ls, &v, &s, t, v3(0, 2, -1), -1);
    CHECK(gp_stroke_commit(&s, &ls, 8, true, false, &why) == 0 && g->layers[0].frame_count == 2 &&
              g->layers[0].frames[1].frame == 8,
          "Auto Key: chave nova em branco");
    gpt_sample(&ls, &v, &s, t, v3(0, 2, -1), -1);
    CHECK(gp_stroke_commit(&s, &ls, 12, true, true, &why) == 1 && g->layers[0].frame_count == 3 &&
              g->layers[0].frames[2].drawing->stroke_count == 2 && g->layers[0].frames[1].drawing->stroke_count == 1,
          "Desenho aditivo: parte do mostrado, sem mudá-lo");
    static const struct { int why; const char* msg; } refuse[] = {
        { GP_REFUSE_LOCKED, "Camada travada" }, { GP_REFUSE_HIDDEN, "Camada oculta" }, { GP_REFUSE_NO_LAYER, "Sem camada ativa" }
    };
    for (int i = 0; i < 3; i++) {
        g->layers[0].lock = i == 0, g->layers[0].hide = i == 1;
        if (i == 2) g->layer_active = -1;
        gpt_sample(&ls, &v, &s, t, v3(0, 2, 0), -1);
        CHECK(gp_stroke_commit(&s, &ls, 20, true, false, &why) == -1 && why == refuse[i].why && ls.count == 0 &&
                  g->layers[0].frame_count == 3 && strcmp(gp_refusal_msgid(why), refuse[i].msg) == 0,
              "recusa %d", i);
    }
    g->layers[0].lock = g->layers[0].hide = false;
    g->layer_active = 0;
    // a closed live stroke (a shape's) is committed closed
    for (int closed = 1; closed >= 0; closed--) {
        gpt_sample(&ls, &v, &s, t, v3(0, 2, 0), -1);
        gpt_sample(&ls, &v, &s, t, v3(1, 2, 0), -1);
        gpt_sample(&ls, &v, &s, t, v3(1, 2, 1), -1);
        ls.cyclic = closed != 0;
        int at = gp_stroke_commit(&s, &ls, 12, false, false, &why);
        const GpDrawing* cd = g->layers[0].frames[2].drawing;
        CHECK(at >= 0 && gp_drawing_stroke(cd, at, NULL)->cyclic == (closed != 0) && !ls.cyclic, "fechado %d no commit", closed);
    }
    gp_live_free(&ls);
    CHECK(!ls.pts && !ls.cap, "livre");

    // the eraser, on a straight line of 5 points from x = -2 to 2 (world), at frame 30
    s.objects[o].scale = v3(1, 1, 1);
    s.objects[o].loc = v3(0, 0, 0);
    scene_update_world(&s);
    int k = gp_layer_frame_insert(&g->layers[0], 30, GP_KEY_KEYFRAME, NULL);
    GpDrawing* d = g->layers[0].frames[k].drawing;
    gpt_line(d, 5, -2.0f, 1.0f, 0.0f, 0);
    gpt_line(d, 2, -2.0f, 4.0f, 1.5f, 1);
    gp_drawing_stroke_mut(d, 0, NULL)->softness = 0.25f;
    float cx, cy;
    view3d_project(&v, v3(0.5f, 0, 0), &cx, &cy);
    float r = 0.25f / view3d_pixel_size(&v, v3(0, 0, 0));
    CHECK(gp_erase(&s, o, &v, 30, cx, cy + 200, r, GP_ERASE_POINT) == 0 && g->layers[0].frames[k].drawing == d,
          "longe: nada, sem cópia");
    g->layers[0].lock = true;
    CHECK(gp_erase(&s, o, &v, 30, cx, cy, r, GP_ERASE_POINT) == 0, "camada travada não apaga");
    g->layers[0].lock = false;
    GpData copy;
    gp_data_copy(&copy, g); // an undo step: what it holds must not change
    CHECK(gp_erase(&s, o, &v, 30, cx, cy, r, GP_ERASE_POINT) == 1, "Ponto: um traço cortado");
    GpDrawing* e = g->layers[0].frames[k].drawing;
    CHECK(e != d && copy.layers[0].frames[k].drawing == d && d->stroke_count == 2 && e->stroke_count == 3,
          "copy on write: %d traços", e->stroke_count);
    if (e->stroke_count == 3) {
        const GpStroke *a = gpt_s(e, 0), *b = gpt_s(e, 1);
        CHECK(a->count == 4 && b->count == 3 && fabsf(gpt_p(e, 0, 3).co.x - 0.25f) < 1e-3f &&
                  fabsf(gpt_p(e, 1, 0).co.x - 0.75f) < 1e-3f && gpt_p(e, 1, 2).co.x == 2.0f &&
                  a->softness == 0.25f && b->softness == 0.25f && gpt_s(e, 2)->mat == 1 && gpt_s(e, 2)->count == 2,
              "as pontas no círculo: %d %d %g %g", a->count, b->count, gpt_p(e, 0, a->count - 1).co.x,
              gpt_p(e, 1, 0).co.x);
        CHECK(fabsf(gpt_p(e, 0, 3).radius - 0.05f) < 1e-6f && gpt_p(e, 0, 3).opacity == 1.0f,
              "raio e opacidade interpolados");
    }
    gp_data_free(&copy);
    // Stroke mode: a segment crossing the circle takes the whole stroke
    view3d_project(&v, v3(0.3f, 0, 1.5f), &cx, &cy);
    CHECK(gp_erase(&s, o, &v, 30, cx, cy, r, GP_ERASE_STROKE) == 1 &&
              g->layers[0].frames[k].drawing->stroke_count == 2,
          "Traço remove inteiro");
    // a dot goes; a closed stroke cut once becomes one open piece
    d = gp_frame_drawing_mutable(&g->layers[0].frames[k]);
    while (d->stroke_count) gp_drawing_remove_stroke(d, 0);
    GpPoint square[4] = { { { -1, 0, -1 }, 0.05f, 1 }, { { 1, 0, -1 }, 0.05f, 1 }, { { 1, 0, 1 }, 0.05f, 1 }, { { -1, 0, 1 }, 0.05f, 1 } };
    gp_drawing_add_stroke(d, square, 4, 0, true);
    GpPoint dot = { { 0, 0, 0 }, 0.1f, 1 };
    gp_drawing_add_stroke(d, &dot, 1, 0, false);
    view3d_project(&v, v3(0, 0, 0), &cx, &cy);
    CHECK(gp_erase(&s, o, &v, 30, cx, cy, r, GP_ERASE_POINT) == 1 && g->layers[0].frames[k].drawing->stroke_count == 1 &&
              gpt_s(g->layers[0].frames[k].drawing, 0)->cyclic,
          "o ponto some, o quadrado longe fica fechado");
    view3d_project(&v, v3(1.0f, 0, 0), &cx, &cy);
    CHECK(gp_erase(&s, o, &v, 30, cx, cy, r, GP_ERASE_POINT) == 1, "cortar o fechado");
    e = g->layers[0].frames[k].drawing;
    CHECK(e->stroke_count == 1 && !gpt_s(e, 0)->cyclic && gpt_s(e, 0)->count == 6 &&
              fabsf(gpt_p(e, 0, 0).co.z - 0.25f) < 1e-3f && fabsf(gpt_p(e, 0, 5).co.z + 0.25f) < 1e-3f,
          "fechado cortado uma vez: uma peça aberta (%d traços, %d pontos)", e->stroke_count, e->point_count);
    // a big eraser leaves nothing
    CHECK(gp_erase(&s, o, &v, 30, cx, cy, 5000.0f, GP_ERASE_POINT) == 1 &&
              g->layers[0].frames[k].drawing->stroke_count == 0,
          "tudo apagado");
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0, "sem vazamento: %d", gp_debug_live_drawings() - live0);
}

static float gpt_noise(uint32_t* rng); // (test_gpencil_stroke.c, included later)
static float gpt_poly_px(const GpInputSample* p, int n, float x, float y);

// The stroke's points on screen
static int gpt_live_screen(const GpLiveStroke* ls, const View3D* v, const Scene* s, GpInputSample* out, int cap) {
    mat4 m = object_matrix(&s->objects[ls->object]);
    int n = ls->count < cap ? ls->count : cap;
    for (int i = 0; i < n; i++) view3d_project(v, mat4_mul_point(m, ls->pts[i].co), &out[i].x, &out[i].y);
    return n;
}

// The farthest point of the circle (center, radius, angles 0..turn) from the stroke drawn
static float gpt_circle_error(const GpLiveStroke* ls, const View3D* v, const Scene* s, float cx, float cy, float r, float turn) {
    static GpInputSample sp[4096];
    int n = gpt_live_screen(ls, v, s, sp, 4096);
    float worst = 0.0f;
    for (int i = 0; i <= 2000; i++) {
        float a = turn * (float)i / 2000.0f;
        worst = fmaxf(worst, gpt_poly_px(sp, n, cx + r * cosf(a), cy + r * sinf(a)));
    }
    return worst;
}

// pts[i] is the projection of scr[i]: the same math as gp_live_add's
static bool gpt_live_matches(const GpLiveStroke* ls, const View3D* v, const Scene* s, const GpToolSettings* t) {
    GpLiveStroke one;
    memset(&one, 0, sizeof one);
    one.object = ls->object;
    bool ok = ls->count > 0 && ls->scr_cap >= ls->count;
    for (int i = 0; ok && i < ls->count; i++) {
        gp_live_clear(&one);
        ok = gp_live_add(&one, v, s, t, ls->scr[i].x, ls->scr[i].y, ls->scr[i].pressure) &&
             v3_len(v3_sub(one.pts[0].co, ls->pts[i].co)) < 1e-5f && fabsf(one.pts[0].radius - ls->pts[i].radius) < 1e-6f &&
             fabsf(one.pts[0].opacity - ls->pts[i].opacity) < 1e-6f;
    }
    gp_live_free(&one);
    return ok;
}

// Onda 2: every sample of the input through gp_live_feed, the filters and the release's post-processing
static void test_gpencil_feed(void) {
    printf("grease pencil: amostras e filtros no traço vivo\n");
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    scene_update_world(&s);
    GpToolSettings* t = scene_gp_tool(&s);
    View3D v;
    gpt_px_view(&v);
    GpLiveStroke ls;
    memset(&ls, 0, sizeof ls);
    ls.object = o;
    t->active_smooth = 0.0f;

    // a circle of 200 px drawn in a quarter of a second: 15 frames of 16 samples each
    enum { FRAMES = 15, PER = 16 };
    float turn = 6.2831853f, r = 200.0f;
    for (int f = 0; f <= FRAMES; f++) { // one sample a frame: the old way
        float a = turn * (float)f / FRAMES;
        gp_live_add(&ls, &v, &s, t, 400 + r * cosf(a), 300 + r * sinf(a), -1);
    }
    float old = gpt_circle_error(&ls, &v, &s, 400, 300, r, turn);
    gp_live_clear(&ls);
    static GpInputSample in[1001];
    int added = 0;
    for (int f = 0; f < FRAMES; f++) {
        for (int i = 0; i < PER; i++) {
            int k = f * PER + i;
            float a = turn * (float)k / (FRAMES * PER - 1);
            in[i] = (GpInputSample){ 400 + r * cosf(a), 300 + r * sinf(a), -1.0f, 0.001f * (float)k };
        }
        added += gp_live_feed(&ls, &v, &s, t, in, PER);
    }
    float now = gpt_circle_error(&ls, &v, &s, 400, 300, r, turn);
    printf("    círculo: erro %.2f px com 1 amostra por quadro, %.3f px com 16\n", old, now);
    CHECK(old > 2.0f && now < 0.25f && added == ls.count && ls.count > 200 && ls.samples_in == FRAMES * PER &&
              ls.scr[3].pressure == 1.0f,
          "16 amostras por quadro: erro %.3f px (1 por quadro: %.2f), %d pontos", now, old, ls.count);

    // active smoothing on a noisy line: scr and the points stay together, the old points are final
    gp_live_clear(&ls);
    CHECK(!ls.count && !ls.fixed && !ls.samples_in && !ls.stabilize && !ls.stab.started, "clear");
    t->active_smooth = 0.35f;
    uint32_t rng = 0x1234567u;
    GpPoint early = { 0 };
    float raw_err = 0.0f;
    for (int i = 0; i < 100; i++) {
        float noise = 3.0f * (gpt_noise(&rng) - 0.5f);
        GpInputSample q = { 100.0f + 5.0f * (float)i, 300.0f + noise, 0.3f + 0.6f * gpt_noise(&rng), 0 };
        raw_err += noise * noise;
        uint64_t serial = ls.serial;
        CHECK(gp_live_feed(&ls, &v, &s, t, &q, 1) == 1 && ls.serial != serial, "amostra %d", i);
        if (i == 40) early = ls.pts[20];
    }
    float err = 0.0f;
    for (int i = 0; i < ls.count; i++) err += (ls.scr[i].y - 300.0f) * (ls.scr[i].y - 300.0f);
    CHECK(ls.fixed == 100 - GP_ACTIVE_SMOOTH_WINDOW && memcmp(&early, &ls.pts[20], sizeof early) == 0 &&
              err < 0.36f * raw_err && gpt_live_matches(&ls, &v, &s, t),
          "suavização ativa: fixos %d, ruído %.2f", ls.fixed, raw_err > 0 ? sqrtf(err / raw_err) : 0.0f);

    // Stabilize Stroke: only when the stroke runs it
    gp_live_clear(&ls);
    t->active_smooth = 0.0f;
    t->use_stabilizer = true;
    ls.stabilize = true;
    GpInputSample s3[3] = { { 100, 100, 1, 0 }, { 130, 110, 1, 0 }, { 200, 100, 1, 0 } };
    CHECK(gp_live_feed(&ls, &v, &s, t, s3, 3) == 2 && ls.count == 2 && fabsf(ls.scr[1].x - 110.0f) < 1e-4f &&
              ls.samples_in == 3 && gpt_live_matches(&ls, &v, &s, t),
          "estabilizador no traço vivo: %d pontos, x %g", ls.count, ls.count > 1 ? ls.scr[1].x : 0.0f);
    t->use_stabilizer = false;

    // 1000 samples of the circle with the defaults, then the release: a light stroke that keeps the shape
    gp_live_clear(&ls);
    t->active_smooth = 0.35f;
    for (int i = 0; i < 1000; i++) {
        float a = turn * (float)i / 999.0f;
        in[i] = (GpInputSample){ 400 + r * cosf(a), 300 + r * sinf(a), -1.0f, 0.001f * (float)i };
    }
    gp_live_feed(&ls, &v, &s, t, in, 1000);
    int fed = ls.count;
    t->use_postprocess = false;
    CHECK(gp_live_finish(&ls, &v, &s, t) && ls.count == fed, "sem pós-processamento não muda");
    t->use_postprocess = true;
    uint64_t serial = ls.serial;
    CHECK(gp_live_finish(&ls, &v, &s, t) && ls.count <= 120 && ls.count >= 20 && ls.serial != serial &&
              gpt_circle_error(&ls, &v, &s, 400, 300, r, turn) <= 0.75f && gpt_live_matches(&ls, &v, &s, t),
          "soltar: %d de %d pontos, erro %.2f px", ls.count, fed, gpt_circle_error(&ls, &v, &s, 400, 300, r, turn));

    // Smooth on release: the points move with their samples, the ends stay
    gp_live_clear(&ls);
    t->active_smooth = 0.0f;
    t->post_smooth = 0.8f, t->post_smooth_steps = 3, t->simplify_px = 0.0f;
    for (int i = 0; i < 50; i++) in[i] = (GpInputSample){ 100.0f + 6.0f * (float)i, 300.0f + (i & 1 ? 3.0f : -3.0f), -1.0f, 0 };
    gp_live_feed(&ls, &v, &s, t, in, 50);
    GpPoint first = ls.pts[0], mid = ls.pts[25];
    CHECK(gp_live_finish(&ls, &v, &s, t) && ls.count == 50 && memcmp(&first, &ls.pts[0], sizeof first) == 0 &&
              v3_len(v3_sub(mid.co, ls.pts[25].co)) > 1e-4f && fabsf(ls.scr[25].y - 300.0f) < 1.5f &&
              gpt_live_matches(&ls, &v, &s, t),
          "Smooth no soltar: y %g", ls.scr[25].y);
    // points written without samples (nothing to filter) and 2 points stay as they are
    gp_live_clear(&ls);
    gp_live_feed(&ls, &v, &s, t, in, 2);
    t->simplify_px = 50.0f;
    CHECK(gp_live_finish(&ls, &v, &s, t) && ls.count == 2, "menos de 3 pontos");
    gp_live_free(&ls);
    CHECK(!ls.pts && !ls.scr && !ls.cap && !ls.scr_cap, "livre");
    scene_clear(&s);
}

// A Grease Pencil object with a keyframe at frame 1; its drawing
static GpDrawing* gpt_erase_scene(Scene* s, int* o) {
    scene_init_empty(s);
    *o = scene_add_gpencil(s, v3(0, 0, 0));
    scene_update_world(s);
    GpData* g = object_gpencil(s, &s->objects[*o]);
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    return g->layers[0].frames[0].drawing;
}

static float gpt_capsule_px(float x, float y, float x0, float y0, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0, l = dx * dx + dy * dy;
    float u = l > 0.0f ? ((x - x0) * dx + (y - y0) * dy) / l : 0.0f;
    u = u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;
    return hypotf(x - x0 - u * dx, y - y0 - u * dy);
}

// Onda 1: one capsule a frame (gp_erase_sweep) in place of up to 64 circles
static void test_gpencil_sweep(void) {
    printf("grease pencil: borracha em cápsula\n");
    int blocks0 = gp_debug_live_blocks();
    static Scene a, b;
    View3D v;
    gpt_px_view(&v);
    float x0, y0, x1, y1;
    view3d_project(&v, v3(-1.6f, 0, 0.1f), &x0, &y0);
    view3d_project(&v, v3(1.6f, 0, 0.1f), &x1, &y1);
    float r = 30.0f;
    // vertical strokes at some of the 64 circles' centers (there the union of the circles is the capsule), the ends
    // included, and a horizontal one through the whole drag
    static const int at[6] = { 0, 7, 20, 33, 48, 64 };
    int oa = 0, ob = 0;
    GpDrawing *da = gpt_erase_scene(&a, &oa), *db = gpt_erase_scene(&b, &ob);
    for (int k = 0; k < 7; k++) {
        GpPoint p[9];
        for (int i = 0; i < 9; i++) {
            float f = (float)i / 8.0f;
            p[i].co = k < 6 ? v3(-1.6f + 3.2f * (float)at[k] / 64.0f, 0, -0.9f + 2.1f * f) : v3(-2.1f + 4.2f * f, 0, 0.13f);
            p[i].radius = 0.02f + 0.001f * (float)i, p[i].opacity = 0.3f + 0.05f * (float)i;
        }
        gp_drawing_add_stroke(da, p, 9, 0, false);
        gp_drawing_add_stroke(db, p, 9, 0, false);
    }
    CHECK(gp_erase_sweep(&a, oa, &v, 1, x0, y0, x1, y1, r, GP_ERASE_POINT) == 7, "a cápsula corta os 7");
    for (int i = 0; i <= 64; i++)
        gp_erase(&b, ob, &v, 1, x0 + (x1 - x0) * (float)i / 64.0f, y0 + (y1 - y0) * (float)i / 64.0f, r, GP_ERASE_POINT);
    da = object_gpencil(&a, &a.objects[oa])->layers[0].frames[0].drawing;
    db = object_gpencil(&b, &b.objects[ob])->layers[0].frames[0].drawing;
    CHECK(da->stroke_count == db->stroke_count && da->stroke_count == 14, "mesmos traços: %d e %d", da->stroke_count,
          db->stroke_count);
    float worst = 0.0f;
    for (int k = 0; k < 12 && k < da->stroke_count && k < db->stroke_count; k++) { // the vertical ones
        const GpPoint *p = NULL, *q = NULL;
        const GpStroke *sa = gp_drawing_stroke(da, k, &p), *sb = gp_drawing_stroke(db, k, &q);
        CHECK(sa->count == sb->count, "traço %d: %d e %d pontos", k, sa->count, sb->count);
        for (int i = 0; i < sa->count && i < sb->count; i++) {
            worst = fmaxf(worst, v3_len(v3_sub(p[i].co, q[i].co)));
            worst = fmaxf(worst, fabsf(p[i].radius - q[i].radius));
            worst = fmaxf(worst, fabsf(p[i].opacity - q[i].opacity));
        }
    }
    CHECK(worst < 1e-4f, "cápsula x 64 círculos: %g", worst);
    // a still pointer on the same capsule changes nothing (no new revision, no new copy)
    uint64_t rev = da->revision;
    CHECK(gp_erase_sweep(&a, oa, &v, 1, x0, y0, x1, y1, r, GP_ERASE_POINT) == 0 &&
              object_gpencil(&a, &a.objects[oa])->layers[0].frames[0].drawing->revision == rev,
          "passar de novo não muda");
    scene_clear(&a);
    scene_clear(&b);

    // only the block hit is made again
    GpDrawing* d = gpt_erase_scene(&a, &oa);
    for (int k = 0; k < 100; k++) {
        GpPoint p[100];
        for (int i = 0; i < 100; i++) p[i] = (GpPoint){ v3(-2.0f + 0.04f * (float)i, 0, -1.8f + 0.036f * (float)k), 0.005f, 1 };
        gp_drawing_add_stroke(d, p, 100, 0, false);
    }
    GpUndo step;
    CHECK(gp_undo_capture(&step, &a), "passo");
    float cx, cy;
    view3d_project(&v, v3(0, 0, -1.8f + 0.036f * 45.0f), &cx, &cy);
    CHECK(gp_erase_sweep(&a, oa, &v, 1, cx - 20, cy, cx + 20, cy, 2.0f, GP_ERASE_POINT) == 1, "um traço");
    const GpDrawing* now = object_gpencil(&a, &a.objects[oa])->layers[0].frames[0].drawing;
    const GpDrawing* was = step.data[0].layers[0].frames[0].drawing;
    int same = 0;
    for (int j = 0; j < now->block_count && j < was->block_count; j++) same += now->blocks[j] == was->blocks[j] ? 1 : 0;
    CHECK(now->block_count == 5 && same == 4 && now->stroke_count == 101, "um bloco novo: %d iguais de %d", same,
          now->block_count);
    gp_undo_free(&step);
    scene_clear(&a);

    // perspective: a segment going into the depth; the new ends land on the capsule's border
    View3D pv;
    gpt_front_view(&pv);
    pv.ortho = false;
    pv.dist = 6.0f;
    view3d_update(&pv);
    CHECK(view3d_pixel_size(&pv, v3(0, 7, 0)) > 3.0f * view3d_pixel_size(&pv, v3(0, -3, 0)), "vista em perspectiva");
    d = gpt_erase_scene(&a, &oa);
    GpPoint deep[2] = { { { -1.5f, -3.0f, -0.4f }, 0.02f, 1 }, { { 2.5f, 7.0f, 0.9f }, 0.02f, 1 } };
    gp_drawing_add_stroke(d, deep, 2, 0, false);
    float ax, ay, bx, by;
    view3d_project(&pv, deep[0].co, &ax, &ay);
    view3d_project(&pv, deep[1].co, &bx, &by);
    float mx = ax + (bx - ax) * 0.5f, my = ay + (by - ay) * 0.5f;
    CHECK(gp_erase_sweep(&a, oa, &pv, 1, mx, my - 15, mx, my + 15, 20.0f, GP_ERASE_POINT) == 1, "cortar em perspectiva");
    now = object_gpencil(&a, &a.objects[oa])->layers[0].frames[0].drawing;
    CHECK(now->stroke_count == 2, "duas peças: %d", now->stroke_count);
    for (int k = 0; now->stroke_count == 2 && k < 2; k++) {
        GpPoint end = gpt_p(now, k, k ? 0 : 1);
        float ex = 0, ey = 0;
        view3d_project(&pv, end.co, &ex, &ey);
        float dist = gpt_capsule_px(ex, ey, mx, my - 15, mx, my + 15);
        CHECK(fabsf(dist - 20.0f) < 0.5f, "a ponta %d na borda da cápsula: %.2f px (20)", k, dist);
    }
    scene_clear(&a);
    CHECK(gp_debug_live_blocks() == blocks0, "blocos vivos: %d", gp_debug_live_blocks() - blocks0);
}

// A layer with a keyframe at frame 1 holding a straight line of 9 points, x from -2 to 2 (every 0.5) at height z
static void gpt_box_layer(GpData* g, int layer, float z) {
    if (!g->layers[layer].frame_count) gp_layer_frame_insert(&g->layers[layer], 1, GP_KEY_KEYFRAME, NULL);
    GpPoint p[9];
    for (int i = 0; i < 9; i++) p[i] = (GpPoint){ v3(-2.0f + 0.5f * (float)i, 0, z), 0.01f, 1.0f };
    gp_drawing_add_stroke(g->layers[layer].frames[0].drawing, p, 9, 0, false);
}

// The view's box around the world x, z ranges (front view)
static void gpt_box_px(const View3D* v, float x0, float z0, float x1, float z1, float r[4]) {
    view3d_project(v, v3(x0, 0, z0), &r[0], &r[1]);
    view3d_project(v, v3(x1, 0, z1), &r[2], &r[3]);
}

static const GpDrawing* gpt_drawing(const Scene* s, int o, int layer) {
    return object_gpencil_c(s, &s->objects[o])->layers[layer].frames[0].drawing;
}

// "Layer" (z 0), "Cima" (z 0.5, active), a locked one (z -0.5) and a hidden one (z -1)
static GpData* gpt_box_scene(Scene* s, int* o) {
    gpt_erase_scene(s, o);
    GpData* g = object_gpencil(s, &s->objects[*o]);
    gp_layer_add(g, "Cima");
    gp_layer_add(g, "Travada");
    gp_layer_add(g, "Oculta");
    static const float z[4] = { 0.0f, 0.5f, -0.5f, -1.0f };
    for (int l = 0; l < 4; l++) gpt_box_layer(g, l, z[l]);
    g->layers[2].lock = true;
    g->layers[3].hide = true;
    g->layer_active = 1;
    return g;
}

// Onda 4, slice E1: the box eraser and the "Active Layer" option of the three erasers
static void test_gpencil_box_erase(void) {
    printf("grease pencil: borracha de caixa e camadas da borracha\n");
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    static Scene s;
    int o = 0;
    View3D v;
    gpt_px_view(&v);
    float r[4];
    gpt_box_px(&v, -0.6f, 1.5f, 0.6f, -1.5f, r);

    // default: every editable layer (not locked, not hidden), in Box, Point and Stroke
    GpData* g = gpt_box_scene(&s, &o);
    CHECK(scene_gp_tool(&s) && !s.gp_tool->erase_active_only, "padrão: todas as camadas editáveis");
    const GpDrawing *locked = gpt_drawing(&s, o, 2), *hidden = gpt_drawing(&s, o, 3);
    uint64_t rl = locked->revision, rh = hidden->revision;
    CHECK(gp_erase_box(&s, o, &v, 1, r[0], r[1], r[2], r[3], GP_ERASE_POINT) == 2, "caixa: as duas editáveis");
    for (int l = 0; l < 2; l++) {
        const GpDrawing* d = gpt_drawing(&s, o, l);
        CHECK(d->stroke_count == 2 && gpt_s(d, 0)->count == 3 && gpt_s(d, 1)->count == 3 && gpt_p(d, 0, 2).co.x == -1.0f &&
                  gpt_p(d, 1, 0).co.x == 1.0f,
              "camada %d: tira os pontos de dentro, sem ponta nova na borda: %d traços", l, d->stroke_count);
    }
    CHECK(gpt_drawing(&s, o, 2) == locked && locked->revision == rl && locked->stroke_count == 1 &&
              gpt_drawing(&s, o, 3) == hidden && hidden->revision == rh && hidden->stroke_count == 1,
          "travada e oculta ficam");
    scene_clear(&s);

    g = gpt_box_scene(&s, &o);
    scene_gp_tool(&s)->erase_active_only = true;
    const GpDrawing* other = gpt_drawing(&s, o, 0);
    CHECK(gp_erase_box(&s, o, &v, 1, r[2], r[3], r[0], r[1], GP_ERASE_POINT) == 1 && gpt_drawing(&s, o, 0) == other &&
              other->stroke_count == 1 && gpt_drawing(&s, o, 1)->stroke_count == 2,
          "Camada ativa: só ela (cantos em qualquer ordem)");
    g = object_gpencil(&s, &s.objects[o]);
    g->layers[1].lock = true;
    CHECK(gp_erase_box(&s, o, &v, 1, r[0], r[1], r[2], r[3], GP_ERASE_STROKE) == 0, "Camada ativa travada: nada");
    scene_clear(&s);

    // Point and Stroke (the capsule eraser) follow the same rule
    for (int mode = 0; mode < GP_ERASE_MODE_COUNT; mode++)
        for (int only = 0; only < 2; only++) {
            gpt_box_scene(&s, &o);
            scene_gp_tool(&s)->erase_active_only = only != 0;
            float x0, y0, x1, y1;
            view3d_project(&v, v3(0.25f, 0, 1.5f), &x0, &y0);
            view3d_project(&v, v3(0.25f, 0, -1.5f), &x1, &y1);
            int n = gp_erase_sweep(&s, o, &v, 1, x0, y0, x1, y1, 5.0f, mode);
            CHECK(n == (only ? 1 : 2) && gpt_drawing(&s, o, 2)->stroke_count == 1 && gpt_drawing(&s, o, 3)->stroke_count == 1 &&
                      gpt_drawing(&s, o, 0)->stroke_count == (only ? 1 : mode == GP_ERASE_POINT ? 2 : 0),
                  "borracha modo %d, camada ativa %d: %d", mode, only, n);
            scene_clear(&s);
        }

    // Stroke mode takes the touched strokes whole; the borders count; a run of one point stays
    GpDrawing* d = gpt_erase_scene(&s, &o);
    GpPoint line[9];
    for (int i = 0; i < 9; i++) line[i] = (GpPoint){ v3(-2.0f + 0.5f * (float)i, 0, 0), 0.01f, 1.0f };
    gp_drawing_add_stroke(d, line, 9, 0, false);
    for (int i = 0; i < 9; i++) line[i].co.z = 2.0f;
    gp_drawing_add_stroke(d, line, 9, 0, false);
    GpUndo step;
    CHECK(gp_undo_capture(&step, &s), "passo");
    const GpDrawing* was = gpt_drawing(&s, o, 0);
    uint64_t rev = was->revision;
    gpt_box_px(&v, -2.4f, 1.0f, 2.4f, 0.5f, r);
    CHECK(gp_erase_box(&s, o, &v, 1, r[0], r[1], r[2], r[3], GP_ERASE_POINT) == 0 && gpt_drawing(&s, o, 0) == was &&
              was->revision == rev,
          "nada tocado: sem cópia, mesma revision");
    CHECK(gp_erase_box(&s, o, &v, 1, r[0], r[1], r[0], r[3], GP_ERASE_POINT) == 0, "caixa sem área");
    float px, py;
    view3d_project(&v, v3(-1.5f, 0, 0), &px, &py);
    CHECK(gp_erase_box(&s, o, &v, 1, px, py - 10.0f, px + 3.0f, py, GP_ERASE_POINT) == 1, "borda incluída");
    const GpDrawing* now = gpt_drawing(&s, o, 0);
    CHECK(now != was && was->stroke_count == 2 && now->stroke_count == 3 && gpt_s(now, 0)->count == 1 &&
              gpt_s(now, 1)->count == 7 && gpt_s(now, 2)->count == 9 && gpt_p(now, 0, 0).co.x == -2.0f &&
              gpt_p(now, 1, 0).co.x == -1.0f,
          "pedaço de 1 ponto fica; o passo de desfazer não muda");
    gpt_box_px(&v, -2.2f, 0.2f, -1.9f, -0.2f, r);
    CHECK(gp_erase_box(&s, o, &v, 1, r[0], r[1], r[2], r[3], GP_ERASE_POINT) == 1 &&
              gpt_drawing(&s, o, 0)->stroke_count == 2,
          "o ponto sozinho some quando está dentro");
    gpt_box_px(&v, -0.1f, 2.2f, 0.1f, 1.8f, r);
    CHECK(gp_erase_box(&s, o, &v, 1, r[0], r[1], r[2], r[3], GP_ERASE_STROKE) == 1 &&
              gpt_drawing(&s, o, 0)->stroke_count == 1 && gpt_s(gpt_drawing(&s, o, 0), 0)->count == 7,
          "Traço: inteiro");
    gp_undo_free(&step);
    scene_clear(&s);

    // a closed stroke that loses points opens, the run that wraps around the end joined first
    d = gpt_erase_scene(&s, &o);
    GpPoint ring[8];
    for (int i = 0; i < 8; i++) {
        float a = 6.2831853f * (float)i / 8.0f;
        ring[i] = (GpPoint){ v3(cosf(a), 0, sinf(a)), 0.01f + 0.001f * (float)i, 1.0f };
    }
    gp_drawing_add_stroke(d, ring, 8, 0, true);
    gpt_box_px(&v, ring[3].co.x - 0.1f, ring[3].co.z + 0.1f, ring[3].co.x + 0.1f, ring[3].co.z - 0.1f, r);
    CHECK(gp_erase_box(&s, o, &v, 1, r[0], r[1], r[2], r[3], GP_ERASE_POINT) == 1, "fechado");
    now = gpt_drawing(&s, o, 0);
    CHECK(now->stroke_count == 1 && gpt_s(now, 0)->count == 7 && !gpt_s(now, 0)->cyclic, "abre num traço só");
    for (int i = 0; now->stroke_count == 1 && i < gpt_s(now, 0)->count; i++)
        CHECK(gpt_p(now, 0, i).radius == ring[(4 + i) % 8].radius, "ordem da volta, ponto %d", i);
    scene_clear(&s);
    d = gpt_erase_scene(&s, &o);
    gp_drawing_add_stroke(d, ring, 8, 0, true);
    gpt_box_px(&v, -1.2f, 0.1f, 1.2f, -0.1f, r); // takes points 0 and 4
    CHECK(gp_erase_box(&s, o, &v, 1, r[0], r[1], r[2], r[3], GP_ERASE_POINT) == 1, "fechado em dois");
    now = gpt_drawing(&s, o, 0);
    CHECK(now->stroke_count == 2 && gpt_s(now, 0)->count == 3 && gpt_s(now, 1)->count == 3 &&
              gpt_p(now, 0, 0).radius == ring[1].radius && gpt_p(now, 1, 0).radius == ring[5].radius,
          "duas peças: %d", now->stroke_count);
    scene_clear(&s);

    // cost: 10 thousand strokes of 100 points
    d = gpt_erase_scene(&s, &o);
    for (int k = 0; k < 10000; k++) {
        GpPoint p[100];
        float x = -3.0f + 6.0f * (float)(k % 100) / 100.0f, z = -2.3f + 4.6f * (float)(k / 100) / 100.0f;
        for (int i = 0; i < 100; i++) p[i] = (GpPoint){ v3(x + 0.0004f * (float)i, 0, z), 0.002f, 1.0f };
        gp_drawing_add_stroke(d, p, 100, 0, false);
    }
    double few_ms = 1e9, none_ms = 1e9, all_ms = 1e9;
    for (int run = 0; run < 3; run++) {
        gpt_box_px(&v, 3.5f, 2.4f, 3.9f, -2.4f, r);
        double t0 = tl_time_seconds();
        int n = gp_erase_box(&s, o, &v, 1, r[0], r[1], r[2], r[3], GP_ERASE_POINT);
        double ms = (tl_time_seconds() - t0) * 1e3;
        none_ms = ms < none_ms ? ms : none_ms;
        CHECK(n == 0, "caixa em nada: %d", n);
        GpData copy; // the undo step: the drawing is shared when the box comes
        gp_data_copy(&copy, object_gpencil(&s, &s.objects[o]));
        gpt_box_px(&v, -3.01f, -2.31f, -2.99f, -2.3f + 0.046f * 4.5f, r); // 5 strokes of column 0
        t0 = tl_time_seconds();
        n = gp_erase_box(&s, o, &v, 1, r[0], r[1], r[2], r[3], GP_ERASE_POINT);
        ms = (tl_time_seconds() - t0) * 1e3;
        few_ms = ms < few_ms ? ms : few_ms;
        CHECK(n == 5, "caixa em 5 traços: %d", n);
        gpt_box_px(&v, -3.9f, 2.45f, 3.9f, -2.45f, r);
        int before = gpt_drawing(&s, o, 0)->stroke_count;
        t0 = tl_time_seconds();
        n = gp_erase_box(&s, o, &v, 1, r[0], r[1], r[2], r[3], GP_ERASE_STROKE);
        ms = (tl_time_seconds() - t0) * 1e3;
        all_ms = ms < all_ms ? ms : all_ms;
        CHECK(n == before && !gpt_drawing(&s, o, 0)->stroke_count, "todos: %d de %d", n, before);
        GpData* back = object_gpencil(&s, &s.objects[o]); // undo, by hand
        gp_drawing_retain(copy.layers[0].frames[0].drawing);
        gp_drawing_release(back->layers[0].frames[0].drawing);
        back->layers[0].frames[0].drawing = copy.layers[0].frames[0].drawing;
        gp_data_free(&copy);
    }
    printf("  caixa em 10 mil x 100: nada %.3f ms, 5 traços %.3f ms, todos (Traço) %.2f ms\n", none_ms, few_ms, all_ms);
    CHECK(none_ms <= 0.5 && few_ms <= 2.0 && all_ms <= 30.0, "metas da caixa: %.3f %.3f %.2f ms", none_ms, few_ms, all_ms);
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "sem vazamento: %d desenhos, %d blocos",
          gp_debug_live_drawings() - live0, gp_debug_live_blocks() - blocks0);
}

// gp_pick_px with the boxes gives the distance of the plain walk over every segment
static float gpt_pick_plain(const Scene* s, const Object* o, const View3D* v, float mx, float my, float max_px) {
    const GpData* g = object_gpencil_c(s, o);
    mat4 m = object_matrix(o);
    float scale = 0.0f, best = 1e30f;
    for (int c = 0; c < 3; c++) scale += v3_len(v3(m.m[c * 4], m.m[c * 4 + 1], m.m[c * 4 + 2])) / 3.0f;
    const GpDrawing* d = g->layers[0].frames[0].drawing;
    for (int k = 0; k < d->stroke_count; k++) {
        const GpPoint* p = NULL;
        const GpStroke* st = gp_drawing_stroke(d, k, &p);
        for (int i = 0; i + 1 < st->count; i++) {
            vec3 wa = mat4_mul_point(m, p[i].co), wb = mat4_mul_point(m, p[i + 1].co);
            float ax, ay, bx, by;
            if (!view3d_project(v, wa, &ax, &ay) || !view3d_project(v, wb, &bx, &by)) continue;
            float dx = bx - ax, dy = by - ay, l = dx * dx + dy * dy;
            float t = l > 1e-12f ? ((mx - ax) * dx + (my - ay) * dy) / l : 0.0f;
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            float dist = hypotf(ax + dx * t - mx, ay + dy * t - my);
            dist -= (p[i].radius + (p[i + 1].radius - p[i].radius) * t) * scale /
                    view3d_pixel_size(v, v3_add(wa, v3_scale(v3_sub(wb, wa), t)));
            dist = dist < 0 ? 0 : dist;
            best = dist < best ? dist : best;
        }
    }
    return best <= max_px ? best : -1.0f;
}

static void test_gpencil_pick_boxes(void) {
    static Scene s;
    int o = 0;
    GpDrawing* d = gpt_erase_scene(&s, &o);
    uint32_t rng = 0x2545F491u;
    for (int k = 0; k < 150; k++) {
        float c[8];
        for (int i = 0; i < 8; i++) {
            rng ^= rng << 13, rng ^= rng >> 17, rng ^= rng << 5;
            c[i] = (float)(rng >> 8) * (1.0f / 16777216.0f);
        }
        GpPoint p[20];
        for (int i = 0; i < 20; i++)
            p[i] = (GpPoint){ v3(-2.5f + 5.0f * c[0] + 0.02f * (float)i, -2.0f + 4.0f * c[1],
                                 -1.8f + 3.6f * c[2] + 0.1f * sinf((float)i * c[3])),
                              0.005f + 0.1f * c[4], 1.0f };
        gp_drawing_add_stroke(d, p, 20, 0, false);
    }
    int wrong = 0, hits = 0, total = 0;
    for (int view = 0; view < 4; view++) {
        View3D v;
        gpt_front_view(&v);
        v.ortho = (view & 1) != 0;
        v.dist = 6.0f;
        view3d_update(&v);
        s.objects[o].scale = view < 2 ? v3(1.3f, 1.3f, 1.3f) : v3(1.5f, 0.4f, 0.8f); // uneven: no box rejects
        s.objects[o].rot = v3(0.2f, 0.4f, 0.1f);
        scene_update_world(&s);
        for (int i = 0; i < 200; i++, total++) {
            rng ^= rng << 13, rng ^= rng >> 17, rng ^= rng << 5;
            float mx = (float)(rng % 800u), my = (float)((rng >> 12) % 600u);
            float want = gpt_pick_plain(&s, &s.objects[o], &v, mx, my, 8.0f);
            float got = gp_pick_px(&s, &s.objects[o], &v, 1, mx, my, 8.0f);
            hits += want >= 0.0f ? 1 : 0;
            if ((want < 0.0f) != (got < 0.0f) || fabsf(want - got) > 0.02f) wrong++;
        }
    }
    CHECK(!wrong && hits > 50 && hits < total, "clique com caixas = sem caixas: %d diferem (%d acertos)", wrong, hits);
    vec3 lo, hi;
    const GpData* g = object_gpencil_c(&s, &s.objects[o]);
    vec3 a = v3(1e30f, 1e30f, 1e30f), z = v3(-1e30f, -1e30f, -1e30f);
    for (int k = 0; k < g->layers[0].frames[0].drawing->stroke_count; k++) {
        const GpPoint* p = NULL;
        const GpStroke* st = gp_drawing_stroke(g->layers[0].frames[0].drawing, k, &p);
        for (int i = 0; i < st->count; i++) {
            vec3 rr = v3(p[i].radius, p[i].radius, p[i].radius);
            a = v3_min(a, v3_sub(p[i].co, rr)), z = v3_max(z, v3_add(p[i].co, rr));
        }
    }
    CHECK(gp_data_bounds(g, 1, &lo, &hi) && v3_len(v3_sub(lo, a)) < 1e-6f && v3_len(v3_sub(hi, z)) < 1e-6f,
          "caixa do objeto pelos blocos");
    scene_clear(&s);
}

// Values read from Blender 4.5.2 LTS (--background --factory-startup): bpy.ops.object.grease_pencil_add(type='EMPTY'),
// the brushes of datafiles/assets/brushes/essentials_brushes-gp_draw.blend ("Pencil", "Eraser Hard") and the tool
// settings of the 2D Animation template.
static void test_gpencil_defaults(void) {
    printf("grease pencil: padrões do Blender\n");
    static Scene s;
    scene_init_empty(&s);
    int o = scene_add_gpencil(&s, v3(0, 0, 0));
    const GpData* g = object_gpencil(&s, &s.objects[o]);
    CHECK(strcmp(s.objects[o].name, "GPencil") == 0 && g->layer_count == 1 && strcmp(g->layers[0].name, "Layer") == 0 &&
              g->layers[0].opacity == 1.0f && g->layers[0].use_onion && !g->layers[0].hide && !g->layers[0].lock &&
              g->layers[0].tint[3] == 0.0f && !g->layers[0].frame_count,
          "objeto e camada de Add > Grease Pencil > Blank");
    const Material* m = &s.materials[object_material(&s.objects[o], 0)];
    CHECK(strcmp(m->name, "Black") == 0 && m->gp.show_stroke && !m->gp.show_fill && m->gp.stroke_mode == GP_STROKE_LINE &&
              m->gp.stroke_rgba[0] == 0 && m->gp.stroke_rgba[3] == 1,
          "material Black");
    CHECK(g->depth_order == GP_DEPTH_2D && g->onion.mode == GP_ONION_KEYFRAMES && g->onion.before == 1 && g->onion.after == 1 &&
              g->onion.opacity == 0.5f && g->onion.use_fade && g->onion.use_colors && g->onion.key_filter == 31 &&
              fabsf(g->onion.color_before[0] - 0.145098f) < 1e-5f && fabsf(g->onion.color_before[1] - 0.419608f) < 1e-5f &&
              fabsf(g->onion.color_before[2] - 0.137255f) < 1e-5f && fabsf(g->onion.color_after[0] - 0.125490f) < 1e-5f &&
              fabsf(g->onion.color_after[1] - 0.082353f) < 1e-5f && fabsf(g->onion.color_after[2] - 0.529412f) < 1e-5f,
          "onion e 2D Layers");
    GpToolSettings t;
    gp_tool_settings_default(&t);
    CHECK(t.tool == GP_TOOL_DRAW && t.radius_px == 20.0f && fabsf(t.strength - 0.6f) < 1e-6f && t.pressure_radius &&
              t.pressure_strength,
          "pincel Pencil: 20 px, 0,6, pressão no raio e na força");
    CHECK(t.erase_radius_px == 30.0f && t.erase_mode == GP_ERASE_POINT, "borracha 30 px (Ponto = a Hard do Blender)");
    CHECK(t.fill.precision == 1.0f && t.fill.dilate_px == 1 && t.fill.thickness_px == 5.0f && t.fill.gap_px == 0.0f &&
              t.fill.gap_mode == GP_FILL_EXTEND && !t.fill.collide && !t.fill.show_aids &&
              t.fill.layers == GP_FILL_LAYERS_VISIBLE && t.fill.simplify == 1,
          "balde (pincel Fill do 4.5.2): Precisão 1, Dilatar 1, Espessura 5, Camadas Visíveis, Simplificar 1");
    CHECK(!t.erase_active_only, "borracha: Active Layer desligado (todas as camadas editáveis)");
    // Onda 2 (slice B0): Stabilize Stroke, Active Smoothing and Post-Processing of the same brush
    CHECK(!t.use_stabilizer && t.stabilizer_radius_px == 40.0f && fabsf(t.stabilizer_factor - 0.9f) < 1e-6f &&
              fabsf(t.active_smooth - 0.35f) < 1e-6f,
          "Stabilize Stroke desligado (40 px, 0,9), Active Smoothing 0,35: %d %g %g %g", t.use_stabilizer,
          t.stabilizer_radius_px, t.stabilizer_factor, t.active_smooth);
    CHECK(t.use_postprocess && t.post_smooth == 0.0f && t.post_smooth_steps == 1 && fabsf(t.simplify_px - 0.4f) < 1e-6f,
          "Post-Processing ligado: Smooth 0, Iterations 1, Simplify 0,4 px: %d %g %d %g", t.use_postprocess, t.post_smooth,
          t.post_smooth_steps, t.simplify_px);
    CHECK(t.placement == GP_PLACE_ORIGIN && t.plane == GP_PLANE_FRONT && !t.additive,
          "Origem, Frente (X-Z, o do modelo 2D Animation), sem aditivo");
    View3D v;
    view3d_init(&v);
    CHECK(v.show_gp_onion, "overlay de onion ligado (como no modelo 2D Animation)");
    // Draw Mode's keys (Blender 4.5.2's blender_default.py; Draw has none: B is Blender's Box Erase; gpencil-uso checks
    // each chord), and the conflicts
    Keymap km;
    keymap_default(&km);
    int slot = 0;
    static const int keys[3] = { KM_GP_ERASE, KM_GP_RADIUS, KM_GP_BLANK_FRAME };
    CHECK(!km.chord[KM_GP_DRAW][0].key && !km.chord[KM_GP_DRAW][1].key, "B não desenha");
    CHECK(km.chord[KM_GP_BOX_ERASE][0].key && keymap_action_context(KM_GP_BOX_ERASE) == KMC_GPENCIL &&
              keymap_conflict(&km, KM_GP_BOX_ERASE, 0, &slot) < 0,
          "B é a borracha de caixa");
    for (int i = 0; i < 3; i++)
        CHECK(keymap_action_context((KmAction)keys[i]) == KMC_GPENCIL && km.chord[keys[i]][0].key &&
                  keymap_conflict(&km, (KmAction)keys[i], 0, &slot) < 0,
              "atalho %d sem conflito", i);
    scene_clear(&s);
}

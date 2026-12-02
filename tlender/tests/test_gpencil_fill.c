// Grease Pencil Fill tool (gpencil_fill.h, Onda 4 slices F1 and F2): the grid stages (capsules, gap closure, flood,
// dilate, outline), the whole tool on a scene and the visual aids. Included by test_gpencil.c (mode gpencil-balde).
#include "gpencil_fill.h"
#include "platform.h"

// A stroke of n world points on the active layer at frame 1, radius in world units
static void gpf_stroke(Scene* s, int o, const vec3* p, int n, float radius, bool cyclic, int mat) {
    GpData* g = object_gpencil(s, &s->objects[o]);
    int at = gp_frame_for_drawing(g, 1, false, false, NULL);
    GpDrawing* d = at >= 0 ? gp_frame_drawing_mutable(&g->layers[g->layer_active].frames[at]) : NULL;
    GpPoint q[256];
    mat4 inv;
    if (!d || n > 256 || !mat4_inverse(object_matrix(&s->objects[o]), &inv)) return;
    for (int i = 0; i < n; i++) q[i] = (GpPoint){ mat4_mul_point(inv, p[i]), radius, 1.0f };
    gp_drawing_add_stroke(d, q, n, mat, cyclic);
}

// The square of half side h around the origin on the front plane, as `sides` open strokes (4: closed by its strokes)
static void gpf_square(Scene* s, int o, float h, int sides) {
    vec3 c[5] = { v3(-h, 0, -h), v3(h, 0, -h), v3(h, 0, h), v3(-h, 0, h), v3(-h, 0, -h) };
    for (int i = 0; i < sides; i++) gpf_stroke(s, o, &c[i], 2, 0.02f, false, 0);
}

static void gpf_circle(Scene* s, int o, float cx, float cz, float r, int n) {
    vec3 p[256];
    for (int i = 0; i < n; i++) {
        float a = 6.2831853f * (float)i / (float)n;
        p[i] = v3(cx + r * cosf(a), 0, cz + r * sinf(a));
    }
    gpf_stroke(s, o, p, n, 0.02f, true, 0);
}

// An object at the origin; the view is gpt_px_view's (800 x 600 orthographic front)
static int gpf_scene(Scene* s, View3D* v) {
    scene_init_empty(s);
    int o = scene_add_gpencil(s, v3(0, 0, 0));
    scene_update_world(s);
    s->frame_current = 1;
    gpt_px_view(v);
    return o;
}

// UI px of `meters` on the front plane
static float gpf_px(const View3D* v, float meters) { return meters / view3d_pixel_size(v, v3(0, 0, 0)); }

static GpData* gpf_data(Scene* s, int o) { return object_gpencil(s, &s->objects[o]); }

// The strokes of every key of every layer
static int gpf_count(Scene* s, int o) {
    GpData* g = gpf_data(s, o);
    int n = 0;
    for (int i = 0; i < g->layer_count; i++)
        for (int f = 0; f < g->layers[i].frame_count; f++) n += g->layers[i].frames[f].drawing->stroke_count;
    return n;
}

// The screen area (UI px) of stroke k of the active layer's drawing at frame 1
static float gpf_area(Scene* s, int o, const View3D* v, int k) {
    GpData* g = gpf_data(s, o);
    GpLayer* l = &g->layers[g->layer_active];
    int at = gp_layer_frame_at(l, 1);
    const GpPoint* p = NULL;
    const GpStroke* st = at >= 0 ? gp_drawing_stroke(l->frames[at].drawing, k, &p) : NULL;
    if (!st) return 0.0f;
    mat4 m = object_matrix(&s->objects[o]);
    float sum = 0.0f, px = 0, py = 0, x = 0, y = 0;
    view3d_project(v, mat4_mul_point(m, p[st->count - 1].co), &px, &py);
    for (int i = 0; i < st->count; i++) {
        view3d_project(v, mat4_mul_point(m, p[i].co), &x, &y);
        sum += px * y - x * py;
        px = x, py = y;
    }
    return fabsf(sum) * 0.5f;
}

static void test_gpencil_fill_grid(void) {
    printf("grease pencil: balde (grade)\n");
    GpFillGrid g;
    memset(&g, 0, sizeof g);
    CHECK(gp_fill_grid_init(&g, 10, 20, 1920, 1080, 1.0f) && g.w == 1920 && g.h == 1080 && g.scale == 1.0f && g.ox == 10 &&
              g.oy == 20,
          "grade do tamanho da vista: %d x %d", g.w, g.h);
    gp_fill_grid_free(&g);
    CHECK(!g.cell && !g.w, "free zera");
    bool ok = gp_fill_grid_init(&g, 0, 0, 1920, 1080, 8.0f);
    CHECK(ok && (int64_t)g.w * g.h <= GP_FILL_MAX_PIXELS && g.scale < 8.0f && g.scale > 2.5f && g.w >= (int)(1920 * g.scale) &&
              g.h >= (int)(1080 * g.scale),
          "teto: a escala desce, a vista não é cortada: %d x %d, %g", g.w, g.h, g.scale);
    gp_fill_grid_free(&g);
    gp_fill_grid_free(NULL);

    // a wobbly loop of short, thinnest segments never leaks (vertices on pixel corners too)
    int leaks = 0;
    for (int round = 0; round < 40 && gp_fill_grid_init(&g, 0, 0, 128, 128, 1.0f); round++) {
        float px = 0, py = 0, fx = 0, fy = 0;
        int steps = 120 + round * 11;
        for (int i = 0; i <= steps; i++) {
            float a = 6.2831853f * (float)(i % steps) / (float)steps;
            float r = 40.0f + 6.0f * sinf(a * (float)(3 + round % 9)) + 0.13f * (float)round;
            float x = 64.0f + r * cosf(a), y = 64.0f + r * sinf(a);
            if (round % 2) x = floorf(x), y = floorf(y);
            if (i) gp_fill_grid_capsule(&g, px, py, x, y, 0.5f, GP_FILL_LINE);
            else fx = x, fy = y;
            px = x, py = y;
        }
        gp_fill_grid_capsule(&g, px, py, fx, fy, 0.5f, GP_FILL_LINE);
        int n = 0;
        leaks += gp_fill_flood(&g, 64, 64, 0, &n) != GP_FILLR_OK;
        gp_fill_grid_free(&g);
    }
    CHECK(leaks == 0, "contorno fino não vaza: %d de 40", leaks);

    // a 20 x 10 hole between thick walls: flood, dilate, contract, outline
    CHECK(gp_fill_grid_init(&g, 0, 0, 64, 48, 1.0f), "grade");
    for (int y = 0; y < g.h; y++)
        for (int x = 0; x < g.w; x++) {
            bool wall = x >= 5 && x < 35 && y >= 5 && y < 25 && !(x >= 10 && x < 30 && y >= 10 && y < 20);
            g.cell[y * g.w + x] = wall ? GP_FILL_LINE : 0;
        }
    int n = 0;
    CHECK(gp_fill_flood(&g, 7, 7, 0, &n) == GP_FILLR_ON_LINE, "na linha");
    CHECK(gp_fill_flood(&g, 1, 1, 0, &n) == GP_FILLR_OPEN, "chega à borda: aberta");
    CHECK(gp_fill_flood(&g, -3, 12, 0, &n) == GP_FILLR_OPEN, "fora da grade: aberta");
    for (int i = 0; i < g.w * g.h; i++) g.cell[i] &= GP_FILL_LINE;
    int r = gp_fill_flood(&g, 15, 15, 0, &n);
    CHECK(r == GP_FILLR_OK && n == 200, "área 20 x 10: %d %d", r, n);
    float* ring = NULL;
    int rn = 0;
    bool made = gp_fill_outline(&g, 0.0f, &ring, &rn);
    CHECK(made && rn == 2 * (19 + 9), "todos os pixels da borda: %d", rn);
    CHECK(made && ring[0] == 10.5f && ring[1] == 10.5f && ring[2] == 10.5f && ring[3] == 11.5f,
          "começa no primeiro pixel e desce (anti-horário na tela)");
    free(ring);
    made = gp_fill_outline(&g, 0.5f, &ring, &rn);
    CHECK(made && rn >= 4 && rn <= 6, "simplificado: os cantos: %d", rn);
    free(ring);
    for (int i = 0; i < g.w * g.h; i++) g.cell[i] &= GP_FILL_LINE;
    r = gp_fill_flood(&g, 15, 15, 2, &n);
    CHECK(r == GP_FILLR_OK && n == 24 * 14, "dilata 2 (quadrado): %d", n);
    for (int i = 0; i < g.w * g.h; i++) g.cell[i] &= GP_FILL_LINE;
    r = gp_fill_flood(&g, 15, 15, -2, &n);
    CHECK(r == GP_FILLR_OK && n == 16 * 6, "contrai 2: %d", n);
    for (int i = 0; i < g.w * g.h; i++) g.cell[i] &= GP_FILL_LINE;
    CHECK(gp_fill_flood(&g, 15, 15, -5, &n) == GP_FILLR_TOO_SMALL, "contrair até sumir: pequena demais");
    for (int i = 0; i < g.w * g.h; i++) g.cell[i] &= GP_FILL_LINE;
    r = gp_fill_flood(&g, 15, 15, 40, &n);
    CHECK(r == GP_FILLR_OK && n == g.w * g.h, "dilatar nunca passa da grade: %d", n);
    gp_fill_grid_free(&g);
}

static void test_gpencil_fill_tool(void) {
    printf("grease pencil: balde (cena)\n");
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    static Scene s, s2;
    View3D v;
    int o = gpf_scene(&s, &v);
    gpf_square(&s, o, 1.0f, 4);
    GpToolSettings* t = scene_gp_tool(&s);
    int stroke = -1, why = -1;
    GpFillStats st;
    int r = gp_fill_at(&s, o, &v, 1, 400, 300, t, false, false, &stroke, &why, &st);
    CHECK(r == GP_FILLR_OK && stroke == 4 && why == GP_OK && gpf_count(&s, o) == 5, "um traço novo: %d %d %d", r, stroke,
          gpf_count(&s, o));
    const GpDrawing* d = gpf_data(&s, o)->layers[0].frames[0].drawing;
    const GpPoint* p = NULL;
    const GpStroke* k = gp_drawing_stroke(d, 4, &p);
    CHECK(k && k->cyclic && k->mat == s.objects[o].active_slot && k->cap_start == GP_CAP_ROUND && k->fill_opacity == 1.0f,
          "fechado, no material ativo");
    // inner + dilate, pixel centers
    float side = gpf_px(&v, 2.0f - 2.0f * 0.02f) + 2.0f - 1.0f, area = gpf_area(&s, o, &v, 4);
    CHECK(fabsf(area - side * side) < 0.02f * side * side, "área a 2%%: %g (%g)", area, side * side);
    float off = 0.0f, want = 5.0f * view3d_pixel_size(&v, v3(0, 0, 0));
    bool same = true;
    for (int i = 0; k && i < k->count; i++) {
        off = fmaxf(off, fabsf(p[i].co.y));
        same = same && fabsf(p[i].radius - want) < 1e-5f && p[i].opacity == 1.0f;
    }
    CHECK(off < 1e-4f, "no plano de desenho: %g", off);
    CHECK(same, "raio da Espessura (5 px), opacidade 1");
    CHECK(k && k->count >= 4 && k->count < 40, "simplificado: %d pontos", k ? k->count : 0);
    CHECK(st.grid_w == 800 && st.grid_h == 600 && st.scale == 1.0f && st.strokes == 4 && st.points == 8 && st.gaps == 0 &&
              st.points_out == (k ? k->count : 0) && st.area_px > (int)(0.97f * side * side) && st.ring_px > (int)(3.5f * side),
          "estatísticas: %d x %d, %d traços, %d pontos", st.grid_w, st.grid_h, st.strokes, st.points);
    const uint32_t* tris = NULL;
    int local = 0, b = gp_drawing_block_of(d, 4, &local);
    CHECK(b >= 0 && k && gp_block_fill(d->blocks[b], local, &tris) == k->count - 2, "o preenchimento triangula");

    // the same scene and click: the same points, bit for bit
    View3D v2;
    int o2 = gpf_scene(&s2, &v2);
    gpf_square(&s2, o2, 1.0f, 4);
    int r2 = gp_fill_at(&s2, o2, &v2, 1, 400, 300, scene_gp_tool(&s2), false, false, NULL, NULL, NULL);
    const GpPoint* q = NULL;
    const GpStroke* k2 = gp_drawing_stroke(gpf_data(&s2, o2)->layers[0].frames[0].drawing, 4, &q);
    CHECK(r2 == GP_FILLR_OK && k && k2 && k2->count == k->count && !memcmp(p, q, sizeof *p * (size_t)k->count),
          "determinístico");

    // Precision, Dilate, Simplify
    t->fill.precision = 2.0f;
    t->fill.dilate_px = 2;
    r = gp_fill_at(&s2, o2, &v2, 1, 400, 300, t, false, false, &stroke, NULL, &st);
    // (the first fill's material shows the stroke, so its line is a boundary too: the area is the inside of it)
    CHECK(r == GP_FILLR_OK && st.grid_w == 1600 && st.grid_h == 1200 && st.strokes == 5 && st.area_px > 4 * 40000,
          "Precisão 2: grade dobrada: %d %d %d", r, st.grid_w, st.area_px);
    t->fill.precision = 1.0f;
    t->fill.dilate_px = 1;
    scene_clear(&s2);

    // the refusals change nothing
    int before = gpf_count(&s, o);
    uint64_t rev = gpf_data(&s, o)->layers[0].frames[0].drawing->revision;
    r = gp_fill_at(&s, o, &v, 1, 400 + gpf_px(&v, 1.0f), 300, t, false, false, &stroke, NULL, NULL);
    CHECK(r == GP_FILLR_ON_LINE && stroke == -1, "na linha: %d", r);
    CHECK(gp_fill_at(&s, o, &v, 1, 20, 20, t, false, false, NULL, NULL, NULL) == GP_FILLR_OPEN, "fora do contorno: aberta");
    t->plane = GP_PLANE_TOP; // seen edge on from the front
    CHECK(gp_fill_at(&s, o, &v, 1, 420, 330, t, false, false, NULL, NULL, NULL) == GP_FILLR_OFF_PLANE, "plano de lado");
    t->plane = GP_PLANE_FRONT;
    gpf_data(&s, o)->layers[0].lock = true;
    r = gp_fill_at(&s, o, &v, 1, 400, 300, t, false, false, NULL, &why, NULL);
    CHECK(r == GP_FILLR_REFUSED && why == GP_REFUSE_LOCKED, "camada travada recusa: %d %d", r, why);
    gpf_data(&s, o)->layers[0].lock = false;
    gpf_data(&s, o)->layers[0].hide = true;
    r = gp_fill_at(&s, o, &v, 1, 400, 300, t, false, false, NULL, &why, NULL);
    CHECK(r == GP_FILLR_REFUSED && why == GP_REFUSE_HIDDEN, "camada oculta recusa");
    gpf_data(&s, o)->layers[0].hide = false;
    CHECK(gp_fill_at(&s, 99, &v, 1, 400, 300, t, false, false, NULL, &why, NULL) == GP_FILLR_REFUSED &&
              why == GP_REFUSE_NO_LAYER,
          "objeto inválido");
    CHECK(gpf_count(&s, o) == before && gpf_data(&s, o)->layers[0].frames[0].drawing->revision == rev,
          "recusas não mudam nada");
    for (int i = GP_FILLR_ON_LINE; i <= GP_FILLR_MEMORY; i++) CHECK(gp_fill_result_msgid(i)[0], "mensagem %d", i);
    CHECK(!gp_fill_result_msgid(GP_FILLR_OK)[0], "sem mensagem no OK");
    scene_clear(&s);

    // an open outline
    o = gpf_scene(&s, &v);
    gpf_square(&s, o, 1.0f, 3);
    t = scene_gp_tool(&s);
    CHECK(gp_fill_at(&s, o, &v, 1, 400, 300, t, false, false, NULL, NULL, &st) == GP_FILLR_OPEN && st.strokes == 3 &&
              gpf_count(&s, o) == 3,
          "contorno aberto");
    scene_clear(&s);

    // a closed stroke, with an island inside (covered: no holes) and a fill-only material (never a boundary)
    o = gpf_scene(&s, &v);
    gpf_circle(&s, o, 0, 0, 1.5f, 96);
    gpf_circle(&s, o, 0, 0, 0.3f, 48);
    t = scene_gp_tool(&s);
    CHECK(!gp_fill_material_fills(&s, o), "Black não preenche");
    int fill_mat = gpx_new_material(&s, o, GPX_MAT_FILL);
    CHECK(fill_mat >= 0 && gp_fill_material_fills(&s, o), "o material de preenchimento preenche");
    s.materials[fill_mat].gp.fill_rgba[3] = 0.0f;
    CHECK(!gp_fill_material_fills(&s, o), "com alfa 0 não preenche");
    s.materials[fill_mat].gp.fill_rgba[3] = 1.0f;
    r = gp_fill_at(&s, o, &v, 1, 400 + 90, 300, t, false, false, &stroke, NULL, &st);
    area = gpf_area(&s, o, &v, stroke);
    float rad = gpf_px(&v, 1.5f - 0.02f) + 1.0f - 0.5f, disc = 3.14159265f * rad * rad;
    CHECK(r == GP_FILLR_OK && fabsf(area - disc) < 0.02f * disc, "ilha coberta, sem buracos: %g (%g)", area, disc);
    CHECK(gp_drawing_stroke(gpf_data(&s, o)->layers[0].frames[0].drawing, stroke, NULL)->mat == s.objects[o].active_slot,
          "no material de preenchimento");
    r = gp_fill_at(&s, o, &v, 1, 400 + 90, 300, t, false, false, &stroke, NULL, &st);
    CHECK(r == GP_FILLR_OK && st.strokes == 2, "o preenchimento (sem linha) não é contorno: %d", st.strokes);
    int fine = gp_drawing_stroke(gpf_data(&s, o)->layers[0].frames[0].drawing, stroke, NULL)->count;
    t->fill.simplify = 0;
    gp_fill_at(&s, o, &v, 1, 400 + 90, 300, t, false, false, &stroke, NULL, &st);
    CHECK(st.points_out == st.ring_px && st.points_out > fine * 3, "Simplificar 0 guarda a borda toda: %d %d", st.points_out,
          fine);
    s.materials[object_material(&s.objects[o], 0)].gp.show_stroke = false; // slot 0 drew the outlines
    CHECK(gp_fill_at(&s, o, &v, 1, 400 + 90, 300, t, false, false, NULL, NULL, &st) == GP_FILLR_OPEN && st.strokes == 0,
          "material sem traço não é contorno");
    scene_clear(&s);

    // the Layers option: the outline on the bottom layer, the fill on the active one above, an empty one on top
    o = gpf_scene(&s, &v);
    gpf_square(&s, o, 1.0f, 4);
    t = scene_gp_tool(&s);
    GpData* g = gpf_data(&s, o);
    strcpy(g->layers[0].name, "Lines");
    CHECK(gp_fill_layer_below(g) < 0, "sem camada Fills");
    int top = gp_layer_add(g, "Meio");
    int upper = gp_layer_add(g, "Cima");
    CHECK(top == 1 && upper == 2, "camadas");
    g->layer_active = 1;
    static const struct { int mode, strokes; } modes[GP_FILL_LAYERS_COUNT] = {
        { GP_FILL_LAYERS_VISIBLE, 4 }, { GP_FILL_LAYERS_ACTIVE, 0 }, { GP_FILL_LAYERS_ABOVE, 0 },
        { GP_FILL_LAYERS_BELOW, 4 }, { GP_FILL_LAYERS_ALL_ABOVE, 0 }, { GP_FILL_LAYERS_ALL_BELOW, 4 },
    };
    for (int i = 0; i < GP_FILL_LAYERS_COUNT; i++) {
        t->fill.layers = (uint8_t)modes[i].mode;
        GpFillGrid grid;
        memset(&grid, 0, sizeof grid);
        gp_fill_grid_init(&grid, v.x, v.y, v.w, v.h, 1.0f);
        int got = gp_fill_raster(&grid, &s, o, &v, 1, &t->fill, NULL, NULL);
        gp_fill_grid_free(&grid);
        CHECK(got == modes[i].strokes, "Camadas %d: %d traços", i, got);
    }
    // two layers away: "below" is only the next one, "all below" every one
    g->layer_active = 2;
    t->fill.layers = GP_FILL_LAYERS_BELOW;
    CHECK(gp_fill_at(&s, o, &v, 1, 400, 300, t, false, false, NULL, NULL, &st) == GP_FILLR_OPEN && st.strokes == 0,
          "Camada abaixo: só a vizinha");
    t->fill.layers = GP_FILL_LAYERS_ALL_BELOW;
    CHECK(gp_fill_at(&s, o, &v, 1, 400, 300, t, false, false, NULL, NULL, NULL) == GP_FILLR_OK, "Todas abaixo");
    t->fill.layers = GP_FILL_LAYERS_VISIBLE;
    gp_layer_frame_remove(&g->layers[2], 0); // (the fill made above shows its line: it would be a boundary)
    g->layers[0].hide = true;
    CHECK(gp_fill_at(&s, o, &v, 1, 400, 300, t, false, false, NULL, NULL, &st) == GP_FILLR_OPEN && st.strokes == 0,
          "camada oculta nunca é contorno");
    g->layers[0].hide = false;
    strcpy(g->layers[0].name, "Fills");
    g->layer_active = 1;
    CHECK(gp_fill_layer_below(g) == 0, "a camada Fills abaixo da ativa");
    g->layer_active = 0;
    CHECK(gp_fill_layer_below(g) < 0, "já na Fills");

    // Auto Keying: off, the shown key takes the fill; on, a new key (blank, or the copy with Additive Drawing)
    g->layer_active = 0;
    s.frame_current = 5;
    r = gp_fill_at(&s, o, &v, 5, 400, 300, t, false, false, NULL, NULL, NULL);
    CHECK(r == GP_FILLR_OK && g->layers[0].frame_count == 1, "sem Auto Key: na chave que aparece");
    r = gp_fill_at(&s, o, &v, 5, 400, 300, t, true, true, &stroke, NULL, NULL);
    CHECK(r == GP_FILLR_OK && g->layers[0].frame_count == 2 && stroke == 5 &&
              g->layers[0].frames[0].drawing->stroke_count == 5,
          "Auto Key aditivo: chave nova com a cópia: %d", stroke);
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos 0");

    // a perspective view with a turned and scaled object: the fill lands on the drawing plane
    o = gpf_scene(&s, &v);
    v.ortho = false;
    v.dist = 6.0f;
    view3d_update(&v);
    s.objects[o].rot = v3(0, 0.4f, 0);
    s.objects[o].scale = v3(2, 2, 2);
    scene_update_world(&s);
    gpf_square(&s, o, 1.0f, 4);
    t = scene_gp_tool(&s);
    r = gp_fill_at(&s, o, &v, 1, 400, 300, t, false, false, &stroke, NULL, NULL);
    k = gp_drawing_stroke(gpf_data(&s, o)->layers[0].frames[0].drawing, stroke, &p);
    off = 1.0f;
    if (r == GP_FILLR_OK && k) {
        off = 0.0f;
        mat4 m = object_matrix(&s.objects[o]);
        for (int i = 0; i < k->count; i++) off = fmaxf(off, fabsf(mat4_mul_point(m, p[i].co).y));
    }
    float x0, y0, x1, y1;
    view3d_project(&v, v3(-1, 0, 0), &x0, &y0);
    view3d_project(&v, v3(1, 0, 0), &x1, &y1);
    area = r == GP_FILLR_OK ? gpf_area(&s, o, &v, stroke) : 0.0f;
    CHECK(r == GP_FILLR_OK && off < 1e-4f && area > 0.93f * (x1 - x0) * (x1 - x0) && area < 1.02f * (x1 - x0) * (x1 - x0),
          "perspectiva, objeto girado e escalado: %d %g %g (%g)", r, off, area, (x1 - x0) * (x1 - x0));
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos 0");
}

// F, [ ] and the touch bar's Radius change the Thickness with the Fill tool, and nothing else
static void test_gpencil_fill_size(void) {
    GpToolSettings t;
    gp_tool_settings_default(&t);
    t.tool = GP_TOOL_FILL;
    CHECK(gpx_tool_radius(&t) == &t.fill.thickness_px, "o tamanho do balde é a Espessura");
    CHECK(gpx_bar_adjust(&t, GPX_BAR_RADIUS_UP) && fabsf(t.fill.thickness_px - 5.0f / 0.9f) < 1e-4f && t.radius_px == 20.0f &&
              t.erase_radius_px == 30.0f,
          "barra de toque: Raio + muda só a Espessura: %g %g", t.fill.thickness_px, t.radius_px);
    t.tool = GP_TOOL_ERASE;
    CHECK(gpx_tool_radius(&t) == &t.erase_radius_px, "borracha");
    t.tool = GP_TOOL_BOX;
    CHECK(gpx_tool_radius(&t) == &t.radius_px, "formas: o raio do lápis");
    CHECK(gpx_cancel_request(GPP_FILL, true, false) == GPX_DISCARD, "Esc descarta o clique do balde");
    int why = 0;
    CHECK(gpx_contact_resolve(NULL, GPP_FILL, false, PLATFORM_PTR_TOUCH, &why) == GPP_NONE && why == GP_REFUSE_NO_LAYER,
          "balde sem camada: recusado no toque");
}

// Gap closure on a bare grid: pairs, ties, collision
static void test_gpencil_fill_gap_grid(void) {
    printf("grease pencil: balde (fechar vãos, grade)\n");
    GpFillGrid g;
    memset(&g, 0, sizeof g);
    if (!gp_fill_grid_init(&g, 0, 0, 96, 64, 1.0f)) {
        CHECK(false, "grade");
        return;
    }
#define GPF_CLEAR() memset(g.cell, 0, (size_t)g.w * g.h)
#define GPF_AT(x, y) g.cell[(y) * g.w + (x)]
    GPF_CLEAR();
    // two ends facing each other: one line, not two
    GpFillEnd two[2] = { { 10.5f, 10.5f, 1, 0, 0, true }, { 14.5f, 10.5f, -1, 0, 1, false } };
    int n = gp_fill_close_gaps(&g, two, 2, GP_FILL_RADIUS, 8.0f, false);
    CHECK(n == 1 && GPF_AT(12, 10) == GP_FILL_GAP && GPF_AT(10, 10) && GPF_AT(14, 10) && !GPF_AT(16, 10),
          "Raio: o par uma vez: %d", n);
    GPF_CLEAR();
    CHECK(gp_fill_close_gaps(&g, two, 2, GP_FILL_RADIUS, 3.9f, false) == 0 && !GPF_AT(12, 10), "Raio: longe demais");
    CHECK(gp_fill_close_gaps(&g, two, 2, GP_FILL_RADIUS, 4.0f, false) == 1, "Raio: no limite entra");
    // the nearest only (an end may take the other end of its own stroke)
    GpFillEnd three[3] = { { 10.5f, 20.5f, 1, 0, 0, false }, { 13.5f, 20.5f, 1, 0, 0, true }, { 20.5f, 20.5f, 1, 0, 1, false } };
    GPF_CLEAR();
    CHECK(gp_fill_close_gaps(&g, three, 3, GP_FILL_RADIUS, 8.0f, false) == 2, "o mais perto");
    // a tie: the first of the draw order
    GpFillEnd tie[3] = { { 30.5f, 30.5f, 1, 0, 0, false }, { 25.5f, 30.5f, 1, 0, 1, false }, { 35.5f, 30.5f, 1, 0, 2, false } };
    GPF_CLEAR();
    CHECK(gp_fill_close_gaps(&g, tie, 3, GP_FILL_RADIUS, 5.0f, false) == 2 && GPF_AT(28, 30) && GPF_AT(32, 30),
          "empate: o primeiro");
    // Extend: along the end's direction by the gap; no direction (a stroke shorter than 2 px), no line
    GpFillEnd one[2] = { { 10.5f, 40.5f, 1, 0, 0, true }, { 50.5f, 50.5f, 0, 0, 1, true } };
    GPF_CLEAR();
    n = gp_fill_close_gaps(&g, one, 2, GP_FILL_EXTEND, 8.0f, false);
    CHECK(n == 1 && GPF_AT(18, 40) == GP_FILL_GAP && !GPF_AT(19, 40) && !GPF_AT(50, 50), "Estender pelo tamanho: %d", n);
    CHECK(gp_fill_close_gaps(&g, one, 2, GP_FILL_EXTEND, 0.0f, false) == 0, "0: nada");
    // collision: past its own stroke, it stops at the first boundary pixel
    for (int collide = 0; collide < 2; collide++) {
        GPF_CLEAR();
        gp_fill_grid_capsule(&g, 4.5f, 12.5f, 20.5f, 12.5f, 2.0f, GP_FILL_LINE);
        gp_fill_grid_capsule(&g, 30.5f, 2.5f, 30.5f, 22.5f, 1.0f, GP_FILL_LINE);
        GpFillEnd e = { 20.5f, 12.5f, 1, 0, 0, true };
        n = gp_fill_close_gaps(&g, &e, 1, GP_FILL_EXTEND, 40.0f, collide != 0);
        CHECK(n == 1 && (GPF_AT(27, 12) & GP_FILL_GAP) && ((GPF_AT(40, 12) & GP_FILL_GAP) != 0) == !collide,
              "colisão %d: %d %d %d", collide, n, GPF_AT(27, 12), GPF_AT(40, 12));
    }
    // a slanted line against a wall one pixel wide drawn diagonally: it never slips between two of its pixels
    int slipped = 0;
    for (int k = 0; k < 40; k++) {
        GPF_CLEAR();
        for (int i = 0; i < 50; i++) GPF_AT(20 + i, 5 + i) = GP_FILL_LINE;
        float a = -0.02f * (float)k;
        GpFillEnd e = { 12.5f + 0.1f * (float)(k % 7), 30.5f + 0.07f * (float)k, cosf(a), sinf(a), 0, true };
        gp_fill_close_gaps(&g, &e, 1, GP_FILL_EXTEND, 60.0f, true);
        int beyond = 0, drawn = 0;
        for (int y = 0; y < g.h; y++)
            for (int x = 0; x < g.w; x++) {
                if (!(g.cell[y * g.w + x] & GP_FILL_GAP)) continue;
                drawn++;
                beyond += x - 20 > y - 5;
            }
        slipped += beyond != 0 || !drawn;
    }
    CHECK(slipped == 0, "colisão em parede diagonal: %d de 40 passaram", slipped);
    gp_fill_grid_free(&g);
#undef GPF_CLEAR
#undef GPF_AT
}

// An open circle of radius r (m) around the origin whose two ends are `chord` meters apart
static void gpf_arc(Scene* s, int o, float r, float chord, float radius) {
    vec3 p[200];
    float half = asinf(0.5f * chord / r), span = 6.2831853f - 2.0f * half;
    for (int i = 0; i < 200; i++) {
        float a = half + span * (float)i / 199.0f;
        p[i] = v3(r * cosf(a), 0, r * sinf(a));
    }
    gpf_stroke(s, o, p, 200, radius, false, 0);
}

static void test_gpencil_fill_gaps(void) {
    printf("grease pencil: balde (fechar vãos, cena)\n");
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    static Scene s, s2;
    View3D v;
    int o = gpf_scene(&s, &v);
    float px = view3d_pixel_size(&v, v3(0, 0, 0)); // meters a UI px
    gpf_arc(&s, o, 1.5f, 6.0f * px, 0.8f * px);
    GpToolSettings* t = scene_gp_tool(&s);
    CHECK(t->fill.gap_px == 0.0f && t->fill.gap_mode == GP_FILL_EXTEND && !t->fill.collide && !t->fill.show_aids,
          "padrões do Blender: vãos desligados, Estender, sem colisão nem auxílios");

    // the ends: start then end, leaving the stroke
    GpFillGrid grid;
    memset(&grid, 0, sizeof grid);
    gp_fill_grid_init(&grid, v.x, v.y, v.w, v.h, 1.0f);
    GpFillEnd* ends = NULL;
    int count = 0, got = gp_fill_raster(&grid, &s, o, &v, 1, &t->fill, &ends, &count);
    CHECK(got == 1 && count == 2 && ends && !ends[0].is_end && ends[1].is_end && ends[0].stroke == 0 && ends[1].stroke == 0,
          "pontas: %d %d", got, count);
    if (ends && count == 2) {
        float d = hypotf(ends[0].x - ends[1].x, ends[0].y - ends[1].y);
        float toward = (ends[1].x - ends[0].x) * ends[0].dx + (ends[1].y - ends[0].y) * ends[0].dy;
        CHECK(fabsf(d - 6.0f) < 0.05f && toward > 0.9f * d && fabsf(hypotf(ends[1].dx, ends[1].dy) - 1.0f) < 1e-4f,
              "a 6 px, saindo uma para a outra: %g %g", d, toward);
    }
    free(ends);
    gp_fill_grid_free(&grid);

    static const struct { int mode; float gap; int want, lines; } runs[] = {
        { GP_FILL_EXTEND, 0.0f, GP_FILLR_OPEN, 0 }, { GP_FILL_RADIUS, 4.0f, GP_FILLR_OPEN, 0 },
        { GP_FILL_EXTEND, 0.4f, GP_FILLR_OPEN, 2 }, { GP_FILL_RADIUS, 8.0f, GP_FILLR_OK, 1 },
        { GP_FILL_EXTEND, 8.0f, GP_FILLR_OK, 2 },
    };
    for (int i = 0; i < 5; i++) {
        t->fill.gap_mode = (uint8_t)runs[i].mode;
        t->fill.gap_px = runs[i].gap;
        int before = gpf_count(&s, o), stroke = -1;
        GpFillStats st;
        int r = gp_fill_at(&s, o, &v, 1, 400, 300, t, false, false, &stroke, NULL, &st);
        CHECK(r == runs[i].want && st.gaps == runs[i].lines && gpf_count(&s, o) == before + (r == GP_FILLR_OK),
              "modo %d, %g px: %d, %d linhas", runs[i].mode, runs[i].gap, r, st.gaps);
        if (r != GP_FILLR_OK || stroke < 0) continue;
        float rad = gpf_px(&v, 1.5f) - 0.8f + 1.0f - 0.5f, disc = 3.14159265f * rad * rad;
        float area = gpf_area(&s, o, &v, stroke);
        CHECK(fabsf(area - disc) < 0.03f * disc, "a área do círculo: %g (%g)", area, disc);
        // the same again in another scene, bit for bit
        const GpPoint* p = NULL;
        const GpStroke* k = gp_drawing_stroke(gpf_data(&s, o)->layers[0].frames[0].drawing, stroke, &p);
        View3D v2;
        int o2 = gpf_scene(&s2, &v2);
        gpf_arc(&s2, o2, 1.5f, 6.0f * px, 0.8f * px);
        GpToolSettings* t2 = scene_gp_tool(&s2);
        t2->fill = t->fill;
        int stroke2 = -1;
        gp_fill_at(&s2, o2, &v2, 1, 400, 300, t2, false, false, &stroke2, NULL, NULL);
        const GpPoint* q = NULL;
        const GpStroke* k2 =
            stroke2 >= 0 ? gp_drawing_stroke(gpf_data(&s2, o2)->layers[0].frames[0].drawing, stroke2, &q) : NULL;
        CHECK(k && k2 && k->count > 3 && k2->count == k->count && !memcmp(p, q, sizeof *p * (size_t)k->count),
              "determinístico com vãos");
        scene_clear(&s2);
        // back to the arc alone
        GpData* g = gpf_data(&s, o);
        uint8_t drop[8] = { 0 };
        drop[stroke] = 1;
        gp_drawing_remove_strokes(gp_frame_drawing_mutable(&g->layers[0].frames[0]), drop);
    }
    CHECK(gpf_count(&s, o) == 1, "só o arco");

    // the visual aids: the same lines, in UI px, in a view that does not start at the corner
    v.x = 30.0f, v.y = 50.0f;
    view3d_update(&v);
    float* segs = NULL;
    t->fill.gap_mode = GP_FILL_RADIUS;
    t->fill.gap_px = 8.0f;
    t->fill.precision = 2.0f;
    int n = gp_fill_aids(&s, o, &v, 1, &t->fill, &segs);
    float ex, ey;
    view3d_project(&v, v3(1.5f * cosf(asinf(2.0f * px)), 0, 1.5f * sinf(asinf(2.0f * px))), &ex, &ey);
    CHECK(n == 1 && segs && hypotf(segs[0] - ex, segs[1] - ey) < 1.5f &&
              fabsf(hypotf(segs[2] - segs[0], segs[3] - segs[1]) - 6.0f) < 0.1f,
          "auxílios em px da tela: %d (%g %g; %g %g)", n, segs ? segs[0] : 0, segs ? segs[1] : 0, ex, ey);
    free(segs);
    segs = NULL;
    t->fill.gap_mode = GP_FILL_EXTEND;
    n = gp_fill_aids(&s, o, &v, 1, &t->fill, &segs);
    CHECK(n == 2 && segs && fabsf(hypotf(segs[2] - segs[0], segs[3] - segs[1]) - 8.0f) < 0.1f, "auxílios, Estender: %d", n);
    free(segs);
    t->fill.gap_px = 0.0f;
    segs = (float*)&n;
    CHECK(gp_fill_aids(&s, o, &v, 1, &t->fill, &segs) == 0 && !segs, "sem vãos, sem auxílios");
    CHECK(gpf_count(&s, o) == 1, "os auxílios não mudam o desenho");

    // their key: the same while nothing they read changes
    t->fill.gap_px = 8.0f;
    uint64_t key = gp_fill_aids_key(&s, o, &v, 1, &t->fill);
    CHECK(key != 0 && key == gp_fill_aids_key(&s, o, &v, 1, &t->fill), "chave estável");
#define GPF_CHANGES(set, undo, what)                                            \
    do {                                                                        \
        set;                                                                    \
        CHECK(gp_fill_aids_key(&s, o, &v, 1, &t->fill) != key, "chave: " what); \
        undo;                                                                   \
    } while (0)
    GPF_CHANGES(t->fill.gap_px = 10.0f, t->fill.gap_px = 8.0f, "tamanho");
    GPF_CHANGES(t->fill.gap_mode = GP_FILL_RADIUS, t->fill.gap_mode = GP_FILL_EXTEND, "modo");
    GPF_CHANGES(t->fill.collide = true, t->fill.collide = false, "colisão");
    GPF_CHANGES((v.x = 31.0f, view3d_update(&v)), (v.x = 30.0f, view3d_update(&v)), "vista");
    GPF_CHANGES((s.objects[o].loc.x = 0.5f, scene_update_world(&s)), (s.objects[o].loc.x = 0.0f, scene_update_world(&s)),
                "objeto");
    GPF_CHANGES(gpf_data(&s, o)->layers[0].hide = true, gpf_data(&s, o)->layers[0].hide = false, "camada oculta");
    int mat = object_material(&s.objects[o], 0);
    GPF_CHANGES(s.materials[mat].gp.show_stroke = false, s.materials[mat].gp.show_stroke = true, "material");
    CHECK(gp_fill_aids_key(&s, o, &v, 1, &t->fill) == key, "de volta: a mesma chave");
    gpf_circle(&s, o, 0, 0, 0.3f, 32);
    CHECK(gp_fill_aids_key(&s, o, &v, 1, &t->fill) != key, "chave: traço novo");
#undef GPF_CHANGES
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos 0");

    // the modal's keys and the one-click size
    GpToolSettings tool;
    gp_tool_settings_default(&tool);
    GpFillSettings* f = &tool.fill;
    CHECK(gpx_fill_modal(f, 1.0f, false, false) && f->gap_px == 2.0f, "roda para cima aumenta: %g", f->gap_px);
    CHECK(gpx_fill_modal(f, -5.0f, false, false) && f->gap_px == 0.0f, "não desce de 0");
    CHECK(!gpx_fill_modal(f, -1.0f, false, false) && !gpx_fill_modal(f, 0.0f, false, false), "nada mudou");
    CHECK(gpx_fill_modal(f, 500.0f, false, false) && f->gap_px == 100.0f, "teto 100");
    bool a = gpx_fill_modal(f, 0.0f, true, false);
    int first = f->gap_mode;
    bool b = gpx_fill_modal(f, 0.0f, true, false);
    CHECK(a && b && first == GP_FILL_RADIUS && f->gap_mode == GP_FILL_EXTEND, "S alterna o modo");
    CHECK(gpx_fill_modal(f, 0.0f, false, true) && f->collide, "D liga a colisão");
    CHECK(gpx_fill_next_gap(0.0f) == 10.0f && gpx_fill_next_gap(4.0f) == 10.0f && gpx_fill_next_gap(10.0f) == 20.0f &&
              gpx_fill_next_gap(80.0f) == 100.0f && gpx_fill_next_gap(100.0f) == 0.0f,
          "um clique: 10, 20, 40, 80, 100 e acabou");
    CHECK(strstr(gp_fill_result_msgid(GP_FILLR_OPEN), "Fechar vãos"), "a área aberta diz como fechar");
}

// 20 thousand open ends in 10 ms (the note's goal), both modes
static void test_gpencil_fill_gap_cost(void) {
    GpFillGrid g;
    memset(&g, 0, sizeof g);
    const int n = 20000;
    GpFillEnd* e = malloc(sizeof *e * n);
    if (!e || !gp_fill_grid_init(&g, 0, 0, 1920, 1080, 1.0f)) {
        CHECK(false, "memória");
        free(e);
        return;
    }
    for (int i = 0; i < 400; i++)
        gp_fill_grid_capsule(&g, (float)(i * 37 % 1920), (float)(i * 53 % 1080), (float)(i * 91 % 1920),
                             (float)(i * 29 % 1080), 2.0f, GP_FILL_LINE);
    uint32_t seed = 12345;
    for (int i = 0; i < n; i++) {
        seed = seed * 1664525u + 1013904223u;
        float x = (float)(seed >> 8 & 0xFFFF) / 65536.0f * 1920.0f;
        seed = seed * 1664525u + 1013904223u;
        float y = (float)(seed >> 8 & 0xFFFF) / 65536.0f * 1080.0f;
        float a = (float)(seed >> 3 & 0xFF) * 0.0245f;
        e[i] = (GpFillEnd){ x, y, cosf(a), sinf(a), i / 2, (i & 1) != 0 };
    }
    // The goal is the median of 5 runs after one warm-up (a single run swings by a millisecond or so with the machine's
    // load); every run starts from the same grid, so they all do the same work.
    size_t cells = (size_t)g.w * (size_t)g.h;
    uint8_t* snap = malloc(cells);
    if (!snap) {
        CHECK(false, "memória");
        free(e);
        gp_fill_grid_free(&g);
        return;
    }
    for (int run = 0; run < 3; run++) {
        int mode = run == 2 ? GP_FILL_RADIUS : GP_FILL_EXTEND;
        memcpy(snap, g.cell, cells);
        double reps[5];
        int lines = 0;
        for (int rep = -1; rep < 5; rep++) { // -1: the warm-up
            memcpy(g.cell, snap, cells);
            double t0 = tl_time_seconds();
            lines = gp_fill_close_gaps(&g, e, n, mode, run == 2 ? 100.0f : 20.0f, run == 1);
            double ms = (tl_time_seconds() - t0) * 1000.0;
            if (rep >= 0) reps[rep] = ms;
        }
        for (int i = 1; i < 5; i++) // sort the 5 (insertion)
            for (int j = i; j > 0 && reps[j] < reps[j - 1]; j--) {
                double t = reps[j];
                reps[j] = reps[j - 1];
                reps[j - 1] = t;
            }
        double ms = reps[2];
        printf("  fechar vãos, 20 mil pontas, %s: mediana %.2f ms (de %.2f a %.2f; %d linhas)\n",
               run == 0 ? "Estender 20 px" : run == 1 ? "Estender 20 px com colisão" : "Raio 100 px", ms, reps[0], reps[4], lines);
        CHECK(lines > n / 3 && ms <= 10.0, "meta 10 ms (mediana): %.2f ms, %d linhas", ms, lines);
    }
    free(snap);
    // every end on one spot (strokes starting at the same point)
    for (int i = 0; i < n; i++) e[i].x = 100.5f, e[i].y = 100.5f;
    double t0 = tl_time_seconds();
    int lines = gp_fill_close_gaps(&g, e, n, GP_FILL_RADIUS, 10.0f, false);
    double ms = (tl_time_seconds() - t0) * 1000.0;
    CHECK(lines == n - 1 && ms <= 10.0, "pontas no mesmo lugar: %d, %.2f ms", lines, ms);
    free(e);
    gp_fill_grid_free(&g);
}

static void test_gpencil_fill(void) {
    test_gpencil_fill_gap_grid();
    test_gpencil_fill_gaps();
    test_gpencil_fill_gap_cost();
    test_gpencil_fill_size();
    test_gpencil_fill_grid();
    test_gpencil_fill_tool();
}

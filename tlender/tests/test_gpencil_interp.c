// Grease Pencil Interpolate, Ctrl+E and Ctrl+Shift+E (gpencil_interp.h, Onda 4 slices I1 / I2): the pairing rules read in Blender 4.5.2 (P0),
// the factor and the shift, the refusals the app explains, Esc, undo and determinism. Included by test_gpencil.c (mode
// gpencil-interp).
#include "gpencil_interp.h"
#include "keymap.h"

// A stroke of n points along X from x0 to x1 at height z, radius and opacity set
static int gpt_ip_line(GpDrawing* d, int n, float x0, float x1, float z, int mat, float radius, float opacity) {
    GpPoint p[64];
    for (int i = 0; i < n; i++) {
        p[i].co = v3(n > 1 ? x0 + (x1 - x0) * (float)i / (float)(n - 1) : x0, 0.0f, z);
        p[i].radius = radius;
        p[i].opacity = opacity;
    }
    return gp_drawing_add_stroke(d, p, n, mat, false);
}

// One layer "Layer" with blank keys at 1 and 11
static GpData* gpt_ip_scene(Scene* s, int* o) {
    scene_init_empty(s);
    *o = scene_add_gpencil(s, v3(0, 0, 0));
    scene_update_world(s);
    s->frame_current = 6;
    GpData* g = object_gpencil(s, &s->objects[*o]);
    gp_layer_frame_insert(&g->layers[0], 1, GP_KEY_KEYFRAME, NULL);
    gp_layer_frame_insert(&g->layers[0], 11, GP_KEY_KEYFRAME, NULL);
    return g;
}

static GpDrawing* gpt_ip_at(GpData* g, int layer, int frame) {
    int i = gp_layer_frame_find(&g->layers[layer], frame);
    return i >= 0 ? g->layers[layer].frames[i].drawing : NULL;
}

static bool gpt_ip_near(vec3 a, float x, float y, float z) { return v3_len(v3_sub(a, v3(x, y, z))) < 1e-5f; }

static void test_gpencil_interp_points(void) {
    printf("grease pencil: interpolar, reamostragem\n");
    GpPoint in[4] = { { v3(0, 0, 0), 0.1f, 0.0f }, { v3(3, 0, 0), 0.4f, 0.6f }, { v3(4, 0, 0), 0.5f, 0.8f } };
    GpPoint out[16];
    CHECK(gp_resample(in, 3, false, out, 5) == 5, "devolve m");
    bool even = true;
    for (int i = 0; i < 5; i++) even &= gpt_ip_near(out[i].co, (float)i, 0, 0);
    CHECK(even && memcmp(&out[0], &in[0], sizeof in[0]) == 0 && memcmp(&out[4], &in[2], sizeof in[2]) == 0,
          "aberto: igual por comprimento, pontas exatas");
    CHECK(fabsf(out[1].radius - 0.2f) < 1e-5f && fabsf(out[1].opacity - 0.2f) < 1e-5f, "raio e opacidade: %g %g",
          out[1].radius, out[1].opacity);
    // a closed square of side 1: 8 points, one every half side, from its first point, not repeating it
    GpPoint sq[4] = { { v3(0, 0, 0), 1, 1 }, { v3(1, 0, 0), 1, 1 }, { v3(1, 0, 1), 1, 1 }, { v3(0, 0, 1), 1, 1 } };
    gp_resample(sq, 4, true, out, 8);
    CHECK(gpt_ip_near(out[0].co, 0, 0, 0) && gpt_ip_near(out[3].co, 1, 0, 0.5f) && gpt_ip_near(out[7].co, 0, 0, 0.5f),
          "fechado: o anel fecha antes");
    CHECK(gp_resample(sq, 1, false, out, 3) == 3 && gpt_ip_near(out[2].co, 0, 0, 0), "um ponto: cópias");
    CHECK(gp_resample(sq, 1, false, out, 1) == 1 && gpt_ip_near(out[0].co, 0, 0, 0), "um ponto, um");
    GpPoint a[1] = { { v3(0, 0, 0), 0.2f, 0.4f } }, b[1] = { { v3(2, 4, 6), 0.4f, 0.8f } };
    gp_interp_points(a, b, 1, 0.5f, out);
    CHECK(gpt_ip_near(out[0].co, 1, 2, 3) && fabsf(out[0].radius - 0.3f) < 1e-6f && fabsf(out[0].opacity - 0.6f) < 1e-6f,
          "meio");
    gp_interp_points(a, b, 1, -1.5f, out);
    CHECK(gpt_ip_near(out[0].co, -3, -6, -9) && out[0].radius > 0.0f && out[0].opacity >= 0.0f,
          "além: a posição segue; raio > 0 e opacidade em 0..1: %g %g", out[0].radius, out[0].opacity);
    gp_interp_points(a, b, 1, 2.0f, out);
    CHECK(out[0].opacity <= 1.0f, "opacidade até 1");
}

static void test_gpencil_interp_rules(void) {
    printf("grease pencil: interpolar entre duas chaves\n");
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    static Scene s;
    int o = -1;
    GpData* g = gpt_ip_scene(&s, &o);
    GpDrawing* p = gpt_ip_at(g, 0, 1);
    GpDrawing* n = gpt_ip_at(g, 0, 11);
    gpt_ip_line(p, 3, 0, 2, 0, 1, 0.1f, 0.2f);
    gpt_ip_line(n, 3, 2, 4, 2, 0, 0.3f, 0.6f);
    gp_drawing_stroke_mut(p, 0, NULL)->cyclic = 0;
    gp_drawing_stroke_mut(p, 0, NULL)->softness = 0.2f;
    gp_drawing_stroke_mut(p, 0, NULL)->fill_opacity = 0.4f;
    gp_drawing_stroke_mut(n, 0, NULL)->softness = 0.6f;
    gp_drawing_stroke_mut(n, 0, NULL)->fill_opacity = 1.0f;
    gp_drawing_stroke_mut(n, 0, NULL)->cyclic = 1;
    uint64_t prev_rev = p->revision, next_rev = n->revision;

    GpInterpOptions opt;
    gp_interp_options_default(&opt);
    CHECK(opt.layers == GP_INTERP_ACTIVE && opt.flip == GP_FLIP_AUTO && !opt.exclude_breakdowns && !opt.use_selection &&
              opt.smooth_factor == 0.0f && opt.smooth_steps == 1 && opt.step == 1,
          "padrões do Blender 4.5.2");
    GpInterp it;
    memset(&it, 0, sizeof it);
    int r = gp_interp_begin(&it, &s, o, 6, &opt);
    CHECK(r == GP_INTERP_OK && it.active && it.count == 1 && fabsf(it.base - 0.5f) < 1e-6f && it.shift == 0.0f,
          "começa: %d", r);
    int at = gp_layer_frame_find(&g->layers[0], 6);
    CHECK(g->layers[0].frame_count == 3 && at == 1 && g->layers[0].frames[1].key_type == GP_KEY_BREAKDOWN,
          "chave Breakdown no quadro");
    GpDrawing* d = gpt_ip_at(g, 0, 6);
    const GpPoint* q = NULL;
    const GpStroke* st = d ? gp_drawing_stroke(d, 0, &q) : NULL;
    CHECK(st && d->stroke_count == 1 && st->count == 3 && gpt_ip_near(q[0].co, 1, 0, 1) && gpt_ip_near(q[1].co, 2, 0, 1) &&
              gpt_ip_near(q[2].co, 3, 0, 1),
          "meio exato");
    CHECK(st && fabsf(q[1].radius - 0.2f) < 1e-6f && fabsf(q[1].opacity - 0.4f) < 1e-6f &&
              fabsf(st->softness - 0.4f) < 1e-6f && fabsf(st->fill_opacity - 0.7f) < 1e-6f && st->mat == 1 && !st->cyclic,
          "raio, opacidade, suavidade; material e fechado da anterior");
    CHECK(gpt_ip_at(g, 0, 1) == p && gpt_ip_at(g, 0, 11) == n && p->revision == prev_rev && n->revision == next_rev,
          "as duas chaves não mudam");
    uint64_t rev = d ? d->revision : 0;
    CHECK(gp_interp_set(&it, &s, 0.0f) && gpt_ip_at(g, 0, 6) == d && d->revision == rev, "o mesmo shift não refaz");
    CHECK(gp_interp_set(&it, &s, 0.2f) && it.shift == 0.2f, "shift");
    d = gpt_ip_at(g, 0, 6);
    gp_drawing_stroke(d, 0, &q);
    CHECK(gpt_ip_near(q[0].co, 1.4f, 0, 1.4f) && g->layers[0].frame_count == 3 && d->revision != rev, "shift 0,2: 70%%");
    CHECK(gp_interp_set(&it, &s, 1.0f), "além");
    st = gp_drawing_stroke(gpt_ip_at(g, 0, 6), 0, &q);
    CHECK(gpt_ip_near(q[0].co, 3, 0, 3) && st->softness <= 1.0f && st->fill_opacity <= 1.0f && q[0].radius > 0.0f,
          "Shift passa do fim");
    gp_interp_end(&it, &s, true);
    CHECK(!it.active && !it.layers && !it.before.data && g->layers[0].frame_count == 3, "confirma e libera");

    // a breakdown on the frame is made again; Esc brings the one that was there back
    GpDrawing* kept = gpt_ip_at(g, 0, 6);
    uint64_t build = gp_build_key(&s, o, 6, false);
    r = gp_interp_begin(&it, &s, o, 6, &opt);
    CHECK(r == GP_INTERP_OK && g->layers[0].frame_count == 3 && gpt_ip_at(g, 0, 6) != kept, "refaz o Breakdown: %d", r);
    gp_drawing_stroke(gpt_ip_at(g, 0, 6), 0, &q);
    CHECK(gpt_ip_near(q[0].co, 1, 0, 1), "com as chaves vizinhas");
    gp_interp_end(&it, &s, false);
    CHECK(gpt_ip_at(g, 0, 6) == kept && g->layers[0].frames[1].key_type == GP_KEY_BREAKDOWN &&
              gp_build_key(&s, o, 6, false) == build,
          "Esc devolve o mesmo desenho");

    // another frame uses the breakdown as its previous key, unless Exclude Breakdowns
    r = gp_interp_begin(&it, &s, o, 8, &opt);
    CHECK(r == GP_INTERP_OK && it.layers[0].prev_frame == 6 && it.layers[0].next_frame == 11, "o Breakdown conta: %d", r);
    gp_interp_end(&it, &s, false);
    CHECK(g->layers[0].frame_count == 3, "Esc tira a chave nova");
    opt.exclude_breakdowns = true;
    r = gp_interp_begin(&it, &s, o, 8, &opt);
    CHECK(r == GP_INTERP_OK && it.layers[0].prev_frame == 1 && fabsf(it.base - 0.7f) < 1e-6f, "Excluir Breakdowns: %d", r);
    gp_interp_end(&it, &s, false);
    opt.exclude_breakdowns = false;
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos");
}

static void test_gpencil_interp_pairs(void) {
    printf("grease pencil: interpolar, pares, inversão, sobras e seleção\n");
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    static Scene s;
    int o = -1;
    GpData* g = gpt_ip_scene(&s, &o);
    GpDrawing* p = gpt_ip_at(g, 0, 1);
    GpDrawing* n = gpt_ip_at(g, 0, 11);
    gpt_ip_line(p, 3, 0, 2, 0, 0, 0.1f, 1.0f);
    gpt_ip_line(n, 3, 2, 0, 2, 0, 0.1f, 1.0f); // drawn the other way round
    GpInterpOptions opt;
    gp_interp_options_default(&opt);
    GpInterp it;
    memset(&it, 0, sizeof it);
    const GpPoint* q = NULL;
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_OK, "auto");
    gp_drawing_stroke(gpt_ip_at(g, 0, 6), 0, &q);
    CHECK(gpt_ip_near(q[0].co, 2, 0, 1) && gpt_ip_near(q[2].co, 0, 0, 1),
          "Automático inverte a anterior (ordem da seguinte): %g %g", q[0].co.x, q[2].co.x);
    gp_interp_end(&it, &s, false);
    opt.flip = GP_FLIP_NONE;
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_OK, "sem inverter");
    gp_drawing_stroke(gpt_ip_at(g, 0, 6), 0, &q);
    CHECK(gpt_ip_near(q[0].co, 1, 0, 1) && gpt_ip_near(q[2].co, 1, 0, 1), "cruzados no meio");
    gp_interp_end(&it, &s, false);
    opt.flip = GP_FLIP_FLIP;
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_OK, "inverter");
    gp_drawing_stroke(gpt_ip_at(g, 0, 6), 0, &q);
    CHECK(gpt_ip_near(q[0].co, 2, 0, 1), "invertido sempre");
    gp_interp_end(&it, &s, false);
    opt.flip = GP_FLIP_AUTO;

    // different point counts, and prev's extra strokes stay while next's are left out
    GpDrawing* m = gp_frame_drawing_mutable(&g->layers[0].frames[0]);
    gp_drawing_remove_stroke(m, 0);
    gpt_ip_line(m, 3, 0, 4, 0, 0, 0.1f, 1.0f);
    gpt_ip_line(m, 2, 0, 1, 5, 1, 0.2f, 1.0f);
    gpt_ip_line(m, 2, 0, 1, 6, 1, 0.2f, 1.0f);
    GpDrawing* nm = gp_frame_drawing_mutable(&g->layers[0].frames[1]);
    gp_drawing_remove_stroke(nm, 0);
    gpt_ip_line(nm, 5, 0, 4, 2, 0, 0.1f, 1.0f);
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_OK && it.layers[0].pairs == 1 && it.layers[0].extra_count == 2 &&
              it.left_out == 0,
          "sobras da anterior");
    GpDrawing* d = gpt_ip_at(g, 0, 6);
    CHECK(d->stroke_count == 3 && gp_drawing_stroke(d, 0, &q)->count == 5, "o lado menor é reamostrado");
    bool even = true;
    gp_drawing_stroke(d, 0, &q);
    for (int i = 0; i < 5; i++) even &= gpt_ip_near(q[i].co, (float)i, 0, 1);
    CHECK(even, "ponto a ponto");
    const GpStroke* e = gp_drawing_stroke(d, 1, &q);
    CHECK(e->count == 2 && e->mat == 1 && q[1].co.z == 5.0f && q[1].co.x == 1.0f, "sobra copiada sem mudar");
    gp_interp_end(&it, &s, false);
    // the other way: next has the extras
    gpt_ip_line(nm, 2, 0, 1, 7, 0, 0.1f, 1.0f);
    gpt_ip_line(nm, 2, 0, 1, 8, 0, 0.1f, 1.0f);
    gpt_ip_line(nm, 2, 0, 1, 9, 0, 0.1f, 1.0f);
    gpt_ip_line(nm, 2, 0, 1, 10, 0, 0.1f, 1.0f);
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_OK && it.layers[0].pairs == 3 && it.layers[0].extra_count == 0 &&
              it.left_out == 2 && gpt_ip_at(g, 0, 6)->stroke_count == 3,
          "sobras da seguinte ficam fora: %d", it.left_out);
    gp_interp_end(&it, &s, false);

    // use_selection: the selected ones of each side, in order; the others are left out
    opt.use_selection = true;
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_NO_PAIRS && !it.active && g->layers[0].frame_count == 2,
          "nada selecionado");
    m = gp_frame_drawing_sel_mutable(&g->layers[0].frames[0]);
    gp_drawing_sel_set(m, 2, true);
    nm = gp_frame_drawing_sel_mutable(&g->layers[0].frames[1]);
    gp_drawing_sel_set(nm, 3, true);
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_OK && it.layers[0].pairs == 1 && it.layers[0].extra_count == 0,
          "um par");
    d = gpt_ip_at(g, 0, 6);
    gp_drawing_stroke(d, 0, &q);
    CHECK(d->stroke_count == 1 && gpt_ip_near(q[0].co, 0, 0, 7.5f) && gp_drawing_sel_get(d, 0),
          "o selecionado da anterior com o da seguinte, e segue selecionado: %g", q[0].co.z);
    gp_interp_end(&it, &s, false);
    opt.use_selection = false;

    // smoothing: the inner points move to their neighbors' middle, the ends stay
    GpDrawing* sm = gp_frame_drawing_mutable(&g->layers[0].frames[0]);
    GpDrawing* sn = gp_frame_drawing_mutable(&g->layers[0].frames[1]);
    while (sm->stroke_count) gp_drawing_remove_stroke(sm, 0);
    while (sn->stroke_count) gp_drawing_remove_stroke(sn, 0);
    GpPoint zig[3] = { { v3(0, 0, 0), 0.1f, 1 }, { v3(1, 0, 1), 0.1f, 1 }, { v3(2, 0, 0), 0.1f, 1 } };
    gp_drawing_add_stroke(sm, zig, 3, 0, false);
    gp_drawing_add_stroke(sn, zig, 3, 0, false);
    opt.smooth_factor = 0.5f;
    opt.smooth_steps = 2;
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_OK, "suavizar");
    gp_drawing_stroke(gpt_ip_at(g, 0, 6), 0, &q);
    CHECK(gpt_ip_near(q[0].co, 0, 0, 0) && gpt_ip_near(q[2].co, 2, 0, 0) && gpt_ip_near(q[1].co, 1, 0, 0.25f), "z %g",
          q[1].co.z);
    gp_interp_end(&it, &s, false);
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos");
}

static void test_gpencil_interp_refusals(void) {
    printf("grease pencil: interpolar, recusas, camadas, desfazer e determinismo\n");
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    static Scene s;
    int o = -1;
    GpData* g = gpt_ip_scene(&s, &o);
    GpInterpOptions opt;
    gp_interp_options_default(&opt);
    GpInterp it;
    memset(&it, 0, sizeof it);
    for (int r = GP_INTERP_NO_KEYS; r <= GP_INTERP_MEMORY; r++)
        CHECK(gp_interp_result_msgid(r)[0], "texto do aviso %d", r);
    CHECK(!gp_interp_result_msgid(GP_INTERP_OK)[0], "OK sem texto");
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_NO_PAIRS && g->layers[0].frame_count == 2, "chaves em branco");
    gpt_ip_line(gpt_ip_at(g, 0, 1), 3, 0, 2, 0, 0, 0.1f, 1.0f);
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_NO_PAIRS, "a seguinte em branco");
    gpt_ip_line(gpt_ip_at(g, 0, 11), 3, 0, 2, 2, 0, 0.1f, 1.0f);
    CHECK(gp_interp_begin(&it, &s, o, 11, &opt) == GP_INTERP_NO_KEYS, "na última: não há depois");
    CHECK(gp_interp_begin(&it, &s, o, 1, &opt) == GP_INTERP_NO_KEYS, "na primeira: não há antes");
    CHECK(gp_interp_begin(&it, &s, o, 20, &opt) == GP_INTERP_NO_KEYS && gp_interp_begin(&it, &s, -1, 6, &opt) != GP_INTERP_OK,
          "fora do intervalo e objeto inválido");
    gp_layer_frame_insert(&g->layers[0], 6, GP_KEY_KEYFRAME, NULL);
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_ON_KEY && !it.active && g->layers[0].frame_count == 3,
          "chave comum no quadro");
    gp_layer_frame_remove(&g->layers[0], 1);
    g->layers[0].lock = true;
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_LOCKED, "travada");
    g->layers[0].lock = false;
    g->layers[0].hide = true;
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_LOCKED, "oculta");
    g->layers[0].hide = false;

    // layers that do not match: the active one has no keys, another has; All takes what it can and counts the rest
    int top = gp_layer_add(g, "sem par"); // above, active
    gp_layer_frame_insert(&g->layers[top], 1, GP_KEY_KEYFRAME, NULL);
    gpt_ip_line(g->layers[top].frames[0].drawing, 2, 0, 1, 3, 0, 0.1f, 1.0f);
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_NO_KEYS && gp_interp_other_layer(&s, o, 6, &opt) == 0,
          "a ativa não tem as duas chaves; a outra tem");
    opt.layers = GP_INTERP_ALL;
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_OK && it.count == 1 && it.skipped == 1 &&
              g->layers[top].frame_count == 1 && g->layers[0].frame_count == 3,
          "Todas: %d feita, %d fora", it.count, it.skipped);
    gp_interp_end(&it, &s, false);
    int locked = gp_layer_add(g, "travada");
    gp_layer_frame_insert(&g->layers[locked], 1, GP_KEY_KEYFRAME, NULL);
    gp_layer_frame_insert(&g->layers[locked], 11, GP_KEY_KEYFRAME, NULL);
    gpt_ip_line(g->layers[locked].frames[0].drawing, 2, 0, 1, 3, 0, 0.1f, 1.0f);
    gpt_ip_line(g->layers[locked].frames[1].drawing, 2, 0, 1, 4, 0, 0.1f, 1.0f);
    gp_layer_frame_insert(&g->layers[top], 11, GP_KEY_KEYFRAME, NULL);
    gpt_ip_line(g->layers[top].frames[1].drawing, 2, 0, 1, 5, 0, 0.1f, 1.0f);
    g->layers[locked].lock = true;
    CHECK(gp_interp_begin(&it, &s, o, 6, &opt) == GP_INTERP_OK && it.count == 2 && !it.skipped &&
              g->layers[locked].frame_count == 2,
          "Todas pula a travada: %d", it.count);
    gp_interp_end(&it, &s, false);
    CHECK(g->layers[0].frame_count == 2 && g->layers[top].frame_count == 2, "Esc tira as duas");

    // one undo step on confirm; the same keys and shift give the same bytes
    GpUndo before = { 0 }, after = { 0 };
    CHECK(gp_undo_capture(&before, &s), "passo antes");
    static GpPoint first[8];
    for (int run = 0; run < 2; run++) {
        CHECK(gp_interp_begin(&it, &s, o, 4, &opt) == GP_INTERP_OK, "começa %d", run);
        if (run) gp_interp_set(&it, &s, 0.4f), gp_interp_set(&it, &s, -0.3f);
        CHECK(gp_interp_set(&it, &s, 0.1f), "shift");
        const GpPoint* q = NULL;
        const GpStroke* st = gp_drawing_stroke(gpt_ip_at(g, 0, 4), 0, &q);
        if (!run) memcpy(first, q, sizeof *q * (size_t)st->count);
        else CHECK(!memcmp(first, q, sizeof *q * (size_t)st->count), "determinístico, qualquer que seja o caminho");
        if (!run) gp_interp_end(&it, &s, false);
        else gp_interp_end(&it, &s, true);
    }
    CHECK(gp_undo_capture(&after, &s), "passo depois");
    CHECK(gp_undo_restore(&before, &s), "desfaz");
    g = object_gpencil(&s, &s.objects[o]);
    CHECK(gp_layer_frame_find(&g->layers[0], 4) < 0 && g->layers[0].frame_count == 2, "sem a chave");
    CHECK(gp_undo_restore(&after, &s), "refaz");
    g = object_gpencil(&s, &s.objects[o]);
    CHECK(gp_layer_frame_find(&g->layers[0], 4) == 1 && gp_layer_frame_find(&g->layers[top], 4) == 1, "com ela");
    gp_undo_free(&before);
    gp_undo_free(&after);

    // the layers reordered under a running one (a panel button): the keys it made are still the ones it takes away, and a
    // keyframe of the user's own at the frame stays
    opt.layers = GP_INTERP_ACTIVE;
    g->layer_active = 0;
    int other = 1;
    gp_layer_frame_insert(&g->layers[other], 5, GP_KEY_KEYFRAME, NULL);
    GpDrawing* mine = gpt_ip_at(g, other, 5);
    CHECK(gp_interp_begin(&it, &s, o, 5, &opt) == GP_INTERP_OK && it.count == 1, "começa");
    CHECK(gp_layer_move(g, 0, 1), "a camada sobe");
    CHECK(gp_interp_set(&it, &s, 0.2f) && gpt_ip_at(g, 0, 5) == mine, "o passo segue a chave dele");
    gp_interp_end(&it, &s, false);
    CHECK(gpt_ip_at(g, 0, 5) == mine && gp_layer_frame_find(&g->layers[1], 5) < 0, "Esc tira só a dele");

    // the data gone under a running one (a new file): end touches nothing
    CHECK(gp_interp_begin(&it, &s, o, 5, &opt) == GP_INTERP_OK, "começa");
    scene_clear(&s);
    gp_interp_end(&it, &s, false);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos");
}

// The pure half of the modal: the pointer's travel and the wheel; the tool and the keys
static void test_gpencil_interp_modal(void) {
    printf("grease pencil: interpolar, modal e atalhos\n");
    CHECK(gpx_interp_shift(0.0f, 0.0f, 800.0f, 0.0f) == 0.0f && gpx_interp_shift(0.0f, 200.0f, 800.0f, 0.0f) == 0.5f &&
              gpx_interp_shift(0.0f, -4000.0f, 800.0f, 0.0f) == -1.0f && gpx_interp_shift(0.5f, 400.0f, 800.0f, 0.0f) == 1.0f,
          "meia largura = 100%%, entre -1 e 1");
    CHECK(fabsf(gpx_interp_shift(0.0f, 0.0f, 800.0f, 3.0f) - 0.03f) < 1e-6f &&
              fabsf(gpx_interp_shift(0.2f, 0.0f, 800.0f, -2.0f) - 0.18f) < 1e-6f &&
              gpx_interp_shift(0.1f, 10.0f, 0.0f, 0.0f) == 0.1f,
          "roda 1%%; vista sem largura não divide por zero");
    CHECK(GP_TOOL_INTERPOLATE == 9 && GP_TOOL_COUNT == 10 && gp_tool_shape(GP_TOOL_INTERPOLATE) == -1,
          "a ferramenta vai no fim (gravada no arquivo)");
    CHECK(keymap_action_context(KM_GP_INTERPOLATE) == KMC_GPENCIL &&
              keymap_action_context(KM_GPE_INTERPOLATE) == KMC_GPENCIL_EDIT,
          "Ctrl+E nos dois modos");
    static Keymap km;
    keymap_default(&km);
    char a[64], b[64];
    keymap_display_chord(km.chord[KM_GP_INTERPOLATE][0], a, sizeof a);
    keymap_display_chord(km.chord[KM_GPE_INTERPOLATE][0], b, sizeof b);
    CHECK(strcmp(a, b) == 0 && strstr(a, "E") && strstr(a, "Ctrl"), "atalho: %s %s", a, b);
}

// Ctrl+Shift+E (slice I2): a Breakdown on every `step`-th frame between the two keys
static const GpPoint* gpt_ip_first(GpData* g, int layer, int frame) {
    const GpDrawing* d = gpt_ip_at(g, layer, frame);
    const GpPoint* q = NULL;
    return d && gp_drawing_stroke(d, 0, &q) ? q : NULL;
}

static void test_gpencil_interp_sequence(void) {
    printf("grease pencil: interpolar sequência\n");
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    static Scene s;
    int o = -1;
    GpData* g = gpt_ip_scene(&s, &o);
    GpDrawing* p = gpt_ip_at(g, 0, 1);
    GpDrawing* n = gpt_ip_at(g, 0, 11);
    gpt_ip_line(p, 3, 0, 2, 0, 1, 0.1f, 0.2f);
    gpt_ip_line(n, 3, 10, 12, 10, 0, 0.3f, 0.6f);
    uint64_t prev_rev = p->revision, next_rev = n->revision;
    GpInterpOptions opt;
    gp_interp_options_default(&opt);

    // from a frame in the middle: prev is the key at or before it, the frames counted from prev
    GpUndo before = { 0 }, after = { 0 };
    CHECK(gp_undo_capture(&before, &s), "passo antes");
    int made = -1;
    int r = gp_interp_sequence(&s, o, 6, &opt, &made);
    CHECK(r == GP_INTERP_OK && made == 9 && g->layers[0].frame_count == 11, "9 chaves: %d, %d", r, made);
    bool keys = g->layers[0].frame_count == 11, values = keys, own = keys;
    for (int f = 2; keys && f <= 10; f++) {
        const GpLayer* l = &g->layers[0];
        const GpPoint* q = gpt_ip_first(g, 0, f);
        float t = (float)(f - 1) / 10.0f;
        keys = l->frames[f - 1].frame == f && l->frames[f - 1].key_type == GP_KEY_BREAKDOWN && q;
        if (!keys) break;
        values &= gpt_ip_near(q[0].co, 10.0f * t, 0, 10.0f * t) && fabsf(q[0].radius - (0.1f + 0.2f * t)) < 1e-6f &&
                  fabsf(q[0].opacity - (0.2f + 0.4f * t)) < 1e-6f &&
                  gp_drawing_stroke(l->frames[f - 1].drawing, 0, NULL)->mat == 1;
        own &= l->frames[f - 1].drawing != l->frames[f - 2].drawing && l->frames[f - 1].drawing != n;
    }
    CHECK(keys, "uma chave Breakdown em cada quadro");
    CHECK(keys && values, "linear: posição, raio, opacidade; material da anterior");
    CHECK(keys && own, "cada uma com o seu desenho");
    CHECK(gpt_ip_at(g, 0, 1) == p && gpt_ip_at(g, 0, 11) == n && p->revision == prev_rev && n->revision == next_rev,
          "as duas chaves não mudam");
    // again: the neighbors are now one frame apart, nothing to make and nothing changes
    uint64_t build = gp_build_key(&s, o, 6, false);
    CHECK(gp_interp_sequence(&s, o, 6, &opt, &made) == GP_INTERP_OK && made == 0 && g->layers[0].frame_count == 11 &&
              gp_build_key(&s, o, 6, false) == build,
          "de novo: nada a fazer, %d", made);

    // one undo step, and the same bytes on a second run
    static GpPoint kept[3];
    const GpPoint* q = gpt_ip_first(g, 0, 4);
    if (q) memcpy(kept, q, sizeof kept);
    CHECK(gp_undo_capture(&after, &s), "passo depois");
    CHECK(gp_undo_restore(&before, &s), "desfaz");
    g = object_gpencil(&s, &s.objects[o]);
    CHECK(g->layers[0].frame_count == 2, "um passo tira todas");
    CHECK(gp_undo_restore(&after, &s), "refaz");
    g = object_gpencil(&s, &s.objects[o]);
    CHECK(g->layers[0].frame_count == 11, "um passo as traz");
    gp_undo_restore(&before, &s);
    g = object_gpencil(&s, &s.objects[o]);
    CHECK(gp_interp_sequence(&s, o, 1, &opt, NULL) == GP_INTERP_OK && g->layers[0].frame_count == 11,
          "na chave anterior também vale (made pode ser NULL)");
    q = gpt_ip_first(g, 0, 4);
    CHECK(q && !memcmp(kept, q, sizeof kept), "determinístico");
    gp_undo_restore(&before, &s);
    g = object_gpencil(&s, &s.objects[o]);

    // each frame is what Ctrl+E makes there at shift 0, the options included
    opt.smooth_factor = 0.5f;
    opt.flip = GP_FLIP_FLIP;
    GpInterp it;
    memset(&it, 0, sizeof it);
    CHECK(gp_interp_begin(&it, &s, o, 4, &opt) == GP_INTERP_OK, "Ctrl+E no 4");
    q = gpt_ip_first(g, 0, 4);
    if (q) memcpy(kept, q, sizeof kept);
    gp_interp_end(&it, &s, false);
    CHECK(gp_interp_sequence(&s, o, 1, &opt, &made) == GP_INTERP_OK && made == 9, "sequência com opções");
    q = gpt_ip_first(g, 0, 4);
    CHECK(q && !memcmp(kept, q, sizeof kept) && gpt_ip_near(q[0].co, 4.4f, 0, 3.0f), "igual ao Ctrl+E (invertido): %g",
          q ? q[0].co.x : 0.0f);
    gp_undo_restore(&before, &s);
    g = object_gpencil(&s, &s.objects[o]);
    gp_interp_options_default(&opt);

    // step
    opt.step = 3;
    CHECK(gp_interp_sequence(&s, o, 6, &opt, &made) == GP_INTERP_OK && made == 3 && g->layers[0].frame_count == 5 &&
              gpt_ip_at(g, 0, 4) && gpt_ip_at(g, 0, 7) && gpt_ip_at(g, 0, 10),
          "passo 3: 4, 7 e 10: %d", made);
    gp_undo_restore(&before, &s);
    g = object_gpencil(&s, &s.objects[o]);
    opt.step = 0x7fffffff;
    CHECK(gp_interp_sequence(&s, o, 6, &opt, &made) == GP_INTERP_OK && made == 0 && g->layers[0].frame_count == 2,
          "passo maior que o intervalo");
    opt.step = 0;
    CHECK(gp_interp_sequence(&s, o, 6, &opt, &made) == GP_INTERP_OK && made == 9, "passo 0 vale 1");
    gp_undo_restore(&before, &s);
    g = object_gpencil(&s, &s.objects[o]);
    opt.step = 1;

    // a key on the frame is prev: only the span after it is made
    p = gpt_ip_at(g, 0, 1);
    gp_layer_frame_insert(&g->layers[0], 6, GP_KEY_KEYFRAME, p);
    CHECK(gp_interp_sequence(&s, o, 6, &opt, &made) == GP_INTERP_OK && made == 4 && g->layers[0].frame_count == 7 &&
              !gpt_ip_at(g, 0, 5) && gpt_ip_at(g, 0, 6) == p,
          "chave no quadro: só 7 a 10: %d", made);
    q = gpt_ip_first(g, 0, 7);
    CHECK(q && gpt_ip_near(q[0].co, 2, 0, 2), "a partir dela");
    gp_undo_restore(&before, &s);
    g = object_gpencil(&s, &s.objects[o]);

    // Exclude Breakdowns: the ignored Breakdown inside the span is replaced (off the step it stays)
    p = gpt_ip_at(g, 0, 1);
    gp_layer_frame_insert(&g->layers[0], 5, GP_KEY_BREAKDOWN, p);
    CHECK(gp_interp_sequence(&s, o, 5, &opt, &made) == GP_INTERP_OK && made == 5 && gpt_ip_at(g, 0, 5) == p &&
              !gpt_ip_at(g, 0, 3),
          "sem excluir, o Breakdown é a anterior: %d", made);
    gp_undo_restore(&before, &s);
    g = object_gpencil(&s, &s.objects[o]);
    p = gpt_ip_at(g, 0, 1);
    gp_layer_frame_insert(&g->layers[0], 5, GP_KEY_BREAKDOWN, p);
    opt.exclude_breakdowns = true;
    CHECK(gp_interp_sequence(&s, o, 5, &opt, &made) == GP_INTERP_OK && made == 9 && g->layers[0].frame_count == 11 &&
              gpt_ip_at(g, 0, 5) != p,
          "excluindo, é substituído: %d", made);
    q = gpt_ip_first(g, 0, 5);
    CHECK(q && gpt_ip_near(q[0].co, 4, 0, 4), "entre 1 e 11");
    gp_undo_restore(&before, &s);
    g = object_gpencil(&s, &s.objects[o]);
    p = gpt_ip_at(g, 0, 1);
    gp_layer_frame_insert(&g->layers[0], 5, GP_KEY_BREAKDOWN, p);
    opt.step = 3;
    CHECK(gp_interp_sequence(&s, o, 5, &opt, &made) == GP_INTERP_OK && made == 3 && gpt_ip_at(g, 0, 5) == p &&
              g->layers[0].frame_count == 6,
          "fora do passo fica");
    gp_undo_restore(&before, &s);
    g = object_gpencil(&s, &s.objects[o]);
    gp_interp_options_default(&opt);

    // refusals: nothing changes
    made = 7;
    CHECK(gp_interp_sequence(&s, o, 11, &opt, &made) == GP_INTERP_NO_KEYS && made == 0, "na última: não há depois");
    CHECK(gp_interp_sequence(&s, o, 0, &opt, &made) == GP_INTERP_NO_KEYS &&
              gp_interp_sequence(&s, -1, 6, &opt, &made) == GP_INTERP_NO_KEYS,
          "antes da primeira e objeto inválido");
    g->layers[0].lock = true;
    CHECK(gp_interp_sequence(&s, o, 6, &opt, &made) == GP_INTERP_LOCKED, "travada");
    g->layers[0].lock = false;
    g->layers[0].hide = true;
    CHECK(gp_interp_sequence(&s, o, 6, &opt, &made) == GP_INTERP_LOCKED, "oculta");
    g->layers[0].hide = false;
    opt.use_selection = true;
    CHECK(gp_interp_sequence(&s, o, 6, &opt, &made) == GP_INTERP_NO_PAIRS && g->layers[0].frame_count == 2,
          "nada selecionado");
    // the selected ones only, and the new strokes stay selected; without use_selection prev's extras are copied
    GpDrawing* m = gp_frame_drawing_mutable(&g->layers[0].frames[0]);
    gpt_ip_line(m, 2, 0, 1, 5, 1, 0.2f, 1.0f);
    gp_drawing_sel_set(m, 1, true);
    GpDrawing* nm = gp_frame_drawing_sel_mutable(&g->layers[0].frames[1]);
    gp_drawing_sel_set(nm, 0, true);
    CHECK(gp_interp_sequence(&s, o, 6, &opt, &made) == GP_INTERP_OK && made == 9 && gpt_ip_at(g, 0, 3) &&
              gpt_ip_at(g, 0, 3)->stroke_count == 1 && gp_drawing_sel_get(gpt_ip_at(g, 0, 3), 0),
          "só os selecionados, e seguem selecionados");
    for (int f = 2; f <= 10; f++) gp_layer_frame_remove(&g->layers[0], gp_layer_frame_find(&g->layers[0], f));
    opt.use_selection = false;
    CHECK(gp_interp_sequence(&s, o, 6, &opt, &made) == GP_INTERP_OK && gpt_ip_at(g, 0, 3) &&
              gpt_ip_at(g, 0, 3)->stroke_count == 2,
          "a sobra da anterior vai em cada quadro");
    for (int f = 2; f <= 10; f++) gp_layer_frame_remove(&g->layers[0], gp_layer_frame_find(&g->layers[0], f));

    // All layers: each with its own keys; locked, hidden and one without keys left out
    int top = gp_layer_add(g, "outra");
    gp_layer_frame_insert(&g->layers[top], 3, GP_KEY_KEYFRAME, NULL);
    gp_layer_frame_insert(&g->layers[top], 8, GP_KEY_KEYFRAME, NULL);
    gpt_ip_line(g->layers[top].frames[0].drawing, 2, 0, 1, 3, 0, 0.1f, 1.0f);
    gpt_ip_line(g->layers[top].frames[1].drawing, 2, 0, 1, 4, 0, 0.1f, 1.0f);
    int empty = gp_layer_add(g, "vazia");
    g->layer_active = empty;
    CHECK(gp_interp_sequence(&s, o, 6, &opt, &made) == GP_INTERP_NO_KEYS && gp_interp_other_layer(&s, o, 6, &opt) >= 0,
          "a ativa sem chaves");
    opt.layers = GP_INTERP_ALL;
    CHECK(gp_interp_sequence(&s, o, 6, &opt, &made) == GP_INTERP_OK && made == 13 && g->layers[top].frame_count == 6 &&
              g->layers[0].frame_count == 11 && g->layers[empty].frame_count == 0,
          "Todas: 9 + 4: %d", made);

    CHECK(keymap_action_context(KM_GP_INTERP_SEQ) == KMC_GPENCIL &&
              keymap_action_context(KM_GPE_INTERP_SEQ) == KMC_GPENCIL_EDIT,
          "Ctrl+Shift+E nos dois modos");
    static Keymap km;
    keymap_default(&km);
    char a[64], b[64];
    keymap_display_chord(km.chord[KM_GP_INTERP_SEQ][0], a, sizeof a);
    keymap_display_chord(km.chord[KM_GPE_INTERP_SEQ][0], b, sizeof b);
    CHECK(strcmp(a, b) == 0 && strstr(a, "E") && strstr(a, "Ctrl") && strstr(a, "Shift"), "atalho: %s %s", a, b);

    gp_undo_free(&before);
    gp_undo_free(&after);
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos");
}

static void test_gpencil_interp(void) {
    test_gpencil_interp_points();
    test_gpencil_interp_rules();
    test_gpencil_interp_pairs();
    test_gpencil_interp_refusals();
    test_gpencil_interp_modal();
    test_gpencil_interp_sequence();
}

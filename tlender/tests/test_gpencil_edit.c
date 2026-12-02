// Grease Pencil Edit Mode by whole strokes (gpencil_edit.h, Onda 4 slice M1): picking, click / box / all / none /
// invert, the selection kept outside the blocks (no block cloned, no revision), undo, the writers keeping it, and the
// pure half of the app's keys. Included by test_gpencil.c (mode gpencil-edicao).
#include "gpencil_edit.h"

// A horizontal line of 5 points from x0 to x1 at height z
static int gpt_edit_line(GpDrawing* d, float x0, float x1, float z, int mat) {
    return gpt_line(d, 5, x0, (x1 - x0) / 4.0f, z, mat);
}

// Layers (bottom first): "Layer" (strokes at z 0 and 0.5, and a short one on the right at z 0), "locked" (z -0.5),
// "hidden" (z -1), "top" (a stroke over the one at z 0.5, drawn last)
enum { GPE_BASE = 0, GPE_LOCKED, GPE_HIDDEN, GPE_TOP };
static GpData* gpt_edit_scene(Scene* s, int* o) {
    scene_init_empty(s);
    *o = scene_add_gpencil(s, v3(0, 0, 0));
    scene_update_world(s);
    s->frame_current = 4;
    GpData* g = object_gpencil(s, &s->objects[*o]);
    gpx_new_material(s, *o, GPX_MAT_COPY); // a second material slot
    gp_layer_add(g, "locked");
    gp_layer_add(g, "hidden");
    gp_layer_add(g, "top");
    for (int li = 0; li < 4; li++) gp_layer_frame_insert(&g->layers[li], 1, GP_KEY_KEYFRAME, NULL);
    g->layers[GPE_LOCKED].lock = true;
    g->layers[GPE_HIDDEN].hide = true;
    GpDrawing* d = g->layers[GPE_BASE].frames[0].drawing;
    gpt_edit_line(d, -1.0f, 0.0f, 0.0f, 0);
    gpt_edit_line(d, -1.0f, 1.0f, 0.5f, 0);
    gpt_edit_line(d, 1.5f, 2.0f, 0.0f, 1);
    gpt_edit_line(g->layers[GPE_LOCKED].frames[0].drawing, -1.0f, 1.0f, -0.5f, 0);
    gpt_edit_line(g->layers[GPE_HIDDEN].frames[0].drawing, -1.0f, 1.0f, -1.0f, 0);
    gpt_edit_line(g->layers[GPE_TOP].frames[0].drawing, 0.5f, 1.0f, 0.5f, 0);
    return g;
}

static const GpDrawing* gpt_edit_d(const GpData* g, int layer) { return g->layers[layer].frames[0].drawing; }

// The selection as bits: strokes 0..2 of the base layer, then bit 3 locked, 4 hidden, 5 top
static int gpt_edit_bits(const GpData* g) {
    int bits = 0;
    for (int k = 0; k < 3; k++) bits |= gp_drawing_sel_get(gpt_edit_d(g, GPE_BASE), k) << k;
    bits |= gp_drawing_sel_get(gpt_edit_d(g, GPE_LOCKED), 0) << 3;
    bits |= gp_drawing_sel_get(gpt_edit_d(g, GPE_HIDDEN), 0) << 4;
    bits |= gp_drawing_sel_get(gpt_edit_d(g, GPE_TOP), 0) << 5;
    return bits;
}

static void gpt_edit_at(const View3D* v, float x, float z, float* mx, float* my) { view3d_project(v, v3(x, 0, z), mx, my); }

static int gpt_edit_click(Scene* s, int o, const View3D* v, float x, float z, int op) {
    float mx = 0, my = 0;
    gpt_edit_at(v, x, z, &mx, &my);
    return gp_edit_select_pick(s, o, v, 4, mx, my, 10.0f, op);
}

static int gpt_edit_box(Scene* s, int o, const View3D* v, float x0, float z0, float x1, float z1, int op) {
    float a = 0, b = 0, c = 0, d = 0;
    gpt_edit_at(v, x0, z0, &a, &b);
    gpt_edit_at(v, x1, z1, &c, &d);
    return gp_edit_select_box(s, o, v, 4, a, b, c, d, op);
}

static void test_gpencil_edit_select(void) {
    printf("grease pencil: modo edição, seleção\n");
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    static Scene s;
    int o = -1;
    GpData* g = gpt_edit_scene(&s, &o);
    View3D v;
    gpt_px_view(&v);

    GpStrokeRef r = { -1, -1, -1 };
    float mx = 0, my = 0;
    gpt_edit_at(&v, -0.5f, 0.0f, &mx, &my);
    CHECK(gp_edit_pick(&s, o, &v, 4, mx, my, 10.0f, &r) && r.layer == GPE_BASE && r.frame_index == 0 && r.stroke == 0,
          "pick: %d %d %d", r.layer, r.frame_index, r.stroke);
    CHECK(!gp_edit_pick(&s, o, &v, 4, mx, my - 30.0f, 10.0f, &r), "longe: nada");
    gpt_edit_at(&v, 0.75f, 0.5f, &mx, &my);
    CHECK(gp_edit_pick(&s, o, &v, 4, mx, my, 10.0f, &r) && r.layer == GPE_TOP && r.stroke == 0,
          "empate: o desenhado por último: %d %d", r.layer, r.stroke);
    gpt_edit_at(&v, 0.0f, -0.5f, &mx, &my);
    CHECK(!gp_edit_pick(&s, o, &v, 4, mx, my, 10.0f, &r), "camada travada fora");
    gpt_edit_at(&v, 0.0f, -1.0f, &mx, &my);
    CHECK(!gp_edit_pick(&s, o, &v, 4, mx, my, 10.0f, &r), "camada oculta fora");
    CHECK(!gp_edit_pick(&s, o, &v, 0, mx, my, 10.0f, &r), "antes da primeira chave: nada");

    // click: set, again, toggle, add, sub, nothing
    CHECK(gpt_edit_click(&s, o, &v, -0.5f, 0.0f, GP_SEL_SET) == 1 && gpt_edit_bits(g) == 1, "clique: %d", gpt_edit_bits(g));
    CHECK(gpt_edit_click(&s, o, &v, -0.5f, 0.0f, GP_SEL_SET) == 0, "o mesmo clique não muda nada");
    CHECK(gpt_edit_click(&s, o, &v, 1.75f, 0.0f, GP_SEL_SET) == 2 && gpt_edit_bits(g) == 4, "clique troca: %d",
          gpt_edit_bits(g));
    CHECK(gpt_edit_click(&s, o, &v, -0.5f, 0.0f, GP_SEL_TOGGLE) == 1 && gpt_edit_bits(g) == 5, "Shift soma: %d",
          gpt_edit_bits(g));
    CHECK(gpt_edit_click(&s, o, &v, -0.5f, 0.0f, GP_SEL_TOGGLE) == 1 && gpt_edit_bits(g) == 4, "Shift tira: %d",
          gpt_edit_bits(g));
    CHECK(gpt_edit_click(&s, o, &v, 0.0f, 1.5f, GP_SEL_TOGGLE) == 0 && gpt_edit_bits(g) == 4, "Shift no vazio: nada muda");
    CHECK(gpt_edit_click(&s, o, &v, 0.0f, 1.5f, GP_SEL_SET) == 1 && !gpt_edit_bits(g), "clique no vazio desmarca tudo");
    CHECK(gpt_edit_click(&s, o, &v, 0.0f, 1.5f, GP_SEL_SET) == 0, "já sem nada: sem passo");

    // box: any point inside takes the whole stroke
    CHECK(gpt_edit_box(&s, o, &v, -1.1f, 0.6f, -0.9f, -1.2f, GP_SEL_SET) == 2 && gpt_edit_bits(g) == 3,
          "caixa em uma ponta, travada e oculta fora: %d", gpt_edit_bits(g));
    CHECK(gpt_edit_box(&s, o, &v, -0.9f, -1.2f, -1.1f, 0.6f, GP_SEL_SET) == 0, "cantos em outra ordem, nada muda");
    CHECK(gpt_edit_box(&s, o, &v, 1.4f, 0.2f, 2.1f, -0.2f, GP_SEL_ADD) == 1 && gpt_edit_bits(g) == 7, "Shift soma: %d",
          gpt_edit_bits(g));
    CHECK(gpt_edit_box(&s, o, &v, -1.1f, 0.2f, -0.9f, -0.2f, GP_SEL_SUB) == 1 && gpt_edit_bits(g) == 6, "Ctrl tira: %d",
          gpt_edit_bits(g));
    CHECK(gpt_edit_box(&s, o, &v, -1.1f, 0.2f, -0.9f, -0.2f, GP_SEL_TOGGLE) == 1 && gpt_edit_bits(g) == 7, "alterna: %d",
          gpt_edit_bits(g));
    CHECK(gpt_edit_box(&s, o, &v, 1.6f, 1.0f, 1.7f, -1.0f, GP_SEL_SET) == 2 && gpt_edit_bits(g) == 4, "sem ponto dentro não: %d",
          gpt_edit_bits(g));
    CHECK(gpt_edit_box(&s, o, &v, -0.99f, 0.3f, -0.98f, 0.2f, GP_SEL_SET) == 1 && !gpt_edit_bits(g), "caixa no vazio desmarca");
    CHECK(gpt_edit_box(&s, o, &v, -3.0f, 2.0f, 3.0f, -2.0f, GP_SEL_SET) == 4 && gpt_edit_bits(g) == 39, "tudo: %d",
          gpt_edit_bits(g));

    // all / none / invert and the counts
    CHECK(gp_edit_selected_count(&s, o, 4) == 4, "contagem: %d", gp_edit_selected_count(&s, o, 4));
    CHECK(gp_edit_select_all(&s, o, 4, 1) == 4 && !gpt_edit_bits(g) && !gp_edit_selected_count(&s, o, 4), "nada");
    CHECK(gp_edit_select_all(&s, o, 4, 1) == 0, "nada de novo: sem passo");
    CHECK(gp_edit_select_all(&s, o, 4, 0) == 4 && gpt_edit_bits(g) == 39, "tudo: %d", gpt_edit_bits(g));
    CHECK(gp_edit_select_all(&s, o, 4, 0) == 0, "tudo de novo");
    gpt_edit_click(&s, o, &v, -0.5f, 0.0f, GP_SEL_TOGGLE);
    CHECK(gp_edit_select_all(&s, o, 4, 2) == 4 && gpt_edit_bits(g) == 1, "inverter: %d", gpt_edit_bits(g));
    CHECK(gp_edit_select_material(&s, o, 4, 1, true) == 1 && gpt_edit_bits(g) == 5, "do material: %d", gpt_edit_bits(g));
    CHECK(gp_edit_select_material(&s, o, 4, 0, false) == 1 && gpt_edit_bits(g) == 4, "tira o material: %d", gpt_edit_bits(g));

    // a layer locked after the selection keeps it, out of every count and action
    g->layers[GPE_BASE].lock = true;
    CHECK(!gp_edit_selected_count(&s, o, 4) && gp_edit_select_all(&s, o, 4, 1) == 0 && gpt_edit_bits(g) == 4, "travada fora");
    g->layers[GPE_BASE].lock = false;

    // Blender's median point, in world space
    s.objects[o].loc = v3(10, 0, 0);
    s.objects[o].scale = v3(2, 2, 2);
    scene_update_world(&s);
    vec3 c = v3(0, 0, 0);
    CHECK(gp_edit_selection_center(&s, o, 4, &c) && v3_len(v3_sub(c, v3(13.5f, 0, 0))) < 1e-4f, "centro %g %g %g", c.x, c.y, c.z);
    gp_edit_select_all(&s, o, 4, 1);
    CHECK(!gp_edit_selection_center(&s, o, 4, &c), "sem seleção, sem centro");

    // wrong object, no data
    CHECK(!gp_edit_select_all(&s, -1, 4, 0) && !gp_edit_selected_count(&s, 99, 4), "objeto inválido");
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos");
}

// Selecting never clones a block nor renews a revision; the undo steps keep their own selection
static void test_gpencil_edit_memory(void) {
    printf("grease pencil: modo edição, memória e desfazer\n");
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    static Scene s;
    int o = -1;
    GpData* g = gpt_edit_scene(&s, &o);
    View3D v;
    gpt_px_view(&v);
    GpUndo u0 = { 0 }, u1 = { 0 };
    CHECK(gp_undo_capture(&u0, &s), "captura 0");
    GpDrawing* d = g->layers[GPE_BASE].frames[0].drawing;
    GpBlock* block = d->blocks[0];
    uint64_t rev = d->revision, brev = block->revision, key = gp_build_key(&s, o, 4, false);
    int blocks = gp_debug_live_blocks();
    int64_t cap = gp_debug_point_cap();
    CHECK(gpt_edit_click(&s, o, &v, -0.5f, 0.0f, GP_SEL_SET) == 1, "seleciona com um passo guardado");
    GpDrawing* d1 = g->layers[GPE_BASE].frames[0].drawing;
    CHECK(d1 != d && d1->refcount == 1 && d->refcount == 1, "o cabeçalho é copiado quando é dividido");
    CHECK(d1->blocks[0] == block && block->revision == brev && d1->revision == rev, "nem bloco nem revision mudam");
    CHECK(gp_debug_live_blocks() == blocks && gp_debug_point_cap() == cap, "nenhum ponto copiado");
    CHECK(gp_build_key(&s, o, 4, false) == key, "a GPU não vê mudança");
    CHECK(!gp_drawing_sel_get(d, 0), "o passo guardado fica sem a seleção");
    CHECK(g->layers[GPE_TOP].frames[0].drawing->refcount == 2, "desenho sem mudança continua dividido");
    // an exclusive header is changed in place
    CHECK(gpt_edit_click(&s, o, &v, 1.75f, 0.0f, GP_SEL_TOGGLE) == 1 && g->layers[GPE_BASE].frames[0].drawing == d1,
          "no lugar");
    CHECK(gp_undo_capture(&u1, &s), "captura 1");
    gp_edit_select_all(&s, o, 4, 1);
    CHECK(gp_undo_restore(&u1, &s), "volta a 1");
    g = object_gpencil(&s, &s.objects[o]);
    CHECK(gpt_edit_bits(g) == 5, "o desfazer traz a seleção: %d", gpt_edit_bits(g));
    CHECK(gp_undo_restore(&u0, &s), "volta a 0");
    g = object_gpencil(&s, &s.objects[o]);
    CHECK(!gpt_edit_bits(g), "e a falta dela: %d", gpt_edit_bits(g));
    CHECK(gp_undo_restore(&u1, &s), "refaz");
    g = object_gpencil(&s, &s.objects[o]);
    CHECK(gpt_edit_bits(g) == 5, "refazer: %d", gpt_edit_bits(g));

    // a content change keeps the selection (clone, copy on write), and renews the revision as before
    GpDrawing* m = gp_frame_drawing_mutable(&g->layers[GPE_BASE].frames[0]);
    CHECK(m && m->revision != rev && gp_drawing_sel_get(m, 0) && !gp_drawing_sel_get(m, 1) && gp_drawing_sel_get(m, 2) &&
              m->sel_count == 2,
          "copy on write leva a seleção");
    GpDrawing* c = gp_drawing_clone(m);
    CHECK(c && c->sel && c->sel != m->sel && c->sel_count == 2 && gp_drawing_sel_get(c, 2), "o clone também");
    gp_drawing_release(c);
    gp_undo_free(&u0);
    gp_undo_free(&u1);
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos");
}

// Every content writer keeps GpDrawing.sel in step with the strokes, across blocks
static bool gpt_edit_sel_ok(const GpDrawing* d, const float* tags) {
    int count = 0;
    for (int k = 0; k < d->stroke_count; k++) {
        const GpPoint* p = NULL;
        gp_drawing_stroke(d, k, &p);
        bool want = p[0].co.x == tags[0] || p[0].co.x == tags[1];
        if (gp_drawing_sel_get(d, k) != want) return false;
        count += want;
    }
    return d->sel_count == count;
}

static void test_gpencil_edit_writers(void) {
    printf("grease pencil: modo edição, escritores mantêm a seleção\n");
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    GpDrawing* d = gp_drawing_new();
    GpPoint p[4];
    memset(p, 0, sizeof p);
    for (int k = 0; k < 400; k++) { // several blocks (GP_BLOCK_STROKES each)
        for (int i = 0; i < 4; i++) p[i].co = v3((float)k, 0, (float)i), p[i].radius = 0.01f, p[i].opacity = 1.0f;
        gp_drawing_add_stroke(d, p, 4, 0, false);
    }
    CHECK(d->block_count >= 3 && !d->sel, "vários blocos, sem seleção: %d", d->block_count);
    uint32_t rev0 = d->sel_rev;
    gp_drawing_sel_clear(d);
    CHECK(!d->sel && d->sel_rev == rev0, "limpar sem nada não muda");
    CHECK(gp_drawing_sel_set(d, 100, false) && !d->sel_count, "desmarcar o desmarcado");
    CHECK(gp_drawing_sel_set(d, 200, true) && gp_drawing_sel_set(d, 300, true) && d->sel_count == 2 && d->sel_rev > rev0,
          "marca dois: %d", d->sel_count);
    CHECK(!gp_drawing_sel_set(d, 400, true) || d->sel_count == 2, "fora do desenho não conta");
    float tags[2] = { 200.0f, 300.0f };
    CHECK(gpt_edit_sel_ok(d, tags), "marcados");
    for (int k = 0; k < 900; k++) { // appends past the sel's first capacity
        for (int i = 0; i < 4; i++) p[i].co = v3(1000.0f + (float)k, 0, (float)i);
        gp_drawing_add_stroke(d, p, 4, 0, false);
    }
    CHECK(gpt_edit_sel_ok(d, tags), "traços novos entram desmarcados");
    gp_drawing_remove_stroke(d, 0);
    gp_drawing_remove_stroke(d, 150);
    CHECK(gpt_edit_sel_ok(d, tags), "excluir um");
    uint8_t* drop = calloc((size_t)d->stroke_count, 1);
    for (int k = 0; k < 150; k++) drop[k] = 1;
    gp_drawing_remove_strokes(d, drop);
    free(drop);
    CHECK(gpt_edit_sel_ok(d, tags), "excluir vários");
    int at = -1; // the stroke tagged 200: the eraser cuts it in two (both selected), then another one in three
    for (int k = 0; k < d->stroke_count; k++) {
        const GpPoint* q = NULL;
        gp_drawing_stroke(d, k, &q);
        if (q[0].co.x == 200.0f) at = k;
    }
    for (int i = 0; i < 4; i++) p[i].co = v3(200.0f, 0, (float)i);
    int counts[3] = { 2, 2, 0 };
    CHECK(at >= 0 && gp_drawing_replace_stroke(d, at, p, counts, 2) == 2, "partido em dois");
    CHECK(gpt_edit_sel_ok(d, tags) && d->sel_count == 3, "os pedaços continuam marcados: %d", d->sel_count);
    CHECK(gp_drawing_replace_stroke(d, at, NULL, NULL, 0) == 0 && gpt_edit_sel_ok(d, tags) && d->sel_count == 2,
          "pedaço apagado");
    CHECK(gp_drawing_replace_stroke(d, 0, NULL, NULL, 0) == 0 && gpt_edit_sel_ok(d, tags), "um desmarcado apagado");
    gp_drawing_sel_clear(d);
    CHECK(!d->sel_count && !gp_drawing_sel_get(d, at), "limpar");
    gp_drawing_release(d);

    // the only stroke of a drawing's only block, replaced by nothing
    d = gp_drawing_new();
    gp_drawing_add_stroke(d, p, 4, 0, false);
    gp_drawing_sel_set(d, 0, true);
    CHECK(gp_drawing_replace_stroke(d, 0, NULL, NULL, 0) == 0 && !d->sel_count && !d->stroke_count, "o último");
    gp_drawing_add_stroke(d, p, 4, 0, false);
    CHECK(!gp_drawing_sel_get(d, 0) && !d->sel_count, "o que entra depois não herda");
    gp_drawing_release(d);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos");
}

// The pure half of the app's side: Tab, the click's reach and the keys
static void test_gpencil_edit_keys(void) {
    printf("grease pencil: modo edição, teclas\n");
    // Blender's Tab (object.mode_set with toggle): into Edit Mode, and back to where it came from
    CHECK(gpx_toggle_edit_mode(MODE_OBJECT, MODE_OBJECT) == MODE_EDIT_GPENCIL, "Tab do Modo Objeto");
    CHECK(gpx_toggle_edit_mode(MODE_PAINT_GPENCIL, MODE_OBJECT) == MODE_EDIT_GPENCIL, "Tab do Modo Desenho");
    CHECK(gpx_toggle_edit_mode(MODE_EDIT_GPENCIL, MODE_OBJECT) == MODE_OBJECT, "Tab volta ao Objeto");
    CHECK(gpx_toggle_edit_mode(MODE_EDIT_GPENCIL, MODE_PAINT_GPENCIL) == MODE_PAINT_GPENCIL, "Tab volta ao Desenho");
    CHECK(gpx_toggle_edit_mode(MODE_EDIT_GPENCIL, MODE_POSE) == MODE_OBJECT, "volta estranha: Objeto");
    CHECK(gpx_toggle_draw_mode(MODE_EDIT_GPENCIL) == MODE_PAINT_GPENCIL, "Ctrl+Tab no Edição vai ao Desenho");
    CHECK(gpx_edit_click_px(true, 1.0f) > gpx_edit_click_px(false, 1.0f) &&
              fabsf(gpx_edit_click_px(false, 2.0f) - 2.0f * gpx_edit_click_px(false, 1.0f)) < 1e-5f,
          "o dedo tem alcance maior, na escala da interface");

    // Ctrl+Z stays in Draw and Edit Mode (it left them: the undo only kept the modes of the meshes and bones)
    static Scene s;
    int o = -1;
    gpt_edit_scene(&s, &o);
    CHECK(gpx_mode_holds(&s, MODE_PAINT_GPENCIL, o) && gpx_mode_holds(&s, MODE_EDIT_GPENCIL, o), "o desfazer fica no modo");
    CHECK(!gpx_mode_holds(&s, MODE_EDIT_GPENCIL, -1) && !gpx_mode_holds(&s, MODE_EDIT_GPENCIL, s.object_count) &&
              !gpx_mode_holds(&s, MODE_EDIT, o) && !gpx_mode_holds(&s, MODE_WEIGHT_PAINT, o),
          "só os modos do Grease Pencil, num objeto dele");
    s.objects[o].type = OBJ_EMPTY;
    CHECK(!gpx_mode_holds(&s, MODE_EDIT_GPENCIL, o), "outro tipo sai do modo");
    scene_clear(&s);

    Keymap km;
    keymap_default(&km);
    CHECK(keymap_action_context(KM_GPE_DUPLICATE) == KMC_GPENCIL_EDIT && km.chord[KM_GPE_DUPLICATE][0].key &&
              keymap_action_context(KM_GPE_DELETE_MENU) == KMC_GPENCIL_EDIT && km.chord[KM_GPE_DELETE_MENU][1].key,
          "Shift+D, X e Delete no contexto do Modo Edição");
    for (int a = KM_GPE_DUPLICATE; a <= KM_GPE_DELETE_MENU; a++)
        for (int k = 0; k < KM_SLOTS; k++) {
            int slot = 0;
            CHECK(keymap_conflict(&km, (KmAction)a, k, &slot) < 0, "sem conflito: %s", keymap_action_id((KmAction)a));
        }
    CHECK(docs_context_from_name("GPENCIL_EDIT") == KMC_GPENCIL_EDIT, "o manual conhece o contexto");
    const char* topic = docs_topic_for_editor(ED_VIEW3D, MODE_EDIT_GPENCIL, DOCS_OB_OTHER);
    CHECK(!strcmp(topic, "grease-pencil"), "F1 no Modo Edição: %s", topic);
}

// --- G / R / S (slice M2) ---------------------------------------------------------------------------------------------

// Every point of the drawing, in stroke order (malloc'd)
static GpPoint* gpt_edit_points(const GpDrawing* d) {
    GpPoint* out = malloc(sizeof *out * (size_t)(d->point_count ? d->point_count : 1));
    for (int k = 0, at = 0; out && k < d->stroke_count; k++) {
        const GpPoint* p = NULL;
        const GpStroke* st = gp_drawing_stroke(d, k, &p);
        memcpy(out + at, p, sizeof *out * (size_t)st->count);
        at += st->count;
    }
    return out;
}

// world -> world: p -> c + lin (p - c) + delta
static mat4 gpt_edit_about(vec3 c, mat4 lin, vec3 delta) {
    return mat4_mul(mat4_translate(v3_add(c, delta)), mat4_mul(lin, mat4_translate(v3_scale(c, -1.0f))));
}

static void test_gpencil_edit_xform(void) {
    printf("grease pencil: modo edição, mover, girar e escalar\n");
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    static Scene s;
    int o = -1;
    GpData* g = gpt_edit_scene(&s, &o);
    s.objects[o].loc = v3(3, -2, 1);
    s.objects[o].rot = v3(0.4f, -0.7f, 1.1f);
    s.objects[o].scale = v3(2.0f, 0.5f, 1.5f);
    scene_update_world(&s);
    mat4 M = object_matrix(&s.objects[o]);
    GpDrawing* d = g->layers[GPE_BASE].frames[0].drawing;
    for (int k = 0; k < 400; k++) gpt_edit_line(d, -1.0f, 1.0f, 2.0f + 0.01f * (float)k, 0); // more blocks
    CHECK(d->block_count >= 3, "vários blocos: %d", d->block_count);

    GpEditXform x;
    memset(&x, 0, sizeof x);
    CHECK(!gp_edit_xform_begin(&x, &s, o, 4) && !x.active, "sem seleção não começa");
    mat4 some = mat4_translate(v3(1, 2, 3));
    CHECK(gp_edit_xform_set(&x, &s, &some) && g->layers[GPE_BASE].frames[0].drawing == d, "e não mexe em nada");
    gp_edit_xform_end(&x, &s, true);

    // strokes 0 and 2 of the first block, and one of a layer locked after it was selected
    g->layers[GPE_LOCKED].lock = false;
    for (int pass = 0; pass < 2; pass++) {
        GpFrame* f = &g->layers[pass ? GPE_LOCKED : GPE_BASE].frames[0];
        GpDrawing* m = gp_frame_drawing_sel_mutable(f);
        gp_drawing_sel_set(m, 0, true);
        if (!pass) gp_drawing_sel_set(m, 2, true);
    }
    g->layers[GPE_LOCKED].lock = true;
    d = g->layers[GPE_BASE].frames[0].drawing;
    // another keyframe sharing the base layer's drawing
    gp_layer_frame_insert(&g->layers[GPE_BASE], 20, GP_KEY_KEYFRAME, d);
    GpUndo step = { 0 };
    CHECK(gp_undo_capture(&step, &s), "o passo de antes");
    GpPoint* before = gpt_edit_points(d);
    int points = d->point_count, blocks = d->block_count;
    uint64_t rev = d->revision, rev0 = d->blocks[0]->revision;
    GpBlock* kept1 = d->blocks[1];
    uint64_t rev1 = kept1->revision;
    GpDrawing* locked = g->layers[GPE_LOCKED].frames[0].drawing;

    CHECK(gp_edit_xform_begin(&x, &s, o, 4) && x.active, "começa");
    vec3 c = v3(0, 0, 0);
    CHECK(gp_edit_selection_center(&s, o, 4, &c), "pivô mediano");
    mat4 lin = mat4_mul(mat4_rot_axis(v3_norm(v3(1, 2, 3)), 0.8f), mat4_scale(v3(1.7f, 1.7f, 1.7f)));
    mat4 xf = gpt_edit_about(c, lin, v3(0.3f, -0.25f, 0.5f));
    CHECK(gp_edit_xform_set(&x, &s, &xf), "aplica");
    const GpDrawing* now = g->layers[GPE_BASE].frames[0].drawing;
    CHECK(now != d && now->revision != rev && now->block_count == blocks && now->point_count == points, "desenho novo");
    CHECK(now->blocks[0] != d->blocks[0] && now->blocks[0]->revision != rev0, "o bloco do selecionado muda");
    bool same_blocks = true;
    for (int b = 1; b < blocks; b++) same_blocks &= now->blocks[b] == d->blocks[b];
    CHECK(same_blocks && now->blocks[1] == kept1 && kept1->revision == rev1, "os outros blocos: mesmo ponteiro e revision");
    CHECK(gp_drawing_sel_get(now, 0) && !gp_drawing_sel_get(now, 1) && gp_drawing_sel_get(now, 2) && now->sel_count == 2,
          "a seleção fica");
    GpPoint* after = gpt_edit_points(now);
    float worst = 0.0f;
    bool others = true, kept = true;
    for (int i = 0; i < points; i++) {
        bool moved = i < 5 || (i >= 10 && i < 15);
        if (!moved) {
            others &= !memcmp(&after[i], &before[i], sizeof after[i]);
            continue;
        }
        vec3 want = mat4_mul_point(xf, mat4_mul_point(M, before[i].co));
        float err = v3_len(v3_sub(mat4_mul_point(M, after[i].co), want));
        worst = err > worst ? err : worst;
        kept &= after[i].radius == before[i].radius && after[i].opacity == before[i].opacity;
    }
    CHECK(worst < 1e-5f, "objeto girado e escalado: %g", worst);
    CHECK(others, "os não selecionados ficam bit a bit");
    CHECK(kept, "raio e opacidade ficam");
    CHECK(g->layers[GPE_LOCKED].frames[0].drawing == locked, "camada travada fora");
    CHECK(g->layers[GPE_BASE].frames[1].drawing == d, "a outra chave que dividia o desenho não muda");
    GpPoint* old = gpt_edit_points(d);
    CHECK(!memcmp(old, before, sizeof *old * (size_t)points), "nem o passo guardado");
    free(old);

    // a still mouse changes nothing (nothing to upload again)
    uint64_t r_now = now->revision, r_bk = now->blocks[0]->revision;
    CHECK(gp_edit_xform_set(&x, &s, &xf) && g->layers[GPE_BASE].frames[0].drawing == now && now->revision == r_now &&
              now->blocks[0]->revision == r_bk && now != d,
          "a mesma transformação não renova nada");

    // 100 steps and back to the start: the snapshot bit for bit; no drift on the way
    for (int i = 0; i < 100; i++) {
        float t = (float)(i + 1) / 100.0f;
        mat4 step_xf = gpt_edit_about(c, mat4_rot_axis(v3(0, 1, 0), 3.0f * t), v3(t, -t, 2.0f * t));
        gp_edit_xform_set(&x, &s, &step_xf);
    }
    gp_edit_xform_set(&x, &s, &xf);
    GpPoint* again = gpt_edit_points(g->layers[GPE_BASE].frames[0].drawing);
    CHECK(!memcmp(again, after, sizeof *again * (size_t)points), "sem deriva depois de 100 passos");
    free(again);
    free(after);
    mat4 id = mat4_identity();
    CHECK(gp_edit_xform_set(&x, &s, &id) && g->layers[GPE_BASE].frames[0].drawing == d, "voltar ao começo");
    again = gpt_edit_points(g->layers[GPE_BASE].frames[0].drawing);
    CHECK(!memcmp(again, before, sizeof *again * (size_t)points), "= instantâneo bit a bit");
    free(again);

    // cancel: exactly as it was
    gp_edit_xform_set(&x, &s, &xf);
    CHECK(g->layers[GPE_BASE].frames[0].drawing != d, "mexe de novo");
    gp_edit_xform_end(&x, &s, false);
    CHECK(!x.active && !x.before.count && g->layers[GPE_BASE].frames[0].drawing == d && d->revision == rev &&
              d->blocks[0]->revision == rev0,
          "cancelar devolve o mesmo desenho");
    again = gpt_edit_points(d);
    CHECK(!memcmp(again, before, sizeof *again * (size_t)points), "cancelar: bit a bit");
    free(again);

    // confirm: the data stays; the step from before brings the old back
    CHECK(gp_edit_xform_begin(&x, &s, o, 4) && gp_edit_xform_set(&x, &s, &xf), "de novo");
    gp_edit_xform_end(&x, &s, true);
    CHECK(!x.active && !x.before.count && g->layers[GPE_BASE].frames[0].drawing != d, "confirmar fica");
    again = gpt_edit_points(g->layers[GPE_BASE].frames[0].drawing);
    CHECK(v3_len(v3_sub(again[0].co, before[0].co)) > 0.01f, "movido");
    free(again);
    gp_edit_xform_end(&x, &s, false); // ended: nothing
    CHECK(gp_undo_restore(&step, &s), "desfazer");
    g = object_gpencil(&s, &s.objects[o]);
    CHECK(g->layers[GPE_BASE].frames[0].drawing == d, "o desfazer traz o desenho de antes");

    // an object whose matrix has no inverse
    s.objects[o].scale = v3(1, 0, 1);
    scene_update_world(&s);
    CHECK(!gp_edit_xform_begin(&x, &s, o, 4) && !x.active, "escala zero não começa");
    CHECK(!gp_edit_xform_begin(&x, &s, -1, 4) && !x.active, "objeto inválido");
    free(before);
    gp_undo_free(&step);
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos");
}

// A transformed block keeps its fill triangles (an affine map keeps a polygon's triangulation): nothing clipped again
static void test_gpencil_edit_xform_fill(void) {
    printf("grease pencil: modo edição, o preenchimento acompanha\n");
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    static Scene s;
    int o = -1;
    GpData* g = gpt_edit_scene(&s, &o);
    GpDrawing* d = g->layers[GPE_BASE].frames[0].drawing;
    GpBlock* was = d->blocks[0];
    const uint32_t* tris = NULL;
    int count = gp_block_fill(was, 1, &tris);
    CHECK(count == 3, "triângulos: %d", count);
    gp_edit_select_all(&s, o, 4, 0);
    GpEditXform x;
    CHECK(gp_edit_xform_begin(&x, &s, o, 4), "começa");
    mat4 xf = gpt_edit_about(v3(0, 0, 0), mat4_rot_axis(v3(0, 1, 0), 0.7f), v3(1, 0, 2));
    CHECK(gp_edit_xform_set(&x, &s, &xf), "aplica");
    GpBlock* now = g->layers[GPE_BASE].frames[0].drawing->blocks[0];
    CHECK(now != was && now->fill_state && now->fill_state[1] == was->fill_state[1] && now->fill_state[0] == GP_FILL_NONE &&
              !memcmp(now->fill_tris + 3 * now->fill_first[1], tris, sizeof *tris * 3 * (size_t)count),
          "o bloco novo leva os triângulos feitos");
    const uint32_t* t2 = NULL;
    CHECK(gp_block_fill(now, 0, &t2) == 3 && gp_block_fill(now, 1, &t2) == 3, "e faz os que faltam");
    gp_edit_xform_end(&x, &s, false);
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos");
}

// The modal's transform: G moves in the view's plane through the pivot (the drawing's plane seen from the front), R turns
// about the view's axis, S scales from the pivot, X keeps one axis
static void test_gpencil_edit_modal(void) {
    printf("grease pencil: modo edição, transformação do modal\n");
    static View3D v;
    gpt_px_view(&v);
    vec3 pivot = v3(0.5f, 0.0f, 0.25f), p = v3(1.0f, 0.0f, 0.25f);
    float px = 0, py = 0, qx = 0, qy = 0;
    view3d_project(&v, pivot, &px, &py);
    view3d_project(&v, p, &qx, &qy);
    float mx = qx, my = qy;
    view3d_modal_begin(&v, MODAL_GRAB, pivot, mx, my);
    view3d_modal_compute(&v, mx, my, false);
    mat4 xf = gp_edit_modal_xf(&v), id = mat4_identity();
    CHECK(!memcmp(&xf, &id, sizeof xf), "sem mover: a identidade exata");
    view3d_modal_compute(&v, mx + 40.0f, my - 25.0f, false);
    xf = gp_edit_modal_xf(&v);
    vec3 q = mat4_mul_point(xf, p);
    float ax = 0, ay = 0;
    view3d_project(&v, q, &ax, &ay);
    CHECK(fabsf(q.y - p.y) < 1e-5f && fabsf(ax - qx - 40.0f) < 0.05f && fabsf(ay - qy + 25.0f) < 0.05f,
          "G: no plano da vista, junto do ponteiro: %g, %g %g", q.y, ax - qx, ay - qy);
    view3d_modal_toggle_axis(&v, 0);
    view3d_modal_compute(&v, mx + 40.0f, my - 25.0f, false);
    q = mat4_mul_point(gp_edit_modal_xf(&v), p);
    CHECK(q.x > p.x + 0.01f && fabsf(q.y - p.y) < 1e-5f && fabsf(q.z - p.z) < 1e-5f, "G X: só X: %g %g %g", q.x, q.y, q.z);
    view3d_modal_finish(&v);

    view3d_modal_begin(&v, MODAL_ROTATE, pivot, mx, my);
    view3d_modal_compute(&v, px, py - (qx - px), false); // a quarter turn up on screen
    q = mat4_mul_point(gp_edit_modal_xf(&v), p);
    CHECK(v3_len(v3_sub(q, v3(0.5f, 0.0f, 0.75f))) < 1e-3f, "R: em torno do pivô, no plano da vista: %g %g %g", q.x, q.y, q.z);
    CHECK(v3_len(v3_sub(mat4_mul_point(gp_edit_modal_xf(&v), pivot), pivot)) < 1e-5f, "o pivô fica");
    view3d_modal_finish(&v);

    view3d_modal_begin(&v, MODAL_SCALE, pivot, mx, my);
    view3d_modal_compute(&v, px + 2.0f * (qx - px), py, false);
    q = mat4_mul_point(gp_edit_modal_xf(&v), p);
    CHECK(v3_len(v3_sub(q, v3(1.5f, 0.0f, 0.25f))) < 1e-3f, "S: o dobro a partir do pivô: %g %g %g", q.x, q.y, q.z);
    view3d_modal_finish(&v);
}

// --- Delete, duplicate, material (slice M3) ---------------------------------------------------------------------------

// Strokes 0 and 2 of the base layer, the one of "top" and one of "locked" (locked after it) selected; 400 more lines in
// the base layer (several blocks) and another keyframe sharing its drawing
static GpData* gpt_edit_m3_scene(Scene* s, int* o) {
    GpData* g = gpt_edit_scene(s, o);
    GpDrawing* d = g->layers[GPE_BASE].frames[0].drawing;
    for (int k = 0; k < 400; k++) gpt_edit_line(d, -1.0f, 1.0f, 2.0f + 0.01f * (float)k, 0);
    GpStroke* st = gp_drawing_stroke_mut(d, 0, NULL);
    st->softness = 0.25f, st->fill_opacity = 0.5f, st->cyclic = 1, st->cap_start = GP_CAP_FLAT;
    g->layers[GPE_LOCKED].lock = false;
    static const int pick[4][2] = { { GPE_BASE, 0 }, { GPE_BASE, 2 }, { GPE_TOP, 0 }, { GPE_LOCKED, 0 } };
    for (int i = 0; i < 4; i++)
        gp_drawing_sel_set(gp_frame_drawing_sel_mutable(&g->layers[pick[i][0]].frames[0]), pick[i][1], true);
    g->layers[GPE_LOCKED].lock = true;
    gp_layer_frame_insert(&g->layers[GPE_BASE], 20, GP_KEY_KEYFRAME, g->layers[GPE_BASE].frames[0].drawing);
    return g;
}

// The drawing's strokes as they are: settings (first aside) and points
static bool gpt_edit_same_stroke(const GpDrawing* a, int i, const GpDrawing* b, int k) {
    const GpPoint *p = NULL, *q = NULL;
    const GpStroke *x = gp_drawing_stroke(a, i, &p), *y = gp_drawing_stroke(b, k, &q);
    if (!x || !y) return false;
    GpStroke u = *x, w = *y;
    u.first = w.first = 0;
    return !memcmp(&u, &w, sizeof u) && !memcmp(p, q, sizeof *p * (size_t)u.count);
}

static void test_gpencil_edit_delete(void) {
    printf("grease pencil: modo edição, excluir\n");
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    static Scene s;
    int o = -1;
    GpData* g = gpt_edit_m3_scene(&s, &o);
    GpDrawing* d = g->layers[GPE_BASE].frames[0].drawing;
    GpDrawing* top = g->layers[GPE_TOP].frames[0].drawing;
    GpDrawing* locked = g->layers[GPE_LOCKED].frames[0].drawing;
    int n = d->stroke_count, blocks = d->block_count;
    GpBlock* last = d->blocks[blocks - 1];
    uint64_t last_rev = last->revision;
    GpUndo u = { 0 };
    CHECK(gp_undo_capture(&u, &s), "o passo de antes");
    int gone = gp_edit_delete_selected(&s, o, 4);
    CHECK(gone == 3, "excluídos: %d", gone);
    const GpDrawing* now = g->layers[GPE_BASE].frames[0].drawing;
    CHECK(now != d && now->stroke_count == n - 2 && !now->sel_count && gpt_edit_same_stroke(now, 0, d, 1) &&
              gpt_edit_same_stroke(now, 1, d, 3),
          "ficam os outros, em ordem: %d", now->stroke_count);
    CHECK(now->block_count == blocks && now->blocks[blocks - 1] == last && last->revision == last_rev,
          "bloco sem excluído: mesmo ponteiro e revision");
    CHECK(g->layers[GPE_TOP].frames[0].drawing->stroke_count == 0 && g->layers[GPE_TOP].frame_count == 1,
          "a chave que ficou vazia continua (em branco)");
    CHECK(g->layers[GPE_LOCKED].frames[0].drawing == locked && locked->sel_count == 1, "camada travada fora");
    CHECK(g->layers[GPE_BASE].frames[1].drawing == d && d->stroke_count == n && d->sel_count == 2, "copy on write");
    CHECK(top->stroke_count == 1, "o desenho do passo guardado fica");
    GpDrawing* after = g->layers[GPE_BASE].frames[0].drawing;
    uint64_t rev = after->revision;
    CHECK(gp_edit_delete_selected(&s, o, 4) == 0 && g->layers[GPE_BASE].frames[0].drawing == after && after->revision == rev,
          "sem seleção: nada muda");
    CHECK(gp_edit_delete_selected(&s, -1, 4) == 0, "objeto inválido");
    CHECK(gp_undo_restore(&u, &s), "um desfazer");
    g = object_gpencil(&s, &s.objects[o]);
    CHECK(g->layers[GPE_BASE].frames[0].drawing == d && g->layers[GPE_TOP].frames[0].drawing == top &&
              gp_edit_selected_count(&s, o, 4) == 3,
          "traz tudo, com a seleção");
    gp_undo_free(&u);
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos");
}

static void test_gpencil_edit_duplicate(void) {
    printf("grease pencil: modo edição, duplicar\n");
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    static Scene s;
    int o = -1;
    GpData* g = gpt_edit_m3_scene(&s, &o);
    GpDrawing* d = g->layers[GPE_BASE].frames[0].drawing;
    GpDrawing* locked = g->layers[GPE_LOCKED].frames[0].drawing;
    int n = d->stroke_count, blocks = d->block_count, points = d->point_count;
    GpUndo u = { 0 };
    CHECK(gp_undo_capture(&u, &s), "o passo de antes");
    int made = gp_edit_duplicate_selected(&s, o, 4);
    CHECK(made == 3, "cópias: %d", made);
    GpDrawing* now = g->layers[GPE_BASE].frames[0].drawing;
    CHECK(now != d && now->stroke_count == n + 2 && now->point_count == points + 10, "no fim do desenho: %d",
          now->stroke_count);
    CHECK(gpt_edit_same_stroke(now, n, d, 0) && gpt_edit_same_stroke(now, n + 1, d, 2),
          "mesmos ajustes e pontos, na ordem");
    CHECK(gpt_edit_same_stroke(now, 0, d, 0) && gpt_edit_same_stroke(now, 2, d, 2), "os originais ficam");
    CHECK(now->sel_count == 2 && gp_drawing_sel_get(now, n) && gp_drawing_sel_get(now, n + 1) &&
              !gp_drawing_sel_get(now, 0) && !gp_drawing_sel_get(now, 2),
          "as cópias selecionadas, os originais não");
    bool same = true;
    for (int b = 0; b < blocks - 1; b++) same &= now->blocks[b] == d->blocks[b];
    CHECK(same, "os blocos de antes continuam compartilhados");
    const GpDrawing* top = g->layers[GPE_TOP].frames[0].drawing;
    CHECK(top->stroke_count == 2 && top->sel_count == 1 && gp_drawing_sel_get(top, 1), "cada camada no próprio desenho");
    CHECK(g->layers[GPE_LOCKED].frames[0].drawing == locked && locked->stroke_count == 1, "camada travada fora");
    CHECK(g->layers[GPE_BASE].frames[1].drawing == d && d->stroke_count == n && d->sel_count == 2, "copy on write");

    // the move that follows takes the copies alone; cancelled, they stay on top of the originals
    GpEditXform x;
    CHECK(gp_edit_xform_begin(&x, &s, o, 4), "mover começa");
    mat4 xf = mat4_translate(v3(0, 0, 3));
    CHECK(gp_edit_xform_set(&x, &s, &xf), "move");
    const GpDrawing* moved = g->layers[GPE_BASE].frames[0].drawing;
    CHECK(gpt_edit_same_stroke(moved, 0, d, 0) && !gpt_edit_same_stroke(moved, n, d, 0), "só as cópias andam");
    gp_edit_xform_end(&x, &s, false);
    moved = g->layers[GPE_BASE].frames[0].drawing;
    CHECK(moved->stroke_count == n + 2 && gpt_edit_same_stroke(moved, n, d, 0), "cancelado: cópias no lugar");
    CHECK(gp_undo_restore(&u, &s), "um desfazer");
    g = object_gpencil(&s, &s.objects[o]);
    CHECK(g->layers[GPE_BASE].frames[0].drawing == d && gp_edit_selected_count(&s, o, 4) == 3, "tira as cópias");
    gp_edit_select_all(&s, o, 4, 1);
    d = g->layers[GPE_BASE].frames[0].drawing;
    CHECK(gp_edit_duplicate_selected(&s, o, 4) == 0 && g->layers[GPE_BASE].frames[0].drawing == d, "sem seleção: nada");
    CHECK(gp_edit_duplicate_selected(&s, 99, 4) == 0, "objeto inválido");
    gp_undo_free(&u);
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos");

    // gp_drawing_append_stroke with the settings and points of the drawing itself (its exclusive last block grows under
    // them), and past a block's limit
    GpDrawing* a = gp_drawing_new();
    static GpPoint pt[300];
    memset(pt, 0, sizeof pt);
    for (int i = 0; i < 300; i++) pt[i].co = v3((float)i, 0, 0), pt[i].radius = 0.01f, pt[i].opacity = 1.0f;
    gp_drawing_add_stroke(a, pt, 300, 2, true);
    bool ok = true;
    int added = 0;
    for (int k = 0; k < 120; k++) {
        const GpPoint* p = NULL;
        const GpStroke* st = gp_drawing_stroke(a, a->stroke_count - 1, &p);
        if (!st) break;
        int at = gp_drawing_append_stroke(a, st, p, st->count);
        if (at < 0) break;
        added += at == k + 1;
        ok &= gpt_edit_same_stroke(a, at, a, 0);
    }
    CHECK(added == 120 && ok && a->point_count == 121 * 300 && a->block_count > 1, "anexar de si mesmo: %d, %d blocos", added,
          a->block_count);
    CHECK(gp_drawing_append_stroke(a, NULL, pt, 3) < 0, "sem modelo recusa");
    gp_drawing_release(a);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos");
}

static void test_gpencil_edit_material(void) {
    printf("grease pencil: modo edição, atribuir material\n");
    int live0 = gp_debug_live_drawings(), blocks0 = gp_debug_live_blocks();
    static Scene s;
    int o = -1;
    GpData* g = gpt_edit_m3_scene(&s, &o);
    GpDrawing* d = g->layers[GPE_BASE].frames[0].drawing;
    GpDrawing* locked = g->layers[GPE_LOCKED].frames[0].drawing;
    int blocks = d->block_count;
    GpBlock* last = d->blocks[blocks - 1];
    const uint32_t* tris = NULL;
    int count = gp_block_fill(d->blocks[0], 1, &tris);
    GpUndo u = { 0 };
    CHECK(gp_undo_capture(&u, &s), "o passo de antes");
    CHECK(gp_edit_set_material_selected(&s, o, 4, -1) == 0 &&
              gp_edit_set_material_selected(&s, o, 4, s.objects[o].slot_count) == 0 &&
              g->layers[GPE_BASE].frames[0].drawing == d,
          "slot inválido recusa");
    int changed = gp_edit_set_material_selected(&s, o, 4, 1); // base 2 already had it
    CHECK(changed == 2, "mudaram: %d", changed);
    GpDrawing* now = g->layers[GPE_BASE].frames[0].drawing;
    CHECK(now != d && now->revision != d->revision && now->blocks[0] != d->blocks[0] &&
              now->blocks[0]->revision != d->blocks[0]->revision && now->blocks[blocks - 1] == last,
          "só o bloco mudado é refeito");
    CHECK(gp_drawing_stroke(now, 0, NULL)->mat == 1 && gp_drawing_stroke(now, 1, NULL)->mat == 0 &&
              gp_drawing_stroke(now, 2, NULL)->mat == 1 &&
              gp_drawing_stroke(g->layers[GPE_TOP].frames[0].drawing, 0, NULL)->mat == 1,
          "os selecionados, e só eles");
    CHECK(now->sel_count == 2 && gp_drawing_sel_get(now, 0) && gp_drawing_sel_get(now, 2), "a seleção fica");
    CHECK(!memcmp(now->blocks[0]->points, d->blocks[0]->points, sizeof(GpPoint) * (size_t)d->blocks[0]->point_count),
          "pontos iguais");
    CHECK(now->blocks[0]->fill_state && now->blocks[0]->fill_state[1] == d->blocks[0]->fill_state[1] && count == 3,
          "os triângulos do preenchimento vão junto");
    CHECK(gp_drawing_stroke(d, 0, NULL)->mat == 0 && g->layers[GPE_BASE].frames[1].drawing == d &&
              g->layers[GPE_LOCKED].frames[0].drawing == locked,
          "copy on write; travada fora");
    CHECK(gp_edit_set_material_selected(&s, o, 4, 1) == 0 && g->layers[GPE_BASE].frames[0].drawing == now,
          "já têm: nada muda");
    CHECK(gp_undo_restore(&u, &s), "um desfazer");
    g = object_gpencil(&s, &s.objects[o]);
    CHECK(g->layers[GPE_BASE].frames[0].drawing == d, "volta");
    gp_undo_free(&u);
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0 && gp_debug_live_blocks() == blocks0, "vivos");
}

static void test_gpencil_edit(void) {
    test_gpencil_edit_delete();
    test_gpencil_edit_duplicate();
    test_gpencil_edit_material();
    test_gpencil_edit_xform();
    test_gpencil_edit_xform_fill();
    test_gpencil_edit_modal();
    test_gpencil_edit_select();
    test_gpencil_edit_memory();
    test_gpencil_edit_writers();
    test_gpencil_edit_keys();
}

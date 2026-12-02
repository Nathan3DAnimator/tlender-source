// Grease Pencil keys in the Timeline and the Dope Sheet (gpencil_timeline.h). Included by test_gpencil.c.
#include "gpencil_timeline.h"

// The layer's frames as "1 5 9*" (* selected)
static const char* gpt_keys(const GpData* g, int layer, char* out, size_t cap) {
    out[0] = 0;
    const GpLayer* l = &g->layers[layer];
    for (int i = 0; i < l->frame_count; i++) {
        size_t n = strlen(out);
        snprintf(out + n, cap - n, "%s%d%s", i ? " " : "", l->frames[i].frame, l->frames[i].select ? "*" : "");
    }
    return out;
}

#define GPT_KEYS(obj, layer, want)                                                                                          \
    do {                                                                                                                    \
        char got_[128];                                                                                                     \
        gpt_keys(object_gpencil_c(&s, &s.objects[obj]), layer, got_, sizeof got_);                                          \
        CHECK(strcmp(got_, want) == 0, "chaves: \"%s\" (esperado \"%s\")", got_, want);                                     \
    } while (0)

static void test_gpencil_timeline(void) {
    printf("grease pencil: linha do tempo e Dope Sheet\n");
    int live0 = gp_debug_live_drawings();
    static Scene s;
    scene_init_empty(&s);
    int a = scene_add_gpencil(&s, v3(0, 0, 0)), b = scene_add_gpencil(&s, v3(1, 0, 0));
    GpData* ga = object_gpencil(&s, &s.objects[a]);
    GpData* gb = object_gpencil(&s, &s.objects[b]);
    gp_layer_add(ga, "Cima");
    for (int f = 1; f <= 9; f += 4) gp_layer_frame_insert(&ga->layers[0], f, GP_KEY_KEYFRAME, NULL);
    gp_layer_frame_insert(&ga->layers[1], 5, GP_KEY_KEYFRAME, NULL);
    gp_layer_frame_insert(&gb->layers[0], 3, GP_KEY_KEYFRAME, NULL);
    s.objects[a].selected = true;
    s.objects[b].selected = false;
    AnimFilter f = { true, -1, false, -1, false, NULL }; // the Timeline's: selected objects

    // which objects and rows an editor shows (top layer first, as Blender)
    CHECK(gp_anim_object_shown(&s, a, &f) && !gp_anim_object_shown(&s, b, &f), "só os selecionados");
    GpAnimRow rows[16];
    int n = gp_anim_rows(&s, &f, rows, 16);
    CHECK(n == 3 && rows[0].object == a && rows[0].layer == -1 && rows[1].layer == 1 && rows[2].layer == 0,
          "linhas: %d", n);
    AnimFilter all = f;
    all.selected_only = false;
    CHECK(gp_anim_rows(&s, &all, rows, 16) == 5 && gp_anim_rows(&s, &all, rows, 2) == 2, "todas / limite");
    AnimFilter x = all;
    x.shape_keys = true;
    CHECK(!gp_anim_rows(&s, &x, rows, 16), "Editor de shape keys sem Grease Pencil");
    x = all;
    x.object = a, x.all_bones = true;
    CHECK(!gp_anim_rows(&s, &x, rows, 16), "Editor de action sem Grease Pencil");

    // selection: on a frame, extend, box, side, all / invert
    CHECK(gp_anim_select_at(&s, &f, 5, false) && gp_anim_selected_count(&s, &f) == 2, "clique no quadro");
    GPT_KEYS(a, 0, "1 5* 9");
    GPT_KEYS(a, 1, "5*");
    GPT_KEYS(b, 0, "3");
    CHECK(!gp_anim_select_at(&s, &f, 7, true) && gp_anim_selected_count(&s, &f) == 2, "quadro sem chave, somando");
    gp_anim_box(&s, &f, 10, 8, 1);
    GPT_KEYS(a, 0, "1 5* 9*");
    gp_anim_box(&s, &f, 4, 6, 2);
    GPT_KEYS(a, 0, "1 5 9*");
    gp_anim_box(&s, &f, 0, 2, 0);
    GPT_KEYS(a, 0, "1* 5 9");
    gp_anim_select_side(&s, &f, 5, true, false);
    GPT_KEYS(a, 0, "1 5* 9*");
    gp_anim_select_all(&s, &f, 2);
    GPT_KEYS(a, 0, "1* 5 9");
    gp_anim_select_all(&s, &f, 1);
    CHECK(!gp_anim_selected_count(&s, &all), "nada");
    GpAnimRow row = { a, 1 };
    gp_anim_row_select(&s, &row, 0, 100, true);
    CHECK(gp_anim_selected_count(&s, &all) == 1, "só a linha da camada");
    row.layer = -1;
    gp_anim_row_select(&s, &row, 5, 5, true);
    GPT_KEYS(a, 0, "1 5* 9");
    gp_anim_row_select(&s, &row, 0, 100, false);

    float next = 0;
    CHECK(gp_anim_adjacent_key(&s, &f, 1, 1, &next) && next == 5, "próxima chave: %g", next);
    CHECK(gp_anim_adjacent_key(&s, &all, 5, -1, &next) && next == 3, "chave anterior: %g", next);
    CHECK(!gp_anim_adjacent_key(&s, &f, 9, 1, &next), "sem próxima");

    // move: onto an unselected key it replaces it; a drag that passes over one does not
    gp_anim_row_select(&s, &(GpAnimRow){ a, 0 }, 1, 1, true);
    GpDrawing* moved = ga->layers[0].frames[0].drawing;
    GpKeyDrag drag;
    memset(&drag, 0, sizeof drag);
    CHECK(gp_anim_drag_begin(&drag, &s, &f), "arrasto");
    CHECK(gp_anim_drag_set(&drag, &s, &f, 4) && !gp_anim_drag_set(&drag, &s, &f, 4), "passo");
    GPT_KEYS(a, 0, "5* 9");
    gp_anim_drag_set(&drag, &s, &f, 11);
    GPT_KEYS(a, 0, "5 9 12*");
    ga = object_gpencil(&s, &s.objects[a]);
    CHECK(ga->layers[0].frames[2].drawing == moved, "o desenho vai com a chave");
    gp_anim_drag_set(&drag, &s, &f, 0);
    GPT_KEYS(a, 0, "1* 5 9");
    gp_anim_drag_set(&drag, &s, &f, 4);
    gp_anim_drag_end(&drag);
    GPT_KEYS(a, 0, "5* 9");
    CHECK(gp_anim_move_selected(&s, &f, -2) == 1, "mover de uma vez");
    GPT_KEYS(a, 0, "3* 9");
    gp_anim_select_all(&s, &f, 1);
    CHECK(!gp_anim_drag_begin(&drag, &s, &f) && !gp_anim_drag_set(&drag, &s, &f, 3), "sem seleção não há arrasto");

    // locked layer: selectable, but not moved, retyped or deleted
    ga = object_gpencil(&s, &s.objects[a]);
    ga->layers[0].lock = true;
    gp_anim_select_all(&s, &f, 0);
    CHECK(gp_anim_selected_count(&s, &f) == 3, "seleciona a travada");
    CHECK(gp_anim_move_selected(&s, &f, 1) == 1, "só a destravada move");
    GPT_KEYS(a, 0, "3* 9*");
    GPT_KEYS(a, 1, "6*");
    uint32_t rev = ga->settings_rev;
    CHECK(gp_anim_set_type_selected(&s, &f, KEYTYPE_EXTREME) == 1 && ga->layers[1].frames[0].key_type == GP_KEY_EXTREME &&
              ga->layers[0].frames[0].key_type == GP_KEY_KEYFRAME && ga->settings_rev != rev,
          "tipo de chave");
    for (int t = 0; t < KEYTYPE_GENERATED; t++)
        CHECK(gp_anim_keytype_of(gp_anim_keytype_to(t)) == t, "tipo %d ida e volta", t);
    CHECK(gp_anim_delete_selected(&s, &f) == 1 && !ga->layers[1].frame_count && ga->layers[0].frame_count == 2, "apagar");
    ga->layers[0].lock = false;
    CHECK(gp_anim_delete_selected(&s, &f) == 2 && !ga->layers[0].frame_count, "apagar destravada");

    // a shared slot (Alt+D) is visited once: the keys move once
    for (int i = 0; i < s.object_count; i++) s.objects[i].selected = i == b;
    s.active = b;
    CHECK(scene_duplicate_selected_ex(&s, true) == 1, "duplicar ligado");
    int c = s.object_count - 1;
    CHECK(c > b && s.objects[c].gpencil == s.objects[b].gpencil, "ligado");
    if (c > b) {
        s.objects[b].selected = s.objects[c].selected = true;
        s.objects[a].selected = false;
        CHECK(gp_anim_rows(&s, &f, rows, 16) == 2, "uma vez só");
        gp_anim_select_all(&s, &f, 0);
        CHECK(gp_anim_move_selected(&s, &f, 2) == 1, "move uma vez");
        GPT_KEYS(b, 0, "5*");
    }
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0, "desenhos vivos: %d", gp_debug_live_drawings() - live0);
}

static void gpt_stroke(GpData* g, int layer, int frame, int points) {
    GpFrame* k = &g->layers[layer].frames[gp_layer_frame_find(&g->layers[layer], frame)];
    GpDrawing* d = gp_frame_drawing_mutable(k);
    GpPoint p[16];
    int n = points < 16 ? points : 16;
    for (int i = 0; i < n; i++) p[i] = (GpPoint){ v3((float)i, 0, 0), 0.1f, 1.0f };
    gp_drawing_add_stroke(d, p, n, 0, false);
}

static GpDrawing* gpt_key_at(const Scene* s, int object, int layer, int frame) {
    const GpData* g = object_gpencil_c(s, &s->objects[object]);
    int i = gp_layer_frame_find(&g->layers[layer], frame);
    return i < 0 ? NULL : g->layers[layer].frames[i].drawing;
}

// Onda 4, slice K1: Shift+D, Ctrl+C, Ctrl+V
static void test_gpencil_timeline_clipboard(void) {
    printf("grease pencil: duplicar, copiar e colar chaves\n");
    gp_anim_clipboard_clear();
    int live0 = gp_debug_live_drawings();
    static Scene s;
    scene_init_empty(&s);
    int a = scene_add_gpencil(&s, v3(0, 0, 0));
    GpData* ga = object_gpencil(&s, &s.objects[a]);
    gp_layer_add(ga, "Cima");
    for (int fr = 1; fr <= 9; fr += 4) {
        gp_layer_frame_insert(&ga->layers[0], fr, GP_KEY_KEYFRAME, NULL);
        gpt_stroke(ga, 0, fr, 3 + fr);
    }
    s.objects[a].selected = true;
    s.active = a;
    AnimFilter f = { true, -1, false, -1, false, NULL };

    // Shift+D: the copy shares the drawing; delta 0 changes nothing
    GpKeyDrag d;
    memset(&d, 0, sizeof d);
    CHECK(!gp_anim_duplicate_begin(&d, &s, &f), "sem seleção não duplica");
    gp_anim_row_select(&s, &(GpAnimRow){ a, 0 }, 1, 1, true);
    GpDrawing* d1 = gpt_key_at(&s, a, 0, 1);
    GpDrawing* d5 = gpt_key_at(&s, a, 0, 5);
    int64_t cap0 = gp_debug_point_cap();
    CHECK(gp_anim_duplicate_begin(&d, &s, &f) && d.duplicate, "começa");
    CHECK(!gp_anim_drag_set(&d, &s, &f, 0), "delta 0");
    GPT_KEYS(a, 0, "1* 5 9");
    CHECK(gp_anim_drag_set(&d, &s, &f, 3), "+3");
    GPT_KEYS(a, 0, "1 4* 5 9");
    CHECK(gpt_key_at(&s, a, 0, 4) == d1 && gpt_key_at(&s, a, 0, 1) == d1, "mesmo desenho");
    gp_anim_drag_set(&d, &s, &f, 4); // lands on the unselected 5: replaces it
    GPT_KEYS(a, 0, "1 5* 9");
    CHECK(gpt_key_at(&s, a, 0, 5) == d1, "a cópia troca a não selecionada");
    gp_anim_drag_set(&d, &s, &f, 3); // passed over it: the 5 is back
    CHECK(gpt_key_at(&s, a, 0, 5) == d5, "passar por cima não destrói");
    gp_anim_drag_set(&d, &s, &f, 0); // cancel
    gp_anim_drag_end(&d);
    GPT_KEYS(a, 0, "1* 5 9");
    CHECK(d1->refcount == 1 && gp_debug_point_cap() == cap0, "cancelado: refcount %d", d1->refcount);
    gp_anim_duplicate_begin(&d, &s, &f);
    gp_anim_drag_set(&d, &s, &f, 3);
    gp_anim_drag_end(&d);
    CHECK(gpt_key_at(&s, a, 0, 4) == d1 && d1->refcount == 2 && gp_debug_point_cap() == cap0, "refcount %d", d1->refcount);

    // a copy onto a selected original: that original's own copy still carries its drawing
    gp_anim_select_all(&s, &f, 1);
    gp_anim_row_select(&s, &(GpAnimRow){ a, 0 }, 5, 9, true);
    GpDrawing* d9 = gpt_key_at(&s, a, 0, 9);
    d5 = gpt_key_at(&s, a, 0, 5);
    gp_anim_duplicate_begin(&d, &s, &f);
    gp_anim_drag_set(&d, &s, &f, 4);
    gp_anim_drag_end(&d);
    GPT_KEYS(a, 0, "1 4 5 9* 13*");
    CHECK(gpt_key_at(&s, a, 0, 9) == d5 && gpt_key_at(&s, a, 0, 13) == d9, "originais lidos antes de trocar");

    // locked layer: never duplicated into; copying it is a read
    ga = object_gpencil(&s, &s.objects[a]);
    ga->layers[0].lock = true;
    CHECK(gp_anim_duplicate_begin(&d, &s, &f), "travada selecionada");
    gp_anim_drag_set(&d, &s, &f, 2);
    gp_anim_drag_end(&d);
    GPT_KEYS(a, 0, "1 4 5 9* 13*");
    CHECK(gp_anim_clipboard_empty(), "vazia");
    int refs = d9->refcount;
    CHECK(gp_anim_copy(&s, &f) == 2 && !gp_anim_clipboard_empty() && d9->refcount == refs + 1, "copia 2 (travada)");
    gp_anim_select_all(&s, &f, 1);
    CHECK(gp_anim_copy(&s, &f) == 0 && !gp_anim_clipboard_empty(), "nada selecionado: fica como estava");
    int skipped = -1;
    ga = object_gpencil(&s, &s.objects[a]);
    CHECK(ga->layer_active == 1 && gp_anim_paste(&s, &f, 20, &skipped) == 2 && !skipped, "vai à ativa");
    GPT_KEYS(a, 1, "20 24");
    GPT_KEYS(a, 0, "1 4 5 9 13");
    gp_anim_clipboard_clear();
    CHECK(d9->refcount == refs + 1 && gp_anim_clipboard_empty(), "clear solta: %d", d9->refcount);
    skipped = -1;
    CHECK(gp_anim_paste(&s, &f, 20, &skipped) == 0 && !skipped, "colar vazio");
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0, "desenhos vivos: %d", gp_debug_live_drawings() - live0);

    // one copied layer goes to the ACTIVE layer, even when another has its name; a locked active layer is skipped
    scene_init_empty(&s);
    a = scene_add_gpencil(&s, v3(0, 0, 0));
    ga = object_gpencil(&s, &s.objects[a]);
    gp_layer_add(ga, "Cima");
    gp_layer_frame_insert(&ga->layers[0], 3, GP_KEY_EXTREME, NULL);
    gp_layer_frame_insert(&ga->layers[0], 7, GP_KEY_KEYFRAME, NULL);
    gp_layer_frame_insert(&ga->layers[1], 22, GP_KEY_KEYFRAME, NULL);
    s.objects[a].selected = true;
    s.active = a;
    gp_anim_row_select(&s, &(GpAnimRow){ a, 0 }, 0, 100, true);
    d1 = gpt_key_at(&s, a, 0, 3);
    CHECK(gp_anim_copy(&s, &f) == 2, "copia");
    gp_anim_select_all(&s, &f, 1);
    gp_anim_row_select(&s, &(GpAnimRow){ a, 1 }, 22, 22, true);
    ga->layer_active = 1;
    cap0 = gp_debug_point_cap();
    CHECK(gp_anim_paste(&s, &f, 18, &skipped) == 2 && !skipped, "cola na ativa");
    GPT_KEYS(a, 0, "3 7");
    GPT_KEYS(a, 1, "18 22"); // spacing 4; the selected 22 was replaced: pasted keys come unselected
    ga = object_gpencil(&s, &s.objects[a]);
    CHECK(gpt_key_at(&s, a, 1, 18) == d1 && ga->layers[1].frames[0].key_type == GP_KEY_EXTREME && d1->refcount == 3 &&
              gp_debug_point_cap() == cap0,
          "desenho compartilhado e tipo: %d", d1->refcount);
    ga->layers[1].lock = true;
    CHECK(gp_anim_paste(&s, &f, 40, &skipped) == 0 && skipped == 1, "ativa travada: %d", skipped);
    GPT_KEYS(a, 1, "18 22");
    ga->layers[1].lock = false;

    // two or more layers: by name, in the object they came from, else in the active one
    gp_anim_select_all(&s, &f, 0);
    CHECK(gp_anim_copy(&s, &f) == 4, "duas camadas");
    int b = scene_add_gpencil(&s, v3(1, 0, 0)); // has "Layer" only
    snprintf(s.objects[b].name, sizeof s.objects[b].name, "Outro");
    s.objects[a].selected = s.objects[b].selected = true;
    s.active = b;
    CHECK(gp_anim_paste(&s, &f, 103, &skipped) == 4 && !skipped, "vai à origem mesmo com outro ativo");
    GPT_KEYS(b, 0, "");
    GPT_KEYS(a, 0, "3* 7* 103 107");
    GPT_KEYS(a, 1, "18* 22* 118 122");
    snprintf(s.objects[a].name, sizeof s.objects[a].name, "Renomeado"); // still found by the uid
    CHECK(gp_anim_paste(&s, &f, 203, &skipped) == 4 && !skipped, "por uid");
    GPT_KEYS(b, 0, "");
    s.objects[a].selected = false; // the origin not shown: the active object, by name
    CHECK(gp_anim_paste(&s, &f, 303, &skipped) == 2 && skipped == 1, "no ativo por nome: %d fora", skipped);
    GPT_KEYS(b, 0, "303 307");
    gp_anim_clipboard_clear();
    scene_clear(&s);

    // copying only F-curve keys clears the Grease Pencil key clipboard (Ctrl+V would paste both)
    scene_init_empty(&s);
    a = scene_add_gpencil(&s, v3(0, 0, 0));
    ga = object_gpencil(&s, &s.objects[a]);
    gp_layer_frame_insert(&ga->layers[0], 2, GP_KEY_KEYFRAME, NULL);
    s.objects[a].selected = true;
    s.active = a;
    CHECK(anim_key_object(&s, a, 1.0f, KEY_LOC, s.layer_active, 0) > 0, "chave de F-curve");
    anim_keys_select_all(&s, &f, 1);
    gp_anim_select_all(&s, &f, 0);
    CHECK(gp_anim_copy_editor(&s, &f, false) == 1 && !gp_anim_clipboard_empty() && anim_clipboard_empty(), "só GP");
    gp_anim_select_all(&s, &f, 1);
    CHECK(gp_anim_copy_editor(&s, &f, false) == 0 && !gp_anim_clipboard_empty(), "nada selecionado: GP fica");
    anim_keys_select_all(&s, &f, 0);
    CHECK(gp_anim_copy_editor(&s, &f, false) > 0 && gp_anim_clipboard_empty() && !anim_clipboard_empty(),
          "só F-curve: a área do GP é limpa");
    gp_anim_select_all(&s, &f, 0);
    CHECK(gp_anim_copy_editor(&s, &f, false) > 1 && !gp_anim_clipboard_empty() && !anim_clipboard_empty(), "os dois");
    CHECK(gp_anim_copy_editor(&s, &f, true) > 0 && gp_anim_clipboard_empty(), "Editor de gráficos: só F-curve");
    anim_clipboard_free();
    gp_anim_clipboard_clear();
    scene_clear(&s);

    // 1000 keys: cost, and no point copied
    scene_init_empty(&s);
    a = scene_add_gpencil(&s, v3(0, 0, 0));
    ga = object_gpencil(&s, &s.objects[a]);
    for (int k = 0; k < 1000; k++) {
        gp_layer_frame_insert(&ga->layers[0], k * 2, GP_KEY_KEYFRAME, NULL);
        gpt_stroke(ga, 0, k * 2, 8);
    }
    s.objects[a].selected = true;
    s.active = a;
    gp_anim_select_all(&s, &f, 0);
    cap0 = gp_debug_point_cap();
    memset(&d, 0, sizeof d);
    gp_anim_duplicate_begin(&d, &s, &f);
    double drag_ms = 1e9, paste_ms = 1e9;
    for (int i = 1; i <= 21; i++) {
        double t0 = tl_time_seconds();
        gp_anim_drag_set(&d, &s, &f, 2001 + i);
        double ms = (tl_time_seconds() - t0) * 1e3;
        drag_ms = ms < drag_ms ? ms : drag_ms;
    }
    CHECK(object_gpencil_c(&s, &s.objects[a])->layers[0].frame_count == 2000, "2000 chaves");
    gp_anim_drag_set(&d, &s, &f, 0);
    gp_anim_drag_end(&d);
    CHECK(gp_anim_copy(&s, &f) == 1000, "copia 1000");
    for (int i = 0; i < 7; i++) {
        double t0 = tl_time_seconds();
        int n = gp_anim_paste(&s, &f, 5001, NULL);
        double ms = (tl_time_seconds() - t0) * 1e3;
        paste_ms = ms < paste_ms ? ms : paste_ms;
        CHECK(n == 1000, "cola 1000: %d", n);
        GpLayer* l = &object_gpencil(&s, &s.objects[a])->layers[0];
        CHECK(l->frame_count == 2000, "colado: %d chaves", l->frame_count);
        while (l->frame_count > 1000) gp_layer_frame_remove(l, l->frame_count - 1);
    }
    printf("    1000 chaves: passo do Shift+D %.3f ms, colar %.3f ms\n", drag_ms, paste_ms);
    CHECK(drag_ms <= 2.0, "passo do Shift+D: %.3f ms", drag_ms);
    CHECK(paste_ms <= 2.0, "colar: %.3f ms", paste_ms);
    CHECK(gp_debug_point_cap() == cap0, "ponto copiado");
    gp_anim_clipboard_clear();
    scene_clear(&s);
    CHECK(gp_debug_live_drawings() == live0, "desenhos vivos: %d", gp_debug_live_drawings() - live0);
}

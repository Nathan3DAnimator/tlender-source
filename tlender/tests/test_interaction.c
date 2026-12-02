// Interaction (tlender_tests interaction): Shift precision of drags, the 2D editors' navigation (Ctrl+middle zoom, the
// time axis wheel), the typed search of menus and dropdowns, the Outliner's box selection.
#include "collection.h"
#include "ui_drag.h"

// A drag of `steps` frames moving dx pixels each, Shift held from frame `shift_on` to `shift_off` (exclusive): the
// distance the dragged thing went (the virtual mouse: each frame's motion times its factor).
static float precision_run(bool number, bool shift_at_start, int steps, int shift_on, int shift_off, float dx) {
    UiPrecision p = { 0 };
    float pos = 0.0f;
    ui_precision_step(&p, false, false, number);
    for (int i = 0; i < steps; i++) {
        bool shift = (shift_at_start && i < shift_on) || (i >= shift_on && i < shift_off);
        pos += dx * ui_precision_step(&p, true, shift, number);
    }
    return pos;
}

static void test_precision(void) {
    printf("Shift de precisão (ui_precision_step)\n");
    UiPrecision p = { 0 };
    CHECK(ui_precision_step(&p, false, true, false) == 1.0f, "sem arraste, sem fator");
    // a number field: Shift whenever held (Blender's ui_numedit)
    CHECK(ui_precision_step(&p, true, true, true) == UI_PRECISION_FACTOR, "campo numérico: Shift desde o começo vale");
    ui_precision_step(&p, false, false, false);
    // a drag (G, a gizmo, a node): Shift held when it started doesn't count until it goes down again
    CHECK(ui_precision_step(&p, true, true, false) == 1.0f, "arraste: Shift segurado desde o início não vale");
    CHECK(ui_precision_step(&p, true, true, false) == 1.0f, "  nem no quadro seguinte");
    CHECK(ui_precision_step(&p, true, false, false) == 1.0f, "  soltou");
    CHECK(ui_precision_step(&p, true, true, false) == UI_PRECISION_FACTOR, "  apertou de novo: precisão");
    ui_precision_step(&p, false, false, false);
    CHECK(ui_precision_step(&p, true, false, false) == 1.0f && ui_precision_step(&p, true, true, false) == UI_PRECISION_FACTOR,
          "arraste novo: Shift apertado no meio vale na hora");
    // the distance: 10 frames of 10 px, Shift on frames 4..7: 4*10 + 3*1 + 3*10 = 73 (no jump at either end)
    float d = precision_run(false, false, 10, 4, 7, 10.0f);
    CHECK(fabsf(d - 73.0f) < 1e-4f, "10 quadros de 10 px com Shift em 3: 73 px (sem salto ao apertar nem ao soltar)");
    float dn = precision_run(true, true, 10, 5, 5, 10.0f);
    CHECK(fabsf(dn - (5 * 1.0f + 5 * 10.0f)) < 1e-4f, "campo numérico com Shift nos 5 primeiros: 55");
    float dd = precision_run(false, true, 10, 5, 5, 10.0f);
    CHECK(fabsf(dd - 100.0f) < 1e-4f, "arraste com Shift só no começo (segurado de antes): 100, sem precisão");
}

static void test_nav2d(void) {
    printf("navegação dos editores 2D (Ctrl+meio, roda no tempo)\n");
    CHECK(ui_nav_zoom_factor(20, 0, 1, false) > 1.0f && ui_nav_zoom_factor(0, -20, 1, false) > 1.0f,
          "Ctrl+meio: direita e para cima aproximam");
    CHECK(ui_nav_zoom_factor(-20, 0, 1, false) < 1.0f && ui_nav_zoom_factor(20, 0, 1, true) < 1.0f,
          "esquerda afasta, Inverter zoom troca");
    CHECK(fabsf(ui_nav_zoom_factor(10, 0, 1, false) * ui_nav_zoom_factor(-10, 0, 1, false) - 1.0f) < 1e-5f,
          "ida e volta: o mesmo zoom");
    float a = 0, b = 100;
    ui_axis_zoom(&a, &b, 30, 0.5f);
    CHECK(fabsf(a - 15) < 1e-4f && fabsf(b - 65) < 1e-4f, "zoom do eixo: o ponto fica no lugar");

    // the timeline: frames 1..251 over 1000 px, the mouse at x = 250 (frame 63.5)
    float f0 = 1, f1 = 251, rows = 100;
    float at = f0 + 250.0f / 1000.0f * (f1 - f0);
    int r = ui_time_wheel(&f0, &f1, 0, 1000, 250, 1.0f, false, false, &rows, 40, 4);
    float at2 = f0 + 250.0f / 1000.0f * (f1 - f0);
    CHECK(r == UI_TW_TIME && f1 - f0 < 250.0f && fabsf(at - at2) < 1e-3f, "roda: zoom no tempo, o quadro sob o mouse fica");
    float span = f1 - f0;
    ui_time_wheel(&f0, &f1, 0, 1000, 250, -1.0f, false, false, &rows, 40, 4);
    CHECK(fabsf((f1 - f0) - 250.0f) < 1e-2f, "roda para baixo: volta ao intervalo de antes");
    float g0 = f0;
    r = ui_time_wheel(&f0, &f1, 0, 1000, 250, -1.0f, true, false, &rows, 40, 4);
    CHECK(r == UI_TW_TIME && fabsf((f0 - g0) - 25.0f) < 1e-2f && fabsf((f1 - f0) - 250.0f) < 1e-2f,
          "Ctrl+roda: rola um décimo da vista no tempo, sem zoom");
    r = ui_time_wheel(&f0, &f1, 0, 1000, 250, 1.0f, false, true, &rows, 40, 4);
    CHECK(r == UI_TW_ROWS && fabsf(rows - 60.0f) < 1e-4f, "Shift+roda: rola os canais");
    CHECK(ui_time_wheel(&f0, &f1, 0, 1000, 250, 1.0f, false, true, NULL, 40, 4) == 0, "Shift+roda sem canais: nada");
    for (int i = 0; i < 60; i++) ui_time_wheel(&f0, &f1, 0, 1000, 500, 1.0f, false, false, NULL, 0, 4);
    CHECK(f1 - f0 >= 4.0f - 1e-3f, "zoom máximo: nunca menos que o mínimo");
    (void)span;
}

static void test_menu_search(void) {
    printf("busca nos menus e dropdowns\n");
    CHECK(ui_search_match("Malha Cubo", "cub") && ui_search_match("Malha Cubo", "malha cu") && !ui_search_match("Malha Cubo", "esfera"),
          "palavras, caminho dos submenus");
    CHECK(ui_search_match("Coleção", "colecao") && ui_search_match("ÁREA de luz", "area"), "sem acento e sem caixa");
    CHECK(ui_search_match("Principled Volume##pv", "vol") && !ui_search_match("Principled##Volume", "vol"),
          "o sufixo de ID do ImGui não conta");
    char q[16] = "";
    unsigned int typed[] = { ' ', 'c', 0xE7 /* ç */, 'a', 9 /* Tab */, 0x2192 /* → */ };
    CHECK(ui_query_type(q, sizeof q, typed, 6) && strcmp(q, "c\xC3\xA7" "a\xE2\x86\x92") == 0,
          "digitar: UTF-8, sem o espaço inicial nem controles");
    CHECK(ui_query_backspace(q) && strcmp(q, "c\xC3\xA7" "a") == 0, "Backspace tira o caractere inteiro (3 bytes)");
    ui_query_backspace(q);
    CHECK(ui_query_backspace(q) && strcmp(q, "c") == 0, "  e o de 2 bytes");
    unsigned int many[20];
    for (int i = 0; i < 20; i++) many[i] = 'x';
    ui_query_type(q, sizeof q, many, 20);
    CHECK(strlen(q) == sizeof q - 1, "a busca não passa do tamanho");
    CHECK(ui_query_wrap(5, 5) == 0 && ui_query_wrap(-1, 5) == 4 && ui_query_wrap(3, 0) == 0, "Cima/Baixo dão a volta");
}

static void test_outliner_box(void) {
    printf("Outliner: seleção por caixa\n");
    static Scene s;
    scene_init_empty(&s);
    for (int i = 0; i < 4; i++) {
        Object* ob = scene_new_object(&s, OBJ_EMPTY, "Empty", v3(0, 0, 0));
        if (!ob) return;
        ob->visible = true;
    }
    scene_colls_ensure(&s);
    int c1 = scene_coll_new(&s, 0, "Coleção");
    // rows: Scene Collection, c1, objects 0..3, 20 px each
    OutlinerBoxRow rows[6] = { { 0, -1, 0, 20 }, { c1, -1, 20, 40 } };
    for (int i = 0; i < 4; i++) rows[2 + i] = (OutlinerBoxRow){ -1, i, 40.0f + 20 * i, 60.0f + 20 * i };
    s.objects[3].selected = true;
    s.active = 3;
    int hits = scene_outliner_box_select(&s, rows, 6, 10, 75, COLL_BOX_SET, true);
    CHECK(hits == 4, "a caixa toca 4 linhas");
    CHECK(!s.colls.items[0].selected && s.colls.items[c1].selected, "a coleção entra, a Scene Collection não");
    CHECK(s.objects[0].selected && s.objects[1].selected && !s.objects[2].selected && !s.objects[3].selected,
          "substitui: só os objetos na caixa");
    CHECK(s.active == 0, "o ativo desmarcado passa ao primeiro da caixa");
    scene_outliner_box_select(&s, rows, 6, 125, 85, COLL_BOX_ADD, true); // dragged upward
    CHECK(s.objects[0].selected && s.objects[2].selected && s.objects[3].selected, "Shift: soma (caixa de baixo para cima)");
    scene_outliner_box_select(&s, rows, 6, 40, 59, COLL_BOX_SUB, true);
    CHECK(!s.objects[0].selected && s.objects[2].selected, "Ctrl: tira");
    s.objects[1].visible = false;
    scene_outliner_box_select(&s, rows, 6, 0, 200, COLL_BOX_SET, true);
    CHECK(!s.objects[1].selected && s.objects[0].selected, "objeto oculto não é selecionado");
    s.objects[2].selected = false;
    scene_outliner_box_select(&s, rows, 6, 0, 200, COLL_BOX_SET, false);
    CHECK(!s.objects[2].selected && s.colls.items[c1].selected, "fora do Modo Objeto: só as coleções");
    CHECK(scene_outliner_box_select(&s, rows, 6, 300, 400, COLL_BOX_SET, true) == 0 && !s.colls.items[c1].selected,
          "caixa no vazio: nada (e limpa a seleção)");
    scene_clear(&s);
}

static void test_interaction_all(void) {
    test_precision();
    test_nav2d();
    test_menu_search();
    test_outliner_box();
}

// The 3D view header's menus of Weight Paint (Weights) and Sculpt Curves (Select, Curves), like Blender's (plan item
// M7c). Each item runs an operation of mode_ops.h or one the panels already had; one undo step each.
#include <stdio.h>

#include "app_skin.h"
#include "app.h"
#include "hair_sculpt.h"
#include "i18n.h"
#include "mode_ops.h"
#include "ui.h"

#define CIMGUI_DEFINE_ENUMS_AND_STRUCTS
#include <cimgui.h>

static int s_seen[2]; // frames in which the Weights / the Curves label was drawn (the program's own test reads it)

int ui_mode_menus_seen(int which) { return which >= 0 && which < 2 ? s_seen[which] : 0; }

// --- Weights ------------------------------------------------------------------------------------------------------

static void weights_done(App* app, const char* label, uint32_t n) {
    app_set_status(app, TR("%s: %u vértice(s)"), TR(label), n);
    if (!n) return;
    app_evaluate(app);
    undo_push(app, label);
}

static void weights_items(App* app) {
    Mesh* m = app_paint_mesh(app);
    int g = m ? m->vgroup_active : -1;
    bool has = m && g >= 0 && g < m->vgroup_count;
    static bool deform_only = true;
    static float clean_limit = 0.01f, levels_offset = 0.0f, levels_gain = 1.0f, smooth_factor = 0.5f;
    static int quantize_steps = 4, smooth_iterations = 1;
    float sc = app->ui_scale;
    if (has) igTextDisabled(TR("Grupo ativo: %s"), m->vgroups[g].name);
    else igTextDisabled("%s", TR("Sem grupo de vértices ativo"));
    igSeparator();
    if (ui_menu_item_text(ICON_NONE, TR("Normalizar tudo"), NULL, false, m != NULL)) app_weights_normalize_all(app, deform_only);
    ui_tooltip(TR("Os pesos de cada vértice passam a somar 1"), -1);
    if (ui_menu_item_text(ICON_NONE, TR("Normalizar"), NULL, false, has)) weights_done(app, N_("Normalizar pesos"), weights_normalize_group(m, g));
    ui_tooltip(TR("O maior peso do grupo ativo vira 1 e os outros acompanham"), -1);
    if (ui_menu_item_text(ICON_NONE, TR("Espelhar"), NULL, false, has)) {
        int other = g;
        uint32_t lost = 0, n = weights_mirror(m, g, true, 1e-4f, &other, &lost);
        weights_done(app, N_("Espelhar pesos"), n + (other != g ? 1u : 0u));
        if (lost) app_set_status(app, TR("Espelhar pesos: %u vértice(s) sem par do outro lado de X"), lost);
    }
    ui_tooltip(TR("Os pesos do grupo ativo vão para os vértices do outro lado de X, no grupo de nome espelhado (.L / .R) quando há"), -1);
    if (ui_menu_item_text(ICON_NONE, TR("Inverter"), NULL, false, has)) weights_done(app, N_("Inverter pesos"), weights_invert(m, g));
    ui_tooltip(TR("Cada peso do grupo ativo vira 1 menos ele"), -1);
    igSeparator();
    igSetNextItemWidth(120.0f * sc);
    igSliderFloat("##wclean", &clean_limit, 0.0f, 0.5f, TR("Limite %.3f"), 0);
    if (ui_menu_item_text(ICON_NONE, TR("Limpar"), NULL, false, has)) weights_done(app, N_("Limpar pesos"), weights_clean(m, g, clean_limit));
    ui_tooltip(TR("Tira do grupo ativo os vértices com peso até o limite"), -1);
    igSetNextItemWidth(120.0f * sc);
    ui_slider_int("##wquant", &quantize_steps, 1, 16, TR("Passos %d"));
    if (ui_menu_item_text(ICON_NONE, TR("Quantizar"), NULL, false, has))
        weights_done(app, N_("Quantizar pesos"), weights_quantize(m, g, quantize_steps));
    ui_tooltip(TR("Arredonda os pesos do grupo ativo para o número de passos"), -1);
    igSetNextItemWidth(120.0f * sc);
    igSliderFloat("##wlvo", &levels_offset, -1.0f, 1.0f, TR("Deslocamento %.2f"), 0);
    igSetNextItemWidth(120.0f * sc);
    igSliderFloat("##wlvg", &levels_gain, 0.0f, 4.0f, TR("Ganho %.2f"), 0);
    if (ui_menu_item_text(ICON_NONE, TR("Níveis"), NULL, false, has))
        weights_done(app, N_("Níveis dos pesos"), weights_levels(m, g, levels_offset, levels_gain));
    ui_tooltip(TR("Soma o deslocamento e multiplica pelo ganho os pesos do grupo ativo"), -1);
    igSetNextItemWidth(120.0f * sc);
    igSliderFloat("##wsmf", &smooth_factor, 0.0f, 1.0f, TR("Fator %.2f"), 0);
    igSetNextItemWidth(120.0f * sc);
    ui_slider_int("##wsmi", &smooth_iterations, 1, 50, TR("Iterações %d"));
    if (ui_menu_item_text(ICON_NONE, TR("Suavizar"), NULL, false, has))
        weights_done(app, N_("Suavizar pesos"), weights_smooth(m, g, smooth_factor, smooth_iterations));
    ui_tooltip(TR("Aproxima cada peso da média dos vizinhos por aresta"), -1);
    igSeparator();
    igCheckbox(TR("Só grupos de ossos de deformação"), &deform_only);
    igSetNextItemWidth(120.0f * sc);
    ui_slider_int("##wlimit", &app->weights_limit, 1, 8, TR("Limite %d"));
    if (ui_menu_item_text(ICON_NONE, TR("Limitar total"), NULL, false, m != NULL)) app_weights_limit_total(app, app->weights_limit, deform_only);
    ui_tooltip(TR("Cada vértice fica com os seus maiores pesos (até o limite); os outros saem dos grupos"), -1);
    igSeparator();
    char label[96];
    snprintf(label, sizeof label, TR("Definir peso (%.2f do pincel)"), app->brush.weight);
    if (ui_menu_item_text(ICON_NONE, label, NULL, false, has)) weights_done(app, N_("Definir peso"), weights_fill(m, g, app->brush.weight));
    ui_tooltip(TR("Todos os vértices recebem o peso do pincel no grupo ativo"), -1);
    int ai = app_paint_armature(app);
    if (ui_menu_item_text(ICON_NONE, TR("Pesos automáticos pelos ossos"), NULL, false, m != NULL && ai >= 0)) {
        Scene* s = &app->scene;
        Object* o = app_mode_object(app);
        const Armature* a = object_armature_c(s, &s->objects[ai]);
        mat4 inv;
        if (o && a && mat4_inverse(object_matrix(o), &inv))
            app_weights_auto(app, (int)(o - s->objects), a, mat4_mul(inv, object_matrix(&s->objects[ai])));
    }
    ui_tooltip(TR("Refaz os pesos de todos os grupos pela distância aos ossos da armature que deforma a malha"), -1);
    if (ui_menu_item_text(ICON_NONE, TR("Voxel bind pelos ossos"), NULL, false, m != NULL && ai >= 0)) app_skin_voxel_bind_active(app);
    ui_tooltip(TR("Refaz os pesos pelos ossos com distâncias medidas por dentro da malha (os ajustes ficam em Dados > Camadas de pesos)"), -1);
}

void ui_weights_header_menu(App* app) {
    if (app->mode != MODE_WEIGHT_PAINT) return;
    if (ui_vp_menu_begin(TR("Pesos"), "vpm_weights")) {
        weights_items(app);
        ui_vp_menu_end();
    }
    s_seen[0]++;
}

// --- Sculpt Curves ------------------------------------------------------------------------------------------------

static void hair_selected(App* app, const char* label, uint32_t n) {
    Hair* h = app_hair_active(app);
    app_set_status(app, TR("%s: %u de %u guia(s) selecionada(s)"), TR(label), hair_selected_count(h), h ? h->guides.count : 0u);
    if (!n) return;
    app_hair_changed(app, label); // the guides are drawn again by their selection; one undo step
}

static void curves_select_items(App* app) {
    Hair* h = app_hair_active(app);
    bool has = h && h->guides.count > 0;
    static float ratio = 0.5f;
    static unsigned seed;
    if (ui_menu_item_text(ICON_NONE, TR("Tudo"), NULL, false, has)) hair_selected(app, N_("Selecionar tudo"), hair_select_all(h, 0));
    if (ui_menu_item_text(ICON_NONE, TR("Nada"), NULL, false, has)) hair_selected(app, N_("Desmarcar tudo"), hair_select_all(h, 1));
    if (ui_menu_item_text(ICON_NONE, TR("Inverter"), NULL, false, has)) hair_selected(app, N_("Inverter seleção"), hair_select_all(h, 2));
    igSeparator();
    igSetNextItemWidth(120.0f * app->ui_scale);
    igSliderFloat("##hselratio", &ratio, 0.0f, 1.0f, TR("Proporção %.2f"), 0);
    if (ui_menu_item_text(ICON_NONE, TR("Aleatório"), NULL, false, has))
        hair_selected(app, N_("Selecionar aleatório"), hair_select_random(h, ratio, seed++));
    ui_tooltip(TR("Os pincéis só mexem nas guias selecionadas"), -1);
}

static void curves_items(App* app) {
    Hair* h = app_hair_active(app);
    bool has = h != NULL;
    if (ui_menu_item_text(ICON_NONE, TR("Encaixar na superfície mais próxima"), NULL, false, has && h->guides.count > 0)) app_hair_reattach(app);
    ui_tooltip(TR("Prende de novo a raiz de cada guia no ponto mais próximo da superfície (depois de mudar a malha)"), -1);
    igSeparator();
    if (ui_begin_menu(ICON_NONE, TR("Pincel"), has)) {
        for (int t = 0; t < HBRUSH_COUNT; t++)
            if (ui_menu_item_text(ICON_NONE, TR(hair_brush_name(t)), NULL, app->hair_brush == t, true)) app->hair_brush = t;
        ui_end_menu();
    }
    igSeparator();
    if (ui_menu_item_text(ICON_TRASH, TR("Apagar guias"), NULL, false, has && h->guides.count > 0)) app_hair_clear_guides(app);
}

void ui_curves_sculpt_header_menus(App* app) {
    if (app->mode != MODE_SCULPT_CURVES) return;
    if (ui_vp_menu_begin(TR("Selecionar"), "vpm_csel")) {
        curves_select_items(app);
        ui_vp_menu_end();
    }
    if (ui_vp_menu_begin(TR("Curvas"), "vpm_curves_sculpt")) {
        curves_items(app);
        ui_vp_menu_end();
    }
    s_seen[1]++;
}

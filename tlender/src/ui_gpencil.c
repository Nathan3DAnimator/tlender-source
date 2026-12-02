// Grease Pencil in the UI: Draw Mode's header, toolbar, menus (I, U, Y, right click) and the pencil's / eraser's
// circle; over the view, the ways in and the warnings; in the Properties, the layers, the Onion Skin and the material's
// stroke and fill. What decides anything is in gpencil_ux.c (tested).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpencil_draw.h"
#include "gpencil_edit.h"
#include "gpencil_fill.h"
#include "gpencil_interp.h"
#include "gpencil_shape.h"
#include "gpencil_ux.h"
#include "platform.h"
#include "ui.h"

// A setting of the layers or the onion changed: the viewport's key, and an undo step.
static void gp_edited(App* app, GpData* g, const char* label) {
    gp_settings_changed(g);
    undo_push(app, label);
}

// After a widget that edits while dragged: the viewport follows, one undo step when the edit ends.
static void gp_after_edit(App* app, GpData* g, bool changed, const char* label) {
    if (changed) gp_settings_changed(g);
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, label);
}

// A picker of a linear color that shows what the stroke shows (sRGB). rgba: 3 or 4 floats. The linear value is only
// written back when the picker changed it (no drift from the round trip). Returns true while it changes.
static bool linear_color(const char* id, float* rgba, bool alpha) {
    float c[4] = { 0, 0, 0, alpha ? rgba[3] : 1.0f };
    gpx_color_to_ui(rgba, c);
    ImGuiColorEditFlags flags = ImGuiColorEditFlags_NoInputs;
    bool changed = alpha ? igColorEdit4(id, c, flags | ImGuiColorEditFlags_AlphaPreviewHalf) : igColorEdit3(id, c, flags);
    if (changed) {
        gpx_color_from_ui(c, rgba);
        if (alpha) rgba[3] = c[3];
    }
    return changed;
}

static void icon_flag(App* app, GpData* g, const char* id, IconId on_icon, IconId off_icon, bool* flag, const char* tip) {
    if (ui_icon_button(id, *flag ? on_icon : off_icon, *flag, NULL)) {
        *flag = !*flag;
        gp_edited(app, g, N_("Camada do Grease Pencil"));
    }
    ui_tooltip(tip, -1);
}

static void layer_panel(App* app, GpData* g) {
    float sc = app->ui_scale, fh = igGetFrameHeight();
    igSeparatorText(TR("Camadas"));
    float list_h = igGetFrameHeightWithSpacing() * (float)(g->layer_count > 4 ? (g->layer_count < 8 ? g->layer_count : 8) : 4);
    if (igBeginListBox("##gplayers", V2(-fh - 6.0f * sc, list_h))) {
        for (int i = g->layer_count - 1; i >= 0; i--) { // the top layer first, as Blender
            GpLayer* l = &g->layers[i];
            igPushID_Int(i);
            float toggles = 3.0f * (fh + 2.0f * sc);
            if (igSelectable_Bool(l->name, g->layer_active == i, ImGuiSelectableFlags_AllowOverlap,
                                  V2(igGetContentRegionAvail().x - toggles, 0)))
                g->layer_active = i;
            igSameLine(0.0f, 2.0f * sc);
            // the eye shows whether the layer is drawn, so its flag is "hide"
            icon_flag(app, g, "##on", ICON_ONION, ICON_ONION, &l->use_onion, TR("Onion skin"));
            igSameLine(0.0f, 2.0f * sc);
            icon_flag(app, g, "##lk", ICON_LOCKED, ICON_UNLOCKED, &l->lock, TR("Travar"));
            igSameLine(0.0f, 2.0f * sc);
            icon_flag(app, g, "##hd", ICON_EYE_CLOSED, ICON_EYE_OPEN, &l->hide, TR("Ocultar camada"));
            igPopID();
        }
        igEndListBox();
    }
    igSameLine(0.0f, 4.0f * sc);
    igBeginGroup();
    if (igButton("+##gpl", V2(fh, 0)) && gp_layer_add(g, NULL) >= 0) undo_push(app, N_("Adicionar camada"));
    ui_tooltip(TR("Adicionar camada"), -1);
    igBeginDisabled(g->layer_active < 0);
    if (igButton("-##gpl", V2(fh, 0))) {
        gp_layer_remove(g, g->layer_active);
        undo_push(app, N_("Remover camada"));
    }
    ui_tooltip(TR("Remover camada"), -1);
    if (igArrowButton("##gpup", ImGuiDir_Up) && gp_layer_move(g, g->layer_active, 1)) undo_push(app, N_("Mover camada"));
    ui_tooltip(TR("Subir camada"), -1);
    if (igArrowButton("##gpdown", ImGuiDir_Down) && gp_layer_move(g, g->layer_active, -1)) undo_push(app, N_("Mover camada"));
    ui_tooltip(TR("Descer camada"), -1);
    igEndDisabled();
    igEndGroup();
    if (g->layer_active < 0 || g->layer_active >= g->layer_count) return;
    GpLayer* l = &g->layers[g->layer_active];
    char name[GP_NAME_LEN];
    snprintf(name, sizeof name, "%s", l->name);
    ui_prop_label(TR("Nome"));
    igInputText("##gplname", name, sizeof name, 0, NULL, NULL);
    if (igIsItemDeactivatedAfterEdit()) { // Enter or a click elsewhere
        gp_layer_rename(g, g->layer_active, name);
        undo_push(app, N_("Renomear camada"));
    }
    ui_prop_label(TR("Opacidade"));
    bool changed = ui_slider_float("##gplopacity", &l->opacity, 0.0f, 1.0f, "%.3f");
    gp_after_edit(app, g, changed, N_("Camada do Grease Pencil"));
    // Blender's Adjustments: the layer's tint (a color mixed over what is drawn; not the pencil's color)
    igSeparatorText(TR("Ajustes da camada"));
    ui_prop_label(TR("Cor do matiz"));
    changed = linear_color("##gpltint", l->tint, false);
    gp_after_edit(app, g, changed, N_("Camada do Grease Pencil"));
    ui_tooltip(TR("Mistura esta cor sobre os traços da camada. A cor do lápis fica no material (cabeçalho ou tecla U)"), -1);
    ui_prop_label(TR("Fator do matiz"));
    changed = ui_slider_float("##gpltintf", &l->tint[3], 0.0f, 1.0f, "%.3f");
    gp_after_edit(app, g, changed, N_("Camada do Grease Pencil"));
    if (l->tint[3] <= 0.0f) {
        igPushTextWrapPos(0.0f);
        igTextDisabled("%s", TR("Com fator 0 a cor do matiz não muda nada"));
        igPopTextWrapPos();
    }
}

static void onion_panel(App* app, GpData* g) {
    GpOnion* n = &g->onion;
    const char* undo = N_("Onion skin");
    igSeparatorText(TR("Onion skin"));
    static const char* modes[GP_ONION_MODE_COUNT] = { N_("Quadros"), N_("Quadros-chave"), N_("Selecionados") };
    ui_prop_label(TR("Modo"));
    if (igBeginCombo("##gponmode", TR(modes[n->mode % GP_ONION_MODE_COUNT]), 0)) {
        for (int i = 0; i < GP_ONION_MODE_COUNT; i++)
            if (igSelectable_Bool(TR(modes[i]), n->mode == i, 0, V2(0, 0)) && n->mode != i) {
                n->mode = (uint8_t)i;
                gp_edited(app, g, undo);
            }
        igEndCombo();
    }
    igBeginDisabled(n->mode == GP_ONION_SELECTED);
    ui_prop_label(TR("Antes"));
    bool changed = igDragInt("##gponbefore", &n->before, 0.1f, 0, 32, "%d", ImGuiSliderFlags_AlwaysClamp);
    gp_after_edit(app, g, changed, undo);
    ui_prop_label(TR("Depois"));
    changed = igDragInt("##gponafter", &n->after, 0.1f, 0, 32, "%d", ImGuiSliderFlags_AlwaysClamp);
    gp_after_edit(app, g, changed, undo);
    igEndDisabled();
    ui_prop_label(TR("Opacidade"));
    changed = ui_slider_float("##gponop", &n->opacity, 0.0f, 1.0f, "%.3f");
    gp_after_edit(app, g, changed, undo);
    if (igCheckbox(TR("Esmaecer"), &n->use_fade)) gp_edited(app, g, undo);
    if (igCheckbox(TR("Cores próprias"), &n->use_colors)) gp_edited(app, g, undo);
    igBeginDisabled(!n->use_colors);
    ui_prop_label(TR("Cor antes"));
    changed = linear_color("##gponcb", n->color_before, false);
    gp_after_edit(app, g, changed, undo);
    ui_prop_label(TR("Cor depois"));
    changed = linear_color("##gponca", n->color_after, false);
    gp_after_edit(app, g, changed, undo);
    igEndDisabled();
    // Blender's Filter by Type: every keyframe type, or one
    static const char* types[GP_KEY_COUNT] = { N_("Keyframe"), N_("Extremo"), N_("Breakdown"), N_("Jitter"),
                                               N_("Hold em movimento") };
    const uint8_t all = (uint8_t)((1u << GP_KEY_COUNT) - 1u);
    const char* current = TR("Todos");
    for (int i = 0; i < GP_KEY_COUNT; i++)
        if (n->key_filter == (1u << i)) current = TR(types[i]);
    ui_prop_label(TR("Tipo de keyframe"));
    if (igBeginCombo("##gponfilter", current, 0)) {
        if (igSelectable_Bool(TR("Todos"), n->key_filter == all, 0, V2(0, 0))) {
            n->key_filter = all;
            gp_edited(app, g, undo);
        }
        for (int i = 0; i < GP_KEY_COUNT; i++)
            if (igSelectable_Bool(TR(types[i]), n->key_filter == (1u << i), 0, V2(0, 0))) {
                n->key_filter = (uint8_t)(1u << i);
                gp_edited(app, g, undo);
            }
        igEndCombo();
    }
}

void ui_gpencil_data_tab(App* app, Object* o) {
    GpData* g = object_gpencil(&app->scene, o);
    if (!g) return;
    if (igCheckbox(TR("Na frente"), &g->in_front)) undo_push(app, N_("Na frente"));
    ui_tooltip(TR("Os traços aparecem por cima das malhas na vista (no F12 eles já ficam por cima)"), -1);
    layer_panel(app, g);
    onion_panel(app, g);
}

static void new_gp_material(App* app, int object, GpxMatKind kind) {
    if (gpx_new_material(&app->scene, object, kind) >= 0) {
        undo_push(app, N_("Novo material"));
        app_set_status(app, "%s", TR("Material novo ativo: os próximos traços usam ele; os já feitos não mudam"));
    } else {
        app_set_status(app, "%s", TR("Não foi possível criar outro material neste objeto"));
    }
}

// Blender's row of the Material panel in Edit Mode: the selected strokes take the active slot; its strokes selected /
// deselected
static void material_stroke_buttons(App* app, int slot, float width) {
    float sc = app->ui_scale, bw = (width - 8.0f * sc) / 3.0f;
    bool any = gp_edit_selected_count(&app->scene, app->edit_object, app->scene.frame_current) > 0;
    igBeginDisabled(!any);
    if (ui_button(TR("Atribuir"), ICON_NONE, bw)) app_gpencil_edit_material(app, slot);
    igEndDisabled();
    igSetItemTooltip("%s", TR("Os traços selecionados passam a usar este material"));
    igSameLine(0.0f, 4.0f * sc);
    if (ui_button(TR("Selecionar"), ICON_NONE, bw)) app_gpencil_edit_select_material(app, slot, true);
    igSetItemTooltip("%s", TR("Selecionar os traços que usam este material"));
    igSameLine(0.0f, 4.0f * sc);
    if (ui_button(TR("Desmarcar"), ICON_NONE, bw)) app_gpencil_edit_select_material(app, slot, false);
    igSetItemTooltip("%s", TR("Desmarcar os traços que usam este material"));
}

void ui_gpencil_material_panel(App* app, int material) {
    if (material < 0 || material >= app->scene.material_count) return;
    if (app->mode == MODE_EDIT_GPENCIL && app->edit_object >= 0 && app->edit_object == app->scene.active &&
        app->edit_object < app->scene.object_count) {
        const Object* edited = &app->scene.objects[app->edit_object];
        material_stroke_buttons(app, edited->active_slot, igGetContentRegionAvail().x);
    }
    MaterialGpStyle* st = &app->scene.materials[material].gp;
    const char* undo = N_("Material do Grease Pencil");
    int used = gpx_material_strokes(&app->scene, material);
    if (used > 0) {
        igPushTextWrapPos(0.0f);
        igTextColored(V4(0.95f, 0.75f, 0.3f, 1.0f),
                      TR("Este material pinta %d traço(s): mudar a cor aqui muda todos eles."), used);
        igPopTextWrapPos();
        const Object* o = app->scene.active >= 0 && app->scene.active < app->scene.object_count
                              ? &app->scene.objects[app->scene.active] : NULL;
        if (o && o->type == OBJ_GPENCIL && object_active_material(&app->scene, o) == material &&
            ui_button(TR("Novo material para os próximos traços"), ICON_ADD, -1.0f)) {
            new_gp_material(app, app->scene.active, GPX_MAT_COPY);
            return;
        }
    }
    igSeparatorText(TR("Traço"));
    if (igCheckbox(TR("Mostrar traço"), &st->show_stroke)) undo_push(app, undo);
    igBeginDisabled(!st->show_stroke);
    ui_prop_label(TR("Cor do traço"));
    linear_color("##gpmstroke", st->stroke_rgba, true);
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, undo);
    igEndDisabled();
    igSeparatorText(TR("Preenchimento"));
    if (igCheckbox(TR("Mostrar preenchimento"), &st->show_fill)) undo_push(app, undo);
    igBeginDisabled(!st->show_fill);
    ui_prop_label(TR("Cor do preenchimento"));
    linear_color("##gpmfill", st->fill_rgba, true);
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, undo);
    igEndDisabled();
}

// A slider of the brush popup with its name inside: "Radius 40 px"
static void brush_slider(const char* id, const char* name, const char* value, float* v, float lo, float hi, float sc) {
    char fmt[96];
    snprintf(fmt, sizeof fmt, "%s %s", TR(name), value);
    igSetNextItemWidth(180.0f * sc);
    ui_slider_float(id, v, lo, hi, fmt);
}

// Blender's Stroke panels of the pencil: Stabilize Stroke, Active Smoothing and Post-Processing
static void stroke_options(GpToolSettings* t, float sc) {
    igSeparatorText(TR("Traço"));
    igCheckbox(TR("Estabilizar o traço"), &t->use_stabilizer);
    igBeginDisabled(!t->use_stabilizer);
    brush_slider("##gpstabr", N_("Raio"), "%.0f px", &t->stabilizer_radius_px, 10.0f, 200.0f, sc);
    brush_slider("##gpstabf", N_("Fator"), "%.2f", &t->stabilizer_factor, 0.5f, 0.99f, sc);
    igEndDisabled();
    brush_slider("##gpactive", N_("Suavização ativa"), "%.2f", &t->active_smooth, 0.0f, 1.0f, sc);
    igCheckbox(TR("Pós-processamento"), &t->use_postprocess);
    igBeginDisabled(!t->use_postprocess);
    brush_slider("##gppsmooth", N_("Suavizar"), "%.2f", &t->post_smooth, 0.0f, 2.0f, sc);
    int steps = t->post_smooth_steps;
    char fmt[96];
    snprintf(fmt, sizeof fmt, "%s %%d", TR("Iterações"));
    igSetNextItemWidth(180.0f * sc);
    if (ui_slider_int("##gppsteps", &steps, 1, 3, fmt)) t->post_smooth_steps = (uint8_t)(steps < 1 ? 1 : steps > 3 ? 3 : steps);
    brush_slider("##gpsimplify", N_("Simplificar"), "%.2f px", &t->simplify_px, 0.0f, 10.0f, sc);
    igEndDisabled();
}

// The color a material draws with (its stroke; the fill when the stroke is hidden), as the screen shows it
static ImU32 material_swatch(const Scene* s, int material) {
    if (material < 0 || material >= s->material_count || !s->materials[material].is_gpencil) return COL32(90, 90, 90, 255);
    const MaterialGpStyle* st = &s->materials[material].gp;
    float c[3];
    gpx_color_to_ui(st->show_stroke || !st->show_fill ? st->stroke_rgba : st->fill_rgba, c);
    return COL32(fminf(c[0], 1) * 255, fminf(c[1], 1) * 255, fminf(c[2], 1) * 255, 255);
}

// A button that shows the active material's color and name. Returns true when clicked.
static bool material_button(App* app, const char* id, float w, float h) {
    const Scene* s = &app->scene;
    const Object* o = app->edit_object >= 0 && app->edit_object < s->object_count ? &s->objects[app->edit_object] : NULL;
    int m = o ? object_active_material(s, o) : -1;
    float sc = app->ui_scale;
    char label[TL_MAT_NAME_LEN + 32];
    snprintf(label, sizeof label, "      %s%s", w > 2.0f * h ? (m >= 0 ? s->materials[m].name : TR("(sem material)")) : "", id);
    bool clicked = igButton(label, V2(w, h));
    ImVec2_c a = igGetItemRectMin(), size = igGetItemRectSize();
    ImDrawList* dl = igGetWindowDrawList();
    float r = fminf(size.y * 0.32f, 9.0f * sc), cx = a.x + (w > 2.0f * h ? r + 6.0f * sc : size.x * 0.5f);
    ImDrawList_AddCircleFilled(dl, V2(cx, a.y + size.y * 0.5f), r, material_swatch(s, m), 24);
    ImDrawList_AddCircle(dl, V2(cx, a.y + size.y * 0.5f), r, COL32(230, 230, 230, 200), 24, 1.0f * sc);
    return clicked;
}

bool ui_gpencil_material_button(App* app, float w, float h) {
    bool clicked = material_button(app, "##gpmatbar", w, h);
    if (clicked) app_gpencil_menu(app, GP_MENU_MATERIAL);
    return clicked;
}

// The U menu (and the header's swatch): pick the material of the next strokes, change its colors, or make another one
// Blender's Fill tool settings (gap closure is slice F2's)
static const char* const k_fill_layers[GP_FILL_LAYERS_COUNT] = { N_("Visíveis"), N_("Ativa"), N_("Camada acima"),
                                                                 N_("Camada abaixo"), N_("Todas acima"), N_("Todas abaixo") };

static void fill_layers_combo(GpFillSettings* f, float width) {
    igSetNextItemWidth(width);
    if (igBeginCombo("##gpfilllayers", TR(k_fill_layers[f->layers % GP_FILL_LAYERS_COUNT]), 0)) {
        igSeparatorText(TR("Camadas do contorno"));
        for (int i = 0; i < GP_FILL_LAYERS_COUNT; i++)
            if (igSelectable_Bool(TR(k_fill_layers[i]), f->layers == i, 0, V2(0, 0))) f->layers = (uint8_t)i;
        igEndCombo();
    }
    ui_tooltip(TR("Camadas do contorno"), -1);
}

static void fill_options(GpToolSettings* t, float sc) {
    GpFillSettings* f = &t->fill;
    brush_slider("##gpfillprec", N_("Precisão"), "%.2f", &f->precision, 0.05f, 8.0f, sc);
    ui_tooltip(TR("Resolução do cálculo em relação à vista: mais alta contorna melhor os detalhes e demora mais"), -1);
    int dilate = f->dilate_px;
    igSetNextItemWidth(180.0f * sc);
    if (igDragInt("##gpfilldilate", &dilate, 0.2f, -40, 40, TR("Dilatar %d px"), ImGuiSliderFlags_AlwaysClamp))
        f->dilate_px = dilate;
    ui_tooltip(TR("Positivo faz a cor entrar por baixo das linhas; negativo deixa uma folga"), -1);
    brush_slider("##gpfillthick", N_("Espessura"), "%.0f px", &f->thickness_px, 1.0f, 500.0f, sc);
    ui_tooltip(TR("Raio da linha do traço criado (aparece se o material também mostrar o traço)"), KM_GP_RADIUS);
    int simplify = f->simplify;
    igSetNextItemWidth(180.0f * sc);
    if (igDragInt("##gpfillsimplify", &simplify, 0.1f, 0, 10, TR("Simplificar %d"), ImGuiSliderFlags_AlwaysClamp))
        f->simplify = (uint8_t)simplify;
    ui_tooltip(TR("Menos pontos no contorno criado; 0 guarda todos"), -1);
    fill_layers_combo(f, 180.0f * sc);
    igSeparatorText(TR("Fechar vãos"));
    brush_slider("##gpfillgap", N_("Tamanho"), "%.0f px", &f->gap_px, 0.0f, GPX_FILL_GAP_MAX, sc);
    ui_tooltip(TR("Fecha aberturas do contorno até este tamanho na tela; 0 desliga"), -1);
    static const char* extend[GP_FILL_EXTEND_COUNT] = { N_("Estender"), N_("Raio") };
    igSetNextItemWidth(180.0f * sc);
    if (igBeginCombo("##gpfillgapmode", TR(extend[f->gap_mode % GP_FILL_EXTEND_COUNT]), 0)) {
        for (int i = 0; i < GP_FILL_EXTEND_COUNT; i++)
            if (igSelectable_Bool(TR(extend[i]), f->gap_mode == i, 0, V2(0, 0))) f->gap_mode = (uint8_t)i;
        igEndCombo();
    }
    ui_tooltip(TR("Estender prolonga cada ponta solta; Raio liga pontas soltas próximas"), -1);
    igBeginDisabled(f->gap_mode != GP_FILL_EXTEND);
    igCheckbox(TR("Colisão com traços"), &f->collide);
    ui_tooltip(TR("Cada extensão para no primeiro traço que encontra"), -1);
    igEndDisabled();
    igCheckbox(TR("Auxílios visuais"), &f->show_aids);
    ui_tooltip(TR("Mostra em azul as linhas que fecham os vãos; o primeiro clique abre o ajuste e o segundo preenche"), -1);
    igSeparator();
    igCheckbox(TR("Desenho aditivo"), &t->additive);
    ui_tooltip(TR("Com o Auto Key, a chave nova começa com o desenho mostrado"), -1);
}

static const char* const k_interp_layers[2] = { N_("Camada ativa"), N_("Todas as camadas") };

static void interp_layers_combo(App* app, float width) {
    GpInterpOptions* o = app_gpencil_interp_options(app);
    igSetNextItemWidth(width);
    if (igBeginCombo("##gpinterplayers", TR(k_interp_layers[o->layers == GP_INTERP_ALL]), 0)) {
        for (int i = 0; i < 2; i++)
            if (igSelectable_Bool(TR(k_interp_layers[i]), o->layers == i, 0, V2(0, 0)) && o->layers != i) {
                o->layers = (uint8_t)i;
                app_gpencil_interp_redo(app);
            }
        igEndCombo();
    }
    ui_tooltip(TR("Camadas que recebem o quadro intermediário (travadas e ocultas ficam fora)"), -1);
}

// Blender's Interpolate options (not saved, as an operator's)
static void interp_options(App* app, float sc) {
    GpInterpOptions* o = app_gpencil_interp_options(app);
    bool changed = false;
    igSeparatorText(TR("Interpolar"));
    interp_layers_combo(app, 180.0f * sc);
    static const char* flips[3] = { N_("Sem inverter"), N_("Inverter"), N_("Inverter: automático") };
    igSetNextItemWidth(180.0f * sc);
    if (igBeginCombo("##gpinterpflip", TR(flips[o->flip % 3]), 0)) {
        for (int i = 0; i < 3; i++)
            if (igSelectable_Bool(TR(flips[i]), o->flip == i, 0, V2(0, 0)) && o->flip != i) o->flip = (uint8_t)i, changed = true;
        igEndCombo();
    }
    ui_tooltip(TR("A ordem dos pontos entre os dois traços: automático evita traços cruzados"), -1);
    changed |= igCheckbox(TR("Excluir Breakdowns"), &o->exclude_breakdowns);
    ui_tooltip(TR("Usa só as outras chaves como anterior e seguinte"), -1);
    brush_slider("##gpinterpsmooth", N_("Suavizar"), "%.2f", &o->smooth_factor, 0.0f, 2.0f, sc);
    changed |= igIsItemDeactivatedAfterEdit();
    char fmt[96];
    snprintf(fmt, sizeof fmt, "%s %%d", TR("Iterações"));
    int steps = o->smooth_steps;
    igSetNextItemWidth(180.0f * sc);
    if (ui_slider_int("##gpinterpsteps", &steps, 1, 3, fmt) && steps != o->smooth_steps) {
        o->smooth_steps = steps < 1 ? 1 : steps > 3 ? 3 : steps;
        changed = true;
    }
    // the sequence only: a running in-between does not change with it
    int step = o->step;
    igSetNextItemWidth(180.0f * sc);
    if (igDragInt("##gpinterpstep", &step, 0.1f, 1, 100, TR("Passo da sequência: %d"), ImGuiSliderFlags_AlwaysClamp))
        o->step = step;
    ui_tooltip(TR("Só na sequência: uma chave a cada tantos quadros, contados da chave anterior"), -1);
    if (changed) app_gpencil_interp_redo(app);
}

// The menus' entries: the in-between shows at once and waits (a drag over the view adjusts it); the sequence is made
// right away
static void interp_menu_items(App* app, int action, int sequence) {
    if (ui_menu_item(ICON_AN_BLEND_NEIGHBOR, TR("Interpolar neste quadro"), action, false, true))
        app_gpencil_interpolate(app, GP_DRIVE_WAIT, 0.0f, 0.0f);
    if (ui_menu_item(ICON_KEYFRAME, TR("Interpolar sequência"), sequence, false, true)) app_gpencil_interp_sequence(app);
    if (ui_begin_menu(ICON_NONE, TR("Opções de interpolar"), true)) {
        interp_options(app, app->ui_scale);
        ui_end_menu();
    }
}

static void material_menu(App* app) {
    Scene* s = &app->scene;
    if (app->edit_object < 0 || app->edit_object >= s->object_count) return;
    Object* o = &s->objects[app->edit_object];
    float sc = app->ui_scale;
    bool strokes = app->mode == MODE_EDIT_GPENCIL;
    igSeparatorText(strokes ? TR("Material") : TR("Material dos próximos traços"));
    for (int k = 0; k < o->slot_count; k++) {
        int m = o->mat_slots[k];
        if (m < 0 || m >= s->material_count) continue;
        char label[TL_MAT_NAME_LEN + 24];
        snprintf(label, sizeof label, "      %s##gpslot%d", s->materials[m].name, k);
        if (igSelectable_Bool(label, o->active_slot == k, ImGuiSelectableFlags_NoAutoClosePopups, V2(220.0f * sc, 0)))
            o->active_slot = k;
        ImVec2_c a = igGetItemRectMin();
        float h = igGetItemRectSize().y;
        ImDrawList_AddCircleFilled(igGetWindowDrawList(), V2(a.x + 10 * sc, a.y + h * 0.5f), 6 * sc, material_swatch(s, m), 20);
        ImDrawList_AddCircle(igGetWindowDrawList(), V2(a.x + 10 * sc, a.y + h * 0.5f), 6 * sc, COL32(230, 230, 230, 160), 20, 1.0f);
    }
    if (strokes) material_stroke_buttons(app, o->active_slot, 300.0f * sc); // pick a material above, then Assign
    if (ui_menu_item(ICON_ADD, TR("Nova cor (material novo)"), -1, false, true)) new_gp_material(app, app->edit_object, GPX_MAT_COPY);
    if (ui_menu_item(ICON_ADD, TR("Novo material só de preenchimento"), -1, false, true))
        new_gp_material(app, app->edit_object, GPX_MAT_FILL);
    o = &s->objects[app->edit_object];
    int m = object_active_material(s, o);
    if (m < 0 || !s->materials[m].is_gpencil) return;
    MaterialGpStyle* st = &s->materials[m].gp;
    const char* undo = N_("Material do Grease Pencil");
    igSeparatorText(s->materials[m].name);
    int used = gpx_material_strokes(s, m);
    if (used > 0) {
        igTextColored(V4(0.95f, 0.75f, 0.3f, 1.0f), TR("Já pinta %d traço(s): mudar a cor muda todos."), used);
        igTextDisabled("%s", TR("Para outra cor sem mudar o desenho, use Nova cor."));
    }
    if (igCheckbox(TR("Mostrar traço"), &st->show_stroke)) undo_push(app, undo);
    igSameLine(0.0f, 8.0f * sc);
    linear_color("##gpmenustroke", st->stroke_rgba, true);
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, undo);
    if (igCheckbox(TR("Mostrar preenchimento"), &st->show_fill)) undo_push(app, undo);
    igSameLine(0.0f, 8.0f * sc);
    linear_color("##gpmenufill", st->fill_rgba, true);
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, undo);
}

static GpData* mode_data(App* app) {
    Scene* s = &app->scene;
    return app->edit_object >= 0 && app->edit_object < s->object_count ? object_gpencil(s, &s->objects[app->edit_object]) : NULL;
}

// The Y menu (and the header's layer box): the active layer, top first as in Blender
static void layer_menu_items(App* app) {
    GpData* g = mode_data(app);
    if (!g) return;
    for (int i = g->layer_count - 1; i >= 0; i--) {
        igPushID_Int(i);
        const GpLayer* l = &g->layers[i];
        char label[GP_NAME_LEN + 64];
        snprintf(label, sizeof label, "%s%s%s", l->name, l->lock ? TR(" (travada)") : "", l->hide ? TR(" (oculta)") : "");
        if (igSelectable_Bool(label, g->layer_active == i, 0, V2(0, 0))) g->layer_active = i;
        igPopID();
    }
    igSeparator();
    if (ui_menu_item(ICON_ADD, TR("Adicionar camada"), -1, false, true) && gp_layer_add(g, NULL) >= 0)
        undo_push(app, N_("Adicionar camada"));
}

// The I menu: the keyframes of the active layer at this frame
static void key_menu_items(App* app) {
    if (ui_menu_item(ICON_KEYFRAME, TR("Inserir chave em branco"), KM_GP_BLANK_FRAME, false, true)) app_gpencil_blank_frame(app);
    if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar a chave ativa"), -1, false, true)) app_gpencil_duplicate_frame(app);
    if (ui_menu_item(ICON_TRASH, TR("Apagar a chave ativa"), -1, false, true)) app_gpencil_delete_frame(app);
}

static void edit_delete_items(App* app); // with Edit Mode's right button menu, below

void ui_gpencil_popups(App* app) {
    GpDrawApp* d = app->gp_draw;
    static const char* ids[] = { NULL, "##gpkeys", "##gpmaterials", "##gplayers_pop", "##gpdelete" };
    if (app->mode != MODE_PAINT_GPENCIL && app->mode != MODE_EDIT_GPENCIL) {
        if (d) d->menu = GP_MENU_NONE;
        return;
    }
    if (d && d->menu > GP_MENU_NONE && d->menu <= GP_MENU_DELETE) {
        igOpenPopup_Str(ids[d->menu], 0);
        d->menu = GP_MENU_NONE;
    }
    if (igBeginPopup(ids[GP_MENU_KEYS], 0)) {
        igSeparatorText(TR("Chaves do desenho"));
        key_menu_items(app);
        igEndPopup();
    }
    if (igBeginPopup(ids[GP_MENU_MATERIAL], 0)) {
        material_menu(app);
        igEndPopup();
    }
    if (igBeginPopup(ids[GP_MENU_LAYER], 0)) {
        igSeparatorText(TR("Camadas"));
        layer_menu_items(app);
        igEndPopup();
    }
    if (igBeginPopup(ids[GP_MENU_DELETE], 0)) {
        if (app->mode == MODE_EDIT_GPENCIL) {
            igSeparatorText(TR("Excluir"));
            edit_delete_items(app);
        } else {
            igCloseCurrentPopup();
        }
        igEndPopup();
    }
}

static const IconId k_shape_icons[GP_SHAPE_COUNT] = { ICON_SC_BOX, ICON_HS_CIRCLE, ICON_SC_LINE,
                                                      ICON_MT_POLYBUILD, ICON_AN_ARC, ICON_CURVE_BEZIER };

static void shape_menu_items(GpToolSettings* t) {
    for (int tool = GP_TOOL_BOX; tool <= GP_TOOL_CURVE; tool++)
        if (ui_menu_item(k_shape_icons[gp_tool_shape(tool)], TR(gp_shape_name_msgid(gp_tool_shape(tool))), -1,
                         t->tool == tool, true))
            t->tool = (uint8_t)tool;
}

// The right click in Draw Mode (Blender's context panel): the pencil, the color, the keys; nothing that acts on objects
// The X / Delete menu: Blender's Delete menu of the strokes, reduced to what exists
static void edit_delete_items(App* app) {
    bool any = gp_edit_selected_count(&app->scene, app->edit_object, app->scene.frame_current) > 0;
    if (ui_menu_item(ICON_TRASH, TR("Excluir traços"), -1, false, any)) app_gpencil_edit_delete(app);
    if (ui_menu_item(ICON_KEYFRAME, TR("Excluir quadro ativo"), -1, false, true)) app_gpencil_delete_frame(app);
    igSetItemTooltip("%s", TR("A chave de desenho que a camada ativa mostra neste quadro, com todos os traços dela"));
}

// "Assign Material" of the right button: the object's slots; a click gives that material to the selected strokes
static void edit_assign_menu(App* app, bool any) {
    const Scene* s = &app->scene;
    if (!ui_begin_menu(ICON_MATERIAL, TR("Atribuir material"), any)) return;
    const Object* o = &s->objects[app->edit_object];
    for (int k = 0; k < o->slot_count; k++) {
        int m = o->mat_slots[k];
        if (m < 0 || m >= s->material_count) continue;
        char label[TL_MAT_NAME_LEN + 24];
        snprintf(label, sizeof label, "%s##gpassign%d", s->materials[m].name, k);
        if (ui_menu_item(ICON_NONE, label, -1, false, true)) app_gpencil_edit_material(app, k);
    }
    ui_end_menu();
}

// The right click in Edit Mode: the selected strokes, the selection and the ways out
static void edit_context_menu(App* app) {
    igSeparatorText(TR("Traços"));
    if (ui_menu_item(ICON_NONE, TR("Selecionar tudo"), KM_SELECT_ALL, false, true)) app_select_all(app, 0);
    if (ui_menu_item(ICON_NONE, TR("Desmarcar tudo"), KM_DESELECT_ALL, false, true)) app_select_all(app, 1);
    if (ui_menu_item(ICON_NONE, TR("Inverter"), KM_SELECT_INVERT, false, true)) app_select_all(app, 2);
    if (ui_menu_item(ICON_NONE, TR("Seleção por caixa"), KM_SELECT_BOX, false, true)) input_box_begin(app);
    igSeparator();
    bool any = gp_edit_selected_count(&app->scene, app->edit_object, app->scene.frame_current) > 0;
    if (ui_menu_item(ICON_TOOL_MOVE, TR("Mover"), KM_GRAB, false, any)) app_transform_begin(app, MODAL_GRAB, N_("Mover"));
    if (ui_menu_item(ICON_TOOL_ROTATE, TR("Rotacionar"), KM_ROTATE, false, any))
        app_transform_begin(app, MODAL_ROTATE, N_("Rotacionar"));
    if (ui_menu_item(ICON_TOOL_SCALE, TR("Escalar"), KM_SCALE, false, any)) app_transform_begin(app, MODAL_SCALE, N_("Escalar"));
    igSeparator();
    if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), KM_GPE_DUPLICATE, false, any)) app_gpencil_edit_duplicate(app);
    edit_assign_menu(app, any);
    edit_delete_items(app);
    igSeparator();
    interp_menu_items(app, KM_GPE_INTERPOLATE, KM_GPE_INTERP_SEQ);
    igSeparator();
    if (ui_menu_item(ICON_BRUSH, TR("Entrar no Modo Desenho"), KM_MODE_POSE_TOGGLE, false, true))
        app_set_mode(app, MODE_PAINT_GPENCIL);
    if (ui_menu_item(ICON_OBJECT, TR("Sair do Modo Edição"), -1, false, true)) app_set_mode(app, MODE_OBJECT);
}

void ui_gpencil_context_menu(App* app) {
    if (app->mode == MODE_EDIT_GPENCIL) {
        edit_context_menu(app);
        return;
    }
    GpToolSettings* t = scene_gp_tool(&app->scene);
    if (!t) return;
    float sc = app->ui_scale;
    bool erase = t->tool == GP_TOOL_ERASE, filling = t->tool == GP_TOOL_FILL;
    bool tweening = t->tool == GP_TOOL_INTERPOLATE;
    int shape = gp_tool_shape(t->tool);
    igSeparatorText(erase ? TR("Apagar") : filling ? TR("Preencher") : tweening ? TR("Interpolar")
                    : shape >= 0 ? TR(gp_shape_name_msgid(shape)) : TR("Desenhar"));
    if (filling) {
        fill_options(t, sc);
    } else if (!tweening) {
        igSetNextItemWidth(200.0f * sc);
        ui_slider_float("##gpctxradius", erase ? &t->erase_radius_px : &t->radius_px, 1.0f, 500.0f, TR("Raio %.0f px"));
    }
    if (!erase && !filling && !tweening) {
        igSetNextItemWidth(200.0f * sc);
        ui_slider_float("##gpctxstrength", &t->strength, 0.0f, 1.0f, TR("Força %.3f"));
    }
    if (ui_menu_item(ICON_BRUSH, TR("Desenhar"), KM_GP_DRAW, t->tool == GP_TOOL_DRAW, true)) t->tool = GP_TOOL_DRAW;
    if (ui_menu_item(ICON_TP_ERASER, TR("Apagar"), KM_GP_ERASE, erase, true)) t->tool = GP_TOOL_ERASE;
    if (ui_menu_item(ICON_TP_LAYER_FILL, TR("Preencher"), -1, filling, true)) t->tool = GP_TOOL_FILL;
    shape_menu_items(t);
    interp_menu_items(app, KM_GP_INTERPOLATE, KM_GP_INTERP_SEQ);
    if (ui_menu_item(ICON_TP_ERASER, TR("Apagar em caixa"), KM_GP_BOX_ERASE, false, true)) app_gpencil_box_erase(app);
    if (ui_menu_item(ICON_NONE, TR("Borracha: só a camada ativa"), -1, t->erase_active_only, true))
        t->erase_active_only = !t->erase_active_only;
    if (ui_begin_menu(ICON_MATERIAL, TR("Cor e material"), true)) {
        material_menu(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_ANIM_LAYERS, TR("Camada"), true)) {
        layer_menu_items(app);
        ui_end_menu();
    }
    igSeparator();
    key_menu_items(app);
    igSeparator();
    if (ui_menu_item(ICON_EDIT_MODE, TR("Modo Edição: selecionar traços"), KM_TOGGLE_EDIT, false, true))
        app_toggle_edit_mode(app);
    if (ui_menu_item(ICON_OBJECT, TR("Sair do Modo Desenho"), KM_MODE_POSE_TOGGLE, false, true)) app_set_mode(app, MODE_OBJECT);
}

void ui_gpencil_toolbar_items(App* app) {
    GpToolSettings* t = scene_gp_tool(&app->scene);
    if (!t) return;
    if (app->mode == MODE_EDIT_GPENCIL) { // click and drag select; the rest are one-shot buttons
        ui_toolbar_group_key(N_("Selecionar"));
        ui_toolbar_button("##gpeselect", ICON_TOOL_SELECT, true, TR("Selecionar"),
                          TR("Clique seleciona um traço; arraste faz uma caixa; Shift soma, Ctrl tira"), -1, false);
        if (ui_toolbar_button("##gpeall", ICON_CHECK, false, TR("Selecionar tudo"), TR("Selecionar todos os traços"),
                              KM_SELECT_ALL, false))
            app_select_all(app, 0);
        if (ui_toolbar_button("##gpenone", ICON_CLOSE, false, TR("Desmarcar tudo"), TR("Desmarcar todos os traços"),
                              KM_DESELECT_ALL, false))
            app_select_all(app, 1);
        if (ui_toolbar_button("##gpeinterp", ICON_AN_BLEND_NEIGHBOR, app_gpencil_interpolating(app), TR("Interpolar"),
                              TR("Quadro intermediário dos traços selecionados nas duas chaves vizinhas"), KM_GPE_INTERPOLATE,
                              false))
            app_gpencil_interpolate(app, GP_DRIVE_WAIT, 0.0f, 0.0f);
        if (ui_toolbar_button("##gpeinterpseq", ICON_KEYFRAME, false, TR("Interpolar sequência"),
                              TR("Cria de uma vez as chaves Breakdown entre as duas chaves vizinhas (o Passo está nas opções de interpolar)"),
                              KM_GPE_INTERP_SEQ, false))
            app_gpencil_interp_sequence(app);
        if (ui_toolbar_button("##gpedraw", ICON_BRUSH, false, TR("Modo Desenho"), TR("Voltar a desenhar"),
                              KM_MODE_POSE_TOGGLE, false))
            app_set_mode(app, MODE_PAINT_GPENCIL);
        return;
    }
    ui_toolbar_group_key(N_("Desenhar"));
    if (ui_toolbar_button("##gpdraw", ICON_BRUSH, t->tool == GP_TOOL_DRAW, TR("Desenhar"),
                          TR("Arraste para desenhar; Ctrl apaga; Esc cancela o traço"), KM_GP_DRAW, false))
        t->tool = GP_TOOL_DRAW;
    if (ui_toolbar_button("##gperaser", ICON_TP_ERASER, t->tool == GP_TOOL_ERASE, TR("Apagar"),
                          TR("Arraste sobre os traços; a ponta de borracha da caneta também apaga"),
                          KM_GP_ERASE, false))
        t->tool = GP_TOOL_ERASE;
    if (ui_toolbar_button("##gpfill", ICON_TP_LAYER_FILL, t->tool == GP_TOOL_FILL, TR("Preencher"),
                          TR("Clique dentro de uma área fechada por traços para preenchê-la com o material ativo"), -1, false))
        t->tool = GP_TOOL_FILL;
    // the shapes: one button showing the last one used; held or right clicked, the others (Blender's tool group)
    static int pick = GP_TOOL_BOX;
    if (gp_tool_shape(t->tool) >= 0) pick = t->tool;
    int kind = gp_tool_shape(pick);
    if (ui_toolbar_button("##gpshape", k_shape_icons[kind], t->tool == pick, TR(gp_shape_name_msgid(kind)),
                          TR("Arraste para fazer a forma, ajuste e confirme (Enter). Segure ou use o botão direito para as outras formas"),
                          -1, true))
        t->tool = (uint8_t)pick;
    static bool open;
    if (ui_toolbar_flyout()) {
        open = true;
        igOpenPopup_Str("##gpshapes", 0);
    }
    if (open && igBeginPopup("##gpshapes", 0)) {
        igSeparatorText(TR("Formas"));
        shape_menu_items(t);
        igEndPopup();
    }
    if (ui_toolbar_button("##gpinterp", ICON_AN_BLEND_NEIGHBOR, t->tool == GP_TOOL_INTERPOLATE, TR("Interpolar"),
                          TR("Num quadro entre duas chaves, arraste para os lados: cria a chave intermediária (Breakdown)"),
                          KM_GP_INTERPOLATE, false))
        t->tool = GP_TOOL_INTERPOLATE;
}

void ui_gpencil_header(App* app, float sc) {
    GpToolSettings* t = scene_gp_tool(&app->scene);
    GpData* g = mode_data(app);
    if (!t || !g) return;
    float h = igGetFrameHeight();
    igSameLine(0.0f, 10.0f * sc);
    if (material_button(app, "##gpmathead", 120.0f * sc, h)) app_gpencil_menu(app, GP_MENU_MATERIAL);
    ui_tooltip(TR("Cor e material dos próximos traços"), KM_GP_MATERIAL_MENU);
    igSameLine(0.0f, 6.0f * sc);
    igSetNextItemWidth(90.0f * sc);
    if (t->tool == GP_TOOL_FILL) {
        igDragFloat("##gpfillhead", &t->fill.thickness_px, 0.5f, 1.0f, 500.0f, TR("Espessura %.0f px"),
                    ImGuiSliderFlags_AlwaysClamp);
        ui_tooltip(TR("Raio da linha do traço criado (aparece se o material também mostrar o traço)"), KM_GP_RADIUS);
        igSameLine(0.0f, 6.0f * sc);
        fill_layers_combo(&t->fill, 100.0f * sc);
        igSameLine(0.0f, 6.0f * sc);
        if (igButton(TR("Opções do balde"), V2(0, 0))) igOpenPopup_Str("##gpfillopts", 0);
        if (igBeginPopup("##gpfillopts", 0)) {
            fill_options(t, sc);
            igEndPopup();
        }
    } else if (t->tool == GP_TOOL_INTERPOLATE) {
        interp_layers_combo(app, 130.0f * sc);
        igSameLine(0.0f, 6.0f * sc);
        if (igButton(TR("Opções de interpolar"), V2(0, 0))) igOpenPopup_Str("##gpinterpopts", 0);
        if (igBeginPopup("##gpinterpopts", 0)) {
            interp_options(app, sc);
            igEndPopup();
        }
        igSameLine(0.0f, 6.0f * sc);
        if (igButton(TR("Interpolar sequência"), V2(0, 0))) app_gpencil_interp_sequence(app);
        ui_tooltip(TR("Cria de uma vez as chaves Breakdown entre as duas chaves vizinhas (o Passo está nas opções de interpolar)"),
                   KM_GP_INTERP_SEQ);
    } else if (t->tool != GP_TOOL_ERASE) {
        igDragFloat("##gpradius", &t->radius_px, 0.5f, 1.0f, 500.0f, TR("Raio %.0f px"), ImGuiSliderFlags_AlwaysClamp);
        ui_tooltip(TR("Raio do pincel"), KM_GP_RADIUS);
        igSameLine(0.0f, 6.0f * sc);
        igSetNextItemWidth(90.0f * sc);
        ui_slider_float("##gpstrength", &t->strength, 0.0f, 1.0f, TR("Força %.3f"));
        ui_tooltip(TR("Força do pincel"), KM_GP_STRENGTH);
        int kind = gp_tool_shape(t->tool);
        GpShape* sh = kind >= 0 ? app_gpencil_shape(app) : NULL;
        if (sh) {
            bool making = app->gp_draw->phase == GPP_SHAPE;
            int now = making ? sh->subdiv : sh->subdiv_of[kind] ? sh->subdiv_of[kind] - 1 : gp_shape_subdiv_default(kind);
            int v = now;
            igSameLine(0.0f, 6.0f * sc);
            igSetNextItemWidth(110.0f * sc);
            if (igDragInt("##gpsubdiv", &v, 0.25f, 0, GP_SHAPE_SUBDIV_MAX, TR("Subdivisões %d"), ImGuiSliderFlags_AlwaysClamp) &&
                v != now) {
                app_gpencil_shape_subdiv(app, v - now);
                app_gpencil_shape_sync(app);
            }
            ui_tooltip(TR("Pontos a mais em cada segmento da forma (setas para cima e para baixo enquanto ela espera)"), -1);
        }
    } else {
        igDragFloat("##gperase", &t->erase_radius_px, 0.5f, 1.0f, 500.0f, TR("Raio %.0f px"), ImGuiSliderFlags_AlwaysClamp);
        ui_tooltip(TR("Raio do pincel"), KM_GP_RADIUS);
        igSameLine(0.0f, 6.0f * sc);
        static const char* modes[GP_ERASE_MODE_COUNT] = { N_("Ponto"), N_("Traço") };
        igSetNextItemWidth(90.0f * sc);
        if (igBeginCombo("##gperasemode", TR(modes[t->erase_mode % GP_ERASE_MODE_COUNT]), 0)) {
            for (int i = 0; i < GP_ERASE_MODE_COUNT; i++)
                if (igSelectable_Bool(TR(modes[i]), t->erase_mode == i, 0, V2(0, 0))) t->erase_mode = (uint8_t)i;
            igEndCombo();
        }
        ui_tooltip(TR("Modo da borracha"), -1);
        igSameLine(0.0f, 6.0f * sc);
        igCheckbox(TR("Só a camada ativa"), &t->erase_active_only);
        ui_tooltip(TR("Ligado, a borracha (também a de caixa) apaga só a camada ativa; desligado, todas as camadas destravadas e visíveis"),
                   -1);
    }
    igSameLine(0.0f, 6.0f * sc);
    igSetNextItemWidth(100.0f * sc);
    bool has = g->layer_active >= 0 && g->layer_active < g->layer_count;
    if (igBeginCombo("##gpheadlayer", has ? g->layers[g->layer_active].name : TR("Sem camada ativa"), 0)) {
        layer_menu_items(app);
        igEndCombo();
    }
    ui_tooltip(TR("Camada ativa"), KM_GP_LAYER_MENU);
    // Blender's Drawing Plane and Stroke Placement, in the header
    static const char* places[GP_PLACE_COUNT] = { N_("Origem"), N_("Cursor 3D") };
    static const char* planes[GP_PLANE_COUNT] = { N_("Vista"), N_("Frente (X-Z)"), N_("Lado (Y-Z)"), N_("Topo (X-Y)"),
                                                  N_("Cursor 3D") };
    igSameLine(0.0f, 6.0f * sc);
    igSetNextItemWidth(110.0f * sc);
    if (igBeginCombo("##gpheadplane", TR(planes[t->plane % GP_PLANE_COUNT]), 0)) {
        igSeparatorText(TR("Plano de desenho"));
        for (int i = 0; i < GP_PLANE_COUNT; i++)
            if (igSelectable_Bool(TR(planes[i]), t->plane == i, 0, V2(0, 0))) t->plane = (uint8_t)i;
        igSeparatorText(TR("Posição do traço"));
        igPushID_Str("place");
        for (int i = 0; i < GP_PLACE_COUNT; i++)
            if (igSelectable_Bool(TR(places[i]), t->placement == i, 0, V2(0, 0))) t->placement = (uint8_t)i;
        igPopID();
        igEndCombo();
    }
    ui_tooltip(TR("Plano onde o traço é desenhado"), -1);
    igSameLine(0.0f, 6.0f * sc);
    if (ui_icon_button("##gpautokey", ICON_AN_AUTOKEY, app->autokey, NULL)) app->autokey = !app->autokey;
    ui_tooltip(app->autokey ? TR("Auto Key ligado: desenhar num quadro sem chave cria uma chave nova")
                            : TR("Auto Key desligado: o traço entra na chave que aparece no quadro"), -1);
    igSameLine(0.0f, 8.0f * sc);
    if (igButton(TR("Pincel"), V2(0, 0))) igOpenPopup_Str("##gpbrush", 0);
    if (igBeginPopup("##gpbrush", 0)) {
        igCheckbox(TR("Pressão no raio"), &t->pressure_radius);
        igCheckbox(TR("Pressão na força"), &t->pressure_strength);
        igCheckbox(TR("Desenho aditivo"), &t->additive);
        ui_tooltip(TR("Com o Auto Key, a chave nova começa com o desenho mostrado"), -1);
        stroke_options(t, sc);
        igEndPopup();
    }
}

// An object that shows nothing at this frame: a mark at its origin, where a click selects it
static void empty_markers(App* app, ImDrawList* dl) {
    const View3D* v = &app->view;
    const Scene* s = &app->scene;
    float sc = app->ui_scale;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_GPENCIL || !o->visible || !view3d_shows(v, o)) continue;
        if (app->mode == MODE_PAINT_GPENCIL && i == app->edit_object) continue; // the brush circle is there
        float x, y;
        if (!gpx_object_shows_nothing(s, o) || !view3d_project(v, object_world_pos(o), &x, &y) || !view3d_contains(v, x, y))
            continue;
        ImU32 c = o->selected ? COL32(255, 160, 50, 255) : COL32(200, 200, 200, 190);
        ImDrawList_AddCircle(dl, V2(x, y), 7.0f * sc, c, 20, 1.5f * sc);
        icon_draw_centered(dl, ICON_BRUSH, x + 8.0f * sc, y - 22.0f * sc, x + 24.0f * sc, y - 6.0f * sc, icon_size(), c);
    }
}

// A line over the bottom of the view with at most two buttons: what to do next, or why nothing shows. 0, 1 or 2.
static int view_banner(App* app, const char* id, int row, const char* text, const char* button, const char* second) {
    const View3D* v = &app->view;
    float sc = app->ui_scale;
    ImGuiStyle* style = igGetStyle();
    float w = style->WindowPadding.x * 2.0f;
    if (text) w += igCalcTextSize(text, NULL, false, -1.0f).x + 8.0f * sc;
    if (button) w += igCalcTextSize(button, NULL, true, -1.0f).x + style->FramePadding.x * 2.0f;
    if (second) w += igCalcTextSize(second, NULL, true, -1.0f).x + style->FramePadding.x * 2.0f + 6.0f * sc;
    float x = v->x + fmaxf(4.0f * sc, (v->w - w) * 0.5f);
    float y = v->y + v->h - (float)(row + 1) * (igGetFrameHeight() + 18.0f * sc) - 14.0f * sc;
    int hit = 0;
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing;
    igSetNextWindowBgAlpha(0.9f);
    if (ui_overlay_begin(id, x, y, flags)) {
        if (text) {
            igAlignTextToFramePadding();
            igTextUnformatted(text, NULL);
        }
        if (button) {
            if (text) igSameLine(0.0f, 8.0f * sc);
            if (igButton(button, V2(0, 0))) hit = 1;
        }
        if (second) {
            igSameLine(0.0f, 6.0f * sc);
            if (igButton(second, V2(0, 0))) hit = 2;
        }
    }
    ui_overlay_end();
    return hit;
}

static void view_banners(App* app) {
    Scene* s = &app->scene;
    View3D* v = &app->view;
    if (app->mode == MODE_OBJECT) { // the one-click way into Draw Mode
        // the 2D Animation tab on a scene without a drawing: the template's setup added to this scene, in one click
        if (app->workspace == WS_ANIM2D && v->modal == MODAL_NONE && !gpx_scene_has_gpencil(s)) {
            if (view_banner(app, "vp_gp_project", 0, TR("Esta cena ainda não tem desenho 2D"), TR("Criar projeto 2D"), NULL) == 1)
                app_gpencil_project_2d(app);
            return;
        }
        const Object* o = s->active >= 0 && s->active < s->object_count ? &s->objects[s->active] : NULL;
        if (o && o->type == OBJ_GPENCIL && o->selected && o->visible && v->modal == MODAL_NONE) {
            int hit = view_banner(app, "vp_gp_enter", 0, NULL, TR("Entrar no Modo Desenho"), TR("Modo Edição"));
            if (hit == 1) app_set_mode(app, MODE_PAINT_GPENCIL);
            if (hit == 2) app_toggle_edit_mode(app);
        }
        return;
    }
    if (app_gpencil_interpolating(app)) {
        int hit = view_banner(app, "vp_gp_interp", 2, NULL, TR("Confirmar"), TR("Cancelar"));
        if (hit == 1) app_gpencil_interp_confirm(app);
        if (hit == 2) {
            app_gpencil_cancel(app);
            app_set_status(app, "%s", TR("Interpolação cancelada"));
        }
        return;
    }
    if (app->mode != MODE_PAINT_GPENCIL) return;
    GpToolSettings* t = scene_gp_tool(s);
    GpData* g = mode_data(app);
    GpDrawApp* d = app->gp_draw;
    if (d && d->phase == GPP_FILL && d->fill_modal) { // a touch screen has no Esc
        if (view_banner(app, "vp_gp_fillmodal", 2, NULL, TR("Cancelar"), NULL) == 1) {
            app_gpencil_cancel(app);
            app_set_status(app, "%s", TR("Preenchimento cancelado"));
        }
        return;
    }
    if (!t || !g || app_gpencil_busy(app)) return;
    const Object* o = &s->objects[app->edit_object];
    int row = 0;
    if (t->tool != GP_TOOL_ERASE && t->tool != GP_TOOL_INTERPOLATE && gpx_plane_edge_on(v, s, o, t)) {
        int numpad = t->plane == GP_PLANE_FRONT ? 1 : t->plane == GP_PLANE_SIDE ? 3 : t->plane == GP_PLANE_TOP ? 7 : 0;
        int hit = view_banner(app, "vp_gp_plane", row++, TR("O plano de desenho está de lado"),
                              numpad ? TR("Olhar de frente para o plano") : NULL, TR("Desenhar no plano da vista"));
        if (hit == 1) view3d_axis_view(v, numpad, false);
        if (hit == 2) t->plane = GP_PLANE_VIEW;
    }
    if (t->tool == GP_TOOL_FILL && !gp_fill_material_fills(s, app->edit_object) &&
        view_banner(app, "vp_gp_fill", row++, TR("O material ativo não preenche"), TR("Novo material de preenchimento"),
                    NULL) == 1)
        new_gp_material(app, app->edit_object, GPX_MAT_FILL);
    // the last fill found the area open: how to close it, in one click
    if (d && d->fill_open && (t->tool != GP_TOOL_FILL || d->fill_object != app->edit_object ||
                              d->fill_frame != s->frame_current || memcmp(&d->fill_open_vp, &v->viewproj, sizeof(mat4))))
        d->fill_open = false;
    if (d && d->fill_open) {
        float next = gpx_fill_next_gap(t->fill.gap_px);
        char button[96];
        snprintf(button, sizeof button, TR("Fechar vãos em %d px e preencher"), (int)(next + 0.5f));
        int hit = view_banner(app, "vp_gp_open", row++,
                              next > 0.0f ? TR("Área aberta")
                                          : TR("Ainda aberta com Fechar vãos no máximo: feche o contorno com o lápis"),
                              next > 0.0f ? button : NULL, TR("Fechar"));
        if (hit == 1) app_gpencil_close_gaps(app);
        if (hit == 2) d->fill_open = false;
    }
    if (d && d->hidden_warning && (d->hidden_uid != g->uid || g->in_front)) d->hidden_warning = false;
    if (d && d->hidden_warning) {
        char text[160];
        const char* by = d->hidden_by >= 0 && d->hidden_by < s->object_count ? s->objects[d->hidden_by].name : "";
        snprintf(text, sizeof text, TR("Traço escondido atrás de %s"), by);
        int hit = view_banner(app, "vp_gp_hidden", row++, text, TR("Mostrar na frente"), TR("Fechar"));
        if (hit == 1) {
            g->in_front = true;
            undo_push(app, N_("Na frente"));
        }
        if (hit) d->hidden_warning = false;
    }
}

// Under the view's name: the layer and the keyframe the pencil is on
static void view_key_line(App* app, ImDrawList* dl) {
    const View3D* v = &app->view;
    const GpData* g = mode_data(app);
    if (!g || g->layer_active < 0 || g->layer_active >= g->layer_count) return;
    const GpLayer* l = &g->layers[g->layer_active];
    int frame = app->scene.frame_current, at = gp_layer_frame_at(l, frame), key = 0;
    char text[256];
    bool other = gpx_edits_other_key(g, frame, app->autokey, false, &key);
    if (l->lock) snprintf(text, sizeof text, TR("Camada %s: travada"), l->name);
    else if (l->hide) snprintf(text, sizeof text, TR("Camada %s: oculta"), l->name);
    else if (at < 0) snprintf(text, sizeof text, TR("Camada %s: o próximo traço cria a chave do quadro %d"), l->name, frame);
    else if (other) snprintf(text, sizeof text, TR("Camada %s: desenhando na chave do quadro %d"), l->name, key);
    else if (l->frames[at].frame != frame)
        snprintf(text, sizeof text, TR("Camada %s: o próximo traço cria a chave do quadro %d"), l->name, frame);
    else snprintf(text, sizeof text, TR("Camada %s: chave do quadro %d"), l->name, frame);
    float sc = app->ui_scale;
    ImVec2_c size = igCalcTextSize(text, NULL, false, -1.0f);
    ImVec2_c p = V2(v->x + (v->w - size.x) * 0.5f, v->y + v->h - size.y - 8.0f * sc);
    ImDrawList_AddText_Vec2(dl, V2(p.x + 1, p.y + 1), COL32(0, 0, 0, 200), text, NULL);
    ImDrawList_AddText_Vec2(dl, p, other || l->lock || l->hide ? COL32(255, 190, 90, 255) : COL32(235, 235, 235, 230), text, NULL);
}

static void bottom_text(App* app, ImDrawList* dl, const char* text) {
    const View3D* v = &app->view;
    float sc = app->ui_scale;
    float wrap = fmaxf(100.0f * sc, v->w - 24.0f * sc);
    ImVec2_c size = igCalcTextSize(text, NULL, false, wrap);
    ImVec2_c p = V2(v->x + (v->w - size.x) * 0.5f, v->y + v->h - size.y - 8.0f * sc);
    ImFont* font = igGetFont();
    float fs = igGetFontSize();
    ImDrawList_AddText_FontPtr(dl, font, fs, V2(p.x + 1, p.y + 1), COL32(0, 0, 0, 200), text, NULL, wrap, NULL);
    ImDrawList_AddText_FontPtr(dl, font, fs, p, COL32(235, 235, 235, 235), text, NULL, wrap, NULL);
}

// Visual Aids: the lines that close the gaps (cyan, as Blender), made again only when what they read changes
static void fill_aids_overlay(App* app, ImDrawList* dl) {
    static float* segs;
    static int count;
    static uint64_t made;
    const GpToolSettings* t = scene_gp_tool(&app->scene);
    if (!t || t->tool != GP_TOOL_FILL || !t->fill.show_aids || !(t->fill.gap_px > 0.0f)) {
        free(segs);
        segs = NULL, count = 0, made = 0;
        return;
    }
    const View3D* v = &app->view;
    int frame = app->scene.frame_current;
    uint64_t key = gp_fill_aids_key(&app->scene, app->edit_object, v, frame, &t->fill);
    if (key != made) {
        free(segs);
        count = gp_fill_aids(&app->scene, app->edit_object, v, frame, &t->fill, &segs);
        made = count >= 0 ? key : 0;
    }
    ImDrawList_PushClipRect(dl, V2(v->x, v->y), V2(v->x + v->w, v->y + v->h), true);
    for (int i = 0; i < count; i++)
        ImDrawList_AddLine(dl, V2(segs[4 * i], segs[4 * i + 1]), V2(segs[4 * i + 2], segs[4 * i + 3]),
                           COL32(0, 255, 255, 235), 1.5f * app->ui_scale);
    ImDrawList_PopClipRect(dl);
}

// A shape being made: its handles while it waits, and what to do over the bottom of the view (wrapped on a narrow one)
static void shape_overlay(App* app, ImDrawList* dl, const GpShape* sh) {
    float sc = app->ui_scale;
    if (sh->phase != GPS_DRAG || sh->chained) {
        static float xy[GP_SHAPE_MAX_CTRL][2];
        static uint8_t kind[GP_SHAPE_MAX_CTRL];
        int n = gp_shape_handles(sh, xy, kind, GP_SHAPE_MAX_CTRL), piece = gp_shape_piece(sh->kind);
        // while a piece follows the pointer, the dots are the points placed (not handles to take: a press places the next)
        bool following = sh->phase == GPS_POLY || sh->phase == GPS_DRAG;
        if (following) n -= piece;
        float r = (following ? 3.0f : platform_touch_screen() ? 9.0f : 5.0f) * sc;
        for (int i = 0; i < n; i++) // the guide from each control point to its end
            if (kind[i]) {
                int to = sh->kind == GP_SHAPE_CURVE && i % piece == 2 ? i + 1 : i - 1;
                ImDrawList_AddLine(dl, V2(xy[i][0], xy[i][1]), V2(xy[to][0], xy[to][1]), COL32(255, 150, 40, 150), sc);
                if (sh->kind == GP_SHAPE_ARC)
                    ImDrawList_AddLine(dl, V2(xy[i][0], xy[i][1]), V2(xy[i + 1][0], xy[i + 1][1]), COL32(255, 150, 40, 150), sc);
            }
        for (int i = 0; i < n; i++) { // ends orange, control points light
            ImDrawList_AddCircleFilled(dl, V2(xy[i][0], xy[i][1]), r,
                                       kind[i] ? COL32(255, 225, 170, 235) : COL32(255, 150, 40, 230), 20);
            ImDrawList_AddCircle(dl, V2(xy[i][0], xy[i][1]), r, COL32(20, 20, 20, 230), 20, 1.5f * sc);
        }
    }
    bottom_text(app, dl, TR(gp_shape_status_msgid(sh)));
}

#define GP_OUTLINE_POINTS 60000 // the most the outline of selected fill-only strokes draws in a frame

// The renderer's highlight follows the strokes' lines; a selected stroke whose material shows no line (a bucket fill) has
// none, so its outline is drawn here
static void edit_fill_outlines(App* app, ImDrawList* dl) {
    const Scene* s = &app->scene;
    const View3D* v = &app->view;
    int object = app->edit_object;
    if (object < 0 || object >= s->object_count) return;
    const Object* o = &s->objects[object];
    const GpData* g = object_gpencil_c(s, o);
    if (!g || !o->visible || !view3d_shows(v, o)) return;
    mat4 m = object_matrix(o);
    int budget = GP_OUTLINE_POINTS;
    static ImVec2_c pts[2048];
    ImDrawList_PushClipRect(dl, V2(v->x, v->y), V2(v->x + v->w, v->y + v->h), true);
    for (int li = 0; li < g->layer_count && budget > 0; li++) {
        const GpLayer* l = &g->layers[li];
        int at = l->hide ? -1 : gp_layer_frame_at(l, s->frame_current);
        const GpDrawing* d = at >= 0 ? l->frames[at].drawing : NULL;
        for (int k = 0; d && d->sel_count && k < d->stroke_count && budget > 0; k++) {
            if (!gp_drawing_sel_get(d, k)) continue;
            const GpPoint* p = NULL;
            const GpStroke* st = gp_drawing_stroke(d, k, &p);
            int slot = st->mat >= o->slot_count ? o->slot_count - 1 : st->mat;
            int mi = slot >= 0 ? o->mat_slots[slot] : -1;
            if (mi < 0 || mi >= s->material_count || !s->materials[mi].is_gpencil) continue;
            const MaterialGpStyle* style = &s->materials[mi].gp;
            if (style->show_stroke && style->stroke_rgba[3] > 0.0f) continue;
            int step = st->count / 2000 + 1, n = 0;
            for (int i = 0; i < st->count && n < 2048; i += step) {
                float x, y;
                if (view3d_project(v, mat4_mul_point(m, p[i].co), &x, &y)) pts[n++] = V2(x, y);
            }
            budget -= n;
            if (n > 1) ImDrawList_AddPolyline(dl, pts, n, COL32(255, 156, 0, 255), 2.0f * app->ui_scale,
                                              st->cyclic ? ImDrawFlags_Closed : 0);
        }
    }
    ImDrawList_PopClipRect(dl);
}

// Under Edit Mode's view: how many strokes are selected and what to do
static void edit_status(App* app, ImDrawList* dl) {
    const GpData* g = mode_data(app);
    if (!g) return;
    int total = 0;
    for (int li = 0; li < g->layer_count; li++) {
        const GpLayer* l = &g->layers[li];
        int at = l->hide || l->lock ? -1 : gp_layer_frame_at(l, app->scene.frame_current);
        if (at >= 0) total += l->frames[at].drawing->stroke_count;
    }
    int selected = gp_edit_selected_count(&app->scene, app->edit_object, app->scene.frame_current);
    char text[320];
    if (!total)
        snprintf(text, sizeof text, "%s", TR("Nenhum traço para selecionar neste quadro (camadas travadas e ocultas ficam fora)"));
    else if (platform_touch_screen())
        snprintf(text, sizeof text, TR("%d de %d traços selecionados. Toque num traço ou arraste uma caixa; Shift da barra soma; G, R e S da barra transformam, Duplicar copia e X exclui"),
                 selected, total);
    else
        snprintf(text, sizeof text, TR("%d de %d traços selecionados. Clique num traço ou arraste uma caixa; Shift soma, Ctrl na caixa tira; G, R e S transformam, Shift+D duplica e X exclui"),
                 selected, total);
    bottom_text(app, dl, text);
}

// Blender's header while interpolating: "Shift: N%", between which keys, and what ends it
static void interp_status(App* app, ImDrawList* dl) {
    const GpInterp* it = app->gp_draw->interp;
    if (!it || !it->count) return;
    char text[384];
    snprintf(text, sizeof text,
             platform_touch_screen()
                 ? TR("Interpolar: Shift %d%% (posição %d%% entre os quadros %d e %d). Arraste um dedo para os lados e toque em Confirmar")
                 : TR("Interpolar: Shift %d%% (posição %d%% entre os quadros %d e %d). Mova o mouse (pelo menu ou barra: arraste) ou use a roda; clique, Enter ou Confirmar aplicam, Esc cancela"),
             (int)lroundf(it->shift * 100.0f), (int)lroundf((it->base + it->shift) * 100.0f), it->layers[0].prev_frame,
             it->layers[0].next_frame);
    bottom_text(app, dl, text);
}

void ui_gpencil_viewport(App* app, ImDrawList* dl, bool active) {
    const ViewOverlays* ov = &app->view.ov;
    if (ov->show && ov->extras) empty_markers(app, dl); // Blender's Extras overlay, as the empties
    if (app->mode == MODE_EDIT_GPENCIL) edit_fill_outlines(app, dl); // in every view
    if (!active) return;
    view_banners(app);
    if (app_gpencil_interpolating(app)) {
        interp_status(app, dl);
        return;
    }
    if (app->mode == MODE_EDIT_GPENCIL) {
        if (ov->show && ov->text_info) edit_status(app, dl);
        return;
    }
    if (app->mode != MODE_PAINT_GPENCIL) return;
    const GpDrawApp* d = app->gp_draw;
    bool shaping = d && d->phase == GPP_SHAPE && d->shape;
    fill_aids_overlay(app, dl);
    if (d && d->phase == GPP_FILL && d->fill_modal) {
        const GpToolSettings* ft = scene_gp_tool(&app->scene);
        if (!ft) return;
        char text[320];
        snprintf(text, sizeof text,
                 platform_touch_screen()
                     ? TR("Fechar vãos %d px (%s): ajuste em Opções do balde e toque na área para preencher")
                     : TR("Fechar vãos %d px (%s): roda ou PageUp / PageDown mudam, S: Estender / Raio, D: colisão, clique preenche, Esc cancela"),
                 (int)(ft->fill.gap_px + 0.5f),
                 TR(ft->fill.gap_mode == GP_FILL_RADIUS ? N_("Raio")
                    : ft->fill.collide                  ? N_("Estender com colisão")
                                                        : N_("Estender")));
        bottom_text(app, dl, text);
        return;
    }
    if (shaping) shape_overlay(app, dl, d->shape);
    else if (ov->show && ov->text_info) view_key_line(app, dl);
    if (shaping && !app->brush_modal) return; // the handles in place of the brush circle
    if (d && d->phase == GPP_BOX_ERASE) { // the rectangle in place of the brush circle
        if (!d->box_dragging) return;
        ImVec2_c m = igGetIO_Nil()->MousePos;
        ImVec2_c lo = V2(fminf(d->box_x0, m.x), fminf(d->box_y0, m.y)), hi = V2(fmaxf(d->box_x0, m.x), fmaxf(d->box_y0, m.y));
        ImDrawList_AddRectFilled(dl, lo, hi, COL32(255, 120, 120, 36), 0.0f, 0);
        ImDrawList_AddRect(dl, lo, hi, COL32(255, 120, 120, 230), 0.0f, 1.5f * app->ui_scale, 0);
        return;
    }
    const GpToolSettings* t = scene_gp_tool(&app->scene);
    ImGuiIO* io = igGetIO_Nil();
    if (!t || (!app->brush_modal && (!view3d_contains(&app->view, io->MousePos.x, io->MousePos.y) || !app_view_mouse_free(app))))
        return;
    bool erase = t->tool == GP_TOOL_ERASE || io->KeyCtrl || (app->gp_draw && app->gp_draw->phase == GPP_ERASE);
    if ((t->tool == GP_TOOL_FILL || t->tool == GP_TOOL_INTERPOLATE) && !erase && !app->brush_modal) return; // no brush
    ImVec2_c c = io->MousePos;
    if (app->brush_modal) c.x = app->brush_modal_x; // F: the circle stays, the mouse sizes it
    float r = erase ? t->erase_radius_px : t->tool == GP_TOOL_FILL ? t->fill.thickness_px : t->radius_px;
    ImDrawList_AddCircle(dl, c, r, erase ? COL32(255, 120, 120, 210) : COL32(255, 255, 255, 200), 64,
                         1.5f * app->ui_scale);
}

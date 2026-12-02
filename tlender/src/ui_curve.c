// Curves in the UI: Add > Curve, the Data tab of curves (Blender's Shape, Geometry, Bevel, Active Spline panels), the
// Edit Mode menus (Curve, Control Points, Segments, the context menu, V and X) and Object > Convert.
#include <stdio.h>
#include <string.h>

#include "curve_edit.h"
#include "app_text3d.h"
#include "ui.h"

#include "type_icons.h"

void ui_curve_add_menu(App* app) {
    for (int p = 0; p < CURVE_PRIM_COUNT; p++)
        if (ui_menu_item(icon_curve_primitive(p), TR(curve_primitive_name(p)), -1, false, true)) app_add_curve(app, p);
    if (!app_edit_curve(app)) { // I28: the text, the loft and the wrap (Object Mode)
        igSeparator();
        if (ui_menu_item(ICON_CURVE, TR("Texto 3D"), -1, false, true)) app_add_text3d(app);
        static LoftSettings ls;
        static bool ls_set;
        if (!ls_set) loft_defaults(&ls), ls_set = true;
        if (ui_menu_item(ICON_MESH, TR("Loft pelas curvas selecionadas"), -1, false, true)) app_loft_selected(app, &ls);
        ui_tooltip(TR("Uma superfície que passa pelas curvas selecionadas, na ordem em que foram escolhidas (a ativa por último)"), -1);
        if (ui_menu_item(ICON_MODIFIER, TR("Spline Wrap na malha ativa"), -1, false, true)) app_spline_wrap_add(app);
        ui_tooltip(TR("A malha ativa ganha um Spline Wrap ao longo da outra curva selecionada"), -1);
    }
}

void ui_curve_add_search(App* app, UiSearch* sr) {
    char text[160];
    for (int p = 0; p < CURVE_PRIM_COUNT; p++) {
        snprintf(text, sizeof text, "%s %s", TR(curve_primitive_name(p)), TR("Curva"));
        if (ui_search_match(text, sr->query) && ui_search_item(sr, icon_curve_primitive(p), TR(curve_primitive_name(p)), TR("Curva"))) {
            app_add_curve(app, p);
            igCloseCurrentPopup();
        }
    }
}

// The V menu (Blender's Set Handle Type).
static void handle_menu_items(App* app) {
    static const int types[] = { CV_HANDLE_AUTO, CV_HANDLE_VECTOR, CV_HANDLE_ALIGNED, CV_HANDLE_FREE };
    for (int i = 0; i < 4; i++)
        if (ui_menu_item(ICON_CURVE, TR(curve_handle_type_name(types[i])), -1, false, true)) app_curve_set_handle(app, types[i]);
    if (ui_menu_item(ICON_NONE, TR("Alternar livre/alinhada"), -1, false, true)) app_curve_set_handle(app, CURVE_HANDLE_SET_TOGGLE);
}

static void type_menu_items(App* app) {
    static const int types[] = { CURVE_POLY, CURVE_BEZIER, CURVE_NURBS };
    for (int i = 0; i < 3; i++)
        if (ui_menu_item(ICON_CURVE, TR(curve_spline_type_name(types[i])), -1, false, true)) app_curve_set_type(app, types[i]);
}

static void control_points_items(App* app) {
    if (ui_menu_item(ICON_TOOL_EXTRUDE, TR("Extrudar"), KM_EXTRUDE, false, true)) app_curve_extrude(app);
    if (ui_menu_item(ICON_NONE, TR("Inclinação"), KM_CURVE_TILT, false, true)) app_curve_modal_begin(app, 1, igGetIO_Nil()->MousePos.x, igGetIO_Nil()->MousePos.y);
    if (ui_menu_item_text(ICON_NONE, TR("Raio"), "Alt+S", false, true))
        app_curve_modal_begin(app, 2, igGetIO_Nil()->MousePos.x, igGetIO_Nil()->MousePos.y);
    if (ui_begin_menu(ICON_NONE, TR("Tipo de alça"), true)) {
        handle_menu_items(app);
        ui_end_menu();
    }
    if (ui_menu_item(ICON_NONE, TR("Suavizar"), -1, false, true)) app_curve_smooth(app);
}

static void segments_items(App* app) {
    if (ui_menu_item(ICON_NONE, TR("Subdividir"), -1, false, true)) app_curve_subdivide(app, 1);
    if (ui_menu_item(ICON_NONE, TR("Inverter direção"), -1, false, true)) app_curve_switch_direction(app);
    if (ui_menu_item(ICON_NONE, TR("Fazer segmento"), KM_CURVE_MAKE_SEGMENT, false, true)) app_curve_make_segment(app);
    if (ui_menu_item(ICON_NONE, TR("Alternar cíclica"), KM_CURVE_CYCLIC, false, true)) app_curve_toggle_cyclic(app);
    if (ui_begin_menu(ICON_NONE, TR("Tipo de spline"), true)) {
        type_menu_items(app);
        ui_end_menu();
    }
}

// The edit display options (Blender's overlay: Handles, Normals).
static void display_items(App* app) {
    static const char* modes[3] = { N_("Nenhuma"), N_("Selecionadas"), N_("Todas") };
    if (ui_begin_menu(ICON_NONE, TR("Mostrar alças"), true)) {
        for (int i = 0; i < 3; i++)
            if (ui_menu_item(ICON_NONE, TR(modes[i]), -1, app->curve_handles == i, true)) app->curve_handles = i;
        ui_end_menu();
    }
    if (ui_menu_item(ICON_NONE, TR("Mostrar normais"), -1, app->curve_normals, true)) app->curve_normals = !app->curve_normals;
}

void ui_curve_select_items(App* app) {
    if (!app_edit_curve(app)) return;
    if (ui_menu_item(ICON_NONE, TR("Selecionar ligados"), KM_SELECT_LINKED, false, true)) app_curve_select_linked(app, false, 0, 0, false);
}

// The header menus of a curve's Edit Mode.
void ui_curve_edit_menus(App* app) {
    if (!app_edit_curve(app)) return;
    if (ui_vp_menu_begin(TR("Curva"), "vpm_curve")) {
        if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), KM_EDIT_DUPLICATE, false, true)) app_curve_duplicate(app);
        if (ui_menu_item(ICON_TRASH, TR("Excluir..."), KM_DELETE, false, true)) app->open_curve_delete_menu = true;
        igSeparator();
        ui_show_hide_menu(app);
        display_items(app);
        ui_vp_menu_end();
    }
    if (ui_vp_menu_begin(TR("Pontos de controle"), "vpm_cpoints")) {
        control_points_items(app);
        ui_vp_menu_end();
    }
    if (ui_vp_menu_begin(TR("Segmentos"), "vpm_segments")) {
        segments_items(app);
        ui_vp_menu_end();
    }
}

void ui_curve_context_menu(App* app) {
    igSeparatorText(TR("Curva"));
    if (ui_menu_item(ICON_NONE, TR("Subdividir"), -1, false, true)) app_curve_subdivide(app, 1);
    if (ui_menu_item(ICON_NONE, TR("Inverter direção"), -1, false, true)) app_curve_switch_direction(app);
    igSeparator();
    if (ui_menu_item(ICON_TOOL_EXTRUDE, TR("Extrudar"), KM_EXTRUDE, false, true)) app_curve_extrude(app);
    if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), KM_EDIT_DUPLICATE, false, true)) app_curve_duplicate(app);
    if (ui_menu_item(ICON_NONE, TR("Fazer segmento"), KM_CURVE_MAKE_SEGMENT, false, true)) app_curve_make_segment(app);
    if (ui_menu_item(ICON_NONE, TR("Alternar cíclica"), KM_CURVE_CYCLIC, false, true)) app_curve_toggle_cyclic(app);
    if (ui_begin_menu(ICON_NONE, TR("Tipo de alça"), true)) {
        handle_menu_items(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_NONE, TR("Tipo de spline"), true)) {
        type_menu_items(app);
        ui_end_menu();
    }
    if (ui_menu_item(ICON_NONE, TR("Suavizar"), -1, false, true)) app_curve_smooth(app);
    igSeparator();
    if (ui_menu_item(ICON_TRASH, TR("Excluir vértices"), -1, false, true)) app_curve_delete(app, CURVE_DELETE_VERTICES);
    if (ui_menu_item(ICON_TRASH, TR("Excluir segmentos"), -1, false, true)) app_curve_delete(app, CURVE_DELETE_SEGMENTS);
}

// The V (handle type) and X (delete) popups.
void ui_curve_popups(App* app) {
    if (app->open_curve_handle_menu) {
        igOpenPopup_Str("curve_handle_menu", ImGuiPopupFlags_None);
        app->open_curve_handle_menu = false;
    }
    if (igBeginPopup("curve_handle_menu", 0)) {
        igSeparatorText(TR("Tipo de alça"));
        handle_menu_items(app);
        igEndPopup();
    }
    if (app->open_curve_delete_menu) {
        igOpenPopup_Str("curve_delete_menu", ImGuiPopupFlags_None);
        app->open_curve_delete_menu = false;
    }
    if (igBeginPopup("curve_delete_menu", 0)) {
        igSeparatorText(TR("Excluir"));
        if (ui_menu_item(ICON_TRASH, TR("Vértices"), -1, false, true)) app_curve_delete(app, CURVE_DELETE_VERTICES);
        if (ui_menu_item(ICON_TRASH, TR("Segmentos"), -1, false, true)) app_curve_delete(app, CURVE_DELETE_SEGMENTS);
        igEndPopup();
    }
}

void ui_convert_menu(App* app) {
    bool any = scene_selected_count(&app->scene) > 0;
    if (ui_begin_menu(ICON_NONE, TR("Converter"), any)) {
        if (ui_menu_item(ICON_MESH, TR("Malha"), -1, false, true)) app_convert(app, true);
        if (ui_menu_item(ICON_CURVE, TR("Curva"), -1, false, true)) app_convert(app, false);
        ui_end_menu();
    }
}

// A curve object picker by name (bevel / taper objects): "" for none. True when changed.
static bool curve_object_combo(App* app, const char* label, char* name, int cap, const Object* self) {
    Scene* s = &app->scene;
    bool changed = false;
    ui_prop_label(label);
    igSetNextItemWidth(-1);
    igPushID_Str(label);
    if (igBeginCombo("##obj", name[0] ? name : TR("(nenhum)"), 0)) {
        if (igSelectable_Bool(TR("(nenhum)"), !name[0], 0, V2(0, 0))) {
            name[0] = '\0';
            changed = true;
        }
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            if (o->type != OBJ_CURVE || o == self) continue;
            igPushID_Int(i);
            if (igSelectable_Bool(o->name, strcmp(o->name, name) == 0, 0, V2(0, 0))) {
                snprintf(name, (size_t)cap, "%s", o->name);
                changed = true;
            }
            igPopID();
        }
        igEndCombo();
    }
    igPopID();
    return changed;
}

// Blender's Curve data properties.
void ui_curve_data_tab(App* app, Object* o) {
    Scene* s = &app->scene;
    Curve* cu = object_curve(s, o);
    if (!cu) return;
    bool changed = false, edited = false;
    int points = curve_point_count(cu);
    igSeparatorText(TR("Curva"));
    igText(TR("Splines: %d   Pontos: %d"), cu->spline_count, points);
    if (o->mesh >= 0) {
        const Mesh* m = &s->meshes[o->mesh];
        igText(TR("Malha avaliada: %u vértices, %u faces"), m->vert_count, m->face_count);
    }
    if (cu->text) { // I28: a 3D text
        static TextData edit;
        static const Curve* edit_of;
        if (edit_of != cu) edit = *cu->text, edit_of = cu;
        if (ui_panel_begin("curve_text", TR("Texto"), true, NULL)) {
            igInputTextMultiline("##t3text", edit.text, sizeof edit.text, V2(-1, 60 * app->ui_scale), 0, NULL, NULL);
            bool done = igIsItemDeactivatedAfterEdit();
            ui_prop_label(TR("Fonte"));
            igSetNextItemWidth(-1);
            igInputTextWithHint("##t3font", text3d_default_font(), edit.font, sizeof edit.font, 0, NULL, NULL);
            done = done || igIsItemDeactivatedAfterEdit();
            ui_tooltip(TR("Arquivo .ttf ou .otf; vazio: a fonte do sistema"), -1);
            bool ch = ui_prop_slider_float(TR("Tamanho"), &edit.size, 0.01f, 10.0f, "%.3f");
            done = done || (ch && !igIsItemActive());
            ch = ui_prop_slider_float(TR("Espaço entre letras"), &edit.char_spacing, 0.0f, 3.0f, "%.2f");
            done = done || (ch && !igIsItemActive()) || igIsItemDeactivatedAfterEdit();
            ch = ui_prop_slider_float(TR("Espaço entre linhas"), &edit.line_spacing, 0.0f, 3.0f, "%.2f");
            done = done || (ch && !igIsItemActive()) || igIsItemDeactivatedAfterEdit();
            static const char* const aligns[3] = { N_("Esquerda"), N_("Centro"), N_("Direita") };
            const char* al[3] = { TR(aligns[0]), TR(aligns[1]), TR(aligns[2]) };
            if (ui_prop_combo(TR("Alinhamento"), &edit.align, al, 3)) done = true;
            if (done && memcmp(&edit, cu->text, sizeof edit) != 0 && !app_text3d_update(app, &edit, true)) edit = *cu->text;
            igTextDisabled("%s", TR("Profundidade e chanfro: Geometria > Extrusão e Bevel"));
            ui_panel_end();
        }
    }
    if (ui_panel_begin("curve_shape", TR("Forma"), true, NULL)) {
        int dim = cu->is_3d ? 1 : 0;
        const char* dims[2] = { "2D", "3D" };
        if (ui_prop_combo(TR("Dimensões"), &dim, dims, 2)) {
            cu->is_3d = dim == 1;
            if (cu->is_3d && (cu->fill & 3) == 3) cu->fill = 3; // Both -> Half
            changed = true;
        }
        edited |= ui_prop_edited();
        changed |= ui_prop_int(TR("Resolução (prévia)"), &cu->resolu, 0.2f, 1, 64, "%d");
        edited |= ui_prop_edited();
        changed |= ui_prop_int(TR("Resolução (render)"), &cu->resolu_ren, 0.2f, 0, 1024, "%d");
        edited |= ui_prop_edited();
        if (cu->is_3d) {
            const char* twist[3] = { TR("Z para cima"), TR("Mínima"), TR("Tangente") };
            changed |= ui_prop_combo(TR("Método de torção"), &cu->twist_mode, twist, 3);
            edited |= ui_prop_edited();
            changed |= ui_prop_float(TR("Suavizar torção"), &cu->twist_smooth, 0.05f, 0.0f, 1000.0f, "%.2f");
            edited |= ui_prop_edited();
        }
        // fill mode: 3D Full / Back / Front / Half; 2D None / Back / Front / Both (the same bits)
        int fill = cu->fill & 3;
        const char* fills3[4] = { TR("Cheio"), TR("Atrás"), TR("Frente"), TR("Metade") };
        const char* fills2[4] = { TR("Nenhum"), TR("Atrás"), TR("Frente"), TR("Ambos") };
        if (ui_prop_combo(TR("Preenchimento"), &fill, cu->is_3d ? fills3 : fills2, 4)) {
            cu->fill = (uint8_t)fill;
            changed = true;
        }
        edited |= ui_prop_edited();
        ui_panel_end();
    }
    if (ui_panel_begin("curve_geometry", TR("Geometria"), true, NULL)) {
        changed |= ui_prop_float(TR("Deslocamento"), &cu->offset, 0.005f, -100.0f, 100.0f, "%.3f m");
        edited |= ui_prop_edited();
        changed |= ui_prop_float(TR("Extrusão"), &cu->extrude, 0.005f, 0.0f, 1000.0f, "%.3f m");
        edited |= ui_prop_edited();
        if (curve_object_combo(app, TR("Objeto de afunilamento"), cu->taper_object, TL_CURVE_NAME_LEN, o)) changed = edited = true;
        const char* tmodes[3] = { TR("Substituir"), TR("Multiplicar"), TR("Somar") };
        changed |= ui_prop_combo(TR("Raio do afunilamento"), &cu->taper_mode, tmodes, 3);
        edited |= ui_prop_edited();
        changed |= ui_prop_check(TR("Mapear afunilamento"), &cu->map_taper);
        edited |= ui_prop_edited();
        ui_panel_end();
    }
    if (ui_panel_begin("curve_bevel", TR("Chanfro"), true, NULL)) {
        const char* bmodes[2] = { TR("Redondo"), TR("Objeto") };
        changed |= ui_prop_combo(TR("Modo"), &cu->bevel_mode, bmodes, 2);
        edited |= ui_prop_edited();
        if (cu->bevel_mode == CURVE_BEVEL_ROUND) {
            changed |= ui_prop_float(TR("Profundidade"), &cu->bevel_depth, 0.002f, 0.0f, 1000.0f, "%.3f m");
            edited |= ui_prop_edited();
            ui_next_limits(UI_HARD_RANGE); // the curve's arrays
            changed |= ui_prop_int(TR("Resolução"), &cu->bevel_res, 0.1f, 0, TL_CURVE_MAX_BEVEL_RESOLU, "%d");
            edited |= ui_prop_edited();
        } else if (curve_object_combo(app, TR("Objeto"), cu->bevel_object, TL_CURVE_NAME_LEN, o)) {
            changed = edited = true;
        }
        changed |= ui_prop_check(TR("Preencher pontas"), &cu->fill_caps);
        edited |= ui_prop_edited();
        ui_panel_end();
    }
    int as = cu->active_spline >= 0 && cu->active_spline < cu->spline_count ? cu->active_spline : (cu->spline_count ? 0 : -1);
    if (as >= 0 && ui_panel_begin("curve_spline", TR("Spline ativa"), true, NULL)) {
        CurveSpline* sp = &cu->splines[as];
        igText("%s, %d %s", TR(curve_spline_type_name(sp->type)), sp->count, TR("pontos"));
        changed |= ui_prop_check(TR("Cíclica"), &sp->cyclic);
        edited |= ui_prop_edited();
        if (sp->type == CURVE_NURBS) {
            changed |= ui_prop_check(TR("Pontas (endpoint)"), &sp->endpoint);
            edited |= ui_prop_edited();
            changed |= ui_prop_check(TR("Bézier"), &sp->bezier);
            edited |= ui_prop_edited();
            int order = sp->order;
            ui_next_limits(UI_HARD_RANGE); // the curve's arrays
            if (ui_prop_int(TR("Ordem"), &order, 0.1f, 2, TL_CURVE_MAX_ORDER, "%d")) {
                sp->order = (uint8_t)order;
                changed = true;
            }
            edited |= ui_prop_edited();
            if (!spline_valid(sp)) igTextColored(V4(0.9f, 0.6f, 0.2f, 1.0f), "%s", TR("Pontos de menos para a ordem e os nós"));
        }
        ui_next_limits(UI_HARD_RANGE); // the curve's arrays
        changed |= ui_prop_int(TR("Resolução"), &sp->resolu, 0.2f, 1, TL_CURVE_MAX_RESOLU, "%d");
        edited |= ui_prop_edited();
        changed |= ui_prop_check(TR("Suave"), &sp->smooth);
        edited |= ui_prop_edited();
        const char* interps[4] = { TR("Linear"), TR("Cardinal"), "B-Spline", TR("Suave (ease)") };
        int ti = sp->tilt_interp, ri = sp->radius_interp;
        if (ui_prop_combo(TR("Interpolação da inclinação"), &ti, interps, 4)) sp->tilt_interp = (uint8_t)ti, changed = true;
        edited |= ui_prop_edited();
        if (ui_prop_combo(TR("Interpolação do raio"), &ri, interps, 4)) sp->radius_interp = (uint8_t)ri, changed = true;
        edited |= ui_prop_edited();
        ui_panel_end();
    }
    if (changed) {
        curve_changed(cu);
        app_evaluate(app);
    }
    if (edited) undo_push(app, N_("Propriedades da curva"));
}

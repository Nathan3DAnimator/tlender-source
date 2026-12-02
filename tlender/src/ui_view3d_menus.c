// The 3D view header's menus, like Blender's: View, Select, Add and the menus of the mode, right of the mode dropdown
// (Object Mode: Object; a mesh's Edit Mode: Mesh, Vertex, Edge, Face, UV; an armature's: Armature; Pose Mode: Pose; a
// curve's: Curve, Control Points, Segments; Sculpt Mode: Sculpt, Mask, Face Sets; Texture Paint: Texturing; Weight
// Paint: Weights; Sculpt Curves: Select, Curves). The
// ones of ui.c's table (ui.h, UiMenuId) are also searched by F3 and kept by Quick Favorites.
#include <stdio.h>
#include <string.h>

#include "app_assets.h"
#include "object_ops.h"
#include "app_collections.h"
#include "app_merge.h"
#include "type_icons.h"
#include "ui.h"

// --- The header: labels that open popups, or one menu with them all when the view is narrow ----------------------

static struct {
    bool collapsed;  // drawing inside the one menu (each menu is a submenu)
    bool measuring;  // adding up the labels' width (nothing drawn)
    float measure_w; // the measured width
    ImGuiID open_prev, open_now, open_at_press; // the header popup open last frame / now / when the mouse went down
    float drawn_w;
} s_vpm;

bool ui_vp_menu_begin(const char* label, const char* id) {
    float sc = ui_s();
    if (s_vpm.measuring) {
        s_vpm.measure_w += igCalcTextSize(label, NULL, true, -1).x + 10.0f * sc;
        return false;
    }
    if (s_vpm.collapsed) return ui_begin_menu(ICON_NONE, label, true);
    ImGuiID hid = igGetID_Str(id);
    igSameLine(0.0f, 10.0f * sc);
    igAlignTextToFramePadding();
    bool open = igIsPopupOpen_Str(id, 0);
    bool clicked = igSelectable_Bool(label, open, ImGuiSelectableFlags_NoAutoClosePopups,
                                     V2(igCalcTextSize(label, NULL, true, -1).x, 0));
    bool hovered = igIsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup);
    if (clicked && s_vpm.open_at_press != hid) igOpenPopup_Str(id, 0); // a click on the open one closes it (Blender)
    else if (!open && hovered && s_vpm.open_prev && s_vpm.open_prev != hid) igOpenPopup_Str(id, 0); // as in a menu bar
    ImVec2_c mn = igGetItemRectMin(), mx = igGetItemRectMax();
    igSetNextWindowPos(V2(mn.x - 4.0f * sc, mx.y + 6.0f * sc), ImGuiCond_Appearing, V2(0, 0));
    if (!igBeginPopup(id, 0)) return false;
    s_vpm.open_now = hid;
    return true;
}

void ui_vp_menu_end(void) {
    if (s_vpm.collapsed) ui_end_menu();
    else igEndPopup();
}

static void reg_menu(App* app, const char* label, const char* id, int menu) {
    if (ui_vp_menu_begin(TR(label), id)) {
        ui_menu_run(app, menu);
        ui_vp_menu_end();
    }
}

// The menus of the mode, in Blender's order (after View).
void ui_vp_mode_menus(App* app) {
    switch (app->mode) {
    case MODE_OBJECT:
        reg_menu(app, N_("Selecionar"), "vpm_select", UIMENU_SELECT);
        reg_menu(app, N_("Adicionar"), "vpm_add", UIMENU_ADD);
        reg_menu(app, N_("Objeto"), "vpm_object", UIMENU_OBJECT);
        break;
    case MODE_EDIT:
        reg_menu(app, N_("Selecionar"), "vpm_select", UIMENU_SELECT);
        reg_menu(app, N_("Adicionar"), "vpm_add", UIMENU_ADD);
        if (app_edit_mesh(app)) {
            reg_menu(app, N_("Malha"), "vpm_mesh", UIMENU_MESH);
            reg_menu(app, N_("Vértice"), "vpm_vertex", UIMENU_VERTEX);
            reg_menu(app, N_("Aresta"), "vpm_edge", UIMENU_EDGE);
            reg_menu(app, N_("Face"), "vpm_face", UIMENU_FACE);
            reg_menu(app, N_("UV"), "vpm_uv", UIMENU_UV);
        } else if (app_edit_armature(app)) {
            reg_menu(app, N_("Armature"), "vpm_armature", UIMENU_ARMATURE);
        } else {
            ui_curve_edit_menus(app);
        }
        break;
    case MODE_EDIT_GPENCIL:
        reg_menu(app, N_("Selecionar"), "vpm_select", UIMENU_SELECT);
        break;
    case MODE_POSE:
        reg_menu(app, N_("Selecionar"), "vpm_select", UIMENU_SELECT);
        reg_menu(app, N_("Pose"), "vpm_pose", UIMENU_POSE);
        break;
    case MODE_SCULPT: ui_sculpt_main_menus(app); break;
    case MODE_TEXTURE_PAINT: ui_texpaint_main_menus(app); break;
    case MODE_WEIGHT_PAINT: ui_weights_header_menu(app); break;           // Weights (ui_mode_menus.c)
    case MODE_SCULPT_CURVES: ui_curves_sculpt_header_menus(app); break;   // Select, Curves
    default: break;
    }
}

// View and the menus of the mode; a profile with header menus of its own draws those (ui_menus.h).
static void header_list(App* app) {
    if (ui_menus_header_draw(app)) return;
    reg_menu(app, N_("Exibir"), "vpm_view", UIMENU_VIEW);
    ui_vp_mode_menus(app);
}

// The three lines of the collapsed menu (Blender's header menus collapsed into one).
static bool collapsed_button(float sc) {
    float h = igGetFrameHeight();
    igSameLine(0.0f, 8.0f * sc);
    bool open = igIsPopupOpen_Str("vpm_all", 0);
    bool clicked = igSelectable_Bool("##vpm_all_btn", open, ImGuiSelectableFlags_NoAutoClosePopups, V2(h * 0.8f, h));
    ImVec2_c mn = igGetItemRectMin(), mx = igGetItemRectMax();
    ImDrawList* dl = igGetWindowDrawList();
    float cx = (mn.x + mx.x) * 0.5f, cy = (mn.y + mx.y) * 0.5f, w = h * 0.24f;
    ImU32 col = igGetColorU32_Col(ImGuiCol_Text, 1.0f);
    for (int i = -1; i <= 1; i++)
        ImDrawList_AddLine(dl, V2(cx - w, cy + i * h * 0.2f), V2(cx + w, cy + i * h * 0.2f), col, 1.5f * sc);
    ui_tooltip(TR("Menus da vista (a área é estreita para mostrá-los um ao lado do outro)"), -1);
    if (clicked && s_vpm.open_at_press != igGetID_Str("vpm_all")) igOpenPopup_Str("vpm_all", 0);
    igSetNextWindowPos(V2(mn.x - 4.0f * sc, mx.y + 6.0f * sc), ImGuiCond_Appearing, V2(0, 0));
    return igBeginPopup("vpm_all", 0);
}

void ui_view3d_header_menus(App* app, float avail_right) {
    float sc = ui_s();
    if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) s_vpm.open_at_press = s_vpm.open_prev;
    s_vpm.open_now = 0;
    // the width they need side by side
    s_vpm.measuring = true;
    s_vpm.measure_w = 0.0f;
    header_list(app);
    s_vpm.measuring = false;
    igSameLine(0.0f, 0.0f);
    float start = igGetCursorScreenPos().x;
    if (start + s_vpm.measure_w <= avail_right) {
        header_list(app);
    } else if (collapsed_button(sc)) {
        s_vpm.open_now = igGetID_Str("vpm_all");
        s_vpm.collapsed = true;
        header_list(app);
        s_vpm.collapsed = false;
        igEndPopup();
    }
    s_vpm.drawn_w = igGetItemRectMax().x - start;
    s_vpm.open_prev = s_vpm.open_now;
}

float ui_view3d_header_menus_width(void) { return s_vpm.drawn_w; }

// --- View ---------------------------------------------------------------------------------------------------------

void ui_vp_view_menu(App* app) {
    View3D* v = &app->view;
    if (ui_menu_item(ICON_NONE, TR("Barra de ferramentas"), KM_TOOLBAR, !app->hide_toolbar, true))
        app->hide_toolbar = !app->hide_toolbar;
    if (ui_menu_item(ICON_NONE, TR("Painel lateral"), KM_SIDEBAR, v->side.open, true)) v->side.open = !v->side.open;
    if (app->mode == MODE_OBJECT) { // the "Modelagem" group of the toolbar (on by default in the modeling tabs)
        bool shown = ui_object_model_tools_shown(app);
        if (ui_menu_item(ICON_MODIFIER, TR("Ferramentas de modelagem na barra"), -1, shown, true)) ui_object_model_tools_set(app, !shown);
        ui_tooltip(TR("Booleanos, corte desenhado, modificadores rápidos, unir e mesclar na barra de ferramentas (vale para esta aba)"), -1);
    }
    igSeparator();
    if (ui_menu_item(ICON_VIEW_SELECTED, TR("Enquadrar seleção"), KM_VIEW_SELECTED, false, true)) app_frame_selected(app);
    if (ui_menu_item(ICON_NONE, TR("Enquadrar tudo"), KM_VIEW_ALL, false, true)) app_frame_all(app);
    igSeparator();
    if (ui_menu_item(ICON_PERSPECTIVE, TR("Perspectiva / Ortográfica"), KM_VIEW_PERSP_ORTHO, v->ortho, true)) {
        v->ortho = !v->ortho;
        v->auto_ortho = false;
    }
    ui_local_view_menu_item(app);
    igSeparator();
    if (ui_begin_menu(ICON_CAMERA, TR("Câmeras"), true)) {
        if (ui_menu_item(ICON_CAMERA, TR("Câmera ativa"), KM_VIEW_CAMERA, v->camera_view, true)) app_view_camera_key(app);
        if (ui_menu_item(ICON_NONE, TR("Definir objeto ativo como câmera"), KM_OBJECT_AS_CAMERA, false, true))
            app_set_active_as_camera(app);
        if (ui_menu_item(ICON_NONE, TR("Alinhar câmera à vista"), KM_CAMERA_TO_VIEW, false, true)) app_camera_to_view(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_NONE, TR("Ponto de vista"), true)) {
        if (ui_menu_item(ICON_NONE, TR("Frente"), KM_VIEW_FRONT, false, true)) view3d_axis_view(v, 1, false);
        if (ui_menu_item(ICON_NONE, TR("Trás"), KM_VIEW_BACK, false, true)) view3d_axis_view(v, 1, true);
        if (ui_menu_item(ICON_NONE, TR("Direita"), KM_VIEW_RIGHT, false, true)) view3d_axis_view(v, 3, false);
        if (ui_menu_item(ICON_NONE, TR("Esquerda"), KM_VIEW_LEFT, false, true)) view3d_axis_view(v, 3, true);
        if (ui_menu_item(ICON_NONE, TR("Topo"), KM_VIEW_TOP, false, true)) view3d_axis_view(v, 7, false);
        if (ui_menu_item(ICON_NONE, TR("Baixo"), KM_VIEW_BOTTOM, false, true)) view3d_axis_view(v, 7, true);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_HAND, TR("Navegação"), true)) {
        float step = TL_DEG2RAD(15.0f) / 0.0075f; // Numpad 4/6/8/2's 15 degrees (view3d_orbit takes 0.0075 rad pixels)
        if (ui_menu_item(ICON_NONE, TR("Orbitar para a esquerda"), KM_VIEW_ORBIT_LEFT, false, true)) view3d_orbit(v, -step, 0.0f);
        if (ui_menu_item(ICON_NONE, TR("Orbitar para a direita"), KM_VIEW_ORBIT_RIGHT, false, true)) view3d_orbit(v, step, 0.0f);
        if (ui_menu_item(ICON_NONE, TR("Orbitar para cima"), KM_VIEW_ORBIT_UP, false, true)) view3d_orbit(v, 0.0f, -step);
        if (ui_menu_item(ICON_NONE, TR("Orbitar para baixo"), KM_VIEW_ORBIT_DOWN, false, true)) view3d_orbit(v, 0.0f, step);
        igSeparator();
        if (ui_menu_item(ICON_HAND, TR("Navegação em primeira pessoa"), KM_WALK, app->walking, true)) app->walk_request = true;
        ui_end_menu();
    }
    igSeparator();
    ui_playblast_menu_item(app); // Blender's View > Viewport Render Animation
    igSeparator();
    if (ui_menu_item(ICON_XRAY, TR("Raio X"), KM_XRAY, v->xray, true)) v->xray = !v->xray;
    if (ui_menu_item(ICON_GRID, TR("Mostrar grade"), -1, v->show_grid, true)) v->show_grid = !v->show_grid;
    igSeparator();
    if (ui_begin_menu(ICON_WINDOW, TR("Área"), true)) {
        if (ui_menu_item(ICON_FULLSCREEN, TR("Maximizar área"), KM_AREA_MAXIMIZE, app->maximized_area >= 0, true))
            ui_toggle_maximize_area(app);
        ui_end_menu();
    }
}

// --- Select -------------------------------------------------------------------------------------------------------

static void select_object_items(App* app) {
    Scene* s = &app->scene;
    static const char* const types[OBJ_TYPE_COUNT] = { N_("Malha"), N_("Câmera"), N_("Luz"), N_("Armature"), N_("Empty"),
                                                      N_("Curva"), N_("Hair"), N_("Volume"), N_("Grease Pencil") };
    static const IconId icons[OBJ_TYPE_COUNT] = { ICON_MESH, ICON_CAMERA, ICON_LIGHT, ICON_ARMATURE, ICON_EMPTY, ICON_CURVE,
                                                  ICON_HAIR, ICON_VOLUME, ICON_BRUSH };
    bool has[OBJ_TYPE_COUNT] = { false };
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].visible && (int)s->objects[i].type < OBJ_TYPE_COUNT) has[s->objects[i].type] = true;
    if (ui_begin_menu(ICON_NONE, TR("Selecionar tudo por tipo"), true)) {
        for (int t = 0; t < OBJ_TYPE_COUNT; t++)
            if (ui_menu_item(icons[t], TR(types[t]), -1, false, has[t])) app_select_by_type(app, t);
        ui_end_menu();
    }
    if (ui_menu_item(ICON_CAMERA, TR("Selecionar câmera ativa"), -1, false, true) && app_select_active_camera(app) < 0)
        app_set_status(app, TR("A cena não tem câmera"));
    bool active = s->active >= 0 && s->active < s->object_count;
    if (ui_begin_menu(ICON_NONE, TR("Selecionar agrupados"), active)) {
        static const char* const groups[SELGROUP_COUNT] = { N_("Filhos"), N_("Filhos imediatos"), N_("Pai"), N_("Tipo"),
                                                           N_("Coleção") };
        for (int g = 0; g < SELGROUP_COUNT; g++)
            if (ui_menu_item(ICON_NONE, TR(groups[g]), -1, false, true)) app_select_grouped(app, g);
        ui_end_menu();
    }
}

void ui_vp_select_menu(App* app) {
    bool object = app->mode == MODE_OBJECT, mesh = app_edit_mesh(app) != NULL, curve = app_edit_curve(app) != NULL;
    bool bones = app_edit_armature(app) != NULL || app_pose_armature(app) != NULL;
    bool strokes = app->mode == MODE_EDIT_GPENCIL;
    if (!object && !mesh && !curve && !bones && !strokes) return;
    if (ui_menu_item(ICON_NONE, TR("Tudo"), KM_SELECT_ALL, false, true)) app_select_all(app, 0);
    if (ui_menu_item(ICON_NONE, TR("Nenhum"), KM_DESELECT_ALL, false, true)) app_select_all(app, 1);
    if (ui_menu_item(ICON_NONE, TR("Inverter"), KM_SELECT_INVERT, false, true)) app_select_all(app, 2);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Seleção por caixa"), KM_SELECT_BOX, false, true)) input_box_begin(app);
    if (strokes) return; // click, box, all / none / invert
    if (!curve && ui_menu_item(ICON_NONE, TR("Seleção circular"), KM_SELECT_CIRCLE, false, true)) input_circle_begin(app);
    if (!curve && ui_menu_item(ICON_NONE, TR("Seleção por laço"), KM_SELECT_LASSO, false, true)) input_lasso_begin(app);
    igSeparator();
    if (object) {
        select_object_items(app);
        if (ui_menu_item(ICON_NONE, TR("Selecionar aleatório"), -1, false, true)) app_object_select_random(app);
        if (ui_menu_item(ICON_MIRROR_X, TR("Selecionar espelho"), -1, false, true)) app_object_select_mirror(app, false);
    }
    if (mesh) {
        ui_hs_select_items(app);
        ui_hs_similar_menu(app);
        ui_select_loops_menu(app);
    }
    if (curve) ui_curve_select_items(app);
    if (bones && ui_menu_item(ICON_MIRROR_X, TR("Selecionar espelho"), app->mode == MODE_POSE ? KM_POSE_SELECT_MIRROR : -1,
                              false, true))
        app_select_mirror(app, false);
}

// --- Object -------------------------------------------------------------------------------------------------------

static void clear_items(App* app) {
    if (ui_menu_item(ICON_NONE, TR("Localização"), KM_CLEAR_LOCATION, false, true)) app_clear_transform(app, KEY_LOC);
    if (ui_menu_item(ICON_NONE, TR("Rotação"), KM_CLEAR_ROTATION, false, true)) app_clear_transform(app, KEY_ROT);
    if (ui_menu_item(ICON_NONE, TR("Escala"), KM_CLEAR_SCALE, false, true)) app_clear_transform(app, KEY_SCALE);
    if (app->mode == MODE_OBJECT &&
        ui_menu_item(ICON_NONE, TR("Limpar todas as transformações"), KM_CLEAR_ALL_TRANSFORMS, false, true))
        app_clear_transform(app, KEY_ALL);
}

void ui_vp_apply_items(App* app) {
    if (ui_menu_item(ICON_NONE, TR("Localização"), -1, false, true)) app_object_apply(app, OBJ_APPLY_LOC);
    if (ui_menu_item(ICON_NONE, TR("Rotação"), -1, false, true)) app_object_apply(app, OBJ_APPLY_ROT);
    if (ui_menu_item(ICON_NONE, TR("Escala"), -1, false, true)) app_object_apply(app, OBJ_APPLY_SCALE);
    if (ui_menu_item(ICON_NONE, TR("Todas as transformações"), -1, false, true)) app_object_apply(app, OBJ_APPLY_ALL);
    if (ui_menu_item(ICON_NONE, TR("Rotação e escala"), -1, false, true)) app_object_apply(app, OBJ_APPLY_ROT_SCALE);
}

static void origin_items(App* app) {
    if (ui_menu_item(ICON_NONE, TR("Geometria para a origem"), -1, false, true)) app_object_origin(app, OBJ_ORIGIN_GEOMETRY_TO_ORIGIN, OBJ_CENTER_MEDIAN);
    if (ui_menu_item(ICON_NONE, TR("Origem para a geometria"), -1, false, true)) app_object_origin(app, OBJ_ORIGIN_TO_GEOMETRY, OBJ_CENTER_MEDIAN);
    if (ui_menu_item(ICON_NONE, TR("Origem para a geometria (centro da caixa)"), KM_ORIGIN_CENTER, false, true))
        app_object_origin(app, OBJ_ORIGIN_TO_GEOMETRY, OBJ_CENTER_BOUNDS);
    if (ui_menu_item(ICON_NONE, TR("Origem para o cursor 3D"), -1, false, true)) app_object_origin(app, OBJ_ORIGIN_TO_CURSOR, OBJ_CENTER_MEDIAN);
    if (ui_menu_item(ICON_NONE, TR("Origem para o centro de massa (superfície)"), -1, false, true))
        app_object_origin(app, OBJ_ORIGIN_TO_MASS_SURFACE, OBJ_CENTER_MEDIAN);
    if (ui_menu_item(ICON_NONE, TR("Origem para o centro de massa (volume)"), -1, false, true))
        app_object_origin(app, OBJ_ORIGIN_TO_MASS_VOLUME, OBJ_CENTER_MEDIAN);
}

static void transform_items(App* app) {
    if (ui_menu_item(ICON_TOOL_MOVE, TR("Mover"), KM_GRAB, false, true)) app_transform_begin(app, MODAL_GRAB, N_("Mover"));
    if (ui_menu_item(ICON_TOOL_ROTATE, TR("Rotacionar"), KM_ROTATE, false, true))
        app_transform_begin(app, MODAL_ROTATE, N_("Rotacionar"));
    if (ui_menu_item(ICON_TOOL_SCALE, TR("Escalar"), KM_SCALE, false, true)) app_transform_begin(app, MODAL_SCALE, N_("Escalar"));
}

static void snap_submenu(App* app) {
    if (ui_begin_menu(ICON_CURSOR, TR("Encaixar"), true)) {
        ui_menu_run(app, UIMENU_SNAP);
        ui_end_menu();
    }
}

void ui_vp_object_menu(App* app) {
    if (app->mode != MODE_OBJECT) return;
    Scene* s = &app->scene;
    int nsel = scene_selected_count(s);
    bool any = nsel > 0;
    bool arm = s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_ARMATURE;
    if (ui_begin_menu(ICON_TOOL_TRANSFORM, TR("Transformar"), true)) {
        transform_items(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_NONE, TR("Limpar"), any)) {
        clear_items(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_NONE, TR("Aplicar"), any)) { // Ctrl+A opens the same items
        ui_vp_apply_items(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_NONE, TR("Definir origem"), any)) {
        origin_items(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_NONE, TR("Excluir histórico"), true)) { // Maya's Delete by Type: the modifiers go into the mesh
        if (ui_menu_item(ICON_NONE, TR("Excluir histórico"), KM_DELETE_HISTORY, false, any)) app_object_delete_history(app, false, false);
        if (ui_menu_item(ICON_NONE, TR("Excluir histórico (manter deformadores)"), KM_DELETE_HISTORY_KEEP, false, any))
            app_object_delete_history(app, true, false);
        igSeparator();
        if (ui_menu_item(ICON_NONE, TR("De todos os objetos"), -1, false, true)) app_object_delete_history(app, false, true);
        if (ui_menu_item(ICON_NONE, TR("De todos os objetos (manter deformadores)"), -1, false, true)) app_object_delete_history(app, true, true);
        ui_end_menu();
    }
    if (ui_menu_item(ICON_NONE, TR("Afetar só as origens"), KM_AFFECT_ORIGINS, app->affect_origins, true))
        app_object_affect_origins(app, !app->affect_origins);
    ui_vp_pivot_submenu(app, any); // MI31: rotate and scale pivots apart from the origin
    ui_vp_history_submenu(app);    // MI29: construction history
    snap_submenu(app);
    igSeparator();
    if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar objetos"), KM_DUPLICATE, false, any)) app_duplicate_selected(app, true);
    if (ui_menu_item(ICON_NONE, TR("Duplicar ligado"), KM_DUPLICATE_LINKED, false, any)) app_duplicate_linked(app);
    if (ui_menu_item(ICON_NONE, TR("Copiar objetos"), KM_COPY_OBJECTS, false, any)) app_copy_objects(app);
    if (ui_menu_item(ICON_NONE, TR("Colar objetos"), KM_PASTE_OBJECTS, false, true)) app_paste_objects(app);
    if (ui_menu_item(ICON_MT_JOIN, TR("Unir"), KM_JOIN, false, nsel > 1)) app_join(app);
    if (ui_menu_item(ICON_MT_MERGE_MESHES, TR("Mesclar malhas..."), KM_MERGE_MESHES, false, nsel > 1)) app_merge_meshes_modal(app);
    igSeparator();
    if (ui_begin_menu(ICON_AS_BROWSER, TR("Asset"), any)) {
        if (ui_menu_item(ICON_AS_BROWSER, TR("Marcar como asset"), -1, false, true)) app_assets_mark_selected(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_COLLECTION, TR("Coleção"), true)) {
        if (ui_menu_item(ICON_NONE, TR("Mover para coleção..."), KM_COLL_MOVE, false, any)) app_coll_open_menu(app, false);
        if (ui_menu_item(ICON_NONE, TR("Ligar à coleção..."), KM_COLL_LINK, false, any)) app_coll_open_menu(app, true);
        if (ui_menu_item(ICON_COLL_NEW, TR("Criar nova coleção"), KM_COLL_NEW, false, any))
            app_coll_new_with_selected(app, s->colls.active, "Collection", false);
        ui_end_menu();
    }
    if (ui_menu_item(ICON_NONE, TR("Agrupar objetos"), KM_GROUP, false, any)) app_object_group(app);
    if (ui_menu_item(ICON_NONE, TR("Desagrupar objetos"), KM_UNGROUP, false, any)) app_object_ungroup(app);
    if (ui_begin_menu(ICON_NONE, TR("Parentesco"), any)) {
        if (ui_menu_item(ICON_NONE, TR("Definir pai..."), KM_PARENT_SET, false, true)) app->open_parent_menu = true;
        if (ui_menu_item(ICON_NONE, TR("Limpar pai..."), KM_PARENT_CLEAR, false, true)) app->open_clear_parent_menu = true;
        ui_end_menu();
    }
    igSeparator();
    ui_menu_run(app, UIMENU_SHADE);
    igSeparator();
    ui_rigidbody_object_menu(app);
    ui_sim_quick_effects_menu(app);
    ui_boolean_menu(app);
    igSeparator();
    ui_convert_menu(app);
    if (arm) ui_autorig_menu_items(app);
    igSeparator();
    ui_show_hide_menu(app);
    if (ui_begin_menu(ICON_KEYFRAME, TR("Animação"), any)) {
        if (ui_menu_item(ICON_KEYFRAME_FILLED, TR("Inserir keyframe"), KM_INSERT_KEY, false, true)) app_insert_keyframe(app);
        if (ui_menu_item(ICON_KEYFRAME, TR("Remover keyframe"), KM_DELETE_KEY, false, true)) app_delete_keyframe(app);
        igSeparator();
        if (ui_menu_item(ICON_ARMATURE, TR("Retarget..."), -1, false, true)) ui_retarget_menu_open(app);
        ui_end_menu();
    }
    igSeparator();
    if (ui_menu_item(ICON_TRASH, TR("Excluir"), KM_DELETE, false, any)) app_delete_selected(app);
}

// --- Edit Mode of a mesh: Mesh, Vertex, Face (Edge and UV are ui.c's) ----------------------------------------------

void ui_vp_mesh_menu(App* app) {
    if (!app_edit_mesh(app)) return;
    if (ui_begin_menu(ICON_TOOL_TRANSFORM, TR("Transformar"), true)) {
        transform_items(app);
        ui_end_menu();
    }
    snap_submenu(app);
    igSeparator();
    if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), KM_EDIT_DUPLICATE, false, true)) app_edit_duplicate(app);
    if (ui_menu_item(ICON_TOOL_EXTRUDE, TR("Extrudar"), KM_EXTRUDE, false, true)) app_extrude(app);
    if (ui_begin_menu(ICON_MERGE, TR("Mesclar"), true)) {
        ui_menu_run(app, UIMENU_MERGE);
        ui_end_menu();
    }
    igSeparator();
    ui_hs_mesh_menu(app); // Hard surface and Normals
    ui_shapekeys_edit_menu(app);
    igSeparator();
    ui_show_hide_menu(app);
    igSeparator();
    if (ui_menu_item(ICON_TRASH, TR("Excluir"), KM_DELETE, false, true)) app_delete_selected(app);
}

void ui_vp_vertex_menu(App* app) {
    if (!app_edit_mesh(app)) return;
    if (ui_menu_item(ICON_MT_EXTRUDE_VERTS, TR("Extrudar vértices"), KM_EXTRUDE, false, app->select_mode == SELECT_VERTEX))
        app_extrude(app);
    ui_hs_vertex_items(app);
    igSeparator();
    if (ui_begin_menu(ICON_MERGE, TR("Mesclar"), true)) {
        ui_menu_run(app, UIMENU_MERGE);
        ui_end_menu();
    }
}

void ui_vp_face_menu(App* app) {
    if (!app_edit_mesh(app)) return;
    ui_hs_face_items(app);
    igSeparator();
    ui_menu_run(app, UIMENU_SHADE);
    ui_face_strength_menu(app);
}

// --- Edit Mode of an armature and Pose Mode ------------------------------------------------------------------------

void ui_vp_armature_menu(App* app) {
    if (!app_edit_armature(app)) return;
    if (ui_begin_menu(ICON_TOOL_TRANSFORM, TR("Transformar"), true)) {
        transform_items(app);
        ui_end_menu();
    }
    snap_submenu(app);
    igSeparator();
    if (ui_menu_item(ICON_TOOL_EXTRUDE, TR("Extrudar"), KM_EXTRUDE, false, true)) app_extrude(app);
    if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), KM_EDIT_DUPLICATE, false, true)) app_edit_duplicate(app);
    igSeparator();
    if (ui_begin_menu(ICON_NONE, TR("Parentesco"), true)) {
        if (ui_menu_item(ICON_NONE, TR("Definir osso pai..."), KM_BONE_PARENT_SET, false, true)) app->open_parent_menu = true;
        if (ui_menu_item(ICON_NONE, TR("Limpar osso pai..."), KM_BONE_PARENT_CLEAR, false, true))
            app->open_clear_parent_menu = true;
        ui_end_menu();
    }
    ui_armature_mirror_menu_items(app);
    igSeparator();
    ui_show_hide_menu(app);
    ui_autorig_menu_items(app);
    igSeparator();
    if (ui_menu_item(ICON_TRASH, TR("Excluir ossos"), KM_DELETE, false, true)) app_delete_selected(app);
}

void ui_vp_pose_menu(App* app) {
    Armature* a = app_pose_armature(app);
    if (!a) return;
    if (ui_begin_menu(ICON_TOOL_TRANSFORM, TR("Transformar"), true)) {
        transform_items(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_NONE, TR("Limpar transformação"), true)) {
        clear_items(app);
        ui_end_menu();
    }
    igSeparator();
    if (ui_menu_item(ICON_KEYFRAME_FILLED, TR("Inserir keyframe"), KM_POSE_INSERT_KEY, false, true)) app_insert_keyframe(app);
    if (ui_menu_item(ICON_KEYFRAME, TR("Remover keyframe"), KM_POSE_DELETE_KEY, false, true)) app_delete_keyframe(app);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Posição de repouso"), -1, a->rest_position, true)) {
        a->rest_position = !a->rest_position;
        armature_update(a);
        undo_push(app, N_("Posição de repouso"));
    }
    ui_pose_menu_items(app); // copy / paste, the pose sliders, IK/FK, show/hide, bake
    ui_pose_mirror_menu_items(app);
    igSeparator();
    ui_autorig_menu_items(app);
}

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "viewport_hash.h"
#include "mesh_attr.h"
#include "anim.h"
#include "anim_ui.h"
#include "app_animtl.h"
#include "camera_view.h"
#include "rt_engine.h"
#include "dlss_rt.h"
#include "dlss_view.h"
#include "armature_mirror.h"
#include "clipboard.h"
#include "object_ops.h"
#include "comp_nodes.h"
#include "denoise.h"
#include "imagelib.h"
#include "material_presets.h"
#include "io_abc.h"
#include "manip.h"
#include "modifier_types.h"
#include "platform.h"
#include "tasks.h"
#include "type_icons.h"
#include "ui_lookdev.h"
#include "ui.h"
#include "gpencil_ux.h"
#include "scene_set.h"
#include "ui_anim_visual.h"
#include "app_skin.h"
#include "skin_layers.h"
#include "app_collections.h"
#include "app_report.h"
#include "app_update.h"
#include "crashlog.h"
#include "app_audio.h"
#include "app_assets.h"
#include "app_merge.h"
#include "asset_browser.h"
#include "app_hs.h"
#include "app_sculpt.h"
#include "app_meshtool.h"
#include "app_mrcut.h"
#include "ui_rigphys.h"
#include "pipeline.h"
#include "app_usd.h"
#include "ui_node_tips.h"
#include "ui_matlib.h"
#include "material_instance.h"

static const float AXIS_COLORS[3][3] = { { 0.86f, 0.24f, 0.31f }, { 0.55f, 0.80f, 0.10f }, { 0.24f, 0.53f, 0.86f } };

void ui_init(App* app) {
    icons_init(app->ui_scale);
    startup_mark("    ui: icones");
    ui_setup_style(app);
    startup_mark("    ui: estilo e fonte");
    ui_screens_init(app);
}

const char* ui_shortcut(App* app, int action) {
    // Rotating buffers: one line (the status bar hints) may show up to 8 shortcuts.
    static char bufs[8][64];
    static int next;
    if (action < 0 || action >= KM_ACTION_COUNT) return "";
    char* out = bufs[next];
    next = (next + 1) % 8;
    keymap_display_action(&app->prefs.keymap, (KmAction)action, out, sizeof bufs[0]);
    return out;
}

// Flags of the windows that fill an area: placed by the layout every frame, behind floating windows.
static const ImGuiWindowFlags AREA_WINDOW = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBringToFrontOnFocus;

// ---------------------------------------------------------------------------
// Menus
// ---------------------------------------------------------------------------

static const char* const k_light_types[4] = { N_("Pontual"), N_("Sol"), N_("Holofote"), N_("Área") }; // LightType order

static const char* const k_prim_labels[PRIM_COUNT] = { N_("Plano"), N_("Cubo"), N_("Esfera UV"), N_("Icoesfera"),
                                                        N_("Cilindro"), N_("Cone"), N_("Toro") };

// Shift+A with a query: every object type whose name (or group) matches, in one list.
static void add_menu_search(App* app, UiSearch* sr) {
    char text[128];
    for (int t = 0; t < PRIM_COUNT; t++) {
        snprintf(text, sizeof text, "%s %s", TR(k_prim_labels[t]), TR("Malha"));
        if (ui_search_match(text, sr->query) && ui_search_item(sr, icon_mesh_primitive(t), TR(k_prim_labels[t]), TR("Malha"))) {
            app_add_primitive(app, (PrimitiveType)t);
            igCloseCurrentPopup();
        }
    }
    if (ui_search_match(TR("Câmera"), sr->query) && ui_search_item(sr, ICON_CAMERA, TR("Câmera"), "")) {
        app_add_camera(app);
        igCloseCurrentPopup();
    }
    for (int t = LIGHT_POINT; t <= LIGHT_AREA; t++) {
        snprintf(text, sizeof text, "%s %s", TR(k_light_types[t]), TR("Luz"));
        if (ui_search_match(text, sr->query) && ui_search_item(sr, icon_light_type(t), TR(k_light_types[t]), TR("Luz"))) {
            app_add_light(app, t);
            igCloseCurrentPopup();
        }
    }
    if (ui_search_match(TR("Armature"), sr->query) && ui_search_item(sr, ICON_ARMATURE, TR("Armature"), "")) {
        app_add_armature(app);
        igCloseCurrentPopup();
    }
    ui_add_armature_search(app, sr);
    ui_curve_add_search(app, sr);
    ui_hair_add_search(app, sr);
    snprintf(text, sizeof text, "%s %s", TR("Em branco"), TR("Grease Pencil"));
    if (ui_search_match(text, sr->query) && ui_search_item(sr, ICON_BRUSH, TR("Em branco"), TR("Grease Pencil"))) {
        app_add_gpencil(app);
        igCloseCurrentPopup();
    }
    snprintf(text, sizeof text, "%s %s", TR("Eixos simples"), TR("Empty"));
    if (ui_search_match(text, sr->query) && ui_search_item(sr, ICON_EMPTY, TR("Eixos simples"), TR("Empty"))) {
        app_add_empty(app);
        igCloseCurrentPopup();
    }
    if (ui_search_match(TR("Lattice"), sr->query) && ui_search_item(sr, ICON_MODIFIER, TR("Lattice"), "")) {
        app_add_lattice(app);
        igCloseCurrentPopup();
    }
    ui_video_add_search(app, sr);
    ui_physics_add_search(app, sr);
    ui_sim_add_search(app, sr);
}

// The parts of the Add menu that an interface profile can place as menus of their own (ui_menus.h): Maya's menu sets.
static void add_mesh_items(App* app) {
    for (int t = 0; t < PRIM_COUNT; t++)
        if (ui_menu_item(icon_mesh_primitive(t), TR(k_prim_labels[t]), -1, false, true)) app_add_primitive(app, (PrimitiveType)t);
}

static void add_light_items(App* app) {
    for (int t = LIGHT_POINT; t <= LIGHT_AREA; t++)
        if (ui_menu_item(icon_light_type(t), TR(k_light_types[t]), -1, false, true)) app_add_light(app, t);
    igSeparator();
    ui_lighting_add_menu_items(app); // presets and rigs (ui_lighting.c)
}

static void add_sim_items(App* app) {
    if (ui_sim_has_presets()) ui_sim_add_menu(app); // the physics wave (app_sim.h)
}

static void add_menu_items(App* app) {
    // Typing searches right away, as in Blender's Add menu.
    static UiSearch search;
    bool searching = ui_search_begin(&search, TR("Buscar..."));
    bool edit_mesh = app_edit_mesh(app) != NULL;
    if (app_edit_curve(app)) { // a curve's Edit Mode: the curve primitives join the edited curve
        ui_search_end(&search);
        ui_curve_add_menu(app);
        return;
    }
    if (app_edit_armature(app)) { // an armature's Edit Mode: Blender's Add > Single Bone
        ui_search_end(&search);
        if (ui_menu_item(ICON_BONE, TR("Osso único"), -1, false, true)) app_bone_add(app);
        return;
    }
    if (searching) {
        if (edit_mesh) { // Edit Mode adds geometry to the edited mesh: only the mesh primitives
            for (int t = 0; t < PRIM_COUNT; t++)
                if (ui_search_match(TR(k_prim_labels[t]), search.query) &&
                    ui_search_item(&search, icon_mesh_primitive(t), TR(k_prim_labels[t]), TR("Malha"))) {
                    app_add_primitive(app, (PrimitiveType)t);
                    igCloseCurrentPopup();
                }
        } else {
            add_menu_search(app, &search);
        }
        ui_search_end(&search);
        return;
    }
    ui_search_end(&search);
    if (edit_mesh) { // Blender's Edit Mode Add menu: the primitives, into the edited mesh at the 3D cursor
        for (int t = 0; t < PRIM_COUNT; t++)
            if (ui_menu_item(icon_mesh_primitive(t), TR(k_prim_labels[t]), -1, false, true)) app_add_primitive(app, (PrimitiveType)t);
        return;
    }
    if (ui_begin_menu(ICON_MESH, TR("Malha"), true)) {
        add_mesh_items(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_CURVE, TR("Curva"), true)) {
        ui_curve_add_menu(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_HAIR, TR("Hair"), true)) {
        ui_hair_add_menu(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_BRUSH, TR("Grease Pencil"), true)) {
        if (ui_menu_item(ICON_BRUSH, TR("Em branco"), -1, false, true)) app_add_gpencil(app);
        ui_end_menu();
    }
    if (ui_menu_item(ICON_CAMERA, TR("Câmera"), -1, false, true)) app_add_camera(app);
    if (ui_begin_menu(ICON_LIGHT, TR("Luz"), true)) {
        add_light_items(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_ARMATURE, TR("Armature"), true)) {
        ui_add_armature_menu(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_EMPTY, TR("Empty"), true)) {
        if (ui_menu_item(ICON_EMPTY, TR("Eixos simples"), -1, false, true)) app_add_empty(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_EDITOR_IMAGE, TR("Imagem"), true)) { // Blender's Add > Image: Reference, Background
        ui_video_add_menu(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_FORCE_FIELD, TR("Campo de força"), true)) {
        ui_force_field_add_menu(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_COLL_INSTANCE, TR("Instância de coleção"), true)) { // Blender's Add > Collection Instance
        ui_collection_instance_menu(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_PARTICLES, TR("Partículas"), true)) {
        ui_particles_add_menu(app);
        ui_end_menu();
    }
    if (ui_sim_has_presets() && ui_begin_menu(ICON_PHYSICS, TR("Simulação"), true)) { // the physics wave (app_sim.h)
        ui_sim_add_menu(app);
        ui_end_menu();
    }
}

// Blender's UV menu (U in Edit Mode, also in the UV Editor): the unwraps and projections of the selected faces, with
// their settings in submenus (they stay for the session, like Blender's last-used operator settings).
static void uv_menu_items(App* app) {
    if (ui_menu_item(ICON_EDITOR_IMAGE, TR(app_uv_op_label(UVOP_UNWRAP)), -1, false, true)) app_uv_op(app, UVOP_UNWRAP);
    if (ui_menu_item(ICON_EDITOR_IMAGE, TR(app_uv_op_label(UVOP_AUTO)), -1, false, true)) app_uv_op(app, UVOP_AUTO);
    if (ui_menu_item(ICON_NONE, TR(app_uv_op_label(UVOP_SMART)), -1, false, true)) app_uv_op(app, UVOP_SMART);
    igSeparator();
    for (int op = UVOP_CUBE; op <= UVOP_RESET; op++)
        if (ui_menu_item(ICON_NONE, TR(app_uv_op_label(op)), -1, false, true)) app_uv_op(app, op);
    igSeparator();
    if (ui_menu_item(ICON_MT_SEAM, TR("Marcar seam"), -1, false, true)) app_mark_seams(app, true);
    if (ui_menu_item(ICON_MT_SEAM_CLEAR, TR("Limpar seam"), -1, false, true)) app_mark_seams(app, false);
    if (ui_menu_item(ICON_NONE, TR(app_uv_op_label(UVOP_SEAMS_FROM_ISLANDS)), -1, false, true))
        app_uv_op(app, UVOP_SEAMS_FROM_ISLANDS);
    igSeparator();
    float w = 190.0f * app->ui_scale;
    if (ui_begin_menu(ICON_PREFERENCES, TR("Opções do desembrulhar"), true)) {
        UvUnwrapOptions* o = &app->uv_unwrap;
        static const char* methods[UV_METHOD_COUNT] = { N_("Conformal"), N_("Estique mínimo") };
        for (int i = 0; i < UV_METHOD_COUNT; i++)
            if (igRadioButton_Bool(TR(methods[i]), o->method == i)) o->method = i;
        igSetNextItemWidth(w);
        ui_slider_int(TR("Iterações##uvit"), &o->iterations, 0, 50, "%d");
        igSetNextItemWidth(w);
        ui_slider_float(TR("Margem##uvmargin"), &o->margin, 0.0f, 0.1f, "%.3f");
        igCheckbox(TR("Empacotar ilhas"), &o->pack);
        igCheckbox(TR("Girar ilhas ao empacotar"), &o->rotate);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_PREFERENCES, TR("Opções do automático"), true)) {
        UvAutoOptions* o = &app->uv_auto;
        igSetNextItemWidth(w);
        ui_slider_float(TR("Ângulo de vinco##uvsharp"), &o->sharp_angle, 10.0f, 120.0f, "%.0f°");
        igSetNextItemWidth(w);
        ui_slider_float(TR("Distorção máxima##uvdist"), &o->max_distortion, 0.005f, 0.5f, "%.3f");
        igSetNextItemWidth(w);
        ui_slider_float(TR("Margem##uvamargin"), &o->margin, 0.0f, 0.1f, "%.3f");
        igCheckbox(TR("Manter seams marcadas"), &o->keep_seams);
        igCheckbox(TR("Endireitar grades de quads"), &o->straighten);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_PREFERENCES, TR("Opções das projeções"), true)) {
        igSetNextItemWidth(w);
        ui_slider_float(TR("Ângulo limite##uvsmart"), &app->uv_smart_angle, 1.0f, 89.0f, "%.0f°");
        igSetNextItemWidth(w);
        ui_slider_float(TR("Margem das ilhas##uvsmargin"), &app->uv_smart_margin, 0.0f, 0.1f, "%.3f");
        igSetNextItemWidth(w);
        ui_slider_float(TR("Tamanho do cubo##uvcube"), &app->uv_cube_size, 0.01f, 20.0f, "%.2f");
        ui_end_menu();
    }
}

// Ctrl+E in Edit Mode: Blender's Edge menu, the UV seam and sharp edge parts.
static void edge_menu_items(App* app) {
    if (ui_menu_item(ICON_MT_SEAM, TR("Marcar seam"), -1, false, true)) app_mark_seams(app, true);
    if (ui_menu_item(ICON_MT_SEAM_CLEAR, TR("Limpar seam"), -1, false, true)) app_mark_seams(app, false);
    if (ui_menu_item(ICON_NONE, TR(app_uv_op_label(UVOP_SEAMS_FROM_ISLANDS)), -1, false, true))
        app_uv_op(app, UVOP_SEAMS_FROM_ISLANDS);
    igSeparator();
    if (ui_menu_item(ICON_MT_SHARP, TR("Marcar aresta viva"), -1, false, true)) app_mark_sharp(app, true);
    if (ui_menu_item(ICON_MT_SHARP_CLEAR, TR("Limpar aresta viva"), -1, false, true)) app_mark_sharp(app, false);
    ui_hs_edge_menu_items(app);
}

// Blender's Shade Smooth / Shade Auto Smooth / Shade Smooth by Angle / Shade Flat: the selected objects (Object menu,
// context menu) or, in Edit Mode (the Face menu), the selected faces; the angle of the two by angle below them.
static void shade_menu_items(App* app, bool any) {
    bool edit = app_edit_mesh(app) != NULL;
    float rad = app->shade_angle * TL_PI / 180.0f;
    if (ui_menu_item(ICON_MT_SHADE_SMOOTH, TR("Sombreamento suave"), -1, false, any)) app_set_shade_smooth(app, true);
    ui_wnormal_menu_item(app, any);
    if (!edit && ui_menu_item(ICON_NONE, TR("Sombreamento suave automático"), -1, false, any)) app_shade_auto_smooth(app, rad);
    if (ui_menu_item(ICON_NONE, TR("Sombreamento suave por ângulo"), -1, false, any)) app_shade_smooth_by_angle(app, rad);
    if (ui_menu_item(ICON_MT_SHADE_FLAT, TR("Sombreamento plano"), -1, false, any)) app_set_shade_smooth(app, false);
    igSetNextItemWidth(140.0f * app->ui_scale);
    ui_slider_float(TR("Ângulo##shadeangle"), &app->shade_angle, 0.0f, 180.0f, "%.0f°");
}

// Blender's Snap menu (Shift+S): the 3D cursor to the selection, the active object or the world origin, and the
// selection to the cursor.
static void snap_menu_items(App* app) {
    bool sel_ok = app->mode == MODE_OBJECT || app_edit_mesh(app);
    if (ui_menu_item(ICON_CURSOR, TR("Cursor para a seleção"), -1, false, true)) app_cursor_snap(app, CURSOR_TO_SELECTED);
    if (ui_menu_item(ICON_CURSOR, TR("Cursor para o ativo"), -1, false, app->scene.active >= 0))
        app_cursor_snap(app, CURSOR_TO_ACTIVE);
    if (ui_menu_item(ICON_CURSOR, TR("Cursor para a origem do mundo"), -1, false, true)) app_cursor_snap(app, CURSOR_TO_ORIGIN);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Seleção para o cursor"), -1, false, sel_ok)) app_cursor_snap(app, SELECTION_TO_CURSOR);
    if (ui_menu_item(ICON_NONE, TR("Seleção para o cursor (manter deslocamento)"), -1, false, sel_ok))
        app_cursor_snap(app, SELECTION_TO_CURSOR_OFFSET);
}

// Pivot point and transform orientation (Blender's header dropdowns and its . and , pies).
static const IconId PIVOT_ICONS[PIVOT_COUNT] = { ICON_PIVOT_BOUNDS, ICON_CURSOR, ICON_PIVOT_INDIVIDUAL, ICON_PIVOT_MEDIAN,
                                                 ICON_PIVOT_ACTIVE, ICON_MT_ACTION_CENTER };
static const IconId ORIENT_ICONS[ORIENT_COUNT] = { ICON_ORIENT_GLOBAL, ICON_ORIENT_LOCAL, ICON_ORIENT_NORMAL, ICON_ORIENT_GIMBAL,
                                                   ICON_EYE_OPEN,      ICON_CURSOR,       ICON_ORIENT_PARENT };

static void pivot_menu_items(App* app) {
    Scene* s = &app->scene;
    static const char* tips[PIVOT_COUNT] = {
        N_("Gira e escala em torno do centro da caixa que envolve a seleção"),
        N_("Gira e escala em torno do cursor 3D"),
        N_("Cada objeto (ou ilha de faces, ou osso) gira e escala em torno da própria origem"),
        N_("Gira e escala em torno da média dos elementos selecionados"),
        N_("Gira e escala em torno do elemento ativo"),
        N_("Clique na malha (Modo Edição, Ctrl+Shift+clique) para pôr o centro e os eixos (pela normal do ponto) da "
           "próxima transformação"),
    };
    for (int i = 0; i < PIVOT_COUNT; i++) {
        if (ui_menu_item(PIVOT_ICONS[i], TR(pivot_point_name(i)), -1, s->pivot_point == i, true)) s->pivot_point = i;
        ui_tooltip(TR(tips[i]), -1);
    }
    if (app->mode == MODE_OBJECT || app->mode == MODE_POSE || app->mode == MODE_WEIGHT_PAINT) {
        igSeparator();
        igCheckbox(TR("Só localizações"), &s->pivot_only_loc);
        ui_tooltip(TR("Girar e escalar move só as localizações (objetos e ossos mantêm a rotação e a escala)"), -1);
    }
}

// MR-D: the Edit Mode falloff (Blender's proportional editing button, with Modo's linear falloff)
static void ui_falloff_button(App* app, float sc) {
    MeshToolState* s = app_mts(app);
    if (!s) return;
    static const IconId icons[FALLOFF_TYPE_COUNT] = { ICON_MT_FALLOFF_RADIAL, ICON_MT_FALLOFF_RADIAL, ICON_MT_FALLOFF_LINEAR };
    int t = s->falloff.type >= 0 && s->falloff.type < FALLOFF_TYPE_COUNT ? s->falloff.type : FALLOFF_NONE;
    igSameLine(0.0f, 4.0f * sc);
    if (ui_icon_button("##falloff", icons[t], t != FALLOFF_NONE, NULL)) igOpenPopup_Str("##falloff_pop", 0);
    ui_tooltip(TR("Falloff: Mover, Rotacionar e Escalar agem em degradê (radial = edição proporcional; linear = do começo ao "
                  "fim de uma linha: Twist e Taper)"), KM_MESH_PROPORTIONAL);
    if (igBeginPopup("##falloff_pop", 0)) {
        igSeparatorText(TR("Falloff"));
        for (int i = 0; i < FALLOFF_TYPE_COUNT; i++) {
            if (ui_menu_item(icons[i], TR(falloff_type_name(i)), i == FALLOFF_RADIAL ? KM_MESH_PROPORTIONAL : -1, t == i, true)) {
                s->falloff.type = i;
                if (i == FALLOFF_RADIAL && s->falloff.radius <= 0.0f) s->falloff.radius = 1.0f;
                vec3 d = v3_sub(s->falloff.end, s->falloff.start);
                if (i == FALLOFF_LINEAR && v3_dot(d, d) < 1e-12f) app_mtool_falloff_fit(app);
            }
        }
        igSeparator();
        const char* shapes[FALLOFF_SHAPE_COUNT];
        for (int i = 0; i < FALLOFF_SHAPE_COUNT; i++) shapes[i] = TR(falloff_shape_name(i));
        igSetNextItemWidth(120.0f * sc);
        igCombo_Str_arr(TR("Curva##foshape"), &s->falloff.shape, shapes, FALLOFF_SHAPE_COUNT, -1);
        if (s->falloff.radius <= 0.0f) s->falloff.radius = 1.0f;
        igSetNextItemWidth(120.0f * sc);
        igDragFloat(TR("Raio##forad"), &s->falloff.radius, 0.01f, 0.0001f, 1e5f, "%.3f m", 0);
        if (igSelectable_Bool(TR("Linear ajustado à seleção"), false, 0, V2(0, 0))) {
            if (app_mtool_falloff_fit(app)) s->falloff.type = FALLOFF_LINEAR;
        }
        if (igSelectable_Bool(TR("Desenhar o linear na vista (ferramenta)"), false, 0, V2(0, 0))) app_mesh_tool_set(app, MTOOL_FALLOFF_LINEAR);
        igSeparator();
        if (igSelectable_Bool(TR("Twist (torcer)"), false, 0, V2(0, 0))) app_mtool_deform_begin(app, true, false);
        if (igSelectable_Bool(TR("Taper (afunilar)"), false, 0, V2(0, 0))) app_mtool_deform_begin(app, false, false);
        igEndPopup();
    }
}

static void orient_menu_items(App* app) {
    Scene* s = &app->scene;
    for (int i = 0; i < ORIENT_COUNT; i++)
        if (ui_menu_item(ORIENT_ICONS[i], TR(transform_orientation_name(i)), -1, s->orientation == i, true))
            s->orientation = i;
}

static void shade_menu(App* app) { shade_menu_items(app, app_edit_mesh(app) != NULL || scene_selected_count(&app->scene) > 0); }

// The top bar's menus (File, Edit, Window, Render, Help): each a function of the table of menus, so an interface
// profile can place them, whole or in part, in a menu bar of its own (ui_menus.h).
static void recent_menu_items(App* app) {
    AppState* st = app_state();
    for (int i = 0; i < st->recent_count; i++) {
        const char* name = st->recent[i];
        for (const char* c = st->recent[i]; *c; c++)
            if (*c == '/' || *c == '\\') name = c + 1;
        igPushID_Int(i);
        if (ui_menu_item(ICON_FILE_NEW, name, -1, false, true)) app_open_path_request(app, st->recent[i]);
        if (igIsItemHovered(0)) igSetTooltip("%s", st->recent[i]);
        igPopID();
    }
    igSeparator();
    if (ui_menu_item(ICON_CLOSE, TR("Limpar a lista"), -1, false, true)) {
        st->recent_count = 0;
        app_state_changed();
    }
}

static void file_io_menu_items(App* app) {
    ui_pipeline_file_menu(app); // Link, Append, Pipeline (pipeline.h)
    igSeparator();
    ui_file_io_menus(app);
}

static void file_menu_items(App* app) {
    if (ui_menu_item(ICON_FILE_NEW, TR("Novo"), KM_FILE_NEW, false, true)) app_request(app, PENDING_NEW);
    if (ui_menu_item(ICON_FILE_OPEN, TR("Abrir..."), KM_FILE_OPEN, false, true)) app_request(app, PENDING_OPEN);
    if (ui_begin_menu(ICON_FILE_OPEN, TR("Abrir recente"), app_state()->recent_count > 0)) {
        recent_menu_items(app);
        ui_end_menu();
    }
    if (ui_begin_menu(ICON_NONE, TR("Recuperar"), true)) {
        if (ui_menu_item(ICON_FILE_OPEN, TR("Autossalvamento"), -1, false, app->autosave_path[0] != '\0'))
            app_request(app, PENDING_RECOVER);
        ui_end_menu();
    }
    igSeparator();
    if (ui_menu_item(ICON_FILE_SAVE, TR("Salvar"), KM_FILE_SAVE, false, true)) app_save(app, false);
    if (ui_menu_item(ICON_FILE_SAVE, TR("Salvar como..."), KM_FILE_SAVE_AS, false, true)) app_save(app, true);
    if (ui_menu_item(ICON_FILE_SAVE, TR("Salvar incremental"), KM_FILE_SAVE_INCREMENT, false, true)) app_save_incremental(app);
    if (ui_begin_menu(ICON_PREFERENCES, TR("Padrões da interface"), true)) { // Blender's File > Defaults
        ui_prefs_defaults_menu(app);
        ui_end_menu();
    }
    igSeparator();
    file_io_menu_items(app);
    ui_extdata_file_menu(app); // Blender's File > External Data (ui_extdata.c)
    igSeparator();
    if (ui_menu_item(ICON_QUIT, TR("Sair"), KM_QUIT, false, true)) app_request(app, PENDING_QUIT);
}

static void edit_menu_items(App* app) {
    char undo_text[96], redo_text[96];
    const char* u = undo_label(app, 0);
    const char* r = undo_label(app, 1);
    snprintf(undo_text, sizeof undo_text, u ? TR("Desfazer: %s") : TR("Desfazer"), u ? TR(u) : "");
    snprintf(redo_text, sizeof redo_text, r ? TR("Refazer: %s") : TR("Refazer"), r ? TR(r) : "");
    if (ui_menu_item(ICON_UNDO, undo_text, KM_UNDO, false, u != NULL)) app_undo(app);
    if (ui_menu_item(ICON_REDO, redo_text, KM_REDO, false, r != NULL)) app_redo(app);
    // Undo History: every state, the newest on top; a click goes straight to it
    if (igBeginMenu(TR("Histórico do desfazer"), app->undo_count > 1)) {
        for (int i = app->undo_count - 1; i >= 0; i--) {
            char item[128];
            const char* label = undo_step_label(app, i);
            snprintf(item, sizeof item, "%d. %s", i, label ? TR(label) : "?");
            igPushID_Int(i);
            if (igMenuItem_Bool(item, NULL, i == app->undo_pos, true)) app_undo_goto(app, i);
            igPopID();
        }
        igEndMenu();
    }
    if (ui_menu_item(ICON_NONE, TR("Repetir o último comando"), KM_REPEAT_LAST, false, app->last_command[0] != 0)) ui_command_repeat(app);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Pesquisar comandos..."), KM_SEARCH_MENU, false, true)) ui_search_menu_open(app);
    igSeparator();
    if (ui_menu_item(ICON_PREFERENCES, TR("Preferências..."), KM_PREFERENCES, false, true)) app->show_prefs = true;
}

static void window_menu_items(App* app) {
    // Blender's Window > New Window, as a window inside this one: any editor, moved and resized freely.
    if (ui_begin_menu(ICON_WINDOW, TR("Nova janela flutuante"), true)) {
        int e = ui_editor_type_menu(-1);
        if (e >= 0) app_float_open(app, e, NULL, NULL);
        ui_end_menu();
    }
    int open_floats = 0;
    for (int i = 0; i < TL_MAX_FLOATS; i++) open_floats += app->floats[i].used ? 1 : 0;
    if (ui_menu_item(ICON_CLOSE, TR("Fechar janelas flutuantes"), -1, false, open_floats > 0))
        for (int i = 0; i < TL_MAX_FLOATS; i++) app->floats[i].used = false;
    // RG7: the Retarget editor (a motion onto a character), also in the editors' menu (Animation)
    if (ui_menu_item(ICON_ARMATURE, TR("Retarget..."), -1, false, true)) ui_retarget_menu_open(app);
    if (ui_menu_item(ICON_NONE, TR("Episódio..."), -1, false, true)) ui_episode_open(app); // I49 (ui_episode.c)
    if (ui_menu_item(ICON_NONE, TR("Captura ao vivo..."), -1, false, true)) ui_livecap_open(app); // I15 (ui_livecap.c)
    if (ui_menu_item(ICON_CAMERA, TR("Câmera virtual (celular)..."), -1, false, true)) ui_vcam_open(app); // ui_vcam.c
    if (ui_menu_item(ICON_CAMERA, TR("Tomada de tracking (ARCore)..."), -1, false, true)) ui_artake_open(app); // B4 (ui_artake.c)
#ifdef __ANDROID__
    if (ui_menu_item(ICON_NONE, TR("Mocap: fontes (teste)..."), -1, false, true)) ui_mocap_sources_open(app); // MC1
#endif
#ifdef __ANDROID__
    if (ui_menu_item(ICON_NONE, TR("Mocap: corpo ao vivo (teste)..."), -1, false, true)) ui_mocap_live_open(app); // MC6
#endif
    igSeparator();
    if (ui_menu_item(ICON_FULLSCREEN, TR("Maximizar área"), KM_AREA_MAXIMIZE, app->maximized_area >= 0, true))
        ui_toggle_maximize_area(app);
    if (ui_menu_item(ICON_NONE, TR("Próximo espaço de trabalho"), KM_WORKSPACE_NEXT, false, true)) ui_cycle_workspace(app, 1);
}

static void render_menu_items(App* app) {
    if (ui_menu_item(ICON_RENDER, TR("Renderizar imagem"), KM_RENDER_IMAGE, false, true)) app_render_start(app);
    if (ui_menu_item(ICON_FILM, TR("Renderizar animação..."), KM_RENDER_ANIMATION, false, !app->anim_render))
        app->open_render_anim_confirm = true;
    if (ui_menu_item(ICON_SOUND, TR("Renderizar áudio..."), -1, false, app_audio_has_sound(app))) app_audio_mixdown_dialog(app);
    ui_playblast_menu_item(app); // A1: the viewport's animation without overlays (playblast.c)
    if (ui_menu_item(ICON_EDITOR_IMAGE, TR("Ver resultado"), KM_RENDER_VIEW, app->show_render, true))
        app->show_render = !app->show_render;
    if (ui_menu_item_text(ICON_STOP, TR("Parar renderização"), "Esc", false, app_render_running(app))) app_render_stop(app);
    if (ui_menu_item(ICON_FILE_SAVE, TR("Salvar imagem..."), -1, false, !app_render_running(app) && app->render_rgba))
        app_render_save(app);
}

static void help_menu_items(App* app) {
    if (ui_menu_item(ICON_HELP, TR("Manual"), KM_HELP, false, true)) app_manual_open(app, "index");
    if (ui_menu_item(ICON_INFO, TR("Notas da versão"), -1, false, true)) ui_release_notes_open(app, NULL);
    if (ui_menu_item(ICON_TLENDER, TR("Tela de abertura"), -1, false, true)) ui_splash_open(app);
    if (ui_menu_item(ICON_PREFERENCES, TR("Configuração rápida..."), -1, false, true)) ui_setup_open(app);
    if (ui_menu_item(ICON_KEYFRAME, TR("Atalhos de teclado"), -1, false, true)) app_manual_open(app, "shortcuts");
    if (ui_menu_item(ICON_KEYBOARD, TR("Folha de atalhos para imprimir (PDF)..."), -1, false, true)) ui_shortcut_sheet_save(app);
    igSeparator();
    ui_test_log_menu(app); // the test record: local and optional (test_log.h)
    if (ui_menu_item(ICON_BUG, TR("Reportar um bug..."), -1, false, true)) ui_bugreport_open(app);
    if (ui_menu_item(ICON_ADD, TR("Enviar sugestão..."), -1, false, true)) ui_suggestion_open(app);
    igSeparator();
    {
        UpdateStatus us = app_update_status();
        char label[160];
        if (us == UPD_AVAILABLE || us == UPD_READY || us == UPD_DOWNLOADING) {
            snprintf(label, sizeof label, TR("Atualizar para o Tlender %s..."), app_update_info()->version);
            if (ui_menu_item(ICON_EXPORT, label, -1, false, true)) ui_update_open_dialog(app);
        } else if (ui_menu_item(ICON_EXPORT, TR("Procurar atualizações..."), -1, false, us != UPD_CHECKING)) {
            app_update_check(app, true);
        }
    }
    if (ui_menu_item(ICON_FILE_OPEN, TR("Pasta dos relatórios de crash"), -1, false, true)) {
        char dir[1100];
        if (crash_reports_dir("crashes", dir, sizeof dir)) crash_open_folder(dir, NULL);
    }
    igSeparator();
    if (ui_menu_item(ICON_INFO, TR("Sobre o Tlender"), -1, false, true)) app->open_about = true;
    if (ui_menu_item(ICON_HELP, TR("Demonstração do ImGui"), -1, app->show_demo, true)) app->show_demo = !app->show_demo;
}

// The registered menus (ui.h): Quick Favorites keeps them whole or one item, F3 searches their items.
static const UiMenuDef k_menus[UIMENU_COUNT] = {
    [UIMENU_ADD] = { "add", N_("Adicionar"), ICON_ADD, KM_ADD_MENU, add_menu_items },
    [UIMENU_SNAP] = { "snap", N_("Encaixar"), ICON_CURSOR, KM_SNAP_MENU, snap_menu_items },
    [UIMENU_UV] = { "uv", N_("UV"), ICON_EDITOR_IMAGE, KM_UV_MENU, uv_menu_items },
    [UIMENU_EDGE] = { "edge", N_("Aresta"), ICON_EDGE_SEL, KM_EDGE_MENU, edge_menu_items },
    [UIMENU_SHADE] = { "shade", N_("Sombreamento"), ICON_SHADING_SOLID, -1, shade_menu },
    [UIMENU_KEY] = { "key", N_("Inserir keyframe"), ICON_KEYFRAME_FILLED, KM_KEY_MENU, ui_key_menu_items },
    [UIMENU_POSE] = { "pose", N_("Pose"), ICON_POSE, -1, ui_vp_pose_menu },
    [UIMENU_MERGE] = { "merge", N_("Mesclar"), ICON_MERGE, KM_MERGE_MENU, ui_merge_menu_items },
    // the 3D view header's (ui_view3d_menus.c)
    [UIMENU_VIEW] = { "view", N_("Exibir"), ICON_NONE, -1, ui_vp_view_menu },
    [UIMENU_SELECT] = { "select", N_("Selecionar"), ICON_TOOL_SELECT, -1, ui_vp_select_menu },
    [UIMENU_OBJECT] = { "object", N_("Objeto"), ICON_OBJECT, -1, ui_vp_object_menu },
    [UIMENU_MESH] = { "mesh", N_("Malha"), ICON_MESH, -1, ui_vp_mesh_menu },
    [UIMENU_VERTEX] = { "vertex", N_("Vértice"), ICON_VERTEX_SEL, KM_MESH_VERTEX_MENU, ui_vp_vertex_menu },
    [UIMENU_FACE] = { "face", N_("Face"), ICON_FACE_SEL, KM_MESH_FACE_MENU, ui_vp_face_menu },
    [UIMENU_ARMATURE] = { "armature", N_("Armature"), ICON_ARMATURE, -1, ui_vp_armature_menu },
    // the top bar's (not searched by F3 nor listed by Quick Favorites: UIMENU_SEARCHED)
    [UIMENU_FILE] = { "file", N_("Arquivo"), ICON_FILE_OPEN, -1, file_menu_items },
    [UIMENU_RECENT] = { "recent", N_("Abrir recente"), ICON_FILE_OPEN, -1, recent_menu_items },
    [UIMENU_FILE_IO] = { "file_io", N_("Importar e exportar"), ICON_NONE, -1, file_io_menu_items },
    [UIMENU_EDIT] = { "edit", N_("Editar"), ICON_NONE, -1, edit_menu_items },
    [UIMENU_WINDOW] = { "window", N_("Janela"), ICON_WINDOW, -1, window_menu_items },
    [UIMENU_RENDER] = { "render", N_("Renderizar"), ICON_RENDER, -1, render_menu_items },
    [UIMENU_HELP] = { "help", N_("Ajuda"), ICON_HELP, -1, help_menu_items },
    // the parts of the Add menu
    [UIMENU_ADD_MESH] = { "add_mesh", N_("Malha"), ICON_MESH, -1, add_mesh_items },
    [UIMENU_ADD_CURVE] = { "add_curve", N_("Curva"), ICON_CURVE, -1, ui_curve_add_menu },
    [UIMENU_ADD_LIGHT] = { "add_light", N_("Luz"), ICON_LIGHT, -1, add_light_items },
    [UIMENU_ADD_ARMATURE] = { "add_armature", N_("Armature"), ICON_ARMATURE, -1, ui_add_armature_menu },
    [UIMENU_ADD_HAIR] = { "add_hair", N_("Hair"), ICON_HAIR, -1, ui_hair_add_menu },
    [UIMENU_ADD_FIELD] = { "add_field", N_("Campo de força"), ICON_FORCE_FIELD, -1, ui_force_field_add_menu },
    [UIMENU_ADD_PARTICLES] = { "add_particles", N_("Partículas"), ICON_PARTICLES, -1, ui_particles_add_menu },
    [UIMENU_ADD_SIM] = { "add_sim", N_("Simulação"), ICON_PHYSICS, -1, add_sim_items },
};

const UiMenuDef* ui_menu_def(int id) { return id >= 0 && id < UIMENU_COUNT ? &k_menus[id] : NULL; }

int ui_menu_find(const char* id) {
    for (int i = 0; i < UIMENU_COUNT && id; i++)
        if (strcmp(k_menus[i].id, id) == 0) return i;
    return -1;
}

void ui_uv_menu_items(App* app) { ui_menu_run(app, UIMENU_UV); }

static void toggle_ortho(View3D* v) {
    v->ortho = !v->ortho;
    v->auto_ortho = false;
}

// ---------------------------------------------------------------------------
// Workspace tabs (workspace.h), as in Blender's top bar: a click shows a tab, a double-click renames it, a drag moves
// it, the right click opens its menu (duplicate, rename, default areas, move, delete) and "+" at the end adds a tab
// (a copy of the current one or any built-in workspace).
// ---------------------------------------------------------------------------

enum { TABOP_NONE, TABOP_DUP, TABOP_ADD, TABOP_DELETE, TABOP_RESET, TABOP_MOVE, TABOP_RENAME };
static struct {
    int op, tab, arg;
    char name[TL_WORKSPACE_NAME_LEN];
} s_tabop;
static int s_tab_rename = -1; // tab whose rename field opens next frame

void ui_cycle_workspace(App* app, int dir) {
    int n = app->ws.count;
    if (n > 0) app_set_workspace_tab(app, ((app->ws_active + dir) % n + n) % n);
}

// The "+" menu: a copy of the current tab, then every built-in workspace (Blender's Add Workspace > General...).
// at: where a new tab goes.
static void workspace_add_menu_items(App* app, int at) {
    if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar a atual"), -1, false, app->ws.count < TL_MAX_WORKSPACES)) {
        s_tabop.op = TABOP_DUP;
        s_tabop.tab = app->ws_active;
    }
    igSeparatorText(TR("Novo a partir de"));
    for (int i = 0; i < workspace_template_count(); i++) {
        const WorkspaceTemplate* t = workspace_template(i);
        if (ui_menu_item(ICON_WINDOW, t->name, -1, false, app->ws.count < TL_MAX_WORKSPACES)) {
            s_tabop.op = TABOP_ADD;
            s_tabop.arg = t->kind;
            s_tabop.tab = at;
        }
    }
}

static void apply_tab_op(App* app) {
    WorkspaceList* l = &app->ws;
    int op = s_tabop.op, t = s_tabop.tab;
    s_tabop.op = TABOP_NONE;
    int show = -1;
    switch (op) {
    case TABOP_DUP: show = workspace_duplicate(l, t); break;
    case TABOP_ADD: show = workspace_add(l, s_tabop.arg, NULL, t); break;
    case TABOP_DELETE: {
        int active = app->ws_active;
        if (!workspace_remove(l, t, &active)) {
            app_set_status(app, "%s", TR("A última aba não pode ser excluída"));
            return;
        }
        app->ws_active = -1; // the shown tab may have moved: switch to it again (its mode rules run)
        show = active;
        break;
    }
    case TABOP_RESET:
        if (workspace_reset(l, t) && t == app->ws_active) app->maximized_area = -1;
        break;
    case TABOP_MOVE: {
        int active = app->ws_active;
        if (workspace_move(l, t, s_tabop.arg, &active)) app->ws_active = active;
        break;
    }
    case TABOP_RENAME: workspace_rename(l, t, s_tabop.name); break;
    default: return;
    }
    if ((op == TABOP_DUP || op == TABOP_ADD) && show < 0) {
        app_set_status(app, TR("No máximo %d abas"), TL_MAX_WORKSPACES);
        return;
    }
    if (show >= 0) {
        app->maximized_area = -1;
        app_set_workspace_tab(app, show);
    }
    ui_layout_changed(app);
}

static void tab_op(int op, int tab, int arg) {
    s_tabop.op = op;
    s_tabop.tab = tab;
    s_tabop.arg = arg;
}

static float s_topbar_reserve; // width kept free at the right end of the bar (the profile selector)

static void draw_workspace_tabs(App* app) {
    float sc = app->ui_scale;
    WorkspaceList* l = &app->ws;
    igSameLine(0.0f, 24.0f * sc);
    // Narrow windows (a phone held upright): the tabs that don't fit become one button with the active tab's name that
    // lists them all, instead of running off the screen
    float need = 0.0f, pad = igGetStyle()->FramePadding.x * 2.0f + 2.0f * sc;
    for (int i = 0; i < l->count; i++) need += igCalcTextSize(l->tabs[i].name, NULL, true, -1).x + pad;
    if (need + igGetFrameHeight() > igGetContentRegionAvail().x - s_topbar_reserve) {
        char label[TL_WORKSPACE_NAME_LEN + 16];
        snprintf(label, sizeof label, "%s  v###wstabs", app->ws_active >= 0 && app->ws_active < l->count ? l->tabs[app->ws_active].name : "?");
        igPushStyleColor_U32(ImGuiCol_Button, g_theme.tab_active);
        if (igButton(label, V2(0, 0))) igOpenPopup_Str("##wstabs_menu", 0);
        igPopStyleColor(1);
        ui_tooltip(TR("Espaços de trabalho (abas)"), -1);
        if (igBeginPopup("##wstabs_menu", 0)) {
            for (int i = 0; i < l->count; i++) {
                igPushID_Int(i);
                if (igSelectable_Bool(l->tabs[i].name, app->ws_active == i, 0, V2(0, 0)) && app->ws_active != i)
                    app_set_workspace_tab(app, i);
                igPopID();
            }
            igSeparator();
            if (ui_begin_menu(ICON_ADD, TR("Adicionar aba"), l->count < TL_MAX_WORKSPACES)) {
                workspace_add_menu_items(app, app->ws_active + 1);
                ui_end_menu();
            }
            igEndPopup();
        }
        if (s_tabop.op != TABOP_NONE) apply_tab_op(app);
        return;
    }
    for (int i = 0; i < l->count; i++) {
        WorkspaceTab* w = &l->tabs[i];
        bool on = app->ws_active == i;
        igPushID_Int(i);
        igPushStyleColor_U32(ImGuiCol_Button, on ? g_theme.tab_active : g_theme.topbar_bg);
        igPushStyleColor_U32(ImGuiCol_ButtonHovered, on ? g_theme.tab_active : g_theme.tab_hover);
        igPushStyleColor_U32(ImGuiCol_Text, on ? g_theme.text : g_theme.text_dim);
        if (igButton(w->name, V2(0, 0)) && !on) app_set_workspace_tab(app, i);
        igPopStyleColor(3);
        // a double-click (or Rename in the menu) edits the name in place
        char new_name[TL_WORKSPACE_NAME_LEN];
        if (ui_rename_item(w->name, new_name, sizeof new_name, s_tab_rename == i, 0.0f)) {
            s_tabop.op = TABOP_RENAME;
            s_tabop.tab = i;
            snprintf(s_tabop.name, sizeof s_tabop.name, "%s", new_name);
        }
        if (s_tab_rename == i) s_tab_rename = -1;
        if (igIsItemHovered(ImGuiHoveredFlags_DelayNormal) && !igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
            const WorkspaceTemplate* t = workspace_template_find(w->kind);
            igSetTooltip(TR("%s (feito de: %s)\nDuplo clique renomeia, arrastar reordena, botão direito abre o menu"), w->name,
                         t ? t->name : "?");
        }
        // dragging a tab onto another moves it there
        if (igBeginDragDropSource(ImGuiDragDropFlags_None)) {
            igSetDragDropPayload("TL_TAB", &i, sizeof i, ImGuiCond_Once);
            igText(TR("Mover a aba %s"), w->name);
            igEndDragDropSource();
        }
        if (igBeginDragDropTarget()) {
            const ImGuiPayload* p = igAcceptDragDropPayload("TL_TAB", 0);
            if (p && p->DataSize == (int)sizeof(int) && *(const int*)p->Data != i) tab_op(TABOP_MOVE, *(const int*)p->Data, i);
            igEndDragDropTarget();
        }
        if (igBeginPopupContextItem("##tabctx", ImGuiPopupFlags_MouseButtonRight)) {
            igSeparatorText(w->name);
            if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), -1, false, l->count < TL_MAX_WORKSPACES)) tab_op(TABOP_DUP, i, 0);
            if (ui_menu_item(ICON_NONE, TR("Renomear"), -1, false, true)) s_tab_rename = i;
            if (ui_menu_item(ICON_UNDO, TR("Restaurar áreas padrão"), -1, false, true)) tab_op(TABOP_RESET, i, 0);
            if (ui_begin_menu(ICON_ADD, TR("Adicionar aba"), l->count < TL_MAX_WORKSPACES)) {
                workspace_add_menu_items(app, i + 1);
                ui_end_menu();
            }
            igSeparator();
            if (ui_menu_item(ICON_NONE, TR("Mover para o início"), -1, false, i > 0)) tab_op(TABOP_MOVE, i, 0);
            if (ui_menu_item(ICON_NONE, TR("Mover para a esquerda"), -1, false, i > 0)) tab_op(TABOP_MOVE, i, i - 1);
            if (ui_menu_item(ICON_NONE, TR("Mover para a direita"), -1, false, i + 1 < l->count)) tab_op(TABOP_MOVE, i, i + 1);
            if (ui_menu_item(ICON_NONE, TR("Mover para o fim"), -1, false, i + 1 < l->count)) tab_op(TABOP_MOVE, i, l->count - 1);
            igSeparator();
            if (ui_menu_item(ICON_TRASH, TR("Excluir"), -1, false, l->count > 1)) tab_op(TABOP_DELETE, i, 0);
            igEndPopup();
        }
        igPopID();
        igSameLine(0.0f, 2.0f * sc);
    }
    // "+": a new tab
    igPushStyleColor_U32(ImGuiCol_Button, g_theme.topbar_bg);
    igPushStyleColor_U32(ImGuiCol_ButtonHovered, g_theme.tab_hover);
    if (ui_icon_button("##addtab", ICON_ADD, false, NULL)) igOpenPopup_Str("##addtab_menu", ImGuiPopupFlags_None);
    igPopStyleColor(2);
    ui_tooltip(TR("Adicionar um espaço de trabalho"), -1);
    if (igBeginPopup("##addtab_menu", 0)) {
        workspace_add_menu_items(app, app->ws_active + 1);
        igEndPopup();
    }
    if (s_tabop.op != TABOP_NONE) apply_tab_op(app);
}

static void draw_main_menu(App* app) {
    float sc = app->ui_scale;
    igPushStyleColor_U32(ImGuiCol_MenuBarBg, g_theme.topbar_bg);
    if (!igBeginMainMenuBar()) {
        igPopStyleColor(1);
        return;
    }
    ui_icon(ICON_TLENDER, COL32(242, 140, 51, 255));
    igSameLine(0.0f, 4.0f * sc);
    // View, Select, Add, Object and the menus of each mode are in the 3D view's header (ui_view3d_menus.c), as in
    // Blender's top bar: File, Edit, Render, Window, Help. A profile with a menu bar of its own draws that one.
    if (!ui_menus_bar_draw(app)) {
        static const struct {
            const char* label;
            void (*items)(App* app);
        } top[] = { { N_("Arquivo"), file_menu_items }, { N_("Editar"), edit_menu_items }, { N_("Janela"), window_menu_items },
                    { N_("Renderizar"), render_menu_items }, { N_("Ajuda"), help_menu_items } };
        for (size_t i = 0; i < sizeof top / sizeof top[0]; i++)
            if (igBeginMenu(TR(top[i].label), true)) {
                top[i].items(app);
                igEndMenu();
            }
    }
    ui_script_menu(app); // what the scripts added (nothing without them)
    float selector_w = ui_profile_selector_width(app);
    float scene_w = ui_scene_selector_width(app); // the Scene and View Layer selectors (ui_scenes.c), left of the profile's
    s_topbar_reserve = selector_w + scene_w + 34.0f * sc;
    draw_workspace_tabs(app);
    ui_scene_selector_draw(app, scene_w, selector_w + 14.0f * sc);
    ui_profile_selector_draw(app, selector_w);
    igEndMainMenuBar();
    igPopStyleColor(1);
}

// ---------------------------------------------------------------------------
// Outliner
// ---------------------------------------------------------------------------

// The hierarchy as child lists, rebuilt every frame (O(objects)).
typedef struct OutlinerTree {
    int* first; // first child of each object, -1
    int* next;  // next sibling, -1
} OutlinerTree;

// Object types the filter shows (OutlinerView.types)
enum { OLT_MESH = 1, OLT_ARMATURE = 2, OLT_EMPTY = 4, OLT_LIGHT = 8, OLT_CAMERA = 16, OLT_OTHER = 32, OLT_ALL = 63 };

// Each Outliner area's view (Blender keeps the filter and the search per Outliner): the search text, the restriction
// columns shown and the filters.
typedef struct OutlinerView {
    int area;
    bool init;
    char search[64];
    bool col[COLLR_COUNT]; // restriction columns shown
    bool children;         // objects under their parents (off: every object directly in its collection)
    bool bones;            // the bones under armatures
    int types;             // OLT_* shown
} OutlinerView;

static OutlinerView s_olv[8];
static OutlinerView* s_ol; // the view of the Outliner being drawn

static OutlinerView* outliner_view(int area) {
    int free_slot = -1;
    for (int i = 0; i < 8; i++) {
        if (s_olv[i].init && s_olv[i].area == area) return &s_olv[i];
        if (!s_olv[i].init && free_slot < 0) free_slot = i;
    }
    OutlinerView* v = &s_olv[free_slot >= 0 ? free_slot : (area & 7)];
    memset(v, 0, sizeof *v);
    v->area = area;
    v->init = true;
    v->col[COLLR_EXCLUDE] = v->col[COLLR_SELECT] = v->col[COLLR_HIDE] = v->col[COLLR_RENDER] = true; // what it always showed
    v->children = v->bones = true;
    v->types = OLT_ALL;
    return v;
}

static int object_type_bit(const Object* o) {
    switch (o->type) {
    case OBJ_MESH: return OLT_MESH;
    case OBJ_ARMATURE: return OLT_ARMATURE;
    case OBJ_EMPTY: return OLT_EMPTY;
    case OBJ_LIGHT: return OLT_LIGHT;
    case OBJ_CAMERA: return OLT_CAMERA;
    default: return OLT_OTHER;
    }
}

// What the filter and the search let through, every frame: an object passes (obj_ok), it or an object under it passes
// (obj_sub: its row shows, dimmed when only a child matches), a collection shows (coll_sub).
static struct {
    uint8_t *obj_ok, *obj_sub, *coll_sub;
    int obj_cap, coll_cap;
    bool searching;
    int* rows;     // object rows in display order this frame (Shift+click selects a range of the last frame's)
    int row_count, row_cap;
    int* prev_rows;
    int prev_count, prev_cap;
    int anchor;    // the last clicked object row
    int rename_obj, rename_coll; // a row to rename this frame (the context menu's Rename)
    bool show_active, show_request, top_request; // Numpad . / Home
    // box selection (drag on the empty space, or B then a drag anywhere): the rows of this and the last frame, in
    // content coordinates (screen y + scroll), and the box from its first corner
    OutlinerBoxRow *box_rows, *box_prev;
    int box_n, box_cap, box_prev_n, box_prev_cap;
    bool box_armed, box_on; // B was pressed (the next left drag boxes) / a box is being dragged
    int box_op;
    float box_x0, box_y0;
} s_olf = { .anchor = -1, .rename_obj = -1, .rename_coll = -1 };

static bool grow_u8(uint8_t** p, int* cap, int need) {
    if (need <= *cap) return true;
    uint8_t* q = realloc(*p, (size_t)need);
    if (!q) return false;
    *p = q;
    *cap = need;
    return true;
}

static void outliner_filter(App* app) {
    Scene* s = &app->scene;
    int n = s->object_count, nc = s->colls.count;
    if (n + 1 > s_olf.obj_cap) { // both object arrays grow together
        uint8_t* a = realloc(s_olf.obj_ok, (size_t)n + 1);
        if (a) s_olf.obj_ok = a;
        uint8_t* b = realloc(s_olf.obj_sub, (size_t)n + 1);
        if (b) s_olf.obj_sub = b;
        if (!a || !b) return;
        s_olf.obj_cap = n + 1;
    }
    if (!grow_u8(&s_olf.coll_sub, &s_olf.coll_cap, nc + 1)) return;
    s_olf.searching = s_ol->search[0] != '\0';
    for (int i = 0; i < n; i++) {
        const Object* o = &s->objects[i];
        s_olf.obj_ok[i] = (s_ol->types & object_type_bit(o)) && coll_name_matches(o->name, s_ol->search);
        s_olf.obj_sub[i] = 0;
    }
    // up the parent chain: a passing object shows its ancestors' rows (only when children are shown nested)
    for (int i = 0; i < n; i++) {
        if (!s_olf.obj_ok[i]) continue;
        s_olf.obj_sub[i] = 1;
        for (int p = s->objects[i].parent, d = 0; s_ol->children && p >= 0 && p < n && d < 256; p = s->objects[p].parent, d++)
            s_olf.obj_sub[p] = 1;
    }
    // collections: a matching name (searching), or any object shown in it or in a child
    for (int c = 0; c < nc; c++) s_olf.coll_sub[c] = !s_olf.searching || (c > 0 && coll_name_matches(s->colls.items[c].name, s_ol->search));
    if (s_olf.searching) {
        for (int l = 0; l < s->colls.link_count; l++) {
            const CollLink* k = &s->colls.links[l];
            if (k->object >= 0 && k->object < n && k->collection >= 0 && k->collection < nc && s_olf.obj_sub[k->object])
                s_olf.coll_sub[k->collection] = 1;
        }
        // objects in no collection are in the Scene Collection (the linked ones marked in one pass over the links)
        uint8_t* linked = calloc((size_t)(n ? n : 1), 1);
        for (int l = 0; linked && l < s->colls.link_count; l++)
            if (s->colls.links[l].object >= 0 && s->colls.links[l].object < n) linked[s->colls.links[l].object] = 1;
        for (int i = 0; linked && i < n; i++)
            if (s_olf.obj_sub[i] && !linked[i]) s_olf.coll_sub[0] = 1;
        free(linked);
        // a shown collection shows its parents (children come after their parents in the array: walk backward)
        for (int c = nc - 1; c > 0; c--)
            if (s_olf.coll_sub[c]) {
                int p = s->colls.items[c].parent;
                if (p >= 0 && p < nc) s_olf.coll_sub[p] = 1;
            }
        s_olf.coll_sub[0] = 1;
    }
}

static void outliner_add_row(int object) {
    if (s_olf.row_count >= s_olf.row_cap) {
        int cap = s_olf.row_cap ? s_olf.row_cap * 2 : 256;
        int* r = realloc(s_olf.rows, sizeof *r * (size_t)cap);
        if (!r) return;
        s_olf.rows = r;
        s_olf.row_cap = cap;
    }
    s_olf.rows[s_olf.row_count++] = object;
}

// The row just drawn (its tree node) for the box selection, in content coordinates.
static void outliner_box_row(int collection, int object) {
    if (s_olf.box_n >= s_olf.box_cap) {
        int cap = s_olf.box_cap ? s_olf.box_cap * 2 : 256;
        OutlinerBoxRow* r = realloc(s_olf.box_rows, sizeof *r * (size_t)cap);
        if (!r) return;
        s_olf.box_rows = r;
        s_olf.box_cap = cap;
    }
    ImVec2_c a = igGetItemRectMin(), b = igGetItemRectMax();
    float off = igGetScrollY() - igGetWindowPos().y;
    s_olf.box_rows[s_olf.box_n++] = (OutlinerBoxRow){ collection, object, a.y + off, b.y + off };
}

// What the Outliner listed the last time it was drawn (the in-app test looks): the object rows, the collection rows
// and the object of the first object row (-1).
void ui_outliner_last_rows(int* objects, int* collections, int* first_object) {
    int colls = 0;
    for (int i = 0; i < s_olf.box_n; i++) colls += s_olf.box_rows[i].object < 0 ? 1 : 0;
    if (objects) *objects = s_olf.row_count;
    if (collections) *collections = colls;
    if (first_object) *first_object = s_olf.row_count > 0 ? s_olf.rows[0] : -1;
}

// A box selection is armed or being dragged: the rows don't take clicks nor start a drag and drop.
static bool outliner_boxing(void) { return s_olf.box_armed || s_olf.box_on; }

// Shift+click: the objects between the anchor and this row (in the rows of the last frame), hidden ones too (Blender's
// range select); Ctrl+Shift keeps the rest of the selection. No anchor yet: the active object.
static bool outliner_select_range(App* app, int object, bool extend) {
    Scene* s = &app->scene;
    int anchor = s_olf.anchor >= 0 ? s_olf.anchor : s->active;
    return scene_outliner_range_select(s, s_olf.prev_rows, s_olf.prev_count, anchor, object, extend);
}

// Dropping an object on another parents it there (Blender's Outliner drag and drop, keeping the transform); the
// selected objects go along when the dragged one is selected. target -1 (the empty space): their parents cleared.
static void outliner_drop_target(App* app, int target) {
    if (!igBeginDragDropTarget()) return;
    const ImGuiPayload* p = igAcceptDragDropPayload("TL_OBJECT", 0);
    if (p && p->DataSize == (int)sizeof(int)) {
        int child = *(const int*)p->Data;
        Scene* s = &app->scene;
        if (child >= 0 && child < s->object_count && child != target && app->mode == MODE_OBJECT) {
            bool cycle = false;
            if (object_reparent_drag(s, child, target, &cycle) > 0) undo_push(app, target >= 0 ? N_("Definir pai") : N_("Limpar pai"));
            if (cycle) app_set_status(app, TR("Não é possível: criaria um ciclo de parentesco"));
        }
    }
    igEndDragDropTarget();
}

// Icon drawn in the space left before a tree label.
static void outliner_icon(App* app, IconId icon, ImU32 col) {
    ImVec2_c rmin = igGetItemRectMin(), rmax = igGetItemRectMax();
    float isz = icon_size();
    float x = rmin.x + igGetTreeNodeToLabelSpacing() + 1.0f * app->ui_scale;
    icon_draw(igGetWindowDrawList(), icon, x, (rmin.y + rmax.y - isz) * 0.5f, isz, col);
}

static float outliner_col_x(float row_x, float avail, int r);
static bool outliner_over_columns(float row_x, float avail);
static int outliner_toggle(const char* id, int r, bool restricted, float x, bool enabled);

static void outliner_bone_row(App* app, Armature* a, int b, int depth) {
    Bone* bone = &a->bones[b];
    bool children = false;
    for (int c = 0; c < a->bone_count && !children; c++) children = a->bones[c].parent == b;
    igPushID_Int(b);
    ImGuiTreeNodeFlags fl = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
                            (bone->select ? ImGuiTreeNodeFlags_Selected : 0) |
                            (children ? 0 : ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen);
    char label[TL_BONE_NAME_LEN + 8];
    snprintf(label, sizeof label, "      %s", bone->name);
    float row_x = igGetCursorPosX(), avail = igGetContentRegionAvail().x;
    fl |= ImGuiTreeNodeFlags_AllowOverlap;
    bool faded = !armature_bone_visible(a, b); // hidden (or in hidden collections): grayed, as the objects
    if (faded) igPushStyleColor_U32(ImGuiCol_Text, igGetColorU32_Col(ImGuiCol_TextDisabled, 1.0f));
    bool open = igTreeNodeEx_Str(label, fl);
    if (faded) igPopStyleColor(1);
    if (igIsItemClicked(ImGuiMouseButton_Left) && !igIsItemToggledOpen() && !outliner_over_columns(row_x, avail)) {
        ImGuiIO* io = igGetIO_Nil();
        if (!io->KeyCtrl && !io->KeyShift) armature_select_all(a, 1, app->mode == MODE_EDIT);
        if (!bone->hide_select) { // an unselectable bone becomes active (its properties) without being selected
            bone->select = true;
            if (app->mode == MODE_EDIT) bone->select_head = bone->select_tail = true;
        }
        a->active = b;
    }
    char new_name[TL_BONE_NAME_LEN];
    if (ui_rename_item(bone->name, new_name, sizeof new_name, false, igGetTreeNodeToLabelSpacing() + icon_size() + 4.0f * app->ui_scale))
        app_rename_bone(app, a, b, new_name);
    outliner_icon(app, ICON_BONE, b == a->active ? g_theme.icon_data : theme_with_alpha(g_theme.icon_data, 0.75f));
    // restriction columns, as Blender's Outliner shows them on bones: Selectable (the arrow) and the eye (Hide)
    if (s_ol->col[COLLR_SELECT] && outliner_toggle("##bsel", COLLR_SELECT, bone->hide_select, outliner_col_x(row_x, avail, COLLR_SELECT), true)) {
        bone->hide_select = !bone->hide_select;
        if (bone->hide_select) bone->select = bone->select_head = bone->select_tail = false;
        undo_push(app, N_("Selecionável"));
    }
    if (s_ol->col[COLLR_HIDE]) {
        int hit = outliner_toggle("##bvis", COLLR_HIDE, bone->hide, outliner_col_x(row_x, avail, COLLR_HIDE), true);
        if (hit) {
            bool hide = !bone->hide;
            int n = 0;
            for (int c = 0; c < a->bone_count; c++) { // Shift: the bones under it too
                bool under = c == b;
                for (int p = a->bones[c].parent, d = 0; !under && hit == 3 && p >= 0 && d < 256; p = a->bones[p].parent, d++)
                    under = p == b;
                if (!under) continue;
                a->bones[c].hide = hide;
                if (hide) a->bones[c].select = a->bones[c].select_head = a->bones[c].select_tail = false;
                n++;
            }
            a->revision += n > 0;
            undo_push(app, hide ? N_("Ocultar") : N_("Reexibir"));
        }
    }
    if (open && children) {
        for (int c = 0; c < a->bone_count; c++)
            if (a->bones[c].parent == b && depth < 256) outliner_bone_row(app, a, c, depth + 1);
        igTreePop();
    }
    igPopID();
}

// --- Collections (collection.h): the tree of the Scene Collection, the objects under each one -------------------------

// Dropping on a collection: an object moves there (Ctrl: also links it, as Blender's Ctrl+drag), with the selected
// ones when it is selected; a collection becomes its child, with the other selected collections.
static void outliner_coll_drop(App* app, int c) {
    if (!igBeginDragDropTarget()) return;
    Scene* s = &app->scene;
    const ImGuiPayload* p = igAcceptDragDropPayload("TL_OBJECT", 0);
    if (p && p->DataSize == (int)sizeof(int) && app->mode == MODE_OBJECT) {
        int ob = *(const int*)p->Data;
        bool link = igGetIO_Nil()->KeyCtrl;
        if (ob >= 0 && ob < s->object_count) {
            // the selected objects go along when the dragged one is selected (Blender drags the selection)
            bool group = s->objects[ob].selected;
            for (int i = 0; i < s->object_count; i++) {
                if (i != ob && !(group && s->objects[i].selected)) continue;
                if (link) scene_coll_link(s, c, i);
                else scene_coll_move_object(s, i, c);
            }
            app_coll_flags_changed(app, link ? N_("Ligar à coleção") : N_("Mover para coleção"));
        }
    }
    p = igAcceptDragDropPayload("TL_COLL", 0);
    if (p && p->DataSize == (int)sizeof(int)) {
        int k = *(const int*)p->Data;
        if (k > 0 && k < s->colls.count) {
            // the dragged one and, when it is selected, every other selected collection (by name: moving one renumbers)
            char names[64][TL_COLL_NAME_LEN];
            int n = 0;
            bool group = s->colls.items[k].selected;
            for (int i = 1; i < s->colls.count && n < 64; i++)
                if (i == k || (group && s->colls.items[i].selected)) memcpy(names[n++], s->colls.items[i].name, TL_COLL_NAME_LEN);
            char target[TL_COLL_NAME_LEN];
            memcpy(target, s->colls.items[c].name, sizeof target);
            int moved = 0, refused = 0;
            for (int j = 0; j < n; j++) {
                int a = scene_coll_find(s, names[j]), t = c == 0 ? 0 : scene_coll_find(s, target);
                if (a <= 0 || t < 0 || a == t) continue;
                if (scene_coll_move(s, a, t, -1)) moved++;
                else refused++;
            }
            if (moved) undo_push(app, N_("Mover coleção"));
            if (refused) app_set_status(app, "%s", TR("Não é possível: a coleção ficaria dentro dela mesma"));
        }
    }
    igEndDragDropTarget();
}

// A restriction column of a row: x of column r among the shown ones (Blender's order: exclude, selectable, eye,
// viewport, render), right-aligned in the row.
static float outliner_col_x(float row_x, float avail, int r) {
    float h = igGetFrameHeight();
    int shown = 0, k = 0;
    for (int i = 0; i < COLLR_COUNT; i++) {
        if (!s_ol->col[i]) continue;
        if (i < r) k++;
        shown++;
    }
    return row_x + avail - (float)(shown - k) * h - 0.1f * h;
}

// The mouse is over the restriction columns of a row (the row's own click must not also take a click on a toggle)
static bool outliner_over_columns(float row_x, float avail) {
    int first = -1;
    for (int r = 0; r < COLLR_COUNT && first < 0; r++)
        if (s_ol->col[r]) first = r;
    if (first < 0) return false;
    float x = igGetWindowPos().x - igGetScrollX() + outliner_col_x(row_x, avail, first);
    return igGetIO_Nil()->MousePos.x >= x;
}

static const IconId k_restrict_icon[COLLR_COUNT][2] = { // [column][restricted]
    { ICON_CHECKBOX_ON, ICON_CHECKBOX_OFF }, { ICON_SELECT_ON, ICON_SELECT_OFF }, { ICON_EYE_OPEN, ICON_EYE_CLOSED },
    { ICON_MONITOR, ICON_MONITOR_OFF },      { ICON_RENDER_ON, ICON_RENDER_OFF } };
static const char* const k_restrict_tip[COLLR_COUNT] = {
    N_("Incluir na camada de visualização"), N_("Selecionável"), N_("Visível na viewport (Ctrl+clique isola, Shift+clique: também os filhos)"),
    N_("Ativa nas viewports"), N_("Renderizar") };

// One toggle; returns 1 to flip it (pressed, or a drag from another toggle of the column went over it: Blender's drag
// toggle), 2 Ctrl+click (isolate), 3 Shift+click (with the children).
static int outliner_toggle(const char* id, int r, bool restricted, float x, bool enabled) {
    float h = igGetFrameHeight();
    igSameLine(x, 0.0f);
    igBeginDisabled(!enabled);
    bool pressed = ui_icon_button_ex(id, k_restrict_icon[r][restricted ? 1 : 0], false, NULL, h, h, icon_size(), 0, 0);
    bool flip = enabled && ui_drag_toggle(UI_DT_OUTLINER + r, restricted);
    bool started = ui_drag_toggle_started_here();
    igEndDisabled();
    ui_tooltip(TR(k_restrict_tip[r]), -1);
    if (flip) return 1;
    if (!pressed || started) return 0; // the release of the toggle that flipped at the press
    ImGuiIO* io = igGetIO_Nil();
    return io->KeyCtrl ? 2 : io->KeyShift ? 3 : 1;
}

static void outliner_object_row(App* app, const OutlinerTree* t, int i, int depth);

static void outliner_coll_menu(App* app, int c) {
    Scene* s = &app->scene;
    bool obj_mode = app->mode == MODE_OBJECT;
    if (ui_menu_item(ICON_COLL_NEW, TR("Nova coleção"), KM_OUTLINER_COLL_NEW, false, true)) app_coll_new(app, c);
    if (c > 0) {
        if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar coleção"), -1, false, obj_mode)) app_coll_duplicate(app, c, false);
        ui_tooltip(TR("Uma cópia da coleção e dos filhos, com cópias dos objetos"), -1);
        if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar ligada"), -1, false, true)) app_coll_duplicate(app, c, true);
        ui_tooltip(TR("Uma cópia da coleção e dos filhos com os mesmos objetos"), -1);
        if (ui_menu_item(ICON_NONE, TR("Renomear"), KM_RENAME, false, true)) s_olf.rename_coll = c;
        igSeparator();
        if (ui_menu_item(ICON_TRASH, TR("Excluir"), KM_OUTLINER_DELETE, false, true)) app_coll_delete(app, c, false);
        else if (ui_menu_item(ICON_TRASH, TR("Excluir hierarquia"), -1, false, obj_mode)) app_coll_delete(app, c, true);
    }
    if (c >= s->colls.count) return; // removed
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Selecionar objetos"), -1, false, obj_mode)) app_coll_select_objects(app, c, false);
    if (ui_menu_item(ICON_NONE, TR("Desmarcar objetos"), -1, false, obj_mode)) app_coll_select_objects(app, c, true);
    if (ui_menu_item(ICON_DISCLOSURE_DOWN, TR("Expandir tudo"), -1, false, true)) scene_coll_expand(s, c, true, true);
    if (ui_menu_item(ICON_DISCLOSURE_RIGHT, TR("Recolher tudo"), -1, false, true)) scene_coll_expand(s, c, false, true);
    if (c > 0) {
        igSeparator();
        if (ui_menu_item(ICON_COLL_INSTANCE, TR("Instanciar na cena"), -1, false, obj_mode)) app_coll_add_instance(app, c);
        if (ui_begin_menu(ICON_COLLECTION, TR("Definir cor"), true)) {
            ui_collection_color_menu(app, c);
            ui_end_menu();
        }
        Collection* col = &s->colls.items[c];
        if (ui_begin_menu(ICON_EYE_OPEN, TR("Visibilidade"), true)) {
            if (ui_menu_item(ICON_EYE_OPEN, TR("Isolar"), -1, false, true) && scene_coll_restrict_isolate(s, c, COLLR_HIDE))
                app_coll_flags_changed(app, N_("Isolar coleção"));
            if (ui_menu_item(ICON_EYE_OPEN, TR("Mostrar com os filhos"), -1, false, true)) {
                scene_coll_restrict_recursive(s, c, COLLR_HIDE, false);
                app_coll_flags_changed(app, N_("Reexibir"));
            }
            if (ui_menu_item(ICON_EYE_CLOSED, TR("Ocultar com os filhos"), -1, false, true)) {
                scene_coll_restrict_recursive(s, c, COLLR_HIDE, true);
                app_coll_flags_changed(app, N_("Ocultar"));
            }
            if (ui_menu_item(ICON_RENDER_ON, TR("Ativar no render"), -1, false, true)) {
                scene_coll_restrict_recursive(s, c, COLLR_RENDER, false);
                app_coll_flags_changed(app, N_("Desativar no render"));
            }
            if (ui_menu_item(ICON_RENDER_OFF, TR("Desativar no render"), -1, false, true)) {
                scene_coll_restrict_recursive(s, c, COLLR_RENDER, true);
                app_coll_flags_changed(app, N_("Desativar no render"));
            }
            ui_end_menu();
        }
        if (ui_menu_item(ICON_CHECKBOX_OFF, col->exclude ? TR("Incluir na camada") : TR("Excluir da camada"), -1, false, true)) {
            col->exclude = !col->exclude;
            app_coll_flags_changed(app, N_("Excluir coleção da camada"));
        }
    }
}

static void outliner_collection_row(App* app, const OutlinerTree* t, int c, int depth) {
    Scene* s = &app->scene;
    ImGuiIO* io = igGetIO_Nil();
    float sc = app->ui_scale;
    if (c < s->colls.count && !s_olf.coll_sub[c]) return; // filtered out by the search
    Collection* col = &s->colls.items[c];
    igPushID_Int(100000 + c);
    float row_x = igGetCursorPosX(), avail = igGetContentRegionAvail().x;
    int kids = scene_coll_children(s, c, NULL, 0);
    bool has_objects = scene_coll_objects(s, c, false, NULL, 0) > 0;
    uint8_t flags = scene_coll_flags(s, c);
    ImGuiTreeNodeFlags fl = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
                            ImGuiTreeNodeFlags_AllowOverlap | (col->selected ? ImGuiTreeNodeFlags_Selected : 0) |
                            (kids || has_objects ? 0 : ImGuiTreeNodeFlags_Leaf);
    igSetNextItemOpen(col->expanded || s_olf.searching, ImGuiCond_Always);
    char label[TL_COLL_NAME_LEN + 16];
    snprintf(label, sizeof label, "      %s", c == 0 ? TR("Scene Collection") : col->name);
    bool dim = (flags & (COLLF_EXCLUDED | COLLF_HIDDEN)) != 0;
    if (dim) igPushStyleColor_U32(ImGuiCol_Text, igGetColorU32_Col(ImGuiCol_TextDisabled, 1.0f));
    bool open = igTreeNodeEx_Str(label, fl);
    outliner_box_row(c, -1);
    if (dim) igPopStyleColor(1);
    if (igIsItemToggledOpen() && !s_olf.searching) {
        // Shift+click on the arrow opens or closes everything under it (Blender's recursive expand)
        if (io->KeyShift) scene_coll_expand(s, c, open, true);
        else col->expanded = open;
    }
    if (!outliner_boxing() && igIsItemClicked(ImGuiMouseButton_Left) && !igIsItemToggledOpen() && !outliner_over_columns(row_x, avail)) {
        // Blender's Outliner selection: a click selects only it (the objects too lose theirs), Ctrl+click toggles
        if (io->KeyCtrl) col->selected = !col->selected;
        else {
            scene_coll_select_all(s, false);
            if (app->mode == MODE_OBJECT) scene_deselect_all(s);
            col->selected = c > 0;
        }
        s->colls.active = c; // where new objects go
        app->outliner_coll_focus = true;
    }
    if (igIsItemClicked(ImGuiMouseButton_Right)) {
        s->colls.active = c;
        if (!col->selected) {
            scene_coll_select_all(s, false);
            col->selected = c > 0;
        }
        app->outliner_coll_focus = true;
        igOpenPopup_Str("##collctx", ImGuiPopupFlags_None);
    }
    char new_name[TL_COLL_NAME_LEN];
    bool start = s_olf.rename_coll == c;
    if (start) s_olf.rename_coll = -1;
    if (c > 0 && ui_rename_item(col->name, new_name, sizeof new_name, start, igGetTreeNodeToLabelSpacing() + icon_size() + 4.0f * sc)) {
        scene_coll_rename(s, c, new_name);
        undo_push(app, N_("Renomear coleção"));
    }
    if (c > 0 && !outliner_boxing() && igBeginDragDropSource(0)) {
        igSetDragDropPayload("TL_COLL", &c, sizeof c, ImGuiCond_Once);
        int n = col->selected ? scene_coll_selected_count(s) : 1;
        if (n > 1) igText(TR("Mover %d coleções"), n);
        else igText(TR("Mover a coleção %s"), col->name);
        igEndDragDropSource();
    }
    outliner_coll_drop(app, c);
    ImVec2_c rmin = igGetItemRectMin(), rmax = igGetItemRectMax();
    float rgb[3];
    coll_color_rgb(col->color, rgb);
    ImU32 icol = col->color >= 0 ? igGetColorU32_Vec4((ImVec4_c){ rgb[0], rgb[1], rgb[2], 1.0f }) : g_theme.text;
    outliner_icon(app, ICON_COLLECTION, dim ? theme_with_alpha(icol, 0.5f) : icol);
    if (s->colls.active == c) // the active collection (where new objects go): outlined
        ImDrawList_AddRect(igGetWindowDrawList(), rmin, rmax, theme_with_alpha(g_theme.text, 0.25f), 3.0f, 1.0f, 0);
    if (igBeginPopup("##collctx", 0)) { // Blender's collection context menu
        outliner_coll_menu(app, c);
        igEndPopup();
    }
    if (c >= s->colls.count) { // removed by the menu
        if (open) igTreePop();
        igPopID();
        return;
    }
    col = &s->colls.items[c];
    if (c > 0) { // the restriction columns on the right (Blender's)
        for (int r = 0; r < COLLR_COUNT; r++) {
            if (!s_ol->col[r]) continue;
            char id[16];
            snprintf(id, sizeof id, "##r%d", r);
            bool* f = coll_restrict_flag(col, r);
            int hit = outliner_toggle(id, r, *f, outliner_col_x(row_x, avail, r), true);
            if (!hit) continue;
            static const char* const labels[COLLR_COUNT] = { N_("Excluir coleção da camada"), N_("Selecionável"), N_("Ocultar"),
                                                             N_("Desativar nas viewports"), N_("Desativar no render") };
            if (hit == 2) scene_coll_restrict_isolate(s, c, r); // Ctrl: isolate
            else if (hit == 3) scene_coll_restrict_recursive(s, c, r, !*f); // Shift: with its children
            else *f = !*f;
            app_coll_flags_changed(app, labels[r]);
        }
    }
    if (open) {
        int* list = kids ? malloc(sizeof *list * (size_t)kids) : NULL;
        if (list) {
            scene_coll_children(s, c, list, kids);
            for (int k = 0; k < kids; k++)
                if (depth < TL_COLL_MAX_DEPTH && list[k] < s->colls.count) outliner_collection_row(app, t, list[k], depth + 1);
            free(list);
        }
        // its objects: the roots (no parent in it); children under their parents
        int n = c < s->colls.count ? scene_coll_objects(s, c, false, NULL, 0) : 0;
        int* objs = n ? malloc(sizeof *objs * (size_t)n) : NULL;
        if (objs) {
            scene_coll_objects(s, c, false, objs, n);
            // which objects are in it, to know a parent is here without a scan of the list per child
            int hn = s->object_count; // its size (a row's menu may add or delete objects)
            uint8_t* here = calloc((size_t)(hn ? hn : 1), 1);
            for (int k = 0; here && k < n; k++)
                if (objs[k] >= 0 && objs[k] < hn) here[objs[k]] = 1;
            for (int k = 0; k < n; k++) {
                int i = objs[k];
                if (i >= s->object_count) continue;
                int p = s->objects[i].parent;
                bool parent_here = false;
                if (p >= 0 && s_ol->children) {
                    if (here) parent_here = p < hn && here[p];
                    else for (int j = 0; j < n && !parent_here; j++) parent_here = objs[j] == p;
                }
                if (!parent_here) outliner_object_row(app, t, i, depth + 1);
            }
            free(here);
            free(objs);
        }
        igTreePop();
    }
    igPopID();
}

static void outliner_object_menu(App* app, int i) {
    Scene* s = &app->scene;
    bool obj_mode = app->mode == MODE_OBJECT;
    if (ui_menu_item(ICON_NONE, TR("Selecionar"), -1, false, true)) app_set_object_selection(app, i, true);
    if (ui_menu_item(ICON_NONE, TR("Selecionar hierarquia"), -1, false, obj_mode)) {
        for (int k = 0; k < s->object_count; k++)
            for (int p = k, d = 0; p >= 0 && d < 256; p = s->objects[p].parent, d++)
                if (p == i && s->objects[k].visible) s->objects[k].selected = true;
        s->active = i;
    }
    if (ui_menu_item(ICON_NONE, TR("Desmarcar"), -1, false, true)) s->objects[i].selected = false;
    igSeparator();
    if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), KM_DUPLICATE, false, obj_mode)) app_duplicate_selected(app, false);
    if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar ligado"), KM_DUPLICATE_LINKED, false, obj_mode)) app_duplicate_linked(app);
    if (ui_menu_item(ICON_NONE, TR("Copiar"), KM_OUTLINER_COPY, false, obj_mode)) app_copy_objects(app);
    if (ui_menu_item(ICON_NONE, TR("Colar"), KM_OUTLINER_PASTE, false, obj_mode)) app_paste_objects(app);
    if (ui_menu_item(ICON_NONE, TR("Renomear"), KM_RENAME, false, true)) s_olf.rename_obj = i;
    igSeparator();
    if (ui_menu_item(ICON_TRASH, TR("Excluir"), KM_OUTLINER_DELETE, false, obj_mode)) app_outliner_delete(app);
    if (ui_menu_item(ICON_TRASH, TR("Excluir hierarquia"), -1, false, obj_mode)) {
        for (int k = 0; k < s->object_count; k++)
            for (int p = k, d = 0; p >= 0 && d < 256; p = s->objects[p].parent, d++)
                if (p == i) s->objects[k].selected = true;
        app_delete_selected_objects(app);
        return;
    }
    igSeparator();
    Object* o = &s->objects[i];
    if (ui_menu_item(o->hide ? ICON_EYE_OPEN : ICON_EYE_CLOSED, o->hide ? TR("Mostrar") : TR("Ocultar"), -1, false, obj_mode)) {
        object_set_hidden(s, i, !o->hide);
        undo_push(app, o->hide ? N_("Ocultar") : N_("Reexibir"));
    }
    if (ui_menu_item(ICON_EYE_OPEN, TR("Isolar"), -1, false, obj_mode) && scene_object_isolate(s, i)) undo_push(app, N_("Isolar"));
    if (ui_menu_item(ICON_COLLECTION, TR("Mover para coleção..."), KM_COLL_MOVE, false, obj_mode)) {
        if (!o->selected) app_set_object_selection(app, i, false);
        app_coll_open_menu(app, false);
    }
    if (ui_menu_item(ICON_COLLECTION, TR("Ligar à coleção..."), KM_COLL_LINK, false, obj_mode)) {
        if (!o->selected) app_set_object_selection(app, i, false);
        app_coll_open_menu(app, true);
    }
    igSeparator();
    if (ui_menu_item(ICON_AS_BROWSER, TR("Marcar como asset"), -1, false, obj_mode)) app_assets_mark_selected(app);
}

static void outliner_object_row(App* app, const OutlinerTree* t, int i, int depth) {
    Scene* s = &app->scene;
    ImGuiIO* io = igGetIO_Nil();
    float sc = app->ui_scale;
    Object* o = &s->objects[i];
    if (i < s_olf.obj_cap && !s_olf.obj_sub[i]) { // filtered out: its children may still show (by type)
        if (s_ol->children && !s_olf.searching)
            for (int c = t->first[i]; c >= 0; c = t->next[c])
                if (depth < 256) outliner_object_row(app, t, c, depth);
        return;
    }
    bool matched = i < s_olf.obj_cap && s_olf.obj_ok[i];
    Armature* arm = object_armature(s, o);
    bool children = (s_ol->children && t->first[i] >= 0) || (s_ol->bones && arm && arm->bone_count > 0);
    // A row without children out of sight (scrolled away): only its space, the height of a row drawn in full. The whole
    // row (tree node, toggles, rename, drag and drop, menus, icons) for each of 10 000 objects was ~60 ms a frame.
    static float s_leaf_adv; // a leaf row's advance (cursor y after it minus before)
    if (!children && s_leaf_adv > 0.0f && !(s_olf.show_active && i == s->active) && s_olf.rename_obj != i &&
        !igIsRectVisible_Nil((ImVec2_c){ 1.0f, s_leaf_adv })) {
        outliner_add_row(i);
        igDummy((ImVec2_c){ 1.0f, fmaxf(1.0f, s_leaf_adv - igGetStyle()->ItemSpacing.y) });
        outliner_box_row(-1, i); // its place for the box selection (the dummy's rectangle is the row's)
        return;
    }
    float row_y0 = igGetCursorPosY();
    igPushID_Int(i);
    outliner_add_row(i);
    float row_x = igGetCursorPosX(), avail = igGetContentRegionAvail().x;
    ImGuiTreeNodeFlags fl = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
                            ImGuiTreeNodeFlags_AllowOverlap | ImGuiTreeNodeFlags_DefaultOpen |
                            (o->selected ? ImGuiTreeNodeFlags_Selected : 0) |
                            (children ? 0 : ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen);
    if (s_olf.searching && children) igSetNextItemOpen(true, ImGuiCond_Always);
    char label[TL_NAME_LEN + 8];
    snprintf(label, sizeof label, "      %s", o->name);
    bool faded = !o->visible || !matched;
    if (faded) igPushStyleColor_U32(ImGuiCol_Text, igGetColorU32_Col(ImGuiCol_TextDisabled, 1.0f));
    bool open = igTreeNodeEx_Str(label, fl);
    outliner_box_row(-1, i);
    if (s_olf.show_active && i == s->active) { // Numpad .: Blender's Show Active
        igSetScrollHereY(0.5f);
        s_olf.show_active = false;
    }
    if (faded) igPopStyleColor(1);
    if (!outliner_boxing() && igIsItemClicked(ImGuiMouseButton_Left) && !igIsItemToggledOpen() && !outliner_over_columns(row_x, avail)) {
        // a click selects only it, Ctrl+click toggles, Shift+click the range from the last clicked row
        if (io->KeyShift && app->mode == MODE_OBJECT && outliner_select_range(app, i, io->KeyCtrl)) {
        } else {
            app_set_object_selection(app, i, io->KeyCtrl || io->KeyShift);
            s_olf.anchor = i;
        }
        if (!io->KeyCtrl && !io->KeyShift) scene_coll_select_all(s, false);
        app->outliner_coll_focus = false;
    }
    char new_name[TL_NAME_LEN]; // double-click renames, as in Blender's Outliner
    bool start = s_olf.rename_obj == i;
    if (start) s_olf.rename_obj = -1;
    if (ui_rename_item(o->name, new_name, sizeof new_name, start, igGetTreeNodeToLabelSpacing() + icon_size() + 4.0f * sc))
        app_rename_object(app, i, new_name);
    if (!outliner_boxing() && igBeginDragDropSource(0)) {
        igSetDragDropPayload("TL_OBJECT", &i, sizeof i, ImGuiCond_Once);
        int n = o->selected ? scene_selected_count(s) : 1;
        if (n > 1) igText(TR("%d objetos (solte num objeto: pai; numa coleção: mover; Ctrl: ligar)"), n);
        else igText(TR("Definir pai de %s"), o->name);
        igEndDragDropSource();
    }
    outliner_drop_target(app, i);
    int dropped; // an asset dropped on the row (a material, a pose...) lands on this object
    if (i < s->object_count && asset_browser_drop_target(app, &dropped)) {
        AssetDB* adb = app_assets(app);
        const AssetType* at = asset_entry_type(&adb->entries[dropped]);
        if (at && (at->flags & ASSET_TYPE_DROP_OBJECT)) {
            AssetApplyCtx c = { 0 };
            c.scene = s;
            c.target = ASSET_TARGET_OBJECT;
            c.object = i;
            c.slot = -1;
            AssetApplyResult r;
            char err[256] = "";
            if (asset_apply(adb, dropped, &c, &r, err, sizeof err)) {
                imagelib_sync(s);
                undo_push(app, r.undo_label ? r.undo_label : N_("Adicionar asset"));
            } else app_set_status(app, "%s", err);
        }
    }
    if (igBeginPopupContextItem("##outl_obj_ctx", ImGuiPopupFlags_MouseButtonRight)) {
        if (!o->selected) app_set_object_selection(app, i, false);
        app->outliner_coll_focus = false;
        outliner_object_menu(app, i);
        igEndPopup();
    }
    if (i >= s->object_count) { // deleted by the menu
        if (open && children) igTreePop();
        igPopID();
        return;
    }
    o = &s->objects[i];
    // Object-type icon in the data color (orange for the object), plus a marker for the active one.
    ImVec2_c rmin = igGetItemRectMin(), rmax = igGetItemRectMax();
    outliner_icon(app, icon_object(o), o->visible ? g_theme.icon_object : theme_with_alpha(g_theme.icon_object, 0.5f));
    int lib = pipeline_object_lib(s, i);
    if (lib >= 0) { // linked from another file (pipeline.h): a chain link on the icon, in the library's state color
        float isz = icon_size(), small = isz * 0.62f;
        float x = rmin.x + igGetTreeNodeToLabelSpacing() + 1.0f * app->ui_scale - small * 0.45f; // bottom left of the icon
        int st = s->pipe->libs[lib].status;
        ImU32 c = st == PIPE_STATUS_OK ? COL32(120, 200, 120, 255) : st == PIPE_STATUS_OUTDATED ? COL32(230, 200, 70, 255) : COL32(240, 120, 60, 255);
        icon_draw(igGetWindowDrawList(), ICON_PIPE_LINK, x, rmax.y - small - 1.0f, small, c);
        if (igIsItemHovered(0))
            igSetTooltip(TR("Ligado de %s (%s)"), pipe_lib_file_name(&s->pipe->libs[lib]), TR(pipe_status_name(st)));
    }
    if (s->active == i) // the active object: a stronger highlight
        ImDrawList_AddRect(igGetWindowDrawList(), rmin, rmax, theme_with_alpha(g_theme.text, o->selected ? 0.45f : 0.25f), 3.0f, 1.0f, 0);

    // restriction columns: the eye (its own, Blender's hide_set) and the render camera; the others are collections'
    bool locked = app->mode != MODE_OBJECT && i == app->edit_object; // the object in a mode stays visible
    if (s_ol->col[COLLR_HIDE]) {
        int hit = outliner_toggle("##vis", COLLR_HIDE, o->hide, outliner_col_x(row_x, avail, COLLR_HIDE), !locked);
        if (hit == 2) { // Ctrl: isolate
            if (scene_object_isolate(s, i)) undo_push(app, N_("Isolar"));
        } else if (hit) {
            bool hide = !o->hide;
            object_set_hidden(s, i, hide);
            if (hit == 3) // Shift: its children too
                for (int k = 0; k < s->object_count; k++)
                    for (int p = s->objects[k].parent, d = 0; p >= 0 && d < 256; p = s->objects[p].parent, d++)
                        if (p == i) object_set_hidden(s, k, hide);
            undo_push(app, hide ? N_("Ocultar") : N_("Reexibir"));
        }
    }
    if (s_ol->col[COLLR_RENDER]) {
        int hit = outliner_toggle("##rnd", COLLR_RENDER, o->hide_render, outliner_col_x(row_x, avail, COLLR_RENDER), true);
        if (hit) {
            o->hide_render = !o->hide_render;
            undo_push(app, N_("Desativar no render"));
        }
    }

    if (open && children) {
        if (s_ol->bones && arm && arm->bone_count > 0) { // the armature's bones, as Blender lists them under its data
            if (igTreeNodeEx_Str(TR("Ossos"), ImGuiTreeNodeFlags_SpanAvailWidth)) {
                for (int b = 0; b < arm->bone_count; b++)
                    if (arm->bones[b].parent < 0) outliner_bone_row(app, arm, b, 0);
                igTreePop();
            }
        }
        if (s_ol->children)
            for (int c = t->first[i]; c >= 0; c = t->next[c])
                if (depth < 256) outliner_object_row(app, t, c, depth + 1);
        igTreePop();
    }
    if (!children) s_leaf_adv = igGetCursorPosY() - row_y0;
    igPopID();
}

// The filter popover (Blender's Outliner filter): the restriction columns and what the tree lists
static void outliner_filter_popover(OutlinerView* v) {
    igSeparatorText(TR("Colunas de restrição"));
    static const char* const names[COLLR_COUNT] = { N_("Excluir da camada"), N_("Selecionável"), N_("Ocultar na viewport"),
                                                    N_("Desativar nas viewports"), N_("Desativar no render") };
    for (int r = 0; r < COLLR_COUNT; r++) {
        ui_icon(k_restrict_icon[r][0], g_theme.icon);
        igSameLine(0.0f, 4.0f);
        igCheckbox(TR(names[r]), &v->col[r]);
    }
    igSeparatorText(TR("Filtro"));
    igCheckbox(TR("Filhos dos objetos"), &v->children);
    igSetItemTooltip("%s", TR("Objetos dentro dos pais (desligado: todos direto na coleção)"));
    igCheckbox(TR("Ossos"), &v->bones);
    igSeparatorText(TR("Tipos de objeto"));
    static const int bits[6] = { OLT_MESH, OLT_ARMATURE, OLT_EMPTY, OLT_LIGHT, OLT_CAMERA, OLT_OTHER };
    static const char* const tn[6] = { N_("Malhas"), N_("Armatures"), N_("Empties"), N_("Luzes"), N_("Câmeras"), N_("Outros") };
    static const IconId ti[6] = { ICON_MESH, ICON_ARMATURE, ICON_EMPTY, ICON_LIGHT, ICON_CAMERA, ICON_OBJECT };
    for (int k = 0; k < 6; k++) {
        bool on = (v->types & bits[k]) != 0;
        ui_icon(ti[k], g_theme.icon_object);
        igSameLine(0.0f, 4.0f);
        if (igCheckbox(TR(tn[k]), &on)) v->types = on ? (v->types | bits[k]) : (v->types & ~bits[k]);
    }
    if (ui_button(TR("Restaurar filtros"), ICON_UNDO, 0.0f)) {
        int area = v->area;
        char search[64];
        memcpy(search, v->search, sizeof search);
        v->init = false;
        *v = *outliner_view(area);
        memcpy(v->search, search, sizeof search);
    }
}

void ui_draw_outliner(App* app, float x, float y, float w, float h) {
    Scene* s = &app->scene;
    ImGuiIO* io = igGetIO_Nil();
    float sc = app->ui_scale;
    if (ui_area_begin("Outliner", "outliner", x, y, w, h, AREA_WINDOW | ImGuiWindowFlags_NoScrollbar)) {
        s_ol = outliner_view(ui_current_area());
        // Header: the editor button, the search, the filter popover and New Collection (Blender's Outliner header)
        ui_editor_button(app);
        igSameLine(0.0f, 6.0f * sc);
        float fh = igGetFrameHeight(), btn = fh * 1.15f;
        igSetNextItemWidth(fmaxf(40.0f * sc, igGetContentRegionAvail().x - 2.0f * btn - 12.0f * sc));
        if (igIsWindowHovered(ImGuiHoveredFlags_ChildWindows) && io->KeyCtrl && igIsKeyPressed_Bool(ImGuiKey_F, false))
            igSetKeyboardFocusHere(0); // Ctrl+F: the search, as Blender
        igInputTextWithHint("##olsearch", TR("Buscar"), s_ol->search, sizeof s_ol->search, 0, NULL, NULL);
        igSetItemTooltip("%s", TR("Mostra só o que tem estas palavras no nome (Ctrl+F)"));
        igSameLine(0.0f, 4.0f * sc);
        bool filtered = s_ol->types != OLT_ALL || !s_ol->children;
        if (ui_icon_button("##olfilter", ICON_AS_FILTER, filtered, NULL)) igOpenPopup_Str("##olfilter_pop", 0);
        ui_tooltip(TR("Filtro: colunas de restrição e o que a árvore mostra"), -1);
        if (igBeginPopup("##olfilter_pop", 0)) {
            outliner_filter_popover(s_ol);
            igEndPopup();
        }
        if (!app->outliner_flat) igSameLine(0.0f, 4.0f * sc);
        if (!app->outliner_flat && ui_icon_button("##olnewcoll", ICON_COLL_NEW, false, NULL)) {
            int parent = s->colls.active >= 0 && s->colls.active < s->colls.count ? s->colls.active : 0;
            int c = app_coll_new(app, parent);
            if (c > 0) {
                scene_coll_select_all(s, false);
                s->colls.items[c].selected = true;
                s->colls.items[parent].expanded = true;
                app->outliner_coll_focus = true;
            }
        }
        if (!app->outliner_flat) ui_tooltip(TR("Nova coleção dentro da coleção ativa"), KM_OUTLINER_COLL_NEW);

        igBeginChild_Str("##tree", V2(0, 0), ImGuiChildFlags_None, 0);
        // Box selection, as Blender's Outliner: B then a left drag anywhere in the tree (right click / Esc cancel);
        // a drag on the empty space below the rows does it too. Shift adds, Ctrl removes, else it replaces.
        {
            OutlinerBoxRow* tr = s_olf.box_prev;
            int tc = s_olf.box_prev_cap;
            s_olf.box_prev = s_olf.box_rows;
            s_olf.box_prev_cap = s_olf.box_cap;
            s_olf.box_prev_n = s_olf.box_n;
            s_olf.box_rows = tr;
            s_olf.box_cap = tc;
            s_olf.box_n = 0;
            bool tree_hover = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
            if (s_olf.box_armed) {
                ui_request_os_cursor(UI_OSCURSOR_CROSSHAIR);
                if (tree_hover && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) {
                    s_olf.box_on = true;
                    s_olf.box_armed = false;
                    s_olf.box_x0 = io->MousePos.x;
                    s_olf.box_y0 = io->MousePos.y + igGetScrollY() - igGetWindowPos().y;
                    s_olf.box_op = io->KeyCtrl ? COLL_BOX_SUB : io->KeyShift ? COLL_BOX_ADD : COLL_BOX_SET;
                } else if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
                    s_olf.box_armed = false;
                }
            }
        }
        s_olf.show_active = s_olf.show_request; // asked last frame (the keys come after the rows)
        s_olf.show_request = false;
        if (s_olf.top_request) igSetScrollY_Float(0.0f);
        s_olf.top_request = false;
        // the rows of the last frame stay for Shift+click; this frame records its own
        int* tmp = s_olf.prev_rows;
        int tcap = s_olf.prev_cap;
        s_olf.prev_rows = s_olf.rows;
        s_olf.prev_cap = s_olf.row_cap;
        s_olf.prev_count = s_olf.row_count;
        s_olf.rows = tmp;
        s_olf.row_cap = tcap;
        s_olf.row_count = 0;
        // Children under their parents, in object order (the last child is appended at the end of the list).
        int n = s->object_count;
        OutlinerTree t = { malloc(sizeof(int) * (size_t)(n ? n : 1)), malloc(sizeof(int) * (size_t)(n ? n : 1)) };
        int* last = malloc(sizeof(int) * (size_t)(n ? n : 1));
        bool colls_ok = scene_colls_ensure(s);
        if (t.first && t.next && last && colls_ok) {
            for (int i = 0; i < n; i++) t.first[i] = t.next[i] = last[i] = -1;
            for (int i = 0; i < n; i++) {
                int p = s->objects[i].parent;
                if (p < 0 || p >= n) continue;
                if (last[p] < 0) t.first[p] = i;
                else t.next[last[p]] = i;
                last[p] = i;
            }
            outliner_filter(app);
            // The collections (collection.h): the Scene Collection and its tree, the objects in each
            if (s_olf.obj_cap >= n && s_olf.coll_cap >= s->colls.count) {
                if (app->outliner_flat) { // Maya's Outliner: no collections, the cameras at the top
                    int* list = n ? malloc(sizeof *list * (size_t)n) : NULL;
                    int count = list ? object_outliner_flat(s, s_ol->children, list, n) : 0;
                    for (int k = 0; k < count; k++) outliner_object_row(app, &t, list[k], 0);
                    free(list);
                } else {
                    outliner_collection_row(app, &t, 0, 0);
                }
            }
            if (s_olf.searching && s_olf.row_count == 0)
                igTextDisabled("%s", TR("Nada encontrado"));
        }
        free(t.first);
        free(t.next);
        free(last);
        // the empty space below the rows: a click deselects everything, the right click opens the Outliner's menu,
        // dropping an object there clears its parent
        ImVec2_c rest = igGetContentRegionAvail();
        if (rest.y < fh) rest.y = fh;
        igInvisibleButton("##olempty", V2(fmaxf(rest.x, 1.0f), rest.y), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        if (igIsItemClicked(ImGuiMouseButton_Left) && !io->KeyCtrl && !io->KeyShift && !s_olf.box_on) {
            scene_coll_select_all(s, false);
            if (app->mode == MODE_OBJECT) scene_deselect_all(s);
        }
        if (!s_olf.box_on && igIsItemActive() && igIsMouseDragging(ImGuiMouseButton_Left, -1.0f) && !igGetDragDropPayload()) {
            s_olf.box_on = true; // a drag from the empty space: a box from the press point
            s_olf.box_x0 = io->MouseClickedPos[0].x;
            s_olf.box_y0 = io->MouseClickedPos[0].y + igGetScrollY() - igGetWindowPos().y;
            s_olf.box_op = io->KeyCtrl ? COLL_BOX_SUB : io->KeyShift ? COLL_BOX_ADD : COLL_BOX_SET;
        }
        if (s_olf.box_on) {
            float off = igGetScrollY() - igGetWindowPos().y;
            float y1 = io->MousePos.y + off;
            ui_select_box(igGetWindowDrawList(), V2(s_olf.box_x0, s_olf.box_y0 - off), io->MousePos);
            if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
                s_olf.box_on = false;
            } else if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
                s_olf.box_on = false;
                scene_outliner_box_select(s, s_olf.box_rows, s_olf.box_n, s_olf.box_y0, y1, s_olf.box_op,
                                          app->mode == MODE_OBJECT);
            }
        }
        outliner_drop_target(app, -1);
        if (igBeginPopupContextItem("##olempty_ctx", ImGuiPopupFlags_MouseButtonRight)) {
            if (ui_menu_item(ICON_COLL_NEW, TR("Nova coleção"), KM_OUTLINER_COLL_NEW, false, true)) app_coll_new(app, s->colls.active);
            if (ui_menu_item(ICON_NONE, TR("Colar"), KM_OUTLINER_PASTE, false, app->mode == MODE_OBJECT)) app_paste_objects(app);
            igSeparator();
            if (ui_menu_item(ICON_EYE_OPEN, TR("Mostrar tudo"), KM_OUTLINER_UNHIDE, false, app->mode == MODE_OBJECT)) {
                for (int i = 0; i < s->object_count; i++) s->objects[i].hide = false;
                for (int c = 1; c < s->colls.count; c++) s->colls.items[c].hide = false;
                scene_colls_update(s);
                undo_push(app, N_("Reexibir"));
            }
            if (ui_menu_item(ICON_DISCLOSURE_DOWN, TR("Expandir tudo"), -1, false, true)) scene_coll_expand(s, 0, true, true);
            if (ui_menu_item(ICON_DISCLOSURE_RIGHT, TR("Recolher tudo"), -1, false, true)) {
                scene_coll_expand(s, 0, false, true);
                s->colls.items[0].expanded = true;
            }
            igEndPopup();
        }
        // dragging near the top or the bottom scrolls (to drop on rows out of sight)
        if ((igGetDragDropPayload() || s_olf.box_on) && igIsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
            ImVec2_c wp = igGetWindowPos(), ws = igGetWindowSize();
            float edge = 2.0f * fh, my = io->MousePos.y, speed = 0.0f;
            if (my < wp.y + edge) speed = -(wp.y + edge - my);
            else if (my > wp.y + ws.y - edge) speed = my - (wp.y + ws.y - edge);
            if (speed != 0.0f) igSetScrollY_Float(igGetScrollY() + speed * 0.4f);
        }
        igEndChild();
        s_olf.show_active = false;
        // Keys with the mouse over the Outliner, as in Blender: X / Delete delete the selected objects and
        // collections, A / Alt+A select or deselect them all, H / Alt+H hide and show, Numpad . scrolls to the active
        // one, Home to the top, Ctrl+C / V copy and paste, C a new collection.
        bool keys = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows) ||
                    (app->inject_action >= 0 && app->inject_editor == ED_OUTLINER);
        if (keys && !io->WantTextInput && app->view.modal == MODAL_NONE) {
            if (input_action(app, KM_OUTLINER_DELETE)) app_outliner_delete(app);
            if (input_action(app, KM_OUTLINER_BOX_SELECT)) s_olf.box_armed = true; // the next left drag draws the box
            if (app->mode == MODE_OBJECT && input_action(app, KM_OUTLINER_SELECT_ALL)) {
                app_select_all(app, 0);
                scene_coll_select_all(s, true);
            }
            if (app->mode == MODE_OBJECT && input_action(app, KM_OUTLINER_DESELECT_ALL)) {
                app_select_all(app, 1);
                scene_coll_select_all(s, false);
            }
            bool hide = app->mode == MODE_OBJECT && input_action(app, KM_OUTLINER_HIDE);
            bool unhide = app->mode == MODE_OBJECT && input_action(app, KM_OUTLINER_UNHIDE);
            for (int i = 0; (hide || unhide) && i < s->object_count; i++) {
                Object* o = &s->objects[i];
                if (hide && o->selected) o->hide = true, o->selected = false; // the own eye (collection.h)
                if (unhide && o->hide) o->hide = false, o->selected = true;
            }
            for (int c = 1; hide && c < s->colls.count; c++) // and the selected collections' eyes
                if (s->colls.items[c].selected) s->colls.items[c].hide = true;
            if (hide || unhide) scene_colls_update(s);
            if (hide) undo_push(app, N_("Ocultar"));
            if (unhide) undo_push(app, N_("Reexibir"));
            if (input_action(app, KM_OUTLINER_SHOW_ACTIVE)) s_olf.show_request = true;
            if (input_action(app, KM_OUTLINER_SHOW_ALL)) s_olf.top_request = true;
            if (input_action(app, KM_OUTLINER_COPY)) app_copy_objects(app); // Blender's outliner.id_copy / id_paste
            if (input_action(app, KM_OUTLINER_PASTE)) app_paste_objects(app);
            if (input_action(app, KM_OUTLINER_COLL_NEW)) app_coll_new(app, s->colls.active); // C: Blender's New Collection
        }
    }
    ui_area_end();
}

// ---------------------------------------------------------------------------
// Properties
// ---------------------------------------------------------------------------

static void prop_label(const char* text) {
    igAlignTextToFramePadding();
    igTextUnformatted(text, NULL);
    igSameLine(igGetFontSize() * 7.5f, -1.0f);
    igSetNextItemWidth(-1.0f);
}

// Records one undo step when the previous widget finishes an edit (end of drag, toggle, Enter).
static void undo_after_edit(App* app, const char* label) {
    if (igIsItemDeactivatedAfterEdit()) undo_push(app, label);
}

static void draw_object_tab(App* app) {
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count) {
        igTextDisabled(TR("Nenhum objeto ativo."));
        igTextWrapped(TR("Clique em um objeto na viewport ou no Outliner."));
        return;
    }
    Object* o = &s->objects[s->active];
    prop_label(TR("Nome"));
    char name[TL_NAME_LEN];
    snprintf(name, sizeof name, "%s", o->name);
    if (igInputText("##name", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL))
        app_rename_object(app, s->active, name); // a name in use becomes "name.001"

    igSeparatorText(TR("Transformação"));
    // Field colors like Blender: yellow = keyed on this frame, green = animated.
    int keyed = anim_target_channels(s, s->active, s->layer_active, "", (float)s->frame_current, true);
    int animated = anim_target_channels(s, s->active, s->layer_active, "", 0.0f, false);
    const int groups[3] = { KEY_LOC, KEY_ROT, KEY_SCALE };
    const char* labels[3] = { N_("Localização"), N_("Rotação"), N_("Escala") };
    for (int g = 0; g < 3; g++) {
        int colors = 0;
        if (keyed & groups[g]) {
            igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0.62f, 0.55f, 0.17f, 1.0f));
            igPushStyleColor_Vec4(ImGuiCol_FrameBgHovered, V4(0.70f, 0.63f, 0.22f, 1.0f));
            colors = 2;
        } else if (animated & groups[g]) {
            igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0.27f, 0.46f, 0.22f, 1.0f));
            igPushStyleColor_Vec4(ImGuiCol_FrameBgHovered, V4(0.33f, 0.54f, 0.27f, 1.0f));
            colors = 2;
        }
        colors += ui_driven_push(app, s->active, "", g * 3, 3, NULL); // purple wins: drivers override keys
        prop_label(TR(labels[g]));
        if (g == 0) {
            igDragFloat3("##loc", &o->loc.x, 0.01f, 0.0f, 0.0f, "%.3f m", 0);
        } else if (g == 1) {
            float deg[3] = { TL_RAD2DEG(o->rot.x), TL_RAD2DEG(o->rot.y), TL_RAD2DEG(o->rot.z) };
            if (igDragFloat3("##rot", deg, 0.5f, 0.0f, 0.0f, "%.1f°", 0))
                o->rot = v3(TL_DEG2RAD(deg[0]), TL_DEG2RAD(deg[1]), TL_DEG2RAD(deg[2]));
        } else {
            igDragFloat3("##scale", &o->scale.x, 0.01f, 0.0f, 0.0f, "%.3f", 0);
        }
        char menu_id[24];
        snprintf(menu_id, sizeof menu_id, "##otmenu%d", g);
        ui_channel_menu(app, menu_id, s->active, "", g * 3, 3, NULL);
        if (igIsItemDeactivatedAfterEdit()) {
            app_autokey(app, s->active);
            undo_push(app, labels[g]);
        }
        if (colors) igPopStyleColor(colors);
    }
    if (igSmallButton(TR("Inserir keyframe (I)"))) app_insert_keyframe(app);
    igSameLine(0, -1);
    if (igSmallButton(TR("Remover keyframe (Alt+I)"))) app_delete_keyframe(app);
    ui_object_anim_panel(app, s->active);
    igSeparatorText(TR("Propriedades customizadas"));
    ui_custom_props_panel(app, s->active, "", false);

    if (app_edit_mesh(app) && s->active == app->edit_object) {
        // Like Blender's N panel in Edit Mode: the median of the selected vertices is editable.
        vec3 median;
        igSeparatorText(TR("Vértices selecionados"));
        if (app_edit_median(app, &median)) {
            vec3 edited = median;
            prop_label(TR("Mediana"));
            if (igDragFloat3("##median", &edited.x, 0.01f, 0.0f, 0.0f, "%.3f m", 0))
                app_edit_translate_selected(app, v3_sub(edited, median));
            undo_after_edit(app, N_("Mover vértices"));
        } else {
            igTextDisabled(TR("Nada selecionado."));
        }
    }

    igSeparatorText(TR("Visibilidade"));
    bool locked = app->mode != MODE_OBJECT && s->active == app->edit_object;
    igBeginDisabled(locked);
    bool shown = !o->hide; // its own eye (its collections may hide it too)
    if (igCheckbox(TR("Visível na viewport"), &shown)) object_set_hidden(s, s->active, !shown);
    undo_after_edit(app, N_("Visibilidade"));
    // Blender's Object > Visibility: a shadow catcher only receives shadows (the floor of a tracked shot), a holdout
    // cuts a hole in the render (render_layers.h)
    if (o->type == OBJ_MESH) {
        igCheckbox(TR("Shadow catcher"), &o->is_shadow_catcher);
        igSetItemTooltip("%s", TR("Só recebe sombras e reflexos: o chão de um vídeo rastreado"));
        undo_after_edit(app, N_("Shadow catcher"));
        igCheckbox(TR("Holdout"), &o->is_holdout);
        igSetItemTooltip("%s", TR("Abre um buraco transparente no render (o que fica na frente no vídeo)"));
        undo_after_edit(app, N_("Holdout"));
    }
    igEndDisabled();

    // Relations (Blender's Object > Relations): parent object, parent type and bone.
    igSeparatorText(TR("Relações"));
    prop_label(TR("Pai"));
    const char* pname = o->parent >= 0 && o->parent < s->object_count ? s->objects[o->parent].name : TR("(nenhum)");
    if (igBeginCombo("##parent", pname, 0)) {
        if (igSelectable_Bool(TR("(nenhum)"), o->parent < 0, 0, V2(0, 0)) && o->parent >= 0) {
            scene_clear_parent(s, s->active, true);
            undo_push(app, N_("Limpar pai"));
        }
        for (int i = 0; i < s->object_count; i++) {
            if (i == s->active || scene_is_ancestor(s, s->active, i)) continue; // no cycles
            igPushID_Int(i);
            if (igSelectable_Bool(s->objects[i].name, o->parent == i, 0, V2(0, 0)) && o->parent != i &&
                scene_set_parent(s, s->active, i, PARENT_OBJECT, NULL, PARENT_SET_OBJECT))
                undo_push(app, N_("Definir pai"));
            igPopID();
        }
        igEndCombo();
    }
    const Armature* parm = o->parent >= 0 && o->parent < s->object_count ? object_armature_c(s, &s->objects[o->parent]) : NULL;
    if (parm) {
        const char* ptypes[2] = { TR("Objeto"), TR("Osso") };
        prop_label(TR("Tipo de pai"));
        int pt = o->parent_type;
        if (igCombo_Str_arr("##ptype", &pt, ptypes, 2, -1) && pt != o->parent_type) {
            const char* bone = parm->active >= 0 && parm->active < parm->bone_count ? parm->bones[parm->active].name
                                                                                     : (parm->bone_count ? parm->bones[0].name : "");
            if (scene_set_parent(s, s->active, o->parent, pt, pt == PARENT_BONE ? bone : NULL, PARENT_SET_OBJECT))
                undo_push(app, N_("Tipo de pai"));
        }
        if (o->parent_type == PARENT_BONE) {
            prop_label(TR("Osso pai"));
            if (igBeginCombo("##pbone", o->parent_bone[0] ? o->parent_bone : TR("(nenhum)"), 0)) {
                for (int b = 0; b < parm->bone_count; b++) {
                    igPushID_Int(b);
                    bool on = strcmp(parm->bones[b].name, o->parent_bone) == 0;
                    if (igSelectable_Bool(parm->bones[b].name, on, 0, V2(0, 0)) && !on &&
                        scene_set_parent(s, s->active, o->parent, PARENT_BONE, parm->bones[b].name, PARENT_SET_OBJECT))
                        undo_push(app, N_("Osso pai"));
                    igPopID();
                }
                igEndCombo();
            }
        }
    }
    if (o->parent >= 0 && igSmallButton(TR("Limpar inverso do pai"))) {
        scene_clear_parent_inverse(s, s->active);
        undo_push(app, N_("Limpar inverso do pai"));
    }

    ui_object_collections_panel(app, s->active); // Blender's Object > Collections and Instancing

    if (o->type == OBJ_MESH) {
        igSeparatorText(TR("Exibição na viewport"));
        prop_label(TR("Cor"));
        igColorEdit3("##color", o->color, 0);
        undo_after_edit(app, N_("Cor"));
        Mesh* m = o->mesh >= 0 ? &s->meshes[o->mesh] : NULL;
        if (m && mesh_attr_find(m, "splat_color") && mesh_attr_find(m, "splat_scale") && mesh_attr_find(m, "splat_rot")) {
            // Gaussian splats (a 3DGS .ply's points): drawn as splats in the viewport (renderer_splat.c)
            if (igCheckbox(TR("Gaussian splats"), &o->show_splats)) undo_push(app, N_("Gaussian splats"));
            igSetItemTooltip("%s", TR("Mostra os pontos como Gaussian splats (cor, opacidade, tamanho e rotação de cada um) na "
                                      "viewport; desligado, como pontos"));
            if (o->show_splats) {
                if (!(o->splat_scale > 0.0f)) o->splat_scale = 1.0f;
                prop_label(TR("Tamanho dos splats"));
                igDragFloat("##splatsize", &o->splat_scale, 0.01f, 0.01f, 10.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                undo_after_edit(app, N_("Tamanho dos splats"));
            }
        }
        if (m) { // smooth shading is the mesh's, face by face (Blender's sharp_face)
            uint32_t ns = mesh_smooth_face_count(m);
            prop_label(TR("Sombreamento"));
            int shade = ns == 0 ? 0 : ns == m->face_count ? 1 : 2;
            const char* shades[3] = { TR("Facetado"), TR("Suave"), TR("Misto") }; // not "Plano": the primitive (Plane)
            if (igCombo_Str_arr("##shade", &shade, shades, ns && ns < m->face_count ? 3 : 2, -1) && shade < 2) {
                m->auto_smooth = false;
                mesh_set_smooth(m, shade == 1);
                undo_push(app, shade ? N_("Sombreamento suave") : N_("Sombreamento plano"));
            }
            prop_label(TR("Suave automático"));
            bool autos = m->auto_smooth;
            if (igCheckbox("##autosmooth", &autos)) {
                mesh_set_auto_smooth(m, autos, m->auto_smooth_angle);
                undo_push(app, N_("Sombreamento suave automático"));
            }
            if (m->auto_smooth) {
                prop_label(TR("Ângulo"));
                float deg = m->auto_smooth_angle * 180.0f / TL_PI;
                if (ui_slider_float("##autoangle", &deg, 0.0f, 180.0f, "%.1f°")) mesh_set_auto_smooth(m, true, deg * TL_PI / 180.0f);
                undo_after_edit(app, N_("Ângulo do suave automático"));
            }
            ui_wnormal_display(app, m);
        }
    }
    ui_object_lighting_panel(app, o); // an emitter's light group and linking (ui_lighting.c)
}

// Vertex groups of a mesh (Blender's Data > Vertex Groups): a search over the names, the list with the active one
// (double-click renames), add, remove and the specials menu; in Edit Mode, Assign / Remove / Select / Deselect with
// the selected vertices and the weight Assign gives.
static void draw_vertex_groups(App* app, Mesh* m) {
    igSeparatorText(TR("Grupos de vértices"));
    float sc = app->ui_scale, bh = igGetFrameHeight();
    float side = bh + igGetStyle()->ItemSpacing.x;
    static char query[64];
    if (m->vgroup_count > 0) {
        igSetNextItemWidth(igGetContentRegionAvail().x - side);
        igInputTextWithHint("##vgsearch", TR("Buscar grupo..."), query, sizeof query, 0, NULL, NULL);
        if (query[0]) {
            igSameLine(0.0f, -1.0f);
            if (ui_icon_button_ex("##vgclear", ICON_CLOSE, false, NULL, bh, bh, icon_size(), 0, 0)) query[0] = '\0';
            ui_tooltip(TR("Limpar a busca"), -1);
        }
    }
    int shown = 0;
    for (int g = 0; g < m->vgroup_count; g++) shown += !query[0] || ui_search_match(m->vgroups[g].name, query);
    float list_w = igGetContentRegionAvail().x - side;
    float rows = shown < 3 ? 3.0f : (shown > 8 ? 8.0f : (float)shown);
    if (igBeginListBox("##vgroups", V2(list_w, rows * igGetTextLineHeightWithSpacing() + 6.0f * sc))) {
        bool editing = app_edit_mesh(app) == m;
        for (int g = 0; g < m->vgroup_count; g++) {
            if (query[0] && !ui_search_match(m->vgroups[g].name, query)) continue;
            igPushID_Int(g);
            char label[TL_VGROUP_NAME_LEN + 8];
            snprintf(label, sizeof label, "      %s", m->vgroups[g].name);
            if (igSelectable_Bool(label, g == m->vgroup_active, 0, V2(0, 0)) && g != m->vgroup_active) {
                m->vgroup_active = g;
                mesh_weights_changed(m); // the Weight Paint colors follow the active group
            }
            ImVec2_c rmin = igGetItemRectMin(), rmax = igGetItemRectMax();
            float isz = icon_size();
            char name[TL_VGROUP_NAME_LEN];
            if (ui_rename_item(m->vgroups[g].name, name, sizeof name, false, isz + 6.0f * sc)) app_rename_vgroup(app, m, g, name);
            icon_draw(igGetWindowDrawList(), ICON_VGROUP, rmin.x + 2.0f * sc, (rmin.y + rmax.y - isz) * 0.5f, isz, g_theme.icon_data);
            if (skin_group_locked(m, g)) // I19: the weight tools leave a locked group alone
                icon_draw(igGetWindowDrawList(), ICON_LOCKED, rmax.x - isz - (editing ? 44.0f : 4.0f) * sc, (rmin.y + rmax.y - isz) * 0.5f, isz, g_theme.icon_data);
            if (editing) { // how many vertices it holds, right-aligned
                char count[24];
                snprintf(count, sizeof count, "%u", mesh_vgroup_vert_count(m, g));
                float tw = igCalcTextSize(count, NULL, false, -1.0f).x;
                ImDrawList_AddText_Vec2(igGetWindowDrawList(), V2(rmax.x - tw - 4.0f * sc, rmin.y), g_theme.text_dim, count, NULL);
            }
            igPopID();
        }
        if (query[0] && shown == 0) igTextDisabled("%s", TR("Nada encontrado"));
        igEndListBox();
    }
    igSameLine(0.0f, -1.0f);
    igBeginGroup();
    if (ui_icon_button_ex("##vgadd", ICON_ADD, false, NULL, bh, bh, icon_size(), 0, 0)) app_vgroup_add(app);
    ui_tooltip(TR("Adicionar grupo de vértices"), -1);
    igBeginDisabled(m->vgroup_count == 0);
    if (ui_icon_button_ex("##vgdel", ICON_TRASH, false, NULL, bh, bh, icon_size(), 0, 0)) app_vgroup_remove(app);
    ui_tooltip(TR("Remover o grupo ativo"), -1);
    if (ui_icon_button_ex("##vgmenu", ICON_DROPDOWN, false, NULL, bh, bh, icon_size(), 0, 0)) igOpenPopup_Str("vg_specials", 0);
    ui_tooltip(TR("Mais opções de grupos de vértices"), -1);
    {
        bool locked = m->vgroup_count > 0 && skin_group_locked(m, m->vgroup_active);
        if (ui_icon_button_ex("##vglock", locked ? ICON_LOCKED : ICON_UNLOCKED, locked, NULL, bh, bh, icon_size(), 0, 0))
            app_skin_group_lock(app, m->vgroup_active, !locked);
        ui_tooltip(TR("Travar o grupo ativo: o pincel e as ferramentas de pesos não mexem nele"), -1);
    }
    igEndDisabled();
    igEndGroup();
    if (igBeginPopup("vg_specials", 0)) { // Blender's Vertex Group Specials
        bool editing = app_edit_mesh(app) == m;
        if (ui_menu_item(ICON_CLOSE, TR("Remover todos os vértices do grupo"), -1, false, m->vgroup_count > 0))
            app_vgroup_clear(app);
        if (ui_menu_item(ICON_CLOSE, TR("Remover os selecionados de todos os grupos"), -1, false, editing))
            app_vgroup_remove_from_all(app);
        igSeparator();
        if (ui_menu_item(ICON_TRASH, TR("Excluir todos os grupos"), -1, false, m->vgroup_count > 0)) app_vgroup_remove_all(app);
        igEndPopup();
    }
    if (m->vgroup_active < 0 || m->vgroup_active >= m->vgroup_count) return;
    char name[TL_VGROUP_NAME_LEN];
    snprintf(name, sizeof name, "%s", m->vgroups[m->vgroup_active].name);
    prop_label(TR("Nome"));
    if (igInputText("##vgname", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL) && name[0])
        app_rename_vgroup(app, m, m->vgroup_active, name);
    if (app_edit_mesh(app) == m) {
        // Blender's Edit Mode row: the selected vertices join or leave the active group; its vertices are selected.
        float avail = igGetContentRegionAvail().x, sp = igGetStyle()->ItemSpacing.x, bw = (avail - sp) * 0.5f;
        ui_set_next_corners(ImDrawFlags_RoundCornersLeft);
        if (ui_button(TR("Atribuir"), ICON_NONE, bw * 0.5f)) app_vgroup_assign(app, true);
        ui_tooltip(TR("Os vértices selecionados entram no grupo ativo com o peso abaixo"), -1);
        igSameLine(0.0f, 0.0f);
        ui_set_next_corners(ImDrawFlags_RoundCornersRight);
        if (ui_button(TR("Retirar"), ICON_NONE, bw * 0.5f)) app_vgroup_assign(app, false);
        ui_tooltip(TR("Os vértices selecionados saem do grupo ativo"), -1);
        igSameLine(0.0f, sp);
        ui_set_next_corners(ImDrawFlags_RoundCornersLeft);
        if (ui_button(TR("Selecionar"), ICON_NONE, bw * 0.5f)) app_vgroup_select(app, true);
        ui_tooltip(TR("Seleciona os vértices do grupo ativo"), -1);
        igSameLine(0.0f, 0.0f);
        ui_set_next_corners(ImDrawFlags_RoundCornersRight);
        if (ui_button(TR("Desmarcar"), ICON_NONE, bw * 0.5f)) app_vgroup_select(app, false);
        ui_tooltip(TR("Desmarca os vértices do grupo ativo"), -1);
        prop_label(TR("Peso"));
        ui_slider_float("##vgweight", &app->vgroup_weight, 0.0f, 1.0f, "%.3f");
    } else {
        igTextDisabled("%s", TR("No Modo Edição: atribuir e remover os vértices selecionados."));
    }
}

static void draw_data_tab(App* app) {
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count) {
        igTextDisabled(TR("Nenhum objeto ativo."));
        return;
    }
    Object* o = &s->objects[s->active];
    if (o->type == OBJ_CURVE) {
        ui_curve_data_tab(app, o);
        return;
    }
    if (o->type == OBJ_HAIR) {
        ui_hair_data_tab(app, o);
        return;
    }
    if (o->type == OBJ_GPENCIL) {
        ui_gpencil_data_tab(app, o);
        return;
    }
    if (o->type == OBJ_MESH && o->mesh >= 0) {
        Mesh* m = &s->meshes[o->mesh];
        igSeparatorText(TR("Malha"));
        bool editing = app_edit_mesh(app) && s->active == app->edit_object;
        if (editing) {
            igText(TR("Vértices:    %u / %u"), mesh_selected_vert_count(m), m->vert_count);
            igText(TR("Arestas:     %u / %u"), mesh_selected_edge_count(m), m->edge_count);
            igText(TR("Faces:       %u / %u"), mesh_selected_face_count(m), m->face_count);
        } else {
            igText(TR("Vértices:    %u"), m->vert_count);
            igText(TR("Arestas:     %u"), m->edge_count);
            igText(TR("Faces:       %u"), m->face_count);
        }
        igText(TR("Triângulos:  %u"), m->tri_count);
        draw_vertex_groups(app, m);
        ui_skin_layers_panel(app, m); // I19 (ui_skin.c)
        ui_shapekeys_panel(app, s->active);
        ui_poseinterp_panel(app, s->active); // I22 (ui_poseinterp.c)
        ui_lipsync_panel(app, s->active);    // I16 (ui_lipsync.c)
        ui_uv_maps_panel(app, m);
        ui_color_attrs_panel(app, m);
        ui_mesh_pick_mesh_panel(app, s->active);
    } else if (o->type == OBJ_ARMATURE) {
        Armature* a = object_armature(s, o);
        if (!a) return;
        igSeparatorText(TR("Esqueleto"));
        const char* positions[2] = { TR("Posição de pose"), TR("Posição de repouso") };
        float bw = (igGetContentRegionAvail().x - igGetStyle()->ItemSpacing.x) * 0.5f;
        for (int i = 0; i < 2; i++) { // Blender's Pose Position / Rest Position toggle
            if (i) igSameLine(0.0f, -1.0f);
            bool on = a->rest_position == (i == 1);
            if (on) {
                ImU32 c = igGetColorU32_Col(ImGuiCol_ButtonActive, 1.0f);
                igPushStyleColor_U32(ImGuiCol_Button, c);
                igPushStyleColor_U32(ImGuiCol_ButtonHovered, c);
            }
            if (igButton(positions[i], V2(bw, 0)) && !on) {
                a->rest_position = i == 1;
                armature_update(a);
                undo_push(app, N_("Posição de repouso"));
            }
            if (on) igPopStyleColor(2);
        }
        igText(TR("Ossos:       %d"), a->bone_count);
        igSeparatorText(TR("Exibição na viewport"));
        const char* displays[3] = { TR("Octaédrico"), TR("Bastão"), TR("B-Bone") };
        prop_label(TR("Exibir como"));
        if (igCombo_Str_arr("##display", &a->display, displays, 3, -1)) undo_push(app, N_("Exibição da armature"));
        if (igCheckbox(TR("Nomes"), &a->show_names)) undo_push(app, N_("Exibição da armature"));
        igSameLine(0.0f, -1.0f);
        if (igCheckbox(TR("Eixos"), &a->show_axes)) undo_push(app, N_("Exibição da armature"));
        igSameLine(0.0f, -1.0f);
        if (igCheckbox(TR("Na frente"), &a->in_front)) undo_push(app, N_("Exibição da armature"));
        ui_armature_collections_panel(app, a);
        ui_mesh_pick_armature_panel(app, a);
        ui_rig_perf_panels(app, s->active);
        ui_autorig_armature_panel(app, a);
        ui_charmap_armature_panel(app, s->active, a); // only with Preferences > Animation > Pose and motion on
        ui_face_armature_panel(app, s->active, a); // face guides, ARKit keys, face weights (ui_face.c)
    } else if (o->type == OBJ_EMPTY) {
        igSeparatorText(TR("Empty"));
        prop_label(TR("Tamanho"));
        igDragFloat("##esize", &o->empty_size, 0.01f, 0.0f, 10000.0f, "%.3f m", 0);
        undo_after_edit(app, N_("Tamanho do empty"));
        ui_image_empty_panel(app, o); // Display As Image: a reference image or movie (ui_video.c)
    } else if (o->type == OBJ_CAMERA) {
        ui_camera_properties(app, o); // ui_camera.c: Lens, Camera, Depth of Field, Viewport Display
        ui_camera_bg_panel(app, o); // Background Images (ui_video.c)
    } else if (o->type == OBJ_LIGHT) {
        int type = o->light_type >= LIGHT_POINT && o->light_type <= LIGHT_AREA ? o->light_type : LIGHT_POINT;
        igSeparatorText(TR("Luz"));
        // Type as a row of joined buttons with the type icons, like Blender's expanded enum.
        float gap = 1.0f * app->ui_scale, h = igGetFrameHeight(), isz = icon_size();
        float bw = (igGetContentRegionAvail().x - 3.0f * gap) / 4.0f;
        for (int t = LIGHT_POINT; t <= LIGHT_AREA; t++) {
            if (t > LIGHT_POINT) igSameLine(0.0f, gap);
            bool on = t == type;
            igPushID_Int(t);
            ImVec2_c p = igGetCursorScreenPos();
            bool click = igInvisibleButton("##ltype", V2(bw, h), 0), hot = igIsItemHovered(0);
            ImDrawList* dl = igGetWindowDrawList();
            ImDrawFlags corners = t == LIGHT_POINT ? ImDrawFlags_RoundCornersLeft : t == LIGHT_AREA ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersNone;
            ImDrawList_AddRectFilled(dl, p, V2(p.x + bw, p.y + h), on ? g_theme.sel : hot ? g_theme.widget_hover : g_theme.widget,
                                     igGetStyle()->FrameRounding, corners);
            const char* label = TR(k_light_types[t]);
            ImVec2_c ts = igCalcTextSize(label, NULL, false, -1.0f);
            float cw = isz + 4.0f * app->ui_scale + ts.x, x = p.x + fmaxf((bw - cw) * 0.5f, 3.0f * app->ui_scale);
            ImU32 ink = on ? g_theme.text_on_sel : g_theme.text;
            icon_draw(dl, icon_light_type(t), x, p.y + (h - isz) * 0.5f, isz, on ? g_theme.text_on_sel : g_theme.icon);
            ImDrawList_PushClipRect(dl, p, V2(p.x + bw, p.y + h), true);
            ImDrawList_AddText_Vec2(dl, V2(x + isz + 4.0f * app->ui_scale, p.y + (h - ts.y) * 0.5f), ink, label, NULL);
            ImDrawList_PopClipRect(dl);
            if (click && !on) {
                o->light_type = t;
                undo_push(app, N_("Tipo de luz"));
            }
            igPopID();
        }
        prop_label(TR("Cor"));
        igColorEdit3("##lcolor", o->light_color, 0);
        undo_after_edit(app, N_("Cor da luz"));
        if (type == LIGHT_SUN) {
            prop_label(TR("Intensidade"));
            igDragFloat("##power", &o->light_power_w, 0.05f, 0.0f, 1000000.0f, "%.3f", 0);
        } else {
            prop_label(TR("Potência"));
            igDragFloat("##power", &o->light_power_w, 5.0f, 0.0f, 1000000.0f, "%.0f W", 0);
        }
        undo_after_edit(app, N_("Potência da luz"));
        if (type == LIGHT_POINT || type == LIGHT_SPOT) {
            prop_label(TR("Raio"));
            igDragFloat("##lradius", &o->light_radius, 0.005f, 0.0f, 100.0f, "%.3f m", 0);
            undo_after_edit(app, N_("Raio da luz"));
        }
        if (type == LIGHT_SUN) {
            prop_label(TR("Ângulo"));
            float deg = TL_RAD2DEG(o->light_angle);
            if (igDragFloat("##angle", &deg, 0.05f, 0.0f, 180.0f, "%.3f°", ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE))
                o->light_angle = TL_DEG2RAD(deg);
            undo_after_edit(app, N_("Ângulo do sol"));
        }
        if (type == LIGHT_SPOT) {
            igSeparatorText(TR("Forma do holofote"));
            prop_label(TR("Tamanho"));
            float deg = TL_RAD2DEG(o->light_spot_size);
            if (igDragFloat("##spot", &deg, 0.5f, 1.0f, 180.0f, "%.1f°", ImGuiSliderFlags_AlwaysClamp | UI_HARD_RANGE))
                o->light_spot_size = TL_DEG2RAD(deg);
            undo_after_edit(app, N_("Tamanho do holofote"));
            prop_label(TR("Suavidade"));
            ui_slider_float("##blend", &o->light_spot_blend, 0.0f, 1.0f, "%.3f");
            undo_after_edit(app, N_("Suavidade do holofote"));
        }
        if (type == LIGHT_AREA) {
            const char* shapes[4] = { TR("Quadrado"), TR("Retângulo"), TR("Disco"), TR("Elipse") };
            prop_label(TR("Forma"));
            if (igCombo_Str_arr("##shape", &o->light_shape, shapes, 4, -1)) undo_push(app, N_("Forma da luz"));
            bool two = o->light_shape == AREA_RECTANGLE || o->light_shape == AREA_ELLIPSE;
            prop_label(two ? TR("Tamanho X") : TR("Tamanho"));
            igDragFloat("##size", &o->light_size, 0.01f, 0.0f, 10000.0f, "%.3f m", 0);
            undo_after_edit(app, N_("Tamanho da luz"));
            if (two) {
                prop_label(TR("Tamanho Y"));
                igDragFloat("##sizey", &o->light_size_y, 0.01f, 0.0f, 10000.0f, "%.3f m", 0);
                undo_after_edit(app, N_("Tamanho da luz"));
            }
        }
        if (type == LIGHT_POINT || type == LIGHT_SPOT) igTextDisabled(TR("O raio deixa as sombras suaves."));
        else if (type == LIGHT_SUN) igTextDisabled(TR("Só a direção importa; o ângulo suaviza as sombras."));
        else igTextDisabled(TR("Emite só pelo lado da frente (-Z local)."));
        ui_light_extra_panel(app, o); // temperature, exposure, spread, IES, gobo, group, linking, aim (ui_lighting.c)
        ui_light_volumetric_panel(app, o); // volumetric light: in the fog, its own light volume (ui_volumetrics.c)
    }
}

// Blender 4.x/5.x's Add Modifier: a dropdown with a submenu per group (Edit, Generate, Deform, Normals, Physics) and a
// type-to-search field, from the table of modifier_types.c (groups without a type stay out).
static void modifier_add_menu(App* app, Object* o) {
    float w = igGetContentRegionAvail().x;
    if (ui_dropdown_button("##addmod", ICON_MODIFIER, TR("Adicionar modificador"), w)) igOpenPopup_Str("##addmod_menu", 0);
    ImVec2_c b = igGetItemRectMin(), e = igGetItemRectMax();
    igSetNextWindowPos(V2(b.x, e.y + 2.0f), ImGuiCond_Appearing, V2(0, 0));
    if (!igBeginPopup("##addmod_menu", 0)) return;
    static UiSearch search;
    bool searching = ui_search_begin(&search, TR("Buscar..."));
    for (int g = 0; g < MODG_COUNT; g++) {
        int types[MOD_TYPE_COUNT];
        int n = modifier_group_types(g, types, MOD_TYPE_COUNT);
        if (n == 0) continue;
        if (searching) {
            for (int k = 0; k < n; k++) {
                const ModifierTypeInfo* m = modifier_type_info(types[k]);
                char text[128];
                snprintf(text, sizeof text, "%s %s", TR(m->label), TR(modifier_group_name(g)));
                if ((m->only_one && modifier_present_in(&app->scene, types[k], o)) || !ui_search_match(text, search.query)) continue;
                if (ui_search_item(&search, m->icon, TR(m->label), TR(modifier_group_name(g)))) {
                    ui_modifier_add(app, types[k]);
                    igCloseCurrentPopup();
                }
            }
        } else if (ui_begin_menu(ICON_NONE, TR(modifier_group_name(g)), true)) {
            for (int k = 0; k < n; k++) {
                const ModifierTypeInfo* m = modifier_type_info(types[k]);
                bool has = m->only_one && modifier_present_in(&app->scene, types[k], o);
                if (ui_menu_item(m->icon, TR(m->label), -1, false, !has && modifier_type_allowed(types[k], o)))
                    ui_modifier_add(app, types[k]);
                ui_tooltip(has ? TR("O objeto já tem este modificador") : TR(m->tip), -1);
            }
            igEndMenu();
        }
    }
    ui_search_end(&search);
    igEndPopup();
}

static void draw_modifiers_tab(App* app) {
    Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count || s->objects[s->active].type != OBJ_MESH) {
        igTextDisabled(TR("Selecione uma malha."));
        return;
    }
    Object* o = &s->objects[s->active];
    modifier_add_menu(app, o);
    ui_modifiers_stack(app, o);
}

// Bone tab: the active bone of the armature (rest joints in Edit Mode, the pose channel otherwise).
static void draw_bone_tab(App* app) {
    Scene* s = &app->scene;
    Armature* a = s->active >= 0 && s->active < s->object_count ? object_armature(s, &s->objects[s->active]) : NULL;
    if (!a || a->active < 0 || a->active >= a->bone_count) {
        igTextDisabled(TR("Nenhum osso ativo."));
        igTextWrapped(TR("Selecione um osso no Modo Pose, no Modo Edição ou no Outliner."));
        return;
    }
    Bone* b = &a->bones[a->active];
    bool edit = app_edit_armature(app) == a;
    char name[TL_BONE_NAME_LEN];
    snprintf(name, sizeof name, "%s", b->name);
    prop_label(TR("Nome"));
    if (igInputText("##bname", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL) && name[0])
        app_rename_bone(app, a, a->active, name); // its vertex groups and bone parents follow
    if (edit) {
        igSeparatorText(TR("Transformação"));
        bool changed = false;
        prop_label(TR("Cabeça"));
        changed |= igDragFloat3("##head", &b->head.x, 0.01f, 0.0f, 0.0f, "%.3f m", 0);
        undo_after_edit(app, N_("Mover osso"));
        prop_label(TR("Cauda"));
        changed |= igDragFloat3("##tail", &b->tail.x, 0.01f, 0.0f, 0.0f, "%.3f m", 0);
        undo_after_edit(app, N_("Mover osso"));
        prop_label(TR("Rolagem"));
        float roll = TL_RAD2DEG(b->roll);
        if (igDragFloat("##roll", &roll, 0.5f, 0.0f, 0.0f, "%.1f°", 0)) {
            b->roll = TL_DEG2RAD(roll);
            changed = true;
        }
        undo_after_edit(app, N_("Rolagem do osso"));
        if (changed) {
            for (int c = 0; c < a->bone_count; c++) // connected children keep their head on this tail
                if (a->bones[c].parent == a->active && a->bones[c].connected) a->bones[c].head = b->tail;
            if (b->connected && b->parent >= 0) a->bones[b->parent].tail = b->head;
            uint8_t* moved = a->use_mirror_x ? calloc((size_t)a->bone_count, 1) : NULL;
            if (moved) { // X-Axis Mirror: the pair follows (Blender's RNA update of edit bones)
                moved[a->active] = 3;
                armature_edit_mirror_update(a, moved, a->active);
                free(moved);
            }
            a->revision++;
            armature_update(a);
        }
        igSeparatorText(TR("Relações"));
        prop_label(TR("Pai"));
        if (igBeginCombo("##bparent", b->parent >= 0 ? a->bones[b->parent].name : TR("(nenhum)"), 0)) {
            if (igSelectable_Bool(TR("(nenhum)"), b->parent < 0, 0, V2(0, 0)) && b->parent >= 0) {
                armature_set_bone_parent(a, a->active, -1, false);
                armature_update(a);
                undo_push(app, N_("Limpar osso pai"));
            }
            for (int p = 0; p < a->bone_count; p++) {
                if (p == a->active || armature_bone_is_ancestor(a, a->active, p)) continue;
                igPushID_Int(p);
                if (igSelectable_Bool(a->bones[p].name, b->parent == p, 0, V2(0, 0)) && b->parent != p &&
                    armature_set_bone_parent(a, a->active, p, false)) {
                    armature_update(a);
                    undo_push(app, N_("Definir osso pai"));
                }
                igPopID();
            }
            igEndCombo();
        }
        bool conn = b->connected;
        igBeginDisabled(b->parent < 0);
        if (igCheckbox(TR("Conectado"), &conn)) {
            armature_set_bone_parent(a, a->active, b->parent, conn);
            armature_update(a);
            undo_push(app, N_("Conectar osso"));
        }
        igEndDisabled();
        ui_bone_inheritance(app, a, b); // what the bone takes from its parent (Blender's Relations)
    } else {
        igSeparatorText(TR("Transformação"));
        int obj = s->active;
        int keyed = anim_target_channels(s, obj, s->layer_active, b->name, (float)s->frame_current, true);
        int animated = anim_target_channels(s, obj, s->layer_active, b->name, 0.0f, false);
        const int groups[3] = { KEY_LOC, KEY_ROT, KEY_SCALE };
        const char* labels[3] = { N_("Localização"), N_("Rotação (quatérnio)"), N_("Escala") };
        for (int g = 0; g < 3; g++) {
            int colors = 0;
            if (keyed & groups[g]) {
                igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0.62f, 0.55f, 0.17f, 1.0f));
                colors = 1;
            } else if (animated & groups[g]) {
                igPushStyleColor_Vec4(ImGuiCol_FrameBg, V4(0.27f, 0.46f, 0.22f, 1.0f));
                colors = 1;
            }
            static const int ch0[3] = { CH_LOC_X, CH_ROT_W, CH_SCALE_X };
            static const int nch[3] = { 3, 4, 3 };
            colors += ui_driven_push(app, obj, b->name, ch0[g], nch[g], NULL);
            prop_label(TR(labels[g]));
            bool changed = false;
            igBeginDisabled(g == 0 && b->connected); // a connected bone can't move away from its parent
            if (g == 0) changed = igDragFloat3("##bloc", &b->loc.x, 0.01f, 0.0f, 0.0f, "%.3f m", 0);
            else if (g == 1) changed = igDragFloat4("##bquat", b->quat, 0.005f, -1.0f, 1.0f, "%.3f", 0);
            else changed = igDragFloat3("##bscale", &b->scale.x, 0.01f, 0.0f, 0.0f, "%.3f", 0);
            igEndDisabled();
            char menu_id[24];
            snprintf(menu_id, sizeof menu_id, "##btmenu%d", g);
            ui_channel_menu(app, menu_id, obj, b->name, ch0[g], nch[g], NULL);
            if (changed) armature_update(a);
            if (igIsItemDeactivatedAfterEdit()) {
                if (g == 1) quat_normalize(b->quat);
                if (app->autokey) anim_key_bone(s, obj, a->active, (float)s->frame_current, groups[g], s->layer_active, 0);
                armature_update(a);
                undo_push(app, labels[g]);
            }
            if (colors) igPopStyleColor(colors);
        }
    }
    ui_bone_bbone_panel(app, a, a->active, edit);
    ui_bone_physics_panels(app, a, a->active, edit); // Dynamics, Muscle & Fat (ui_rigphys.c)
    igSeparatorText(TR("Exibição na viewport"));
    bool shown = !b->hide, selectable = !b->hide_select; // Blender's Hide and the Outliner's Selectable
    if (igCheckbox(TR("Visível"), &shown)) {
        b->hide = !shown;
        if (b->hide) b->select = b->select_head = b->select_tail = false; // as Blender's Hide: what hides is deselected
        a->revision++;
        undo_push(app, shown ? N_("Reexibir") : N_("Ocultar"));
    }
    if (igIsItemHovered(0)) igSetTooltip("%s", TR("Desligado: o osso some da viewport (Alt+H mostra de novo)."));
    if (igCheckbox(TR("Selecionável"), &selectable)) {
        b->hide_select = !selectable;
        if (b->hide_select) b->select = b->select_head = b->select_tail = false;
        undo_push(app, N_("Selecionável"));
    }
    if (igIsItemHovered(0))
        igSetTooltip("%s", TR("Desligado: o osso continua à vista, mas cliques, caixas e Selecionar tudo passam por ele."));
    igSeparatorText(TR("Deformação"));
    if (igCheckbox(TR("Deformar"), &b->deform)) {
        a->revision++;
        undo_push(app, N_("Deformar"));
    }
    igBeginDisabled(!b->deform);
    prop_label(TR("Distância do envelope"));
    igDragFloat("##envd", &b->env_dist, 0.005f, 0.0f, 1000.0f, "%.3f m", 0);
    undo_after_edit(app, N_("Envelope"));
    prop_label(TR("Peso do envelope"));
    igDragFloat("##envw", &b->env_weight, 0.01f, 0.0f, 1000.0f, "%.3f", 0);
    undo_after_edit(app, N_("Envelope"));
    prop_label(TR("Raio da cabeça"));
    igDragFloat("##radh", &b->rad_head, 0.005f, 0.0f, 1000.0f, "%.3f m", 0);
    undo_after_edit(app, N_("Envelope"));
    prop_label(TR("Raio da cauda"));
    igDragFloat("##radt", &b->rad_tail, 0.005f, 0.0f, 1000.0f, "%.3f m", 0);
    undo_after_edit(app, N_("Envelope"));
    igEndDisabled();
    if (!edit && s->active >= 0) {
        igSeparatorText(TR("Propriedades customizadas"));
        ui_custom_props_panel(app, s->active, b->name, false);
    }
    ui_bone_rig_panels(app, a, a->active, edit);
    ui_autorig_bone_panel(app, a, a->active, edit);
}

// Render > Denoise temporal na animação (RenderSettings.denoise_temporal): every engine's Ctrl+F12
static void denoise_temporal_checkbox(App* app, RenderSettings* r) {
    bool temporal = r->denoise_temporal;
    if (igCheckbox(TR("Denoise temporal na animação"), &temporal)) {
        r->denoise_temporal = temporal;
        undo_push(app, N_("Denoise temporal na animação"));
    }
    igSetItemTooltip("%s", TR("Ctrl+F12: cada quadro continua o denoise do anterior, levado pelo movimento, e o ruído que sobra "
                              "não pisca de um quadro para o outro. Um corte de câmera começa de novo."));
}

static void draw_render_tab(App* app) {
    RenderSettings* r = &app->scene.render;
    int cam = render_find_camera(&app->scene);
    { // Render Image and Render Animation side by side (Blender: Render > Render Image / Render Animation)
        float bw = (igGetContentRegionAvail().x - igGetStyle()->ItemSpacing.x) * 0.5f, bh = igGetFrameHeight() * 1.4f;
        if (igButton(TR("Renderizar imagem (F12)"), V2(bw, bh))) app_render_start(app);
        igSameLine(0.0f, -1.0f);
        igBeginDisabled(app->anim_render);
        if (igButton(TR("Renderizar animação (Ctrl+F12)"), V2(bw, bh))) app_render_animation(app);
        igEndDisabled();
        igSetItemTooltip("%s", TR("Renderiza o intervalo de quadros da cena no formato da aba Saída (imagens ou um vídeo)."));
    }
    ui_render_plan(app); // before recording: how many frames and where
    if (cam >= 0) igTextDisabled(TR("Câmera: %s"), app->scene.objects[cam].name);
    else igTextColored(V4(1.0f, 0.6f, 0.3f, 1.0f), TR("Sem câmera: adicione uma para renderizar."));

    const char* engines[3] = { "Ray Tracing", "Render X", TR("Tempo real") };
    prop_label(TR("Motor de render"));
    igCombo_Str_arr("##engine", &r->engine, engines, 3, -1);
    undo_after_edit(app, N_("Motor de render"));
    igSetItemTooltip(r->engine == RENDER_ENGINE_REALTIME
                         ? TR("Tempo real: renderizador diferido na GPU (visibilidade por clusters, iluminação global por cache de radiância, denoiser e TSR), inspirado na Unreal Engine 5. Para a viewport e renders rápidos.")
                         : r->engine == RENDER_ENGINE_X
                         ? TR("Render X: inspirado no Redshift. Cache de irradiância, amostragem adaptativa e filtro Gauss: mais rápido, com um pequeno viés.")
                         : TR("Ray Tracing: path tracing com as convenções do Cycles, sem viés."));

    igSeparatorText(TR("Formato"));
    prop_label(TR("Resolução X"));
    igDragInt("##resx", &r->res_x, 4.0f, 4, 16384, "%d px", 0);
    undo_after_edit(app, N_("Resolução"));
    prop_label(TR("Resolução Y"));
    igDragInt("##resy", &r->res_y, 4.0f, 4, 16384, "%d px", 0);
    undo_after_edit(app, N_("Resolução"));
    prop_label(TR("Escala"));
    ui_slider_int("##pct", &r->res_percent, 1, 100, "%d%%");
    undo_after_edit(app, N_("Resolução"));
    igTextDisabled(TR("Imagem final: %d x %d"), r->res_x * r->res_percent / 100, r->res_y * r->res_percent / 100);

    bool realtime = r->engine == RENDER_ENGINE_REALTIME;
    if (realtime) ui_realtime_panel(app); // its own settings: no samples, bounces or ray marching here
    if (realtime) ui_dlss_panel(app);
    if (realtime) denoise_temporal_checkbox(app, r);
    if (!realtime) {
    igSeparatorText(TR("Dispositivo"));
    const char* devices[2] = { "CPU", TR("GPU (ray tracing)") };
    prop_label(TR("Renderizar em"));
    igCombo_Str_arr("##device", &r->device, devices, 2, -1);
    undo_after_edit(app, N_("Dispositivo de render"));
    if (r->device == RENDER_GPU) {
        if (app->gpu_dev_ok) igTextDisabled("%s, VK_KHR_ray_query", app->gpu_dev.name);
        else igTextColored(V4(1.0f, 0.6f, 0.3f, 1.0f), TR("Esta GPU não tem ray tracing: será usada a CPU."));
    } else {
        igTextDisabled(TR("%d threads"), tl_cpu_count() > 2 ? tl_cpu_count() - 1 : 1);
    }
    bool denoise = r->denoise != 0;
    if (igCheckbox(TR("Denoiser"), &denoise)) r->denoise = denoise;
    undo_after_edit(app, N_("Denoiser"));
    igSetItemTooltip("%s", TR("Denoiser do render final: Open Image Denoise ou DLSS Ray Reconstruction (NVIDIA DLSS, abaixo)"));
    ui_dlss_panel(app);
    if (r->denoise) {
        const char* prefilters[3] = { TR("Nenhum"), TR("Rápido"), TR("Preciso") };
        prop_label(TR("Pré-filtro"));
        if (igCombo_Str_arr("##prefilter", &r->denoise_prefilter, prefilters, 3, -1)) undo_push(app, N_("Pré-filtro do denoiser"));
        igSetItemTooltip(TR("Preciso (como o Blender): limpa as guias de albedo e normal antes e mantém o detalhe das texturas. "
                            "Rápido: o denoiser trata as guias como ruidosas e borra mais."));
        denoise_temporal_checkbox(app, r);
    }
    // Film: the pixel filter (Cycles' Pixel Filter: both path tracers sample it)
    igSeparatorText(TR("Filme e pixels"));
    const char* filters[3] = { TR("Caixa"), TR("Gaussiano"), "Blackman-Harris" };
    prop_label(TR("Filtro de pixel"));
    if (igCombo_Str_arr("##pixfilter", &r->filter_type, filters, 3, -1)) undo_push(app, N_("Filtro de pixel"));
    igSetItemTooltip(TR("Como as amostras de um pixel se espalham (o padrão do Cycles: Blackman-Harris de 1,5 px; Caixa de 1 px é "
                        "o mais nítido, com mais serrilhado)"));
    prop_label(TR("Largura"));
    igDragFloat("##pixfw", &r->filter_width, 0.01f, 0.01f, 10.0f, "%.2f px", ImGuiSliderFlags_AlwaysClamp);
    undo_after_edit(app, N_("Filtro de pixel"));
    prop_label(TR("Transparente"));
    if (igCheckbox("##filmtransp", &r->film_transparent)) undo_push(app, N_("Filme transparente"));
    igSetItemTooltip(TR("O fundo (World) continua iluminando a cena, mas não aparece atrás dela: o render ganha transparência "
                        "(PNG, EXR, TIFF e WebP guardam o alfa; a janela do render mostra um xadrez atrás)"));

    igSeparatorText(TR("Amostragem"));
    bool rx = r->engine == RENDER_ENGINE_X;
    prop_label(rx ? TR("Amostras máx.") : TR("Amostras"));
    igDragInt("##samples", &r->samples, 1.0f, 1, 65536, "%d", 0);
    undo_after_edit(app, N_("Amostras"));
    prop_label(TR("Amostras viewport"));
    igDragInt("##pvsamples", &app->preview_samples, 1.0f, 1, 65536, "%d", 0);
    igSetItemTooltip(TR("Limite do modo de exibição Renderizado"));
    { // many lights: Cycles' Light Tree, on by default
        bool lt = r->light_tree != 0;
        if (igCheckbox(TR("Árvore de luzes"), &lt)) r->light_tree = lt;
        undo_after_edit(app, N_("Árvore de luzes"));
        igSetItemTooltip("%s", TR("Escolhe a luz de cada amostra pelo que ela ilumina naquele ponto (perto, de frente) em vez "
                                  "de só pela potência: cenas com muitas luzes ou malhas emissivas limpam bem mais rápido."));
    }
    bool adaptive = rx || r->adaptive;
    if (!rx) { // Cycles' Noise Threshold: on by default; the Render X has it always (a threshold of 0 turns it off)
        bool on = r->adaptive != 0;
        if (igCheckbox(TR("Amostragem adaptativa"), &on)) r->adaptive = on;
        undo_after_edit(app, N_("Amostragem adaptativa"));
        igSetItemTooltip("%s", TR("Cada pixel para de amostrar quando o ruído dele fica abaixo do limiar: as áreas fáceis "
                                  "terminam antes e o tempo vai para as difíceis (como o Noise Threshold do Cycles)."));
    }
    if (adaptive) {
        prop_label(TR("Amostras mín."));
        igDragInt("##xmin", &r->x_min_samples, 1.0f, 1, 65536, "%d", ImGuiSliderFlags_AlwaysClamp);
        undo_after_edit(app, N_("Amostras mín."));
        igSetItemTooltip(TR("Amostras de todo pixel antes de a amostragem adaptativa poder pará-lo"));
        prop_label(TR("Limiar de ruído"));
        igDragFloat("##xthr", &r->x_threshold, 0.0005f, 0.0f, 1.0f, "%.4f", ImGuiSliderFlags_AlwaysClamp);
        undo_after_edit(app, N_("Limiar de ruído"));
        igSetItemTooltip(TR("Um pixel para quando o ruído fica abaixo disto (Redshift: 0,01). 0 desliga a amostragem adaptativa."));
    }
    if (rx) {
        igSeparatorText(TR("Iluminação global (Render X)"));
        bool cache = r->x_gi_cache != 0;
        if (igCheckbox(TR("Cache de irradiância"), &cache)) r->x_gi_cache = cache;
        undo_after_edit(app, N_("Cache de irradiância"));
        igSetItemTooltip(TR("A partir do 2º salto difuso, a luz indireta vem de um cache calculado num pré-passe (o Irradiance Point Cloud do Redshift). Desligado em cenas com volumes."));
        if (cache) {
            prop_label(TR("Raio do cache"));
            igDragFloat("##xrad", &r->x_cache_radius, 0.1f, 1.0f, 64.0f, "%.1f px", ImGuiSliderFlags_AlwaysClamp);
            undo_after_edit(app, N_("Raio do cache"));
            igSetItemTooltip(TR("Tamanho das células do cache na tela. Menor: mais detalhe na luz indireta, mais ruído."));
            prop_label(TR("Passes do cache"));
            igDragInt("##xpasses", &r->x_cache_passes, 0.2f, 1, 256, "%d", ImGuiSliderFlags_AlwaysClamp);
            undo_after_edit(app, N_("Passes do cache"));
            igSetItemTooltip(TR("Iterações do pré-passe: cada uma soma saltos de luz e suaviza o cache."));
        }
    }

    igSeparatorText(TR("Caminhos de luz (saltos)"));
    struct { const char* label; int* v; } bounces[6] = {
        { N_("Total"), &r->max_bounces },           { N_("Difuso"), &r->diffuse_bounces },
        { N_("Brilhante"), &r->glossy_bounces },     { N_("Transmissão"), &r->transmission_bounces },
        { N_("Volume"), &r->volume_bounces },        { N_("Transparente"), &r->transparent_bounces },
    };
    for (int i = 0; i < 6; i++) {
        igPushID_Int(i);
        prop_label(TR(bounces[i].label));
        ui_slider_int("##b", bounces[i].v, 0, i == 5 ? 64 : 32, "%d");
        undo_after_edit(app, N_("Saltos de luz"));
        igPopID();
    }

    igSeparatorText(TR("Volumes"));
    prop_label(TR("Passo"));
    igDragFloat("##vstep", &r->volume_step, 0.005f, 0.001f, 100.0f, "%.3f m", ImGuiSliderFlags_AlwaysClamp);
    undo_after_edit(app, N_("Passo de volume"));
    igSetItemTooltip(TR("Ray marching de volumes que variam no espaço (texturas na densidade)"));
    prop_label(TR("Passos máx."));
    igDragInt("##vmax", &r->volume_max_steps, 4.0f, 1, 65536, "%d", ImGuiSliderFlags_AlwaysClamp);
    undo_after_edit(app, N_("Passos de volume"));
    }

    ui_motion_blur_panel(app, r);
    igSeparatorText(TR("Gestão de cor"));
    ui_color_management(app, r, false);
    igTextDisabled(TR("Cor e exposição podem ser ajustadas com a imagem pronta."));
}

// --- Material tab: slots, the material and the shaders on its output (like Blender's panel) ---

static bool is_shader_type(int type, bool volume, bool world) {
    if (world ? !node_type_in_world(type) : !node_type_in_material(type)) return false;
    if (volume) return type == NODE_PRINCIPLED_VOLUME || type == NODE_VOLUME_ABSORPTION || type == NODE_VOLUME_SCATTER ||
                       type == NODE_EMISSION || type == NODE_MIX_SHADER || type == NODE_ADD_SHADER;
    const NodeDef* d = node_def(type);
    return d && d->category == NODECAT_SHADER && type != NODE_PRINCIPLED_VOLUME && type != NODE_VOLUME_ABSORPTION &&
           type != NODE_VOLUME_SCATTER;
}

static bool node_feeds_others(const NodeTree* t, int n, int except_link) {
    for (int i = 0; i < t->link_count; i++)
        if (i != except_link && t->links[i].from == n) return true;
    return false;
}

// Shader on the Material Output's Surface (sock 0) or Volume (sock 1): a selector, then its inputs.
// The settings of node n: the image, the ramp or the props, then the unlinked inputs by panel (Properties > Material
// and the Shader Editor's side panel).
void ui_node_settings(App* app, NodeTree* t, int n) {
    const NodeDef* d = node_def(t->nodes[n].type);
    Node* nd = &t->nodes[n];
    igPushID_Int(n);
    if (node_type_uses_image(nd->type) || nd->type == CMP_NODE_IMAGE) {
        prop_label(TR("Imagem"));
        node_image_widget(app, nd, -1.0f);
    }
    if (nd->type == NODE_ATTRIBUTE || nd->type == NODE_COLOR_ATTRIBUTE) {
        prop_label(TR("Nome"));
        node_attr_name_widget(app, nd, -1.0f);
    }
    if (nd->type == CMP_NODE_MASK) {
        prop_label(TR("Máscara"));
        node_mask_widget(app, nd, -1.0f);
    }
    if (nd->type == CMP_NODE_FILE_OUTPUT) {
        prop_label(TR("Caminho"));
        node_file_output_widget(app, nd, -1.0f);
    }
    if (nd->type == CMP_NODE_CRYPTOMATTE) {
        prop_label(TR("Nomes"));
        node_crypto_widget(app, nd, (int)(nd - t->nodes), -1.0f);
    }
    if (nd->type == CMP_NODE_RGB) {
        prop_label(TR("Cor"));
        if (igColorEdit4("##rgb", nd->value, ImGuiColorEditFlags_Float)) {}
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Cor RGB"));
    }
    if (nd->type == NODE_COLOR_RAMP) { // the ramp widget (its interpolation included)
        ImVec2_c p = igGetCursorScreenPos();
        float w = igGetContentRegionAvail().x, row = igGetFrameHeightWithSpacing();
        node_color_ramp_widget(app, nd, p.x, p.y, w, row);
        igSetCursorScreenPos(p);
        igDummy(V2(w, row * 4.0f));
    } else {
        for (int p = 0; p < d->nprops; p++) {
            prop_label(TR(d->props[p].label));
            node_prop_widget(app, nd, p, -1.0f);
        }
    }
    int panel = 0;
    bool open = true;
    for (int i = 0; i < d->nin; i++) {
        const SocketDef* s = &d->in[i];
        if (!node_input_available(nd, i)) continue;
        if (s->panel != panel) {
            panel = s->panel;
            igPushID_Int(500 + panel);
            char header[96]; // the ID stays the same in every language
            snprintf(header, sizeof header, "%s###panel", TR(d->panels[panel - 1]));
            open = igCollapsingHeader_TreeNodeFlags(header, ImGuiTreeNodeFlags_None);
            igPopID();
        }
        if (!open) continue;
        int li = nodetree_input_link(t, n, i);
        if (li >= 0) {
            const NodeLink* k = &t->links[li];
            const NodeDef* fd = node_def(t->nodes[k->from].type);
            igTextDisabled("%s: %s > %s", TR(s->label), TR(fd->label), TR(fd->out[k->from_sock].label));
            if (nd->type < SIM_NODE_FIRST) ui_node_tip_item(nd->type, NODE_TIP_IN, i);
        } else if (s->type == SOCK_SHADER) {
            igTextDisabled(TR("%s: nenhum"), TR(s->label));
        } else if (!(s->flags & SOCKF_HIDE_VALUE)) {
            node_socket_value_widget(app, t, n, i, -1.0f);
        }
    }
    igPopID();
}

static void shader_output_panel(App* app, NodeTree* t, int out, int sock) {
    bool volume = sock == 1, world = t->nodes[out].type == NODE_OUTPUT_WORLD;
    int l = nodetree_input_link(t, out, sock);
    int n = l >= 0 ? t->links[l].from : -1;
    const NodeDef* d = n >= 0 ? node_def(t->nodes[n].type) : NULL;
    prop_label(volume ? TR("Volume") : TR("Superfície"));
    if (igBeginCombo(volume ? "##volsh" : "##surfsh", d ? TR(d->label) : TR("Nenhum"), 0)) {
        if (igSelectable_Bool(TR("Nenhum"), n < 0, 0, V2(0, 0)) && l >= 0) {
            nodetree_unlink_input(t, out, sock);
            undo_push(app, N_("Remover shader"));
        }
        const NodeDef* defs[NODE_TYPE_COUNT];
        int count = node_def_list(defs, NODE_TYPE_COUNT);
        for (int i = 0; i < count; i++) {
            if (!is_shader_type(defs[i]->type, volume, world)) continue;
            if (!igSelectable_Bool(TR(defs[i]->label), d == defs[i], 0, V2(0, 0)) || d == defs[i]) continue;
            // Replace the shader (the old one is removed if nothing else uses it).
            const Node* o = &t->nodes[out];
            int nn = nodetree_add_node(t, defs[i]->type, o->x - defs[i]->width - 60.0f, o->y + (volume ? 200.0f : 0.0f));
            if (nn < 0) break;
            if (n >= 0 && !node_feeds_others(t, n, l)) {
                nodetree_remove_node(t, n);
                if (nn > n) nn--;
                if (out > n) out--;
            }
            nodetree_link(t, nn, 0, out, sock);
            undo_push(app, N_("Trocar shader"));
            igEndCombo();
            return;
        }
        igEndCombo();
    }
    if (n >= 0) ui_node_tip_item(t->nodes[n].type, NODE_TIP_SUMMARY, 0); // what the shader does (the manual)
    if (n < 0) return;
    ui_node_settings(app, t, n);
}

static void draw_material_tab(App* app) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    int at = s->active >= 0 && s->active < s->object_count ? s->objects[s->active].type : -1;
    if (at < 0 || !object_has_material_slots(&s->objects[s->active])) { // the objects with material slots
        igTextDisabled(TR("Selecione um objeto de malha."));
        return;
    }
    Object* o = &s->objects[s->active];
    // Slots
    float list_h = igGetFrameHeightWithSpacing() * (float)(o->slot_count > 3 ? o->slot_count + 1 : 4);
    if (igBeginListBox("##slots", V2(-igGetFrameHeight() - 6.0f * sc, list_h))) {
        for (int k = 0; k < o->slot_count; k++) {
            int m = o->mat_slots[k];
            char label[TL_MAT_NAME_LEN + 16];
            snprintf(label, sizeof label, "      %s##slot%d", m >= 0 && m < s->material_count ? s->materials[m].name : TR("(vazio)"), k);
            if (igSelectable_Bool(label, o->active_slot == k, 0, V2(0, 0))) o->active_slot = k;
            int dropped;
            if (asset_browser_drop_target(app, &dropped)) app_asset_drop_slot(app, dropped, s->active, k); // a material asset
            if (m >= 0 && m < s->material_count) { // color swatch
                float c[3];
                material_viewport_color(&s->materials[m], c);
                const Material* gm = &s->materials[m];
                if (gm->is_gpencil) // as the stroke shows it (sRGB)
                    gpx_color_to_ui(gm->gp.show_stroke || !gm->gp.show_fill ? gm->gp.stroke_rgba : gm->gp.fill_rgba, c);
                ImVec2_c a = igGetItemRectMin();
                float h = igGetItemRectSize().y;
                ImDrawList_AddCircleFilled(igGetWindowDrawList(), V2(a.x + 10 * sc, a.y + h * 0.5f), 5 * sc,
                                           COL32(fminf(c[0], 1) * 255, fminf(c[1], 1) * 255, fminf(c[2], 1) * 255, 255), 16);
            }
        }
        igEndListBox();
    }
    igSameLine(0, 4 * sc);
    igBeginGroup();
    if (igButton("+", V2(igGetFrameHeight(), 0))) app_slot_add(app);
    igSetItemTooltip(TR("Adicionar slot de material"));
    if (igButton("-", V2(igGetFrameHeight(), 0))) app_slot_remove(app);
    igSetItemTooltip(TR("Remover slot de material"));
    // Blender's Material Specials: copy / paste the active material's nodes, the slots to the selected objects
    if (ui_icon_button("##matmenu", ICON_DISCLOSURE_DOWN, false, NULL)) igOpenPopup_Str("##matmenu_pop", 0);
    if (igBeginPopup("##matmenu_pop", 0)) {
        int cur = object_active_material(s, o);
        if (ui_menu_item(ICON_DUPLICATE, TR("Copiar material"), -1, false, cur >= 0)) {
            clipboard_material_copy(&s->materials[cur]);
            app_set_status(app, TR("Material copiado: %s"), s->materials[cur].name);
        }
        if (ui_menu_item(ICON_NONE, TR("Colar material"), -1, false, cur >= 0 && !clipboard_material_empty()) &&
            clipboard_material_paste(s, &s->materials[cur])) {
            imagelib_sync(s);
            undo_push(app, N_("Colar material"));
        }
        if (ui_menu_item(ICON_NONE, TR("Copiar material para selecionados"), -1, false, o->slot_count > 0)) {
            int n = 0;
            for (int i = 0; i < s->object_count; i++) {
                Object* d = &s->objects[i];
                if (i == s->active || !d->selected || d->type != OBJ_MESH) continue;
                memcpy(d->mat_slots, o->mat_slots, sizeof d->mat_slots);
                d->slot_count = o->slot_count;
                d->active_slot = o->active_slot;
                n++;
            }
            if (n) undo_push(app, N_("Copiar material para selecionados"));
            app_set_status(app, TR("Materiais copiados para %d objeto(s)"), n);
        }
        igSeparator();
        if (ui_menu_item(ICON_MATERIAL, TR("Biblioteca de materiais..."), -1, false, o->type != OBJ_GPENCIL))
            ui_matlib_open(app, MATLIB_APPLY);
        if (igBeginMenu(TR("Adicionar predefinição"), o->type != OBJ_GPENCIL)) {
            ui_material_presets_menu(app);
            igEndMenu();
        }
        if (ui_menu_item(ICON_AS_BROWSER, TR("Marcar como asset"), -1, false, cur >= 0)) app_assets_mark_material(app, cur);
        igEndPopup();
    }
    igSetItemTooltip(TR("Copiar e colar material"));
    igEndGroup();
    // Edit Mode (Blender's row under the slots): the selected faces get the active slot; its faces selected / deselected
    if (app->mode == MODE_EDIT && o->type == OBJ_MESH && app_edit_mesh(app)) {
        float bw = (igGetContentRegionAvail().x - 8 * sc) / 3.0f;
        if (ui_button(TR("Atribuir"), ICON_NONE, bw)) app_material_slot_faces(app, MATSLOT_ASSIGN);
        igSetItemTooltip(TR("As faces selecionadas usam o material deste slot"));
        igSameLine(0, 4 * sc);
        if (ui_button(TR("Selecionar"), ICON_NONE, bw)) app_material_slot_faces(app, MATSLOT_SELECT);
        igSetItemTooltip(TR("Selecionar as faces que usam este slot"));
        igSameLine(0, 4 * sc);
        if (ui_button(TR("Desmarcar"), ICON_NONE, bw)) app_material_slot_faces(app, MATSLOT_DESELECT);
        igSetItemTooltip(TR("Desmarcar as faces que usam este slot"));
    }

    // Material of the active slot: browse, rename, new / duplicate, unlink.
    int mat = object_active_material(s, o);
    igSetNextItemWidth(igGetFrameHeight() * 1.6f);
    if (igBeginCombo("##browse", "", ImGuiComboFlags_NoPreview)) {
        for (int i = 0; i < s->material_count; i++) // Grease Pencil objects take Grease Pencil materials, the others not
            if (s->materials[i].is_gpencil == (o->type == OBJ_GPENCIL) &&
                igSelectable_Bool(s->materials[i].name, i == mat, 0, V2(0, 0)))
                app_material_assign(app, i);
        igEndCombo();
    }
    igSetItemTooltip(TR("Escolher um material existente"));
    igSameLine(0, 4 * sc);
    if (mat >= 0) {
        igSetNextItemWidth(igGetContentRegionAvail().x - 130 * sc);
        igInputText("##mname", s->materials[mat].name, sizeof s->materials[mat].name, 0, NULL, NULL);
        undo_after_edit(app, N_("Renomear material"));
        igSameLine(0, 4 * sc);
        if (igButton(TR("Duplicar"), V2(0, 0))) app_material_new(app);
        igSameLine(0, 4 * sc);
        if (igButton("X", V2(0, 0))) {
            o->mat_slots[o->active_slot] = -1;
            undo_push(app, N_("Desvincular material"));
        }
        igSetItemTooltip(TR("Desvincular o material do slot"));
    } else {
        bool gp = o->type == OBJ_GPENCIL;
        if (igButton(TR("Novo"), V2(gp ? -1.0f : igGetContentRegionAvail().x * 0.5f, 0))) app_material_new(app);
        if (gp) return;
        igSameLine(0, 4 * sc);
        if (igButton(TR("Biblioteca..."), V2(-1, 0))) ui_matlib_open(app, MATLIB_APPLY);
        igSetItemTooltip(TR("Materiais prontos com miniaturas e busca (metal, vidro, pele, toon...)"));
        return;
    }
    mat = object_active_material(s, o);
    if (mat < 0) return;
    if (s->materials[mat].is_gpencil) { // stroke and fill: the node tree is not used for Grease Pencil
        ui_gpencil_material_panel(app, mat);
        return;
    }
    NodeTree* t = s->materials[mat].tree;
    int out = nodetree_output_node(t);
    if (out < 0) {
        igTextDisabled(TR("O material não tem um node Saída do material."));
        if (igButton(TR("Adicionar saída"), V2(-1, 0))) {
            nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 300.0f, 0.0f);
            undo_push(app, N_("Adicionar saída"));
        }
        return;
    }
    if (material_parent(s, mat) >= 0) { // an instance: its parameters only (the nodes come from its parent)
        ui_matparams_panel(app, mat);
        igSpacing();
        if (app->workspace != WS_SHADING && igButton(TR("Abrir Shading"), V2(-1, 0))) app_set_workspace(app, WS_SHADING);
        return;
    }
    igSeparatorText(TR("Superfície"));
    ui_matlayers_panel(app, t, out); // the Surface as layers (one layer: the shader and its settings, as before)
    out = nodetree_output_node(t);
    if (out < 0) return;
    igSeparatorText(TR("Volume"));
    shader_output_panel(app, t, out, 1);
    ui_matparams_panel(app, mat); // the parameters and "Create instance"
    igSpacing();
    igTextDisabled(TR("Ligações e texturas: área de trabalho Shading."));
    if (app->workspace != WS_SHADING && igButton(TR("Abrir Shading"), V2(-1, 0))) app_set_workspace(app, WS_SHADING);
    ui_material_mtlx_row(app); // P6, I35
}

static void draw_scene_tab(App* app) {
    ui_scenes_scene_tab(app); // the file's scenes and the embedded ones (ui_scenes.c)
    SceneStats st = scene_stats(&app->scene);
    igSeparatorText(TR("Estatísticas"));
    igText(TR("Objetos:     %d / %d"), st.selected, st.objects);
    igText(TR("Vértices:    %u"), st.verts);
    igText(TR("Arestas:     %u"), st.edges);
    igText(TR("Faces:       %u"), st.faces);
    igText(TR("Triângulos:  %u"), st.tris);
    igSeparatorText(TR("Viewport"));
    igCheckbox(TR("Mostrar grade"), &app->view.show_grid);
    prop_label(TR("Fundo"));
    igColorEdit3("##bg", app->vk.clear_color, 0);
    prop_label(TR("Campo de visão"));
    float fov = TL_RAD2DEG(app->view.fov);
    if (ui_slider_float("##fov", &fov, 10.0f, 120.0f, "%.0f°")) app->view.fov = TL_DEG2RAD(fov);
    igSeparatorText(TR("Unidades"));
    igTextUnformatted(TR("Sistema métrico, 1 unidade = 1 m"), NULL);
}

// World tab (Blender's World properties): the scene's World tree as panels (its Surface and Volume shaders with their
// inputs), Cycles' sampling of it as a light, and its Viewport Display color. An old file's constant world becomes
// the default tree (Background with its color) the first time the tab shows it.
static void draw_world_tab(App* app) {
    Scene* s = &app->scene;
    World* w = &s->world;
    if (!world_ensure_tree(w, &s->render)) {
        igTextDisabled(TR("Memória insuficiente."));
        return;
    }
    ui_icon(ICON_WORLD, g_theme.icon_world);
    igSameLine(0, 6 * app->ui_scale);
    igSetNextItemWidth(-1);
    igInputText("##wname", w->name, sizeof w->name, 0, NULL, NULL);
    undo_after_edit(app, N_("Renomear mundo"));
    NodeTree* t = w->tree;
    int out = nodetree_world_output(t);
    if (out < 0) {
        igTextDisabled(TR("O mundo não tem um node Saída do mundo."));
        if (igButton(TR("Adicionar saída"), V2(-1, 0))) {
            nodetree_add_node(t, NODE_OUTPUT_WORLD, 300.0f, 0.0f);
            undo_push(app, N_("Adicionar saída"));
        }
        return;
    }
    igSeparatorText(TR("Superfície"));
    shader_output_panel(app, t, out, 0);
    out = nodetree_world_output(t); // the panel may have removed a node before it
    if (out < 0) return;
    igSeparatorText(TR("Volume"));
    shader_output_panel(app, t, out, 1);
    if (ui_button(TR("Editar no Editor de shader"), ICON_EDITOR_NODE, 0)) app->shader_world_request = true;
    igSetItemTooltip(TR("Mostra a árvore do mundo nos Editores de shader"));
    void ui_sky_world_panels(App* app); // ui_sky.c: presets of the sky, the sun object, the rain
    ui_sky_world_panels(app);

    igSeparatorText(TR("Configurações"));
    static const char* const sampling[] = { N_("Automática"), N_("Manual"), N_("Nenhuma") };
    prop_label(TR("Amostragem"));
    if (igBeginCombo("##wsamp", TR(sampling[w->sampling >= 0 && w->sampling < 3 ? w->sampling : 0]), 0)) {
        for (int i = 0; i < 3; i++)
            if (igSelectable_Bool(TR(sampling[i]), w->sampling == i, 0, V2(0, 0))) {
                w->sampling = i;
                undo_push(app, N_("Amostragem do mundo"));
            }
        igEndCombo();
    }
    igSetItemTooltip(TR("Amostrar o mundo como uma luz (mapa de importância): menos ruído em HDRIs e céus"));
    if (w->sampling == WORLD_SAMPLING_MANUAL) {
        prop_label(TR("Resolução do mapa"));
        if (w->map_resolution <= 0) w->map_resolution = WORLD_MAP_DEFAULT;
        ui_next_hard_range(16, WORLD_MAP_MAX);
        igDragInt("##wmap", &w->map_resolution, 8.0f, 16, 4096, "%d", ImGuiSliderFlags_AlwaysClamp);
        undo_after_edit(app, N_("Resolução do mapa"));
    }

    ui_world_fog_panel(app); // volumetric fog (ui_volumetrics.c)

    igSeparatorText(TR("Exibição na viewport"));
    prop_label(TR("Cor"));
    igColorEdit3("##wvcolor", s->render.world_color, 0);
    undo_after_edit(app, N_("Cor de exibição do mundo"));
    igSetItemTooltip(TR("Fundo da vista Sólido com o fundo Mundo"));
}

// Properties tabs: a vertical column of icons on the left, like Blender's (scene-wide ones on top, then the active
// object's), each Properties area remembering its own.
typedef enum PropTab {
    PT_RENDER = 0, PT_SCENE, PT_OBJECT, PT_MODIFIERS, PT_DATA, PT_BONE, PT_BONE_CONSTRAINTS, PT_MATERIAL,
    PT_OBJECT_CONSTRAINTS, // shown after Modifiers (PROP_TAB_ORDER), as in Blender
    PT_OUTPUT,             // shown after Render
    PT_PARTICLES, PT_PHYSICS, // shown after Modifiers
    PT_WORLD,              // shown after Scene
    PT_BONE_SIM,           // Bone Simulation (ui_bonesim.c), shown after Bone Constraints
    PT_VIEW_LAYER,         // View Layer (ui_scenes.c), shown after Output, as in Blender
    PT_COUNT
} PropTab;
static const int PROP_TAB_ORDER[PT_COUNT] = { PT_RENDER, PT_OUTPUT, PT_VIEW_LAYER, PT_SCENE, PT_WORLD, PT_OBJECT,           PT_MODIFIERS, PT_PARTICLES,
                                             PT_PHYSICS, PT_OBJECT_CONSTRAINTS, PT_DATA, PT_BONE, PT_BONE_CONSTRAINTS, PT_BONE_SIM,
                                             PT_MATERIAL };

static int s_prop_area[16], s_prop_tab[16], s_prop_count, s_prop_default = PT_OBJECT;

static int* prop_tab_of_area(int area) {
    for (int i = 0; i < s_prop_count; i++)
        if (s_prop_area[i] == area) return &s_prop_tab[i];
    int i = s_prop_count < 16 ? s_prop_count++ : 15;
    s_prop_area[i] = area;
    s_prop_tab[i] = s_prop_default;
    return &s_prop_tab[i];
}

bool ui_properties_show_tab(const char* code) {
    static const struct { const char* code; int tab; } tabs[] = {
        { "object", PT_OBJECT }, { "data", PT_DATA }, { "bone", PT_BONE }, { "bone_constraints", PT_BONE_CONSTRAINTS },
        { "material", PT_MATERIAL }, { "scene", PT_SCENE }, { "view_layer", PT_VIEW_LAYER },
        { "render", PT_RENDER }, { "modifiers", PT_MODIFIERS }, { "output", PT_OUTPUT } };
    for (int t = 0; t < (int)(sizeof tabs / sizeof tabs[0]); t++) {
        if (strcmp(tabs[t].code, code) != 0) continue;
        for (int i = 0; i < s_prop_count; i++) s_prop_tab[i] = tabs[t].tab;
        s_prop_default = tabs[t].tab; // an editor opened after this starts there
        return true;
    }
    return false;
}

static bool prop_tab_available(const App* app, int tab) {
    const Scene* s = &app->scene;
    const Object* o = s->active >= 0 && s->active < s->object_count ? &s->objects[s->active] : NULL;
    switch (tab) {
    case PT_OBJECT: case PT_DATA: case PT_OBJECT_CONSTRAINTS: return o != NULL;
    case PT_MODIFIERS: case PT_PARTICLES: return o && o->type == OBJ_MESH;
    case PT_PHYSICS: return o != NULL;
    case PT_MATERIAL: return o && object_has_material_slots(o);
    case PT_BONE: case PT_BONE_CONSTRAINTS: case PT_BONE_SIM: return o && o->type == OBJ_ARMATURE;
    default: return true;
    }
}

static IconId prop_data_icon(const App* app) {
    const Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count) return ICON_MESH;
    switch (s->objects[s->active].type) {
    case OBJ_CAMERA: return ICON_CAMERA;
    case OBJ_LIGHT: return ICON_LIGHT;
    case OBJ_ARMATURE: return ICON_ARMATURE;
    case OBJ_EMPTY: return ICON_EMPTY;
    case OBJ_CURVE: return ICON_CURVE;
    case OBJ_HAIR: return ICON_HAIR;
    case OBJ_GPENCIL: return ICON_BRUSH;
    default: return ICON_MESH;
    }
}

// One tab button: the icon in its Blender color, the active tab joined to the content.
static bool prop_tab_button(App* app, int tab, IconId icon, ImU32 color, const char* tip, bool on, float size) {
    igPushID_Int(tab);
    ImVec2_c p = igGetCursorScreenPos();
    bool pressed = igInvisibleButton("##tab", V2(size, size), 0);
    bool hovered = igIsItemHovered(0);
    ImDrawList* dl = igGetWindowDrawList();
    float r = 4.0f * app->ui_scale;
    if (on) ImDrawList_AddRectFilled(dl, p, V2(p.x + size + r, p.y + size), g_theme.region_bg, r, ImDrawFlags_RoundCornersLeft);
    else if (hovered) ImDrawList_AddRectFilled(dl, p, V2(p.x + size, p.y + size), theme_with_alpha(g_theme.text, 0.08f), r, 0);
    icon_draw_centered(dl, icon, p.x, p.y, p.x + size, p.y + size, icon_size(), on || hovered ? color : theme_with_alpha(color, 0.8f));
    ui_tooltip(tip, -1);
    igPopID();
    return pressed;
}

// The body of a Properties tab by its code, for the Attribute Editor of the Maya profile (ui_attr_editor.c, MI13).
void ui_properties_body(App* app, const char* code) {
    if (strcmp(code, "object") == 0) draw_object_tab(app);
    else if (strcmp(code, "data") == 0) draw_data_tab(app);
    else if (strcmp(code, "material") == 0) draw_material_tab(app);
}

void ui_draw_properties(App* app, float x, float y, float w, float h) {
    if (ui_area_begin("Propriedades", "properties", x, y, w, h, AREA_WINDOW | ImGuiWindowFlags_NoScrollbar)) {
        ui_area_header(app, TR("Propriedades"));
        if (app->attr_editor && ui_attr_editor_draw(app, ui_current_area())) { // MI13: the profile's Attribute Editor
            ui_area_end();
            return;
        }
        float sc = app->ui_scale, bs = 28.0f * sc, col_w = bs + 6.0f * sc;
        int* tab = prop_tab_of_area(ui_current_area());
        if (!prop_tab_available(app, *tab)) *tab = prop_tab_available(app, PT_OBJECT) ? PT_OBJECT : PT_SCENE;
        static const char* names[PT_COUNT] = { N_("Render"), N_("Cena"),  N_("Objeto"),          N_("Modificadores"),
                                               N_("Dados"),  N_("Osso"), N_("Restrições de osso"), N_("Material"),
                                               N_("Restrições de objeto"), N_("Saída"), N_("Partículas"), N_("Física"),
                                               N_("Mundo"), N_("Simulação do osso"), N_("Camada de visualização") };
        const IconId icons[PT_COUNT] = { ICON_RENDER, ICON_SCENE, ICON_OBJECT,     ICON_MODIFIER, prop_data_icon(app),
                                         ICON_BONE,   ICON_CONSTRAINT, ICON_MATERIAL, ICON_CONSTRAINT, ICON_OUTPUT,
                                         ICON_PARTICLES, ICON_PHYSICS, ICON_WORLD, ICON_BONE_SIM, ICON_RENDER_LAYERS };
        const ImU32 colors[PT_COUNT] = { g_theme.icon_render,   g_theme.icon_render, g_theme.icon_object, g_theme.icon_modifier,
                                         g_theme.icon_data,     g_theme.icon_data,   g_theme.icon_modifier, g_theme.icon_world,
                                         g_theme.icon_modifier, g_theme.icon_render,   g_theme.icon_modifier, g_theme.icon_world,
                                         g_theme.icon_world, g_theme.icon_data, g_theme.icon_render };
        ImVec2_c avail = igGetContentRegionAvail();
        igPushStyleColor_U32(ImGuiCol_ChildBg, g_theme.tabs_bg);
        igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(3.0f * sc, 4.0f * sc));
        igPushStyleVar_Vec2(ImGuiStyleVar_ItemSpacing, V2(0.0f, 2.0f * sc));
        igBeginChild_Str("##ptabs", V2(col_w, avail.y), ImGuiChildFlags_AlwaysUseWindowPadding,
                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        for (int ti = 0; ti < PT_COUNT; ti++) {
            int t = PROP_TAB_ORDER[ti];
            if (!prop_tab_available(app, t)) continue;
            if (t == PT_OBJECT) igDummy(V2(bs, 6.0f * sc)); // a gap between the scene's tabs and the object's
            if (prop_tab_button(app, t, icons[t], colors[t], TR(names[t]), *tab == t, bs)) *tab = t;
        }
        igEndChild();
        igPopStyleVar(2);
        igPopStyleColor(1);
        // Ctrl+Tab / Ctrl+Shift+Tab over the editor: the next or previous tab it shows (Blender's Cycle Space Context).
        bool props_keys = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows) ||
                          (app->inject_action >= 0 && app->inject_editor == ED_PROPERTIES);
        if (props_keys && !igGetIO_Nil()->WantTextInput) {
            int dir = input_action(app, KM_PROPS_TAB_NEXT) ? 1 : (input_action(app, KM_PROPS_TAB_PREV) ? -1 : 0);
            int at = 0;
            for (int ti = 0; ti < PT_COUNT; ti++)
                if (PROP_TAB_ORDER[ti] == *tab) at = ti;
            for (int step = 1; dir && step < PT_COUNT; step++) {
                int t = PROP_TAB_ORDER[(at + dir * step + PT_COUNT * 2) % PT_COUNT];
                if (prop_tab_available(app, t)) {
                    *tab = t;
                    break;
                }
            }
        }
        igSameLine(0.0f, 0.0f);
        igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(8.0f * sc, 6.0f * sc));
        igBeginChild_Str("##pcontent", V2(0.0f, avail.y), ImGuiChildFlags_AlwaysUseWindowPadding, 0);
        // Breadcrumb, as in Blender: the tab's icon and what it shows.
        const Scene* s = &app->scene;
        const char* what = *tab == PT_WORLD ? s->world.name
                           : *tab <= PT_SCENE || *tab == PT_OUTPUT || *tab == PT_VIEW_LAYER || s->active < 0 || s->active >= s->object_count
                               ? scene_set_active_name(s)
                               : s->objects[s->active].name;
        ui_icon(icons[*tab], colors[*tab]);
        igSameLine(0.0f, 6.0f * sc);
        igText("%s  >  %s", what, TR(names[*tab]));
        if (app->attr_editor) ui_attr_editor_back_button(app, ui_current_area()); // MI13: back to the Attribute Editor
        igSpacing();
        switch (*tab) {
        case PT_RENDER: draw_render_tab(app); break;
        case PT_SCENE: draw_scene_tab(app); break;
        case PT_OBJECT: draw_object_tab(app); break;
        case PT_MODIFIERS: draw_modifiers_tab(app); break;
        case PT_DATA: draw_data_tab(app); break;
        case PT_BONE: draw_bone_tab(app); break;
        case PT_BONE_CONSTRAINTS: ui_bone_constraints_tab(app); break;
        case PT_BONE_SIM: ui_bone_sim_tab(app); break;
        case PT_OBJECT_CONSTRAINTS: ui_object_constraints_tab(app); break;
        case PT_MATERIAL: draw_material_tab(app); break;
        case PT_OUTPUT: ui_output_tab(app); break;
        case PT_PARTICLES: ui_particles_tab(app); break;
        case PT_PHYSICS: ui_physics_tab(app); break;
        case PT_WORLD: draw_world_tab(app); break;
        case PT_VIEW_LAYER: ui_view_layer_tab(app); break;
        default: break;
        }
        igEndChild();
        igPopStyleVar(1);
    }
    ui_area_end();
}

// ---------------------------------------------------------------------------
// Status bar
// ---------------------------------------------------------------------------

// Blender's status bar hints: what the mouse buttons and the main keys do in the editor under the mouse (and in its
// mode, with the modifier keys held now), or in the operation running (G/R/S, walk, an area corner). Keys come from
// the keymap, so they follow the user's bindings; they change as the mouse moves from one editor to another.
// HK_MODKEY: a shortcut of the held modifiers (its action and slot), with its name already translated in `text`.
enum { HK_LMB, HK_MMB, HK_RMB, HK_ACTION, HK_KEY, HK_MODKEY };
typedef struct StatusHint {
    int kind;
    int action;        // HK_ACTION, HK_MODKEY
    const char* key;   // HK_KEY: a literal key ("Shift", "Ctrl"), not translated
    const char* label; // msgid
    int slot;          // HK_MODKEY: the keymap slot with the chord
    char text[72];     // HK_MODKEY: the action's name (translated, without the "Editor: " prefix)
} StatusHint;

#define HINT_MAX 48
typedef struct HintList {
    StatusHint h[HINT_MAX];
    int n;
} HintList;

static void hint(HintList* l, int kind, int action, const char* key, const char* label) {
    if (l->n < HINT_MAX) l->h[l->n++] = (StatusHint){ kind, action, key, label, 0, "" };
}
#define H_LMB(l, t) hint(l, HK_LMB, -1, NULL, t)
#define H_MMB(l, t) hint(l, HK_MMB, -1, NULL, t)
#define H_RMB(l, t) hint(l, HK_RMB, -1, NULL, t)
#define H_ACT(l, a, t) hint(l, HK_ACTION, a, NULL, t)
#define H_KEY(l, k, t) hint(l, HK_KEY, -1, k, t)

// Vertex Paint (vpaint.h): the tools and the header's tool settings (Blender's: tool, blend, color, radius, strength,
// Front Faces Only, Face Selection Masking, Accumulate, Set Color)
static const char* const VPAINT_TOOLS[VP_TOOL_COUNT] = { N_("Desenhar"), N_("Desfocar"), N_("Média"), N_("Borrar") };

static void vpaint_header(App* app, float sc) {
    static const char* blends[VPB_COUNT] = { N_("Misturar"), N_("Adicionar"), N_("Subtrair"), N_("Multiplicar"),
                                             N_("Clarear"), N_("Escurecer"), N_("Apagar alfa"), N_("Adicionar alfa") };
    VPaintBrush* br = &app->vbrush;
    igSameLine(0.0f, 10.0f * sc);
    igSetNextItemWidth(90.0f * sc);
    if (igBeginCombo("##vptool", TR(VPAINT_TOOLS[br->tool]), 0)) {
        for (int i = 0; i < VP_TOOL_COUNT; i++)
            if (igSelectable_Bool(TR(VPAINT_TOOLS[i]), br->tool == i, 0, V2(0, 0))) br->tool = i;
        igEndCombo();
    }
    ui_tooltip(TR("Ferramenta do pincel"), -1);
    if (br->tool == VP_TOOL_DRAW) {
        igSameLine(0.0f, 6.0f * sc);
        igSetNextItemWidth(96.0f * sc);
        if (igBeginCombo("##vpblend", TR(blends[br->blend]), 0)) {
            for (int i = 0; i < VPB_COUNT; i++)
                if (igSelectable_Bool(TR(blends[i]), br->blend == i, 0, V2(0, 0))) br->blend = i;
            igEndCombo();
        }
        ui_tooltip(TR("Modo de mistura do pincel"), -1);
        igSameLine(0.0f, 6.0f * sc);
        igColorEdit3("##vpcolor", br->color, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
        ui_tooltip(TR("Cor do pincel (Ctrl+clique direito ou S amostra da superfície)"), -1);
        igSameLine(0.0f, 2.0f * sc);
        igColorEdit3("##vpcolor2", br->secondary, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
        ui_tooltip(TR("Segunda cor"), -1);
        igSameLine(0.0f, 2.0f * sc);
        if (igSmallButton("<>##vpswap")) {
            float t[3];
            memcpy(t, br->color, sizeof t);
            memcpy(br->color, br->secondary, sizeof t);
            memcpy(br->secondary, t, sizeof t);
        }
        ui_tooltip(TR("Trocar as cores"), -1);
    }
    igSameLine(0.0f, 6.0f * sc);
    igSetNextItemWidth(90.0f * sc);
    igDragFloat("##vpradius", &br->radius, 0.5f, 1.0f, 500.0f, TR("Raio %.0f px"), ImGuiSliderFlags_AlwaysClamp);
    ui_tooltip(TR("Raio do pincel"), KM_BRUSH_RADIUS);
    igSameLine(0.0f, 6.0f * sc);
    igSetNextItemWidth(90.0f * sc);
    ui_slider_float("##vpstrength", &br->strength, 0.0f, 1.0f, TR("Força %.3f"));
    ui_tooltip(TR("Força do pincel"), KM_BRUSH_STRENGTH);
    igSameLine(0.0f, 8.0f * sc);
    igCheckbox(TR("Só frente"), &br->front_faces);
    ui_tooltip(TR("Pinta só o que está virado para a vista"), -1);
    igSameLine(0.0f, 6.0f * sc);
    igCheckbox(TR("Máscara de faces"), &br->face_mask);
    ui_tooltip(TR("Pinta só as faces selecionadas no Modo Edição"), -1);
    igSameLine(0.0f, 8.0f * sc);
    if (igSmallButton(TR("Preencher"))) app_vpaint_fill(app);
    ui_tooltip(TR("Definir cor dos vértices: a cor do pincel em toda a malha"), KM_VPAINT_SET_COLOR);
}

// The modeling tools' hints (revisão da modelagem): what the mouse buttons, the wheel and the keys do in the step the
// running modal or the active Edit Mode tool is at. False: nothing modeling-specific now.
static bool mesh_tool_hints(App* app, HintList* l) {
    HsState* h = app->hs;
    if (h && h->modal != HSM_NONE) {
        switch (h->modal) {
        case HSM_KNIFE:
            H_LMB(l, h->kcount ? N_("Próximo ponto do corte") : N_("Primeiro ponto do corte"));
            H_RMB(l, N_("Cancelar"));
            H_KEY(l, "Enter", N_("Cortar"));
            H_KEY(l, "Z", N_("Através"));
            H_KEY(l, "C", N_("Travar ângulo"));
            H_KEY(l, "Ctrl", N_("Meio da aresta"));
            return true;
        case HSM_LOOPCUT:
            H_LMB(l, N_("Cortar aqui e deslizar"));
            H_RMB(l, N_("Cancelar"));
            H_MMB(l, N_("Roda: número de cortes"));
            return true;
        case HSM_LOOPSLIDE:
            H_LMB(l, N_("Confirmar a posição"));
            H_RMB(l, N_("Cortar no meio"));
            return true;
        default: break;
        }
        H_LMB(l, h->release_confirm ? N_("Soltar: confirmar") : N_("Confirmar"));
        H_RMB(l, N_("Cancelar"));
        H_KEY(l, "0-9", N_("Digitar o valor"));
        if (h->modal == HSM_BEVEL) {
            H_MMB(l, N_("Roda: segmentos"));
            H_KEY(l, "P", N_("Perfil"));
            H_KEY(l, "V", N_("Vértices"));
            H_KEY(l, "C", N_("Limitar sobreposição"));
        } else if (h->modal == HSM_INSET) {
            H_KEY(l, "Ctrl", N_("Profundidade"));
            H_KEY(l, "I", N_("Individual"));
            H_KEY(l, "B", N_("Borda"));
            H_KEY(l, "O", N_("Para fora"));
        } else if (h->modal == HSM_EDGE_SLIDE) {
            H_KEY(l, "E", N_("Uniforme"));
            H_KEY(l, "F", N_("Inverter"));
        } else if (h->modal == HSM_SPIN) {
            H_KEY(l, "Ctrl", N_("De 5 em 5°"));
        } else if (h->modal == HSM_SHRINK) {
            H_KEY(l, "Alt", N_("Espessura não uniforme"));
        } else {
            H_KEY(l, "Ctrl", N_("Passos redondos"));
        }
        H_KEY(l, "Shift", N_("Preciso"));
        return true;
    }
    if (!app_mesh_tool_active(app)) return false;
    ImGuiIO* io = igGetIO_Nil();
    if (io->KeyShift || io->KeyCtrl || io->KeyAlt) {
        if (app->mesh_tool != MTOOL_POLYBUILD) return false; // the selection's modifier hints (Shift extends...)
        H_LMB(l, io->KeyCtrl ? N_("Criar face / vértice") : io->KeyShift ? N_("Apagar o elemento") : N_("Selecionar"));
        return true;
    }
    const MeshToolInfo* ti = mesh_tool_info(app->mesh_tool);
    switch (ti ? ti->gizmo : MTG_NONE) {
    case MTG_EXTRUDE: H_LMB(l, N_("Arrastar um +: extrudar; fora dele: selecionar")); break;
    case MTG_HANDLE_NORMAL:
    case MTG_HANDLE_FREE: H_LMB(l, N_("Arrastar a alça: aplicar; fora dela: selecionar")); break;
    case MTG_SPIN: H_LMB(l, N_("Arrastar um + do disco: girar; fora dele: selecionar")); break;
    case MTG_SHEAR: H_LMB(l, N_("Arrastar uma barra: cisalhar; fora: selecionar")); break;
    case MTG_EDGERING: H_LMB(l, N_("Clicar: cortar o anel mostrado; arrastar: deslizar")); break;
    case MTG_ELEMENT: H_LMB(l, N_("Arrastar vértice: mover; aresta: extrudar")); break;
    default:
        H_LMB(l, app->mesh_tool == MTOOL_KNIFE ? N_("Clicar: começar o corte")
                 : app->mesh_tool == MTOOL_BISECT ? N_("Arrastar: a linha do corte")
                 : app->mesh_tool == MTOOL_EXTRUDE_CURSOR ? N_("Clicar: extrudar até aqui")
                 : N_("Arrastar para a direita: aplicar"));
        break;
    }
    H_MMB(l, N_("Orbitar"));
    H_RMB(l, N_("Menu de contexto"));
    H_ACT(l, KM_MESH_PIE, N_("Menu de modelagem"));
    H_ACT(l, KM_MESH_REDO_PANEL, N_("Ajustar última operação"));
    return true;
}

static void view3d_hints(App* app, HintList* l) {
    ImGuiIO* io = igGetIO_Nil();
    if (app->mode == MODE_EDIT_GPENCIL) {
        H_LMB(l, io->KeyShift ? N_("Somar à seleção") : N_("Selecionar"));
        H_MMB(l, N_("Orbitar"));
        H_RMB(l, N_("Menu de contexto"));
        H_ACT(l, KM_SELECT_ALL, N_("Selecionar tudo"));
        H_ACT(l, KM_DESELECT_ALL, N_("Desmarcar tudo"));
        H_ACT(l, KM_SELECT_BOX, N_("Caixa"));
        H_ACT(l, KM_GRAB, N_("Mover"));
        H_ACT(l, KM_ROTATE, N_("Rotacionar"));
        H_ACT(l, KM_SCALE, N_("Escalar"));
        H_ACT(l, KM_MODE_POSE_TOGGLE, N_("Modo Desenho"));
        H_ACT(l, KM_TOGGLE_EDIT, N_("Sair do modo"));
        return;
    }
    if (app->mode == MODE_PAINT_GPENCIL) {
        H_LMB(l, io->KeyCtrl ? N_("Apagar") : N_("Desenhar"));
        H_MMB(l, N_("Orbitar"));
        H_RMB(l, N_("Menu de contexto"));
        H_ACT(l, KM_GP_RADIUS, N_("Raio"));
        H_ACT(l, KM_GP_STRENGTH, N_("Força"));
        H_ACT(l, KM_GP_ERASE, N_("Apagar"));
        H_ACT(l, KM_GP_MATERIAL_MENU, N_("Cor"));
        H_ACT(l, KM_GP_KEY_MENU, N_("Chaves"));
        H_ACT(l, KM_GP_BLANK_FRAME, N_("Inserir chave em branco"));
        H_ACT(l, KM_MODE_POSE_TOGGLE, N_("Sair do modo"));
        return;
    }
    if (app->mode == MODE_VERTEX_PAINT) {
        if (io->KeyCtrl) {
            H_RMB(l, N_("Amostrar cor"));
        } else {
            H_LMB(l, N_("Pintar"));
            H_MMB(l, N_("Orbitar"));
            H_RMB(l, N_("Menu de contexto"));
        }
        H_ACT(l, KM_BRUSH_RADIUS, N_("Raio"));
        H_ACT(l, KM_BRUSH_STRENGTH, N_("Força"));
        H_ACT(l, KM_VPAINT_SET_COLOR, N_("Preencher"));
        H_ACT(l, KM_MODE_POSE_TOGGLE, N_("Modo Objeto"));
        return;
    }
    if (app->mode == MODE_SCULPT_CURVES) {
        H_LMB(l, io->KeyCtrl ? N_("Pentear invertido") : N_("Pincel"));
        H_MMB(l, N_("Orbitar"));
        H_ACT(l, KM_BRUSH_RADIUS, N_("Raio"));
        H_ACT(l, KM_BRUSH_STRENGTH, N_("Força"));
        H_ACT(l, KM_TOGGLE_EDIT, N_("Modo Objeto"));
        return;
    }
    if (app->mode == MODE_WEIGHT_PAINT) {
        if (io->KeyCtrl) {
            H_LMB(l, N_("Selecionar osso (grupo)"));
            H_RMB(l, N_("Amostrar peso"));
        } else {
            H_LMB(l, N_("Pintar"));
            H_MMB(l, N_("Orbitar"));
            H_RMB(l, N_("Menu de contexto"));
        }
        H_ACT(l, KM_BRUSH_RADIUS, N_("Raio"));
        H_ACT(l, KM_BRUSH_STRENGTH, N_("Força"));
        H_ACT(l, KM_MODE_POSE_TOGGLE, N_("Modo Objeto"));
        return;
    }
    if (app->mode == MODE_EDIT && mesh_tool_hints(app, l)) return;
    if (app->mode == MODE_SCULPT) {
        if (io->KeyCtrl) H_LMB(l, N_("Esculpir invertido"));
        else if (io->KeyShift) H_LMB(l, N_("Suavizar"));
        else H_LMB(l, N_("Esculpir"));
        H_MMB(l, N_("Orbitar"));
        H_RMB(l, N_("Menu de contexto"));
        H_ACT(l, KM_SCULPT_RADIUS, N_("Raio"));
        H_ACT(l, KM_SCULPT_STRENGTH, N_("Força"));
        H_ACT(l, KM_SCULPT_MASK_MENU, N_("Máscara"));
        H_ACT(l, KM_SCULPT_FSET_MENU, N_("Face sets"));
        H_ACT(l, KM_SCULPT_REMESH, N_("Remesh"));
        H_ACT(l, KM_SCULPT_DYNTOPO, N_("Topologia dinâmica"));
        H_ACT(l, KM_MODE_POSE_TOGGLE, N_("Modos"));
        return;
    }
    if (io->KeyShift) {
        H_LMB(l, N_("Estender seleção"));
        H_MMB(l, N_("Deslocar a vista"));
        H_RMB(l, N_("Cursor 3D"));
    } else if (io->KeyCtrl) {
        H_LMB(l, N_("Tirar da seleção (caixa)"));
        H_MMB(l, N_("Zoom"));
    } else if (io->KeyAlt && app->prefs.emulate_3button) {
        H_LMB(l, N_("Orbitar"));
    } else {
        H_LMB(l, app->tool == TOOL_SELECT ? N_("Selecionar") : N_("Selecionar / transformar"));
        H_MMB(l, N_("Orbitar"));
        H_RMB(l, N_("Menu de contexto"));
    }
    bool edit = app->mode == MODE_EDIT, pose = app->mode == MODE_POSE;
    H_ACT(l, KM_GRAB, N_("Mover"));
    H_ACT(l, KM_ROTATE, N_("Rotacionar"));
    H_ACT(l, KM_SCALE, N_("Escalar"));
    if (edit) H_ACT(l, KM_EXTRUDE, N_("Extrudar"));
    if (edit) H_ACT(l, KM_EDIT_DUPLICATE, N_("Duplicar"));
    else if (app->mode == MODE_OBJECT) H_ACT(l, KM_DUPLICATE, N_("Duplicar"));
    if (!pose) H_ACT(l, KM_ADD_MENU, N_("Adicionar"));
    if (pose) H_ACT(l, KM_POSE_INSERT_KEY, N_("Inserir keyframe"));
    else if (!edit) H_ACT(l, KM_INSERT_KEY, N_("Inserir keyframe"));
    H_ACT(l, KM_DELETE, N_("Excluir"));
    if (app_mode_allowed(app, MODE_EDIT) || edit) H_ACT(l, KM_TOGGLE_EDIT, edit ? N_("Modo Objeto") : N_("Modo Edição"));
    H_ACT(l, KM_QUICK_FAVORITES, N_("Favoritos"));
}

static void editor_hints(App* app, int editor, HintList* l) {
    switch (editor) {
    case ED_VIEW3D: view3d_hints(app, l); break;
    case ED_SHADER:
    case ED_COMPOSITOR:
    case ED_SIMNODES:
    case ED_CROWDNODES:
    case ED_GEONODES:
    case ED_TEXGRAPH:
        H_LMB(l, N_("Selecionar / arrastar"));
        H_MMB(l, N_("Deslocar"));
        H_ACT(l, KM_NODE_ADD, N_("Adicionar node"));
        H_ACT(l, KM_NODE_GRAB, N_("Mover"));
        H_ACT(l, KM_NODE_DELETE, N_("Excluir"));
        H_ACT(l, KM_NODE_DUPLICATE, N_("Duplicar"));
        H_ACT(l, KM_NODE_FRAME_ALL, N_("Enquadrar tudo"));
        H_ACT(l, KM_NW_MENU, N_("Node Wrangler"));
        break;
    case ED_TIMELINE:
    case ED_ANIM_TIMELINE:
        H_LMB(l, N_("Mudar o quadro / selecionar"));
        H_MMB(l, N_("Deslocar"));
        H_ACT(l, KM_PLAY, N_("Reproduzir"));
        H_ACT(l, KM_TL_INSERT_KEY, N_("Inserir keyframe"));
        H_ACT(l, KM_TL_DELETE_KEYS, N_("Excluir keyframes"));
        H_ACT(l, KM_TL_MARKER_ADD, N_("Marcador"));
        break;
    case ED_OUTLINER:
        H_LMB(l, N_("Selecionar (arrastar: definir pai)"));
        H_KEY(l, "Ctrl", N_("Estender"));
        H_ACT(l, KM_RENAME, N_("Renomear"));
        H_ACT(l, KM_OUTLINER_DELETE, N_("Excluir"));
        H_ACT(l, KM_OUTLINER_HIDE, N_("Ocultar"));
        H_ACT(l, KM_OUTLINER_UNHIDE, N_("Reexibir"));
        H_ACT(l, KM_OUTLINER_SHOW_ACTIVE, N_("Mostrar o ativo"));
        break;
    case ED_PROPERTIES:
        H_LMB(l, N_("Editar (arrastar: alterar valor)"));
        H_RMB(l, N_("Drivers e favoritos"));
        H_ACT(l, KM_PROPS_TAB_NEXT, N_("Próxima aba"));
        H_ACT(l, KM_PROPS_TAB_PREV, N_("Aba anterior"));
        break;
    case ED_UV:
        H_LMB(l, N_("Selecionar"));
        H_MMB(l, N_("Deslocar"));
        H_ACT(l, KM_UVE_GRAB, N_("Mover"));
        H_ACT(l, KM_UVE_ROTATE, N_("Rotacionar"));
        H_ACT(l, KM_UVE_SCALE, N_("Escalar"));
        H_ACT(l, KM_UVE_SELECT_LINKED_PICK, N_("Ilha"));
        H_ACT(l, KM_UVE_UNWRAP_MENU, N_("Desembrulhar"));
        H_ACT(l, KM_UVE_PIN, N_("Fixar"));
        break;
    case ED_IMAGE:
        H_MMB(l, N_("Deslocar"));
        H_ACT(l, KM_IME_FRAME_ALL, N_("Enquadrar"));
        H_ACT(l, KM_IME_ZOOM_1_1, N_("Zoom 1:1"));
        H_ACT(l, KM_IME_NEW, N_("Nova imagem"));
        H_ACT(l, KM_IME_SIDEBAR, N_("Painel lateral"));
        break;
    case ED_DOPESHEET:
    case ED_GRAPH:
        H_LMB(l, N_("Selecionar"));
        H_MMB(l, N_("Deslocar"));
        H_ACT(l, KM_AE_GRAB, N_("Mover"));
        H_ACT(l, KM_AE_SCALE, N_("Escalar"));
        H_ACT(l, KM_AE_DELETE, N_("Excluir"));
        H_ACT(l, KM_AE_INSERT_KEY, N_("Inserir keyframe"));
        H_ACT(l, KM_AE_INTERP_MENU, N_("Interpolação"));
        break;
    case ED_ANIMGRAPH:
        H_LMB(l, N_("Selecionar / ligar"));
        H_MMB(l, N_("Deslocar"));
        H_ACT(l, KM_AGE_ADD, N_("Adicionar node"));
        H_ACT(l, KM_AGE_DELETE, N_("Excluir"));
        H_ACT(l, KM_AGE_ENTER, N_("Entrar / sair"));
        break;
    case ED_ROTO:
        H_LMB(l, N_("Selecionar / mover (Ctrl: ponto novo, Shift: pluma)"));
        H_MMB(l, N_("Deslocar"));
        H_ACT(l, KM_ROTO_KEY_SHAPE, N_("Keyframe da forma"));
        H_ACT(l, KM_ROTO_TRACK_FWD, N_("Rastrear"));
        H_ACT(l, KM_ROTO_AUTO_FWD, N_("Propagar"));
        break;
    case ED_SEQUENCER:
        H_LMB(l, N_("Selecionar (arrastar: mover, alça: aparar)"));
        H_MMB(l, N_("Deslocar"));
        H_ACT(l, KM_SEQ_CUT, N_("Cortar"));
        H_ACT(l, KM_SEQ_DUPLICATE, N_("Duplicar"));
        H_ACT(l, KM_SEQ_MUTE, N_("Silenciar"));
        H_ACT(l, KM_SEQ_ADD_SOUND, N_("Adicionar som"));
        break;
    case ED_CLIP:
        H_LMB(l, N_("Selecionar (arrastar: mover, Ctrl: novo tracker)"));
        H_MMB(l, N_("Deslocar"));
        H_ACT(l, KM_CLIP_TRACK_FORWARD, N_("Rastrear"));
        H_ACT(l, KM_CLIP_TRACK_STEP_FWD, N_("Um quadro"));
        H_ACT(l, KM_CLIP_SOLVE, N_("Resolver a câmera"));
        break;
    case ED_ASSETS:
        H_LMB(l, N_("Selecionar (arrastar: soltar na cena)"));
        H_RMB(l, N_("Menu do asset"));
        H_ACT(l, KM_AST_APPLY, N_("Aplicar"));
        H_ACT(l, KM_AST_SEARCH, N_("Pesquisar"));
        H_ACT(l, KM_AST_FAVORITE, N_("Favorito"));
        H_ACT(l, KM_AST_UP, N_("Pasta de cima"));
        break;
    case ED_MANUAL:
        H_LMB(l, N_("Abrir tópico"));
        H_ACT(l, KM_DOC_SEARCH, N_("Pesquisar"));
        H_ACT(l, KM_DOC_BACK, N_("Voltar"));
        H_ACT(l, KM_DOC_FORWARD, N_("Avançar"));
        break;
    default: H_LMB(l, N_("Selecionar")); break;
    }
}

// The modifiers held now (KM_MOD_*), 0 for none.
static uint8_t held_modifiers(void) {
    ImGuiIO* io = igGetIO_Nil();
    return (uint8_t)((io->KeyCtrl ? KM_MOD_CTRL : 0) | (io->KeyShift ? KM_MOD_SHIFT : 0) | (io->KeyAlt ? KM_MOD_ALT : 0));
}

// Holding Shift, Ctrl or Alt (or a combination), as Blender does: the keymap's shortcuts with exactly those modifiers
// that work with the mouse over `editor` (keymap_modifier_actions: the editor's or the mode's first, then the 3D view's,
// then the window's; each chord once); Sculpt and Texture Paint without the view's keys their brushes replace.
typedef struct ModHintCtx {
    App* app;
    int editor;
} ModHintCtx;

static bool mod_hint_applies(void* user, int a) {
    const ModHintCtx* c = user;
    if (!ui_keymap_context_applies(c->app, keymap_action_context((KmAction)a), c->editor)) return false;
    if (c->editor == ED_VIEW3D && ((c->app->mode == MODE_SCULPT && keymap_sculpt_replaces((KmAction)a)) ||
                                   (c->app->mode == MODE_TEXTURE_PAINT && keymap_texpaint_replaces((KmAction)a))))
        return false;
    return true;
}

static void modifier_hints(App* app, int editor, uint8_t mods, HintList* l) {
    ModHintCtx ctx = { app, editor };
    int acts[HINT_MAX], slots[HINT_MAX];
    int n = keymap_modifier_actions(&app->prefs.keymap, mods, mod_hint_applies, &ctx, acts, slots, HINT_MAX - l->n);
    for (int i = 0; i < n && l->n < HINT_MAX; i++) {
        StatusHint* h = &l->h[l->n++];
        *h = (StatusHint){ HK_MODKEY, acts[i], NULL, NULL, slots[i], "" };
        const char* name = keymap_action_label((KmAction)acts[i]), *colon = strstr(name, ": ");
        if (colon && colon - name < 28) name = colon + 2; // "Nodes: excluir" -> "excluir"
        snprintf(h->text, sizeof h->text, "%s", name);
        if (h->text[0] >= 'a' && h->text[0] <= 'z') h->text[0] = (char)(h->text[0] - 'a' + 'A');
    }
}

// The status bar's hints for the mouse over `editor`: with a modifier held, its mouse hints and its shortcuts.
static void hover_hints(App* app, int editor, HintList* l) {
    uint8_t mods = held_modifiers();
    if (!mods) {
        editor_hints(app, editor, l);
        return;
    }
    HintList base;
    base.n = 0;
    editor_hints(app, editor, &base);
    for (int i = 0; i < base.n; i++)
        if (base.h[i].kind <= HK_RMB && l->n < HINT_MAX) l->h[l->n++] = base.h[i];
    modifier_hints(app, editor, mods, l);
}

static void build_status_hints(App* app, HintList* l) {
    l->n = 0;
    MrHint mr[10];
    int mr_n = app_mrcut_hints(app, mr, 10);
    int mode = 0, gesture = ui_area_gesture(&mode);
    if (app->walking) {
        H_KEY(l, "W/A/S/D", N_("Mover"));
        H_KEY(l, "E/Q", N_("Subir / descer"));
        H_KEY(l, "Shift", N_("Correr"));
        H_LMB(l, N_("Confirmar"));
        H_RMB(l, N_("Cancelar"));
    } else if (app->view.modal != MODAL_NONE) {
        H_LMB(l, N_("Confirmar"));
        H_RMB(l, N_("Cancelar"));
        H_KEY(l, "X/Y/Z", N_("Eixo"));
        H_KEY(l, "Shift+X/Y/Z", N_("Plano"));
        H_KEY(l, "Ctrl", N_("Encaixar"));
        H_KEY(l, "G/R/S", N_("Trocar a transformação"));
    } else if (app->pose_slider || app_animtl_blend_active(app)) { // the blend sliders (subchat AN-B)
        H_LMB(l, app->pose_slider ? N_("Confirmar") : N_("Soltar: aplicar"));
        H_RMB(l, N_("Cancelar"));
        H_KEY(l, "", N_("Mova o mouse para ajustar"));
        H_KEY(l, "0-9", N_("Valor exato (%)"));
        H_KEY(l, "Ctrl", N_("Passos de 10%"));
    } else if (app->brush_modal || app->bbone_size_modal) {
        H_LMB(l, N_("Confirmar"));
        H_RMB(l, N_("Cancelar"));
        H_KEY(l, "", N_("Mova o mouse para ajustar"));
    } else if (ui_number_drag_active()) {
        H_LMB(l, N_("Soltar: aplicar o valor"));
        H_KEY(l, "Esc", N_("Cancelar"));
    } else if (mr_n > 0) { // MR-C's cut and topology tools: the step they are in (app_mrcut.c)
        for (int i = 0; i < mr_n; i++)
            hint(l, mr[i].kind == 0 ? HK_LMB : (mr[i].kind == 1 ? HK_RMB : HK_KEY), -1, mr[i].kind == 2 ? mr[i].key : NULL,
                 mr[i].label);
    } else if (gesture == 2) {
        H_LMB(l, mode == 2 ? N_("Soltar: trocar as áreas") : N_("Soltar: dividir (na área) ou juntar (na vizinha)"));
        H_RMB(l, N_("Cancelar"));
    } else if (gesture == 1) {
        H_LMB(l, N_("Arrastar: dividir ou juntar áreas"));
        H_KEY(l, "Shift", N_("Duplicar em nova janela"));
        H_KEY(l, "Ctrl", N_("Trocar áreas"));
    } else if (gesture == 3) {
        H_LMB(l, N_("Arrastar: redimensionar"));
        H_RMB(l, N_("Juntar ou trocar áreas"));
    } else {
        hover_hints(app, app->hover_editor, l);
    }
}

// The hints up to max_x (screen x): the ones that do not fit are left out, never drawn over the statistics (narrow
// windows, Tlender Mobile).
static char s_status_text[2048];
const char* ui_status_hints_text(void) { return s_status_text; }

static void draw_status_hints(App* app, float max_x) {
    HintList l;
    build_status_hints(app, &l);
    size_t st_len = 0;
    s_status_text[0] = '\0';
    float sc = app->ui_scale;
    ImDrawList* dl = igGetWindowDrawList();
    for (int i = 0; i < l.n; i++) {
        const StatusHint* h = &l.h[i];
        {
            float need = igCalcTextSize(h->kind == HK_MODKEY ? h->text : TR(h->label), NULL, false, -1.0f).x + igGetFrameHeight() * 2.5f;
            if (h->key) need += igCalcTextSize(h->key, NULL, false, -1.0f).x;
            if (h->kind == HK_MODKEY) need += igCalcTextSize("Ctrl+Shift+A", NULL, false, -1.0f).x;
            if (igGetCursorScreenPos().x + need > max_x) break;
        }
        if (h->kind <= HK_RMB) {
            static const IconId icons[3] = { ICON_MOUSE_LMB, ICON_MOUSE_MMB, ICON_MOUSE_RMB };
            ui_icon(icons[h->kind], g_theme.text);
            igSameLine(0.0f, 2.0f * sc);
        } else {
            char key[64] = "";
            if (h->kind == HK_ACTION && h->action >= 0) keymap_display_chord(app->prefs.keymap.chord[h->action][0], key, sizeof key);
            else if (h->kind == HK_MODKEY) keymap_display_chord(app->prefs.keymap.chord[h->action][h->slot], key, sizeof key);
            else if (h->key) snprintf(key, sizeof key, "%s", h->key);
            if (h->kind == HK_ACTION && (h->action < 0 || !app->prefs.keymap.chord[h->action][0].key)) continue; // unbound
            if (key[0]) { // the key in a box, like Blender's key icons
                ImVec2_c p = igGetCursorScreenPos(), ts = igCalcTextSize(key, NULL, false, -1.0f);
                float pad = 4.0f * sc, hgt = igGetTextLineHeight() + 2.0f * sc, y = p.y + (igGetFrameHeight() - hgt) * 0.5f;
                ImDrawList_AddRect(dl, V2(p.x, y), V2(p.x + ts.x + pad * 2.0f, y + hgt), theme_with_alpha(g_theme.text, 0.45f),
                                   3.0f * sc, 1.0f, 0);
                ImDrawList_AddText_Vec2(dl, V2(p.x + pad, y + 1.0f * sc), g_theme.text, key, NULL);
                igDummy(V2(ts.x + pad * 2.0f, igGetFrameHeight()));
                igSameLine(0.0f, 4.0f * sc);
            }
        }
        if (st_len < sizeof s_status_text - 1) {
            char key[64] = "";
            if (h->kind == HK_MODKEY) keymap_display_chord(app->prefs.keymap.chord[h->action][h->slot], key, sizeof key);
            else if (h->kind == HK_ACTION && h->action >= 0) keymap_display_chord(app->prefs.keymap.chord[h->action][0], key, sizeof key);
            else if (h->key) snprintf(key, sizeof key, "%s", h->key);
            st_len += (size_t)snprintf(s_status_text + st_len, sizeof s_status_text - st_len, "%s%s %s", st_len ? " | " : "", key,
                                       h->kind == HK_MODKEY ? h->text : TR(h->label));
            if (st_len >= sizeof s_status_text) st_len = sizeof s_status_text - 1;
        }
        igAlignTextToFramePadding();
        igTextDisabled("%s", h->kind == HK_MODKEY ? h->text : TR(h->label));
        igSameLine(0.0f, 14.0f * sc);
    }
}

static float draw_status_tasks(App* app, float right_x);

static void draw_status_bar(App* app) {
    ImGuiViewport* vp = igGetMainViewport();
    float menu_h, status_h, width = vp->Size.x;
    ui_strips_bars(app, &menu_h, &status_h);
    (void)menu_h;
    igSetNextWindowPos(V2(vp->Pos.x, vp->Pos.y + vp->Size.y - status_h), ImGuiCond_Always, V2(0, 0));
    igSetNextWindowSize(V2(width, status_h), ImGuiCond_Always);
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(8.0f * app->ui_scale, 2.0f * app->ui_scale));
    igPushStyleColor_U32(ImGuiCol_WindowBg, g_theme.statusbar_bg);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (igBegin("##statusbar", NULL, flags)) {
        igAlignTextToFramePadding();
        char right[200];
        EditCounts ec;
        if (app_edit_counts(app, &ec)) { // every mesh in Edit Mode
            snprintf(right, sizeof right, TR(
                     "Vértices %u/%u  |  Arestas %u/%u  |  Faces %u/%u  |  Triângulos %u  |  %.0f FPS  |  Tlender %s"),
                     ec.sel_verts, ec.verts, ec.sel_edges, ec.edges, ec.sel_faces, ec.faces, ec.tris, app->fps, TLENDER_VERSION);
        } else {
            SceneStats st = scene_stats(&app->scene);
            snprintf(right, sizeof right, TR(
                     "Objetos %d/%d  |  Vértices %u  |  Faces %u  |  Triângulos %u  |  %.0f FPS  |  Tlender %s"), st.selected,
                     st.objects, st.verts, st.faces, st.tris, app->fps, TLENDER_VERSION);
        }
        float w = igCalcTextSize(right, NULL, false, -1.0f).x;
        if (w > width * 0.5f) { // narrow (a phone): the short form
            if (app_edit_counts(app, &ec))
                snprintf(right, sizeof right, "V %u/%u | F %u/%u | %.0f FPS", ec.sel_verts, ec.verts, ec.sel_faces, ec.faces, app->fps);
            else {
                SceneStats st = scene_stats(&app->scene);
                snprintf(right, sizeof right, "%d/%d | V %u | F %u | %.0f FPS", st.selected, st.objects, st.verts, st.faces, app->fps);
            }
            w = igCalcTextSize(right, NULL, false, -1.0f).x;
        }
        // A discreet bug report button left of the statistics
        float bug_w = igGetFrameHeight() * 1.15f, right_x = width - w - 12.0f * app->ui_scale;
        {
            float limit = vp->Pos.x + right_x - bug_w - 16.0f * app->ui_scale;
            if (app->status[0] && igGetTime() < app->status_until) {
                igPushClipRect(V2(vp->Pos.x, vp->Pos.y), V2(limit, vp->Pos.y + vp->Size.y), true);
                igTextColored(V4(0.95f, 0.75f, 0.35f, 1.0f), "%s", app->status);
                igPopClipRect();
            } else if (!ui_strips_help_shown()) { // a help strip of the profile shows them instead
                ui_anim_stage_status(app, limit); // over the animation editors: the stage of the work (subchat AN-B)
                draw_status_hints(app, limit);
            }
        }
        // a new version: a badge in the accent color until it is installed or skipped (ui_update.c)
        draw_status_tasks(app, ui_update_status_badge(app, right_x - bug_w - 6.0f * app->ui_scale));
        igSameLine(right_x - bug_w - 6.0f * app->ui_scale, -1.0f);
        if (ui_icon_button_ex("##bugreport", ICON_BUG, false, TR("Reportar um bug: texto, imagens e o estado do programa num arquivo"), bug_w,
                              igGetFrameHeight(), igGetFontSize(), 0, 0))
            ui_bugreport_open(app);
        igSameLine(right_x, -1.0f);
        igTextUnformatted(right, NULL);
    }
    igEnd();
    igPopStyleColor(1);
    igPopStyleVar(1);
}

// ---------------------------------------------------------------------------
// Viewport overlays and navigation gizmo
// ---------------------------------------------------------------------------

typedef struct GizmoBall {
    float x, y, depth;
    int axis;
    bool positive;
} GizmoBall;

static void gizmo_geometry(App* app, float* cx, float* cy, float* radius, float* ball_r, GizmoBall balls[6]) {
    View3D* v = &app->view;
    float s = app->ui_scale;
    *radius = 42.0f * s;
    *ball_r = 9.0f * s;
    *cx = v->x + v->w - v->side_cover - 62.0f * s; // left of the side panel, as in Blender
    *cy = v->y + 66.0f * s;
    for (int a = 0; a < 3; a++) {
        vec3 dir = a == 0 ? v3(1, 0, 0) : (a == 1 ? v3(0, 1, 0) : v3(0, 0, 1));
        for (int sign = 0; sign < 2; sign++) {
            vec3 d = sign ? v3_scale(dir, -1.0f) : dir;
            GizmoBall* b = &balls[a * 2 + sign];
            b->x = *cx + v3_dot(d, v->right) * *radius;
            b->y = *cy - v3_dot(d, v->up) * *radius;
            b->depth = v3_dot(d, v->forward);
            b->axis = a;
            b->positive = sign == 0;
        }
    }
}

// Buttons under the gizmo, like Blender's: zoom and pan (drag), camera view and perspective (click).
#define NAV_BUTTON_COUNT 4
static const IconId NAV_BUTTON_ICONS[NAV_BUTTON_COUNT] = { ICON_ZOOM, ICON_HAND, ICON_CAMERA, ICON_PERSPECTIVE };
static const char* NAV_BUTTON_TIPS[NAV_BUTTON_COUNT] = { N_("Zoom (arraste)"), N_("Deslocar a vista (arraste)"),
                                                          N_("Alternar a vista da câmera"), N_("Perspectiva / ortográfica") };
static const int NAV_BUTTON_ACTIONS[NAV_BUTTON_COUNT] = { -1, -1, KM_VIEW_CAMERA, KM_VIEW_PERSP_ORTHO };

static void nav_button_pos(App* app, float cx, float cy, float radius, int i, float* bx, float* by, float* br) {
    float s = app->ui_scale;
    *br = 13.0f * s;
    *bx = cx;
    *by = cy + radius + 30.0f * s + (float)i * 30.0f * s;
}

static int nav_button_at(App* app, float cx, float cy, float radius, float mx, float my) {
    for (int i = 0; i < NAV_BUTTON_COUNT; i++) {
        float bx, by, br;
        nav_button_pos(app, cx, cy, radius, i, &bx, &by, &br);
        if ((mx - bx) * (mx - bx) + (my - by) * (my - by) <= br * br) return i;
    }
    return -1;
}

bool ui_nav_gizmo_hit(App* app, float mx, float my) {
    if (!gizmo_visibility(&app->view.gz, 0).navigate) return false;
    float cx, cy, radius, ball_r;
    GizmoBall balls[6];
    gizmo_geometry(app, &cx, &cy, &radius, &ball_r, balls);
    float dx = mx - cx, dy = my - cy;
    return nav_button_at(app, cx, cy, radius, mx, my) >= 0 || dx * dx + dy * dy <= (radius + ball_r) * (radius + ball_r);
}

bool ui_nav_gizmo_click(App* app, float mx, float my, int* start_nav) {
    *start_nav = NAV_NONE;
    if (!gizmo_visibility(&app->view.gz, 0).navigate) return false; // the Gizmos popover hides it
    float cx, cy, radius, ball_r;
    GizmoBall balls[6];
    gizmo_geometry(app, &cx, &cy, &radius, &ball_r, balls);
    *start_nav = NAV_NONE;
    int button = nav_button_at(app, cx, cy, radius, mx, my);
    if (button == 0) *start_nav = NAV_ZOOM;
    else if (button == 1) *start_nav = NAV_PAN;
    else if (button == 2) {
        if (app->view.camera_view) view3d_leave_camera(&app->view);
        else app_view_camera_key(app);
    } else if (button == 3) {
        toggle_ortho(&app->view);
    }
    if (button >= 0) return true;
    // Front-most ball wins when they overlap.
    int hit = -1;
    float best_depth = 1e9f;
    for (int i = 0; i < 6; i++) {
        float dx = mx - balls[i].x, dy = my - balls[i].y;
        if (dx * dx + dy * dy <= ball_r * ball_r && balls[i].depth < best_depth) {
            best_depth = balls[i].depth;
            hit = i;
        }
    }
    if (hit >= 0) {
        // Clicking an axis ball looks from that side toward the origin, like Blender.
        static const int numpad[3] = { 3, 1, 7 };
        GizmoBall* b = &balls[hit];
        bool opposite = b->axis == 1 ? b->positive : !b->positive;
        view3d_axis_view(&app->view, numpad[b->axis], opposite);
        return true;
    }
    float dx = mx - cx, dy = my - cy;
    if (dx * dx + dy * dy <= (radius + ball_r) * (radius + ball_r)) {
        *start_nav = NAV_ORBIT;
        return true;
    }
    return false;
}

// Toolbar (left of the viewport, like Blender's T panel): the active tool decides what a left drag does.
static const IconId TOOL_ICONS[TOOL_COUNT] = { ICON_TOOL_SELECT, ICON_TOOL_MOVE, ICON_TOOL_ROTATE, ICON_TOOL_SCALE,
                                               ICON_TOOL_TRANSFORM };
static const char* const TOOL_NAMES[TOOL_COUNT] = { N_("Selecionar caixa"), N_("Mover"), N_("Rotacionar"), N_("Escalar"),
                                                    N_("Transformar") };
static int s_toolbar_columns = 1; // 1 over the view; what fits when the toolbar is in the profile's tool box strip

static void draw_toolbar(App* app) {
    static const char* tips[TOOL_COUNT] = {
        N_("Clique seleciona, arrastar desenha uma caixa"),
        N_("Arraste uma seta (eixo), um quadrado (plano) ou a bola central (livre, na vista)"),
        N_("Arraste um anel (eixo), o anel branco (em torno da vista) ou o interior (livre)"),
        N_("Arraste um eixo, um quadrado (plano), a bola central ou o anel branco (uniforme)"),
        N_("Mover, rotacionar e escalar no mesmo manipulador"),
    };
    static const int actions[TOOL_COUNT] = { -1, KM_GRAB, KM_ROTATE, KM_SCALE, -1 };
    // Over the view the categories go side by side in columns (3 by default; drag a category's grip to rearrange,
    // ui_toolbar_begin_columns); in a profile's tool box strip the box decides the columns.
    bool open = s_toolbar_columns == 1 ? ui_toolbar_begin_columns("toolbar", 1, 0) : ui_toolbar_begin("toolbar", s_toolbar_columns);
    if (open && (app->mode == MODE_PAINT_GPENCIL || app->mode == MODE_EDIT_GPENCIL)) { // nothing that moves objects
        ui_gpencil_toolbar_items(app);
    } else if (open) {
        bool mesh_tools = app_edit_mesh(app) != NULL; // Edit Mode of a mesh: Blender's modeling tools below (ui_meshtool.c)
        ui_toolbar_group_key(N_("Selecionar"));
        for (int t = 0; t < TOOL_COUNT; t++) {
            if (t == 1) { // Blender: Select | Move, Rotate, Scale, Transform
                ui_toolbar_group();
                ui_toolbar_group_key(N_("Transformar"));
            }
            igPushID_Int(t);
            bool on = app->tool == t && !(mesh_tools && app->mesh_tool != MTOOL_NONE);
            if (ui_toolbar_button("##tool", TOOL_ICONS[t], on, TR(TOOL_NAMES[t]), TR(tips[t]), actions[t], false)) {
                app->tool = t;
                if (mesh_tools) app_mesh_tool_set(app, MTOOL_NONE);
            }
            igPopID();
        }
        if (mesh_tools) ui_mesh_toolbar_items(app);
        else ui_object_toolbar_items(app); // Object Mode: booleans, drawn cut, quick modifiers, join (the "Modelagem" group)
        ui_posedrag_toolbar_items(app); // the optional Pose by dragging tool, in Pose Mode (nothing when it is off)
    }
    ui_toolbar_end();
}

// Viewport header (like Blender's 3D View header): interaction mode and mesh select mode.
static float draw_viewport_header(App* app) {
    View3D* v = &app->view;
    float sc = app->ui_scale;
    igSetNextWindowBgAlpha(0.88f);
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(5 * sc, 4 * sc));
    igPushStyleVar_Float(ImGuiStyleVar_WindowRounding, 5.0f * sc);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing;
    float bottom = v->y + 6 * sc;
    // Gizmos, overlays, X-ray and the viewport shading (top right, left of the navigation gizmo; ui_overlays.c), like
    // Blender's header buttons: drawn first, so the menus know how far they may go.
    float shading_left = ui_viewport_shading_header(app, v->y + 6 * sc, flags);
    float h = igGetFrameHeight();
    // left of it: the mirror / Auto Merge button and the snapping (ui_hs_header), in the middle when there is room
    float limit = shading_left - 6 * sc - (h + 6 * sc) - (h * 2.2f + 10.0f * sc) - 16 * sc;
    float right = v->x + 8 * sc;
    if (ui_overlay_begin("vp_header", v->x + 8 * sc, v->y + 6 * sc, flags)) {
        ui_editor_button(app);
        igSameLine(0.0f, 6.0f * sc);
        // Interaction mode: the ones the active object's type has (Blender's mode dropdown).
        static const char* mode_names[MODE_COUNT] = { N_("Modo Objeto"), N_("Modo Edição"), N_("Modo Pose"),
                                                      N_("Modo Pintura de pesos"), N_("Modo Sculpt"), N_("Modo Sculpt"),
                                                      N_("Modo Pintura de textura"), N_("Modo Pintura de vértices"),
                                                      N_("Modo Desenho"), N_("Modo Edição") };
        static const IconId mode_icons[MODE_COUNT] = { ICON_OBJECT, ICON_EDIT_MODE, ICON_POSE, ICON_BRUSH, ICON_SC_SCULPT,
                                                       ICON_HB_COMB, ICON_TP_TEXTURING, ICON_TP_PAINT, ICON_BRUSH,
                                                       ICON_EDIT_MODE };
        igSetNextItemWidth(150.0f * sc);
        if (igBeginCombo("##mode", TR(mode_names[app->mode]), 0)) {
            for (int i = 0; i < MODE_COUNT; i++) {
                if (i != app->mode && !app_mode_allowed(app, i)) continue;
                igPushID_Int(i);
                ui_icon(mode_icons[i], g_theme.icon);
                igSameLine(0.0f, 4.0f * sc);
                if (igSelectable_Bool(TR(mode_names[i]), app->mode == i, 0, V2(0, 0)) && app->mode != i) {
                    if (app->mode != MODE_OBJECT && app->edit_object >= 0) app->scene.active = app->edit_object;
                    if (i == MODE_EDIT) app_toggle_edit_mode(app);
                    else app_set_mode(app, i);
                }
                igPopID();
            }
            igEndCombo();
        }
        ui_tooltip(TR("Modo de interação"), KM_TOGGLE_EDIT);
        if (app_edit_mesh(app)) { // the mesh select mode, then the menus (Blender's order)
            static const IconId icons[3] = { ICON_VERTEX_SEL, ICON_EDGE_SEL, ICON_FACE_SEL };
            static const char* names[3] = { N_("Vértice"), N_("Aresta"), N_("Face") };
            static const int actions[3] = { KM_SELECT_VERTEX, KM_SELECT_EDGE, KM_SELECT_FACE };
            for (int i = 0; i < 3; i++) {
                igSameLine(0.0f, i == 0 ? 6.0f * sc : 0.0f);
                igPushID_Int(i);
                ui_set_next_corners(i == 0 ? ImDrawFlags_RoundCornersLeft
                                           : (i == 2 ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersNone));
                if (ui_icon_button("##selmode", icons[i], (int)app->select_mode == i, NULL))
                    app_set_select_mode(app, (SelectMode)i);
                ui_tooltip(TR(names[i]), actions[i]);
                igPopID();
            }
        }
        // View, Select, Add, Object... (ui_view3d_menus.c): one menu with them all when the rest of the header
        // (last frame) would not fit beside them
        ui_view3d_header_menus(app, limit - v->header_rest);
        float menus_end = igGetItemRectMax().x;
        if (app->mode == MODE_POSE) { // the animator's mesh picking switch (the rig turns the feature on)
            const Armature* pa = app_pose_armature(app);
            bool rig_on = pa && pa->mesh_pick;
            igSameLine(0.0f, 6.0f * sc);
            // blue while clicking the mesh picks bones, gray when off (app_mesh_pick_shown_on)
            if (ui_icon_button("##meshpick", ICON_MESH, app_mesh_pick_shown_on(app), NULL)) app_mesh_pick_toggle(app);
            ui_tooltip(rig_on ? TR("Seleção pela malha: clicar na malha seleciona o osso de controle daquela região")
                              : TR("Seleção pela malha (ligue no rig: Propriedades > Dados da armature)"),
                       KM_POSE_MESH_PICK);
        }
        if (app->mode == MODE_SCULPT_CURVES) ui_hair_header(app); // the grooming brushes
        if (app->mode == MODE_WEIGHT_PAINT) {
            // Weight Paint tool settings (Blender's header): blend, weight, radius, strength, Auto Normalize.
            static const char* blends[WP_BLEND_COUNT] = { N_("Misturar"), N_("Adicionar"), N_("Subtrair"), N_("Desfocar") };
            WPaintBrush* br = &app->brush;
            igSameLine(0.0f, 10.0f * sc);
            igSetNextItemWidth(96.0f * sc);
            if (igBeginCombo("##blend", TR(blends[br->blend]), 0)) {
                for (int i = 0; i < WP_BLEND_COUNT; i++)
                    if (igSelectable_Bool(TR(blends[i]), br->blend == i, 0, V2(0, 0))) br->blend = i;
                igEndCombo();
            }
            ui_tooltip(TR("Modo de mistura do pincel"), -1);
            igSameLine(0.0f, 6.0f * sc);
            igSetNextItemWidth(90.0f * sc);
            ui_slider_float("##weight", &br->weight, 0.0f, 1.0f, TR("Peso %.3f"));
            ui_tooltip(TR("Peso pintado (Ctrl+clique direito amostra da superfície)"), -1);
            igSameLine(0.0f, 6.0f * sc);
            igSetNextItemWidth(90.0f * sc);
            igDragFloat("##radius", &br->radius, 0.5f, 1.0f, 500.0f, TR("Raio %.0f px"), ImGuiSliderFlags_AlwaysClamp);
            ui_tooltip(TR("Raio do pincel"), KM_BRUSH_RADIUS);
            igSameLine(0.0f, 6.0f * sc);
            igSetNextItemWidth(90.0f * sc);
            ui_slider_float("##strength", &br->strength, 0.0f, 1.0f, TR("Força %.3f"));
            ui_tooltip(TR("Força do pincel"), KM_BRUSH_STRENGTH);
            igSameLine(0.0f, 8.0f * sc);
            igCheckbox(TR("Normalizar"), &br->auto_normalize);
            ui_tooltip(TR("Auto Normalize: os grupos dos ossos de deformação somam 1 em cada vértice"), -1);
            igSameLine(0.0f, 6.0f * sc);
            igCheckbox(TR("Só frente"), &br->front_faces);
            ui_tooltip(TR("Pinta só os vértices virados para a vista"), -1);
            igSameLine(0.0f, 8.0f * sc);
            ui_weights_menu(app);
        }
        if (app->mode == MODE_VERTEX_PAINT) vpaint_header(app, sc);
        if (app->mode == MODE_PAINT_GPENCIL) ui_gpencil_header(app, sc); // the Draw and Erase tools (ui_gpencil.c)
        if (app->mode == MODE_SCULPT) ui_sculpt_header(app); // the brush, symmetry, dyntopo and remesh (Blender's sculpt header)
        if (app->mode == MODE_TEXTURE_PAINT) ui_texpaint_header(app); // the brush, symmetry, what the view shows
        // Transform orientation and pivot point (Blender's header dropdowns; not in Sculpt or Texture Paint mode)
        Scene* sc_s = &app->scene;
        if (app->mode == MODE_SCULPT || app->mode == MODE_TEXTURE_PAINT || app->mode == MODE_PAINT_GPENCIL ||
            app->mode == MODE_EDIT_GPENCIL)
            goto header_done;
        int orient = sc_s->orientation >= 0 && sc_s->orientation < ORIENT_COUNT ? sc_s->orientation : ORIENT_GLOBAL;
        int pivot = sc_s->pivot_point >= 0 && sc_s->pivot_point < PIVOT_COUNT ? sc_s->pivot_point : PIVOT_MEDIAN;
        igSameLine(0.0f, 10.0f * sc);
        char olabel[64];
        snprintf(olabel, sizeof olabel, "%s##orient", TR(transform_orientation_name(orient)));
        if (ui_button(olabel, ORIENT_ICONS[orient], 92.0f * sc)) igOpenPopup_Str("##orient_pop", 0);
        ui_tooltip(TR("Orientação da transformação: os eixos dos manipuladores e das restrições X/Y/Z"), KM_ORIENT_MENU);
        if (igBeginPopup("##orient_pop", 0)) {
            igSeparatorText(TR("Orientação da transformação"));
            orient_menu_items(app);
            igEndPopup();
        }
        igSameLine(0.0f, 4.0f * sc);
        if (ui_icon_button("##pivot", PIVOT_ICONS[pivot], false, NULL)) igOpenPopup_Str("##pivot_pop", 0);
        ui_tooltip(TR("Ponto de pivô: o centro das rotações e escalas"), KM_PIVOT_MENU);
        if (igBeginPopup("##pivot_pop", 0)) {
            igSeparatorText(TR("Ponto de pivô"));
            pivot_menu_items(app);
            igEndPopup();
        }
        if (app->mode == MODE_EDIT && app_edit_mesh(app)) ui_falloff_button(app, sc); // MR-D
    header_done:
        v->header_rest = igGetItemRectMax().x - menus_end;
        bottom = igGetWindowPos().y + igGetWindowSize().y;
        right = igGetWindowPos().x + igGetWindowSize().x;
    }
    ui_overlay_end();
    ui_viewport_mirror_button(app, shading_left - 6 * sc, v->y + 6 * sc, flags); // armatures: X symmetry
    ui_viewport_merge_button(app, shading_left - 6 * sc, v->y + 6 * sc, flags); // meshes: Auto Merge
    ui_hs_header(app, right, v->y + 6 * sc, flags); // snapping
    igPopStyleVar(2);
    return bottom;
}

// ---------------------------------------------------------------------------
// Transform manipulators (Move / Rotate / Scale / Transform tools), drawn like Blender's gizmos
// ---------------------------------------------------------------------------

#define MANIP_RING_SEGS 96

static ImU32 manip_col(int axis, bool hot, float alpha) {
    static const float white[3] = { 1.0f, 1.0f, 1.0f };
    const float* c = axis >= 0 ? AXIS_COLORS[axis] : white;
    float k = hot ? 0.55f : 0.0f; // the handle under the mouse lights up, like Blender's highlight
    return COL32((c[0] + (1.0f - c[0]) * k) * 255.0f, (c[1] + (1.0f - c[1]) * k) * 255.0f,
                 (c[2] + (1.0f - c[2]) * k) * 255.0f, clampf(alpha, 0.0f, 1.0f) * 255.0f);
}

static bool manip_axis_pt(const Manip* g, const View3D* v, int axis, float t, ImVec2_c* p) {
    return manip_point(g, v, axis == 0 ? t : 0.0f, axis == 1 ? t : 0.0f, axis == 2 ? t : 0.0f, &p->x, &p->y);
}

static void draw_manip_arrow(ImDrawList* dl, const Manip* g, const View3D* v, int i, bool hot, float sc) {
    const ManipLayout* L = &g->lay;
    ImVec2_c a, b, tip;
    if (!manip_axis_pt(g, v, i, L->arrow_start, &a) || !manip_axis_pt(g, v, i, L->arrow_end - L->head_len, &b) ||
        !manip_axis_pt(g, v, i, L->arrow_end, &tip))
        return;
    ImU32 col = manip_col(i, hot, g->axis_vis[i]);
    ImDrawList_AddLine(dl, a, b, col, (hot ? 3.2f : 2.2f) * sc);
    float dx = tip.x - b.x, dy = tip.y - b.y, len = sqrtf(dx * dx + dy * dy);
    if (len < 0.5f) return;
    float w = L->head_w * g->size * (hot ? 1.2f : 1.0f);
    float px = -dy / len * w, py = dx / len * w;
    ImDrawList_AddTriangleFilled(dl, tip, V2(b.x + px, b.y + py), V2(b.x - px, b.y - py), col);
}

static void draw_manip_box(ImDrawList* dl, const Manip* g, const View3D* v, int i, bool hot, float sc) {
    const ManipLayout* L = &g->lay;
    ImVec2_c a, b, c;
    if (!manip_axis_pt(g, v, i, L->box_start, &a) || !manip_axis_pt(g, v, i, L->box_at - L->box_r, &b) ||
        !manip_axis_pt(g, v, i, L->box_at, &c))
        return;
    ImU32 col = manip_col(i, hot, g->axis_vis[i]);
    ImDrawList_AddLine(dl, a, b, col, (hot ? 3.2f : 2.2f) * sc);
    float dx = c.x - a.x, dy = c.y - a.y, len = sqrtf(dx * dx + dy * dy);
    if (len < 0.5f) { dx = 1.0f; dy = 0.0f; len = 1.0f; }
    float r = L->box_r * g->size * (hot ? 1.2f : 1.0f);
    float ux = dx / len * r, uy = dy / len * r, vx = -uy, vy = ux; // box aligned with the axis on screen
    ImDrawList_AddQuadFilled(dl, V2(c.x - ux - vx, c.y - uy - vy), V2(c.x + ux - vx, c.y + uy - vy),
                             V2(c.x + ux + vx, c.y + uy + vy), V2(c.x - ux + vx, c.y - uy + vy), col);
}

static void draw_manip_plane(ImDrawList* dl, const Manip* g, const View3D* v, int n, bool hot, float sc) {
    float xs[4], ys[4];
    if (!manip_plane_quad(g, v, n, xs, ys)) return;
    ImVec2_c p[4];
    for (int k = 0; k < 4; k++) p[k] = V2(xs[k], ys[k]);
    float a = g->plane_vis[n];
    ImDrawList_AddConvexPolyFilled(dl, p, 4, manip_col(n, hot, (hot ? 0.75f : 0.45f) * a));
    ImDrawList_AddPolyline(dl, p, 4, manip_col(n, hot, a), 1.2f * sc, ImDrawFlags_Closed);
}

// Front half of an axis ring, as polylines between hidden samples.
static void draw_manip_ring(ImDrawList* dl, const Manip* g, const View3D* v, int axis, bool hot, float sc) {
    float xs[MANIP_RING_SEGS], ys[MANIP_RING_SEGS];
    bool front[MANIP_RING_SEGS];
    manip_ring(g, v, axis, g->lay.ring_r, MANIP_RING_SEGS, xs, ys, front);
    int start = 0; // begin at a hidden sample so a run never wraps around the array end
    for (int k = 0; k < MANIP_RING_SEGS; k++)
        if (!front[k]) { start = k; break; }
    ImVec2_c run[MANIP_RING_SEGS + 1];
    int n = 0;
    bool all = true;
    for (int k = 0; k < MANIP_RING_SEGS; k++) all &= front[k];
    ImU32 col = manip_col(axis, hot, 1.0f);
    float thick = (hot ? 4.0f : 2.4f) * sc;
    if (all) {
        for (int k = 0; k < MANIP_RING_SEGS; k++) run[k] = V2(xs[k], ys[k]);
        ImDrawList_AddPolyline(dl, run, MANIP_RING_SEGS, col, thick, ImDrawFlags_Closed);
        return;
    }
    for (int j = 0; j <= MANIP_RING_SEGS; j++) {
        int k = (start + j) % MANIP_RING_SEGS;
        if (j < MANIP_RING_SEGS && front[k]) {
            run[n++] = V2(xs[k], ys[k]);
            continue;
        }
        if (n >= 2) ImDrawList_AddPolyline(dl, run, n, col, thick, 0);
        n = 0;
    }
}

// Rotation feedback: the swept angle as a translucent pie, like Blender's dial.
static void draw_manip_pie(ImDrawList* dl, const Manip* g, const View3D* v, int axis, float a0, float angle, float sc) {
    int steps = (int)(fabsf(angle) / TL_DEG2RAD(4.0f)) + 2;
    if (steps > 180) steps = 180;
    ImVec2_c pts[184];
    int n = 0;
    float cx = g->cx, cy = g->cy;
    vec3 u = axis >= 0 ? v->orient[(axis + 1) % 3] : v3(0, 0, 0), w = axis >= 0 ? v->orient[(axis + 2) % 3] : v3(0, 0, 0);
    float r = axis >= 0 ? g->lay.ring_r : g->lay.view_ring_r;
    pts[n++] = V2(cx, cy);
    for (int k = 0; k <= steps; k++) {
        float t = a0 + angle * (float)k / (float)steps;
        if (axis < 0) {
            pts[n++] = V2(cx + cosf(t) * r * g->size, cy + sinf(t) * r * g->size);
        } else {
            vec3 d = v3_add(v3_scale(u, cosf(t)), v3_scale(w, sinf(t)));
            float x, y;
            if (view3d_project(v, v3_add(v->pivot, v3_scale(d, r * g->unit)), &x, &y)) pts[n++] = V2(x, y);
        }
    }
    if (n < 3) return;
    int c = axis >= 0 ? axis : -1;
    if (fabsf(angle) < 2.0f * TL_PI) ImDrawList_AddConcavePolyFilled(dl, pts, n, manip_col(c, false, 0.22f));
    ImDrawList_AddLine(dl, pts[0], pts[1], manip_col(c, true, 0.9f), 1.2f * sc);
    ImDrawList_AddLine(dl, pts[0], pts[n - 1], manip_col(c, true, 0.9f), 1.2f * sc);
}

// Returns the handle under the mouse (MP_NONE while dragging or when none).
static int draw_manipulator(App* app, ImDrawList* dl) {
    View3D* v = &app->view;
    ImGuiIO* io = igGetIO_Nil();
    Manip g;
    if (!app_manip(app, &g)) return MP_NONE;
    float sc = app->ui_scale;
    int active = v->modal != MODAL_NONE ? v->manip.part : MP_NONE;
    int hot = active;
    if (active == MP_NONE && v->modal == MODAL_NONE && v->nav == NAV_NONE && !app->lmb_pending && app_view_mouse_free(app) &&
        view3d_contains(v, io->MousePos.x, io->MousePos.y))
        hot = manip_hit(&g, v, io->MousePos.x, io->MousePos.y);
#define SHOW(p) (active == MP_NONE ? manip_part_visible(&g, (p)) : active == (p))
    const ManipLayout* L = &g.lay;
    float S = g.size;
    ImVec2_c c = V2(g.cx, g.cy);

    // Rotation: trackball area, outer ring, axis rings (and the swept angle while dragging).
    if (SHOW(MP_ROT_TRACKBALL) && (hot == MP_ROT_TRACKBALL || active == MP_ROT_TRACKBALL))
        ImDrawList_AddCircleFilled(dl, c, L->ring_r * S, COL32(255, 255, 255, 34), 64);
    if (SHOW(MP_ROT_VIEW)) {
        bool h = hot == MP_ROT_VIEW;
        ImDrawList_AddCircle(dl, c, L->view_ring_r * S, manip_col(-1, h, h ? 1.0f : 0.75f), 72, (h ? 3.4f : 1.8f) * sc);
    }
    if (active >= MP_ROT_X && active <= MP_ROT_VIEW && !v->manip.fallback)
        draw_manip_pie(dl, &g, v, manip_part_axis((ManipPart)active), v->manip.start_angle, v->manip.shown_angle, sc);
    for (int i = 0; i < 3; i++)
        if (SHOW((ManipPart)(MP_ROT_X + i))) draw_manip_ring(dl, &g, v, i, hot == MP_ROT_X + i, sc);
    // Scale: uniform outer ring of the Scale tool.
    if (SHOW(MP_SCALE_VIEW)) {
        bool h = hot == MP_SCALE_VIEW;
        ImDrawList_AddCircle(dl, c, L->view_ring_r * S, manip_col(-1, h, h ? 1.0f : 0.7f), 72, (h ? 3.0f : 1.6f) * sc);
    }

    // Planes, then arrows and boxes from the farthest axis to the nearest.
    for (int n = 0; n < 3; n++) {
        if (SHOW((ManipPart)(MP_MOVE_YZ + n))) draw_manip_plane(dl, &g, v, n, hot == MP_MOVE_YZ + n, sc);
        if (SHOW((ManipPart)(MP_SCALE_YZ + n))) draw_manip_plane(dl, &g, v, n, hot == MP_SCALE_YZ + n, sc);
    }
    int order[3] = { 0, 1, 2 };
    float depth[3];
    for (int i = 0; i < 3; i++) depth[i] = v3_dot(g.axis[i], g.to_eye);
    for (int i = 0; i < 3; i++)
        for (int j = i + 1; j < 3; j++)
            if (depth[order[j]] < depth[order[i]]) { int t = order[i]; order[i] = order[j]; order[j] = t; }
    for (int k = 0; k < 3; k++) {
        int i = order[k];
        if (SHOW((ManipPart)(MP_SCALE_X + i))) draw_manip_box(dl, &g, v, i, hot == MP_SCALE_X + i, sc);
        if (SHOW((ManipPart)(MP_MOVE_X + i))) draw_manip_arrow(dl, &g, v, i, hot == MP_MOVE_X + i, sc);
    }

    // Center ball: free move (or uniform scale) without picking an axis.
    int ball = SHOW(MP_MOVE_VIEW) ? MP_MOVE_VIEW : (SHOW(MP_SCALE_VIEW) ? MP_SCALE_VIEW : MP_NONE);
    if (ball != MP_NONE) {
        bool h = hot == ball;
        float r = L->ball_r * S * (h ? 1.12f : 1.0f);
        ImDrawList_AddCircleFilled(dl, c, r, COL32(255, 255, 255, h ? 110 : 40), 40);
        ImDrawList_AddCircle(dl, c, r, COL32(255, 255, 255, h ? 255 : 220), 40, (h ? 2.6f : 1.6f) * sc);
    }
#undef SHOW
    return active == MP_NONE ? hot : MP_NONE;
}

// --- Transform cursors -------------------------------------------------------------------------------------------

static void cursor_arrow(ImDrawList* dl, ImVec2_c from, ImVec2_c to, ImU32 col, float thick, float head) {
    float dx = to.x - from.x, dy = to.y - from.y, len = sqrtf(dx * dx + dy * dy);
    if (len < 1e-3f) return;
    dx /= len;
    dy /= len;
    ImVec2_c base = V2(to.x - dx * head, to.y - dy * head);
    ImDrawList_AddLine(dl, from, base, col, thick);
    ImDrawList_AddTriangleFilled(dl, to, V2(base.x - dy * head * 0.7f, base.y + dx * head * 0.7f),
                                 V2(base.x + dy * head * 0.7f, base.y - dx * head * 0.7f), col);
}

// An arc of radius r around (cx, cy) from angle a0 to a1, with heads at both ends (rotation).
static void cursor_arc(ImDrawList* dl, float cx, float cy, float r, float a0, float a1, ImU32 col, float thick, float head) {
    ImVec2_c pts[24];
    int n = 0;
    for (int k = 0; k < 24; k++) {
        float a = a0 + (a1 - a0) * (float)k / 23.0f;
        pts[n++] = V2(cx + cosf(a) * r, cy + sinf(a) * r);
    }
    ImDrawList_AddPolyline(dl, pts + 2, n - 4, col, thick, 0);
    cursor_arrow(dl, pts[3], pts[0], col, thick, head);
    cursor_arrow(dl, pts[n - 4], pts[n - 1], col, thick, head);
}

// Blender hides the cursor during G / R / S and draws what the mouse does: four arrows to move, a turn around the
// pivot to rotate, arrows pointing away from the pivot to scale (a circle of arrows for the trackball).
static void draw_transform_cursor(App* app, ImDrawList* dl, float mx, float my) {
    View3D* v = &app->view;
    float s = app->ui_scale;
    float px = mx, py = my;
    view3d_project(v, v->pivot, &px, &py);
    float ux = mx - px, uy = my - py, ul = sqrtf(ux * ux + uy * uy);
    if (ul < 1.0f) { ux = 1.0f; uy = 0.0f; ul = 1.0f; }
    ux /= ul;
    uy /= ul;
    for (int pass = 0; pass < 2; pass++) { // a dark outline under the white shape
        ImU32 col = pass == 0 ? COL32(0, 0, 0, 170) : COL32(255, 255, 255, 255);
        float t = (pass == 0 ? 3.6f : 1.6f) * s, head = (pass == 0 ? 6.5f : 5.0f) * s;
        if (v->modal == MODAL_GRAB) {
            static const float dirs[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
            for (int k = 0; k < 4; k++)
                cursor_arrow(dl, V2(mx + dirs[k][0] * 3 * s, my + dirs[k][1] * 3 * s),
                             V2(mx + dirs[k][0] * 13 * s, my + dirs[k][1] * 13 * s), col, t, head);
        } else if (v->modal == MODAL_SCALE) {
            cursor_arrow(dl, V2(mx + ux * 2 * s, my + uy * 2 * s), V2(mx + ux * 13 * s, my + uy * 13 * s), col, t, head);
            cursor_arrow(dl, V2(mx - ux * 2 * s, my - uy * 2 * s), V2(mx - ux * 13 * s, my - uy * 13 * s), col, t, head);
        } else if (v->trackball || v->plane >= 0) {
            ImDrawList_AddCircle(dl, V2(mx, my), 7 * s, col, 24, t);
            for (int k = 0; k < 4; k++) {
                float a = TL_PI * 0.5f * (float)k + TL_PI * 0.25f;
                cursor_arrow(dl, V2(mx + cosf(a) * 8 * s, my + sinf(a) * 8 * s), V2(mx + cosf(a) * 15 * s, my + sinf(a) * 15 * s),
                             col, t, head);
            }
        } else { // the turn around the pivot, through the mouse
            float r = ul > 30.0f * s ? ul : 30.0f * s, a = atan2f(uy, ux), span = 16.0f * s / r;
            float cx = mx - ux * r, cy = my - uy * r;
            cursor_arc(dl, cx, cy, r, a - span, a + span, col, t, head);
        }
    }
}

// Cursors like Blender's: the drawn transform cursor during G / R / S (and manipulator drags), and over a manipulator
// handle one that says it can be dragged (four arrows to move, a hand to rotate, diagonal arrows to scale).
static void viewport_cursor(App* app, int hot) {
    View3D* v = &app->view;
    ImVec2_c ms = ui_mouse_screen(); // the cursor on screen (the continuous grab keeps it in the view)
    float mx = ms.x, my = ms.y;
    if (!view3d_contains(v, mx, my)) return;
    if (v->modal != MODAL_NONE) {
        igSetMouseCursor(ImGuiMouseCursor_None);
        draw_transform_cursor(app, igGetForegroundDrawList_ViewportPtr(igGetMainViewport()), mx, my);
        return;
    }
    if (hot == MP_NONE || !app_view_mouse_free(app)) return;
    ModalMode mode = manip_part_mode((ManipPart)hot);
    igSetMouseCursor(mode == MODAL_ROTATE ? ImGuiMouseCursor_Hand
                     : mode == MODAL_SCALE ? ImGuiMouseCursor_ResizeNWSE
                                           : ImGuiMouseCursor_ResizeAll);
}

// ---------------------------------------------------------------------------
// The 3D view's side panel (N, ui_sidebar.c): Item, Tool and View (Blender's), and the tabs of the modes (Rig, Sculpt,
// Retopo) first when they apply.
// ---------------------------------------------------------------------------

// Item: the active object's transform (the active bone's in Pose Mode, the selection's median in Edit Mode).
static void side_item_tab(App* app) {
    Scene* s = &app->scene;
    Armature* pa = app->mode == MODE_POSE ? app_pose_armature(app) : NULL;
    if (pa && pa->active >= 0 && pa->active < pa->bone_count) {
        Bone* b = &pa->bones[pa->active];
        igSeparatorText(b->name);
        bool changed = false, done = false;
        prop_label(TR("Localização"));
        changed |= igDragFloat3("##bloc", &b->loc.x, 0.01f, 0.0f, 0.0f, "%.3f m", 0);
        done |= igIsItemDeactivatedAfterEdit();
        prop_label(TR("Rotação (quatérnio)"));
        changed |= igDragFloat4("##bquat", b->quat, 0.01f, -1.0f, 1.0f, "%.3f", 0);
        done |= igIsItemDeactivatedAfterEdit();
        prop_label(TR("Escala"));
        changed |= igDragFloat3("##bscale", &b->scale.x, 0.01f, 0.0f, 0.0f, "%.3f", 0);
        done |= igIsItemDeactivatedAfterEdit();
        if (changed) {
            armature_update(pa);
            scene_update_world(s);
        }
        if (done) {
            app_autokey_bones(app);
            undo_push(app, N_("Transformar osso"));
        }
        return;
    }
    if (s->active < 0 || s->active >= s->object_count) {
        igTextDisabled("%s", TR("Nenhum objeto ativo."));
        return;
    }
    Object* o = &s->objects[s->active];
    if (app_edit_mesh(app) && s->active == app->edit_object) { // Edit Mode: the selection's median, as Blender's Item tab
        vec3 median;
        igSeparatorText(TR("Vértices selecionados"));
        if (app_edit_median(app, &median)) {
            vec3 edited = median;
            prop_label(TR("Mediana"));
            if (igDragFloat3("##smedian", &edited.x, 0.01f, 0.0f, 0.0f, "%.3f m", 0))
                app_edit_translate_selected(app, v3_sub(edited, median));
            undo_after_edit(app, N_("Mover vértices"));
        } else {
            igTextDisabled("%s", TR("Nada selecionado."));
        }
    }
    igSeparatorText(o->name);
    const char* labels[3] = { N_("Localização"), N_("Rotação"), N_("Escala") };
    for (int g = 0; g < 3; g++) {
        int colors = ui_driven_push(app, s->active, "", g * 3, 3, NULL);
        prop_label(TR(labels[g]));
        if (g == 0) {
            igDragFloat3("##sloc", &o->loc.x, 0.01f, 0.0f, 0.0f, "%.3f m", 0);
        } else if (g == 1) {
            float deg[3] = { TL_RAD2DEG(o->rot.x), TL_RAD2DEG(o->rot.y), TL_RAD2DEG(o->rot.z) };
            if (igDragFloat3("##srot", deg, 0.5f, 0.0f, 0.0f, "%.1f°", 0))
                o->rot = v3(TL_DEG2RAD(deg[0]), TL_DEG2RAD(deg[1]), TL_DEG2RAD(deg[2]));
        } else {
            igDragFloat3("##sscale", &o->scale.x, 0.01f, 0.0f, 0.0f, "%.3f", 0);
        }
        if (igIsItemDeactivatedAfterEdit()) {
            app_autokey(app, s->active);
            undo_push(app, labels[g]);
        }
        if (colors) igPopStyleColor(colors);
    }
    vec3 bmin, bmax;
    object_world_bounds(s, o, &bmin, &bmax);
    vec3 dim = v3_sub(bmax, bmin);
    prop_label(TR("Dimensões"));
    igTextDisabled("%.3f  %.3f  %.3f m", dim.x > 0 ? dim.x : 0.0f, dim.y > 0 ? dim.y : 0.0f, dim.z > 0 ? dim.z : 0.0f);
}

// Tool: the active tool and the transform options (pivot, orientation, snapping, Auto Merge).
static void side_tool_tab(App* app) {
    Scene* s = &app->scene;
    const char* name;
    IconId icon;
    if (app->mode == MODE_SCULPT) {
        name = app_sculpt_tool_label(app);
        icon = ICON_SC_SCULPT;
    } else if (app_edit_mesh(app) && app->mesh_tool > MTOOL_NONE) {
        const MeshToolInfo* ti = mesh_tool_info(app->mesh_tool);
        name = ti->label;
        icon = (IconId)ti->icon;
    } else {
        int t = app->tool >= 0 && app->tool < TOOL_COUNT ? app->tool : 0;
        name = TOOL_NAMES[t];
        icon = TOOL_ICONS[t];
    }
    ImVec2_c p = igGetCursorScreenPos();
    float isz = icon_size_large(), sc = app->ui_scale;
    ImDrawList_AddRectFilled(igGetWindowDrawList(), p, V2(p.x + isz + 8 * sc, p.y + isz + 8 * sc), ui_toolbar_item_color(2), 4 * sc, 0);
    icon_draw(igGetWindowDrawList(), icon, p.x + 4 * sc, p.y + 4 * sc, isz, g_theme.text_on_sel);
    igDummy(V2(isz + 8 * sc, isz + 8 * sc));
    igSameLine(0, 8 * sc);
    igSetCursorPosY(igGetCursorPosY() + (isz + 8 * sc - igGetTextLineHeight()) * 0.5f);
    igTextUnformatted(TR(name), NULL);
    igSeparatorText(TR("Transformação"));
    prop_label(TR("Ponto de pivô"));
    if (igBeginCombo("##spivot", TR(pivot_point_name(s->pivot_point)), 0)) {
        pivot_menu_items(app);
        igEndCombo();
    }
    prop_label(TR("Orientação"));
    if (igBeginCombo("##sorient", TR(transform_orientation_name(s->orientation)), 0)) {
        orient_menu_items(app);
        igEndCombo();
    }
    igSeparatorText(TR("Encaixe"));
    igCheckbox(TR("Encaixar ao mover"), &s->snap.on);
    ui_tooltip(TR("Ctrl durante a transformação inverte"), KM_SNAP_TOGGLE);
    if (app_edit_mesh(app)) {
        igCheckbox(TR("Auto Merge"), &s->auto_merge);
        ui_tooltip(TR("Depois de mover, os vértices que ficam juntos se fundem"), -1);
    }
}

// View: the lens and the 3D cursor (Blender's View tab).
static void side_view_tab(App* app) {
    Scene* s = &app->scene;
    View3D* v = &app->view;
    igSeparatorText(TR("Vista"));
    float deg = TL_RAD2DEG(v->fov);
    prop_label(TR("Campo de visão"));
    if (igDragFloat("##sfov", &deg, 0.2f, 5.0f, 150.0f, "%.1f°", ImGuiSliderFlags_AlwaysClamp)) v->fov = TL_DEG2RAD(deg);
    prop_label(TR("Distância"));
    igDragFloat("##sdist", &v->dist, 0.05f, 0.01f, 1e5f, "%.2f m", ImGuiSliderFlags_AlwaysClamp);
    prop_label(TR("Alvo"));
    igDragFloat3("##starget", &v->target.x, 0.01f, 0.0f, 0.0f, "%.3f m", 0);
    igSeparatorText(TR("Cursor 3D"));
    prop_label(TR("Localização"));
    igDragFloat3("##scursor", &s->cursor.x, 0.01f, 0.0f, 0.0f, "%.3f m", 0);
    undo_after_edit(app, N_("Cursor 3D"));
    float rot[3] = { TL_RAD2DEG(s->cursor_rot.x), TL_RAD2DEG(s->cursor_rot.y), TL_RAD2DEG(s->cursor_rot.z) };
    prop_label(TR("Rotação"));
    if (igDragFloat3("##scursorrot", rot, 0.5f, 0.0f, 0.0f, "%.1f°", 0))
        s->cursor_rot = v3(TL_DEG2RAD(rot[0]), TL_DEG2RAD(rot[1]), TL_DEG2RAD(rot[2]));
    undo_after_edit(app, N_("Cursor 3D"));
}

// The tabs this view shows now, the modes' first: the panel opens on them.
static int view_side_tabs(App* app, UiSidebarTab* tabs) {
    Scene* s = &app->scene;
    int n = 0;
    if (app->mode == MODE_SCULPT) tabs[n++] = (UiSidebarTab){ SIDE_SCULPT, TR("Sculpt") };
    if (app->workspace == WS_RETOPO) tabs[n++] = (UiSidebarTab){ SIDE_RETOPO, TR("Retopo") };
    if (app->workspace == WS_LIGHTING) tabs[n++] = (UiSidebarTab){ SIDE_LIGHTING, TR("Iluminação") };
    if (app->mode == MODE_TEXTURE_PAINT) tabs[n++] = (UiSidebarTab){ SIDE_TEXPAINT, TR("Texturização") };
    int obj = app->mode == MODE_POSE ? app->edit_object : s->active;
    int idx[1];
    bool rig = app->mode == MODE_POSE || (obj >= 0 && obj < s->object_count &&
                                          (s->objects[obj].type == OBJ_ARMATURE || rig_props_of(s, obj, "", idx, 1) > 0));
    bool arm = obj >= 0 && obj < s->object_count && s->objects[obj].type == OBJ_ARMATURE;
    if (arm || app->workspace == WS_RIGGING) tabs[n++] = (UiSidebarTab){ SIDE_RIGPANEL, TR("Painel de rig") };
    if (rig) tabs[n++] = (UiSidebarTab){ SIDE_RIG, TR("Rig") };
    if (arm || app->workspace == WS_RIGGING) tabs[n++] = (UiSidebarTab){ SIDE_FACE, TR("Rosto") };
    tabs[n++] = (UiSidebarTab){ SIDE_ITEM, TR("Item") };
    tabs[n++] = (UiSidebarTab){ SIDE_TOOL, TR("Ferramenta") };
    tabs[n++] = (UiSidebarTab){ SIDE_VIEW, TR("Vista") };
    if (ui_script_has_panels()) tabs[n++] = (UiSidebarTab){ SIDE_SCRIPTS, TR("Scripts") };
    if (ui_posedrag_available(app)) tabs[n++] = (UiSidebarTab){ SIDE_POSEDRAG, TR("Pose por arrasto") }; // optional (Preferences > Animation)
    if (app->workspace == WS_LOOKDEV) tabs[n++] = (UiSidebarTab){ SIDE_LOOKDEV, TR("Lookdev") }; // I43
    return n;
}

static void draw_view_sidebar(App* app, float top) {
    View3D* v = &app->view;
    float sc = app->ui_scale;
    UiSidebarTab tabs[SIDE_TAB_COUNT];
    int n = view_side_tabs(app, tabs);
    // Sculpt Mode and the Retopology workspace keep their settings here: the panel opens on their tab once per entry
    int mode_tab = app->mode == MODE_SCULPT ? SIDE_SCULPT : app->workspace == WS_RETOPO ? SIDE_RETOPO
                 : app->workspace == WS_RIGGING ? SIDE_RIGPANEL : app->workspace == WS_LOOKDEV ? SIDE_LOOKDEV : -1;
    if (mode_tab < 0) v->side.opened_for = 0;
    else if (v->side.opened_for != mode_tab + 1) {
        v->side.open = true;
        v->side.tab = mode_tab;
        v->side.opened_for = mode_tab + 1;
    }
    v->side_cover = ui_sidebar_covered(&v->side, v->w);
    if (ui_sidebar_begin("vp_side", &v->side, v->x, top - 4 * sc, v->x + v->w, v->y + v->h - 6 * sc, tabs, n, KM_SIDEBAR)) {
        switch (v->side.tab) {
        case SIDE_SCULPT: ui_sculpt_sidebar_body(app); break;
        case SIDE_RETOPO: ui_retopo_sidebar_body(app); break;
        case SIDE_LIGHTING: ui_lighting_sidebar_body(app); break;
        case SIDE_TEXPAINT: ui_texpaint_sidebar_body(app); break;
        case SIDE_RIG: ui_rig_sidebar_body(app); break;
        case SIDE_RIGPANEL: ui_rig_panel_body(app); break;
        case SIDE_FACE: ui_face_sidebar_body(app); break;
        case SIDE_TOOL: side_tool_tab(app); break;
        case SIDE_VIEW: side_view_tab(app); break;
        case SIDE_SCRIPTS: ui_script_sidebar_body(app); break;
        case SIDE_POSEDRAG: ui_posedrag_sidebar_body(app); break;
        case SIDE_LOOKDEV: ui_lookdev_sidebar_body(app); break; // I43
        default: side_item_tab(app); break;
        }
    }
    ui_sidebar_end();
}

void ui_draw_viewport(App* app, ViewportRender* r, bool active) {
    View3D* v = &app->view;
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    ImDrawList* dl = ui_area_draw_list();
    ImGuiIO* io = igGetIO_Nil();
    bool rendered = v->shading == VP_RENDERED;
    OverlayVis vis = overlay_visibility(&v->ov, &v->shade, v->show_grid, v->show_bones, v->shading, v->xray,
                                        app->mode == MODE_EDIT && app->edit_object >= 0);
    ImDrawList_PushClipRect(dl, V2(v->x, v->y), V2(v->x + v->w, v->y + v->h), true); // stays in its area
    // Rendered: the renderer draws the image under the scene's overlays (renderer_draw); the text stays light.
    float top = draw_viewport_header(app) + 6 * sc;
    bool sculpting = app->mode == MODE_SCULPT;
    // A profile with a tool box strip (Maya's Tool Box, ui_strips.h): the toolbar of the active view goes there, out of
    // the view, and the other views don't draw one of their own.
    float box_x = 0, box_top = 0, box_bottom = 0;
    int box_columns = 1;
    bool has_box = !ui_in_float() && ui_strips_tool_box(app, &box_x, &box_top, &box_bottom, &box_columns);
    bool boxed = has_box && active;
    if (boxed) ui_toolbar_dock(box_x, box_top, box_bottom);
    else ui_toolbar_dock(v->x + 6 * sc, top, v->y + v->h - 8 * sc); // the shelves of this view, left to right
    if (!app->hide_toolbar && (boxed || !has_box)) { // T, as in Blender; Sculpt Mode has its brushes there
        s_toolbar_columns = boxed ? box_columns : 1;
        if (sculpting) ui_sculpt_toolbar(app);
        else if (app->mode == MODE_TEXTURE_PAINT) ui_texpaint_toolbar(app);
        else draw_toolbar(app);
        if (boxed) ui_strips_tool_box_drawn();
    }
    if (boxed || has_box) ui_toolbar_dock(v->x + 6 * sc, top, v->y + v->h - 8 * sc); // the view's other shelves stay in it
    ui_hs_draw_viewport(app, dl, top, active); // Hard Surface: its toolbar, Adjust Last Operation, previews
    ui_mesh_tool_draw(app, dl, active);        // the active Edit Mode tool's gizmo (every view, lit in the active one)
    ui_falloff_draw(app, dl);                  // MR-D: the falloff and the action center
    ui_mesh_tool_settings(app, top);
    ui_retopo_draw_viewport(app, dl, top, active); // Retopology: its tools bar, panel and previews
    ui_lighting_draw_viewport(app, dl, top, active); // Lighting: its tools, previews and HUD
    draw_view_sidebar(app, top); // the side panel (N): its tabs, or the "+" handle when closed
    ui_sculpt_viewport(app, dl, active); // the brush cursor, the gestures and modals
    ui_texpaint_viewport(app, dl, active); // the Texture Paint brush circle, the stencil, drops from the shelf
    ui_draw_anim_overlays(app, dl);
    ui_av_viewport(app); // AN-D: the 2D drawing toolbar in the view (only with the tool on)
    ui_rigphys_overlays(app, dl); // the capsules and the muscle / fat regions (ui_rigphys.c)
    ui_boxcut_overlay(app, dl);

    // Top-left, right of the toolbar: view name and active object, as in Blender's text info overlay.
    char line1[96], line2[128];
    const char* projection = v->ortho ? TR("Ortográfica") : TR("Perspectiva");
    if (v->view_name) snprintf(line1, sizeof line1, "%s %s", TR(v->view_name), projection);
    else snprintf(line1, sizeof line1, TR("%s do Usuário"), projection);
    const char* active_name = (s->active >= 0 && s->active < s->object_count) ? s->objects[s->active].name : "";
    snprintf(line2, sizeof line2, "(%d) Collection | %s", s->frame_current, active_name);
    float lh = igGetTextLineHeight(), tx = fmaxf(v->x + 14 * sc, ui_toolbar_dock_x() + 4 * sc); // right of the shelves
    ImU32 text_col = rendered ? COL32(230, 230, 230, 255) : g_theme.viewport_text;
    int line = 0;
    if (vis.text_info) { // the Text Info overlay
        ImDrawList_AddText_Vec2(dl, V2(tx, top), text_col, line1, NULL);
        ImDrawList_AddText_Vec2(dl, V2(tx, top + lh + 2 * sc), text_col, line2, NULL);
        line = 2;
    }
    if (vis.stats) line = ui_viewport_stats(app, dl, tx, top, line, text_col); // the Statistics overlay
    if (rendered) {
        char line3[256];
        RenderStatus vst = { 0 };
        float bar = -1.0f; // a progress bar under the line (the kernels compiling)
        if (r->gpu) gpu_render_get_status(r->gpu, &vst);
        if (r->error[0]) snprintf(line3, sizeof line3, TR("Render: %s"), TR(r->error));
        else if (r->rt) { // the Real-Time engine: its GPU time and shading resolution
            RtStats rst;
            rt_view_stats(r->rt, &rst);
            if (rst.compiling && rst.fallback)
                snprintf(line3, sizeof line3, "%s", TR("Tempo real: compilando o shader com nodes (materiais simplificados)"));
            else if (rst.compiling) snprintf(line3, sizeof line3, "%s", TR("Tempo real: compilando o shader..."));
            else { // and the upscaler that made the image: DLSS asked for and not running says why (the TSR runs then)
                const DlssSettings* ds = &app->scene.render.dlss[RENDER_ENGINE_REALTIME];
                const char* up = "TSR";
                const char* why = "";
                if (r->dlss_rt && dlss_rt_error(r->dlss_rt)[0]) why = dlss_rt_error(r->dlss_rt);
                else if (r->dlss_rt && dlss_rt_evaluations(r->dlss_rt) > 0)
                    up = dlss_rt_mode(r->dlss_rt) == DLSS_MODE_RR ? "DLSS Ray Reconstruction" : "DLSS Super Resolution";
                else if (!r->dlss_rt && (ds->viewport == DLSS_RT_SR || ds->viewport == DLSS_RT_RR)) why = dlss_status();
                int n = snprintf(line3, sizeof line3, TR("Tempo real: %.1f ms de GPU, %d x %d -> %d x %d (%s)"), rst.gpu_ms,
                                 rst.internal_w, rst.internal_h, r->w, r->h, up);
                if (why[0] && n > 0 && n < (int)sizeof line3)
                    snprintf(line3 + n, sizeof line3 - (size_t)n, TR("; sem DLSS: %s"), TR(why));
            }
        } else if (vst.compiling) { // the kernel this view needs is still compiling: how far the compiles got
            TaskInfo pt;
            if (task_get(app->pipe_task, &pt) && pt.progress >= 0.0f) {
                bar = pt.progress;
                snprintf(line3, sizeof line3, TR("Compilando os kernels da GPU: %.0f%% (%s)"), pt.progress * 100.0f,
                         pt.detail);
            } else snprintf(line3, sizeof line3, "%s", TR("Compilando o kernel da GPU (só na primeira vez)..."));
        } else if (vst.simplified) { // an image at once: the materials as their constant Principled until the kernel is in
            char left[32];
            task_format_remaining(vst.kernel_left, left, sizeof left);
            bar = vst.kernel_fraction;
            snprintf(line3, sizeof line3, TR("Amostra %d / %d, materiais simplificados enquanto o kernel da cena compila: %.0f%%, falta %s"),
                     r->image_samples, app->preview_samples, vst.kernel_fraction * 100.0f, left[0] ? left : "?");
        } else if (app_render_running(app)) snprintf(line3, sizeof line3, "%s", TR("Render: pausado durante a renderização final"));
        else if (r->dlss) // DLSS on the path tracer: its input and output sizes and GPU time
            snprintf(line3, sizeof line3, TR("Amostra %d / %d, %s %d x %d -> %d x %d, %.1f ms de GPU"), r->image_samples,
                     app->preview_samples, dlss_view_used_dlss(r->dlss) ? "DLSS Ray Reconstruction" : TR("DLSS (passthrough)"),
                     r->dlss_cam.width, r->dlss_cam.height, r->w, r->h, dlss_view_gpu_ms(r->dlss));
        else if (r->den_shown) // Open Image Denoise while it renders (viewport_denoise.h)
            snprintf(line3, sizeof line3, TR("Amostra %d / %d, denoiser OIDN (%s, %.0f ms)%s"), r->image_samples,
                     app->preview_samples, denoise_device_name(), r->vden.last_seconds * 1000.0,
                     r->divider > 1 ? TR(", pixels grandes") : "");
        else if (r->divider > 1) snprintf(line3, sizeof line3, TR("Prévia (pixels de %d)"), r->divider);
        else {
            // a Pixel Size above 1 (Preferences) said on the image: it is why the view is softer than with DLSS
            int ps = vp_pixel_size(app->prefs.pixel_size, app->dpi_scale, app->gpu_dev_ok);
            char low[96] = "";
            if (app->gpu_dev_ok && ps > 1) snprintf(low, sizeof low, TR(", 1/%d da resolução (Preferências > Viewport)"), ps);
            snprintf(line3, sizeof line3, TR("Amostra %d / %d%s"), r->image_samples, app->preview_samples,
                     !app->gpu_dev_ok ? TR(" (CPU, 1/3 da resolução)") : vst.fallback ? TR(" (kernel genérico enquanto o da cena compila)") : low);
        }
        ImDrawList_AddText_Vec2(dl, V2(tx, top + line++ * (lh + 2 * sc)), text_col, line3, NULL);
        if (bar >= 0.0f) {
            float by = top + (float)line * (lh + 2 * sc) + 2 * sc, bw = 220.0f * sc, bh = 5.0f * sc;
            ImDrawList_AddRectFilled(dl, V2(tx, by), V2(tx + bw, by + bh), COL32(0, 0, 0, 120), bh * 0.5f, 0);
            ImDrawList_AddRectFilled(dl, V2(tx, by), V2(tx + bw * bar, by + bh), g_theme.sel, bh * 0.5f, 0);
            line++;
        }
    }
    if (v->shading == VP_MATERIAL && renderer_matpreview_waiting(&app->renderer, v)) // its materials' pipeline compiling
        ImDrawList_AddText_Vec2(dl, V2(tx, top + line++ * (lh + 2 * sc)), text_col,
                                TR("Prévia do material: compilando os materiais (só na primeira vez)..."), NULL);
    if (app->prefs.show_fps) {
        char fps[32];
        snprintf(fps, sizeof fps, "%.0f FPS", app->fps);
        ImDrawList_AddText_Vec2(dl, V2(tx, top + line * (lh + 2 * sc)), text_col, fps, NULL);
    }

    // Camera view (ui_camera.c): passepartout, frame, composition guides, safe areas, name, the depth of field; the focus
    // handle of a camera with depth of field
    ui_camera_view_overlay(app, dl, &vis);
    // The 3D cursor, like Blender's: a red and white dashed ring with a crosshair broken at the center.
    float cux, cuy;
    if (vis.cursor && view3d_project(v, s->cursor, &cux, &cuy) && view3d_contains(v, cux, cuy)) {
        float r = 10.0f * sc;
        for (int k = 0; k < 16; k++) {
            float a0 = 2.0f * TL_PI * (float)k / 16.0f, a1 = 2.0f * TL_PI * (float)(k + 1) / 16.0f;
            ImVec2_c pts[5];
            for (int j = 0; j < 5; j++) {
                float a = a0 + (a1 - a0) * (float)j / 4.0f;
                pts[j] = V2(cux + cosf(a) * r, cuy + sinf(a) * r);
            }
            ImDrawList_AddPolyline(dl, pts, 5, k & 1 ? COL32(255, 255, 255, 255) : COL32(230, 40, 40, 255), 2.0f * sc, 0);
        }
        static const float dirs[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
        for (int k = 0; k < 4; k++) {
            ImVec2_c a = V2(cux + dirs[k][0] * r * 0.45f, cuy + dirs[k][1] * r * 0.45f);
            ImVec2_c b = V2(cux + dirs[k][0] * r * 1.75f, cuy + dirs[k][1] * r * 1.75f);
            ImDrawList_AddLine(dl, a, b, COL32(0, 0, 0, 230), 1.4f * sc);
        }
    }

    ui_viewport_origins(app, dl, &vis);  // the Origins overlays
    if (vis.extras) ui_rigidbody_viewport(app, v, dl); // collision shapes / contacts (rigid body world)
    ui_object_gizmos(app, dl, active);   // light size / spot / camera lens handles (the Gizmos popover)
    int hot_handle = draw_manipulator(app, dl);
    if (active) viewport_cursor(app, hot_handle);

    // Armature overlays: bone names and axes (Data > Viewport Display), on screen.
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        const Armature* a = object_armature_c(s, o);
        if (!o->visible || !a || (!a->show_names && !a->show_axes)) continue;
        bool edit = app->mode == MODE_EDIT && i == app->edit_object;
        mat4 obj = object_matrix(o);
        for (int b = 0; b < a->bone_count; b++) {
            const Bone* bone = &a->bones[b];
            if (!armature_bone_visible(a, b)) continue;
            mat4 bm = mat4_mul(obj, edit ? bone->rest : bone->pose);
            float len = bone->length;
            if (a->show_axes) {
                float hx, hy;
                if (!view3d_project(v, v3(bm.m[12], bm.m[13], bm.m[14]), &hx, &hy)) continue;
                for (int k = 0; k < 3; k++) {
                    vec3 tip = mat4_mul_point(bm, v3(k == 0 ? 0.25f * len : 0.0f, k == 1 ? 0.25f * len : 0.0f, k == 2 ? 0.25f * len : 0.0f));
                    float tx, ty;
                    if (!view3d_project(v, tip, &tx, &ty)) continue;
                    const float* c = AXIS_COLORS[k];
                    ImDrawList_AddLine(dl, V2(hx, hy), V2(tx, ty), COL32(c[0] * 255, c[1] * 255, c[2] * 255, 230), 1.5f * sc);
                }
            }
            if (a->show_names) {
                float nx, ny;
                if (view3d_project(v, mat4_mul_point(bm, v3(0, 0.5f * len, 0)), &nx, &ny))
                    ImDrawList_AddText_Vec2(dl, V2(nx + 4.0f * sc, ny - igGetTextLineHeight() * 0.5f), g_theme.viewport_text,
                                            bone->name, NULL);
            }
        }
    }

    ui_autorig_viewport(app, dl); // the modules of a meta-rig in Edit Mode
    ui_face_viewport(app, dl);    // the face markers being placed (face_rig.h)
    ui_posedrag_viewport(app, dl); // the handles of the optional Pose by dragging tool (ui_pose_drag.c); nothing when it is off
    if (active) ui_merge_viewport(app, dl); // the merge tools' marks, Adjust Last Operation

    ui_hair_viewport(app, dl, active); // the grooming brush's circle
    ui_gpencil_viewport(app, dl, active); // Grease Pencil's pencil and eraser circle
    // Weight Paint brush: its circle (radius) and, inside, the strength.
    if ((app->mode == MODE_WEIGHT_PAINT || app->mode == MODE_VERTEX_PAINT) && active) {
        ImVec2_c c = app->brush_modal ? V2(app->brush_modal_x, io->MousePos.y) : io->MousePos;
        bool vp = app->mode == MODE_VERTEX_PAINT;
        if (app->brush_modal || (view3d_contains(v, c.x, c.y) && app_view_mouse_free(app))) {
            float r = (vp ? app->vbrush.radius : app->brush.radius) * sc;
            float str = vp ? app->vbrush.strength : app->brush.strength;
            if (app->brush_modal == 1) c.x = app->brush_modal_x; // F: the circle stays, the mouse sizes it
            ImDrawList_AddCircle(dl, c, r, COL32(255, 255, 255, 200), 64, 1.5f * sc);
            ImDrawList_AddCircle(dl, c, r * clampf(str, 0.0f, 1.0f), COL32(255, 255, 255, 70), 64, 1.0f * sc);
        }
    }

    // Box selection rectangle
    if (app->box_active && active) {
        ui_select_box(dl, V2(app->box_x0, app->box_y0), io->MousePos);
    }
    // The lasso being drawn (white over a dark outline, closed back to its start), and the cross of B and the lasso
    // while they wait for the drag
    if (((app->lasso_modal && app->lmb_pending) || app->lasso_rmb) && app->lasso_n > 1 && active) {
        for (int pass = 0; pass < 2; pass++) {
            ImU32 col = pass ? COL32(255, 255, 255, 220) : COL32(0, 0, 0, 160);
            float th = (pass ? 1.0f : 3.0f) * sc;
            for (int i = 0; i < app->lasso_n; i++) {
                const float* a = app->lasso_pts[i];
                const float* b = app->lasso_pts[(i + 1) % app->lasso_n];
                ImDrawList_AddLine(dl, V2(a[0], a[1]), V2(b[0], b[1]), col, th);
            }
        }
    }
    if ((app->box_modal || app->lasso_modal) && !app->lmb_pending && active && view3d_contains(v, io->MousePos.x, io->MousePos.y)) {
        ImVec2_c m = io->MousePos;
        float arm = 14.0f * sc;
        ImDrawList_AddLine(dl, V2(m.x - arm, m.y), V2(m.x + arm, m.y), COL32(255, 255, 255, 200), 1.0f * sc);
        ImDrawList_AddLine(dl, V2(m.x, m.y - arm), V2(m.x, m.y + arm), COL32(255, 255, 255, 200), 1.0f * sc);
    }
    // Circle selection (C): the brush circle, white over a dark outline as in Blender
    if (app->circle_on && active && view3d_contains(v, io->MousePos.x, io->MousePos.y)) {
        float r = input_circle_radius(app);
        ImDrawList_AddCircle(dl, io->MousePos, r + 1.0f * sc, COL32(0, 0, 0, 160), 64, 1.0f * sc);
        ImDrawList_AddCircle(dl, io->MousePos, r, COL32(255, 255, 255, 220), 64, 1.0f * sc);
    }

    // Modal operator header (G/R/S, walk navigation)
    if ((v->modal != MODAL_NONE || ((app->walking || app_merge_modal_running(app)) && active) ||
         (app_hs_modal_active(app) && active)) && v->header[0]) {
        ImVec2_c ts = igCalcTextSize(v->header, NULL, false, -1.0f);
        float x = v->x + (v->w - ts.x) * 0.5f, y = v->y + 10 * sc;
        ImDrawList_AddRectFilled(dl, V2(x - 10 * sc, y - 5 * sc), V2(x + ts.x + 10 * sc, y + ts.y + 5 * sc),
                                 COL32(20, 20, 20, 210), 5.0f * sc, 0);
        ImDrawList_AddText_Vec2(dl, V2(x, y), COL32(255, 255, 255, 255), v->header, NULL);
    }
    // The modeling modals' HUD (revisão da modelagem): the value beside the mouse, discreet, with what is typed
    if (active && app_hs_modal_active(app) && view3d_contains(v, io->MousePos.x, io->MousePos.y)) {
        char hud[96];
        if (app_hs_hud(app, hud, sizeof hud)) {
            ImVec2_c ts = igCalcTextSize(hud, NULL, false, -1.0f);
            float x = io->MousePos.x + 18 * sc, y = io->MousePos.y + 14 * sc;
            if (x + ts.x + 8 * sc > v->x + v->w) x = io->MousePos.x - 18 * sc - ts.x; // never out of the view
            if (y + ts.y + 6 * sc > v->y + v->h) y = io->MousePos.y - 14 * sc - ts.y;
            ImDrawList_AddRectFilled(dl, V2(x - 6 * sc, y - 3 * sc), V2(x + ts.x + 6 * sc, y + ts.y + 3 * sc), COL32(20, 20, 20, 170),
                                     4.0f * sc, 0);
            ImDrawList_AddText_Vec2(dl, V2(x, y), COL32(255, 255, 255, 235), hud, NULL);
        }
    }
    if (app->walking && active) { // a crosshair in the middle: where the walk looks
        float cx = v->x + v->w * 0.5f, cy = v->y + v->h * 0.5f, r = 6.0f * sc;
        ImDrawList_AddLine(dl, V2(cx - r, cy), V2(cx + r, cy), COL32(255, 255, 255, 200), 1.5f * sc);
        ImDrawList_AddLine(dl, V2(cx, cy - r), V2(cx, cy + r), COL32(255, 255, 255, 200), 1.5f * sc);
    }
    if (v->modal != MODAL_NONE && v->header[0]) {

        // Plane constraint (Shift+X/Y/Z): the lines of its two axes through the pivot
        for (int k = 1; v->plane >= 0 && k <= 2; k++) {
            int ax = (v->plane + k) % 3;
            vec3 a = v->orient[ax];
            float len = v->dist * 3.0f, x0, y0, x1, y1;
            if (view3d_project(v, v3_sub(v->pivot, v3_scale(a, len)), &x0, &y0) &&
                view3d_project(v, v3_add(v->pivot, v3_scale(a, len)), &x1, &y1)) {
                const float* c = AXIS_COLORS[ax];
                ImDrawList_AddLine(dl, V2(x0, y0), V2(x1, y1), COL32(c[0] * 255, c[1] * 255, c[2] * 255, 230), 1.5f * sc);
            }
        }
        // Axis constraint line through the pivot
        if (v->axis >= 0) {
            static const float custom_color[3] = { 0.9f, 0.9f, 0.9f };
            vec3 a = v->axis == AXIS_CUSTOM ? v->custom_axis : v->orient[v->axis];
            float len = v->dist * 3.0f, x0, y0, x1, y1;
            if (view3d_project(v, v3_sub(v->pivot, v3_scale(a, len)), &x0, &y0) &&
                view3d_project(v, v3_add(v->pivot, v3_scale(a, len)), &x1, &y1)) {
                const float* c = v->axis == AXIS_CUSTOM ? custom_color : AXIS_COLORS[v->axis];
                ImDrawList_AddLine(dl, V2(x0, y0), V2(x1, y1), COL32(c[0] * 255, c[1] * 255, c[2] * 255, 230), 1.5f * sc);
            }
        }
        // Dashed-looking guide from the pivot to the mouse for rotate/scale
        if (v->modal != MODAL_GRAB && v->manip.part < 0) {
            float px, py;
            if (view3d_project(v, v->pivot, &px, &py))
                ImDrawList_AddLine(dl, V2(px, py), io->MousePos, COL32(0, 0, 0, 160), 1.0f);
        }
    }

    // Navigation gizmo (the Gizmos popover's Navigate)
    if (!gizmo_visibility(&v->gz, 0).navigate) {
        ImDrawList_PopClipRect(dl);
        return;
    }
    float cx, cy, radius, ball_r;
    GizmoBall balls[6];
    gizmo_geometry(app, &cx, &cy, &radius, &ball_r, balls);
    float hx = io->MousePos.x - cx, hy = io->MousePos.y - cy;
    bool hovered = hx * hx + hy * hy <= (radius + ball_r) * (radius + ball_r) && view3d_contains(v, io->MousePos.x, io->MousePos.y);
    if (hovered) ImDrawList_AddCircleFilled(dl, V2(cx, cy), radius + ball_r + 2 * sc, COL32(255, 255, 255, 28), 48);
    // Painter's order: farthest first.
    int order[6] = { 0, 1, 2, 3, 4, 5 };
    for (int i = 0; i < 6; i++)
        for (int j = i + 1; j < 6; j++)
            if (balls[order[j]].depth > balls[order[i]].depth) { int t = order[i]; order[i] = order[j]; order[j] = t; }
    static const char* names[3] = { "X", "Y", "Z" };
    for (int k = 0; k < 6; k++) {
        GizmoBall* b = &balls[order[k]];
        const float* c = AXIS_COLORS[b->axis];
        ImU32 col = COL32(c[0] * 255, c[1] * 255, c[2] * 255, 255);
        if (b->positive) {
            ImDrawList_AddLine(dl, V2(cx, cy), V2(b->x, b->y), col, 2.0f * sc);
            ImDrawList_AddCircleFilled(dl, V2(b->x, b->y), ball_r, col, 20);
            ImVec2_c ts = igCalcTextSize(names[b->axis], NULL, false, -1.0f);
            ImDrawList_AddText_Vec2(dl, V2(b->x - ts.x * 0.5f, b->y - ts.y * 0.5f), COL32(20, 20, 20, 255), names[b->axis], NULL);
        } else {
            ImDrawList_AddCircleFilled(dl, V2(b->x, b->y), ball_r, COL32(c[0] * 120, c[1] * 120, c[2] * 120, 200), 20);
            ImDrawList_AddCircle(dl, V2(b->x, b->y), ball_r, col, 20, 1.0f * sc);
        }
    }

    // Zoom, pan, camera and perspective buttons
    bool in_view = view3d_contains(v, io->MousePos.x, io->MousePos.y) && app_view_mouse_free(app);
    int hot = in_view ? nav_button_at(app, cx, cy, radius, io->MousePos.x, io->MousePos.y) : -1;
    for (int i = 0; i < NAV_BUTTON_COUNT; i++) {
        float bx, by, br;
        nav_button_pos(app, cx, cy, radius, i, &bx, &by, &br);
        bool on = (i == 0 && v->nav == NAV_ZOOM) || (i == 1 && v->nav == NAV_PAN) || (i == 2 && v->camera_view) ||
                  (i == 3 && v->ortho);
        ImU32 bg = on ? theme_with_alpha(g_theme.sel, 0.85f) : COL32(0, 0, 0, hot == i ? 110 : 60);
        ImDrawList_AddCircleFilled(dl, V2(bx, by), br, bg, 24);
        IconId icon = (i == 3 && v->ortho) ? ICON_GRID : NAV_BUTTON_ICONS[i];
        float isz = icon_size();
        icon_draw_centered(dl, icon, bx - br, by - br, bx + br, by + br, isz, COL32(230, 230, 230, 255));
    }
    if (hot >= 0 && app->prefs.tooltips) {
        const char* sc_text = NAV_BUTTON_ACTIONS[hot] >= 0 ? ui_shortcut(app, NAV_BUTTON_ACTIONS[hot]) : "";
        if (sc_text[0] && app->prefs.tooltip_shortcuts) igSetTooltip(TR("%s\nAtalho: %s"), TR(NAV_BUTTON_TIPS[hot]), sc_text);
        else igSetTooltip("%s", TR(NAV_BUTTON_TIPS[hot]));
    }
    ImDrawList_PopClipRect(dl);
}

// ---------------------------------------------------------------------------
// Popups
// ---------------------------------------------------------------------------

static void draw_popups(App* app) {
    // F2: Blender's Rename Active Item, a name field at the mouse (Enter confirms, Esc or a click outside cancels).
    static char rename_buf[64];
    if (app->open_rename) {
        snprintf(rename_buf, sizeof rename_buf, "%s", app->rename.name);
        igOpenPopup_Str("rename_popup", ImGuiPopupFlags_None);
        app->open_rename = false;
    }
    if (igBeginPopup("rename_popup", 0)) {
        static const IconId icons[4] = { ICON_NONE, ICON_OBJECT, ICON_BONE, ICON_EDITOR_NODE };
        static const char* titles[4] = { "", N_("Renomear objeto"), N_("Renomear osso"), N_("Renomear node") };
        int k = app->rename.kind >= 0 && app->rename.kind < 4 ? app->rename.kind : 0;
        ui_icon(icons[k], g_theme.icon);
        igSameLine(0.0f, 6.0f * app->ui_scale);
        igTextUnformatted(TR(titles[k]), NULL);
        igSetNextItemWidth(260.0f * app->ui_scale);
        if (igIsWindowAppearing()) igSetKeyboardFocusHere(0);
        if (igInputText("##rename", rename_buf, sizeof rename_buf,
                        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll, NULL, NULL)) {
            app_rename_apply(app, &app->rename, rename_buf);
            igCloseCurrentPopup();
        }
        if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) igCloseCurrentPopup();
        igEndPopup();
    }

    ui_sculpt_popups(app); // Ctrl+Tab (modes), A (mask), W (face sets), the Mesh Filter menu
    ui_texpaint_dialogs(app); // Texturing: export, new project, bake, save to the library
    // Shift+S: Blender's Snap menu, the 3D cursor and the selection.
    if (app->open_snap_menu) {
        igOpenPopup_Str("snap_menu", ImGuiPopupFlags_None);
        app->open_snap_menu = false;
    }
    if (igBeginPopup("snap_menu", 0)) {
        igSeparatorText(TR("Encaixar"));
        ui_menu_run(app, UIMENU_SNAP);
        igEndPopup();
    }
    // . and , : the pivot point and the transform orientation at the mouse (Blender's pies).
    if (app->open_pivot_menu) {
        igOpenPopup_Str("pivot_menu", ImGuiPopupFlags_None);
        app->open_pivot_menu = false;
    }
    if (igBeginPopup("pivot_menu", 0)) {
        igSeparatorText(TR("Ponto de pivô"));
        pivot_menu_items(app);
        igEndPopup();
    }
    if (app->open_orient_menu) {
        igOpenPopup_Str("orient_menu", ImGuiPopupFlags_None);
        app->open_orient_menu = false;
    }
    if (igBeginPopup("orient_menu", 0)) {
        igSeparatorText(TR("Orientação da transformação"));
        orient_menu_items(app);
        igEndPopup();
    }
    ui_curve_popups(app); // V and X in a curve's Edit Mode
    // Ctrl+E (Edge menu: seams) and U (UV menu) in a mesh's Edit Mode.
    if (app->open_edge_menu) {
        igOpenPopup_Str("edge_menu", ImGuiPopupFlags_None);
        app->open_edge_menu = false;
    }
    if (igBeginPopup("edge_menu", 0)) {
        igSeparatorText(TR("Aresta"));
        ui_menu_run(app, UIMENU_EDGE);
        igEndPopup();
    }
    // K: Blender's Insert Keyframe menu (which channels) on the active layer.
    if (app->open_key_menu) {
        igOpenPopup_Str("key_menu", ImGuiPopupFlags_None);
        app->open_key_menu = false;
    }
    if (igBeginPopup("key_menu", 0)) {
        ui_menu_run(app, UIMENU_KEY);
        igEndPopup();
    }
    if (app->open_uv_menu) {
        igOpenPopup_Str("uv_menu", ImGuiPopupFlags_None);
        app->open_uv_menu = false;
    }
    if (igBeginPopup("uv_menu", 0)) {
        igSeparatorText(TR("UV"));
        ui_uv_menu_items(app);
        igEndPopup();
    }
    ui_merge_draw(app); // M: the Merge menu
    ui_collections_draw(app); // M / Shift+M in Object Mode: Move / Link to Collection
    ui_shading_pie(app); // Z: the shading pie
    ui_marking_menu_draw(app); // the profile's marking menus (ui_marking_menu.c)
    ui_hotbox_draw(app);       // MI18: the profile's Hotbox, while its key is held (ui_hotbox.c)

    if (app->open_add_menu) {
        igOpenPopup_Str("add_menu", ImGuiPopupFlags_None);
        app->open_add_menu = false;
    }
    if (igBeginPopup("add_menu", 0)) {
        igSeparatorText(TR("Adicionar"));
        ui_menu_run(app, UIMENU_ADD);
        igEndPopup();
    }

    // Right click in the viewport: Blender's Object / Edit Mode context menu.
    if (app->open_context_menu) {
        igOpenPopup_Str("context_menu", ImGuiPopupFlags_None);
        app->open_context_menu = false;
    }
    // Ctrl+P / Alt+P: Blender's Set Parent To and Clear Parent menus (bones in an armature's Edit Mode).
    if (app->open_parent_menu) {
        igOpenPopup_Str("parent_menu", ImGuiPopupFlags_None);
        app->open_parent_menu = false;
    }
    if (app->open_clear_parent_menu) {
        igOpenPopup_Str("clear_parent_menu", ImGuiPopupFlags_None);
        app->open_clear_parent_menu = false;
    }
    if (app->open_apply_menu) { // Ctrl+A: Blender's Apply menu
        igOpenPopup_Str("apply_menu", ImGuiPopupFlags_None);
        app->open_apply_menu = false;
    }
    if (igBeginPopup("apply_menu", 0)) {
        igSeparatorText(TR("Aplicar"));
        ui_vp_apply_items(app);
        igEndPopup();
    }
    if (igBeginPopup("parent_menu", 0)) {
        Scene* s = &app->scene;
        if (app_edit_armature(app)) {
            igSeparatorText(TR("Definir osso pai"));
            if (ui_menu_item(ICON_NONE, TR("Conectado"), -1, false, true)) app_bone_parent_set(app, true);
            if (ui_menu_item(ICON_NONE, TR("Manter deslocamento"), -1, false, true)) app_bone_parent_set(app, false);
        } else {
            const Armature* a = s->active >= 0 && s->active < s->object_count ? object_armature_c(s, &s->objects[s->active]) : NULL;
            ParentArmMenu arm_menu = parent_arm_menu(s); // easy_flow.h
            igSeparatorText(TR("Definir pai para"));
            if (ui_menu_item(ICON_OBJECT, TR("Objeto"), -1, false, true)) app_parent_set(app, PARENT_OP_OBJECT);
            if (ui_menu_item(ICON_OBJECT, TR("Objeto (manter transformação)"), -1, false, true)) app_parent_set(app, PARENT_OP_KEEP);
            if (ui_menu_item(ICON_OBJECT, TR("Objeto (sem inverso)"), -1, false, true)) app_parent_set(app, PARENT_OP_NO_INVERSE);
            if (arm_menu != PARENT_ARM_HIDDEN) {
                bool on = arm_menu == PARENT_ARM_ENABLED;
                igSeparator();
                if (a && ui_menu_item(ICON_BONE, TR("Osso"), -1, false, a->active >= 0)) app_parent_set(app, PARENT_OP_BONE);
                igSeparatorText(TR("Deformar com armature"));
                // a line, not a tooltip: touch screens have no hover
                if (!on) igTextDisabled("%s", TR("Selecione a malha e por último a armature"));
                if (ui_menu_item(ICON_ARMATURE, TR("Com grupos vazios"), -1, false, on)) app_parent_set(app, PARENT_OP_ARM_NAME);
                if (ui_menu_item(ICON_ARMATURE, TR("Com pesos de envelope"), -1, false, on)) app_parent_set(app, PARENT_OP_ARM_ENVELOPE);
                if (ui_menu_item(ICON_ARMATURE, TR("Com pesos automáticos"), -1, false, on)) app_parent_set(app, PARENT_OP_ARM_AUTO);
                if (ui_menu_item(ICON_ARMATURE, TR("Com voxel bind"), -1, false, on)) app_parent_set(app, PARENT_OP_ARM_VOXEL);
            }
        }
        igEndPopup();
    }
    if (igBeginPopup("clear_parent_menu", 0)) {
        if (app_edit_armature(app)) {
            igSeparatorText(TR("Limpar osso pai"));
            if (ui_menu_item(ICON_NONE, TR("Limpar pai"), -1, false, true)) app_bone_parent_clear(app, false);
            if (ui_menu_item(ICON_NONE, TR("Desconectar osso"), -1, false, true)) app_bone_parent_clear(app, true);
        } else {
            igSeparatorText(TR("Limpar pai"));
            if (ui_menu_item(ICON_NONE, TR("Limpar pai"), -1, false, true)) app_parent_clear(app, PARENT_CLEAR);
            if (ui_menu_item(ICON_NONE, TR("Limpar e manter transformação"), -1, false, true)) app_parent_clear(app, PARENT_CLEAR_KEEP);
            if (ui_menu_item(ICON_NONE, TR("Limpar inverso do pai"), -1, false, true)) app_parent_clear(app, PARENT_CLEAR_INVERSE);
        }
        igEndPopup();
    }

    ui_gpencil_popups(app);
    if (igBeginPopup("context_menu", 0)) {
        Scene* s = &app->scene;
        bool any = scene_selected_count(s) > 0;
        if (app->mode == MODE_PAINT_GPENCIL || app->mode == MODE_EDIT_GPENCIL) {
            ui_gpencil_context_menu(app);
        } else if (app_edit_armature(app)) {
            igSeparatorText(TR("Armature"));
            if (ui_menu_item(ICON_BONE, TR("Adicionar osso"), KM_ADD_MENU, false, true)) app_bone_add(app);
            if (ui_menu_item(ICON_TOOL_EXTRUDE, TR("Extrudar"), KM_EXTRUDE, false, true)) app_extrude(app);
            if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), KM_EDIT_DUPLICATE, false, true)) app_edit_duplicate(app);
            if (ui_menu_item(ICON_TRASH, TR("Excluir ossos"), KM_DELETE, false, true)) app_delete_selected(app);
            igSeparator();
            if (ui_menu_item(ICON_NONE, TR("Definir osso pai..."), KM_BONE_PARENT_SET, false, true)) app->open_parent_menu = true;
            if (ui_menu_item(ICON_NONE, TR("Limpar osso pai..."), KM_BONE_PARENT_CLEAR, false, true))
                app->open_clear_parent_menu = true;
            ui_armature_mirror_menu_items(app);
        } else if (app->mode == MODE_POSE) {
            igSeparatorText(TR("Pose"));
            if (ui_menu_item(ICON_KEYFRAME_FILLED, TR("Inserir keyframe"), KM_POSE_INSERT_KEY, false, true)) app_insert_keyframe(app);
            if (ui_menu_item(ICON_KEYFRAME, TR("Remover keyframe"), KM_POSE_DELETE_KEY, false, true)) app_delete_keyframe(app);
            igSeparator();
            if (ui_menu_item(ICON_NONE, TR("Limpar localização"), KM_CLEAR_LOCATION, false, true)) app_clear_transform(app, KEY_LOC);
            if (ui_menu_item(ICON_NONE, TR("Limpar rotação"), KM_CLEAR_ROTATION, false, true)) app_clear_transform(app, KEY_ROT);
            if (ui_menu_item(ICON_NONE, TR("Limpar escala"), KM_CLEAR_SCALE, false, true)) app_clear_transform(app, KEY_SCALE);
        } else if (app->mode == MODE_SCULPT) {
            ui_sculpt_context_menu(app);
        } else if (app->mode == MODE_VERTEX_PAINT) {
            igSeparatorText(TR("Pintura de vértices"));
            for (int i = 0; i < VP_TOOL_COUNT; i++)
                if (ui_menu_item(ICON_TP_PAINT, TR(VPAINT_TOOLS[i]), -1, app->vbrush.tool == i, true)) app->vbrush.tool = i;
            igSeparator();
            if (ui_menu_item(ICON_NONE, TR("Definir cor dos vértices"), KM_VPAINT_SET_COLOR, false, true)) app_vpaint_fill(app);
            if (ui_menu_item(ICON_NONE, TR("Acumular"), -1, app->vbrush.accumulate, true))
                app->vbrush.accumulate = !app->vbrush.accumulate;
        } else if (app->mode == MODE_WEIGHT_PAINT) {
            igSeparatorText(TR("Pintura de pesos"));
            static const char* blends[WP_BLEND_COUNT] = { N_("Misturar"), N_("Adicionar"), N_("Subtrair"), N_("Desfocar") };
            for (int i = 0; i < WP_BLEND_COUNT; i++)
                if (ui_menu_item(ICON_BRUSH, TR(blends[i]), -1, app->brush.blend == i, true)) app->brush.blend = i;
            igSeparator();
            if (ui_menu_item(ICON_NONE, TR("Normalizar automaticamente"), -1, app->brush.auto_normalize, true))
                app->brush.auto_normalize = !app->brush.auto_normalize;
        } else if (app_edit_curve(app)) {
            ui_curve_context_menu(app);
        } else if (app->mode == MODE_EDIT) {
            igSeparatorText(TR("Malha"));
            if (ui_menu_item(ICON_TOOL_EXTRUDE, TR("Extrudar"), KM_EXTRUDE, false, true)) app_extrude(app);
            if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), KM_EDIT_DUPLICATE, false, true)) app_edit_duplicate(app);
            if (ui_menu_item(ICON_TRASH, TR("Excluir"), KM_DELETE, false, true)) app_delete_selected(app);
            if (app_edit_mesh(app)) {
                if (ui_begin_menu(ICON_MERGE, TR("Mesclar"), true)) {
                    ui_menu_run(app, UIMENU_MERGE);
                    igEndMenu();
                }
                if (ui_menu_item(ICON_MT_SEAM, TR("Marcar seam"), -1, false, true)) app_mark_seams(app, true);
                if (ui_menu_item(ICON_MT_SEAM_CLEAR, TR("Limpar seam"), -1, false, true)) app_mark_seams(app, false);
                if (ui_menu_item(ICON_MT_SHARP, TR("Marcar aresta viva"), -1, false, true)) app_mark_sharp(app, true);
                if (ui_menu_item(ICON_MT_SHADE_SMOOTH, TR("Sombreamento suave"), -1, false, true)) app_set_shade_smooth(app, true);
                ui_wnormal_menu_item(app, true);
                if (ui_menu_item(ICON_MT_SHADE_FLAT, TR("Sombreamento plano"), -1, false, true)) app_set_shade_smooth(app, false);
                if (ui_menu_item(ICON_EDITOR_IMAGE, TR(app_uv_op_label(UVOP_UNWRAP)), -1, false, true))
                    app_uv_op(app, UVOP_UNWRAP);
            }
            ui_select_loops_menu(app);
            ui_hs_context_items(app);
            igSeparator();
            if (ui_menu_item(ICON_VERTEX_SEL, TR("Vértices"), KM_SELECT_VERTEX, app->select_mode == SELECT_VERTEX, true))
                app_set_select_mode(app, SELECT_VERTEX);
            if (ui_menu_item(ICON_EDGE_SEL, TR("Arestas"), KM_SELECT_EDGE, app->select_mode == SELECT_EDGE, true))
                app_set_select_mode(app, SELECT_EDGE);
            if (ui_menu_item(ICON_FACE_SEL, TR("Faces"), KM_SELECT_FACE, app->select_mode == SELECT_FACE, true))
                app_set_select_mode(app, SELECT_FACE);
        } else {
            igSeparatorText(TR("Objeto"));
            if (s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_GPENCIL &&
                s->objects[s->active].selected &&
                ui_menu_item(ICON_BRUSH, TR("Entrar no Modo Desenho"), KM_MODE_POSE_TOGGLE, false, true))
                app_set_mode(app, MODE_PAINT_GPENCIL);
            if (s->active >= 0 && s->active < s->object_count && s->objects[s->active].type == OBJ_GPENCIL &&
                s->objects[s->active].selected &&
                ui_menu_item(ICON_EDIT_MODE, TR("Modo Edição: selecionar traços"), KM_TOGGLE_EDIT, false, true))
                app_toggle_edit_mode(app);
            ui_menu_run(app, UIMENU_SHADE);
            igSeparator();
            if (ui_menu_item(ICON_KEYFRAME_FILLED, TR("Inserir keyframe"), KM_INSERT_KEY, false, any)) app_insert_keyframe(app);
            if (ui_menu_item(ICON_KEYFRAME, TR("Remover keyframe"), KM_DELETE_KEY, false, any)) app_delete_keyframe(app);
            igSeparator();
            if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar"), KM_DUPLICATE, false, any)) app_duplicate_selected(app, true);
            if (ui_menu_item(ICON_NONE, TR("Duplicar ligado"), KM_DUPLICATE_LINKED, false, any)) app_duplicate_linked(app);
            if (ui_menu_item(ICON_NONE, TR("Copiar objetos"), KM_COPY_OBJECTS, false, any)) app_copy_objects(app);
            if (ui_menu_item(ICON_NONE, TR("Colar objetos"), KM_PASTE_OBJECTS, false, true)) app_paste_objects(app);
            if (ui_menu_item(ICON_TRASH, TR("Excluir"), KM_DELETE, false, any)) app_delete_selected(app);
            if (ui_menu_item(ICON_MT_JOIN, TR("Unir"), KM_JOIN, false, scene_selected_count(s) > 1)) app_join(app);
            if (ui_menu_item(ICON_AS_BROWSER, TR("Marcar como asset"), -1, false, any)) app_assets_mark_selected(app);
        }
        if (app->mode != MODE_WEIGHT_PAINT && app->mode != MODE_SCULPT && app->mode != MODE_SCULPT_CURVES &&
            app->mode != MODE_PAINT_GPENCIL && app->mode != MODE_EDIT_GPENCIL) {
            igSeparator();
            if (ui_menu_item(ICON_TOOL_MOVE, TR("Mover"), KM_GRAB, false, true)) app_transform_begin(app, MODAL_GRAB, N_("Mover"));
            if (ui_menu_item(ICON_TOOL_ROTATE, TR("Rotacionar"), KM_ROTATE, false, true))
                app_transform_begin(app, MODAL_ROTATE, N_("Rotacionar"));
            if (ui_menu_item(ICON_TOOL_SCALE, TR("Escalar"), KM_SCALE, false, true))
                app_transform_begin(app, MODAL_SCALE, N_("Escalar"));
        }
        igEndPopup();
    }

    ui_draw_preferences(app);
    ui_charmap_screen_draw(app); // the correspondence screen of the character definition (optional pose tools)
    ui_retarget_window_draw(app); // the Retarget window (RG7; does not need the pose tools)
    ui_retarget_tick(app);       // the retarget preview follows the frame (optional pose tools)
    ui_prefs_popups(app);

    if (app->open_about) {
        igOpenPopup_Str("###about", ImGuiPopupFlags_None);
        app->open_about = false;
    }
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Appearing, V2(0.5f, 0.5f));
    if (igBeginPopupModal(TR("Sobre o Tlender###about"), NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        igTextColored(V4(0.95f, 0.55f, 0.20f, 1.0f), "Tlender %s", TLENDER_VERSION);
        igTextUnformatted(TR("Editor 3D inspirado no Blender, escrito em C + Vulkan + cimgui."), NULL);
        igSpacing();
        igTextDisabled(TR("Fase 1: janela, Vulkan, viewport 3D, navegação, seleção e transformações."));
        igTextDisabled(TR("Fase 2: modo de edição, extrusão, arquivos .tlend e desfazer/refazer."));
        igTextDisabled(TR("Fase 3: renderizador path tracing na CPU (F12), câmera e luzes."));
        igTextDisabled(TR("Depois: render na GPU, animação, nodes de shading, preferências e atalhos editáveis."));
        igSpacing();
        if (igButton(TR("Fechar"), V2(120 * app->ui_scale, 0))) igCloseCurrentPopup();
        igEndPopup();
    }

    if (app->open_render_anim_confirm) {
        igOpenPopup_Str("###render_anim_confirm", ImGuiPopupFlags_None);
        app->open_render_anim_confirm = false;
    }
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Appearing, V2(0.5f, 0.5f));
    igSetNextWindowSize(V2(fminf(520.0f * app->ui_scale, vp->Size.x * 0.95f), 0.0f), ImGuiCond_Always);
    if (igBeginPopupModal(TR("Renderizar animação###render_anim_confirm"), NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        ui_render_plan(app);
        igSpacing();
        igTextWrapped("%s", TR("Cancelar (ou Esc) não grava nada. Depois de começar, Esc para o render; o que já foi gravado fica."));
        igSpacing();
        if (igButton(TR("Renderizar"), V2(140 * app->ui_scale, 0))) {
            igCloseCurrentPopup();
            app_render_animation(app);
        }
        igSameLine(0.0f, -1.0f);
        if (igButton(TR("Cancelar"), V2(140 * app->ui_scale, 0)) || igIsKeyPressed_Bool(ImGuiKey_Escape, false))
            igCloseCurrentPopup();
        igEndPopup();
    }

    // "Save changes?" before New / Open / Quit when the scene has unsaved edits.
    if (app->open_unsaved_prompt) {
        igOpenPopup_Str("###unsaved", ImGuiPopupFlags_None);
        app->open_unsaved_prompt = false;
    }
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Appearing, V2(0.5f, 0.5f));
    if (igBeginPopupModal(TR("Salvar alterações?###unsaved"), NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        igTextUnformatted(TR("A cena tem alterações que não foram salvas."), NULL);
        igSpacing();
        float bw = 120 * app->ui_scale;
        if (igButton(TR("Salvar"), V2(bw, 0))) {
            igCloseCurrentPopup();
            if (app_save(app, false)) app_run_pending(app);
            else app->pending = PENDING_NONE;
        }
        igSameLine(0.0f, -1.0f);
        if (igButton(TR("Não salvar"), V2(bw, 0))) {
            igCloseCurrentPopup();
            app_run_pending(app);
        }
        igSameLine(0.0f, -1.0f);
        if (igButton(TR("Cancelar"), V2(bw, 0)) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
            igCloseCurrentPopup();
            app->pending = PENDING_NONE;
        }
        igEndPopup();
    }
}

// ---------------------------------------------------------------------------
// Render result window (F11 / F12)
// ---------------------------------------------------------------------------

// After an animation render: where it went, and how to get to it
static void render_done_line(App* app) {
    const RenderDone* d = &app->render_done;
    if (!d->valid) return;
    if (d->video) igTextWrapped(TR("Vídeo gravado (%d quadros): %s"), d->frames, d->path);
    else igTextWrapped(TR("%d imagem(ns) gravada(s); a última: %s"), d->frames, d->path);
#ifdef _WIN32
    if (igButton(TR("Abrir a pasta"), V2(0, 0))) {
        char dir[TL_PATH_MAX];
        render_done_folder(d, dir, sizeof dir);
        crash_open_folder(dir, d->path);
    }
#elif defined(__ANDROID__)
    if (!d->video) {
        igTextWrapped("%s", TR("As imagens ficam na pasta interna do app. Para tirar o resultado do app, grave um vídeo."));
    } else if (igButton(TR("Salvar uma cópia..."), V2(0, 0))) {
        const char* name = render_done_name(d);
        const char* dot = strrchr(name, '.');
        char dst[TL_PATH_MAX];
        snprintf(dst, sizeof dst, "%s", name);
        if (platform_file_dialog_ext(app->window, true, TR("Vídeo"), dot ? dot + 1 : "avi", dst, sizeof dst)) {
            if (render_done_copy(d, dst)) app_set_status(app, "%s", TR("Cópia do vídeo salva"));
            else app_set_status(app, "%s", TR("Não foi possível salvar a cópia do vídeo"));
        }
    }
#endif
}

static void draw_render_window(App* app) {
    if (!app->show_render) return;
    float sc = app->ui_scale;
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowSize(V2(1000 * sc, 680 * sc), ImGuiCond_FirstUseEver);
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.42f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_FirstUseEver,
                       V2(0.5f, 0.5f));
    bool open = true;
    if (igBegin(TR("Renderização###render_result"), &open, ImGuiWindowFlags_NoCollapse)) {
        app_render_refresh(app); // upload before the image is drawn this frame
        const RenderStatus* st = &app->render_status;
        bool has_job = app_has_render(app);
        bool running = app_render_running(app) || app->seq_out.running;
        if (!has_job && app->seq_out.active) { // the sequencer's render (Post Processing > Sequencer)
            int total = app->seq_out.last - app->seq_out.first + 1;
            if (app->seq_out.anim)
                igTextColored(V4(0.95f, 0.75f, 0.35f, 1.0f), TR("Sequenciador: quadro %d (%d de %d), %d salvos: %s"),
                              app->seq_out.frame, app->seq_out.saved + (app->seq_out.running ? 1 : 0), total,
                              app->seq_out.saved, app->seq_out.path);
            igText(TR("%s   |   Sequenciador   |   %d x %d   |   %.2f s"),
                   app->seq_out.running ? TR("Renderizando") : TR("Concluída"), app->seq_out.w, app->seq_out.h,
                   app->seq_out.running ? tl_time_seconds() - app->seq_out.t0 : app->seq_out.elapsed);
            float fraction = app->seq_out.anim ? (float)app->seq_out.saved / (float)(total > 0 ? total : 1) : 1.0f;
            char overlay[32];
            snprintf(overlay, sizeof overlay, "%.0f%%", fraction * 100.0f);
            igProgressBar(fraction, V2(-1, 0), overlay);
        } else if (!has_job) {
            igTextDisabled(TR("Nenhuma renderização. Pressione F12 (é preciso ter uma câmera na cena)."));
        } else {
            bool prepass = st->prepass_total > 0 && st->prepass_fraction < 1.0f;
            const char* state = running ? (st->compiling ? TR("Compilando o kernel da GPU (só na primeira vez)")
                                           : st->simplified ? TR("Prévia com materiais simplificados enquanto o kernel compila")
                                                         : (prepass ? TR("Pré-passe do cache (Render X)") : TR("Renderizando")))
                                        : (st->cancelled ? TR("Interrompida")
                                                         : (app->denoise_job ? TR("Denoiser") : TR("Concluída")));
            if (app->anim_render) {
                const Scene* sc_ = &app->scene;
                int total = sc_->frame_end - sc_->frame_start + 1;
                igTextColored(V4(0.95f, 0.75f, 0.35f, 1.0f), TR("Animação: quadro %d (%d de %d), %d salvos: %s"),
                              sc_->frame_current, sc_->frame_current - sc_->frame_start + 1, total, app->anim_render_saved,
                              app->anim_render_prefix);
            }
            char device[300];
            const char* engine = app->render_engine == RENDER_ENGINE_X ? "Render X"
                                 : app->render_engine == RENDER_ENGINE_REALTIME ? TR("Tempo real") : "Ray Tracing";
            if (app->gpu_job || app->rt_job) snprintf(device, sizeof device, "%s, GPU %s", engine, app->gpu_dev.name);
            else snprintf(device, sizeof device, TR("%s, CPU, %d threads"), engine, st->threads);
            igText(TR("%s   |   Amostra %d / %d   |   %d x %d   |   %.2f s   |   %s   |   %u triângulos"), state,
                   st->samples_done, st->samples_total, st->width, st->height, st->elapsed, device, st->triangles);
            if (app->render_is_denoised && app->render_denoise_dlss)
                igTextColored(V4(0.55f, 0.85f, 0.55f, 1.0f), TR("Denoiser aplicado (DLSS Ray Reconstruction): %.2f s"),
                              app->render_denoise_time);
            else if (app->render_is_denoised)
                igTextColored(V4(0.55f, 0.85f, 0.55f, 1.0f), TR("Denoiser aplicado (OIDN, %s): %.2f s"), denoise_device_name(),
                              app->render_denoise_time);
            float fraction = st->samples_total ? (float)st->samples_done / (float)st->samples_total : 0.0f;
            char overlay[160];
            snprintf(overlay, sizeof overlay, "%.0f%%", fraction * 100.0f);
            if (running && st->simplified) { // the preview's samples are not the render: the bar is the scene's kernel
                char left[32];
                task_format_remaining(st->kernel_left, left, sizeof left);
                fraction = st->kernel_fraction;
                snprintf(overlay, sizeof overlay, TR("kernel da cena: %.0f%%, falta %s"), fraction * 100.0f, left[0] ? left : "?");
            }
            igProgressBar(fraction, V2(-1, 0), overlay);
        }
        if (!running && !app->anim_render) render_done_line(app);
        if (running) {
            if (igButton(TR("Parar (Esc)"), V2(0, 0)) ||
                (igIsWindowFocused(0) && igIsKeyPressed_Bool(ImGuiKey_Escape, false)))
                app_render_stop(app);
        } else if (igButton(TR("Renderizar de novo (F12)"), V2(0, 0))) {
            app_render_start(app);
        }
        igSameLine(0.0f, -1.0f);
        igBeginDisabled((!app->render_rgba && !app->seq_out.active) || running);
        if (igButton(TR("Salvar imagem..."), V2(0, 0))) app_render_save(app);
        igEndDisabled();
        igSameLine(0.0f, 20.0f * sc);
        RenderSettings* r = &app->scene.render;
        ui_color_management(app, r, true);
        ui_lighting_render_mixer(app); // the render's light channels (ui_lighting.c)
        if (igIsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows) && !running && input_action(app, KM_IME_SAVE_AS))
            app_render_save(app);

        // Image: fitted (whole zoom factors when enlarging) or at the zoom the wheel set, on whole pixels; enlarged it
        // samples the nearest pixel (a linear filter at a half-pixel offset blurred every pixel with its neighbor),
        // shrunk it reads the texture's mipmaps (camera_view.h: render_display_fit).
        if (app->render_tex.set && app->render_tex.width) {
            ImVec2_c avail = igGetContentRegionAvail();
            ImVec2_c org = igGetCursorScreenPos();
            int iw = (int)app->render_tex.width, ih = (int)app->render_tex.height;
            igInvisibleButton("##renderimg", V2(fmaxf(avail.x, 1.0f), fmaxf(avail.y, 1.0f)), ImGuiButtonFlags_MouseButtonMiddle);
            bool hover = igIsItemHovered(0);
            ImGuiIO* io = igGetIO_Nil();
            RenderDisplay d = render_display_fit(iw, ih, avail.x, avail.y, org.x, org.y, app->render_zoom, app->render_pan_x,
                                                 app->render_pan_y);
            if (hover && io->MouseWheel != 0.0f) { // zoom at the mouse, in steps of sqrt(2) (1:1 is one of them)
                float z0 = d.zoom, z = z0 * powf(1.41421356f, io->MouseWheel > 0.0f ? 1.0f : -1.0f);
                float lz = log2f(z) * 2.0f;
                if (fabsf(lz - roundf(lz)) < 0.05f) z = exp2f(roundf(lz) * 0.5f);
                z = fminf(fmaxf(z, 0.05f), 32.0f);
                // the image point under the mouse stays there
                float ix = (io->MousePos.x - d.x) / z0, iy = (io->MousePos.y - d.y) / z0;
                app->render_zoom = z;
                RenderDisplay nd = render_display_fit(iw, ih, avail.x, avail.y, org.x, org.y, z, 0.0f, 0.0f);
                app->render_pan_x = io->MousePos.x - ix * z - nd.x;
                app->render_pan_y = io->MousePos.y - iy * z - nd.y;
                d = render_display_fit(iw, ih, avail.x, avail.y, org.x, org.y, app->render_zoom, app->render_pan_x, app->render_pan_y);
            }
            if (igIsItemActive() && igIsMouseDragging(ImGuiMouseButton_Middle, 0.0f)) {
                if (app->render_zoom <= 0.0f) app->render_zoom = d.zoom;
                app->render_pan_x += io->MouseDelta.x;
                app->render_pan_y += io->MouseDelta.y;
            }
            if (hover && (igIsKeyPressed_Bool(ImGuiKey_Home, false) || igIsKeyPressed_Bool(ImGuiKey_KeypadDecimal, false))) {
                app->render_zoom = 0.0f; // fit
                app->render_pan_x = app->render_pan_y = 0.0f;
            }
            if (hover && igIsKeyPressed_Bool(ImGuiKey_Keypad1, false)) {
                app->render_zoom = 1.0f;
                app->render_pan_x = app->render_pan_y = 0.0f;
            }
            ImDrawList* dl = igGetWindowDrawList();
            ImGuiPlatformIO* pio = igGetPlatformIO_Nil();
            ImDrawList_PushClipRect(dl, org, V2(org.x + avail.x, org.y + avail.y), true);
            if (d.nearest && pio->DrawCallback_SetSamplerNearest) ImDrawList_AddCallback(dl, pio->DrawCallback_SetSamplerNearest, NULL, 0);
            ImTextureRef_c ref;
            ref._TexData = NULL;
            ref._TexID = (ImTextureID)(uintptr_t)app->render_tex.set;
            ImDrawList_AddImage(dl, ref, V2(d.x, d.y), V2(d.x + d.w, d.y + d.h), V2(0, 0), V2(1, 1), COL32(255, 255, 255, 255));
            if (d.nearest && pio->DrawCallback_SetSamplerLinear) ImDrawList_AddCallback(dl, pio->DrawCallback_SetSamplerLinear, NULL, 0);
            ImDrawList_PopClipRect(dl);
            char zt[160];
            snprintf(zt, sizeof zt, TR("%.0f%%   (roda: zoom, meio: mover, Home: ajustar, Numpad 1: 1:1)"), d.zoom * 100.0f);
            ImDrawList_AddText_Vec2(dl, V2(org.x + 6.0f * sc, org.y + avail.y - igGetTextLineHeight() - 4.0f * sc),
                                    COL32(200, 200, 200, 200), zt, NULL);

        }
    }
    igEnd();
    if (!open) {
        app->show_render = false;
        app_render_stop(app); // closing the window stops the render, like cancelling in Blender
    }
}

// The text of a task's bar: "45%  ·  3.2 s" (or only the time while the progress is unknown).
static void task_bar_text(const TaskInfo* t, double now, char* out, size_t cap) {
    double secs = now - t->start;
    if (t->progress >= 0.0f) snprintf(out, cap, "%.0f%%  ·  %.1f s", t->progress * 100.0f, secs);
    else snprintf(out, cap, "%.1f s", secs);
}

// A progress bar: the fraction, or ImGui's back-and-forth bar while it is unknown.
static void task_bar(const TaskInfo* t, float w, float h, const char* text) {
    igProgressBar(t->progress >= 0.0f ? t->progress : -1.0f * (float)igGetTime(), V2(w, h), text);
}

// Every background task (tasks.h) in a popup over the status bar: opened by clicking the summary there. What runs, how
// far it got and a button to cancel what can stop. Nothing floats over the editors while it is closed.
static void tasks_popup(App* app) {
    if (!igBeginPopup("##tasks_popup", 0)) return;
    TaskInfo tasks[TL_MAX_TASKS];
    int n = task_snapshot(tasks, TL_MAX_TASKS), shown = 0;
    double now = tl_time_seconds();
    float sc = app->ui_scale;
    igSeparatorText(TR("Tarefas em segundo plano"));
    for (int k = 0; k < n; k++) {
        const TaskInfo* t = &tasks[k];
        if (!task_visible(t, now) || t->id == app->busy_task) continue;
        shown++;
        igPushID_Int(t->id);
        if (t->detail[0]) igText("%s: %s", TR(t->name), t->detail);
        else igTextUnformatted(TR(t->name), NULL);
        char text[48];
        task_bar_text(t, now, text, sizeof text);
        task_bar(t, 260.0f * sc, 0.0f, text);
        if (t->flags & TASK_CANCELLABLE) {
            igSameLine(0.0f, 6.0f * sc);
            if (ui_icon_button("##cancel", ICON_CLOSE, false, NULL)) task_request_cancel(t->id);
            ui_tooltip(TR("Cancelar"), -1);
        }
        igPopID();
    }
    if (!shown) igTextDisabled("%s", TR("Nada rodando"));
    igEndPopup();
}

// The blocking task (app_busy.c): the UI dims and a panel in the middle shows what runs. Its frames get no input.
static void draw_busy_panel(App* app) {
    TaskInfo tasks[TL_MAX_TASKS];
    int n = task_snapshot(tasks, TL_MAX_TASKS);
    const TaskInfo* t = NULL;
    for (int k = 0; k < n && !t; k++)
        if (tasks[k].id == app->busy_task) t = &tasks[k];
    if (!t) return;
    float sc = app->ui_scale;
    ImGuiViewport* vp = igGetMainViewport();
    // The dim layer is a window (in front of the UI, behind the panel); every window here has a fixed size, so it shows
    // on its first frame (ImGui hides an auto-sized window for a frame, and a busy task may draw only a few).
    ImGuiWindowFlags still = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing;
    igSetNextWindowPos(vp->Pos, ImGuiCond_Always, V2(0, 0));
    igSetNextWindowSize(vp->Size, ImGuiCond_Always);
    igPushStyleColor_U32(ImGuiCol_WindowBg, COL32(0, 0, 0, 90));
    igPushStyleVar_Float(ImGuiStyleVar_WindowBorderSize, 0.0f);
    if (igBegin("##busy_dim", NULL, still | ImGuiWindowFlags_NoInputs)) igBringWindowToDisplayFront(igGetCurrentWindow());
    igEnd();
    igPopStyleVar(1);
    igPopStyleColor(1);
    float pad_x = 18.0f * sc, pad_y = 14.0f * sc, line = igGetFrameHeightWithSpacing();
    int lines = 2 + (t->detail[0] ? 1 : 0) + ((t->flags & TASK_CANCELLABLE) ? 1 : 0);
    igSetNextWindowPos(V2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Always, V2(0.5f, 0.5f));
    igSetNextWindowSize(V2(360.0f * sc + 2.0f * pad_x, (float)lines * line + 2.0f * pad_y), ImGuiCond_Always);
    igPushStyleVar_Float(ImGuiStyleVar_WindowRounding, 8.0f * sc);
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(pad_x, pad_y));
    if (igBegin("##busy", NULL, still)) {
        igBringWindowToDisplayFront(igGetCurrentWindow());
        igTextUnformatted(TR(t->name), NULL);
        if (t->detail[0]) igTextDisabled("%s", t->detail);
        char text[48];
        task_bar_text(t, tl_time_seconds(), text, sizeof text);
        task_bar(t, 360.0f * sc, 0.0f, text);
        if (t->flags & TASK_CANCELLABLE) igTextDisabled("%s", TR("Esc para cancelar"));
    }
    igEnd();
    igPopStyleVar(2);
}

// The status bar's summary of the background work, left of the scene statistics: the oldest task (its name, progress
// and a cancel button when it can stop) and how many more run. A click opens the list of every task above the bar
// (Blender's status bar progress); nothing floats over the editors.
static float draw_status_tasks(App* app, float right_x) {
    TaskInfo tasks[TL_MAX_TASKS];
    int n = task_snapshot(tasks, TL_MAX_TASKS), vis = 0;
    double now = tl_time_seconds();
    const TaskInfo* first = NULL;
    for (int k = 0; k < n; k++)
        if (task_visible(&tasks[k], now) && tasks[k].id != app->busy_task) {
            if (!first) first = &tasks[k];
            vis++;
        }
    if (!first) return right_x;
    float sc = app->ui_scale, bar_w = 140.0f * sc, cancel_w = (first->flags & TASK_CANCELLABLE) ? igGetFrameHeight() : 0.0f;
    char label[200], text[48];
    // with its detail when there is room ("Compilando os kernels da GPU: 12 de 36, falta ~2 min"): what runs and how
    // long is left, without a hover
    char name[160];
    if (first->detail[0]) snprintf(name, sizeof name, "%s: %s", TR(first->name), first->detail);
    else snprintf(name, sizeof name, "%s", TR(first->name));
    if (first->detail[0] && igCalcTextSize(name, NULL, false, -1.0f).x > 0.4f * right_x)
        snprintf(name, sizeof name, "%s", TR(first->name));
    if (vis > 1) snprintf(label, sizeof label, TR("%s (+%d)"), name, vis - 1);
    else snprintf(label, sizeof label, "%s", name);
    task_bar_text(first, now, text, sizeof text);
    float lw = igCalcTextSize(label, NULL, false, -1.0f).x;
    float x = right_x - bar_w - lw - cancel_w - 64.0f * sc; // the spinner, the gaps and room before the statistics
    igSameLine(x, -1.0f);
    ImVec2_c p0 = igGetCursorScreenPos();
    // the spinner: three dots taking turns
    ImDrawList* dl = igGetWindowDrawList();
    int phase = (int)(igGetTime() * 6.0) % 3;
    float r = 2.4f * sc, cy = p0.y + igGetFrameHeight() * 0.5f;
    for (int d = 0; d < 3; d++)
        ImDrawList_AddCircleFilled(dl, V2(p0.x + r + (float)d * 3.2f * r, cy), r, theme_with_alpha(g_theme.sel, d == phase ? 1.0f : 0.35f), 12);
    igDummy(V2(10.0f * r, igGetFrameHeight()));
    igSameLine(0.0f, 4.0f * sc);
    bool open = igSelectable_Bool(label, false, ImGuiSelectableFlags_None, V2(lw, 0));
    igSameLine(0.0f, 6.0f * sc);
    ImVec2_c bp = igGetCursorScreenPos();
    task_bar(first, bar_w, igGetTextLineHeight(), text);
    open |= igIsItemClicked(ImGuiMouseButton_Left);
    ui_tooltip(first->detail[0] ? first->detail : TR("Clique para ver todas as tarefas"), -1);
    if (first->flags & TASK_CANCELLABLE) {
        igSameLine(0.0f, 4.0f * sc);
        if (ui_icon_button("##stcancel", ICON_CLOSE, false, NULL)) task_request_cancel(first->id);
        ui_tooltip(TR("Cancelar"), -1);
    }
    if (open) {
        igSetNextWindowPos(V2(bp.x + bar_w, p0.y - 4.0f * sc), ImGuiCond_Always, V2(1.0f, 1.0f));
        igOpenPopup_Str("##tasks_popup", ImGuiPopupFlags_None);
    }
    tasks_popup(app);
    return x;
}

void ui_status_hints_draw(App* app, float max_x) { draw_status_hints(app, max_x); }

void ui_draw(App* app) {
    anim_ui_frame_begin(igGetFrameCount()); // what the animation bars draw this frame (the no-duplicates check)
    icons_set_profile(app->prefs.profile_icons ? app->prefs.ui_preset : -1); // MI7: the profile's icons (no-op when unchanged)
    draw_main_menu(app);
    ui_strips_draw(app); // the interface profile's strips around the areas (ui_strips_draw.c)
    ui_draw_areas(app); // every area of the workspace: its editors, the gaps and the area menus
    draw_status_bar(app);

    draw_render_window(app);
    draw_popups(app);
    if (!app->busy) ui_favorites_draw(app); // Q, F3 and a favorite menu item picked last frame (it may run it)
    ui_mirror_anim_popup(app);
    ui_playblast_window(app); // A1: the Playblast window and its progress
    ui_av_spacing_window(app); // AN-D: the spacing chart (only when open)
    if (!app->busy) asset_browser_frame(app); // assets dragged onto the viewport / Shader Editor, the content drawer
    ui_file_io_windows(app);
    ui_pipeline_draw(app); // File > Link / Append and the Pipeline window
    ui_bugreport_draw(app); // the bug report window, the notice of the last crash
    ui_episode_draw(app);   // I49: the episode panel, when open
    ui_livecap_draw(app);   // I15: live capture (polls the connection when open or not)
    ui_artake_draw(app);    // B4: the ARCore take (record on the phone, receive on the PC)
    ui_vcam_draw(app);      // the phone as a virtual camera: the PC's window, or the phone's controller over everything
#ifdef __ANDROID__
    ui_mocap_sources_draw(app); // MC1: the mocap sources' test window, when open
#endif
#ifdef __ANDROID__
    ui_mocap_live_draw(app);    // MC6: the live body from one camera, when open
#endif
#ifdef __ANDROID__
    ui_mocap_tick(app);         // MC11: the Mocap tab's jobs, playhead and the phone's QR link
#endif
#ifndef __ANDROID__
    ui_mocap_engine_tick(app);  // RG4: the Mocap tab on RGB MoCap's engine (the PC's tab)
#endif
    ui_history_draw(app);   // MI29: the construction history window, when open (ui_object_history.c)
    ui_setup_draw(app);     // the quick setup: which program do you come from, and the tour (ui_setup.c)
    ui_matlib_draw(app);    // the material library window (ui_matlib.c)
    ui_where_draw(app);     // "Where is it?": the menu of a command, with the item blinking (ui_where.c)
    ui_script_tick(app);    // the scripts' frame_change handlers (ui_script.c)
    ui_update_draw(app);    // splash, release notes, the update dialog, suggestions (session P1)
    ui_render_save_window(app);
    if (app->show_demo) igShowDemoWindow(&app->show_demo);
    ui_extdata_draw(app);    // File > External Data's window (ui_extdata.c)
    ui_save_toast_draw(app); // #165: the save notice (ui_save_toast.c)
    if (app->busy) draw_busy_panel(app); // a blocking task runs (app_busy.c): in front of everything
    // Arrow keys move through an open menu, popup or dropdown (Right/Left open and close submenus, Enter or Space
    // picks), as in Blender. Elsewhere they belong to the keymap (frame stepping), and while a menu search has a
    // query its own Up/Down move through the results. Applies from the next frame.
    ImGuiIO* io = igGetIO_Nil();
    if (ui_menu_open() && !ui_search_typing()) io->ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    else io->ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
}

bool ui_menu_open(void) { return igIsPopupOpen_Str(NULL, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel); }

void ui_material_presets_menu(App* app) {
    if (ui_menu_item(ICON_MATERIAL, TR("Biblioteca de materiais..."), -1, false, true)) ui_matlib_open(app, MATLIB_APPLY);
    igSetItemTooltip("%s", TR("Os mesmos materiais com miniaturas e busca"));
    igSeparator();
    for (int pos = 0; pos < MATPRESET_CATEGORIES; pos++) { // a submenu per group, the everyday looks first
        int group = material_preset_category_at(pos);
        if (!igBeginMenu(TR(material_preset_category_name(group)), true)) continue;
        for (int p = 0; p < MATPRESET_COUNT; p++) {
            if (material_preset_category(p) != group) continue;
            if (ui_menu_item(ICON_MATERIAL, TR(material_preset_name(p)), -1, false, true)) app_material_preset(app, p);
            igSetItemTooltip("%s", TR(material_preset_tip(p)));
        }
        igEndMenu();
    }
}

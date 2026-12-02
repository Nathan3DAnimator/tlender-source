// Merging UI: the M menu (Blender's Merge menu plus By Distance as a tool and Target Weld), Join / Merge Meshes in
// Object Mode, the Auto Merge header button with its options, the marks of the running tool and the Adjust Last
// Operation panel (bottom left of the 3D viewport, as Blender's).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app_merge.h"
#include "icons.h"
#include "ui.h"

static const char* const k_uv_modes[MERGE_UV_COUNT] = { N_("Manter (cada canto)"), N_("Média"), N_("Corrigir (manter seams)") };

void ui_merge_menu_items(App* app) {
    if (app->mode == MODE_OBJECT) {
        bool any = scene_selected_count(&app->scene) > 1;
        if (ui_menu_item(ICON_MT_JOIN, TR("Unir"), KM_JOIN, false, any)) app_join(app);
        ui_tooltip(TR("Junta as malhas selecionadas na ativa (materiais, UVs e grupos por nome)"), KM_JOIN);
        if (ui_menu_item(ICON_MT_MERGE_MESHES, TR("Mesclar malhas..."), KM_MERGE_MESHES, false, any)) app_merge_meshes_modal(app);
        ui_tooltip(TR("Une as malhas selecionadas e solda as costuras entre elas, com prévia"), KM_MERGE_MESHES);
        return;
    }
    bool edit = app_edit_mesh(app) != NULL;
    uint32_t first, last;
    bool hist = edit && app_merge_history(app, &first, &last);
    if (ui_menu_item(ICON_MT_MERGE_CENTER, TR("No centro"), -1, false, edit)) app_merge(app, MERGE_AT_CENTER);
    if (ui_menu_item(ICON_MT_MERGE_CURSOR, TR("No cursor"), -1, false, edit)) app_merge(app, MERGE_AT_CURSOR);
    if (ui_menu_item(ICON_MT_MERGE_COLLAPSE, TR("Colapsar"), -1, false, edit)) app_merge(app, MERGE_COLLAPSE);
    if (ui_menu_item(ICON_MT_MERGE_FIRST, TR("No primeiro"), -1, false, hist)) app_merge(app, MERGE_AT_FIRST);
    if (ui_menu_item(ICON_MT_MERGE_LAST, TR("No último"), -1, false, hist)) app_merge(app, MERGE_AT_LAST);
    if (!hist) ui_tooltip(TR("Selecione os vértices clicando: o primeiro e o último clicados contam"), -1);
    igSeparator();
    if (ui_menu_item(ICON_MT_MERGE_DISTANCE, TR("Por distância"), -1, false, edit)) app_merge_by_distance(app);
    if (ui_menu_item(ICON_MT_MERGE_DIST_LIVE, TR("Por distância (interativo)..."), KM_MERGE_DISTANCE, false, edit))
        app_merge_distance_modal(app);
    ui_tooltip(TR("Arraste o mouse para mudar a distância: os vértices que vão se juntar aparecem ligados ao destino"),
               KM_MERGE_DISTANCE);
    if (ui_menu_item(ICON_MT_TARGET_WELD, TR("Solda no alvo"), KM_TARGET_WELD, false, edit)) app_merge_target_weld(app);
    ui_tooltip(TR("Arraste um vértice (ou aresta) até outro e solte para juntar nele"), KM_TARGET_WELD);
    igSeparator();
    if (ui_menu_item(ICON_AUTOMERGE, TR("Auto Merge"), -1, app->scene.auto_merge, true)) app_auto_merge_toggle(app);
}

void ui_merge_draw(App* app) {
    MergeUi* mu = app->merge;
    if (mu && mu->open_menu) {
        igOpenPopup_Str("merge_menu", ImGuiPopupFlags_None);
        mu->open_menu = false;
    }
    if (igBeginPopup("merge_menu", 0)) {
        igSeparatorText(TR("Mesclar"));
        ui_menu_run(app, UIMENU_MERGE);
        igEndPopup();
    }
}

static void auto_merge_options(App* app) {
    Scene* s = &app->scene;
    igSeparatorText(TR("Auto Merge"));
    if (igCheckbox(TR("Auto Merge"), &s->auto_merge)) app->modified = true;
    ui_tooltip(TR("Depois de mover, os vértices selecionados se juntam aos outros que ficarem perto"), -1);
    if (igCheckbox(TR("Dividir arestas e faces"), &s->auto_merge_split)) app->modified = true;
    ui_tooltip(TR("Um vértice que cai sobre uma aresta a divide; uma aresta que cruza uma face a corta"), -1);
    igSetNextItemWidth(140.0f * app->ui_scale);
    if (igDragFloat(TR("Distância##automerge"), &s->auto_merge_dist, 0.0001f, 0.0f, 10.0f, "%.4f m",
                    ImGuiSliderFlags_AlwaysClamp))
        app->modified = true;
}

void ui_viewport_merge_button(App* app, float right, float y, ImGuiWindowFlags flags) {
    if (!app_edit_mesh(app)) return;
    float sc = app->ui_scale, h = igGetFrameHeight(), fp = igGetStyle()->FramePadding.x;
    float w = 10.0f * sc + h * 1.15f + icon_size() + fp * 2.0f + 4.0f * sc;
    igSetNextWindowBgAlpha(0.88f);
    if (ui_overlay_begin("vp_automerge", right - w, y, flags)) {
        if (ui_icon_button("##automerge", ICON_AUTOMERGE, app->scene.auto_merge, NULL)) app_auto_merge_toggle(app);
        ui_tooltip(TR("Auto Merge: depois de mover, os vértices que ficam juntos se fundem"), -1);
        igSameLine(0.0f, 0.0f);
        if (ui_dropdown_button("##automerge_opts", ICON_NONE, "", 0.0f)) igOpenPopup_Str("##automerge_pop", 0);
        ui_tooltip(TR("Opções do Auto Merge"), -1);
        if (igBeginPopup("##automerge_pop", 0)) {
            auto_merge_options(app);
            igEndPopup();
        }
    }
    ui_overlay_end();
}

// Weld options shared by the panels.
static bool weld_options(MergeWeldOptions* w, bool uv_average) {
    bool changed = false;
    const char* modes[MERGE_UV_COUNT];
    int n = 0;
    for (int i = 0; i < MERGE_UV_COUNT; i++)
        if (uv_average || i != MERGE_UV_AVERAGE) modes[n++] = TR(k_uv_modes[i]);
    int mode = w->uv;
    if (!uv_average && mode >= MERGE_UV_AVERAGE) mode = mode == MERGE_UV_CORRECT ? 1 : 0;
    if (ui_prop_combo(TR("UVs"), &mode, modes, n)) {
        w->uv = (uint8_t)(!uv_average && mode == 1 ? MERGE_UV_CORRECT : mode);
        changed = true;
    }
    changed |= ui_prop_check(TR("Média dos pesos"), &w->mix_weights);
    changed |= ui_prop_check(TR("Arestas vivas"), &w->sharp_edges);
    changed |= ui_prop_check(TR("Marcar seams"), &w->seams);
    return changed;
}

// Adjust Last Operation: the settings of the merge just made; a change undoes it and runs it again.
static void redo_panel(App* app) {
    MergeUi* mu = app->merge;
    if (!app_merge_redo_available(app)) return;
    View3D* v = &app->view;
    float sc = app->ui_scale;
    static float s_h = 120.0f;
    static const char* titles[] = { "", N_("Mesclar"), N_("Mesclar por distância"), N_("Unir"), N_("Mesclar malhas") };
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing;
    igSetNextWindowBgAlpha(0.9f);
    bool changed = false, edited = false;
    if (ui_overlay_begin("vp_merge_redo", v->x + 8 * sc, v->y + v->h - s_h - 8 * sc, flags)) {
        igPushItemWidth(170.0f * sc);
        if (ui_panel_begin("merge_redo", TR(titles[mu->redo]), true, NULL)) {
            if (mu->redo == MERGE_REDO_MERGE) {
                MergeOptions* o = &mu->merge;
                bool hist = o->first != UINT32_MAX && o->last != UINT32_MAX;
                const char* types[MERGE_TYPE_COUNT];
                for (int i = 0; i < MERGE_TYPE_COUNT; i++) types[i] = TR(merge_type_name(i));
                int t = o->type;
                if (ui_prop_combo(TR("Tipo"), &t, types, hist ? MERGE_TYPE_COUNT : MERGE_AT_FIRST)) {
                    o->type = (uint8_t)t;
                    changed = true;
                }
                changed |= weld_options(&o->weld, true);
            } else if (mu->redo == MERGE_REDO_DISTANCE) {
                MergeDistOptions* o = &mu->dist;
                if (ui_prop_float(TR("Distância##mergedist"), &o->dist, 0.0001f, 0.0f, 100.0f, "%.5f m")) changed = true;
                edited = ui_prop_edited();
                changed |= ui_prop_check(TR("Não selecionados"), &o->unselected);
                changed |= ui_prop_check(TR("No meio do grupo"), &o->center);
                changed |= weld_options(&o->weld, false);
            } else if (mu->redo == MERGE_REDO_JOIN) {
                changed |= ui_prop_check(TR("Soldar bordas"), &mu->join_weld);
                if (mu->join_weld) {
                    if (ui_prop_float(TR("Distância##joindist"), &mu->join_dist, 0.0001f, 0.0f, 100.0f, "%.5f m")) changed = true;
                    edited = ui_prop_edited();
                    changed |= ui_prop_check(TR("Só bordas abertas"), &mu->join_boundary);
                }
            } else if (mu->redo == MERGE_REDO_MESHES) {
                MergeSeamOptions* o = &mu->seams;
                if (ui_prop_float(TR("Distância##seamdist"), &o->dist, 0.0001f, 0.0f, 100.0f, "%.5f m")) changed = true;
                edited = ui_prop_edited();
                changed |= ui_prop_check(TR("Só bordas abertas"), &o->boundary_only);
                bool angle = o->max_angle < (float)TL_PI - 1e-4f;
                if (ui_prop_check(TR("Limitar ângulo da normal"), &angle)) {
                    o->max_angle = angle ? TL_DEG2RAD(60.0f) : (float)TL_PI;
                    changed = true;
                }
                if (angle) {
                    float deg = o->max_angle * 180.0f / (float)TL_PI;
                    if (ui_prop_float(TR("Ângulo"), &deg, 0.5f, 0.0f, 179.0f, "%.0f°")) {
                        o->max_angle = TL_DEG2RAD(deg);
                        changed = true;
                    }
                    edited = edited || ui_prop_edited();
                }
                changed |= ui_prop_check(TR("No meio"), &o->center);
                changed |= weld_options(&o->weld, false);
            }
            if (mu->redo_report[0]) igTextDisabled("%s", mu->redo_report);
        }
        ui_panel_end();
        igPopItemWidth();
        s_h = igGetWindowSize().y;
    }
    ui_overlay_end();
    // a drag runs again when it ends (one undo step), a click or a checkbox right away
    bool dragging = igIsAnyItemActive() && igIsMouseDown_Nil(ImGuiMouseButton_Left);
    if ((changed && !dragging) || edited) app_merge_redo(app);
}

void ui_merge_viewport(App* app, ImDrawList* dl) {
    MergeUi* mu = app->merge;
    if (!mu) return;
    float sc = app->ui_scale;
    View3D* v = &app->view;
    ImGuiIO* io = igGetIO_Nil();
    if (mu->modal == MERGE_MODAL_DISTANCE || mu->modal == MERGE_MODAL_MESHES) {
        // the distance as a circle around the mouse (the lines and points are drawn by the renderer)
        float r = mu->wpp > 0.0f ? mu->cur / mu->wpp : 0.0f;
        if (r > 1.5f && r < 4000.0f) ImDrawList_AddCircle(dl, io->MousePos, r, COL32(255, 200, 80, 200), 64, 1.5f * sc);
        ImDrawList_AddCircleFilled(dl, io->MousePos, 2.5f * sc, COL32(255, 200, 80, 255), 12);
    } else if (mu->modal == MERGE_MODAL_TARGET) {
        Mesh* m = app_edit_mesh(app);
        if (m) {
            mat4 w = object_matrix(&app->scene.objects[app->edit_object]);
            ImU32 src = COL32(255, 140, 26, 255), dst = COL32(90, 230, 120, 255);
            int kind = mu->tw_drag ? mu->tw_kind : (app->select_mode == SELECT_EDGE ? SELECT_EDGE : SELECT_VERTEX);
            for (int pass = 0; pass < 2; pass++) {
                int e = pass == 0 ? (mu->tw_drag ? mu->tw_src : -1) : mu->tw_hover;
                if (e < 0) continue;
                ImU32 col = pass == 0 || !mu->tw_drag ? src : dst;
                float ax, ay, bx, by;
                if (kind == SELECT_EDGE) {
                    uint32_t ea, eb;
                    if (!mesh_edge_verts(m, (uint32_t)e, &ea, &eb)) continue;
                    if (view3d_project(v, mat4_mul_point(w, m->co[ea]), &ax, &ay) &&
                        view3d_project(v, mat4_mul_point(w, m->co[eb]), &bx, &by))
                        ImDrawList_AddLine(dl, V2(ax, ay), V2(bx, by), col, 4.0f * sc);
                } else if ((uint32_t)e < m->vert_count && view3d_project(v, mat4_mul_point(w, m->co[e]), &ax, &ay)) {
                    ImDrawList_AddCircleFilled(dl, V2(ax, ay), 6.0f * sc, col, 16);
                }
            }
            if (mu->tw_drag && mu->tw_src >= 0) { // a line from the source to the mouse (or the target)
                vec3 p = kind == SELECT_EDGE && (uint32_t)mu->tw_src < m->edge_count
                             ? v3_scale(v3_add(m->co[m->edges[mu->tw_src][0]], m->co[m->edges[mu->tw_src][1]]), 0.5f)
                             : m->co[(uint32_t)mu->tw_src < m->vert_count ? mu->tw_src : 0];
                float ax, ay;
                if (view3d_project(v, mat4_mul_point(w, p), &ax, &ay))
                    ImDrawList_AddLine(dl, V2(ax, ay), io->MousePos, mu->tw_hover >= 0 ? dst : src, 2.0f * sc);
            }
        }
    }
    redo_panel(app);
}

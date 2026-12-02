// Modeling UI: the Weighted Normal modifier panel and its menu entry, Face Strength, Select Loops and the UV Maps
// panel of the Data tab.
#include <stdio.h>
#include <string.h>

#include "icons.h"
#include "mesh_attr.h"
#include "modifier.h"
#include "ui.h"

static const char* const k_wn_modes[3] = { N_("Área da face"), N_("Ângulo do canto"), N_("Área da face e ângulo") };

// Object > Weighted Normal (right below Shade Smooth), also in the context menu: toggles it on the selected meshes.
void ui_wnormal_menu_item(App* app, bool enabled) {
    if (ui_menu_item(ICON_MT_MOD_WNORMAL, TR("Weighted Normal"), -1, app_wnormal_active(app), enabled)) app_wnormal_toggle(app);
    if (igIsItemHovered(0))
        ui_tooltip(TR("Normais ponderadas pela área das faces (modelagem hard surface): as faces grandes ficam planas e "
                      "os chanfros suaves"),
                   -1);
}

// Edit Mode, Face menu: Blender's Mesh > Normals > Face Strength (the faces Face Influence favors).
void ui_face_strength_menu(App* app) {
    if (!ui_begin_menu(ICON_MT_FACE_STRENGTH, TR("Força da face"), app_edit_mesh(app) != NULL)) return;
    static const char* const names[3] = { N_("Fraca"), N_("Média"), N_("Forte") };
    for (int s = 2; s >= 0; s--)
        if (ui_menu_item(ICON_NONE, TR(names[s]), -1, false, true)) app_face_strength(app, (MeshFaceStrength)s);
    ui_end_menu();
}

// Select > Select Loops (Blender's VIEW3D_MT_edit_mesh_select_loops); Alt+click / Ctrl+Alt+click shown as a hint.
void ui_select_loops_menu(App* app) {
    if (!ui_begin_menu(ICON_MT_SEL_LOOP, TR("Selecionar loops"), app_edit_mesh(app) != NULL)) return;
    if (ui_menu_item_text(ICON_MT_SEL_LOOP, TR("Edge loops"), app->prefs.emulate_3button ? TR("Duplo clique") : "Alt+Clique",
                          false, true))
        app_select_loops(app, 0);
    if (ui_menu_item_text(ICON_MT_SEL_RING, TR("Edge rings"),
                          app->prefs.emulate_3button ? TR("Ctrl+Duplo clique") : "Ctrl+Alt+Clique", false, true))
        app_select_loops(app, 1);
    igSeparator();
    if (ui_menu_item(ICON_MT_SEL_REGION, TR("Selecionar a região dentro do loop"), -1, false, true)) app_select_loops(app, 2);
    if (ui_menu_item(ICON_MT_SEL_BOUNDARY, TR("Selecionar o loop da borda"), -1, false, true)) app_select_loops(app, 3);
    ui_end_menu();
}

// Modifiers tab: the Weighted Normal panel (Blender's: Weighting Mode, Weight, Threshold, Keep Sharp, Face Influence);
// the add-modifier menu (ui.c, group Normals) adds it.
void ui_wnormal_panel(App* app, Object* o) {
    Scene* s = &app->scene;
    Mesh* m = o->mesh >= 0 ? &s->meshes[o->mesh] : NULL;
    if (!m || !m->wn.on) return;
    if (ui_panel_begin("mod_wnormal", "WeightedNormal", true, NULL)) {
        MeshWeightedNormal wn = m->wn;
        bool changed = false, edited = false;
        const char* modes[3];
        for (int i = 0; i < 3; i++) modes[i] = TR(k_wn_modes[i]);
        int mode = wn.mode;
        if (ui_prop_combo(TR("Modo de peso"), &mode, modes, 3)) {
            wn.mode = (uint8_t)mode;
            changed = edited = true;
        }
        if (ui_prop_slider_int(TR("Peso##wnweight"), &wn.weight, 1, 100, "%d")) changed = true;
        edited = edited || ui_prop_edited();
        if (ui_prop_float(TR("Limiar##wnthresh"), &wn.thresh, 0.001f, 0.0f, 10.0f, "%.3f")) changed = true;
        edited = edited || ui_prop_edited();
        if (ui_prop_check(TR("Manter arestas vivas"), &wn.keep_sharp)) changed = edited = true;
        if (ui_prop_check(TR("Influência da face"), &wn.face_influence)) changed = edited = true;
        if (changed) mesh_set_wnormal(m, &wn);
        if (edited) undo_push(app, N_("Weighted Normal"));
        igTextDisabled("%s", TR("Peso 50: média pela área; 100: só a maior face. Força das faces: Modo Edição > Face."));
        if (ui_button(TR("Remover modificador"), ICON_TRASH, -1.0f)) {
            wn.on = false;
            mesh_set_wnormal(m, &wn);
            undo_push(app, N_("Remover modificador"));
        }
    }
    ui_panel_end();
}

// Properties > Object > Viewport Display: a checkbox under Auto Smooth.
void ui_wnormal_display(App* app, Mesh* m) {
    bool on = m->wn.on;
    igAlignTextToFramePadding(); // the label column of the Auto Smooth row above it
    igTextUnformatted(TR("Weighted Normal"), NULL);
    igSameLine(igGetFontSize() * 7.5f, -1.0f);
    if (igCheckbox("##wnormal", &on)) {
        MeshWeightedNormal wn = m->wn;
        if (on && !wn.on) mesh_wnormal_defaults(&wn);
        wn.on = on;
        mesh_set_wnormal(m, &wn);
        undo_push(app, on ? N_("Weighted Normal") : N_("Remover Weighted Normal"));
    }
}

// Data tab: Blender's Color Attributes panel: the mesh's color attributes (the first is the active one: Vertex Paint
// paints it, a Color Attribute node with no name reads it); click to make one active, double click renames, + adds a
// white one on the corners, the bin removes the active one.
void ui_color_attrs_panel(App* app, Mesh* m) {
    igSeparatorText(TR("Atributos de cor"));
    float bh = igGetFrameHeight();
    float side = bh + igGetStyle()->ItemSpacing.x;
    float list_w = igGetContentRegionAvail().x - side;
    const MeshAttr* active = mesh_attr_first_color(m);
    char pick[MESH_ATTR_NAME_LEN] = "", ren_from[MESH_ATTR_NAME_LEN] = "", ren_to[MESH_ATTR_NAME_LEN] = "";
    int count = 0;
    if (igBeginListBox("##colattrs", V2(list_w, igGetTextLineHeightWithSpacing() * 3.0f + 6.0f * app->ui_scale))) {
        for (int i = 0; m->attrs && i < m->attrs->count; i++) {
            const MeshAttr* a = &m->attrs->items[i];
            if (!a->is_color || !mesh_attr_find(m, a->name)) continue;
            count++;
            char label[MESH_ATTR_NAME_LEN + 32];
            snprintf(label, sizeof label, "%s  (%s)##ca%d", a->name, a->domain == MESH_ATTR_CORNER ? TR("canto") : TR("vértice"), i);
            if (igSelectable_Bool(label, a == active, 0, V2(0, 0)) && a != active) snprintf(pick, sizeof pick, "%s", a->name);
            char name[MESH_ATTR_NAME_LEN];
            if (ui_rename_item(a->name, name, sizeof name, false, 0.0f) && name[0]) {
                snprintf(ren_from, sizeof ren_from, "%s", a->name);
                snprintf(ren_to, sizeof ren_to, "%s", name);
            }
        }
        if (!count) igTextDisabled("%s", TR("Sem atributos de cor"));
        igEndListBox();
    }
    bool changed = false;
    if (pick[0] && mesh_attr_set_active_color(m, pick)) {
        changed = true;
        undo_push(app, N_("Atributo de cor ativo"));
    }
    if (ren_from[0] && mesh_attr_rename(m, ren_from, ren_to)) {
        changed = true;
        undo_push(app, N_("Renomear atributo de cor"));
    }
    igSameLine(0.0f, -1.0f);
    igBeginGroup();
    if (ui_icon_button_ex("##caadd", ICON_ADD, false, NULL, bh, bh, icon_size(), 0, 0)) {
        char name[MESH_ATTR_NAME_LEN] = "Color";
        for (int k = 1; mesh_attr_find(m, name) && k < 1000; k++) snprintf(name, sizeof name, "Color.%03d", k);
        float* d = mesh_attr_ensure(m, name, MESH_ATTR_CORNER, 4, true);
        if (d) {
            for (uint32_t i = 0; i < m->loop_count * 4; i++) d[i] = 1.0f;
            mesh_attr_changed(m, name);
            mesh_attr_set_active_color(m, name);
            changed = true;
            undo_push(app, N_("Adicionar atributo de cor"));
        }
    }
    ui_tooltip(TR("Adicionar atributo de cor (branco, nos cantos)"), -1);
    igBeginDisabled(!active);
    if (ui_icon_button_ex("##cadel", ICON_TRASH, false, NULL, bh, bh, icon_size(), 0, 0) && active) {
        char name[MESH_ATTR_NAME_LEN];
        snprintf(name, sizeof name, "%s", active->name);
        mesh_attr_remove(m, name);
        changed = true;
        undo_push(app, N_("Remover atributo de cor"));
    }
    ui_tooltip(TR("Remover o atributo de cor ativo"), -1);
    igEndDisabled();
    igEndGroup();
    if (changed) {
        mods_touch(&app->scene); // the modifiers carry the colors again
        app_evaluate(app);
    }
}

// Data tab: Blender's UV Maps panel with the mesh's one map (rename it, remove it, add one back).
void ui_uv_maps_panel(App* app, Mesh* m) {
    igSeparatorText(TR("Mapas UV"));
    float bh = igGetFrameHeight();
    float side = bh + igGetStyle()->ItemSpacing.x;
    float list_w = igGetContentRegionAvail().x - side;
    if (igBeginListBox("##uvmaps", V2(list_w, igGetTextLineHeightWithSpacing() * 2.0f + 6.0f * app->ui_scale))) {
        if (mesh_has_uv(m)) {
            char label[TL_VGROUP_NAME_LEN + 8];
            snprintf(label, sizeof label, "%s", mesh_uv_name(m));
            igSelectable_Bool(label, true, 0, V2(0, 0));
            char name[TL_VGROUP_NAME_LEN];
            if (ui_rename_item(mesh_uv_name(m), name, sizeof name, false, 0.0f) && name[0]) {
                snprintf(m->uv_name, sizeof m->uv_name, "%s", name);
                undo_push(app, N_("Renomear mapa UV"));
            }
        } else {
            igTextDisabled("%s", TR("Sem mapa UV"));
        }
        igEndListBox();
    }
    igSameLine(0.0f, -1.0f);
    igBeginGroup();
    igBeginDisabled(mesh_has_uv(m) || !m->uv);
    if (ui_icon_button_ex("##uvadd", ICON_ADD, false, NULL, bh, bh, icon_size(), 0, 0)) app_uv_map_add(app, m);
    ui_tooltip(TR("Adicionar mapa UV (cada face no quadrado inteiro; desembrulhar também cria)"), -1);
    igEndDisabled();
    igBeginDisabled(!mesh_has_uv(m));
    if (ui_icon_button_ex("##uvdel", ICON_TRASH, false, NULL, bh, bh, icon_size(), 0, 0)) app_uv_map_remove(app, m);
    ui_tooltip(TR("Remover o mapa UV (as seams continuam na malha)"), -1);
    igEndDisabled();
    igEndGroup();
}

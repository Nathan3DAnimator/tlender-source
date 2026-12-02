// The rig panel (the 3D view's sidebar > Rig Panel; rig_panel.h): the armature's bone collections laid out in rows, each
// a button that shows / hides its bones, then the IK/FK tools of the rig's modules. Edit Layout moves the collections,
// puts them side by side or on rows of their own; a double-click renames one.
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "autorig.h"
#include "i18n.h"
#include "rig.h"
#include "rig_panel.h"
#include "ui.h"

static bool s_edit;          // Edit Layout
static int s_menu_coll = -1; // the collection of the context menu
static int s_rename = -1;    // a rename asked from the menu (the next frame starts it)

// The armature the panel is for: the one in Pose / Edit Mode, else the active object's.
static int panel_object(App* app, Armature** out) {
    Scene* s = &app->scene;
    int obj = (app->mode == MODE_POSE || app->mode == MODE_EDIT) && app->edit_object >= 0 ? app->edit_object : s->active;
    *out = NULL;
    if (obj < 0 || obj >= s->object_count || s->objects[obj].type != OBJ_ARMATURE) return -1;
    *out = object_armature(s, &s->objects[obj]);
    return *out ? obj : -1;
}

static void coll_menu(App* app, Armature* a) {
    int c = s_menu_coll;
    if (c < 0 || c >= a->collection_count) return;
    if (ui_menu_item_text(ICON_NONE, TR("Renomear"), "F2", false, true)) s_rename = c;
    if (ui_menu_item_text(ICON_NONE, TR("Selecionar os ossos"), NULL, false, true)) {
        rig_panel_select(a, c, igGetIO_Nil()->KeyShift);
        undo_push(app, N_("Selecionar ossos"));
    }
    if (ui_menu_item_text(ICON_NONE, TR("Isolar (só esta visível)"), NULL, false, true)) {
        rig_panel_solo(a, c);
        undo_push(app, N_("Visibilidade da coleção"));
    }
    if (ui_menu_item_text(ICON_NONE, TR("Mostrar todas"), NULL, false, true)) {
        for (int i = 0; i < a->collection_count; i++) a->collections[i].visible = true;
        undo_push(app, N_("Visibilidade da coleção"));
    }
    igSeparator();
    bool beside = rig_panel_is_beside(a, c);
    if (ui_menu_item_text(ICON_NONE, TR("Ao lado da anterior"), NULL, beside, true)) {
        rig_panel_set_beside(a, c, !beside);
        undo_push(app, N_("Painel de rig"));
    }
    if (ui_menu_item_text(ICON_NONE, TR("Mover para trás"), NULL, false, true) && rig_panel_move(a, c, -1))
        undo_push(app, N_("Painel de rig"));
    if (ui_menu_item_text(ICON_NONE, TR("Mover para a frente"), NULL, false, true) && rig_panel_move(a, c, 1))
        undo_push(app, N_("Painel de rig"));
    if (ui_menu_item_text(ICON_NONE, TR("Linha para cima"), NULL, false, true) && rig_panel_move_row(a, c, -1))
        undo_push(app, N_("Painel de rig"));
    if (ui_menu_item_text(ICON_NONE, TR("Linha para baixo"), NULL, false, true) && rig_panel_move_row(a, c, 1))
        undo_push(app, N_("Painel de rig"));
    igSeparator();
    if (ui_menu_item_text(ICON_NONE, TR("Tirar do painel"), NULL, false, true)) {
        rig_panel_set_shown(a, c, false);
        undo_push(app, N_("Painel de rig"));
    }
}

// The edit buttons of a collection in Edit Layout: back / forward, row up / down, beside, out.
static void edit_buttons(App* app, Armature* a, int c, float sc) {
    struct { const char* id; IconId icon; const char* tip; int op; } b[6] = {
        { "##l", ICON_PREV_KEY, N_("Mover para trás (na ordem de leitura)"), 0 },
        { "##r", ICON_NEXT_KEY, N_("Mover para a frente"), 1 },
        { "##u", ICON_TRIA_UP, N_("A linha inteira para cima"), 2 },
        { "##d", ICON_TRIA_DOWN, N_("A linha inteira para baixo"), 3 },
        { "##b", ICON_RIG_PANEL, N_("Ao lado da anterior (desligado: começa uma linha)"), 4 },
        { "##x", ICON_CLOSE, N_("Tirar do painel"), 5 },
    };
    float bw = 18 * sc;
    for (int i = 0; i < 6; i++) {
        if (i) igSameLine(0, 1 * sc);
        bool on = i == 4 && rig_panel_is_beside(a, c);
        if (!ui_icon_button_ex(b[i].id, b[i].icon, on, TR(b[i].tip), bw, bw, 12 * sc, g_theme.widget, g_theme.sel)) continue;
        bool ok = false;
        switch (b[i].op) {
        case 0: ok = rig_panel_move(a, c, -1); break;
        case 1: ok = rig_panel_move(a, c, 1); break;
        case 2: ok = rig_panel_move_row(a, c, -1); break;
        case 3: ok = rig_panel_move_row(a, c, 1); break;
        case 4: ok = rig_panel_set_beside(a, c, !rig_panel_is_beside(a, c)); break;
        default: rig_panel_set_shown(a, c, false); ok = true; break;
        }
        if (ok) undo_push(app, N_("Painel de rig"));
    }
}

// The collections in rows. Returns whether anything is shown.
static bool draw_layout(App* app, Armature* a) {
    float sc = ui_s();
    RigPanelLayout L;
    rig_panel_layout(a, &L);
    if (L.count == 0) {
        igTextWrapped("%s", TR("Nenhuma coleção no painel: ligue \"Mostrar no painel de rig\" nas coleções de ossos (Propriedades > "
                               "Dados da armature)."));
        return false;
    }
    float avail = igGetContentRegionAvail().x, gap = 3 * sc, h = s_edit ? 24 * sc : 26 * sc;
    for (int r = 0; r < L.rows; r++) {
        int k0 = L.row_start[r], k1 = L.row_start[r + 1], cnt = k1 - k0;
        float w = (avail - gap * (float)(cnt - 1)) / (float)cnt;
        for (int k = k0; k < k1; k++) {
            int c = L.items[k];
            BoneCollection* bc = &a->collections[c];
            if (k > k0) igSameLine(0, gap);
            igPushID_Int(c);
            igBeginGroup();
            bool vis = bc->visible;
            igPushStyleColor_U32(ImGuiCol_Button, vis ? g_theme.sel : theme_with_alpha(g_theme.widget, 1.0f));
            igPushStyleColor_U32(ImGuiCol_ButtonHovered, vis ? theme_with_alpha(g_theme.sel, 0.85f) : g_theme.widget_hover);
            igPushStyleColor_U32(ImGuiCol_Text, vis ? g_theme.text_on_sel : g_theme.text);
            bool clicked = igButton(bc->name, V2(w, h));
            igPopStyleColor(3);
            char nn[TL_BONE_NAME_LEN];
            bool start = s_rename == c;
            if (start) s_rename = -1;
            ImGuiIO* io0 = igGetIO_Nil();
            if (igIsItemHovered(0) && igIsMouseDoubleClicked_Nil(ImGuiMouseButton_Left) && !io0->KeyCtrl && !io0->KeyShift)
                bc->visible = !bc->visible; // the double-click's first click toggled it: a rename leaves it as it was
            if (ui_rename_item(bc->name, nn, sizeof nn, start, 0.0f)) {
                if (armature_collection_rename(a, c, nn)) undo_push(app, N_("Renomear coleção"));
            } else if (clicked) {
                ImGuiIO* io = igGetIO_Nil();
                if (io->KeyCtrl) { // Ctrl: select the bones (Shift adds)
                    rig_panel_select(a, c, io->KeyShift);
                    undo_push(app, N_("Selecionar ossos"));
                } else if (io->KeyShift) { // Shift: solo
                    rig_panel_solo(a, c);
                    undo_push(app, N_("Visibilidade da coleção"));
                } else {
                    bc->visible = !bc->visible;
                    undo_push(app, N_("Visibilidade da coleção"));
                }
            }
            if (igIsItemHovered(0)) {
                igSetTooltip("%s\n%s", bc->name, TR("Clique: mostra / esconde; Shift: só esta; Ctrl: seleciona os ossos; "
                                                    "duplo clique: renomeia; botão direito: mais"));
                if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) {
                    s_menu_coll = c;
                    igOpenPopup_Str("##rp_menu", 0);
                }
            }
            if (s_edit) edit_buttons(app, a, c, sc);
            igEndGroup();
            igPopID();
            if (L.count != rig_panel_layout(a, &(RigPanelLayout){ 0 })) return true; // changed under us: next frame
        }
    }
    if (igBeginPopup("##rp_menu", 0)) {
        coll_menu(app, a);
        igEndPopup();
    }
    return true;
}

void ui_rigpanel_collection_options(App* app, Armature* a, int c) {
    if (!a || c < 0 || c >= a->collection_count) return;
    BoneCollection* bc = &a->collections[c];
    float sc = ui_s();
    bool show = bc->panel_show;
    if (igCheckbox(TR("Mostrar no painel de rig"), &show)) {
        rig_panel_set_shown(a, c, show);
        undo_push(app, N_("Painel de rig"));
    }
    igSetItemTooltip("%s", TR("A coleção aparece no painel de rig (painel lateral da vista 3D > Painel de rig), onde o "
                              "animador mostra e esconde os ossos dela"));
    if (!bc->panel_show) return;
    igSameLine(0, 8 * sc);
    bool beside = rig_panel_is_beside(a, c);
    if (igCheckbox(TR("Ao lado da anterior"), &beside)) {
        rig_panel_set_beside(a, c, beside);
        undo_push(app, N_("Painel de rig"));
    }
    igSetItemTooltip("%s", TR("Na mesma linha que a coleção anterior do painel (desligado: começa uma linha nova)"));
}

void ui_rig_panel_body(App* app) {
    Scene* s = &app->scene;
    Armature* a = NULL;
    int obj = panel_object(app, &a);
    float sc = ui_s();
    if (obj < 0) {
        igTextWrapped("%s", TR("Selecione uma armature: o painel mostra as coleções de ossos dela e a troca IK / FK."));
        return;
    }
    igTextUnformatted(s->objects[obj].name, NULL);
    igSameLine(igGetContentRegionAvail().x + igGetCursorPosX() - 110 * sc, 0);
    if (ui_icon_button("##rpedit", ICON_RIG_PANEL, s_edit, TR("Editar o layout: ordem, linhas, lado a lado"))) s_edit = !s_edit;
    igSameLine(0, 2 * sc);
    if (ui_icon_button("##rpall", ICON_EYE_OPEN, false, TR("Mostrar todas as coleções"))) {
        for (int i = 0; i < a->collection_count; i++) a->collections[i].visible = true;
        undo_push(app, N_("Visibilidade da coleção"));
    }
    igSameLine(0, 2 * sc);
    if (ui_icon_button("##rpauto", ICON_ARMATURE, false, TR("Layout automático: um grupo por linha, .L ao lado do .R"))) {
        rig_panel_auto_layout(a);
        undo_push(app, N_("Painel de rig"));
    }
    igSeparatorText(TR("Coleções de ossos"));
    draw_layout(app, a);
    if (s_edit) { // the collections left out, to put back
        bool any = false;
        for (int c = 0; c < a->collection_count; c++) {
            if (a->collections[c].panel_show) continue;
            if (!any) igTextDisabled("%s", TR("Fora do painel (clique para pôr):"));
            any = true;
            igPushID_Int(c + 1000);
            if (igSmallButton(a->collections[c].name)) {
                rig_panel_set_shown(a, c, true);
                undo_push(app, N_("Painel de rig"));
            }
            igSameLine(0, 4 * sc);
            igPopID();
        }
        if (any) igNewLine();
        if (ui_button(TR("Nova coleção"), ICON_ADD, -1.0f)) {
            armature_collection_add(a, "Bones");
            undo_push(app, N_("Nova coleção de ossos"));
        }
    }
    // the IK / FK switches and the modules' tools
    igSeparatorText(TR("IK / FK e propriedades"));
    if (a->autorig_rig) {
        if (app->mode != MODE_POSE) igTextDisabled("%s", TR("No Modo Pose, as opções dos módulos dos ossos selecionados."));
        else ui_autorig_sidebar_ex(app, obj, a, false);
    } else {
        int shown = 0, idx[1];
        for (int b = 0; b < a->bone_count && app->mode == MODE_POSE; b++) {
            const Bone* bone = &a->bones[b];
            if (!(bone->select || b == a->active) || rig_props_of(s, obj, bone->name, idx, 1) == 0) continue;
            igPushID_Int(b);
            igSeparatorText(bone->name);
            ui_custom_props_panel(app, obj, bone->name, true);
            igPopID();
            shown++;
        }
        if (rig_props_of(s, obj, "", idx, 1)) {
            ui_custom_props_panel(app, obj, "", true);
            shown++;
        }
        if (!shown)
            igTextWrapped("%s", TR("Os ossos selecionados não têm propriedades (a troca IK / FK de um rig fica numa propriedade "
                                   "IK_FK). Rigs do auto-rig mostram aqui os módulos."));
    }
    ui_posedrag_rig_panel(app); // the options of the optional Pose by dragging tool for this rig (nothing when it is off)
}

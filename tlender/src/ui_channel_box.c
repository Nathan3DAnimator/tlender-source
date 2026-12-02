// The Channel Box strip (channel_box.h; plan item MI12) with the Layer Editor under it. Channel Box: the name of the
// active object, a row per channel: the key circle (a click keys or unkeys the channel on this frame), the name (a
// click selects the channel, Ctrl adds, Shift takes the ones in between; dragging a selected name sideways is the
// virtual slider) and the value (typed or dragged, for every selected object), colored by its state. With the mouse
// over the box, the Insert Keyframe key keys the selected channels (all of them when none is selected). Layer Editor:
// the scene's collections as Maya's display layers (visible, selectable, name), a new layer from the selection,
// the selection added to a layer, a layer removed.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app_collections.h"
#include "channel_box.h"
#include "ui.h"

static unsigned s_sel;      // the selected channels (1 << CbChannel)
static int s_anchor = -1;   // the last one clicked (Shift ranges from it)
static int s_slide = -1;    // the name being dragged, -1
static bool s_slid, s_edited;
static int s_layer = -1;    // the collection picked in the Layer Editor
static int s_rename = -1;
static char s_rename_text[TL_COLL_NAME_LEN];
static int s_drawn;

int ui_channel_box_drawn(void) { return s_drawn; }
unsigned ui_channel_box_selection(void) { return s_sel; }
void ui_channel_box_select(unsigned ch_mask) { s_sel = ch_mask & CB_ALL; }

int ui_channel_box_set(App* app, int ch, float value) {
    int n = cb_set_selected(&app->scene, ch, value);
    if (n) undo_push(app, N_("Channel Box"));
    return n;
}

int ui_channel_box_slide(App* app, float amount) {
    int n = cb_add_selected(&app->scene, s_sel, amount);
    if (n) undo_push(app, N_("Channel Box"));
    return n;
}

int ui_channel_box_key(App* app) {
    unsigned mask = s_sel & CB_KEYABLE ? s_sel : CB_ALL;
    int n = cb_key_selected(&app->scene, mask, (float)app->scene.frame_current);
    if (n) undo_push(app, N_("Inserir keyframe"));
    else app_set_status(app, "%s", TR("Channel Box: nenhum canal recebeu keyframe (selecione um objeto)"));
    return n;
}

int ui_channel_box_key_selected(App* app) {
    if (!(s_sel & CB_KEYABLE)) {
        app_set_status(app, "%s", TR("Selecione canais no Channel Box para pôr keyframe só neles"));
        return 0;
    }
    return ui_channel_box_key(app);
}

int ui_channel_box_delete_anim(App* app) {
    int n = cb_delete_anim_selected(&app->scene, s_sel);
    if (n) undo_push(app, N_("Excluir animação dos canais"));
    return n;
}

// Right click on the channels: Maya's Channel Box menu, the part about keys.
static void channel_menu(App* app) {
    if (!igBeginPopupContextWindow("##cb_menu", ImGuiPopupFlags_MouseButtonRight)) return;
    Scene* s = &app->scene;
    bool any = (s_sel & CB_KEYABLE) != 0;
    if (ui_menu_item(ICON_KEYFRAME_FILLED, TR(keymap_action_label(KM_KEY_SELECTED)), KM_KEY_SELECTED, false, any)) ui_channel_box_key_selected(app);
    if (ui_menu_item(ICON_KEYFRAME_FILLED, TR("Keyframe em todos os canais"), KM_INSERT_KEY, false, true)) {
        int n = cb_key_selected(s, CB_ALL, (float)s->frame_current);
        if (n) undo_push(app, N_("Inserir keyframe"));
    }
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Tirar o keyframe deste quadro"), -1, false, any)) {
        int n = cb_unkey_selected(s, s_sel, (float)s->frame_current);
        if (n) undo_push(app, N_("Excluir keyframe"));
    }
    if (ui_menu_item(ICON_NONE, TR("Excluir animação dos canais"), -1, false, any)) ui_channel_box_delete_anim(app);
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Selecionar todos os canais"), -1, false, true)) s_sel = CB_KEYABLE;
    if (ui_menu_item(ICON_NONE, TR("Limpar a seleção de canais"), -1, false, s_sel != 0)) s_sel = 0;
    igEndPopup();
}

static void click_channel(int ch) {
    ImGuiIO* io = igGetIO_Nil();
    unsigned bit = 1u << ch;
    if (io->KeyShift && s_anchor >= 0) {
        int a = s_anchor < ch ? s_anchor : ch, b = s_anchor < ch ? ch : s_anchor;
        for (int k = a; k <= b; k++) s_sel |= 1u << k;
    } else if (io->KeyCtrl) {
        s_sel ^= bit;
        s_anchor = ch;
    } else {
        s_sel = s_sel == bit ? 0 : bit; // a click on the only selected one clears
        s_anchor = ch;
    }
}

static void channels(App* app, float width) {
    Scene* s = &app->scene;
    ImGuiIO* io = igGetIO_Nil();
    float sc = app->ui_scale, h = igGetFrameHeight(), frame = (float)s->frame_current;
    int count = cb_objects(s, NULL, 0);
    if (count == 0) {
        igTextDisabled("%s", TR("Nada selecionado"));
        return;
    }
    int first[1];
    cb_objects(s, first, 1);
    char title[TL_NAME_LEN + 24];
    if (count > 1) snprintf(title, sizeof title, "%s  (+%d)", s->objects[first[0]].name, count - 1);
    else snprintf(title, sizeof title, "%s", s->objects[first[0]].name);
    igTextUnformatted(title, NULL);
    if (count > 1) igSetItemTooltip("%s", TR("Os valores são do objeto ativo; o que for digitado ou arrastado vale para todos os selecionados"));
    igSeparator();
    float circle = h * 0.5f, value_w = fmaxf(64.0f * sc, width * 0.36f), name_w = width - value_w - circle - 12.0f * sc;
    ImDrawList* dl = igGetWindowDrawList();
    for (int ch = 0; ch < CB_COUNT; ch++) {
        igPushID_Int(ch);
        int state = cb_state_selected(s, ch, frame);
        // the key circle (also what MI33's keying uses): filled red keyed here, pink animated, hollow static
        ImVec2_c p = igGetCursorScreenPos();
        bool keyable = cb_anim_channel(ch) >= 0;
        if (igInvisibleButton("##key", V2(circle, h), 0) && keyable) {
            unsigned bit = 1u << ch;
            int n = state == CB_STATE_KEYED ? cb_unkey_selected(s, bit, frame) : cb_key_selected(s, bit, frame);
            if (n) undo_push(app, state == CB_STATE_KEYED ? N_("Excluir keyframe") : N_("Inserir keyframe"));
        }
        if (keyable) {
            ui_tooltip(state == CB_STATE_KEYED ? TR("Tirar o keyframe deste canal neste quadro") : TR("Pôr um keyframe neste canal neste quadro"), -1);
            ImVec2_c c = V2(p.x + circle * 0.5f, p.y + h * 0.5f);
            float r = circle * 0.36f;
            if (state == CB_STATE_KEYED) ImDrawList_AddCircleFilled(dl, c, r, COL32(215, 60, 60, 255), 16);
            else ImDrawList_AddCircle(dl, c, r, state == CB_STATE_ANIMATED ? COL32(230, 130, 140, 255) : theme_with_alpha(g_theme.text, 0.35f), 16, 1.2f * sc);
        }
        igSameLine(0.0f, 4.0f * sc);
        // the name: selects; dragged sideways while selected, the virtual slider
        bool selected = (s_sel & (1u << ch)) != 0;
        if (igSelectable_Bool(TR(cb_label(ch)), selected, ImGuiSelectableFlags_None, V2(name_w, h))) {
            if (!s_slid) click_channel(ch);
        }
        if (igIsItemActivated()) {
            s_slide = ch;
            s_slid = false;
        }
        if (s_slide == ch && igIsItemActive() && ch != CB_VIS && fabsf(io->MouseDelta.x) > 0.0f &&
            (s_slid || fabsf(igGetMouseDragDelta(ImGuiMouseButton_Left, 3.0f * sc).x) > 0.0f)) {
            if (!(s_sel & (1u << ch))) { // dragging a name that isn't selected: it alone
                s_sel = 1u << ch;
                s_anchor = ch;
            }
            float speed = (io->KeyCtrl ? 0.1f : io->KeyShift ? 10.0f : 1.0f);
            unsigned angles = s_sel & ((1u << CB_RX) | (1u << CB_RY) | (1u << CB_RZ)), rest = s_sel & ~angles;
            int n = cb_add_selected(s, rest, io->MouseDelta.x * 0.01f * speed) + cb_add_selected(s, angles, io->MouseDelta.x * 0.5f * speed);
            if (n) s_slid = s_edited = true;
            igSetMouseCursor(ImGuiMouseCursor_ResizeEW);
        }
        if (s_slide == ch && igIsItemDeactivated()) {
            if (s_slid && s_edited) undo_push(app, N_("Channel Box"));
            s_slide = -1;
            s_edited = false;
        }
        if (igIsItemHovered(ImGuiHoveredFlags_ForTooltip) && s_slide < 0 && ch != CB_VIS)
            ui_tooltip(TR("Clique seleciona o canal (Ctrl soma, Shift pega os do meio). Arrastar para os lados muda o valor dos canais selecionados "
                          "em todos os objetos selecionados (Ctrl: devagar, Shift: rápido)."), -1);
        igSameLine(0.0f, 4.0f * sc);
        // the value: colored by the state, for every selected object
        float v = cb_get(s, first[0], ch);
        if (ch == CB_VIS) {
            bool on = v > 0.5f;
            if (igCheckbox("##vis", &on) && cb_set_selected(s, ch, on ? 1.0f : 0.0f)) undo_push(app, on ? N_("Reexibir") : N_("Ocultar"));
        } else {
            int colors = 0;
            if (state != CB_STATE_STATIC) {
                ImU32 bg = state == CB_STATE_KEYED ? COL32(205, 60, 60, 255) : COL32(222, 126, 136, 255);
                igPushStyleColor_U32(ImGuiCol_FrameBg, bg);
                igPushStyleColor_U32(ImGuiCol_FrameBgHovered, bg);
                igPushStyleColor_U32(ImGuiCol_Text, COL32(20, 20, 20, 255));
                colors = 3;
            }
            igSetNextItemWidth(-1.0f);
            const char* fmt = cb_mixed(s, ch) ? "%.3f *" : "%.3f"; // the star: the selected objects differ
            if (igDragFloat("##value", &v, cb_is_angle(ch) ? 0.5f : 0.01f, 0.0f, 0.0f, fmt, 0) && cb_set_selected(s, ch, v)) s_edited = true;
            if (igIsItemDeactivatedAfterEdit()) {
                undo_push(app, N_("Channel Box"));
                s_edited = false;
            }
            if (colors) igPopStyleColor(colors);
        }
        igPopID();
    }
    channel_menu(app);
    // the Insert Keyframe key over the box: the selected channels (all of them when none is selected)
    if (igIsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !io->WantTextInput && input_action(app, KM_INSERT_KEY)) ui_channel_box_key(app);
}

// --- the Layer Editor: the collections as display layers -------------------------------------------------------------------

int ui_layer_editor_new(App* app) {
    Scene* s = &app->scene;
    bool any = scene_selected_count(s) > 0;
    int c = any ? app_coll_new_with_selected(app, 0, "layer", true) : app_coll_new(app, 0);
    if (c > 0) s_layer = c;
    return c;
}

static void layers(App* app, float width) {
    Scene* s = &app->scene;
    float sc = app->ui_scale, h = igGetFrameHeight();
    igSeparatorText(TR("Camadas de exibição"));
    if (!scene_colls_ensure(s)) return;
    if (igSmallButton(TR("Nova"))) ui_layer_editor_new(app);
    ui_tooltip(TR("Nova camada; com objetos selecionados, eles vão para ela"), -1);
    igSameLine(0.0f, 4.0f * sc);
    bool picked = s_layer > 0 && s_layer < s->colls.count;
    igBeginDisabled(!picked || scene_selected_count(s) == 0);
    if (igSmallButton(TR("Adicionar"))) app_coll_move_selected(app, s_layer, false);
    igEndDisabled();
    ui_tooltip(TR("Os objetos selecionados vão para a camada escolhida"), -1);
    igSameLine(0.0f, 4.0f * sc);
    igBeginDisabled(!picked);
    if (igSmallButton(TR("Excluir"))) {
        app_coll_delete(app, s_layer, false); // the layer goes, its objects stay in the scene
        s_layer = -1;
    }
    igEndDisabled();
    ui_tooltip(TR("Exclui a camada escolhida; os objetos dela ficam na cena"), -1);
    float toggle = h * 1.1f, name_w = width - 2.0f * (toggle + 2.0f * sc) - 4.0f * sc;
    for (int c = 1; c < s->colls.count; c++) {
        Collection* col = &s->colls.items[c];
        igPushID_Int(1000 + c);
        bool visible = !col->hide, pickable = !col->hide_select;
        if (ui_icon_button("##v", visible ? ICON_EYE_OPEN : ICON_EYE_CLOSED, false, NULL)) {
            col->hide = visible;
            app_coll_flags_changed(app, N_("Ocultar"));
        }
        ui_tooltip(TR("Visível"), -1);
        igSameLine(0.0f, 2.0f * sc);
        if (igSelectable_Bool(pickable ? " " : "R", !pickable, ImGuiSelectableFlags_None, V2(toggle * 0.7f, h))) {
            col->hide_select = pickable;
            app_coll_flags_changed(app, N_("Selecionável"));
        }
        ui_tooltip(TR("R: os objetos da camada aparecem mas não são selecionados (referência)"), -1);
        igSameLine(0.0f, 2.0f * sc);
        if (s_rename == c) {
            igSetNextItemWidth(name_w);
            if (igInputText("##name", s_rename_text, sizeof s_rename_text, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll, NULL, NULL)) {
                if (s_rename_text[0]) {
                    scene_coll_rename(s, c, s_rename_text);
                    undo_push(app, N_("Renomear"));
                }
                s_rename = -1;
            } else if (igIsItemDeactivated()) {
                s_rename = -1;
            }
        } else {
            if (igSelectable_Bool(col->name, s_layer == c, ImGuiSelectableFlags_AllowDoubleClick, V2(name_w, h))) {
                s_layer = c;
                if (igIsMouseDoubleClicked_Nil(ImGuiMouseButton_Left)) {
                    s_rename = c;
                    snprintf(s_rename_text, sizeof s_rename_text, "%s", col->name);
                }
            }
            if (igIsItemHovered(ImGuiHoveredFlags_ForTooltip)) ui_tooltip(TR("Clique escolhe a camada; duplo clique renomeia"), -1);
        }
        igPopID();
    }
    if (s->colls.count <= 1) igTextDisabled("%s", TR("Nenhuma camada"));
}

void ui_channel_box_draw(App* app, float width, float height) {
    s_drawn++;
    if (width < 90.0f * app->ui_scale) return;
    igBeginChild_Str("##channel_box", V2(width, height), ImGuiChildFlags_None, 0);
    float inner = igGetContentRegionAvail().x;
    channels(app, inner);
    ui_posedrag_channel_box(app, inner); // the handle of the optional Pose by dragging tool (nothing when it is off)
    igSpacing();
    layers(app, inner);
    igEndChild();
}

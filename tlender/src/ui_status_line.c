// The Status Line strip (plan item MI9; Maya's): the menu set, the file and undo buttons, the selection masks (which
// kinds of object a click or a box selects), the snapping (on / off and what it snaps to), the history and the render
// buttons. Each button is a row of a table: what it shows and what it does, so the in-app test presses every one.
#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "view3d.h"

typedef enum SlKind { SL_ACTION = 0, SL_MASK, SL_SNAP_ON, SL_SNAP_ELEMENT, SL_GAP } SlKind;
typedef struct SlButton {
    int kind;
    IconId icon;
    int value;         // the KmAction, the ObjectType or the SnapElement bit
    const char* label; // msgid of the tooltip (an action shows its own name)
} SlButton;

static const SlButton BUTTONS[] = {
    { SL_ACTION, ICON_FILE_NEW, KM_FILE_NEW, NULL },
    { SL_ACTION, ICON_FILE_OPEN, KM_FILE_OPEN, NULL },
    { SL_ACTION, ICON_FILE_SAVE, KM_FILE_SAVE, NULL },
    { SL_ACTION, ICON_UNDO, KM_UNDO, NULL },
    { SL_ACTION, ICON_REDO, KM_REDO, NULL },
    { SL_GAP, ICON_NONE, 0, NULL },
    { SL_MASK, ICON_MESH, OBJ_MESH, N_("Selecionar malhas") },
    { SL_MASK, ICON_CURVE, OBJ_CURVE, N_("Selecionar curvas") },
    { SL_MASK, ICON_LIGHT, OBJ_LIGHT, N_("Selecionar luzes") },
    { SL_MASK, ICON_CAMERA, OBJ_CAMERA, N_("Selecionar câmeras") },
    { SL_MASK, ICON_ARMATURE, OBJ_ARMATURE, N_("Selecionar armatures") },
    { SL_MASK, ICON_EMPTY, OBJ_EMPTY, N_("Selecionar empties") },
    { SL_GAP, ICON_NONE, 0, NULL },
    { SL_SNAP_ON, ICON_HS_SNAP, 0, N_("Snapping (encaixe): ligado/desligado; Ctrl durante a transformação inverte") },
    { SL_SNAP_ELEMENT, ICON_GRID, SNAP_INCREMENT, N_("Encaixar na grade (incremento)") },
    { SL_SNAP_ELEMENT, ICON_VERTEX_SEL, SNAP_VERTEX, N_("Encaixar em vértices") },
    { SL_SNAP_ELEMENT, ICON_EDGE_SEL, SNAP_EDGE, N_("Encaixar em arestas") },
    { SL_SNAP_ELEMENT, ICON_FACE_SEL, SNAP_FACE, N_("Encaixar em faces") },
    { SL_GAP, ICON_NONE, 0, NULL },
    { SL_ACTION, ICON_MODIFIER, KM_DELETE_HISTORY, NULL },
    { SL_GAP, ICON_NONE, 0, NULL },
    { SL_ACTION, ICON_RENDER, KM_RENDER_IMAGE, NULL },
    { SL_ACTION, ICON_FILM, KM_RENDER_ANIMATION, NULL },
    { SL_ACTION, ICON_EDITOR_IMAGE, KM_RENDER_VIEW, NULL },
};
#define BUTTON_COUNT ((int)(sizeof BUTTONS / sizeof BUTTONS[0]))
static int s_drawn;

int ui_status_line_drawn(void) { return s_drawn; }
int ui_status_line_buttons(void) { return BUTTON_COUNT; }
int ui_status_line_button_kind(int index) { return index >= 0 && index < BUTTON_COUNT ? BUTTONS[index].kind : -1; }
int ui_status_line_button_value(int index) { return index >= 0 && index < BUTTON_COUNT ? BUTTONS[index].value : -1; }

static bool button_on(const App* app, const SlButton* b) {
    switch (b->kind) {
    case SL_MASK: return view3d_type_selectable(b->value);
    case SL_SNAP_ON: return app->scene.snap.on;
    case SL_SNAP_ELEMENT: return (app->scene.snap.elements & b->value) != 0;
    case SL_ACTION: return b->value == KM_RENDER_VIEW && app->show_render;
    default: return false;
    }
}

bool ui_status_line_press(App* app, int index) {
    if (index < 0 || index >= BUTTON_COUNT) return false;
    const SlButton* b = &BUTTONS[index];
    SnapSettings* snap = &app->scene.snap;
    switch (b->kind) {
    case SL_ACTION:
        ui_command_record(app, 'a', keymap_action_id((KmAction)b->value));
        ui_action_run(app, b->value, ED_VIEW3D);
        return true;
    case SL_MASK: {
        unsigned bit = 1u << b->value;
        view3d_set_select_mask(view3d_select_mask() ^ bit);
        return true;
    }
    case SL_SNAP_ON: snap->on = !snap->on; return true;
    case SL_SNAP_ELEMENT: snap->elements = (uint8_t)(snap->elements ^ b->value); return true;
    default: return false;
    }
}

void ui_status_line_draw(App* app, float right) {
    float sc = app->ui_scale;
    s_drawn++;
    // the menu set (the menu bar leaves its own selector out while this strip shows it)
    int sets = ui_menus_set_count(app);
    if (sets > 0) {
        int active = ui_menus_set_active(app);
        igSetNextItemWidth(118.0f * sc);
        if (igBeginCombo("##sl_menu_set", TR(ui_menus_set_name(app, active)), 0)) {
            for (int i = 0; i < sets; i++)
                if (igSelectable_Bool(TR(ui_menus_set_name(app, i)), i == active, 0, V2(0, 0))) ui_menus_set_pick(app, i);
            igEndCombo();
        }
        ui_tooltip(TR("Conjunto de menus: os menus à direita mudam com ele"), -1);
        igSameLine(0.0f, 10.0f * sc);
    }
    for (int i = 0; i < BUTTON_COUNT; i++) {
        const SlButton* b = &BUTTONS[i];
        if (b->kind == SL_GAP) { // a thin line between the sections
            ImVec2_c p = igGetCursorScreenPos();
            float h = igGetFrameHeight();
            ImDrawList_AddLine(igGetWindowDrawList(), V2(p.x + 3.0f * sc, p.y + 2.0f), V2(p.x + 3.0f * sc, p.y + h - 2.0f), theme_with_alpha(g_theme.text, 0.25f), 1.0f);
            igDummy(V2(7.0f * sc, h));
            igSameLine(0.0f, 2.0f * sc);
            continue;
        }
        if (igGetCursorScreenPos().x + igGetFrameHeight() > right) break; // a narrow window: what fits
        igPushID_Int(i);
        if (ui_icon_button("##sl", b->icon, button_on(app, b), NULL)) ui_status_line_press(app, i);
        if (b->kind == SL_ACTION) ui_tooltip(keymap_action_label((KmAction)b->value), b->value);
        else ui_tooltip(TR(b->label), b->kind == SL_SNAP_ON ? KM_SNAP_TOGGLE : -1);
        igPopID();
        igSameLine(0.0f, 2.0f * sc);
    }
    igNewLine();
}

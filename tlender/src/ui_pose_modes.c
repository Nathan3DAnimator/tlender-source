// The optional Pose by dragging tool in the interface modes (plan item AM30): where each profile keeps its tools, the
// tool gets an entry, and only an entry: nothing that was there moves, is renamed or changes (rule 15.0 of the plan).
// - The 3D view's toolbar (T): a button in Pose Mode. A profile with a Tool Box strip (Maya's) shows the same toolbar
//   in the strip, so the button is in the Tool Box there.
// - The Shelf (Maya's): buttons at the end of the Animation tab.
// - The Channel Box (Maya's): the channels of the handle (which one, pinned, where it is).
// - The Pose menu: the tool's switch and its pins.
// - The handle's own menu (right click on a handle, in every profile): pin, mirror, reset, as Maya's marking menu of
//   an effector.
// Every entry is drawn by code and only while the pose tools are on in Preferences and an armature is in Pose Mode:
// with the switch off none of them exists.
#include <stdio.h>
#include <string.h>

#include "charmap.h"
#include "pose_drag.h"
#include "ui.h"

static struct {
    int toolbar, shelf, channel, menu, popup; // how many times each entry was drawn (the in-app test reads them)
    int handle;                               // the handle the Channel Box and the handle's menu show
    bool open_menu;
} m;

void ui_posedrag_mode_counts(int* toolbar, int* shelf, int* channel, int* menu, int* popup) {
    *toolbar = m.toolbar, *shelf = m.shelf, *channel = m.channel, *menu = m.menu, *popup = m.popup;
}

// The tool's switch as one action: turning it on prepares the rig (its character definition) when it has none.
bool ui_posedrag_toggle(App* app) {
    if (!ui_posedrag_available(app)) return false;
    bool on = !ui_posedrag_switch();
    if (on && !ui_posedrag_prepare(app)) {
        app_set_status(app, "%s", TR("Não achei o quadril deste rig; confira a Definição de personagem na aba Dados"));
        return false;
    }
    ui_posedrag_set_on(app, on);
    app_set_status(app, "%s", on ? TR("Pose por arrasto ligada: arraste as alças do personagem") : TR("Pose por arrasto desligada"));
    return on;
}

void ui_posedrag_toolbar_items(App* app) {
    if (!ui_posedrag_available(app)) return;
    m.toolbar++;
    ui_toolbar_group();
    ui_toolbar_group_key(N_("Pose por arrasto"));
    igPushID_Str("posedrag");
    if (ui_toolbar_button("##posedrag", ICON_POSE, ui_posedrag_switch(), TR("Pose por arrasto"),
                          TR("Liga ou desliga as alças da ferramenta Pose por arrasto: arraste a mão, o pé, o quadril, o peito ou a cabeça e o corpo acompanha"), -1, false))
        ui_posedrag_toggle(app);
    igPopID();
}

void ui_posedrag_shelf_items(App* app, const char* tab, bool first, float gap) {
    if (!ui_posedrag_available(app) || !tab || strcmp(tab, "Animation") != 0) return;
    m.shelf++;
    if (!first) {
        igSameLine(0.0f, gap);
        igDummy(V2(6.0f * app->ui_scale, 1.0f));
        igSameLine(0.0f, gap);
    }
    if (igButton(TR("Pose por arrasto"), V2(0, 0))) ui_posedrag_toggle(app);
    igSetItemTooltip("%s", TR("Liga ou desliga as alças da ferramenta Pose por arrasto: arraste a mão, o pé, o quadril, o peito ou a cabeça e o corpo acompanha"));
    if (!ui_posedrag_on(app)) return;
    igSameLine(0.0f, gap);
    if (igButton(TR("Travar os dois pés"), V2(0, 0))) ui_posedrag_pin_feet(app);
    igSameLine(0.0f, gap);
    if (igButton(TR("Soltar tudo"), V2(0, 0))) ui_posedrag_unpin_all(app);
}

void ui_posedrag_menu_items(App* app) {
    if (!ui_posedrag_available(app)) return;
    m.menu++;
    igSeparator();
    if (ui_menu_item(ICON_POSE, TR("Pose por arrasto"), -1, ui_posedrag_switch(), true)) ui_posedrag_toggle(app);
    if (!ui_posedrag_on(app)) return;
    if (ui_menu_item(ICON_PIN, TR("Travar os dois pés"), -1, false, true)) ui_posedrag_pin_feet(app);
    if (ui_menu_item(ICON_NONE, TR("Soltar tudo"), -1, false, true)) ui_posedrag_unpin_all(app);
}

// The handle the Channel Box and the handle's menu show (the last one clicked; the hips at first).
int ui_posedrag_active_handle(void) { return m.handle; }
void ui_posedrag_set_active_handle(int handle) {
    if (handle >= 0 && handle < PH_COUNT) m.handle = handle;
}

void ui_posedrag_channel_box(App* app, float width) {
    if (!ui_posedrag_on(app)) return;
    m.channel++;
    PoseDrag* d = ui_posedrag_state();
    igSpacing();
    igSeparatorText(TR("Pose por arrasto"));
    const char* names[PH_COUNT];
    for (int h = 0; h < PH_COUNT; h++) names[h] = TR(posehandle_name(h));
    igSetNextItemWidth(width);
    igCombo_Str_arr("##pdhandle", &m.handle, names, PH_COUNT, -1);
    bool pinned = d->pin[m.handle];
    if (igCheckbox(TR("Preso"), &pinned)) ui_posedrag_pin(app, m.handle, pinned ? 1 : 0);
    vec3 w;
    if (ui_posedrag_handle_world(app, m.handle, &w)) {
        igText("X  %.3f", w.x);
        igText("Y  %.3f", w.y);
        igText("Z  %.3f", w.z);
    } else igTextDisabled("%s", TR("Sem osso no mapa"));
}

// The handle's menu: what its entries do (also what the in-app test calls).
enum { PHA_PIN = 0, PHA_MIRROR, PHA_RESET, PHA_PIN_FEET, PHA_UNPIN_ALL };
bool ui_posedrag_handle_action(App* app, int handle, int action) {
    if (!ui_posedrag_on(app) || handle < 0 || handle >= PH_COUNT) return false;
    Armature* a = app_pose_armature(app);
    if (!a || !a->charmap) return false;
    int role = posehandle_role(a->charmap, handle), side = charrole_side(role);
    switch (action) {
    case PHA_PIN: ui_posedrag_pin(app, handle, -1); return true;
    case PHA_MIRROR: return ui_posedrag_mirror(app, side == 1 ? PMIR_LEFT_TO_RIGHT : side == 2 ? PMIR_RIGHT_TO_LEFT : PMIR_FLIP) > 0;
    case PHA_RESET: return ui_posedrag_reset(app, role == CR_HIPS ? PRG_ALL : poseregion_of_role(role), PRS_REFERENCE) > 0;
    case PHA_PIN_FEET: return ui_posedrag_pin_feet(app) > 0;
    case PHA_UNPIN_ALL: ui_posedrag_unpin_all(app); return true;
    default: return false;
    }
}

void ui_posedrag_handle_menu_open(int handle) {
    ui_posedrag_set_active_handle(handle);
    m.open_menu = true;
}

void ui_posedrag_handle_menu_draw(App* app) {
    if (m.open_menu) {
        igOpenPopup_Str("##posedrag_handle", 0);
        m.open_menu = false;
    }
    if (!igBeginPopup("##posedrag_handle", 0)) return;
    m.popup++;
    PoseDrag* d = ui_posedrag_state();
    Armature* a = app_pose_armature(app);
    int side = a && a->charmap ? charrole_side(posehandle_role(a->charmap, m.handle)) : 0;
    igTextDisabled("%s", TR(posehandle_name(m.handle)));
    igSeparator();
    if (igMenuItem_Bool(d->pin[m.handle] ? TR("Soltar") : TR("Prender"), NULL, false, true)) ui_posedrag_handle_action(app, m.handle, PHA_PIN);
    if (igMenuItem_Bool(side ? TR("Espelhar este lado para o outro") : TR("Inverter a pose inteira"), NULL, false, true)) ui_posedrag_handle_action(app, m.handle, PHA_MIRROR);
    if (igMenuItem_Bool(TR("Voltar a região à pose de referência"), NULL, false, true)) ui_posedrag_handle_action(app, m.handle, PHA_RESET);
    igSeparator();
    if (igMenuItem_Bool(TR("Travar os dois pés"), NULL, false, true)) ui_posedrag_handle_action(app, m.handle, PHA_PIN_FEET);
    if (igMenuItem_Bool(TR("Soltar tudo"), NULL, false, true)) ui_posedrag_handle_action(app, m.handle, PHA_UNPIN_ALL);
    igEndPopup();
}

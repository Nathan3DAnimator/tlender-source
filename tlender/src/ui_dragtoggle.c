// Blender's drag toggle: pressing a toggle flips it at once and, while the button is held, every toggle of the same
// kind the mouse passes over takes the same state (the Outliner's eyes and cameras, a column of checkboxes). The
// checkboxes go through it by themselves (igCheckbox is a macro of ui.h); custom toggles call ui_drag_toggle.
#include <math.h>

#include "ui.h"
#include "ui_drag.h"

static struct {
    bool active;       // the left button went down on a toggle and is held
    int kind;
    bool target;       // the state the first toggle took
    ImGuiID start_id;  // that toggle (its release, reported by ImGui as a click, is swallowed)
} s_dt;

static bool item_disabled(void) {
    return (igGetCurrentContext()->LastItemData.ItemFlags & ImGuiItemFlags_Disabled) != 0;
}

bool ui_drag_toggle(int kind, bool on) {
    ImGuiIO* io = igGetIO_Nil();
    ImGuiID id = igGetItemID();
    if (igIsItemActivated() && io->MouseClicked[ImGuiMouseButton_Left] && !io->KeyCtrl && !io->KeyShift && !io->KeyAlt) {
        s_dt.active = true;
        s_dt.kind = kind;
        s_dt.target = !on;
        s_dt.start_id = id;
        return true;
    }
    if (!s_dt.active || kind != s_dt.kind || id == s_dt.start_id || on == s_dt.target || item_disabled() ||
        !io->MouseDown[ImGuiMouseButton_Left])
        return false;
    ImVec2_c mn = igGetItemRectMin(), mx = igGetItemRectMax();
    float r[4] = { mn.x, mn.y, mx.x, mx.y };
    return ui_segment_hits_rect(io->MousePos.x - io->MouseDelta.x, io->MousePos.y - io->MouseDelta.y, io->MousePos.x,
                                io->MousePos.y, r);
}

bool ui_drag_toggle_started_here(void) { return s_dt.start_id != 0 && igGetItemID() == s_dt.start_id; }

static bool checkbox_hook(bool clicked, bool* v);
bool ui_checkbox_hook(bool clicked, bool* v) { return ui_ap_post(v, 0, 1, checkbox_hook(clicked, v)); }

static bool checkbox_hook(bool clicked, bool* v) {
    if (clicked && ui_drag_toggle_started_here()) { // the release of the one that started: it flipped at the press
        *v = !*v;
        return false;
    }
    if (clicked) return true; // Ctrl / Shift click, the keyboard: ImGui's own toggle
    if (ui_drag_toggle(UI_DT_CHECKBOX, *v)) {
        *v = !*v;
        // ImGui only lets the active item (or any item when none is active) be marked edited; during the drag the
        // checkbox where it started is the active one (tlender-reports issue 125). The return value says it changed.
        ImGuiID id = igGetItemID(), act = igGetActiveID();
        if (act == 0 || act == id) igMarkItemEdited(id);
        return true;
    }
    return false;
}

void ui_drag_toggle_end_frame(void) {
    if (!igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
        s_dt.active = false;
        s_dt.start_id = 0;
    }
}

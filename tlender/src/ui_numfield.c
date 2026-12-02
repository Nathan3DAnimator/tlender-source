// Blender's number field: the < and > arrows at its ends (shown while the mouse is over it) step the value down / up
// (integers by 1, floats by the property's step), a click in the middle types a value and a drag changes it (the drag
// itself, its speed and Shift, are ui_input.c's). ui_prop_float / ui_prop_int draw every property row with it (the
// modifiers' panels and the other Properties tabs).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "ui_numfield.h"

static bool num_field(const char* id, ImGuiDataType type, void* v, float speed, double step, double lo, double hi,
                      const char* fmt, bool* edited) {
    float w = igCalcItemWidth(), h = igGetFrameHeight();
    ImVec2_c p = igGetCursorScreenPos();
    float aw = fminf(h * 0.85f, w * 0.22f); // each arrow's zone
    ImGuiID gid = igGetID_Str(id);
    bool active = igGetActiveID() == gid;
    bool typing = active && igGetIO_Nil()->WantTextInput;
    char lid[160], rid[160];
    snprintf(lid, sizeof lid, "%s##num<", id);
    snprintf(rid, sizeof rid, "%s##num>", id);
    // an arrow held down is the active item, and then the window doesn't count as hovered: it must stay submitted
    // until the release (its click)
    ImGuiID act = igGetActiveID();
    bool held = act && (act == igGetID_Str(lid) || act == igGetID_Str(rid));
    bool over = (held || igIsWindowHovered(ImGuiHoveredFlags_ChildWindows)) &&
                igIsMouseHoveringRect(p, V2(p.x + w, p.y + h), true);
    bool arrows = (over || active || held) && !typing && w > aw * 3.0f;
    bool changed = false;
    *edited = false;
    int dir = 0;
    bool hl = false, hr = false;
    if (arrows) { // submitted first: they keep the hover over their zones (the drag below doesn't take those clicks)
        igSetCursorScreenPos(p);
        if (igInvisibleButton(lid, V2(aw, h), 0)) dir = -1;
        hl = igIsItemHovered(0);
        igSetCursorScreenPos(V2(p.x + w - aw, p.y));
        if (igInvisibleButton(rid, V2(aw, h), 0)) dir = 1;
        hr = igIsItemHovered(0);
        igSetCursorScreenPos(p);
    }
    if (dir) {
        if (type == ImGuiDataType_Float) *(float*)v = (float)ui_num_step_value(*(float*)v, dir, step, lo, hi, false);
        else *(int*)v = (int)ui_num_step_value(*(int*)v, dir, step, lo, hi, true);
        changed = *edited = true; // one click, one step (and one undo step)
    }
    igSetNextItemWidth(w);
    bool r;
    ImGuiSliderFlags fl = lo < hi ? ImGuiSliderFlags_AlwaysClamp : 0;
    if (type == ImGuiDataType_Float) {
        float flo = (float)lo, fhi = (float)hi;
        r = igDragScalar(id, type, v, speed, lo < hi ? &flo : NULL, lo < hi ? &fhi : NULL, fmt, fl);
    } else {
        int ilo = (int)lo, ihi = (int)hi;
        r = igDragScalar(id, type, v, speed, lo < hi ? &ilo : NULL, lo < hi ? &ihi : NULL, fmt, fl);
    }
    changed = changed || r;
    *edited = *edited || igIsItemDeactivatedAfterEdit();
    if (arrows) { // the arrow glyphs over the field's ends
        ImDrawList* dl = igGetWindowDrawList();
        float cy = p.y + h * 0.5f, s = h * 0.18f;
        ImU32 dim = igGetColorU32_Col(ImGuiCol_TextDisabled, 1.0f), lit = igGetColorU32_Col(ImGuiCol_Text, 1.0f);
        float lx = p.x + aw * 0.5f, rx = p.x + w - aw * 0.5f;
        ImDrawList_AddTriangleFilled(dl, V2(lx - s * 0.6f, cy), V2(lx + s * 0.6f, cy - s), V2(lx + s * 0.6f, cy + s), hl ? lit : dim);
        ImDrawList_AddTriangleFilled(dl, V2(rx + s * 0.6f, cy), V2(rx - s * 0.6f, cy + s), V2(rx - s * 0.6f, cy - s), hr ? lit : dim);
    }
    return changed;
}

bool ui_num_float(const char* id, float* v, float speed, float step, float lo, float hi, const char* fmt, bool* edited) {
    return num_field(id, ImGuiDataType_Float, v, speed, step > 0.0f ? step : ui_num_step_of_format(fmt), lo, hi, fmt, edited);
}

bool ui_num_int(const char* id, int* v, float speed, int step, int lo, int hi, const char* fmt, bool* edited) {
    return num_field(id, ImGuiDataType_S32, v, speed, step > 0 ? step : 1, lo, hi, fmt, edited);
}

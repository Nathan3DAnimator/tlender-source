// Ctrl+C / Ctrl+V over a property field, as in Blender (ui_but_copy / ui_but_paste): the number under the mouse goes to
// the system clipboard as text and back; Ctrl+Alt+C / Ctrl+Alt+V copy and paste the whole vector ("[1, 2, 3]"); a
// color copies "[r, g, b, a]". Every number and color widget of the UI files comes here through the macros in ui.h
// (ui_field_*_hook after the ImGui call), so the hover test and the keys cost nothing when nothing is pressed. A paste
// reports the field as edited and deactivated, so the caller's undo / autokey code runs as after a drag.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "clipboard.h"
#include "num_limits.h"
#include "ui.h"

static int s_hover_frame = -100; // the last frame a hooked field was under the mouse
static float* s_vec;             // ui_field_vector_begin: the vector the next separate fields belong to
static int s_vec_n;

bool ui_field_hovered_recently(void) { return s_hover_frame >= igGetFrameCount() - 1; }

void ui_field_vector_begin(float* v, int n) {
    s_vec = v;
    s_vec_n = n;
}

void ui_field_vector_end(void) {
    s_vec = NULL;
    s_vec_n = 0;
}

// Plain text of a number: the shortest that reads back the same float.
static void put_float(char* out, size_t cap, double v) {
    snprintf(out, cap, "%.9g", v);
    for (int prec = 1; prec <= 9; prec++) { // shortest round trip
        char buf[64];
        snprintf(buf, sizeof buf, "%.*g", prec, v);
        if ((float)strtod(buf, NULL) == (float)v) {
            snprintf(out, cap, "%s", buf);
            return;
        }
    }
}

static void copy_array(const double* v, int n, bool brackets) {
    char text[512];
    size_t len = 0;
    if (brackets) text[len++] = '[';
    for (int i = 0; i < n && len + 40 < sizeof text; i++) {
        char num[64];
        put_float(num, sizeof num, v[i]);
        len += (size_t)snprintf(text + len, sizeof text - len, "%s%s", i ? ", " : "", num);
    }
    if (brackets) text[len++] = ']';
    text[len] = '\0';
    igSetClipboardText(text);
}

// The last item counts as edited and released: IsItemDeactivatedAfterEdit() is true for the caller.
static void mark_edited(void) {
    ImGuiContext* g = igGetCurrentContext();
    g->LastItemData.StatusFlags |= ImGuiItemStatusFlags_HasDeactivated | ImGuiItemStatusFlags_Deactivated |
                                   ImGuiItemStatusFlags_Edited;
    g->DeactivatedItemData.ID = g->LastItemData.ID;
    g->DeactivatedItemData.ElapseFrame = g->FrameCount;
    g->DeactivatedItemData.HasBeenEditedBefore = true;
}

typedef enum ClipKey { CLIP_NONE, CLIP_COPY, CLIP_PASTE, CLIP_COPY_ALL, CLIP_PASTE_ALL } ClipKey;

// The key pressed over the last item (which counts as hovered for the keymap), or none.
static ClipKey hovered_key(void) {
    if (!igIsItemHovered(ImGuiHoveredFlags_None) || igIsItemActive()) return CLIP_NONE;
    s_hover_frame = igGetFrameCount();
    ImGuiIO* io = igGetIO_Nil();
    if (!io->KeyCtrl || io->KeyShift || io->WantTextInput) return CLIP_NONE;
    if (igIsKeyPressed_Bool(ImGuiKey_C, false)) return io->KeyAlt ? CLIP_COPY_ALL : CLIP_COPY;
    if (igIsKeyPressed_Bool(ImGuiKey_V, false)) return io->KeyAlt ? CLIP_PASTE_ALL : CLIP_PASTE;
    return CLIP_NONE;
}

// The component under the mouse of an item showing n fields side by side.
static int component_under_mouse(int n) {
    if (n <= 1) return 0;
    ImVec2_c a = igGetItemRectMin(), b = igGetItemRectMax();
    float w = b.x - a.x;
    int k = w > 0.0f ? (int)((igGetIO_Nil()->MousePos.x - a.x) / (w / (float)n)) : 0;
    return k < 0 ? 0 : (k >= n ? n - 1 : k);
}

static bool hook(bool changed, void* v, int n, bool is_int) {
    ClipKey k = hovered_key();
    if (k == CLIP_NONE) return changed;
    // A vector drawn as separate fields (ui_field_vector_begin): Ctrl+Alt takes all of it
    bool whole_ext = (k == CLIP_COPY_ALL || k == CLIP_PASTE_ALL) && n == 1 && s_vec && !is_int;
    float* vf = whole_ext ? s_vec : (float*)v;
    int* vi = (int*)v;
    int count = whole_ext ? s_vec_n : n;
    int first = 0;
    if (k == CLIP_COPY || k == CLIP_PASTE) {
        first = component_under_mouse(n);
        count = 1;
    }
    double vals[16];
    if (count > 16) count = 16;
    if (k == CLIP_COPY || k == CLIP_COPY_ALL) {
        for (int i = 0; i < count; i++) vals[i] = is_int ? (double)vi[first + i] : (double)vf[first + i];
        copy_array(vals, count, count > 1);
        return changed;
    }
    const char* text = igGetClipboardText();
    int got = text ? clipboard_parse_numbers(text, vals, count) : 0;
    if (!got) return changed;
    double hlo, hhi; // the field's hard range (num_limits.h): a pasted number goes past the slider, as typed
    num_limits_last(&hlo, &hhi);
    for (int i = 0; i < got; i++) {
        double x = num_limits_clamp(vals[i], hlo, hhi, is_int);
        if (is_int) vi[first + i] = (int)lround(x);
        else vf[first + i] = (float)x;
    }
    mark_edited();
    return true;
}

bool ui_field_float_hook(bool changed, float* v, int n) { return ui_ap_post(v, 0, n, hook(changed, v, n, false)); }
bool ui_field_int_hook(bool changed, int* v, int n) { return ui_ap_post(v, 0, n, hook(changed, v, n, true)); }

bool ui_field_scalar_hook(bool changed, int type, void* v) {
    if (type == ImGuiDataType_Float) return ui_ap_post(v, 0, 1, hook(changed, v, 1, false));
    if (type == ImGuiDataType_S32) return ui_ap_post(v, 0, 1, hook(changed, v, 1, true));
    return ui_ap_post(v, 0, 1, changed);
}

// Colors: Ctrl+C copies "[r, g, b, a]" (a = 1 for RGB), Ctrl+V takes 3 or 4 numbers (Blender's ui_but_copy_color).
static bool color_hook(bool changed, float* v, int n);
bool ui_field_color_hook(bool changed, float* v, int n) { return ui_ap_post(v, 0, n, color_hook(changed, v, n)); }

static bool color_hook(bool changed, float* v, int n) {
    ClipKey k = hovered_key();
    if (k == CLIP_NONE) return changed;
    if (k == CLIP_COPY || k == CLIP_COPY_ALL) {
        double vals[4] = { v[0], v[1], v[2], n == 4 ? v[3] : 1.0 };
        copy_array(vals, 4, true);
        return changed;
    }
    double vals[4];
    const char* text = igGetClipboardText();
    int got = text ? clipboard_parse_numbers(text, vals, 4) : 0;
    if (got < 3) return changed;
    for (int i = 0; i < n && i < got; i++) v[i] = (float)vals[i];
    mark_edited();
    return true;
}

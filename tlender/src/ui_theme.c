// Theme presets (close to Blender 4.x/5.x defaults), ImGui style, and Blender-style widgets:
// collapsible panels, two-column property rows, icon buttons and menu items with icons.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "interface_preset.h"
#include "ui_toolbar_layout.h"
#include "ui_drag.h"
#include "crashlog.h"
#include "ui_numfield.h"

Theme g_theme;
ThemeMetrics g_theme_metrics = { 4.0f, 15.0f, { 6.0f, 3.0f }, { 6.0f, 3.0f }, 0.0f, 30.0f }; // theme_metrics_default
static App* s_app;
static bool s_prop_edited;
static ImDrawFlags s_next_corners = ImDrawFlags_RoundCornersAll;

App* ui_app(void) { return s_app; }
float ui_s(void) { return s_app ? s_app->ui_scale : 1.0f; }

// igPushFont's size is multiplied by the style's FontScaleMain (Tamanhos > Fonte), FontScaleDpi (the UI scale) and the
// window's zoom (the pinch on a panel): the size to push for exactly px pixels, for a canvas whose text follows its own
// zoom and its boxes (the node editors: their zoom already has the UI scale; pushing 15 * zoom counted it twice).
float ui_font_px(float px) {
    const ImGuiStyle* st = igGetStyle();
    ImGuiWindow* w = igGetCurrentWindow();
    float k = st->FontScaleMain * st->FontScaleDpi;
    if (w && w->FontWindowScale > 0.0f) k *= w->FontWindowScale;
    return k > 0.0f ? px / k : px;
}


ImU32 theme_with_alpha(ImU32 c, float a) {
    int alpha = (int)(((c >> 24) & 255) * a);
    return (c & 0x00FFFFFFu) | ((ImU32)(alpha < 0 ? 0 : (alpha > 255 ? 255 : alpha)) << 24);
}

// One dashed edge from (x0, y0) to (x1, y1): dark under, light dashes on top, as Blender's box select.
static void dashed_edge(ImDrawList* dl, float x0, float y0, float x1, float y1, float dash, float t) {
    ImDrawList_AddLine(dl, V2(x0, y0), V2(x1, y1), COL32(0, 0, 0, 150), t);
    float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
    if (len < 1e-3f) return;
    dx /= len;
    dy /= len;
    for (float s = 0.0f; s < len; s += 2.0f * dash) {
        float e = s + dash < len ? s + dash : len;
        ImDrawList_AddLine(dl, V2(x0 + dx * s, y0 + dy * s), V2(x0 + dx * e, y0 + dy * e), COL32(255, 255, 255, 230), t);
    }
}

void ui_select_box(ImDrawList* dl, ImVec2_c a, ImVec2_c b) {
    float r[4];
    ui_select_box_rect(a.x, a.y, b.x, b.y, 0.0f, 0.0f, r);
    ui_select_box_rect_draw(dl, r);
}

void ui_select_box_rect_draw(ImDrawList* dl, const float r[4]) {
    if (r[2] - r[0] < 1.0f && r[3] - r[1] < 1.0f) return;
    float sc = igGetFontSize() / 13.0f, dash = 4.0f * sc, t = 1.0f;
    ImDrawList_AddRectFilled(dl, V2(r[0], r[1]), V2(r[2], r[3]), COL32(255, 255, 255, 22), 0.0f, 0);
    dashed_edge(dl, r[0], r[1], r[2], r[1], dash, t);
    dashed_edge(dl, r[2], r[1], r[2], r[3], dash, t);
    dashed_edge(dl, r[2], r[3], r[0], r[3], dash, t);
    dashed_edge(dl, r[0], r[3], r[0], r[1], dash, t);
}

static ImVec4_c to_v4(ImU32 c) {
    return V4((c & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, ((c >> 16) & 255) / 255.0f, ((c >> 24) & 255) / 255.0f);
}

void theme_load_preset(int preset) { theme_fill(preset, &g_theme); }

// The theme of the preferences: the preset, then the colors edited on top of it.
void theme_build(const Prefs* p, Theme* out) {
    theme_fill(p->theme, out);
    theme_apply_overrides(out, &p->theme_over);
}

void ui_setup_style(App* app) {
    s_app = app;
    theme_build(&app->prefs, &g_theme);
    theme_vp_update(&g_theme);
    const Theme* t = &g_theme;
    float s = app->ui_scale;

    // Start from a default style so repeated calls (scale changes) don't compound.
    ImGuiStyle* st = igGetStyle();
    ImGuiStyle* fresh = ImGuiStyle_ImGuiStyle();
    *st = *fresh;
    ImGuiStyle_destroy(fresh);
    if (t->light) igStyleColorsLight(st);
    else igStyleColorsDark(st);

    // The measures: the program's, or the theme's own (a theme of another program; Preferences > Theme turns it off)
    ThemeMetrics m;
    theme_metrics_default(&m);
    if (app->prefs.theme_metrics) interface_theme_metrics(app->prefs.theme, &m);
    g_theme_metrics = m;
    float round = m.rounding / 4.0f; // the other corners keep their proportion to the fields'
    st->FontSizeBase = m.font_px;
    st->FontScaleMain = app->prefs.font_size > 0.0f ? app->prefs.font_size : 1.0f; // Tamanhos > Fonte
    st->FontScaleDpi = s;
    st->WindowRounding = 6.0f * round;
    st->ChildRounding = 0.0f;
    st->FrameRounding = m.rounding;
    st->PopupRounding = 5.0f * round;
    st->GrabRounding = 3.0f * round;
    st->TabRounding = 4.0f * round;
    st->ScrollbarRounding = 5.0f * round;
    st->WindowBorderSize = 1.0f;
    st->ChildBorderSize = 0.0f;
    st->FrameBorderSize = m.border;
    st->PopupBorderSize = 1.0f;
    st->WindowPadding = V2(8, 6);
    st->FramePadding = V2(m.frame_pad[0], m.frame_pad[1]);
    st->ItemSpacing = V2(m.spacing[0], m.spacing[1]);
    st->ItemInnerSpacing = V2(4, 4);
    st->IndentSpacing = 14.0f;
    st->ScrollbarSize = 10.0f;
    st->GrabMinSize = 8.0f;
    // Tamanhos > Alvos de toque: taller fields and rows, wider scrollbars and grabs (fingers), the font unchanged
    float touch = app->prefs.touch_size > 1.0f ? app->prefs.touch_size : 1.0f;
    st->FramePadding.y *= touch * touch; // the field height grows the most: it is what a finger aims at
    st->FramePadding.x *= touch;
    st->ItemSpacing.y *= touch;
    st->ItemInnerSpacing.x *= touch;
    st->ScrollbarSize *= touch * touch;
    st->GrabMinSize *= touch * touch;
    st->IndentSpacing *= touch;
    st->WindowTitleAlign = V2(0.5f, 0.5f);
    st->SeparatorTextBorderSize = 1.0f;
    st->SelectableTextAlign = V2(0.0f, 0.5f);

    ImVec4_c* c = st->Colors;
    ImU32 menu_bg = t->menu_bg;
    c[ImGuiCol_Text] = to_v4(t->text);
    c[ImGuiCol_TextDisabled] = to_v4(t->text_dim);
    c[ImGuiCol_WindowBg] = to_v4(t->region_bg);
    c[ImGuiCol_ChildBg] = V4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = to_v4(menu_bg);
    c[ImGuiCol_Border] = t->light ? V4(0, 0, 0, 0.25f) : V4(0, 0, 0, 0.55f);
    c[ImGuiCol_BorderShadow] = V4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = to_v4(t->widget);
    c[ImGuiCol_FrameBgHovered] = to_v4(t->widget_hover);
    c[ImGuiCol_FrameBgActive] = to_v4(t->widget_pressed);
    c[ImGuiCol_TitleBg] = to_v4(t->header_bg);
    c[ImGuiCol_TitleBgActive] = to_v4(t->header_bg);
    c[ImGuiCol_TitleBgCollapsed] = to_v4(t->header_bg);
    c[ImGuiCol_MenuBarBg] = to_v4(t->topbar_bg);
    c[ImGuiCol_ScrollbarBg] = V4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = t->light ? V4(0, 0, 0, 0.25f) : V4(1, 1, 1, 0.18f);
    c[ImGuiCol_ScrollbarGrabHovered] = t->light ? V4(0, 0, 0, 0.35f) : V4(1, 1, 1, 0.28f);
    c[ImGuiCol_ScrollbarGrabActive] = t->light ? V4(0, 0, 0, 0.45f) : V4(1, 1, 1, 0.38f);
    c[ImGuiCol_CheckMark] = t->light ? V4(0.08f, 0.08f, 0.08f, 1) : V4(1, 1, 1, 1);
    c[ImGuiCol_SliderGrab] = to_v4(t->sel);
    c[ImGuiCol_SliderGrabActive] = to_v4(t->sel);
    c[ImGuiCol_Button] = to_v4(t->widget);
    c[ImGuiCol_ButtonHovered] = to_v4(t->widget_hover);
    c[ImGuiCol_ButtonActive] = to_v4(t->sel);
    c[ImGuiCol_Header] = to_v4(t->sel);
    c[ImGuiCol_HeaderHovered] = to_v4(t->sel_soft);
    c[ImGuiCol_HeaderActive] = to_v4(t->sel);
    c[ImGuiCol_Separator] = t->light ? V4(0, 0, 0, 0.18f) : V4(0, 0, 0, 0.45f);
    c[ImGuiCol_SeparatorHovered] = to_v4(t->sel);
    c[ImGuiCol_SeparatorActive] = to_v4(t->sel);
    c[ImGuiCol_ResizeGrip] = V4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripHovered] = to_v4(t->sel);
    c[ImGuiCol_ResizeGripActive] = to_v4(t->sel);
    c[ImGuiCol_Tab] = to_v4(t->tabs_bg);
    c[ImGuiCol_TabHovered] = to_v4(t->widget_hover);
    c[ImGuiCol_TabSelected] = to_v4(t->tab_active);
    c[ImGuiCol_TabSelectedOverline] = to_v4(t->sel);
    c[ImGuiCol_TextSelectedBg] = to_v4(theme_with_alpha(t->sel, 0.6f));
    c[ImGuiCol_ModalWindowDimBg] = V4(0, 0, 0, 0.35f);
    c[ImGuiCol_NavCursor] = V4(0, 0, 0, 0);

    ImGuiStyle_ScaleAllSizes(st, s);
    app->vk.clear_color[0] = t->viewport_bg[0];
    app->vk.clear_color[1] = t->viewport_bg[1];
    app->vk.clear_color[2] = t->viewport_bg[2];
}

// ---------------------------------------------------------------------------
// Panels
// ---------------------------------------------------------------------------

typedef struct PanelFrame {
    float x0, y0, w, header_h;
    float* body_h;
    bool open;
    bool skipped; // hidden (Preferences > Customize): nothing drawn, only the ID pushed
} PanelFrame;

static PanelFrame s_panels[8];
static int s_panel_depth;

static float s_extra_pad; // ui_panel_push_pad: room kept on the right of the property rows (a button after them)
float ui_panel_right_pad(void) { return (float)s_panel_depth * 6.0f * ui_s() + s_extra_pad; }
void ui_panel_push_pad(float px) { s_extra_pad += px; }
void ui_panel_pop_pad(float px) { s_extra_pad -= px; }

static void (*s_panel_recorder)(const char* id, const char* label);
void ui_panel_set_recorder(void (*fn)(const char* id, const char* label)) { s_panel_recorder = fn; }

bool ui_panel_begin(const char* id, const char* label, bool default_open, bool* header_toggle) {
    float s = ui_s();
    if (s_panel_recorder) s_panel_recorder(id, label ? i18n_msgid(label) : "");
    igPushID_Str(id);
    // Preferences > Customize: a hidden panel isn't drawn; editing the interface, it shows closed and dimmed with an
    // eye on its header that brings it back (the Customize section's own panels can't be hidden)
    char hide_key[PREFS_HIDDEN_LEN] = "";
    bool hidden = false, editing = s_app && s_app->ui_edit_mode;
    if (s_app && (s_app->prefs.ui_hidden_count || editing) && strncmp(id, "uic_", 4) != 0) {
        snprintf(hide_key, sizeof hide_key, "p:%s|%s", id, label ? i18n_msgid(label) : "");
        hidden = prefs_ui_hidden(&s_app->prefs, hide_key);
        if (hidden && !editing) {
            PanelFrame* f = &s_panels[s_panel_depth < 8 ? s_panel_depth : 7];
            memset(f, 0, sizeof *f);
            f->skipped = true;
            s_panel_depth++;
            return false;
        }
    }
    if (hidden) igPushStyleVar_Float(ImGuiStyleVar_Alpha, igGetStyle()->Alpha * 0.45f);
    ImGuiStorage* storage = igGetStateStorage();
    ImGuiID gid = igGetID_Str("##panel");
    bool* open = ImGuiStorage_GetBoolRef(storage, gid, default_open);
    float* body = ImGuiStorage_GetFloatRef(storage, gid + 1, 0.0f);

    ImDrawList* dl = igGetWindowDrawList();
    ImVec2_c p = igGetCursorScreenPos();
    float w = igGetContentRegionAvail().x - ui_panel_right_pad();
    float hh = igGetFrameHeight() + 4.0f * s;
    int depth = s_panel_depth;
    float total = hh + (*open && !hidden ? *body : 0.0f);
    float r = 4.0f * s;
    if (depth == 0) {
        ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + total), g_theme.panel_bg, r, 0);
    } else {
        ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + total), g_theme.subpanel_bg, r, 0);
    }

    igSetNextItemAllowOverlap();
    bool clicked = igInvisibleButton("##hdr", V2(w, hh), 0);
    bool hovered = igIsItemHovered(0);
    if (clicked) *open = !*open;
    if (hovered)
        ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + hh), theme_with_alpha(g_theme.text, 0.05f), r,
                                 *open ? ImDrawFlags_RoundCornersTop : ImDrawFlags_RoundCornersAll);
    float isz = icon_size();
    float x = p.x + 5.0f * s;
    icon_draw(dl, *open && !hidden ? ICON_DISCLOSURE_DOWN : ICON_DISCLOSURE_RIGHT, x, p.y + (hh - isz) * 0.5f, isz,
              theme_with_alpha(g_theme.text, 0.8f));
    x += isz + 3.0f * s;
    if (header_toggle) {
        ImVec2_c back = igGetCursorScreenPos();
        float fh = igGetFrameHeight();
        igSetCursorScreenPos(V2(x, p.y + (hh - fh) * 0.5f));
        igPushStyleVar_Vec2(ImGuiStyleVar_FramePadding, V2(3.0f * s, 3.0f * s));
        igCheckbox("##toggle", header_toggle);
        igPopStyleVar(1);
        x = igGetItemRectMax().x + 5.0f * s;
        igSetCursorScreenPos(back);
    }
    float th = igGetTextLineHeight();
    ImDrawList_AddText_Vec2(dl, V2(x, p.y + (hh - th) * 0.5f), hidden ? theme_with_alpha(g_theme.text, 0.45f) : g_theme.text, label, NULL);
    if (editing && hide_key[0]) { // the eye: hide the panel (or bring it back)
        ImVec2_c back = igGetCursorScreenPos();
        float b = igGetFrameHeight();
        igSetCursorScreenPos(V2(p.x + w - b - 4.0f * s, p.y + (hh - b) * 0.5f));
        if (hidden) igPopStyleVar(1); // the eye at full opacity
        if (ui_icon_button_ex("##uic_eye", hidden ? ICON_EYE_CLOSED : ICON_EYE_OPEN, false, NULL, b, b, icon_size(), 0, 0)) {
            prefs_ui_set_hidden(&s_app->prefs, hide_key, !hidden);
            app_prefs_changed(s_app);
        }
        ui_tooltip(hidden ? TR("Mostrar este painel") : TR("Ocultar este painel (Preferências > Personalizar o mostra de novo)"), -1);
        if (hidden) igPushStyleVar_Float(ImGuiStyleVar_Alpha, igGetStyle()->Alpha * 0.45f);
        igSetCursorScreenPos(back);
    }
    bool is_open = *open && !hidden; // a hidden panel being edited stays closed

    PanelFrame* f = &s_panels[depth < 8 ? depth : 7];
    f->x0 = p.x;
    f->y0 = p.y;
    f->w = w;
    f->header_h = hh;
    f->body_h = body;
    f->open = is_open;
    f->skipped = false;
    s_panel_depth++;
    if (hidden) igPopStyleVar(1);
    if (is_open) {
        igSetCursorScreenPos(V2(p.x, p.y + hh));
        igIndent(8.0f * s);
        igDummy(V2(0, 1.0f * s));
    }
    return *open;
}

void ui_panel_end(void) {
    float s = ui_s();
    if (s_panel_depth <= 0) return;
    s_panel_depth--;
    PanelFrame* f = &s_panels[s_panel_depth < 8 ? s_panel_depth : 7];
    if (f->skipped) { // a hidden panel: only its ID
        f->skipped = false;
        igPopID();
        return;
    }
    float gap = (s_panel_depth == 0 ? 4.0f : 2.0f) * s;
    if (f->open) {
        igUnindent(8.0f * s);
        float bottom = igGetCursorScreenPos().y + 3.0f * s;
        *f->body_h = bottom - (f->y0 + f->header_h);
        igSetCursorScreenPos(V2(f->x0, bottom + gap));
    } else {
        igSetCursorScreenPos(V2(f->x0, f->y0 + f->header_h + gap));
    }
    igDummy(V2(0, 0));
    igPopID();
}

// ---------------------------------------------------------------------------
// Property rows
// ---------------------------------------------------------------------------

bool ui_prop_edited(void) { return s_prop_edited; }

static float prop_width(void) { return igGetContentRegionAvail().x - ui_panel_right_pad() - 6.0f * ui_s(); }

void ui_prop_label(const char* label) {
    float s = ui_s();
    ImVec2_c p = igGetCursorScreenPos();
    float avail = prop_width();
    float split = floorf(avail * 0.40f);
    if (label && label[0]) {
        float tw = igCalcTextSize(label, NULL, true, -1.0f).x;
        float right = p.x + split - 7.0f * s;
        float x = right - tw;
        if (x < p.x) x = p.x;
        float y = p.y + igGetStyle()->FramePadding.y;
        ImDrawList* dl = igGetWindowDrawList();
        ImDrawList_PushClipRect(dl, V2(p.x, p.y), V2(right, p.y + igGetFrameHeight()), true);
        const char* end = strstr(label, "##");
        ImDrawList_AddText_Vec2(dl, V2(x, y), g_theme.text, label, end);
        ImDrawList_PopClipRect(dl);
    }
    igSetCursorScreenPos(V2(p.x + split, p.y));
    igSetNextItemWidth(avail - split);
}

static void id_for(const char* label, char* out, size_t cap) { snprintf(out, cap, "##%s", label); }

bool ui_prop_float(const char* label, float* v, float speed, float lo, float hi, const char* fmt) {
    char id[96];
    id_for(label, id, sizeof id);
    ui_prop_label(label);
    bool r = ui_num_float(id, v, speed, 0.0f, lo, hi, fmt, &s_prop_edited); // with the < > step arrows (ui_numfield.c)
    return r;
}

bool ui_prop_int(const char* label, int* v, float speed, int lo, int hi, const char* fmt) {
    char id[96];
    id_for(label, id, sizeof id);
    ui_prop_label(label);
    bool r = ui_num_int(id, v, speed, 1, lo, hi, fmt, &s_prop_edited);
    return r;
}

// Blender's slider: dragging changes the value relative to where it was (the whole width spans the range), a
// click without dragging types a value; the filled part shows where the value sits. A drag field with the frame
// drawn here, so the fill sits between the background and the text.
static bool slider_field(const char* id, ImGuiDataType type, void* v, double lo, double hi, const char* fmt) {
    static ImGuiID s_typing; // slider showing its text field: no fill behind the text
    ImGuiID gid = igGetID_Str(id);
    float w = igCalcItemWidth(), h = igGetFrameHeight();
    ImVec2_c p = igGetCursorScreenPos();
    double cur = type == ImGuiDataType_Float ? (double)*(float*)v : (double)*(int*)v;
    float t = hi > lo ? (float)((cur - lo) / (hi - lo)) : 0.0f;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    ImDrawList* dl = igGetWindowDrawList();
    const ImGuiStyle* st = igGetStyle();
    bool hovered = igIsMouseHoveringRect(p, V2(p.x + w, p.y + h), true) && igIsWindowHovered(0);
    // Pressed (dragged or typed in): Blender's darker inner_sel tone, from the frame the drag starts.
    bool pressed = igGetActiveID() == gid;
    ImGuiCol bg = pressed ? ImGuiCol_FrameBgActive : (hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg);
    ImU32 anim_bg = pressed ? 0 : ui_ap_color(v, 0, hovered); // an animatable property's state (ui_animprop.c)
    ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + h), anim_bg ? anim_bg : igGetColorU32_Col(bg, 1.0f), st->FrameRounding, 0);
    if (s_typing != gid && t > 0.0f)
        ImDrawList_AddRectFilled(dl, p, V2(p.x + w * t, p.y + h), theme_with_alpha(g_theme.sel, 0.75f), st->FrameRounding,
                                 t >= 0.999f ? ImDrawFlags_RoundCornersAll : ImDrawFlags_RoundCornersLeft);
    igPushStyleColor_U32(ImGuiCol_FrameBg, 0);
    igPushStyleColor_U32(ImGuiCol_FrameBgHovered, 0);
    igPushStyleColor_U32(ImGuiCol_FrameBgActive, 0);
    float speed = (float)((hi - lo) / (w > 1.0f ? w : 1.0f));
    if (type == ImGuiDataType_S32 && speed < 0.05f) speed = 0.05f;
    bool r;
    ui_ap_no_colors_next(); // the background is drawn above
    if (type == ImGuiDataType_Float) {
        float flo = (float)lo, fhi = (float)hi;
        r = igDragScalar(id, type, v, speed, &flo, &fhi, fmt, ImGuiSliderFlags_AlwaysClamp);
    } else {
        int ilo = (int)lo, ihi = (int)hi;
        r = igDragScalar(id, type, v, speed, &ilo, &ihi, fmt, ImGuiSliderFlags_AlwaysClamp);
    }
    igPopStyleColor(3);
    if (igIsItemActive() && igGetIO_Nil()->WantTextInput) s_typing = gid;
    else if (s_typing == gid) s_typing = 0;
    return r;
}

bool ui_slider_float(const char* id, float* v, float lo, float hi, const char* fmt) {
    return slider_field(id, ImGuiDataType_Float, v, lo, hi, fmt);
}

bool ui_slider_int(const char* id, int* v, int lo, int hi, const char* fmt) {
    return slider_field(id, ImGuiDataType_S32, v, lo, hi, fmt);
}

bool ui_prop_slider_float(const char* label, float* v, float lo, float hi, const char* fmt) {
    char id[96];
    id_for(label, id, sizeof id);
    ui_prop_label(label);
    bool r = ui_slider_float(id, v, lo, hi, fmt);
    s_prop_edited = igIsItemDeactivatedAfterEdit();
    return r;
}

bool ui_prop_slider_int(const char* label, int* v, int lo, int hi, const char* fmt) {
    char id[96];
    id_for(label, id, sizeof id);
    ui_prop_label(label);
    bool r = ui_slider_int(id, v, lo, hi, fmt);
    s_prop_edited = igIsItemDeactivatedAfterEdit();
    return r;
}

bool ui_prop_vec3(const char* label, float* v, float speed, const char* fmt, ImU32 field_bg) {
    static const char* axes[3] = { "X", "Y", "Z" };
    float s = ui_s();
    bool changed = false, edited = false;
    if (field_bg) {
        igPushStyleColor_U32(ImGuiCol_FrameBg, field_bg);
        igPushStyleColor_U32(ImGuiCol_FrameBgHovered, theme_with_alpha(field_bg, 0.85f));
    }
    ui_field_vector_begin(v, 3);
    igPushStyleVar_Vec2(ImGuiStyleVar_ItemSpacing, V2(igGetStyle()->ItemSpacing.x, 1.0f * s));
    for (int i = 0; i < 3; i++) {
        char text[96], id[96];
        if (i == 0) snprintf(text, sizeof text, "%s %s", label, axes[i]);
        else snprintf(text, sizeof text, "%s", axes[i]);
        snprintf(id, sizeof id, "##%s%d", label, i);
        ui_prop_label(text);
        char format[32];
        snprintf(format, sizeof format, "%s", fmt);
        changed |= igDragFloat(id, &v[i], speed, 0.0f, 0.0f, format, 0);
        edited |= igIsItemDeactivatedAfterEdit();
    }
    ui_field_vector_end();
    igPopStyleVar(1);
    if (field_bg) igPopStyleColor(2);
    igDummy(V2(0, 2.0f * s));
    s_prop_edited = edited;
    return changed;
}

bool ui_prop_color(const char* label, float* rgb) {
    char id[96];
    id_for(label, id, sizeof id);
    ui_prop_label(label);
    bool r = igColorEdit3(id, rgb, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
    // Make the swatch span the column like Blender's color field.
    s_prop_edited = igIsItemDeactivatedAfterEdit();
    return r;
}

bool ui_prop_combo(const char* label, int* v, const char* const* items, int count) {
    char id[96];
    id_for(label, id, sizeof id);
    ui_prop_label(label);
    igPushStyleColor_U32(ImGuiCol_FrameBg, g_theme.light ? g_theme.widget : COL32(40, 40, 40, 255));
    bool r = igCombo_Str_arr(id, v, items, count, -1);
    igPopStyleColor(1);
    s_prop_edited = r;
    return r;
}

bool ui_prop_check(const char* label, bool* v) {
    char id[96];
    float avail = prop_width();
    ImVec2_c p = igGetCursorScreenPos();
    igSetCursorScreenPos(V2(p.x + floorf(avail * 0.40f), p.y));
    snprintf(id, sizeof id, "%s", label);
    bool r = igCheckbox(id, v);
    s_prop_edited = r;
    return r;
}

bool ui_prop_text(const char* label, char* buf, int cap) {
    char id[96];
    id_for(label, id, sizeof id);
    ui_prop_label(label);
    igPushStyleColor_U32(ImGuiCol_FrameBg, g_theme.widget_dark);
    bool r = igInputText(id, buf, (size_t)cap, 0, NULL, NULL);
    igPopStyleColor(1);
    s_prop_edited = igIsItemDeactivatedAfterEdit();
    return r;
}

// ---------------------------------------------------------------------------
// Icon widgets, menus and tooltips
// ---------------------------------------------------------------------------

void ui_set_next_corners(ImDrawFlags corners) { s_next_corners = corners; }

void ui_icon(IconId icon, ImU32 color) {
    float sz = icon_size();
    ImVec2_c p = igGetCursorScreenPos();
    float fh = igGetFrameHeight();
    igDummy(V2(sz, fh));
    icon_draw(igGetWindowDrawList(), icon, p.x, p.y + (fh - sz) * 0.5f, sz, color ? color : g_theme.icon);
}

void ui_tooltip(const char* text, int action) {
    App* app = s_app;
    if (app && action >= 0) ui_fav_item_context(app, action, text); // a button with a shortcut: right click > favorites
    if (app && !app->prefs.tooltips) return;
    if (!igIsItemHovered(ImGuiHoveredFlags_ForTooltip)) return;
    if (!igBeginTooltip()) return;
    igTextUnformatted(text, NULL);
    if (app && action >= 0 && app->prefs.tooltip_shortcuts) {
        const char* sc = ui_shortcut(app, action);
        if (sc && sc[0]) igTextDisabled(TR("Atalho: %s"), sc);
    }
    igEndTooltip();
}

void ui_tooltip_rich(const char* title, const char* category, const char* what, const char* howto, const char* extra, int action) {
    App* app = s_app;
    if (app && action >= 0) ui_fav_item_context(app, action, title);
    if (app && !app->prefs.tooltips) return;
    if (!igIsItemHovered(ImGuiHoveredFlags_ForTooltip)) return;
    if (!igBeginTooltip()) return;
    float sc = ui_s();
    igPushTextWrapPos(igGetCursorPosX() + 340.0f * sc);
    if (title) igTextUnformatted(title, NULL);
    if (category && category[0]) {
        igSameLine(0.0f, 8.0f * sc);
        igTextDisabled("%s", category);
    }
    if (what && what[0]) igTextUnformatted(what, NULL);
    if (howto && howto[0]) {
        igSpacing();
        igTextWrapped("%s %s", TR("Como usar:"), howto);
    }
    if (app && action >= 0 && app->prefs.tooltip_shortcuts) {
        const char* sc_text = ui_shortcut(app, action);
        if (sc_text && sc_text[0]) igTextDisabled(TR("Atalho: %s"), sc_text);
    }
    if (extra && extra[0]) igTextDisabled("%s", extra);
    igPopTextWrapPos();
    igEndTooltip();
}

bool ui_icon_button_ex(const char* id, IconId icon, bool selected, const char* tooltip, float w, float h, float icon_px,
                       ImU32 bg, ImU32 bg_sel) {
    ImVec2_c p = igGetCursorScreenPos();
    bool pressed = igInvisibleButton(id, V2(w, h), 0);
    bool hovered = igIsItemHovered(0), held = igIsItemActive();
    ImU32 col = bg;
    if (selected) col = bg_sel;
    else if (held) col = g_theme.sel;
    else if (hovered) col = bg ? g_theme.widget_hover : theme_with_alpha(g_theme.text, 0.10f);
    ImDrawFlags corners = s_next_corners;
    s_next_corners = ImDrawFlags_RoundCornersAll;
    if (col) ImDrawList_AddRectFilled(igGetWindowDrawList(), p, V2(p.x + w, p.y + h), col, igGetStyle()->FrameRounding, corners);
    ImU32 tint = (selected || held) ? g_theme.text_on_sel : g_theme.icon;
    tint = theme_with_alpha(tint, igGetStyle()->Alpha); // dimmed inside igBeginDisabled
    icon_draw_centered(igGetWindowDrawList(), icon, p.x, p.y, p.x + w, p.y + h, icon_px, tint);
    if (tooltip) ui_tooltip(tooltip, -1);
    if (pressed) tl_log_action("botão: %s", tooltip ? i18n_msgid(tooltip) : id);
    return pressed;
}

bool ui_icon_button(const char* id, IconId icon, bool selected, const char* tooltip) {
    float h = igGetFrameHeight();
    return ui_icon_button_ex(id, icon, selected, tooltip, h * 1.15f, h, icon_size(), g_theme.widget, g_theme.sel);
}

bool ui_icon_toggle(const char* id, IconId icon, bool* v, const char* tooltip) {
    bool pressed = ui_icon_button(id, icon, *v, tooltip);
    // Blender's drag toggle: flips at the press, the toggles the held mouse passes over take the same state
    if (ui_drag_toggle(UI_DT_CHECKBOX + 1, *v)) {
        *v = !*v;
        return true;
    }
    if (pressed && !ui_drag_toggle_started_here()) *v = !*v;
    else pressed = false;
    return pressed;
}

bool ui_button(const char* label, IconId icon, float w) {
    float s = ui_s();
    float h = igGetFrameHeight();
    float isz = icon_size();
    ImVec2_c ts = igCalcTextSize(label, NULL, true, -1.0f);
    float content = ts.x + (icon ? isz + 4.0f * s : 0.0f);
    if (w <= 0.0f) w = content + igGetStyle()->FramePadding.x * 2.0f;
    ImVec2_c p = igGetCursorScreenPos();
    bool pressed = igInvisibleButton(label, V2(w, h), 0);
    bool hovered = igIsItemHovered(0), held = igIsItemActive();
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawFlags corners = s_next_corners;
    s_next_corners = ImDrawFlags_RoundCornersAll;
    ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + h), held ? g_theme.sel : (hovered ? g_theme.widget_hover : g_theme.widget),
                             igGetStyle()->FrameRounding, corners);
    // Too narrow for the icon and the label (a phone, a small window): the label alone, clipped to the button, so it
    // never runs over the next one.
    float room = w - 2.0f * s;
    if (icon && content > room) {
        icon = ICON_NONE;
        content = ts.x;
    }
    float x = p.x + fmaxf((w - content) * 0.5f, content > room ? 3.0f * s : 0.0f);
    if (icon) {
        icon_draw(dl, icon, x, p.y + (h - isz) * 0.5f, isz, held ? g_theme.text_on_sel : g_theme.icon);
        x += isz + 4.0f * s;
    }
    const char* end = strstr(label, "##");
    ImDrawList_PushClipRect(dl, p, V2(p.x + w, p.y + h), true);
    ImDrawList_AddText_Vec2(dl, V2(x, p.y + (h - ts.y) * 0.5f), held ? g_theme.text_on_sel : g_theme.text, label, end);
    ImDrawList_PopClipRect(dl);
    if (pressed) tl_log_action("botão: %.*s", (int)(end ? end - label : (ptrdiff_t)strlen(label)), label);
    return pressed;
}

// Spaces that reserve the icon column in ImGui's menu layout.
static const char* icon_column(void) {
    static char pad[32];
    static float pad_for = -1.0f;
    float want = icon_size() + 2.0f * ui_s();
    if (pad_for != want) {
        int n = 1;
        pad[0] = ' ';
        pad[1] = '\0';
        while (n < 30 && igCalcTextSize(pad, NULL, false, -1.0f).x < want) {
            pad[n++] = ' ';
            pad[n] = '\0';
        }
        pad_for = want;
    }
    return pad;
}

// Icons sit where ImGui renders the icon text: at the item's start position, centered on the text line.
static void draw_menu_icon_at(ImVec2_c pos, IconId icon, bool enabled) {
    if (!icon) return;
    float sz = icon_size();
    float fs = igGetFontSize();
    icon_draw(igGetWindowDrawList(), icon, pos.x, pos.y + (fs - sz) * 0.5f, sz,
              enabled ? g_theme.icon : theme_with_alpha(g_theme.icon, 0.4f));
}

// --- Registered menus (ui.h, UiMenuId): the path of the item being drawn, for Quick Favorites, and the passes that
// go through a menu without drawing it: collect (F3 search lists every item) and replay (runs one item, as if it were
// clicked). Both pass in a hidden window, so the separators and fields a menu draws go nowhere.
enum { MM_DRAW = 0, MM_COLLECT, MM_REPLAY };
static int s_mm_mode, s_mm_root = -1, s_mm_depth;
static char s_mm_path[UI_MENU_DEPTH][96];
static UiMenuVisit s_mm_visit;
static void* s_mm_user;
static char s_rp_target[UI_MENU_DEPTH + 1][96]; // replay: the submenus then the item (msgids)
static int s_rp_count;
static bool s_rp_hit;

int ui_menu_root(void) { return s_mm_root; }

// "Where is it?" (ui_where.c): while a menu of the table is drawn, the submenus on the way to an item open by
// themselves and the item blinks.
static int s_loc_root = -1, s_loc_count, s_loc_frames, s_loc_hits;
static char s_loc_target[UI_MENU_DEPTH + 1][96]; // the submenus then the item (msgids)

void ui_menu_locate(int root, const char* path) {
    s_loc_root = root;
    s_loc_count = s_loc_frames = 0;
    if (root < 0 || !path) return;
    char buf[400];
    snprintf(buf, sizeof buf, "%s", path);
    for (char* p = buf; p && s_loc_count <= UI_MENU_DEPTH;) {
        char* next = strchr(p, '|');
        if (next) *next = '\0';
        snprintf(s_loc_target[s_loc_count++], sizeof s_loc_target[0], "%s", p);
        p = next ? next + 1 : NULL;
    }
}

int ui_menu_locate_hits(void) { return s_loc_hits; }

// The place being drawn is on the way: the path so far is the target's.
static bool loc_on_the_way(void) {
    if (s_loc_root < 0 || s_mm_root != s_loc_root || s_mm_mode != MM_DRAW || s_mm_depth >= s_loc_count) return false;
    for (int i = 0; i < s_mm_depth; i++)
        if (strcmp(s_mm_path[i], s_loc_target[i]) != 0) return false;
    return true;
}

// "root|sub|...|" of the current position (the item's msgid goes after it).
static void menu_path(char* out, size_t cap) {
    const UiMenuDef* d = ui_menu_def(s_mm_root);
    size_t n = (size_t)snprintf(out, cap, "%s", d ? d->id : "?");
    for (int i = 0; i < s_mm_depth && n < cap; i++) n += (size_t)snprintf(out + n, cap - n, "|%s", s_mm_path[i]);
}

bool ui_menu_item_path(const char* label, char* out, size_t cap) {
    if (s_mm_root < 0 || !label) return false;
    menu_path(out, cap);
    size_t n = strlen(out);
    snprintf(out + n, cap - n, "|%s", i18n_msgid(label));
    return true;
}

static bool menu_item(IconId icon, const char* label, const char* shortcut, int action, bool selected, bool enabled) {
    if (s_mm_mode == MM_COLLECT) {
        if (s_mm_root >= 0 && s_mm_visit) {
            char path[512];
            menu_path(path, sizeof path);
            s_mm_visit(s_mm_user, path, i18n_msgid(label), icon, action, enabled);
        }
        return false;
    }
    if (s_mm_mode == MM_REPLAY) {
        if (s_rp_hit || !enabled || s_mm_depth != s_rp_count - 1) return false;
        for (int i = 0; i < s_mm_depth; i++)
            if (strcmp(s_mm_path[i], s_rp_target[i]) != 0) return false;
        if (strcmp(i18n_msgid(label), s_rp_target[s_rp_count - 1]) != 0) return false;
        s_rp_hit = true;
        return true;
    }
    // Preferences > Customize: a hidden item isn't drawn (editing the interface, it shows dimmed)
    bool hidden = false;
    if (s_app && (s_app->prefs.ui_hidden_count || s_app->ui_edit_mode)) {
        char key[PREFS_HIDDEN_LEN];
        hidden = ui_menu_custom_key(label, key, sizeof key) && prefs_ui_hidden(&s_app->prefs, key);
        if (hidden && !s_app->ui_edit_mode) return false;
    }
    int fr = ui_filter_item(label); // typed search in the open menu (ui_filter.c)
    if (fr == UI_FILTER_HIDE) return false;
    char buf[256];
    ImVec2_c pos = igGetCursorScreenPos();
    if (hidden) igPushStyleVar_Float(ImGuiStyleVar_Alpha, igGetStyle()->Alpha * 0.4f);
    draw_menu_icon_at(pos, icon, enabled);
    bool r = igMenuItemEx(ui_filter_label(label, buf, sizeof buf), icon_column(), shortcut, selected, enabled);
    if (hidden) igPopStyleVar(1);
    if (loc_on_the_way() && s_mm_depth == s_loc_count - 1 && strcmp(i18n_msgid(label), s_loc_target[s_loc_count - 1]) == 0) {
        // "Where is it?": this is the item: a frame around it that pulses
        ImVec2_c mn = igGetItemRectMin(), mx = igGetItemRectMax();
        float pulse = 0.5f + 0.5f * sinf((float)igGetTime() * 9.0f);
        ImDrawList_AddRect(igGetWindowDrawList(), mn, mx, theme_with_alpha(g_theme.sel, 0.35f + 0.65f * pulse), 3.0f, 2.0f, 0);
        if (s_loc_frames < 3) igSetScrollHereY(0.5f);
        s_loc_hits++;
        s_loc_frames++;
    }
    if (i18n_glossary_count() && igIsItemHovered(ImGuiHoveredFlags_ForTooltip)) { // renamed by the profile: Tlender's name
        const char* origin = tr_origin(label);
        if (origin && (!s_app || s_app->prefs.tooltips) && igBeginTooltip()) {
            igText("Tlender: %s", origin);
            igEndTooltip();
        }
    }
    ui_filter_item_drawn(fr);
    if (r) tl_log_action("menu: %s", i18n_msgid(label));
    if (r && s_app) { // Repeat Last: the keymap action of the item, or its place in a registered menu
        char path[320];
        if (action >= 0) ui_command_record(s_app, 'a', keymap_action_id((KmAction)action));
        else if (ui_menu_item_path(label, path, sizeof path)) ui_command_record(s_app, 'i', path);
    }
    if (s_app) {
        ui_fav_hideable(true);
        ui_fav_item_context(s_app, action, label);
        ui_fav_hideable(false);
    }
    return r || (fr == UI_FILTER_PICK && enabled);
}

bool ui_menu_item_text(IconId icon, const char* label, const char* shortcut, bool selected, bool enabled) {
    return menu_item(icon, label, shortcut, -1, selected, enabled);
}

bool ui_menu_item(IconId icon, const char* label, int action, bool selected, bool enabled) {
    const char* sc = (action >= 0 && s_app && s_mm_mode == MM_DRAW) ? ui_shortcut(s_app, action) : NULL;
    return menu_item(icon, label, sc && sc[0] ? sc : NULL, action, selected, enabled);
}

static void menu_push(const char* label) {
    if (s_mm_depth < UI_MENU_DEPTH) snprintf(s_mm_path[s_mm_depth], sizeof s_mm_path[0], "%s", i18n_msgid(label));
    s_mm_depth++;
}

bool ui_begin_menu(IconId icon, const char* label, bool enabled) {
    if (s_mm_mode == MM_COLLECT) { // every submenu is entered
        if (!enabled || s_mm_depth >= UI_MENU_DEPTH) return false;
        menu_push(label);
        return true;
    }
    if (s_mm_mode == MM_REPLAY) { // only the one on the path
        if (!enabled || s_rp_hit || s_mm_depth >= s_rp_count - 1 || strcmp(i18n_msgid(label), s_rp_target[s_mm_depth]) != 0)
            return false;
        menu_push(label);
        return true;
    }
    // typing in the open menu: the submenu opens in place (its items join the search); ui_end_menu pairs with it
    bool in_place = ui_filter_menu_begin(label, enabled);
    if (!in_place && ui_filter_active()) return false;
    bool open = in_place;
    if (!in_place) {
        ImVec2_c pos = igGetCursorScreenPos();
        draw_menu_icon_at(pos, icon, enabled);
        // "Where is it?": a submenu on the way to the item opens by itself
        if (enabled && loc_on_the_way() && s_mm_depth < s_loc_count - 1 && strcmp(i18n_msgid(label), s_loc_target[s_mm_depth]) == 0 &&
            !igIsPopupOpen_Str(label, 0))
            igOpenPopup_Str(label, 0);
        open = igBeginMenuEx(label, icon_column(), enabled);
        if (open) ui_filter_menu_opened(label);
    }
    if (open && s_mm_root >= 0) menu_push(label);
    return open;
}

void ui_end_menu(void) {
    if (s_mm_mode != MM_DRAW) {
        if (s_mm_depth > 0) s_mm_depth--;
        return;
    }
    if (s_mm_root >= 0 && s_mm_depth > 0) s_mm_depth--;
    igEndMenu(); // ui_end_menu_f (ui.h): a real EndMenu only for a submenu that opened
}

void ui_menu_run(App* app, int id) {
    const UiMenuDef* d = ui_menu_def(id);
    if (!d || !d->draw) return;
    int root = s_mm_root, depth = s_mm_depth;
    char saved[UI_MENU_DEPTH][96];
    memcpy(saved, s_mm_path, sizeof saved);
    s_mm_root = id;
    s_mm_depth = 0;
    d->draw(app);
    memcpy(s_mm_path, saved, sizeof saved);
    s_mm_root = root;
    s_mm_depth = depth;
}

// The hidden window the passes draw into.
static bool hidden_begin(void) {
    igSetNextWindowPos(V2(-100000.0f, -100000.0f), ImGuiCond_Always, V2(0, 0));
    igSetNextWindowSize(V2(300.0f, 300.0f), ImGuiCond_Always);
    ImGuiWindowFlags f = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                         ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoBackground;
    return igBegin("##menu_pass", NULL, f);
}

void ui_menu_collect(App* app, int id, UiMenuVisit visit, void* user) {
    hidden_begin();
    s_mm_mode = MM_COLLECT;
    s_mm_visit = visit;
    s_mm_user = user;
    ui_menu_run(app, id);
    s_mm_mode = MM_DRAW;
    s_mm_visit = NULL;
    igEnd();
}

bool ui_menu_replay(App* app, const char* path) {
    // "root|sub|...|item": the root picks the menu, the rest is matched by msgid.
    char buf[512];
    snprintf(buf, sizeof buf, "%s", path ? path : "");
    char* bar = strchr(buf, '|');
    if (!bar) return false;
    *bar = '\0';
    int id = ui_menu_find(buf);
    if (id < 0) return false;
    s_rp_count = 0;
    for (char* p = bar + 1; p && s_rp_count <= UI_MENU_DEPTH;) {
        char* next = strchr(p, '|');
        if (next) *next = '\0';
        snprintf(s_rp_target[s_rp_count++], sizeof s_rp_target[0], "%s", p);
        p = next ? next + 1 : NULL;
    }
    if (s_rp_count == 0) return false;
    s_rp_hit = false;
    hidden_begin();
    s_mm_mode = MM_REPLAY;
    ui_menu_run(app, id);
    s_mm_mode = MM_DRAW;
    igEnd();
    return s_rp_hit;
}

bool ui_menu_passing(void) { return s_mm_mode != MM_DRAW; }

bool ui_dropdown_button(const char* id, IconId icon, const char* label, float w) {
    float s = ui_s();
    float h = igGetFrameHeight();
    float isz = icon_size();
    ImVec2_c ts = igCalcTextSize(label, NULL, true, -1.0f);
    if (w <= 0.0f) w = ts.x + (icon ? isz + 6.0f * s : 0.0f) + isz + igGetStyle()->FramePadding.x * 2.0f + 4.0f * s;
    ImVec2_c p = igGetCursorScreenPos();
    bool pressed = igInvisibleButton(id, V2(w, h), 0);
    bool hovered = igIsItemHovered(0);
    ImDrawList* dl = igGetWindowDrawList();
    ImU32 bg = g_theme.light ? g_theme.widget : COL32(40, 40, 40, 255);
    if (hovered) bg = g_theme.light ? g_theme.widget_hover : COL32(52, 52, 52, 255);
    ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + h), bg, igGetStyle()->FrameRounding, 0);
    float x = p.x + igGetStyle()->FramePadding.x;
    if (icon) {
        icon_draw(dl, icon, x, p.y + (h - isz) * 0.5f, isz, g_theme.icon);
        x += isz + 6.0f * s;
    }
    ImDrawList_PushClipRect(dl, p, V2(p.x + w - isz - 2.0f * s, p.y + h), true);
    const char* end = strstr(label, "##");
    ImDrawList_AddText_Vec2(dl, V2(x, p.y + (h - ts.y) * 0.5f), g_theme.text, label, end);
    ImDrawList_PopClipRect(dl);
    icon_draw(dl, ICON_DROPDOWN, p.x + w - isz - 3.0f * s, p.y + (h - isz) * 0.5f, isz, theme_with_alpha(g_theme.icon, 0.7f));
    return pressed;
}

void ui_row_center_begin(UiRow* r) {
    ImVec2_c cur = igGetCursorScreenPos();
    float left = igGetWindowPos().x + igGetStyle()->WindowPadding.x;
    float right = cur.x + igGetContentRegionAvail().x;
    float x = fmaxf(cur.x, floorf(left + (right - left - r->width) * 0.5f));
    igSetCursorScreenPos(V2(x, cur.y));
    r->x0 = x;
}

void ui_row_center_end(UiRow* r) { r->width = igGetItemRectMax().x - r->x0; }

// --- Menu search (Blender's "type to search" in menus) -----------------------------------------
static int s_search_typing_frame = -1;
static ImGuiID s_search_win; // the popup whose ui_search_begin field takes the typing (no ui_filter search there)
static int s_search_win_frame = -10;

bool ui_search_typing(void) { return s_search_typing_frame == igGetFrameCount() || ui_filter_typing(); }

bool ui_search_window_active(ImGuiID window) {
    return window == s_search_win && s_search_win_frame >= igGetFrameCount() - 2;
}

bool ui_search_begin(UiSearch* s, const char* hint) {
    if (s_mm_mode != MM_DRAW || ui_filter_active()) { // collect / replay, or opened in place by a typed search
        s->query[0] = '\0';
        s->shown = 0;
        return false;
    }
    {
        ImGuiWindow* w = igGetCurrentContext()->CurrentWindow;
        if (w) {
            s_search_win = w->RootWindow ? w->RootWindow->ID : w->ID;
            s_search_win_frame = igGetFrameCount();
        }
    }
    if (igIsWindowAppearing()) {
        s->query[0] = '\0';
        s->sel = 0;
        s->count = 0;
        igSetKeyboardFocusHere(0);
    }
    char before[sizeof s->query];
    memcpy(before, s->query, sizeof before);
    igSetNextItemWidth(fmaxf(igGetFontSize() * 15.0f, igGetContentRegionAvail().x));
    bool enter = igInputTextWithHint("##search", hint, s->query, sizeof s->query, ImGuiInputTextFlags_EnterReturnsTrue,
                                     NULL, NULL);
    bool field_active = igIsItemActive();
    if (enter) igSetKeyboardFocusHere(-1); // stays in the field (Enter picks the highlighted result)
    // No query yet: Down leaves the field for the menu's first item, and the arrows move through the menu from there.
    if (!s->query[0] && field_active && igIsKeyPressed_Bool(ImGuiKey_DownArrow, false)) igSetKeyboardFocusHere(0);
    if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) igCloseCurrentPopup(); // like Blender's menus
    if (strcmp(before, s->query) != 0) s->sel = 0;
    s->scroll = false;
    if (s->query[0]) s_search_typing_frame = igGetFrameCount(); // Up/Down are the results', not the menu's
    if (!s->query[0]) {
        // No query: the menu below shows, and the keyboard navigation moves through it.
    } else if (igIsKeyPressed_Bool(ImGuiKey_DownArrow, true)) {
        s->sel++;
        s->scroll = true;
    }
    if (igIsKeyPressed_Bool(ImGuiKey_UpArrow, true)) {
        s->sel--;
        s->scroll = true;
    }
    if (s->count > 0) s->sel = (s->sel + s->count) % s->count; // wraps around, like Blender's menus
    else s->sel = 0;
    s->enter = enter;
    s->shown = 0;
    return s->query[0] != '\0';
}

bool ui_search_item(UiSearch* s, IconId icon, const char* label, const char* detail) {
    int index = s->shown++;
    bool hl = index == s->sel;
    igPushID_Int(index);
    ImVec2_c pos = igGetCursorScreenPos();
    draw_menu_icon_at(pos, icon, true);
    bool picked = igMenuItemEx(label, icon_column(), detail, hl, true);
    if (hl && s->scroll) igSetScrollHereY(0.5f);
    igPopID();
    return picked || (hl && s->enter);
}

void ui_search_end(UiSearch* s) {
    if (s_mm_mode != MM_DRAW) return;
    if (s->query[0] && s->shown == 0) igTextDisabled("%s", TR("Nada encontrado"));
    s->count = s->shown;
}

// ---------------------------------------------------------------------------
// Inline rename (Blender's double-click on a list row): a text field in a small window over the row, so the list's
// layout never changes. One rename at a time.
// ---------------------------------------------------------------------------

static struct {
    ImGuiID key;       // the row being renamed, 0: none
    char buf[128];
    ImVec2_c pos;
    float w;
    int frames;        // shown for this many frames (focus is taken on the first)
} s_rename;

void ui_rename_start(ImGuiID key, const char* current, float x, float y, float w) {
    s_rename.key = key;
    snprintf(s_rename.buf, sizeof s_rename.buf, "%s", current ? current : "");
    s_rename.pos = V2(x, y);
    s_rename.w = w;
    s_rename.frames = 0;
}

bool ui_rename_active(void) { return s_rename.key != 0; }

bool ui_rename_field(ImGuiID key, char* out, int cap) {
    if (!key || s_rename.key != key) return false;
    float s = ui_s();
    igSetNextWindowPos(s_rename.pos, ImGuiCond_Always, V2(0, 0));
    igSetNextWindowSize(V2(fmaxf(s_rename.w, 80.0f * s), 0.0f), ImGuiCond_Always);
    if (s_rename.frames == 0) igSetNextWindowFocus();
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(0, 0));
    igPushStyleVar_Float(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize;
    bool enter = false, left = false, esc = false;
    if (igBegin("##rename_field", NULL, flags)) {
        igSetNextItemWidth(-1.0f);
        if (s_rename.frames == 0) igSetKeyboardFocusHere(0);
        enter = igInputText("##name", s_rename.buf, sizeof s_rename.buf,
                            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll, NULL, NULL);
        esc = igIsKeyPressed_Bool(ImGuiKey_Escape, false);
        // A click elsewhere confirms, as in Blender; so does losing the field any other way after it was active.
        left = s_rename.frames > 1 && !igIsItemActive();
    }
    igEnd();
    igPopStyleVar(2);
    s_rename.frames++;
    if (esc) {
        s_rename.key = 0;
        return false;
    }
    if (!enter && !left) return false;
    s_rename.key = 0;
    if (!s_rename.buf[0]) return false; // an empty name keeps the old one
    snprintf(out, (size_t)cap, "%s", s_rename.buf);
    return true;
}

bool ui_rename_item(const char* current, char* out, int cap, bool start, float x_offset) {
    ImGuiID key = igGetItemID();
    if (!key) return false;
    if (start || (igIsItemHovered(ImGuiHoveredFlags_None) && igIsMouseDoubleClicked_Nil(ImGuiMouseButton_Left))) {
        ImVec2_c mn = igGetItemRectMin(), mx = igGetItemRectMax();
        ui_rename_start(key, current, mn.x + x_offset, mn.y, mx.x - mn.x - x_offset);
    }
    return ui_rename_field(key, out, cap);
}

// ---------------------------------------------------------------------------
// Tool shelves (the toolbars left of the 3D view): see ui.h. Positions come from ui_toolbar_layout.c; the buttons out of
// the visible part are drawn (clipped) but not submitted to ImGui, so the panel's size is exactly the visible part.
// ---------------------------------------------------------------------------

typedef struct ShelfState {
    ImGuiID key;
    float scroll;
    int frame;
} ShelfState;

static struct {
    float x, top, bottom; // the dock: where the next shelf goes, and the view's bottom
    bool open;            // a shelf is being drawn
    bool visible;         // its window is visible (ImGui didn't skip it)
    TbLayout L;
    ImVec2_c origin;      // top-left of the buttons (inside the padding)
    float avail;          // the height the buttons may use
    ShelfState* st;
    bool flyout;          // the last button asked for its flyout (right click, or held)
    const char* rich_cat; // ui_toolbar_next_rich: the next button's rich tooltip (its category and how to use it)
    const char* rich_how;
    ShelfState states[32];
} s_tb;

void ui_toolbar_next_rich(const char* category, const char* howto) {
    s_tb.rich_cat = category;
    s_tb.rich_how = howto;
}

static ShelfState* shelf_state(ImGuiID key) {
    int frame = igGetFrameCount(), oldest = 0;
    for (int i = 0; i < 32; i++) {
        if (s_tb.states[i].key == key) {
            s_tb.states[i].frame = frame;
            return &s_tb.states[i];
        }
        if (s_tb.states[i].frame < s_tb.states[oldest].frame) oldest = i;
    }
    ShelfState* st = &s_tb.states[oldest];
    st->key = key;
    st->scroll = 0.0f;
    st->frame = frame;
    return st;
}

static ImU32 mix_u32(ImU32 a, ImU32 b, float t) {
    ImU32 out = 0;
    for (int k = 0; k < 4; k++) {
        float ca = (float)((a >> (k * 8)) & 255), cb = (float)((b >> (k * 8)) & 255);
        int r = (int)(ca + (cb - ca) * t + 0.5f);
        out |= (ImU32)(r < 0 ? 0 : r > 255 ? 255 : r) << (k * 8);
    }
    return out;
}

ImU32 ui_toolbar_item_color(int state) {
    // Blender's Toolbar Item: a step lighter than the region (dark themes); the widget color on light ones
    if (state == 2) return g_theme.sel;
    if (state == 1) return g_theme.light ? g_theme.widget_hover : mix_u32(g_theme.region_bg, g_theme.text, 0.17f);
    return g_theme.light ? g_theme.widget : mix_u32(g_theme.region_bg, g_theme.text, 0.09f);
}

void ui_toolbar_dock(float x, float top, float bottom) {
    s_tb.x = x;
    s_tb.top = top;
    s_tb.bottom = bottom;
}

float ui_toolbar_dock_x(void) { return s_tb.x; }

static char s_tb_menu_key[48]; // the button whose edit menu is open
// --- Customized shelves (Preferences > Customize): hidden buttons and a user order. Each shelf records its buttons
// every frame (for the Preferences list and the order); with an order, the positions come from the previous frame's
// buttons laid out in that order (a button new this frame shows on the next one). Without customization the shelf
// lays out in call order, as always.
#define TB_REG_MAX 16
#define TB_BTN_MAX 96
typedef struct TbReg {
    char id[48];
    int frame, n, cn, cgroup;
    char keys[TB_BTN_MAX][48], ckeys[TB_BTN_MAX][48];
    char labels[TB_BTN_MAX][64], clabels[TB_BTN_MAX][64];
    IconId icons[TB_BTN_MAX], cicons[TB_BTN_MAX];
    int groups[TB_BTN_MAX], cgroups[TB_BTN_MAX];
    // the custom layout (previous frame, in the user's order)
    int pn;
    char pkeys[TB_BTN_MAX][48];
    float px[TB_BTN_MAX], py[TB_BTN_MAX], pline[TB_BTN_MAX];
    bool pdiv[TB_BTN_MAX];
    float pw, ph;
    // Categories in columns (ui_toolbar_begin_columns, ui_toolbar_layout.h): this frame's group keys and buttons per
    // group, and the plan from the previous frame (each group's place by its key)
    int cols_default;                       // 0: the plain layout
    int inner;                              // buttons per row inside a column
    int gn, crank[TB_GROUPS_MAX];
    char cgkeys[TB_GROUPS_MAX][48];
    int plan_n;
    char plan_keys[TB_GROUPS_MAX][48];
    int plan_count[TB_GROUPS_MAX];
    float plan_gx[TB_GROUPS_MAX], plan_gy[TB_GROUPS_MAX], plan_gh[TB_GROUPS_MAX];
    TbColumns plan_cols;
    float plan_w, plan_h;
    float grip_x[TB_GROUPS_MAX], grip_y[TB_GROUPS_MAX]; // where each grip was drawn (screen), for the smoke test
} TbReg;
static TbReg s_tbreg[TB_REG_MAX];
static TbReg* s_cur_reg;
static bool s_cur_custom; // the open shelf has a user order (positions from the cache)
static bool s_cur_cols;   // the open shelf lays its groups out in columns (positions from the plan)
// A category being dragged by its grip (to another place or column)
static struct {
    bool on;
    char id[48];
    int g; // its index in the shelf's plan
} s_tbdrag;

static TbReg* tb_reg(const char* id, bool create) {
    for (int i = 0; i < TB_REG_MAX; i++)
        if (s_tbreg[i].id[0] && strcmp(s_tbreg[i].id, id) == 0) return &s_tbreg[i];
    if (!create) return NULL;
    int best = 0;
    for (int i = 0; i < TB_REG_MAX; i++) {
        if (!s_tbreg[i].id[0]) {
            best = i;
            break;
        }
        if (s_tbreg[i].frame < s_tbreg[best].frame) best = i;
    }
    TbReg* r = &s_tbreg[best];
    memset(r, 0, sizeof *r);
    snprintf(r->id, sizeof r->id, "%s", id);
    return r;
}

// A button's key: its label's msgid (commas and '|' out: they separate the order list), else its icon.
static void tb_button_key(const char* label, IconId icon, char* out, size_t cap) {
    if (label && label[0]) snprintf(out, cap, "%s", i18n_msgid(label));
    else snprintf(out, cap, "#%d", (int)icon);
    for (char* p = out; *p; p++)
        if (*p == ',' || *p == '|') *p = ';';
}

int ui_toolbar_registry_count(void) {
    int n = 0;
    for (int i = 0; i < TB_REG_MAX; i++) n += s_tbreg[i].id[0] != 0;
    return n;
}

bool ui_toolbar_registry_get(int index, UiToolbarInfo* out) {
    for (int i = 0, k = 0; i < TB_REG_MAX; i++) {
        if (!s_tbreg[i].id[0]) continue;
        if (k++ != index) continue;
        const TbReg* r = &s_tbreg[i];
        out->id = r->id;
        out->count = r->n;
        out->keys = r->keys;
        out->labels = r->labels;
        out->icons = r->icons;
        out->groups = r->groups;
        return true;
    }
    return false;
}

// The shelf's buttons in the user's order: groups stay in call order, inside a group the listed keys first (in the
// list's order), then the rest as called. idx: indices into the reg's last list.
int ui_toolbar_arranged(const char* toolbar, const char* order, const char keys[][48], const int* groups, int n, int* idx) {
    (void)toolbar;
    int m = 0;
    for (int g0 = 0; g0 < n; g0++) {
        if (g0 > 0 && groups[g0] == groups[g0 - 1]) continue; // the first button of each group
        int g = groups[g0];
        // listed keys of this group, in the list's order
        if (order) {
            for (const char* s = order; *s;) {
                const char* c = strchr(s, ',');
                size_t len = c ? (size_t)(c - s) : strlen(s);
                for (int i = 0; i < n; i++)
                    if (groups[i] == g && strlen(keys[i]) == len && strncmp(keys[i], s, len) == 0) {
                        bool dup = false;
                        for (int k = 0; k < m; k++) dup |= idx[k] == i;
                        if (!dup) idx[m++] = i;
                    }
                s = c ? c + 1 : s + len;
            }
        }
        for (int i = 0; i < n; i++) {
            if (groups[i] != g) continue;
            bool dup = false;
            for (int k = 0; k < m; k++) dup |= idx[k] == i;
            if (!dup) idx[m++] = i;
        }
    }
    return m;
}

static void tb_size(float* w, float* h) {
    if (s_cur_cols && s_cur_reg) {
        *w = s_cur_reg->plan_w;
        *h = s_cur_reg->plan_h;
    } else if (s_cur_custom && s_cur_reg) {
        *w = s_cur_reg->pw;
        *h = s_cur_reg->ph;
    } else tb_layout_size(&s_tb.L, w, h);
}

float ui_toolbar_width(int columns) {
    TbMetrics m = tb_metrics(ui_s() * g_theme_metrics.toolbar_px / 30.0f);
    if (columns < 1) columns = 1;
    return 2.0f * m.pad + (float)columns * m.button + (float)(columns - 1) * m.gap;
}

int ui_toolbar_columns_in(float width) {
    TbMetrics m = tb_metrics(ui_s() * g_theme_metrics.toolbar_px / 30.0f);
    int n = (int)((width - 2.0f * m.pad + m.gap) / (m.button + m.gap));
    return n < 1 ? 1 : n > 4 ? 4 : n;
}

int ui_toolbar_count(const char* id) {
    TbReg* r = tb_reg(id, false);
    return r ? r->n : 0;
}

static bool tb_begin(const char* id, int columns, int cols_default);

bool ui_toolbar_begin(const char* id, int columns) { return tb_begin(id, columns, 0); }

bool ui_toolbar_begin_columns(const char* id, int inner, int default_columns) {
    return tb_begin(id, inner, default_columns < 1 ? TB_COLUMNS_DEFAULT : default_columns);
}

void ui_toolbar_group_key(const char* key) {
    TbReg* r = s_cur_reg;
    if (!s_tb.open || !r || r->cgroup >= TB_GROUPS_MAX || !key) return;
    char* k = r->cgkeys[r->cgroup];
    snprintf(k, 48, "%s", i18n_msgid(key));
    for (char* p = k; *p; p++)
        if (*p == ',' || *p == ';' || *p == '|' || (p == k && *p == '#')) *p = '.';
}

// The owner of a shelf's column arrangement in Prefs.ui_order ("cols:<shelf>").
static void tb_cols_owner(const char* id, char* out, size_t cap) { snprintf(out, cap, "cols:%s", id); }

static bool tb_begin(const char* id, int columns, int cols_default) {
    float sc = ui_s();
    TbMetrics m = tb_metrics(sc * g_theme_metrics.toolbar_px / 30.0f); // the theme's button size, the gaps in proportion
    s_cur_reg = tb_reg(id, true);
    s_cur_reg->frame = igGetFrameCount();
    s_cur_reg->cn = 0;
    s_cur_reg->cgroup = 0;
    s_cur_reg->cols_default = cols_default;
    s_cur_reg->inner = columns < 1 ? 1 : columns;
    memset(s_cur_reg->crank, 0, sizeof s_cur_reg->crank);
    for (int g = 0; g < TB_GROUPS_MAX; g++) snprintf(s_cur_reg->cgkeys[g], 48, "g%d", g); // unnamed groups
    // a drag whose release this shelf missed (it was not drawn then) ends; the release frame itself drops in tb_cols_grips
    if (s_tbdrag.on && !igIsMouseDown_Nil(ImGuiMouseButton_Left) && !igIsMouseReleased_Nil(ImGuiMouseButton_Left) &&
        strcmp(s_tbdrag.id, id) == 0)
        s_tbdrag.on = false;
    s_cur_custom = s_app && prefs_ui_order(&s_app->prefs, id) && s_cur_reg->pn > 0;
    s_cur_cols = cols_default > 0;
    igSetNextWindowBgAlpha(0.86f);
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(m.pad, m.pad));
    igPushStyleVar_Vec2(ImGuiStyleVar_ItemSpacing, V2(0, 0));
    igPushStyleVar_Float(ImGuiStyleVar_WindowRounding, 6.0f * sc);
    igPushStyleVar_Float(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoScrollWithMouse;
    s_tb.open = true;
    s_tb.visible = ui_overlay_begin(id, s_tb.x, s_tb.top, flags);
    tb_layout_begin(&s_tb.L, m, columns);
    s_tb.flyout = false;
    if (!s_tb.visible) return false;
    s_tb.origin = igGetCursorScreenPos();
    s_tb.avail = s_tb.bottom - s_tb.origin.y - m.pad;
    if (s_tb.avail < m.button) s_tb.avail = m.button;
    s_tb.st = shelf_state(igGetID_Str("##shelf"));
    // the wheel over the shelf scrolls it (clamped at the end, when the content's height is known)
    if (igIsWindowHovered(ImGuiHoveredFlags_ChildWindows)) s_tb.st->scroll -= igGetIO_Nil()->MouseWheel * (m.button + m.gap);
    if (s_tb.st->scroll < 0.0f) s_tb.st->scroll = 0.0f;
    float w = 0, h = 0;
    tb_size(&w, &h); // the width (no rows yet)
    igPushClipRect(V2(s_tb.origin.x - m.pad, s_tb.origin.y), V2(s_tb.origin.x + w + m.pad, s_tb.origin.y + s_tb.avail), true);
    return true;
}

void ui_toolbar_group(void) {
    if (!s_tb.open) return;
    tb_layout_group(&s_tb.L);
    if (s_cur_reg) s_cur_reg->cgroup++;
}

// The order list of a shelf as text, from indices into its last list.
static void tb_order_text(const TbReg* r, const int* idx, int n, char* out, size_t cap) {
    size_t len = 0;
    out[0] = '\0';
    for (int i = 0; i < n && len < cap; i++) len += (size_t)snprintf(out + len, cap - len, "%s%s", i ? "," : "", r->keys[idx[i]]);
}

bool ui_toolbar_move_button(const char* toolbar, const char* key, int dir) {
    App* app = s_app;
    TbReg* r = tb_reg(toolbar, false);
    if (!app || !r) return false;
    int idx[TB_BTN_MAX];
    int n = ui_toolbar_arranged(r->id, prefs_ui_order(&app->prefs, r->id), (const char(*)[48])r->keys, r->groups, r->n, idx);
    int at = -1;
    for (int i = 0; i < n; i++)
        if (strcmp(r->keys[idx[i]], key) == 0) at = i;
    int to = at + dir;
    if (at < 0 || to < 0 || to >= n || r->groups[idx[to]] != r->groups[idx[at]]) return false;
    int t = idx[at];
    idx[at] = idx[to];
    idx[to] = t;
    char list[PREFS_ORDER_LEN];
    tb_order_text(r, idx, n, list, sizeof list);
    prefs_ui_set_order(&app->prefs, r->id, list);
    app_prefs_changed(app);
    return true;
}

// Edit the interface: right click on a shelf button hides it or moves it inside its group.
static void tb_custom_menu(const char* key) {
    App* app = s_app;
    TbReg* r = s_cur_reg;
    if (!app || !r || !igBeginPopup("##tbcustom", 0)) return;
    char hide_key[PREFS_HIDDEN_LEN];
    snprintf(hide_key, sizeof hide_key, "t:%s/%s", r->id, key);
    bool hidden = prefs_ui_hidden(&app->prefs, hide_key);
    if (igMenuItem_Bool(hidden ? TR("Mostrar este botão") : TR("Ocultar este botão"), NULL, false, true)) {
        prefs_ui_set_hidden(&app->prefs, hide_key, !hidden);
        app_prefs_changed(app);
    }
    if (igMenuItem_Bool(TR("Mover para cima"), NULL, false, true)) ui_toolbar_move_button(r->id, key, -1);
    if (igMenuItem_Bool(TR("Mover para baixo"), NULL, false, true)) ui_toolbar_move_button(r->id, key, 1);
    bool has_order = prefs_ui_order(&app->prefs, r->id) != NULL;
    if (igMenuItem_Bool(TR("Restaurar a ordem da barra"), NULL, false, has_order)) {
        prefs_ui_set_order(&app->prefs, r->id, NULL);
        app_prefs_changed(app);
    }
    igEndPopup();
}

bool ui_toolbar_button(const char* id, IconId icon, bool active, const char* label, const char* tip, int action, bool flyout) {
    s_tb.flyout = false;
    if (!s_tb.open) return false;
    // record the button (Preferences > Customize lists the shelves; the order is applied from this list)
    char key[48];
    tb_button_key(label, icon, key, sizeof key);
    TbReg* r = s_cur_reg;
    if (r && r->cn < TB_BTN_MAX) {
        snprintf(r->ckeys[r->cn], sizeof r->ckeys[0], "%s", key);
        snprintf(r->clabels[r->cn], sizeof r->clabels[0], "%s", label ? i18n_msgid(label) : "");
        r->cicons[r->cn] = icon;
        r->cgroups[r->cn] = r->cgroup;
        r->cn++;
    }
    bool editing = s_app && s_app->ui_edit_mode, hidden = false;
    if (s_app && (s_app->prefs.ui_hidden_count || editing)) {
        char hide_key[PREFS_HIDDEN_LEN];
        snprintf(hide_key, sizeof hide_key, "t:%s/%s", r ? r->id : "", key);
        hidden = prefs_ui_hidden(&s_app->prefs, hide_key);
        if (hidden && !editing) return false; // takes no slot
    }
    float x = 0, y = 0, line = 0.0f;
    bool divider = false;
    if (s_cur_custom) {
        int at = -1;
        for (int i = 0; i < r->pn && at < 0; i++)
            if (strcmp(r->pkeys[i], key) == 0) at = i;
        if (at < 0) return false; // new this frame: placed on the next one
        x = r->px[at];
        y = r->py[at];
        divider = r->pdiv[at];
        line = r->pline[at];
    } else if (s_cur_cols && r) { // categories in columns: the group's place from the plan, the button's by its rank
        int g = r->cgroup < TB_GROUPS_MAX ? r->cgroup : TB_GROUPS_MAX - 1, rank = r->crank[g]++, pg = -1;
        for (int i = 0; i < r->plan_n && pg < 0; i++)
            if (strcmp(r->plan_keys[i], r->cgkeys[g]) == 0) pg = i;
        if (pg < 0 || rank >= r->plan_count[pg]) return false; // new this frame: placed on the next one
        const TbMetrics* mm = &s_tb.L.m;
        float step = mm->button + mm->gap;
        x = r->plan_gx[pg] + (float)(rank % r->inner) * step;
        y = r->plan_gy[pg] + tb_grip_height(mm) + (float)(rank / r->inner) * step;
    } else {
        divider = tb_layout_item(&s_tb.L, &x, &y, &line);
    }
    if (!s_tb.visible) return false;
    const TbMetrics* m = &s_tb.L.m;
    float sc = ui_s(), scroll = s_tb.st->scroll, w = 0, h = 0;
    tb_size(&w, &h);
    ImDrawList* dl = igGetWindowDrawList();
    if (divider) { // a thin line between the groups, inset from the sides
        float ly = floorf(s_tb.origin.y + line - scroll) + 0.5f;
        ImDrawList_AddLine(dl, V2(s_tb.origin.x + 3 * sc, ly), V2(s_tb.origin.x + w - 3 * sc, ly), theme_with_alpha(g_theme.text, 0.2f),
                           fmaxf(1.0f, sc));
    }
    float bs = m->button, top = y - scroll;
    if (top + bs < 0.0f || top > s_tb.avail) return false; // out of sight
    ImVec2_c p = V2(s_tb.origin.x + x, s_tb.origin.y + top);
    bool inside = top >= -0.5f && top + bs <= s_tb.avail + 0.5f; // whole: an ImGui item; partly seen: drawn only
    bool pressed = false, hovered = false, held = false;
    if (inside) {
        igSetCursorScreenPos(p);
        pressed = igInvisibleButton(id, V2(bs, bs), 0);
        hovered = igIsItemHovered(0);
        held = igIsItemActive();
        if (editing && hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) { // edit the interface
            snprintf(s_tb_menu_key, sizeof s_tb_menu_key, "%s", key);
            igOpenPopup_Str("##tbcustom", ImGuiPopupFlags_None);
        } else if (flyout && ((held && igGetIO_Nil()->MouseDownDuration[0] > 0.3f) ||
                              (hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)))) {
            s_tb.flyout = true;
            pressed = false;
        }
        if (editing && strcmp(s_tb_menu_key, key) == 0) tb_custom_menu(key);
    }
    float alpha = igGetStyle()->Alpha * (hidden ? 0.35f : 1.0f);
    ImU32 bg = theme_with_alpha(ui_toolbar_item_color(active || held ? 2 : hovered ? 1 : 0), hidden ? 0.35f : 1.0f);
    ImDrawList_AddRectFilled(dl, p, V2(p.x + bs, p.y + bs), bg, 4.0f * sc, ImDrawFlags_RoundCornersAll);
    ImU32 tint = theme_with_alpha((active || held) ? g_theme.text_on_sel : g_theme.icon, alpha);
    icon_draw_centered(dl, icon, p.x, p.y, p.x + bs, p.y + bs, icon_size_large(), tint);
    if (editing) // the interface being edited: the outline says the button can be hidden or moved
        ImDrawList_AddRect(dl, p, V2(p.x + bs, p.y + bs), theme_with_alpha(g_theme.sel, hidden ? 0.4f : 0.8f), 4.0f * sc, 1.0f, 0);
    if (flyout) { // Blender's little triangle in the corner: the button holds more tools
        float k = 5.0f * sc, e = 2.5f * sc;
        ImDrawList_AddTriangleFilled(dl, V2(p.x + bs - e, p.y + bs - e - k), V2(p.x + bs - e, p.y + bs - e),
                                     V2(p.x + bs - e - k, p.y + bs - e), theme_with_alpha(tint, 0.75f));
    }
    const char* rich_cat = s_tb.rich_cat, *rich_how = s_tb.rich_how;
    s_tb.rich_cat = s_tb.rich_how = NULL;
    if (inside && rich_how && !editing) { // the modeling tools: name, category, what it does, how to use it, shortcut
        ui_tooltip_rich(label, rich_cat, tip, rich_how,
                        flyout ? TR("Botão direito (ou segure): as outras ferramentas deste grupo") : NULL, action);
    } else if (inside && (label || tip)) {
        char text[768];
        if (label && tip && tip[0]) snprintf(text, sizeof text, "%s\n%s", label, tip);
        else snprintf(text, sizeof text, "%s", label ? label : tip);
        size_t n = strlen(text);
        if (editing) snprintf(text + n, sizeof text - n, "\n%s", TR("Editando a interface: botão direito oculta ou move este botão"));
        else if (flyout) snprintf(text + n, sizeof text - n, "\n%s", TR("Botão direito (ou segure): as outras ferramentas deste grupo"));
        ui_tooltip(text, action);
    }
    return pressed && !hidden;
}

bool ui_toolbar_flyout(void) { return s_tb.flyout; }

// The shelf's custom layout for the next frame: the buttons called now, in the user's order (hidden ones out).
static void tb_custom_layout(TbReg* r) {
    const char* order = s_app ? prefs_ui_order(&s_app->prefs, r->id) : NULL;
    r->pn = 0;
    if (!order) return;
    int idx[TB_BTN_MAX];
    int n = ui_toolbar_arranged(r->id, order, (const char(*)[48])r->keys, r->groups, r->n, idx);
    TbLayout L;
    tb_layout_begin(&L, s_tb.L.m, s_tb.L.columns);
    bool editing = s_app->ui_edit_mode;
    int last_group = -1, rank[TB_GROUPS_MAX] = { 0 };
    for (int k = 0; k < n; k++) {
        int i = idx[k];
        char hide_key[PREFS_HIDDEN_LEN];
        snprintf(hide_key, sizeof hide_key, "t:%s/%s", r->id, r->keys[i]);
        if (!editing && prefs_ui_hidden(&s_app->prefs, hide_key)) continue;
        if (r->cols_default) { // categories in columns: the group's place from the plan (same frame, same indices)
            int g = r->groups[i] < TB_GROUPS_MAX ? r->groups[i] : TB_GROUPS_MAX - 1, q = rank[g]++;
            float step = L.m.button + L.m.gap;
            snprintf(r->pkeys[r->pn], sizeof r->pkeys[0], "%s", r->keys[i]);
            r->px[r->pn] = r->plan_gx[g] + (float)(q % r->inner) * step;
            r->py[r->pn] = r->plan_gy[g] + tb_grip_height(&L.m) + (float)(q / r->inner) * step;
            r->pdiv[r->pn] = false;
            r->pline[r->pn] = 0.0f;
            r->pn++;
            continue;
        }
        if (last_group >= 0 && r->groups[i] != last_group) tb_layout_group(&L);
        last_group = r->groups[i];
        snprintf(r->pkeys[r->pn], sizeof r->pkeys[0], "%s", r->keys[i]);
        r->pdiv[r->pn] = tb_layout_item(&L, &r->px[r->pn], &r->py[r->pn], &r->pline[r->pn]);
        r->pn++;
    }
    tb_layout_size(&L, &r->pw, &r->ph);
}

// --- Categories in columns: the plan of the next frame, the grips and dragging a category -----------------------------

static bool tb_button_shown(const TbReg* r, int i) {
    if (!s_app || s_app->ui_edit_mode || !s_app->prefs.ui_hidden_count) return true;
    char hide_key[PREFS_HIDDEN_LEN];
    snprintf(hide_key, sizeof hide_key, "t:%s/%s", r->id, r->keys[i]);
    return !prefs_ui_hidden(&s_app->prefs, hide_key);
}

// The columns the groups called this frame go in (the user's arrangement, or the default split), and their places.
static void tb_cols_plan(TbReg* r, const TbMetrics* m) {
    int n = r->cgroup + 1 < TB_GROUPS_MAX ? r->cgroup + 1 : TB_GROUPS_MAX;
    int counts[TB_GROUPS_MAX] = { 0 };
    for (int i = 0; i < r->n; i++)
        if (tb_button_shown(r, i)) counts[r->groups[i] < TB_GROUPS_MAX ? r->groups[i] : TB_GROUPS_MAX - 1]++;
    char owner[64];
    tb_cols_owner(r->id, owner, sizeof owner);
    const char* text = s_app ? prefs_ui_order(&s_app->prefs, owner) : NULL;
    tb_columns_from_text(text, m, r->inner, (const char(*)[48])r->cgkeys, counts, n, &r->plan_cols);
    memset(r->plan_gx, 0, sizeof r->plan_gx);
    memset(r->plan_gy, 0, sizeof r->plan_gy);
    memset(r->plan_gh, 0, sizeof r->plan_gh);
    memcpy(r->plan_keys, r->cgkeys, sizeof r->plan_keys);
    memcpy(r->plan_count, counts, sizeof r->plan_count);
    r->plan_n = n;
    tb_columns_place(m, r->inner, counts, &r->plan_cols, r->plan_gx, r->plan_gy, r->plan_gh, &r->plan_w, &r->plan_h);
}

// Saves a shelf's arrangement ("" or NULL: the default) and redraws.
static void tb_cols_save(const TbReg* r, const char* text) {
    if (!s_app) return;
    char owner[64];
    tb_cols_owner(r->id, owner, sizeof owner);
    prefs_ui_set_order(&s_app->prefs, owner, text);
    app_prefs_changed(s_app);
}

bool ui_toolbar_columns_move(const char* toolbar, const char* group_key, int col, int pos, bool new_col) {
    TbReg* r = tb_reg(toolbar, false);
    if (!r || !r->cols_default) return false;
    int g = -1;
    for (int i = 0; i < r->plan_n && g < 0; i++)
        if (strcmp(r->plan_keys[i], group_key) == 0) g = i;
    TbColumns c = r->plan_cols;
    if (g < 0 || !tb_columns_move(&c, g, col, pos, new_col)) return false;
    char text[PREFS_ORDER_LEN];
    tb_columns_to_text(&c, (const char(*)[48])r->plan_keys, text, (int)sizeof text - 64);
    tb_cols_save(r, text);
    r->plan_cols = c; // at once (the next frame recomputes the same from the saved text)
    return true;
}

int ui_toolbar_columns_count(const char* toolbar) {
    TbReg* r = tb_reg(toolbar, false);
    return r && r->cols_default ? r->plan_cols.ncols : 0;
}

bool ui_toolbar_columns_group(const char* toolbar, const char* group_key, int* col, int* pos) {
    TbReg* r = tb_reg(toolbar, false);
    if (!r) return false;
    for (int i = 0; i < r->plan_n; i++)
        if (strcmp(r->plan_keys[i], group_key) == 0) return tb_columns_find(&r->plan_cols, i, col, pos);
    return false;
}

bool ui_toolbar_columns_dragging(void) { return s_tbdrag.on; }

bool ui_toolbar_columns_grip(const char* toolbar, const char* group_key, float* x, float* y) {
    TbReg* r = tb_reg(toolbar, false);
    if (!r) return false;
    for (int i = 0; i < r->plan_n; i++)
        if (strcmp(r->plan_keys[i], group_key) == 0 && tb_columns_find(&r->plan_cols, i, NULL, NULL)) {
            *x = r->grip_x[i];
            *y = r->grip_y[i];
            return *x != 0.0f || *y != 0.0f;
        }
    return false;
}

void ui_toolbar_columns_reset(const char* toolbar, int columns) {
    TbReg* r = tb_reg(toolbar, false);
    if (!r) return;
    char text[16];
    snprintf(text, sizeof text, "#%d", columns);
    tb_cols_save(r, columns > 0 ? text : NULL);
}

// The grip on top of each category: hover shows what it does, dragging moves the category (a line shows where it
// lands: across a column = there in it, along a column's side = a new column), right click picks the columns.
static void tb_cols_grips(TbReg* r, const TbMetrics* m, float view) {
    if (!r || !s_app) return;
    float sc = ui_s(), scroll = s_tb.st->scroll, grip = tb_grip_height(m), cw = tb_column_width(m, r->inner);
    float cg = tb_column_gap(m);
    ImDrawList* dl = igGetWindowDrawList();
    ImGuiIO* io = igGetIO_Nil();
    bool open_menu = false;
    for (int a = 0; a < r->plan_cols.ncols; a++)
        for (int b = 0; b < r->plan_cols.len[a]; b++) {
            int g = r->plan_cols.g[a][b];
            float top = r->plan_gy[g] - scroll;
            if (top < -0.5f || top + grip > view + 0.5f) continue;
            ImVec2_c p = V2(s_tb.origin.x + r->plan_gx[g], s_tb.origin.y + top);
            r->grip_x[g] = p.x + cw * 0.5f;
            r->grip_y[g] = p.y + grip * 0.5f;
            igPushID_Int(9000 + g);
            igSetCursorScreenPos(p);
            igInvisibleButton("##grip", V2(cw, grip), 0);
            bool hov = igIsItemHovered(0), act = igIsItemActive();
            igPopID();
            if (act && !s_tbdrag.on && igIsMouseDragging(ImGuiMouseButton_Left, 3.0f * sc)) {
                s_tbdrag.on = true;
                snprintf(s_tbdrag.id, sizeof s_tbdrag.id, "%s", r->id);
                s_tbdrag.g = g;
            }
            if (hov && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) open_menu = true;
            if ((hov || act) && !s_tbdrag.on) {
                igSetMouseCursor(ImGuiMouseCursor_Hand);
                char text[512];
                const char* key = r->plan_keys[g];
                bool named = !(key[0] == 'g' && key[1] >= '0' && key[1] <= '9');
                snprintf(text, sizeof text, "%s%s%s\n%s", named ? TR(key) : "", named ? "\n" : "",
                         TR("Arraste para mover esta categoria: para outro lugar da coluna ou para o lado (uma coluna nova)"),
                         TR("Botão direito: número de colunas e o padrão"));
                ui_tooltip(text, -1);
            }
            float bw = cw * 0.45f, cx = p.x + cw * 0.5f, y = floorf(p.y + grip * 0.5f) + 0.5f;
            ImDrawList_AddLine(dl, V2(cx - bw * 0.5f, y), V2(cx + bw * 0.5f, y),
                               theme_with_alpha(g_theme.text, hov || act ? 0.75f : 0.3f), fmaxf(2.0f * sc, 1.0f));
        }
    if (open_menu) igOpenPopup_Str("##tbcols", 0);
    if (igBeginPopup("##tbcols", 0)) {
        int cur = r->plan_cols.ncols;
        for (int k = 1; k <= 4; k++) {
            char item[64];
            snprintf(item, sizeof item, k == 1 ? TR("%d coluna") : TR("%d colunas"), k);
            if (igMenuItem_Bool(item, NULL, cur == k, true)) ui_toolbar_columns_reset(r->id, k);
        }
        igSeparator();
        char owner[64];
        tb_cols_owner(r->id, owner, sizeof owner);
        bool custom = prefs_ui_order(&s_app->prefs, owner) != NULL;
        if (igMenuItem_Bool(TR("Restaurar o padrão (3 colunas)"), NULL, false, custom)) ui_toolbar_columns_reset(r->id, 0);
        igEndPopup();
    }
    if (!s_tbdrag.on || strcmp(s_tbdrag.id, r->id) != 0) return;
    // dragging a category of this shelf: where it lands
    int gi = s_tbdrag.g;
    if (gi < 0 || gi >= r->plan_n || !tb_columns_find(&r->plan_cols, gi, NULL, NULL)) {
        s_tbdrag.on = false;
        return;
    }
    ImVec2_c mp = io->MousePos;
    float rx = mp.x - s_tb.origin.x, ry = mp.y - s_tb.origin.y + scroll;
    int col = 0, pos = 0;
    bool nc = false;
    tb_columns_drop(m, r->inner, r->plan_count, &r->plan_cols, rx, ry, &col, &pos, &nc);
    ImDrawList* fg = igGetForegroundDrawList_ViewportPtr(igGetMainViewport());
    ImU32 hi = g_theme.sel;
    float ox = s_tb.origin.x, oy = s_tb.origin.y;
    // the category being moved, dimmed in its place
    ImVec2_c g0 = V2(ox + r->plan_gx[gi], oy + r->plan_gy[gi] - scroll);
    ImDrawList_AddRectFilled(fg, g0, V2(g0.x + cw, g0.y + r->plan_gh[gi]), theme_with_alpha(hi, 0.2f), 4.0f * sc, 0);
    float lw = 3.0f * sc;
    if (nc) { // a new column: a vertical line where it goes
        float lx = col == 0 ? ox - m->pad * 0.5f
                            : col >= r->plan_cols.ncols ? ox + r->plan_w + m->pad * 0.5f : ox + (float)col * (cw + cg) - cg * 0.5f;
        ImDrawList_AddLine(fg, V2(lx, oy - m->pad * 0.5f), V2(lx, oy + fminf(r->plan_h, view) + m->pad * 0.5f), hi, lw);
    } else { // in a column: a horizontal line between its categories
        float ly;
        const TbColumns* c = &r->plan_cols;
        if (pos < c->len[col]) ly = r->plan_gy[c->g[col][pos]] - m->group_gap * 0.5f;
        else if (c->len[col] > 0) ly = r->plan_gy[c->g[col][c->len[col] - 1]] + r->plan_gh[c->g[col][c->len[col] - 1]] + m->group_gap * 0.5f;
        else ly = 0.0f;
        float lx = ox + (float)col * (cw + cg);
        ImDrawList_AddLine(fg, V2(lx - 2.0f * sc, oy + ly - scroll), V2(lx + cw + 2.0f * sc, oy + ly - scroll), hi, lw);
    }
    // the category following the mouse
    ImVec2_c q = V2(mp.x - cw * 0.5f, mp.y - grip * 0.5f);
    ImDrawList_AddRectFilled(fg, q, V2(q.x + cw, q.y + r->plan_gh[gi]), theme_with_alpha(hi, 0.25f), 4.0f * sc, 0);
    ImDrawList_AddRect(fg, q, V2(q.x + cw, q.y + r->plan_gh[gi]), theme_with_alpha(hi, 0.9f), 4.0f * sc, fmaxf(1.0f, sc), 0);
    if (igIsKeyPressed_Bool(ImGuiKey_Escape, false) || igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) {
        s_tbdrag.on = false; // cancelled
        return;
    }
    if (igIsMouseReleased_Nil(ImGuiMouseButton_Left) || !igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
        ui_toolbar_columns_move(r->id, r->plan_keys[gi], col, pos, nc);
        s_tbdrag.on = false;
    }
}

void ui_toolbar_end(void) {
    if (!s_tb.open) return;
    TbReg* r = s_cur_reg;
    float w = 0, h = 0;
    tb_size(&w, &h);
    if (s_tb.visible) {
        const TbMetrics* m = &s_tb.L.m;
        igPopClipRect();
        if (s_cur_cols) tb_cols_grips(r, m, tb_view_height(m, h, s_tb.avail));
        float view = tb_view_height(m, h, s_tb.avail);
        ShelfState* st = s_tb.st;
        st->scroll = tb_scroll_clamp(st->scroll, h, view);
        if (h > view + 0.5f) { // a thin scroll bar at the right edge (Blender's region scroll)
            float sc = ui_s(), bw = 2.0f * sc;
            float x = s_tb.origin.x + w + m->pad * 0.5f - bw * 0.5f, t0 = s_tb.origin.y, t1 = t0 + view;
            float th = fmaxf(view * view / h, 12.0f * sc), ty = t0 + (view - th) * (st->scroll / (h - view));
            ImDrawList* dl = igGetWindowDrawList();
            ImDrawList_AddRectFilled(dl, V2(x, t0), V2(x + bw, t1), theme_with_alpha(g_theme.text, 0.08f), bw, 0);
            ImDrawList_AddRectFilled(dl, V2(x, ty), V2(x + bw, ty + th), theme_with_alpha(g_theme.text, 0.45f), bw, 0);
        }
        igSetCursorScreenPos(s_tb.origin);
        igDummy(V2(w, view));
        s_tb.x = tb_next_shelf_x(m, s_tb.x, igGetWindowSize().x);
    }
    ui_overlay_end();
    igPopStyleVar(4);
    s_tb.open = false;
    if (r) { // this frame's buttons become the shelf's list, and the custom layout of the next frame
        r->n = r->cn;
        memcpy(r->keys, r->ckeys, sizeof r->keys);
        memcpy(r->labels, r->clabels, sizeof r->labels);
        memcpy(r->icons, r->cicons, sizeof r->icons);
        memcpy(r->groups, r->cgroups, sizeof r->groups);
        if (r->cols_default) tb_cols_plan(r, &s_tb.L.m);
        tb_custom_layout(r);
    }
    s_cur_reg = NULL;
    s_cur_custom = false;
    s_cur_cols = false;
}

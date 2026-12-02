// The side panel (N) of an editor, one component for all of them (3D views, Image / UV Editor, Shader Editor, Graph
// Editor): closed, a small "+" handle on the region's right edge under the header (click or drag it in to open);
// open, Blender's sidebar with a title, a close button, the content and the vertical tabs at the right edge, resized by
// its left border. See ui.h; the measures are in ui_toolbar_layout.c.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui.h"

static struct {
    SidePanelState* sb;  // the panel being drawn
    SbMetrics m;
    float x1, y0, y1;    // the region's right edge, top and bottom
    float region_w;
    float content_w;     // pixels
    bool visible, began; // began: the panel window was begun (end it)
    const UiSidebarTab* tabs;
    int n, action;
    SidePanelState* dragging; // a handle dragged open: its width follows the mouse until the button is released
    float drag_x1, drag_region_w;
} s_sb;

static ImU32 mix_col(ImU32 a, ImU32 b, float t) {
    ImU32 out = 0;
    for (int k = 0; k < 4; k++) {
        float ca = (float)((a >> (k * 8)) & 255), cb = (float)((b >> (k * 8)) & 255);
        int r = (int)(ca + (cb - ca) * t + 0.5f);
        out |= (ImU32)(r < 0 ? 0 : r > 255 ? 255 : r) << (k * 8);
    }
    return out;
}

// Text turned a quarter turn clockwise (it reads top to bottom, Blender's sidebar tabs), its top-left at (x, y).
static void text_vertical(ImDrawList* dl, float x, float y, ImU32 col, const char* text) {
    float fh = igGetFontSize();
    // drawn flat at the origin, then turned: the clip rect would drop the flat glyphs, so it is the whole screen here
    ImDrawList_PushClipRectFullScreen(dl);
    int start = dl->VtxBuffer.Size;
    ImDrawList_AddText_Vec2(dl, V2(0, 0), col, text, NULL);
    ImDrawList_PopClipRect(dl);
    ImDrawVert* v = dl->VtxBuffer.Data;
    for (int i = start; i < dl->VtxBuffer.Size; i++) { // (px, py) -> (fh - py, px): rotated, then moved to (x, y)
        float px = v[i].pos.x, py = v[i].pos.y;
        v[i].pos.x = x + fh - py;
        v[i].pos.y = y + px;
    }
}

float ui_sidebar_covered(const SidePanelState* sb, float region_w) {
    SbMetrics m = sb_metrics(ui_s());
    float w = sb->width > 0.0f ? sb->width * ui_s() : m.default_w;
    return sb_panel_width(&m, sb->open, w, region_w);
}

static int tab_index(const UiSidebarTab* tabs, int n, int id) {
    for (int i = 0; i < n; i++)
        if (tabs[i].id == id) return i;
    return -1;
}

// The closed handle: a rounded tab with a "+" (click opens, dragging it in opens with the dragged width)
static void draw_handle(const char* id, SidePanelState* sb) {
    float s = ui_s();
    const SbMetrics* m = &s_sb.m;
    char wid[64];
    snprintf(wid, sizeof wid, "%s_handle", id);
    igSetNextWindowBgAlpha(0.0f);
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(0, 0));
    igPushStyleVar_Float(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoBackground;
    if (ui_overlay_begin(wid, s_sb.x1 - m->handle_w, s_sb.y0 + m->handle_top, flags)) {
        ImVec2_c p = igGetCursorScreenPos();
        igInvisibleButton("##sbhandle", V2(m->handle_w, m->handle_h), 0);
        bool hot = igIsItemHovered(0), held = igIsItemActive();
        ImDrawList* dl = igGetWindowDrawList();
        ImU32 bg = held ? g_theme.sel : ui_toolbar_item_color(hot ? 1 : 0);
        ImDrawList_AddRectFilled(dl, p, V2(p.x + m->handle_w, p.y + m->handle_h), theme_with_alpha(bg, 0.95f), 5.0f * s,
                                 ImDrawFlags_RoundCornersLeft);
        ImDrawList_AddRect(dl, p, V2(p.x + m->handle_w + 1, p.y + m->handle_h), theme_with_alpha(g_theme.text, hot ? 0.45f : 0.22f),
                           5.0f * s, 1.0f, ImDrawFlags_RoundCornersLeft);
        // a "+" and two grip dots under it: something lives here, and it can be pulled out
        float cx = p.x + m->handle_w * 0.5f, cy = p.y + m->handle_h * 0.38f, k = 3.5f * s;
        ImU32 ink = held ? g_theme.text_on_sel : theme_with_alpha(g_theme.text, hot ? 1.0f : 0.8f);
        ImDrawList_AddLine(dl, V2(cx - k, cy), V2(cx + k, cy), ink, 1.6f * s);
        ImDrawList_AddLine(dl, V2(cx, cy - k), V2(cx, cy + k), ink, 1.6f * s);
        for (int i = 0; i < 2; i++) ImDrawList_AddCircleFilled(dl, V2(cx, p.y + m->handle_h * (0.68f + 0.14f * i)), 1.1f * s, ink, 6);
        if (hot) igSetMouseCursor(ImGuiMouseCursor_Hand);
        char tip[128];
        snprintf(tip, sizeof tip, "%s\n%s", TR("Painel lateral"), TR("Clique ou arraste para dentro para abrir"));
        ui_tooltip(tip, s_sb.action);
        if (held) {
            ImGuiIO* io = igGetIO_Nil();
            float w = sb_drag_open_width(m, p.x + m->handle_w, io->MousePos.x, s_sb.region_w);
            if (w > 0.0f) { // pulled far enough: open now and keep following the mouse
                sb->open = true;
                sb->width = w / s;
                s_sb.dragging = sb;
                s_sb.drag_x1 = s_sb.x1;
                s_sb.drag_region_w = s_sb.region_w;
            }
        } else if (igIsItemDeactivated() && !sb->open && hot) {
            sb->open = true; // a click
        }
    }
    ui_overlay_end();
    igPopStyleVar(2);
}

bool ui_sidebar_begin(const char* id, SidePanelState* sb, float x0, float y0, float x1, float y1, const UiSidebarTab* tabs, int n,
                      int toggle_action) {
    float s = ui_s();
    s_sb.visible = s_sb.began = false;
    s_sb.sb = sb;
    s_sb.m = sb_metrics(s);
    s_sb.x1 = x1;
    s_sb.y0 = y0;
    s_sb.y1 = y1;
    s_sb.region_w = x1 - x0;
    s_sb.tabs = tabs;
    s_sb.n = n;
    s_sb.action = toggle_action;
    // a handle being dragged open: the width follows the mouse until the button is released
    ImGuiIO* io = igGetIO_Nil();
    if (s_sb.dragging == sb) {
        if (io->MouseDown[0])
            sb->width = sb_clamp_width(&s_sb.m, s_sb.drag_x1 - io->MousePos.x - s_sb.m.tabs_w, s_sb.drag_region_w) / s;
        else s_sb.dragging = NULL;
    }
    if (!sb->open) {
        draw_handle(id, sb);
        return false;
    }
    if (n > 0 && tab_index(tabs, n, sb->tab) < 0) sb->tab = tabs[0].id;
    float w = sb->width > 0.0f ? sb->width * s : s_sb.m.default_w;
    s_sb.content_w = sb_clamp_width(&s_sb.m, w, s_sb.region_w);
    float total = s_sb.content_w + s_sb.m.tabs_w, h = y1 - y0;
    igSetNextWindowBgAlpha(0.0f);
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(0, 0));
    igPushStyleVar_Vec2(ImGuiStyleVar_ItemSpacing, V2(0, 0));
    igPushStyleVar_Float(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse;
    s_sb.visible = ui_overlay_begin(id, x1 - total, y0, flags);
    s_sb.began = true;
    igPopStyleVar(3);
    if (!s_sb.visible) return false;
    ImVec2_c p = igGetCursorScreenPos();
    ImDrawList* dl = igGetWindowDrawList();
    float r = 6.0f * s;
    // the panel's body (Blender's region with overlap: rounded on the left, translucent) and the tabs' strip
    ImDrawList_AddRectFilled(dl, p, V2(p.x + total, p.y + h), theme_with_alpha(g_theme.region_bg, 0.96f), r,
                             ImDrawFlags_RoundCornersLeft);
    ImDrawList_AddRectFilled(dl, V2(p.x + s_sb.content_w, p.y), V2(p.x + total, p.y + h), g_theme.tabs_bg, 0, 0);
    // the resize border (left edge)
    igSetCursorScreenPos(p);
    igInvisibleButton("##sbedge", V2(s_sb.m.edge, h), 0);
    bool edge_hot = igIsItemHovered(0) || igIsItemActive();
    if (edge_hot) igSetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (igIsItemActive()) sb->width = sb_clamp_width(&s_sb.m, x1 - io->MousePos.x - s_sb.m.tabs_w, s_sb.region_w) / s;
    ImDrawList_AddLine(dl, V2(p.x + 0.5f, p.y + r), V2(p.x + 0.5f, p.y + h - r),
                       edge_hot ? g_theme.sel : theme_with_alpha(g_theme.text, 0.12f), edge_hot ? 2.0f * s : 1.0f);
    // the tabs (a vertical strip on the right, the labels turned)
    float lw[16], ty0[16], ty1[16];
    int nt = n < 16 ? n : 16;
    for (int i = 0; i < nt; i++) lw[i] = igCalcTextSize(tabs[i].label, NULL, true, -1).x;
    sb_tab_rects(&s_sb.m, lw, nt, p.y + 4.0f * s, ty0, ty1);
    float tx = p.x + s_sb.content_w;
    for (int i = 0; i < nt; i++) {
        bool on = tabs[i].id == sb->tab;
        igSetCursorScreenPos(V2(tx, ty0[i]));
        igPushID_Int(tabs[i].id);
        if (igInvisibleButton("##sbtab", V2(s_sb.m.tabs_w, ty1[i] - ty0[i]), 0)) sb->tab = tabs[i].id;
        bool hot = igIsItemHovered(0);
        igPopID();
        ImU32 bg = on ? theme_with_alpha(g_theme.region_bg, 1.0f) : hot ? mix_col(g_theme.tabs_bg, g_theme.text, 0.10f) : 0;
        if (bg) ImDrawList_AddRectFilled(dl, V2(tx, ty0[i]), V2(tx + s_sb.m.tabs_w - 2.0f * s, ty1[i]), bg, 4.0f * s,
                                         ImDrawFlags_RoundCornersRight);
        if (on) ImDrawList_AddRectFilled(dl, V2(tx + s_sb.m.tabs_w - 4.0f * s, ty0[i] + 3 * s), V2(tx + s_sb.m.tabs_w - 2.0f * s, ty1[i] - 3 * s),
                                         g_theme.sel, 1.0f * s, 0);
        float fh = igGetFontSize();
        text_vertical(dl, tx + (s_sb.m.tabs_w - 2.0f * s - fh) * 0.5f, ty0[i] + (ty1[i] - ty0[i] - lw[i]) * 0.5f,
                      on ? g_theme.text : theme_with_alpha(g_theme.text, 0.7f), tabs[i].label);
    }
    // the content: a child with its own scrolling, a title row with the close button
    igSetCursorScreenPos(V2(p.x + s_sb.m.edge, p.y));
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * s, 6 * s));
    igPushStyleColor_U32(ImGuiCol_ChildBg, 0);
    char cid[64];
    snprintf(cid, sizeof cid, "##sbcontent_%s", id);
    igBeginChild_Str(cid, V2(s_sb.content_w - s_sb.m.edge, h), ImGuiChildFlags_AlwaysUseWindowPadding, 0);
    igPopStyleColor(1);
    igPopStyleVar(1);
    int ti = tab_index(tabs, n, sb->tab);
    const char* title = ti >= 0 ? tabs[ti].label : "";
    float bh = igGetFrameHeight(), title_x = igGetCursorPosX(), title_w = igGetContentRegionAvail().x;
    igAlignTextToFramePadding();
    igTextUnformatted(title, strstr(title, "##"));
    igSameLine(title_x + title_w - bh, 0);
    if (ui_icon_button_ex("##sbclose", ICON_CLOSE, false, NULL, bh, bh, icon_size(), 0, 0)) sb->open = false;
    char tip[96];
    snprintf(tip, sizeof tip, "%s", TR("Fechar o painel lateral"));
    ui_tooltip(tip, toggle_action);
    igSeparator();
    igDummy(V2(0, 2 * s));
    igPushStyleVar_Vec2(ImGuiStyleVar_ItemSpacing, V2(8 * s, 4 * s));
    return true;
}

void ui_sidebar_end(void) {
    if (s_sb.visible) {
        igPopStyleVar(1);
        igEndChild();
        igSetCursorPos(V2(0, 0)); // the outer window's size: the whole panel
        igDummy(V2(s_sb.content_w + s_sb.m.tabs_w, s_sb.y1 - s_sb.y0));
    }
    if (s_sb.began) ui_overlay_end();
    s_sb.visible = s_sb.began = false;
    s_sb.sb = NULL;
}

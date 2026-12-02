// Navigation shared by the 2D editors, as Blender's View2D: the middle button (or Alt+left with Emulate 3 Button
// Mouse) drags the view, Ctrl+middle zooms; the drag keeps going outside the canvas until the button goes up. Windows
// that scroll (the Outliner, the Properties, lists, the Manual, the asset grid) scroll with a middle drag by
// themselves (ui_nav_end_frame), unless an editor took the middle button that frame.
#include <math.h>

#include "app.h"
#include "ui.h"
#include "ui_drag.h"

static int s_claim_frame = -10;    // an editor navigated with the middle button this frame
static ImGuiWindow* s_scroll_win;  // the window a middle drag scrolls

void ui_nav_claim(void) { s_claim_frame = igGetFrameCount(); }

int ui_nav2d(UiNav2D* n, bool hovered, bool can_zoom, float* dx, float* dy, float* zoom, float* ax, float* ay) {
    ImGuiIO* io = igGetIO_Nil();
    App* app = ui_app();
    *dx = *dy = 0.0f;
    *zoom = 1.0f;
    *ax = n->x0;
    *ay = n->y0;
    int area = ui_current_area();
    if (n->mode != UI_NAV_NONE && n->area != area) return UI_NAV_NONE; // another area of the same editor drags
    if (n->mode == UI_NAV_NONE) {
        bool emulate = app && app->prefs.emulate_3button && io->KeyAlt;
        int button = -1;
        if (hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Middle, false)) button = ImGuiMouseButton_Middle;
        else if (hovered && emulate && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) button = ImGuiMouseButton_Left;
        if (button < 0) return UI_NAV_NONE;
        n->mode = can_zoom && io->KeyCtrl ? UI_NAV_ZOOM : UI_NAV_PAN;
        n->button = button;
        n->area = area;
        n->x0 = *ax = io->MousePos.x;
        n->y0 = *ay = io->MousePos.y;
    }
    if (!igIsMouseDown_Nil(n->button)) {
        n->mode = UI_NAV_NONE;
        return UI_NAV_NONE;
    }
    ui_nav_claim();
    ui_wrap_request_window(); // continuous grab: the view keeps moving past the edge
    if (n->mode == UI_NAV_PAN) {
        *dx = io->MouseDelta.x;
        *dy = io->MouseDelta.y;
        igSetMouseCursor(ImGuiMouseCursor_ResizeAll);
    } else {
        *zoom = ui_nav_zoom_factor(io->MouseDelta.x, io->MouseDelta.y, app ? app->prefs.zoom_sensitivity : 1.0f,
                                   app && app->prefs.invert_zoom);
    }
    return n->mode;
}

bool ui_nav2d_active(const UiNav2D* n) { return n->mode != UI_NAV_NONE && n->area == ui_current_area(); }

// The window under the mouse that scrolls (itself or a parent), NULL.
static ImGuiWindow* scrollable_under_mouse(void) {
    ImGuiContext* g = igGetCurrentContext();
    for (ImGuiWindow* w = g->HoveredWindow; w; w = w->ParentWindow) {
        if (w->ScrollMax.y > 0.0f || w->ScrollMax.x > 0.0f) return w;
        if (!(w->Flags & ImGuiWindowFlags_ChildWindow)) break;
    }
    return NULL;
}

void ui_nav_end_frame(void) {
    ImGuiIO* io = igGetIO_Nil();
    bool claimed = s_claim_frame == igGetFrameCount();
    if (igIsMouseClicked_Bool(ImGuiMouseButton_Middle, false))
        s_scroll_win = claimed || igGetCurrentContext()->OpenPopupStack.Size > 0 ? NULL : scrollable_under_mouse();
    if (!s_scroll_win) return;
    if (!igIsMouseDown_Nil(ImGuiMouseButton_Middle) || claimed) {
        s_scroll_win = NULL;
        return;
    }
    // the content follows the mouse (Blender's view2d pan in lists)
    ImGuiWindow* w = s_scroll_win;
    if (w->ScrollMax.y > 0.0f && io->MouseDelta.y != 0.0f)
        igSetScrollY_WindowPtr(w, fminf(fmaxf(w->Scroll.y - io->MouseDelta.y, 0.0f), w->ScrollMax.y));
    if (w->ScrollMax.x > 0.0f && io->MouseDelta.x != 0.0f)
        igSetScrollX_WindowPtr(w, fminf(fmaxf(w->Scroll.x - io->MouseDelta.x, 0.0f), w->ScrollMax.x));
    igSetMouseCursor(ImGuiMouseCursor_ResizeAll);
}

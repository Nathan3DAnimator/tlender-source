// Frame-level input behaviors shared by every editor, as in Blender:
// - dragging a number field or slider hides the cursor and keeps it in place (it never reaches the screen's edge, the
//   value follows the motion), and the cursor comes back where the drag started;
// - an open menu, popover or dropdown closes with any mouse button outside it (middle, the side buttons X1/X2 too,
//   like the left click), and when the mouse goes far away from it;
// - cursor shapes ImGui has no name for (the crosshair of the area corners).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <GLFW/glfw3.h>

#include "platform.h"
#include "ui.h"
#include "ui_drag.h"

static UiPrecision s_prec;        // Shift slows drags down (ui_drag.h)
static bool s_virt_on;            // a drag runs on the virtual mouse (Shift precision), the OS cursor put back on it
static ImVec2_c s_virt, s_real;   // the virtual mouse and where the OS cursor really was this frame
static bool s_modal_req;          // a modal of the 3D viewport owns the mouse (input.c, last frame)
static bool s_lock;               // a number drag holds the cursor
static ImVec2_c s_lock_pos;       // where it stays (and comes back)
static float s_warp_x, s_warp_y;  // the jump of the last warp, taken out of the next frame's mouse delta
static double s_lock_read_x, s_lock_read_y; // the OS cursor where this frame's motion was read (a number drag)
static bool s_lock_read;
static int s_os_cursor;           // UiOsCursor asked for this frame
static int s_os_cursor_applied;
static GLFWcursor* s_crosshair;
// Continuous grab: a drag asks for it each frame with its area (ui_wrap_request); the virtual mouse then runs and the
// OS cursor comes back from the other side of the area when it reaches an edge.
static bool s_wrap_req, s_wrap_on;
static double s_os_x, s_os_y; // where the OS cursor is (measured, or where it was put) during a virtual-mouse drag
static float s_wrap_req_r[4], s_wrap_r[4];
static float s_wrap_margin = 2.0f;

void ui_wrap_request(float x0, float y0, float x1, float y1) {
    if (x1 - x0 < 8.0f || y1 - y0 < 8.0f) return;
    s_wrap_req = true;
    s_wrap_req_r[0] = x0;
    s_wrap_req_r[1] = y0;
    s_wrap_req_r[2] = x1;
    s_wrap_req_r[3] = y1;
}

void ui_wrap_request_window(void) {
    ImVec2_c p = igGetWindowPos(), s = igGetWindowSize();
    ui_wrap_request(p.x, p.y, p.x + s.x, p.y + s.y);
}

ImVec2_c ui_mouse_screen(void) {
    ImGuiIO* io = igGetIO_Nil();
    if (!s_virt_on) return io->MousePos;
    ImVec2_c m = s_virt;
    if (s_wrap_on) ui_wrap_point(s_virt.x, s_virt.y, s_wrap_r, s_wrap_margin, &m.x, &m.y);
    return m;
}

void ui_request_os_cursor(int shape) { s_os_cursor = shape; }

bool ui_number_drag_active(void) { return s_lock; }

// A drag field or slider is being dragged with the mouse: they ask ImGui for the Left/Right navigation keys while
// active (text fields too, but those take text input), and the mouse moved past the drag threshold. A click on a
// window's empty space (the node canvas, the AnimGraph, any editor drawn without items) activates the window's move
// id, which claims every key, Left/Right included: that is not a number drag (ui_drag.h).
static bool number_drag(void) {
    ImGuiContext* g = igGetCurrentContext();
    ImGuiIO* io = igGetIO_Nil();
    const ImU32 lr = (1u << ImGuiDir_Left) | (1u << ImGuiDir_Right);
    NumberDragProbe p = {
        .active = g->ActiveId != 0,
        .from_mouse = g->ActiveIdSource == ImGuiInputSource_Mouse,
        .uses_left_right = (g->ActiveIdUsingNavDirMask & lr) == lr,
        .uses_all_keys = g->ActiveIdUsingAllKeyboardKeys,
        .window_move = g->ActiveId != 0 && ((g->ActiveIdWindow && g->ActiveId == g->ActiveIdWindow->MoveId) ||
                                            (g->MovingWindow && g->ActiveId == g->MovingWindow->MoveId)),
        .text_input = io->WantTextInput,
        .mouse_down = igIsMouseDown_Nil(ImGuiMouseButton_Left),
        .drag_dist_sq = io->MouseDragMaxDistanceSqr[0],
        .drag_threshold = io->MouseDragThreshold,
    };
    return ui_number_drag_locks(&p);
}

// The popups of the stack that are on screen: their union, and whether the stack holds a modal dialog.
static bool popup_bounds(float* x0, float* y0, float* x1, float* y1, bool* modal) {
    ImGuiContext* g = igGetCurrentContext();
    *modal = false;
    *x0 = *y0 = 1e30f;
    *x1 = *y1 = -1e30f;
    bool any = false;
    for (int i = 0; i < g->OpenPopupStack.Size; i++) {
        const ImGuiPopupData* p = &g->OpenPopupStack.Data[i];
        const ImGuiWindow* w = p->Window;
        if (!w) return false; // opened this frame: not placed yet
        if (w->Flags & ImGuiWindowFlags_Modal) *modal = true;
        if (!w->WasActive || w->Appearing || w->Size.x <= 0.0f) return false;
        *x0 = fminf(*x0, w->Pos.x);
        *y0 = fminf(*y0, w->Pos.y);
        *x1 = fmaxf(*x1, w->Pos.x + w->Size.x);
        *y1 = fmaxf(*y1, w->Pos.y + w->Size.y);
        if (i == 0) { // where it was opened from (the header button under it, or the mouse for a key)
            *x0 = fminf(*x0, p->OpenMousePos.x);
            *y0 = fminf(*y0, p->OpenMousePos.y);
            *x1 = fmaxf(*x1, p->OpenMousePos.x);
            *y1 = fmaxf(*y1, p->OpenMousePos.y);
        }
        any = true;
    }
    return any;
}

void ui_precision_modal(void) { s_modal_req = true; }

// PREC_WRAP: no Shift precision, only the virtual mouse of the continuous grab (the navigation).
typedef enum PrecKind { PREC_NONE = 0, PREC_NUMBER, PREC_DRAG, PREC_WRAP } PrecKind;

// What Shift slows this frame: a number field or slider dragged with the mouse (ImGui scales its motion itself), any
// other item held with the left button (a color wheel, a node or key canvas: the mouse becomes virtual), a modal of
// the 3D viewport (input.c asks every frame). Not a drag and drop, a text field, a floating window moved by its title.
static PrecKind precision_kind(void) {
    ImGuiContext* g = igGetCurrentContext();
    ImGuiIO* io = igGetIO_Nil();
    bool modal = s_modal_req;
    s_modal_req = false;
    if (g->ActiveId != 0 && g->ActiveIdSource == ImGuiInputSource_Mouse && io->MouseDown[0] && !io->WantTextInput &&
        !g->DragDropActive) {
        const ImU32 lr = (1u << ImGuiDir_Left) | (1u << ImGuiDir_Right);
        if ((g->ActiveIdUsingNavDirMask & lr) == lr && !g->ActiveIdUsingAllKeyboardKeys) return PREC_NUMBER;
        const ImGuiWindow* mw = g->MovingWindow;
        if (mw && g->ActiveId == mw->MoveId && !(mw->Flags & (ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove)) &&
            g->ActiveIdClickOffset.y < mw->TitleBarHeight)
            return PREC_NONE; // a floating window dragged by its title
        return PREC_DRAG;
    }
    return modal ? PREC_DRAG : PREC_NONE;
}

static void precision_new_frame(App* app) {
    ImGuiIO* io = igGetIO_Nil();
    PrecKind kind = precision_kind();
    if (s_wrap_on && !app->prefs.continuous_grab) s_wrap_on = false;
    if (kind == PREC_NONE && s_wrap_on) kind = PREC_WRAP;
    float f = ui_precision_step(&s_prec, kind == PREC_NUMBER || kind == PREC_DRAG, io->KeyShift, kind == PREC_NUMBER);
    if (kind == PREC_NUMBER) {
        // ImGui's own tweaks (Shift ×10, Alt ×0.01) are off: Shift is Blender's precision, Alt is free.
        io->MouseDelta.x *= f;
        io->MouseDelta.y *= f;
        io->KeyShift = io->KeyAlt = false;
        s_virt_on = false;
        return;
    }
    if (g_platform_synthetic_input) { // the program's own test moves ImGui's mouse, not the OS cursor: no virtual mouse
        s_virt_on = false;
        return;
    }
    double ox = 0.0, oy = 0.0;
    glfwGetCursorPos(app->window, &ox, &oy); // the OS cursor, whatever events ImGui got this frame
    if (kind == PREC_NONE) {
        if (s_virt_on && isfinite(ox) && isfinite(oy)) {
            // the drag ended: ImGui's mouse goes back to the OS cursor (it holds the virtual one until an event comes)
            io->MousePos = io->MousePosPrev = V2(ox, oy);
            io->MouseDelta = V2(0, 0);
        }
        s_virt_on = false;
        return;
    }
    // The virtual mouse: it moves a tenth with Shift, the OS cursor is put back on it (or where it lands in the area
    // with the continuous grab) at the end of the frame. Its motion is measured on the OS cursor itself (glfw), not on
    // ImGui's position: after a jump of the cursor ImGui keeps the virtual position until an event arrives, and taking
    // the jump out of that doubled the virtual mouse every frame (to infinity, NaN in the transform).
    s_real = V2(ox, oy);
    if (!s_virt_on) {
        s_virt_on = true;
        s_virt = igIsMousePosValid(&io->MousePos) ? io->MousePos : s_real;
        s_os_x = ox;
        s_os_y = oy;
        io->MouseDelta = V2(0, 0);
    } else {
        float dx = (float)(ox - s_os_x), dy = (float)(oy - s_os_y);
        if (!isfinite(dx) || !isfinite(dy)) dx = dy = 0.0f;
        s_os_x = ox;
        s_os_y = oy;
        s_virt.x += dx * f;
        s_virt.y += dy * f;
        io->MouseDelta = V2(dx * f, dy * f);
    }
    static int dbg = -1;
    if (dbg < 0) dbg = getenv("TLENDER_WRAP_DEBUG") != NULL;
    if (dbg)
        printf("[wrap] real %.1f %.1f  delta %.1f %.1f  virt %.1f %.1f  f %.2f  wrap %d\n", s_real.x, s_real.y,
               io->MouseDelta.x, io->MouseDelta.y, s_virt.x, s_virt.y, f, (int)s_wrap_on);
    io->MousePos = io->MousePosPrev = s_virt;
}

void ui_input_new_frame(App* app) {
    (void)app;
    num_limits_group(false); // a ui_next_limits / ui_next_hard_range no field took last frame doesn't reach this one
    ImGuiIO* io = igGetIO_Nil();
    s_lock_read = false;
    if (s_lock && !g_platform_synthetic_input) {
        // A number drag holds the cursor at its start: the motion is where the OS cursor is now, read from the system,
        // against where it was put. The mouse events can't be trusted for it: the one of the warp sometimes came a
        // frame late (at a few hundred FPS), the value went back for a frame and forward on the next one (the sliders
        // flickered and jumped back while dragged).
        double cx = 0.0, cy = 0.0;
        glfwGetCursorPos(app->window, &cx, &cy);
        io->MouseDelta.x = (float)(cx - s_lock_pos.x);
        io->MouseDelta.y = (float)(cy - s_lock_pos.y);
        s_lock_read_x = cx, s_lock_read_y = cy;
        s_lock_read = true;
        s_warp_x = s_warp_y = 0.0f;
    } else if (s_warp_x != 0.0f || s_warp_y != 0.0f) { // synthetic input (the tests): the events are exact
        io->MouseDelta.x -= s_warp_x;
        io->MouseDelta.y -= s_warp_y;
        s_warp_x = s_warp_y = 0.0f;
    }
    precision_new_frame(app);
    ui_filter_new_frame(!app->keymap_capturing); // typing in an open menu or dropdown searches it
    // ImGui closes popups on a left or right click outside them; the other buttons do the same here, so any button
    // (the middle one, the mouse's side buttons) dismisses a menu like the left click does. The click is consumed:
    // the area under it doesn't see it (ImGui wants the mouse while a popup is open).
    ImGuiContext* g = igGetCurrentContext();
    if (g->OpenPopupStack.Size > 0)
        for (int b = ImGuiMouseButton_Middle; b < ImGuiMouseButton_COUNT; b++)
            if (io->MouseClicked[b]) {
                igClosePopupsOverWindow(g->HoveredWindow, true);
                break;
            }
}

void ui_input_end_frame(App* app) {
    ImGuiIO* io = igGetIO_Nil();
    ui_nav_end_frame(); // a middle drag over a list scrolls it
    ui_expr_end_frame(app); // a "#expr" typed in a field without a channel
    ui_drag_toggle_end_frame(); // the drag toggle ends with the button
    // Shift precision: the OS cursor goes where the virtual mouse is (the motion of the next frame starts there). With
    // the continuous grab it goes where the virtual mouse lands in the area (modulo its size): that jump is taken out
    // of the next frame's motion.
    bool captured = glfwGetInputMode(app->window, GLFW_CURSOR) == GLFW_CURSOR_DISABLED;
    bool wrap = s_wrap_req && app->prefs.continuous_grab && !captured;
    if (wrap) {
        memcpy(s_wrap_r, s_wrap_req_r, sizeof s_wrap_r);
        s_wrap_margin = 2.0f * (app->ui_scale > 0.0f ? app->ui_scale : 1.0f);
    }
    if (s_virt_on && !captured) {
        float tx = s_virt.x, ty = s_virt.y;
        if (wrap && s_wrap_on) ui_wrap_point(s_virt.x, s_virt.y, s_wrap_r, s_wrap_margin, &tx, &ty);
        if (fabsf(tx - (float)s_os_x) > 0.5f || fabsf(ty - (float)s_os_y) > 0.5f) {
            if (!g_platform_synthetic_input) glfwSetCursorPos(app->window, tx, ty);
            s_os_x = tx; // the next frame's motion starts there
            s_os_y = ty;
        }
    }
    s_wrap_on = wrap;
    s_wrap_req = false;
    // Number drags: hidden cursor held at the start point (the delta of each warp is removed next frame).
    if (number_drag()) {
        if (!s_lock) {
            s_lock = true;
            s_lock_pos = io->MouseClickedPos[0];
        }
        igSetMouseCursor(ImGuiMouseCursor_None);
        if (!g_platform_synthetic_input) {
            // Back to the start, keeping what moved since the motion was read this frame (counted next frame)
            double cx = 0.0, cy = 0.0;
            glfwGetCursorPos(app->window, &cx, &cy);
            double tx = s_lock_pos.x + (s_lock_read ? cx - s_lock_read_x : cx - io->MousePos.x);
            double ty = s_lock_pos.y + (s_lock_read ? cy - s_lock_read_y : cy - io->MousePos.y);
            if (fabs(tx - cx) > 0.5 || fabs(ty - cy) > 0.5) glfwSetCursorPos(app->window, tx, ty);
        } else {
            float dx = s_lock_pos.x - io->MousePos.x, dy = s_lock_pos.y - io->MousePos.y;
            if (fabsf(dx) > 0.5f || fabsf(dy) > 0.5f) {
                s_warp_x = dx;
                s_warp_y = dy;
            }
        }
    } else if (s_lock) {
        s_lock = false;
        if (!g_platform_synthetic_input) glfwSetCursorPos(app->window, s_lock_pos.x, s_lock_pos.y);
    }

    // A menu or popover closes when the mouse goes far from it (Blender's menu safety margin); not a modal dialog, not
    // while dragging something in it or with a query typed in its search.
    float x0, y0, x1, y1;
    bool modal = false;
    if (popup_bounds(&x0, &y0, &x1, &y1, &modal) && !modal && !igIsAnyItemActive() && !ui_search_typing() &&
        !app->keymap_capturing) {
        float m = 60.0f * app->ui_scale; // three widget units
        float mx = io->MousePos.x, my = io->MousePos.y;
        if (igIsMousePosValid(NULL) && (mx < x0 - m || mx > x1 + m || my < y0 - m || my > y1 + m))
            igClosePopupToLevel(0, true);
    }

    // OS cursor shapes ImGui doesn't have: the backend leaves the cursor alone while NoMouseCursorChange is set.
    int want = s_lock ? UI_OSCURSOR_NONE : s_os_cursor;
    s_os_cursor = UI_OSCURSOR_NONE;
    if (want == UI_OSCURSOR_CROSSHAIR) {
        if (!s_crosshair) s_crosshair = glfwCreateStandardCursor(GLFW_CROSSHAIR_CURSOR);
        io->ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        if (s_os_cursor_applied != want && glfwGetInputMode(app->window, GLFW_CURSOR) != GLFW_CURSOR_DISABLED) {
            glfwSetInputMode(app->window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
            glfwSetCursor(app->window, s_crosshair);
        }
    } else if (s_os_cursor_applied != UI_OSCURSOR_NONE) {
        io->ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange; // the backend sets ImGui's cursor again
    }
    s_os_cursor_applied = want;
}

void ui_input_shutdown(void) {
    if (s_crosshair) glfwDestroyCursor(s_crosshair);
    s_crosshair = NULL;
}

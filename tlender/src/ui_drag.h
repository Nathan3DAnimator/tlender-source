// Decisions of the frame-level drag behaviors (ui_input.c, ui_screen.c) as plain functions, so the tests can check them
// without ImGui.
#pragma once
#include <stdbool.h>
#include <stddef.h>

// What ImGui says about the active item this frame (ui_input.c fills it from the ImGui context).
typedef struct NumberDragProbe {
    bool active;           // an item is active
    bool from_mouse;       // activated by the mouse (not the keyboard or a gamepad)
    bool uses_left_right;  // it claimed the Left/Right navigation keys: drag fields and sliders do while active
    bool uses_all_keys;    // it claimed every key: a window being moved (also a click on a window's empty space, where
                           // ImGui activates the window's move id even when the window can't move), a drag and drop
                           // source, a box selection. Not a number field, even though Left/Right are among the keys.
    bool window_move;      // the active id is a window's move id
    bool text_input;       // typing in it (a field clicked to edit its text)
    bool mouse_down;       // left button held
    float drag_dist_sq;    // how far the mouse went from the click, squared
    float drag_threshold;  // ImGui's drag threshold (pixels)
} NumberDragProbe;

// A number field or slider is being dragged with the mouse: the cursor hides and stays where the drag started.
// Anything else that holds the left button (a node, a link, a canvas box, a window's empty space) keeps the cursor
// free: holding it there turned a node drag into a node shaking in place.
bool ui_number_drag_locks(const NumberDragProbe* p);

// Radius of the area corner zones (the action zones that split, join and swap areas) for a UI scale. Blender's corner
// zone is a quarter circle a bit under a widget unit; 9 px was hard to hit.
float ui_corner_zone_radius(float ui_scale);

// The box of a box selection from the press point (ax, ay) to the mouse (bx, by), in any direction: out = x0, y0, x1,
// y1 with x0 <= x1 and y0 <= y1. clip_y0 < clip_y1 keeps it inside that band (the timeline's keys under its ruler;
// equal: no clipping). The timeline lost the box when dragging upward: its height came out zero.
void ui_select_box_rect(float ax, float ay, float bx, float by, float clip_y0, float clip_y1, float out[4]);

// Pie menus (Z, Ctrl+Tab): the directions of the items in Blender's order: west, east, south, north, north-west,
// north-east, south-west, south-east (screen y grows downward).
extern const float ui_pie_slots[8][2];
// The pie item a mouse at (mx, my) points to: the slot nearest to its direction among the first n, -1 inside the dead
// zone around the center (cx, cy).
int ui_pie_hover(float cx, float cy, float mx, float my, float dead, int n);

// Shift slows a drag down, as in Blender: the motion while it is held counts a tenth, from where it was pressed (no
// jump when it goes down or up). Number fields and sliders follow Shift whenever it is held (Blender's ui_numedit);
// the other drags (the G / R / S modal, a gizmo, nodes, keys, UVs, a color wheel) only when Shift goes down during the
// drag: held when the drag started it extends a selection or picks a plane (Blender's transform Precision event).
#define UI_PRECISION_FACTOR 0.1f
typedef struct UiPrecision {
    bool dragging; // a drag ran last frame
    bool armed;    // Shift was up at some point of this drag
} UiPrecision;
// One frame: dragging = a drag that Shift can slow runs now, number = a number field or slider. Returns the factor of
// this frame's mouse motion (1 or UI_PRECISION_FACTOR).
float ui_precision_step(UiPrecision* p, bool dragging, bool shift, bool number);

// --- 2D editor navigation (View2D) -----------------------------------------------------------------------------
// Ctrl+middle drag zooms (Blender's view2d.zoom drag): the factor for a mouse motion (dx, dy) in pixels since the last
// frame; right and up zoom in.
float ui_nav_zoom_factor(float dx, float dy, float sensitivity, bool invert);
// Zooms the axis range [*a, *b] by factor (< 1 zooms in) around at: the value at `at` stays where it is.
void ui_axis_zoom(float* a, float* b, float at, float factor);

// The mouse wheel over a time axis, as in Blender's animation editors (Timeline, Dope Sheet, Graph Editor, the
// Sequencer): the wheel zooms the time around the mouse, Ctrl+wheel scrolls through time (a tenth of the view per
// notch), Shift+wheel scrolls the rows (*rows += -wheel * row_step, when rows isn't NULL). [*f0, *f1] are the frames
// shown over the pixels x0..x1, mx the mouse. min_span keeps the view from collapsing. Returns UI_TW_* bits of what
// changed.
enum { UI_TW_TIME = 1, UI_TW_ROWS = 2 };
int ui_time_wheel(float* f0, float* f1, float x0, float x1, float mx, float wheel, bool ctrl, bool shift, float* rows,
                  float row_step, float min_span);

// --- Typed search in menus and dropdowns (ui_filter.c) -----------------------------------------------------------
// Case and accent insensitive: every word of the query appears in the text ("princ vol" -> "Principled Volume").
bool ui_search_match(const char* text, const char* query);
// The query typed in a menu: characters (UTF-32 from the keyboard) appended as UTF-8 (control characters dropped, a
// leading space too), Backspace removes the last whole character. False when nothing changed.
bool ui_query_type(char* query, size_t cap, const unsigned int* chars, int n);
bool ui_query_backspace(char* query);
// The highlight of the results after Up / Down: wraps around like Blender's menus (0 without results).
int ui_query_wrap(int sel, int count);

// --- Continuous grab (Blender's Input > Mouse > Continuous Grab) --------------------------------------------------
// A drag that reaches the edge of its area comes back from the other side and keeps going: the drag follows a virtual
// mouse that never stops, and the OS cursor is put where the virtual one lands in the area, modulo its size. r: x0,
// y0, x1, y1 of the area; margin: how far from the edge the cursor turns around. Inside, the point itself.
void ui_wrap_point(float x, float y, const float r[4], float margin, float* ox, float* oy);

// --- Drag toggle (Blender's): pressing a toggle and dragging over others of the same kind gives them all the state
// the first one took (the Outliner's eyes, checkboxes). The mouse may move fast: what counts is the segment it went
// along this frame, from (ax, ay) to (bx, by), touching the toggle's rectangle r (x0, y0, x1, y1).
bool ui_segment_hits_rect(float ax, float ay, float bx, float by, const float r[4]);

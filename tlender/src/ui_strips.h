// The window's strips (plan item MI8): fixed regions outside the tree of areas, along the top, the bottom, the left
// and the right of the window, each with a kind, in an order, with a size, and collapsible. The interface profile says
// them in "janela" (ui_profile.h):
//   "janela": { "topo": [ { "tipo": "acoes", "acoes": ["FILE_NEW", "UNDO"], "altura": 30 } ], "base": ["ajuda"],
//               "esquerda": [], "direita": [] }
// an item is the kind's code, or an object with "tipo" and, optionally, "altura" (pixels at 100%: the strip's
// thickness; 0 or missing: the kind's) and what the kind needs ("acoes": the keymap actions of an action bar).
// The menu bar and the status bar are the first strip of the top and the last of the bottom, always there and drawn
// by the code they always had: a profile without "janela" strips (Blender's) has exactly the window of before.
// Pure data and geometry here (no ImGui); ui_strips_draw.c draws them.
#pragma once
#include <stdbool.h>

#include "ui_profile.h"

typedef enum StripSide { STRIP_TOP = 0, STRIP_BOTTOM, STRIP_LEFT, STRIP_RIGHT, STRIP_SIDE_COUNT } StripSide;
const char* strip_side_key(int side); // "topo", "base", "esquerda", "direita"

typedef enum StripKind {
    STRIP_MENU_BAR = 0,  // "barra_menus": the main menu bar with the tabs (always the first of the top)
    STRIP_STATUS_BAR,    // "barra_status": the status bar (always the last of the bottom)
    STRIP_ACTIONS,       // "acoes": a row (or a column, on the sides) of buttons that run keymap actions
    STRIP_HELP,          // "ajuda": the hints of what the mouse and the keys do here (the status bar's hints)
    STRIP_TOOL_BOX,      // "tool_box" (MI11): the 3D view's toolbar (the tools; in a mesh's Edit Mode, the modeling
                         // tools too) in a strip of the left or the right, out of the view
    STRIP_TIME_SLIDER,   // "time_slider" (MI15): the frames of the playback range, the keys in red, the interval
    STRIP_RANGE_SLIDER,  // "range_slider" (MI15): the animation's start and end and the playback range (time_slider.h)
    STRIP_COMMAND_LINE,  // "linha_comando" (MI16): a command typed by name, its answer and the command history
    STRIP_CHANNEL_BOX,   // "channel_box" (MI12): the channels of the selected objects and the Layer Editor (channel_box.h)
    STRIP_STATUS_LINE,   // "status_line" (MI9): menu set, file, selection masks, snapping, history and render buttons
    STRIP_SHELF,         // "shelf" (MI10): tabs of buttons ("abas": [ { "nome", "itens": [ items of ui_menus.h ] } ]) and the
                         // user's Custom tab (ui_shelf.c)
    STRIP_KIND_COUNT
} StripKind;
const char* strip_kind_code(int kind);
int strip_kind_from_code(const char* code); // -1
bool strip_kind_drawn(int kind);            // the program has what to draw in it
bool strip_kind_on_side(int kind, int side); // an action bar goes anywhere; the help line only along the top or bottom;
                                             // the tool box only on the left or the right

#define STRIP_MAX 16         // strips of a window
#define STRIP_ACTIONS_MAX 32 // buttons of an action bar
#define STRIP_SHELF_TABS 16   // tabs of a shelf

typedef struct Strip {
    int kind, side;
    float size;                    // thickness in pixels at 100%, 0: the kind's own (the drawing says it)
    int actions[STRIP_ACTIONS_MAX]; // KmAction of each button
    int action_count;
    const JsonValue* data;         // the strip's item in the file when it is an object (a shelf's tabs), NULL
} Strip;

typedef struct StripLayout {
    Strip items[STRIP_MAX]; // each side in the order of the file: the top's from the top down, the bottom's from the
    int count;              // top down too (the last one touches the window's edge), the sides' from the edge inward
} StripLayout;

// What the reader has to say about the "janela" strips of one profile (called by ui_profile_parse): false on an error.
bool strips_check(const JsonValue* window, const char* who, UiProfileLog* log);
// The strips of a profile through its bases (each side from the nearest profile that says it), only the kinds the
// program draws. The menu bar and the status bar are not in the list: they are always there.
void strips_of_profile(const UiProfileSet* set, int index, StripLayout* out);

// Where each strip goes. `rect` is the window's free rectangle (x, y, w, h: below the menu bar, above the status
// bar); thick[i] is strip i's thickness in screen pixels (0 leaves it out). The top strips take the full width from
// the top, the bottom ones from the bottom, the sides what is left between them. out[i] is the strip's rectangle
// and `rect` comes back as what is left for the areas (never under 1 pixel in a direction).
void strips_place(const StripLayout* l, const float* thick, float rect[4], float out[][4]);

// The key of a strip in the preferences' hidden list ("faixa:topo:0:acoes"): a collapsed strip.
void strip_collapse_key(const StripLayout* l, int index, char* out, size_t cap);

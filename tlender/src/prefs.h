// User preferences (Edit > Preferences), saved as text in %APPDATA%\Tlender\userpref.ini.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "keymap.h"

#include "theme.h"

// Preferences > Interface > Tamanhos: one click sets the scale, the touch targets, the font and the touch bar.
typedef enum PrefsSizePreset { PREFS_SIZE_PC = 0, PREFS_SIZE_TABLET, PREFS_SIZE_PHONE } PrefsSizePreset;

typedef struct Prefs {
    // Interface
    float resolution_scale; // multiplies the monitor DPI scale (Blender's Resolution Scale)
    int language;           // Language (i18n.h), saved by its code
    int theme;              // ThemePreset (theme.h): the base colors
    ThemeOverrides theme_over; // the colors edited on top of it (Preferences > Theme)
    char theme_name[64];    // the name shown for an imported or saved theme ("": the preset's)
    bool theme_metrics;     // the theme's own measures (corners, spacing, font; theme.h ThemeMetrics); off: the program's
    char shelf_tab[32];     // the active tab of the Shelf strip, by name ("": the first)
    char menu_set[32];      // the active menu set of the profile's menu bar, by name ("": the first)
    bool test_log;          // the test record is on (test_log.h): local file, off by default
    bool echo_all_commands; // the command history lists the commands run by keys too (Maya's Echo All Commands)
    bool profile_menus;     // the menu bar and header menus of the interface profile (ui_menus.h); off: Tlender's own
    bool profile_icons;     // the icons of the interface profile's pack (icon_pack.h); off: the program's own
    bool profile_strips;    // the window's strips of the interface profile (ui_strips.h); off: only the menu and status bars
    int profile_terms;      // UIP_TERMS_*: the names of the interface profile (interface_preset_glossary)
    bool tooltips;
    bool tooltip_shortcuts; // show the shortcut in tooltips
    // Sizes (Preferences > Interface > Tamanhos; Tlender Mobile starts with the phone or tablet preset): the touch
    // targets (padding, spacing, scrollbars, grabs) and the font, on top of the resolution scale.
    float touch_size;       // 1 = the PC's layout, up to 2
    float font_size;        // 0.7 to 1.6
    // The touch bar (ui_touchbar.c): the keys a screen without a keyboard lacks (Tab, G/R/S, Ctrl+Z, Shift held...).
    bool touchbar;
    float touchbar_size;    // 0.6 to 2
    int touchbar_side;      // 0 bottom, 1 left, 2 right
    int touch_two_fingers;  // two fingers in the 3D viewport: 0 orbit (three pan), 1 pan (three orbit)

    // Input
    bool emulate_numpad;    // number row acts as the numpad (views)
    bool emulate_3button;   // Alt+left mouse = middle mouse
    float orbit_sensitivity;
    float zoom_sensitivity;
    bool invert_zoom;       // wheel / drag direction
    bool orbit_selection;   // orbit around the selection instead of the view center
    bool zoom_to_mouse;     // wheel zoom toward the mouse position

    // Viewport
    bool show_grid;
    bool show_fps;
    float gizmo_size;       // transform manipulators, pixels (Blender: 75)
    int outline_width;      // the selection outline, pixels on each side of the silhouette (Blender's theme: 1)
    bool vsync;             // present at the monitor's refresh rate (off: as fast as the frame limit allows)
    bool fps_limit_on;
    int fps_limit;          // frames per second, 1-5000 (when fps_limit_on)
    bool gpu_skinning;      // the Armature modifier of the viewport on the GPU (skin.h)
    int skin_influences;    // influences per vertex it keeps: 4, 8 or 0 (all)
    int pixel_size;         // the Rendered viewport's pixel size (Blender's Quality > Pixel Size): 0 automatic, 1, 2, 4 or 8
    int viewport_aa;        // the viewport's anti-aliasing (MSAA samples of the window: 1 off, 2, 4 or 8); read at startup
                            // (prefs_peek_int before the Vulkan context), a change takes effect when the program opens again

    // Save & Load
    bool autosave;
    int autosave_minutes;
    // Undo (Blender's Undo Steps and Undo Memory Limit): steps kept, and the memory of the mesh steps in MB (0: no
    // limit) before the oldest go.
    int undo_steps;
    int undo_memory_mb;
    // The memory the simulations' baked frames read from disk may take, for the whole program (simcache.h), in MB.
    int sim_cache_mb;
    // Animation > Pose and motion (plan Part 15, rule 15.0): the optional pose tools (the character definition, the
    // reference pose, joint limits and masses; later the pose by dragging). Off by default: nothing of them shows.
    bool pose_tools;
    bool cached_playback;  // I9: the rig's results remembered per frame while playing, the range filled when idle (on)

    Keymap keymap;

    // Quick Favorites (Q), like Blender's user menus: one list per editor (and per mode in the 3D viewport).
#define PREFS_FAVORITES 64
    struct PrefsFavorite {
        char space[32]; // editor code, and the 3D viewport's mode: "VIEW_3D:objectmode", "NODE_EDITOR"
        char kind;      // 'a' a keymap action, 'm' a whole menu, 'i' an item of a menu
        char data[160]; // action id; menu id; "menu|submenu|...|item" (msgids)
    } favorites[PREFS_FAVORITES];
    int favorite_count;

    // Areas of each workspace by its kind (screen.h text form, "" = the default layout): the format before the tabs
    // (workspaceN keys), still read for the tab of that kind when the file has no tabs.
#define PREFS_LAYOUTS 12
    char layout[PREFS_LAYOUTS][512];
    // The workspace tabs (workspace.h), "CODE|name|layout" each, in order, and the shown one. Like Blender's startup
    // file keeps them; no tabs: the factory ones.
#define PREFS_TABS 32
#define PREFS_TAB_LEN 800
    char tabs[PREFS_TABS][PREFS_TAB_LEN];
    int tab_count;
    int tab_active;

    // Blender's Auto-Save Preferences: every change is written to userpref.ini. Off: Save Preferences writes them.
    bool autosave_prefs;

    // Shader Editor search history (node_search.h): node idnames, most recent first, like Blender's recent searches.
    char node_recent[1024];

    // Asset libraries (asset.h), like Blender's File Paths > Asset Libraries: the user library's folder ("" =
    // %APPDATA%TlenderLibrary), the project library (the "Assets" folder next to the open .tlend) and more folders.
    char asset_user_library[512];
    bool asset_project_library;
#define PREFS_ASSET_LIBS 8
    struct PrefsAssetLib {
        char name[64];
        char path[512];
        bool enabled;
    } asset_libs[PREFS_ASSET_LIBS];
    int asset_lib_count;
    // Continuous Grab (Blender's Input > Mouse): a drag that reaches the edge of its area (G / R / S, a manipulator, the
    // navigation, a node or key drag) comes back from the other side and keeps going.
    bool continuous_grab;

    // Interface presets (interface_preset.h): how the viewport navigates with the mouse (NavStyle), the preset last
    // applied (for display) and the keymap preset it came from.
    int nav_style;
    int ui_preset;
    int keymap_preset;
    // Interface customization (Preferences > Customize, ui_custom.h): hidden items ("m:<menu path>", "t:<toolbar>/<button>",
    // "p:<panel>") and the order of the buttons of a toolbar ("<toolbar>|<button>,<button>...").
#define PREFS_HIDDEN 256
#define PREFS_HIDDEN_LEN 128
    char ui_hidden[PREFS_HIDDEN][PREFS_HIDDEN_LEN];
    int ui_hidden_count;
#define PREFS_ORDERS 16
#define PREFS_ORDER_LEN 1024
    char ui_order[PREFS_ORDERS][PREFS_ORDER_LEN];
    int ui_order_count;
    // The editor type menu's organization (editor_menu.h, sugestão #81): EditorMenuStyle and the custom one's text
    int editor_menu_style;
    char editor_menu_custom[1024];
    // Preferences > AI (mcp.h): the MCP server for AI clients, off by default; only on this computer (127.0.0.1) unless
    // the local network is allowed; every request carries the token; read only unless editing is allowed.
    bool mcp_enabled;
    int mcp_port;          // MCP_DEFAULT_PORT
    char mcp_token[96];    // made on the first start
    int mcp_access;        // MCP_ACCESS_READ (0) or MCP_ACCESS_EDIT (1)
    bool mcp_python;       // the run_python tool (with editing)
    bool mcp_lan;          // listens on every address of the machine (another device of the network)
    bool mcp_log_file;     // the log of the AI's actions also in mcp_log.txt
    // Preferences > AI: the FlowHMR checkout with its Python environment (tools/flowhmr_setup.ps1), the Mocap tab's
    // "Corpo pelo FlowHMR (externo)" (mocap_flowhmr.h). "": not set up.
    char flowhmr_dir[512];
    // Preferences > AI > Mocap (plan RG3, mocap_engine.h): the RGB MoCap installation the engine uses ("source": its
    // runtimes and models) and the engine folder ("home"; "" = mocap_engine_default_home). A flowhmr_dir that is an RGB
    // MoCap installation becomes the source when this is empty (prefs_load).
    char mocap_source_dir[512];
    char mocap_home_dir[512];
} Prefs;

// How the mouse navigates the 3D viewport (Preferences > Navigation, and the interface presets).
typedef enum NavStyle {
    NAV_STYLE_BLENDER = 0, // middle mouse orbits, Shift pans, Ctrl zooms (Alt+left with Emulate 3 Button Mouse)
    NAV_STYLE_ALT,         // Maya, Cinema 4D: Alt + left orbits, Alt + middle pans, Alt + right zooms
    NAV_STYLE_HOUDINI,     // Houdini: Space (or Alt) + left / middle / right: tumble, pan, dolly
    NAV_STYLE_FLY,         // Unreal Engine, Source Filmmaker: hold the right button to look around and fly with W/A/S/D
    NAV_STYLE_COUNT
} NavStyle;
const char* nav_style_name(int style); // msgid

// The customization lists: hidden items and toolbar orders.
bool prefs_ui_hidden(const Prefs* p, const char* key);
bool prefs_ui_set_hidden(Prefs* p, const char* key, bool hidden); // false when full or the key is invalid
const char* prefs_ui_order(const Prefs* p, const char* owner);  // the "<button>,<button>" list, NULL
bool prefs_ui_set_order(Prefs* p, const char* owner, const char* list); // "" or NULL removes it

void prefs_default(Prefs* p);
void prefs_size_preset(Prefs* p, PrefsSizePreset preset);
bool prefs_device_is_tablet(void); // Android: a screen of 7.5" or more; the PC: false
// Folder %APPDATA%\Tlender (created when missing). UTF-8.
bool prefs_dir(char* out, size_t cap);
bool prefs_default_path(char* out, size_t cap);
// startup.ini next to it: the user's defaults (Save User Defaults), what Load User Defaults goes back to.
bool prefs_startup_path(char* out, size_t cap);
// Missing keys keep their defaults; unknown keys are ignored. Returns false when the file can't be read.
bool prefs_load(Prefs* p, const char* path);
// One integer setting of the file (def when the file or the key is missing): main.c reads viewport_aa before the
// Vulkan context exists (its render pass takes the samples).
int prefs_peek_int(const char* path, const char* key, int def);
bool prefs_save(const Prefs* p, const char* path);
// Only the interface: theme, navigation, keymap, tabs and customization (a user interface preset; prefs_load reads it
// over the current preferences, leaving the rest as it was).
bool prefs_save_interface(const Prefs* p, const char* path);


// Quick Favorites of a space: index of an entry (-1), add at the end (false when present, full or invalid), remove,
// move up (delta -1) or down (+1) among the same space's entries.
typedef struct PrefsFavorite PrefsFavorite;
int prefs_favorite_find(const Prefs* p, const char* space, char kind, const char* data);
bool prefs_favorite_add(Prefs* p, const char* space, char kind, const char* data);
bool prefs_favorite_remove(Prefs* p, int index);
bool prefs_favorite_move(Prefs* p, int index, int delta);

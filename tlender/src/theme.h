// Interface themes: the colors of every editor, the built-in presets (Blender's own themes and the look of other
// programs of the industry: Maya, Unreal Engine, Houdini, Cinema 4D, Source Filmmaker...), a table of the editable
// colors (Preferences > Theme edits any of them; userpref.ini keeps the edits as overrides of the preset) and
// Blender's theme XML (import and export). Pure data (no ImGui): ui_theme.c turns a Theme into the ImGui style,
// the renderer reads the 3D viewport colors from g_theme_vp.
//
// A new color: a field in Theme, a row in THEME_FIELDS (theme.c) and its value in every preset (theme_fill).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct Theme {
    uint32_t screen_bg;        // gaps between areas
    uint32_t topbar_bg, statusbar_bg;
    uint32_t header_bg;        // editor headers
    uint32_t region_bg;        // editor background (Properties, Outliner...)
    uint32_t panel_bg, panel_header, panel_header_hover, subpanel_bg;
    uint32_t tabs_bg, tab_active, tab_hover;
    uint32_t text, text_dim, text_on_sel;
    uint32_t sel;              // selection / active (Blender's blue)
    uint32_t sel_soft;         // hover highlight in lists
    uint32_t widget, widget_hover, widget_dark; // buttons and fields; text fields and dropdowns are darker
    uint32_t widget_pressed;   // a number field or slider being dragged or typed in (Blender's inner_sel of wcol_num)
    uint32_t row_alt, row_sel, row_active;
    uint32_t icon, icon_object, icon_data, icon_collection, icon_world, icon_modifier, icon_render;
    uint32_t timeline_bg, timeline_out, timeline_ticks, playhead, key, key_sel;
    uint32_t viewport_text;
    // Shader Editor: canvas, grid, node body, labels, outlines, shadows (also under links) and the link being dragged
    uint32_t node_bg, node_grid, node_body, node_text, node_border, node_shadow, node_drag_link;
    uint32_t corner;           // splitter hover highlight
    uint32_t menu_bg;          // menus and popups
    uint32_t viewport;         // 3D viewport background
    // 3D viewport: selected and active objects (outline, wires), selected and unselected edit-mode elements, the tint
    // of selected faces, Pose Mode bones
    uint32_t vp_obj_selected, vp_obj_active, vp_edit_selected, vp_edit_wire, vp_edit_face, vp_bone_pose, vp_bone_active;
    float viewport_bg[3];      // `viewport` as floats (theme_finish)
    bool light;                // a light theme (dark text, ImGui's light base style)
} Theme;

// Colors are packed like ImGui's IM_COL32: r | g << 8 | b << 16 | a << 24.
#define THEME_RGBA(r, g, b, a) ((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16) | ((uint32_t)(a) << 24))

// The built-in presets. The first three keep their numbers (userpref.ini stores the index).
typedef enum ThemePreset {
    THEME_BLENDER_DARK = 0, THEME_BLENDER_LIGHT, THEME_DEEP_DARK,
    THEME_BLENDER_27,     // Blender 2.7x's grey theme
    THEME_MINIMAL_DARK,   // Blender's old bundled Minimal Dark
    THEME_PRINT,          // Blender's Print Friendly / White: light and plain
    THEME_HIGH_CONTRAST,  // black and white, yellow selection (accessibility)
    THEME_MAYA, THEME_UNREAL, THEME_HOUDINI, THEME_CINEMA4D, THEME_SFM, THEME_MODO, THEME_XSI,
    THEME_COUNT
} ThemePreset;

const char* theme_preset_name(int preset);   // msgid ("Blender Escuro")
const char* theme_preset_code(int preset);   // stable: "BLENDER_DARK", "MAYA"...
int theme_preset_from_code(const char* code); // -1
// The colors of a preset (unknown: Blender Dark), finished (theme_finish).
void theme_fill(int preset, Theme* t);
// The derived values (viewport_bg from viewport).
void theme_finish(Theme* t);

// --- The editable colors -------------------------------------------------------------------------------------
typedef enum ThemeGroup {
    TG_INTERFACE = 0, TG_PANELS, TG_WIDGETS, TG_ICONS, TG_ANIMATION, TG_NODES, TG_VIEWPORT, TG_COUNT
} ThemeGroup;
const char* theme_group_name(int group); // msgid

typedef struct ThemeField {
    const char* id;     // userpref.ini / theme files: "region_bg"
    const char* label;  // msgid
    int group;          // ThemeGroup
    size_t offset;      // of the uint32_t in Theme
    const char* xml;    // where it lives in Blender's theme XML ("user_interface/wcol_regular/inner"), NULL: Tlender's
} ThemeField;

int theme_field_count(void);
const ThemeField* theme_field(int i);
int theme_field_find(const char* id); // -1
uint32_t theme_get(const Theme* t, int field);
void theme_set(Theme* t, int field, uint32_t rgba);

#define THEME_MAX_FIELDS 64
// The measures of a theme's style (plan item MI6), in pixels at 100%: what was fixed in ui_setup_style. The defaults
// are the program's (Blender's look); a theme of another program says its own in its interface profile ("tema" of
// perfil.json: cantos, fonte_px, espaco, margem_campo, borda, icone_barra_px; interface_theme_metrics).
typedef struct ThemeMetrics {
    float rounding;        // of fields and buttons; windows, popups, tabs, grabs and scrollbars follow in proportion
    float font_px;         // the font's size before the user's scale (Sizes > Font)
    float spacing[2];      // between items
    float frame_pad[2];    // inside fields and buttons
    float border;          // the outline of fields and buttons, 0: none
    float toolbar_px;      // the buttons of the viewport's toolbars
} ThemeMetrics;
void theme_metrics_default(ThemeMetrics* m);

// Edits on top of a preset (Preferences > Theme): which fields were changed and their colors.
typedef struct ThemeOverrides {
    uint32_t color[THEME_MAX_FIELDS];
    uint8_t set[THEME_MAX_FIELDS];
    int light; // -1: the preset's, 0 dark, 1 light
} ThemeOverrides;
void theme_overrides_clear(ThemeOverrides* o);
int theme_overrides_count(const ThemeOverrides* o);
void theme_apply_overrides(Theme* t, const ThemeOverrides* o);
// The overrides that turn the preset into t (every field that differs).
void theme_overrides_from(ThemeOverrides* o, int preset, const Theme* t);

// "#rrggbb" or "#rrggbbaa" (alpha 255 when missing). False on bad text.
bool theme_parse_hex(const char* text, uint32_t* rgba);
void theme_format_hex(uint32_t rgba, char* out, size_t cap); // "#rrggbbaa"

// --- Blender's theme XML (Preferences > Themes > Install / Export in Blender) ------------------------------------
// Import: starts from `base` (a preset) and reads every color it knows; name (may be NULL) gets the file's stem.
// Unknown elements and attributes are skipped. False when the file can't be read or has no <bpy>.
bool theme_import_xml(const char* path, int base, Theme* out);
bool theme_import_xml_text(const char* text, int base, Theme* out);
// Export: a file Blender opens (its own elements and attributes) plus a <tlender> element with Tlender's colors.
bool theme_export_xml(const Theme* t, const char* path);
size_t theme_export_xml_text(const Theme* t, char* out, size_t cap); // bytes written (0: did not fit)

// --- The 3D viewport colors for the renderer (filled by theme_vp_update; defaults = Blender Dark) -----------------
typedef struct ThemeViewportColors {
    float obj_selected[4], obj_active[4], edit_selected[4], edit_wire[4], edit_face[4], bone_pose[4], bone_active[4];
} ThemeViewportColors;
extern ThemeViewportColors g_theme_vp;
void theme_vp_update(const Theme* t);

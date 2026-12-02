#include "prefs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "mocap_engine.h"
#include "platform.h"
#include "workspace.h"

#ifdef __ANDROID__
#include "tl_android.h"
#endif

bool prefs_device_is_tablet(void) {
#ifdef __ANDROID__
    return tl_android_screen_inches() >= 7.5f;
#else
    return false;
#endif
}

void prefs_size_preset(Prefs* p, PrefsSizePreset preset) {
    switch (preset) {
    case PREFS_SIZE_PHONE: // small screen held close: a compact layout with finger-sized targets
        p->resolution_scale = 0.8f;
        p->touch_size = 1.5f;
        p->font_size = 1.0f;
        p->touchbar = true;
        p->touchbar_size = 1.0f;
        break;
    case PREFS_SIZE_TABLET:
        p->resolution_scale = 0.9f;
        p->touch_size = 1.3f;
        p->font_size = 1.0f;
        p->touchbar = true;
        p->touchbar_size = 1.0f;
        break;
    case PREFS_SIZE_PC:
    default:
        p->resolution_scale = 1.0f;
        p->touch_size = 1.0f;
        p->font_size = 1.0f;
        p->touchbar = false;
        p->touchbar_size = 1.0f;
        break;
    }
}

void prefs_default(Prefs* p) {
    memset(p, 0, sizeof *p);
    p->resolution_scale = 1.0f;
    p->language = LANG_PT_BR;
    p->theme = THEME_BLENDER_DARK;
    p->tooltips = true;
    p->theme_metrics = true;
    p->profile_strips = true;
    p->profile_icons = true;
    p->profile_menus = true;
    p->tooltip_shortcuts = true;
    p->touch_size = 1.0f;
    p->font_size = 1.0f;
    p->touchbar = false; // the PC: off until switched on (Tlender Mobile: the phone/tablet preset below turns it on)
    p->touchbar_size = 1.0f;
    p->touchbar_side = 0;
    p->touch_two_fingers = 0;
#ifdef __ANDROID__
    prefs_size_preset(p, prefs_device_is_tablet() ? PREFS_SIZE_TABLET : PREFS_SIZE_PHONE);
    p->emulate_numpad = true; // the number row is the numpad (phones and tablets have none)
#else
    p->emulate_numpad = false;
#endif
    p->emulate_3button = true; // Tlender always had Alt+left orbit; Blender's default is off
    p->orbit_sensitivity = 1.0f;
    p->zoom_sensitivity = 1.0f;
    p->invert_zoom = false;
    p->orbit_selection = false;
    p->zoom_to_mouse = false;
    p->continuous_grab = true; // Blender's default
    p->show_grid = true;
    p->show_fps = false;
    p->gizmo_size = 75.0f;
    p->outline_width = 1;
    p->vsync = true;
    p->fps_limit_on = false;
    p->fps_limit = 144;
    p->gpu_skinning = true;
    p->skin_influences = 4;
    p->pixel_size = 0; // automatic
    p->viewport_aa = 4; // MSAA 4x (report #80: jagged edges without it)
    p->autosave = true;
    p->autosave_minutes = 2;
    p->undo_steps = 32;
    p->undo_memory_mb = -1; // automatic: a quarter of the RAM, up to 4 GB (undo_guard.h)
    p->sim_cache_mb = 1024;
    p->pose_tools = false;
    p->cached_playback = true;
    p->asset_project_library = true;
    p->autosave_prefs = true;
    p->mcp_port = 47823; // MCP_DEFAULT_PORT (the rest of the AI's settings: off, read only)
    theme_overrides_clear(&p->theme_over);
    keymap_default(&p->keymap);
}

const char* nav_style_name(int style) {
    static const char* names[NAV_STYLE_COUNT] = { N_("Blender (botão do meio)"), N_("Alt + mouse (Maya, Cinema 4D)"),
                                                  N_("Espaço ou Alt + mouse (Houdini)"),
                                                  N_("Voo com o botão direito (Unreal, SFM)") };
    return style >= 0 && style < NAV_STYLE_COUNT ? names[style] : "?";
}

bool prefs_ui_hidden(const Prefs* p, const char* key) {
    for (int i = 0; key && i < p->ui_hidden_count; i++)
        if (strcmp(p->ui_hidden[i], key) == 0) return true;
    return false;
}

bool prefs_ui_set_hidden(Prefs* p, const char* key, bool hidden) {
    if (!key || !key[0] || strlen(key) >= PREFS_HIDDEN_LEN || strchr(key, '\n')) return false;
    for (int i = 0; i < p->ui_hidden_count; i++)
        if (strcmp(p->ui_hidden[i], key) == 0) {
            if (!hidden) {
                memmove(p->ui_hidden[i], p->ui_hidden[i + 1], (size_t)(p->ui_hidden_count - i - 1) * PREFS_HIDDEN_LEN);
                p->ui_hidden_count--;
            }
            return true;
        }
    if (!hidden) return true;
    if (p->ui_hidden_count >= PREFS_HIDDEN) return false;
    snprintf(p->ui_hidden[p->ui_hidden_count++], PREFS_HIDDEN_LEN, "%s", key);
    return true;
}

const char* prefs_ui_order(const Prefs* p, const char* owner) {
    size_t n = owner ? strlen(owner) : 0;
    for (int i = 0; n && i < p->ui_order_count; i++)
        if (strncmp(p->ui_order[i], owner, n) == 0 && p->ui_order[i][n] == '|') return p->ui_order[i] + n + 1;
    return NULL;
}

bool prefs_ui_set_order(Prefs* p, const char* owner, const char* list) {
    if (!owner || !owner[0] || strchr(owner, '|') || strchr(owner, '\n') || (list && strchr(list, '\n'))) return false;
    size_t n = strlen(owner);
    int at = -1;
    for (int i = 0; i < p->ui_order_count; i++)
        if (strncmp(p->ui_order[i], owner, n) == 0 && p->ui_order[i][n] == '|') at = i;
    if (!list || !list[0]) {
        if (at >= 0) {
            memmove(p->ui_order[at], p->ui_order[at + 1], (size_t)(p->ui_order_count - at - 1) * PREFS_ORDER_LEN);
            p->ui_order_count--;
        }
        return true;
    }
    if (n + 1 + strlen(list) >= PREFS_ORDER_LEN) return false;
    if (at < 0) {
        if (p->ui_order_count >= PREFS_ORDERS) return false;
        at = p->ui_order_count++;
    }
    snprintf(p->ui_order[at], PREFS_ORDER_LEN, "%s|%s", owner, list);
    return true;
}

bool prefs_dir(char* out, size_t cap) { return tl_config_dir(out, cap); }

bool prefs_default_path(char* out, size_t cap) {
    char dir[1024];
    if (!prefs_dir(dir, sizeof dir)) return false;
    snprintf(out, cap, "%s/userpref.ini", dir);
    return true;
}

int prefs_favorite_find(const Prefs* p, const char* space, char kind, const char* data) {
    for (int i = 0; i < p->favorite_count; i++) {
        const PrefsFavorite* f = &p->favorites[i];
        if (f->kind == kind && strcmp(f->space, space) == 0 && strcmp(f->data, data) == 0) return i;
    }
    return -1;
}

bool prefs_favorite_add(Prefs* p, const char* space, char kind, const char* data) {
    if (!space || !data || !space[0] || !data[0] || (kind != 'a' && kind != 'm' && kind != 'i')) return false;
    if (strchr(space, ' ') || strchr(data, '\n') || strlen(space) >= sizeof p->favorites[0].space ||
        strlen(data) >= sizeof p->favorites[0].data)
        return false;
    if (p->favorite_count >= PREFS_FAVORITES || prefs_favorite_find(p, space, kind, data) >= 0) return false;
    PrefsFavorite* f = &p->favorites[p->favorite_count++];
    snprintf(f->space, sizeof f->space, "%s", space);
    f->kind = kind;
    snprintf(f->data, sizeof f->data, "%s", data);
    return true;
}

bool prefs_favorite_remove(Prefs* p, int index) {
    if (index < 0 || index >= p->favorite_count) return false;
    memmove(&p->favorites[index], &p->favorites[index + 1], (size_t)(p->favorite_count - index - 1) * sizeof p->favorites[0]);
    p->favorite_count--;
    return true;
}

bool prefs_favorite_move(Prefs* p, int index, int delta) {
    if (index < 0 || index >= p->favorite_count || (delta != -1 && delta != 1)) return false;
    // The neighbor in the same space (the lists of other editors stay where they are).
    int j = index + delta;
    while (j >= 0 && j < p->favorite_count && strcmp(p->favorites[j].space, p->favorites[index].space) != 0) j += delta;
    if (j < 0 || j >= p->favorite_count) return false;
    PrefsFavorite t = p->favorites[index];
    p->favorites[index] = p->favorites[j];
    p->favorites[j] = t;
    return true;
}

static float clampf_(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static void sanitize(Prefs* p) {
    p->resolution_scale = clampf_(p->resolution_scale, 0.5f, 3.0f);
    p->touch_size = clampf_(p->touch_size, 1.0f, 2.0f);
    p->font_size = clampf_(p->font_size, 0.7f, 1.6f);
    p->touchbar_size = clampf_(p->touchbar_size, 0.6f, 2.0f);
    if (p->touchbar_side < 0 || p->touchbar_side > 2) p->touchbar_side = 0;
    if (p->touch_two_fingers < 0 || p->touch_two_fingers > 1) p->touch_two_fingers = 0;
    if (p->theme < 0 || p->theme >= THEME_COUNT) p->theme = THEME_BLENDER_DARK;
    if (p->nav_style < 0 || p->nav_style >= NAV_STYLE_COUNT) p->nav_style = NAV_STYLE_BLENDER;
    if (p->profile_terms < 0 || p->profile_terms > 3) p->profile_terms = 0;
    if (p->theme_over.light < -1 || p->theme_over.light > 1) p->theme_over.light = -1;
    if (p->language < 0 || p->language >= LANG_COUNT) p->language = LANG_PT_BR;
    p->orbit_sensitivity = clampf_(p->orbit_sensitivity, 0.1f, 5.0f);
    p->zoom_sensitivity = clampf_(p->zoom_sensitivity, 0.1f, 5.0f);
    p->gizmo_size = clampf_(p->gizmo_size, 10.0f, 200.0f);
    if (p->outline_width < 1) p->outline_width = 1;
    if (p->outline_width > 5) p->outline_width = 5;
    if (p->fps_limit < 1) p->fps_limit = 1;
    if (p->fps_limit > 5000) p->fps_limit = 5000;
    if (p->skin_influences != 0 && p->skin_influences != 8) p->skin_influences = 4;
    if (p->pixel_size != 1 && p->pixel_size != 2 && p->pixel_size != 4 && p->pixel_size != 8) p->pixel_size = 0;
    if (p->viewport_aa != 1 && p->viewport_aa != 2 && p->viewport_aa != 8) p->viewport_aa = 4;
    if (p->editor_menu_style < 0 || p->editor_menu_style > 2) p->editor_menu_style = 0;
    if (p->autosave_minutes < 1) p->autosave_minutes = 1;
    if (p->autosave_minutes > 60) p->autosave_minutes = 60;
    if (p->undo_steps < 1) p->undo_steps = 1;
    if (p->undo_steps > 256) p->undo_steps = 256;
    if (p->undo_memory_mb < -1) p->undo_memory_mb = -1;
    if (p->sim_cache_mb < 64) p->sim_cache_mb = 64;
    if (p->tab_count < 0 || p->tab_count > PREFS_TABS) p->tab_count = 0;
    if (p->tab_active < 0 || p->tab_active >= (p->tab_count ? p->tab_count : 1)) p->tab_active = 0;
}

static char* trim(char* s) {
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = '\0';
    return s;
}

static bool parse_bool(const char* v) { return strcmp(v, "1") == 0 || strcmp(v, "true") == 0; }

int prefs_peek_int(const char* path, const char* key, int def) {
    FILE* f = path && path[0] ? tl_fopen(path, "rb") : NULL;
    if (!f) return def;
    char line[2048];
    int value = def;
    while (fgets(line, sizeof line, f)) {
        char* s = trim(line);
        char* eq = strchr(s, '=');
        if (!eq || *s == '#' || *s == ';' || *s == '[') continue;
        *eq = '\0';
        if (strcmp(trim(s), key) == 0) {
            value = atoi(trim(eq + 1));
            break;
        }
    }
    fclose(f);
    return value;
}

bool prefs_load(Prefs* p, const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    char line[2048]; // tab lines run up to ~PREFS_TAB_LEN characters
    // Pixel Size: files before its revision 1 (render wave, 2026-11-13) come back to Automatic once. Its "8x" stood under
    // "8x MSAA" and read as quality: a viewport at 1/8 of the resolution, blurred, while DLSS (which ignores it) was sharp.
    int pixel_size = -1, pixel_size_rev = 0;
    // Undo memory: files before its revision 1 (28/11/2026) wrote the old default 0 (no limit) for everyone; it becomes
    // Automatic once. A size chosen (> 0) stays; from revision 1 on, 0 is a choice (no limit) and stays too.
    int undo_memory = -2, undo_memory_rev = 0;
    // Tabs: files before revision WORKSPACE_TABS_REV get the built-in tabs added since (workspace_tabs_migrate)
    int tabs_rev = 0;
    bool saw_tabs = false;
    while (fgets(line, sizeof line, f)) {
        char* s = trim(line);
        if (!*s || *s == '#' || *s == ';' || *s == '[') continue;
        char* eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char* k = trim(s);
        char* v = trim(eq + 1);
        if (strcmp(k, "resolution_scale") == 0) p->resolution_scale = (float)atof(v);
        else if (strcmp(k, "touch_size") == 0) p->touch_size = (float)atof(v);
        else if (strcmp(k, "font_size") == 0) p->font_size = (float)atof(v);
        else if (strcmp(k, "touchbar") == 0) p->touchbar = atoi(v) != 0;
        else if (strcmp(k, "touchbar_size") == 0) p->touchbar_size = (float)atof(v);
        else if (strcmp(k, "touchbar_side") == 0) p->touchbar_side = atoi(v);
        else if (strcmp(k, "touch_two_fingers") == 0) p->touch_two_fingers = atoi(v);
        else if (strcmp(k, "theme") == 0) p->theme = atoi(v);
        else if (strcmp(k, "theme_preset") == 0 && theme_preset_from_code(v) >= 0) p->theme = theme_preset_from_code(v);
        else if (strcmp(k, "theme_name") == 0) snprintf(p->theme_name, sizeof p->theme_name, "%s", v);
        else if (strcmp(k, "theme.light") == 0) p->theme_over.light = parse_bool(v);
        else if (strncmp(k, "theme.", 6) == 0) { // theme.<color> = #rrggbbaa: an edit on top of the preset
            int f = theme_field_find(k + 6);
            uint32_t c;
            if (f >= 0 && f < THEME_MAX_FIELDS && theme_parse_hex(v, &c)) {
                p->theme_over.color[f] = c;
                p->theme_over.set[f] = 1;
            }
        }
        else if (strcmp(k, "nav_style") == 0) p->nav_style = atoi(v);
        else if (strcmp(k, "profile_terms") == 0) p->profile_terms = atoi(v);
        else if (strcmp(k, "theme_metrics") == 0) p->theme_metrics = parse_bool(v);
        else if (strcmp(k, "profile_strips") == 0) p->profile_strips = parse_bool(v);
        else if (strcmp(k, "profile_menus") == 0) p->profile_menus = parse_bool(v);
        else if (strcmp(k, "profile_icons") == 0) p->profile_icons = parse_bool(v);
        else if (strcmp(k, "echo_all_commands") == 0) p->echo_all_commands = parse_bool(v);
        else if (strcmp(k, "test_log") == 0) p->test_log = parse_bool(v);
        else if (strcmp(k, "menu_set") == 0) snprintf(p->menu_set, sizeof p->menu_set, "%s", v);
        else if (strcmp(k, "shelf_tab") == 0) snprintf(p->shelf_tab, sizeof p->shelf_tab, "%s", v);
        else if (strcmp(k, "ui_preset") == 0) p->ui_preset = atoi(v);
        else if (strcmp(k, "keymap_preset") == 0) p->keymap_preset = atoi(v);
        else if (strcmp(k, "editor_menu_style") == 0) p->editor_menu_style = atoi(v);
        else if (strcmp(k, "editor_menu_custom") == 0) snprintf(p->editor_menu_custom, sizeof p->editor_menu_custom, "%s", v);
        else if (strcmp(k, "hide") == 0) prefs_ui_set_hidden(p, v, true);
        else if (strcmp(k, "order") == 0) { // order = <owner>|<list>
            char* bar = strchr(v, '|');
            if (bar) {
                *bar = 0;
                prefs_ui_set_order(p, v, bar + 1);
            }
        }
        else if (strcmp(k, "language") == 0) p->language = i18n_language_from_code(v);
        else if (strcmp(k, "tooltips") == 0) p->tooltips = parse_bool(v);
        else if (strcmp(k, "tooltip_shortcuts") == 0) p->tooltip_shortcuts = parse_bool(v);
        else if (strcmp(k, "emulate_numpad") == 0) p->emulate_numpad = parse_bool(v);
        else if (strcmp(k, "emulate_3button") == 0) p->emulate_3button = parse_bool(v);
        else if (strcmp(k, "orbit_sensitivity") == 0) p->orbit_sensitivity = (float)atof(v);
        else if (strcmp(k, "zoom_sensitivity") == 0) p->zoom_sensitivity = (float)atof(v);
        else if (strcmp(k, "invert_zoom") == 0) p->invert_zoom = parse_bool(v);
        else if (strcmp(k, "orbit_selection") == 0) p->orbit_selection = parse_bool(v);
        else if (strcmp(k, "zoom_to_mouse") == 0) p->zoom_to_mouse = parse_bool(v);
        else if (strcmp(k, "continuous_grab") == 0) p->continuous_grab = parse_bool(v);
        else if (strcmp(k, "show_grid") == 0) p->show_grid = parse_bool(v);
        else if (strcmp(k, "show_fps") == 0) p->show_fps = parse_bool(v);
        else if (strcmp(k, "gizmo_size") == 0) p->gizmo_size = (float)atof(v);
        else if (strcmp(k, "outline_width") == 0) p->outline_width = atoi(v);
        else if (strcmp(k, "vsync") == 0) p->vsync = parse_bool(v);
        else if (strcmp(k, "fps_limit_on") == 0) p->fps_limit_on = parse_bool(v);
        else if (strcmp(k, "fps_limit") == 0) p->fps_limit = atoi(v);
        else if (strcmp(k, "gpu_skinning") == 0) p->gpu_skinning = parse_bool(v);
        else if (strcmp(k, "skin_influences") == 0) p->skin_influences = atoi(v);
        else if (strcmp(k, "pixel_size") == 0) pixel_size = atoi(v);
        else if (strcmp(k, "pixel_size_rev") == 0) pixel_size_rev = atoi(v);
        else if (strcmp(k, "viewport_aa") == 0) p->viewport_aa = atoi(v);
        else if (strcmp(k, "autosave") == 0) p->autosave = parse_bool(v);
        else if (strcmp(k, "autosave_minutes") == 0) p->autosave_minutes = atoi(v);
        else if (strcmp(k, "undo_steps") == 0) p->undo_steps = atoi(v);
        else if (strcmp(k, "undo_memory_mb") == 0) undo_memory = atoi(v);
        else if (strcmp(k, "undo_memory_rev") == 0) undo_memory_rev = atoi(v);
        else if (strcmp(k, "sim_cache_mb") == 0) p->sim_cache_mb = atoi(v);
        else if (strcmp(k, "pose_tools") == 0) p->pose_tools = parse_bool(v);
        else if (strcmp(k, "cached_playback") == 0) p->cached_playback = parse_bool(v);
        else if (strcmp(k, "autosave_prefs") == 0) p->autosave_prefs = parse_bool(v);
        else if (strcmp(k, "mcp_enabled") == 0) p->mcp_enabled = parse_bool(v);
        else if (strcmp(k, "mcp_port") == 0) p->mcp_port = atoi(v) > 0 && atoi(v) < 65536 ? atoi(v) : 47823;
        else if (strcmp(k, "mcp_token") == 0) snprintf(p->mcp_token, sizeof p->mcp_token, "%s", v);
        else if (strcmp(k, "mcp_access") == 0) p->mcp_access = atoi(v) == 1 ? 1 : 0;
        else if (strcmp(k, "mcp_python") == 0) p->mcp_python = parse_bool(v);
        else if (strcmp(k, "mcp_lan") == 0) p->mcp_lan = parse_bool(v);
        else if (strcmp(k, "mcp_log_file") == 0) p->mcp_log_file = parse_bool(v);
        else if (strcmp(k, "flowhmr_dir") == 0) snprintf(p->flowhmr_dir, sizeof p->flowhmr_dir, "%s", v);
        else if (strcmp(k, "mocap_source_dir") == 0) snprintf(p->mocap_source_dir, sizeof p->mocap_source_dir, "%s", v);
        else if (strcmp(k, "mocap_home_dir") == 0) snprintf(p->mocap_home_dir, sizeof p->mocap_home_dir, "%s", v);
        else if (strcmp(k, "tab") == 0 && p->tab_count < PREFS_TABS && strlen(v) < PREFS_TAB_LEN) {
            snprintf(p->tabs[p->tab_count++], PREFS_TAB_LEN, "%s", v);
            saw_tabs = true;
        } else if (strcmp(k, "active_tab") == 0) {
            p->tab_active = atoi(v);
            saw_tabs = true;
        } else if (strcmp(k, "tabs_rev") == 0) tabs_rev = atoi(v);
        else if (strcmp(k, "recent_nodes") == 0) snprintf(p->node_recent, sizeof p->node_recent, "%s", v);
        else if (strcmp(k, "user_library") == 0) snprintf(p->asset_user_library, sizeof p->asset_user_library, "%s", v);
        else if (strcmp(k, "project_library") == 0) p->asset_project_library = parse_bool(v);
        else if (strcmp(k, "library") == 0 && p->asset_lib_count < PREFS_ASSET_LIBS) { // library = <on>|<name>|<path>
            char* a = strchr(v, '|');
            char* b = a ? strchr(a + 1, '|') : NULL;
            if (b) {
                *a = *b = '\0';
                struct PrefsAssetLib* l = &p->asset_libs[p->asset_lib_count++];
                l->enabled = parse_bool(v);
                snprintf(l->name, sizeof l->name, "%s", a + 1);
                snprintf(l->path, sizeof l->path, "%s", b + 1);
            }
        }
        else if (strcmp(k, "favorite") == 0) { // favorite = <space> <kind> <data>
            char* sp = strchr(v, ' ');
            if (sp && sp[1] && sp[2] == ' ') {
                *sp = '\0';
                prefs_favorite_add(p, v, sp[1], trim(sp + 3));
            }
        } else if (strncmp(k, "workspace", 9) == 0 && k[9] >= '0' && k[9] < '0' + PREFS_LAYOUTS && !k[10])
            snprintf(p->layout[k[9] - '0'], sizeof p->layout[0], "%s", v);
        else if (strncmp(k, "key.", 4) == 0) {
            // key.ACTION = chord[, chord]; listed actions replace both slots
            for (int a = 0; a < KM_ACTION_COUNT; a++) {
                if (strcmp(k + 4, keymap_action_id((KmAction)a)) != 0) continue;
                KmChord parsed[KM_SLOTS];
                memset(parsed, 0, sizeof parsed);
                bool ok = true;
                char* rest = v;
                for (int slot = 0; slot < KM_SLOTS; slot++) {
                    char* comma = strchr(rest, ',');
                    if (comma) *comma = '\0';
                    if (!keymap_parse_chord(rest, &parsed[slot])) ok = false;
                    if (!comma) break;
                    rest = comma + 1;
                }
                if (ok) memcpy(p->keymap.chord[a], parsed, sizeof parsed);
                break;
            }
        }
    }
    fclose(f);
    if (pixel_size >= 0) p->pixel_size = pixel_size_rev >= 1 ? pixel_size : 0;
    if (undo_memory > -2) p->undo_memory_mb = undo_memory == 0 && undo_memory_rev < 1 ? -1 : undo_memory;
    if (saw_tabs && tabs_rev < WORKSPACE_TABS_REV)
        workspace_tabs_migrate(&p->tabs[0][0], PREFS_TAB_LEN, &p->tab_count, PREFS_TABS, &p->tab_active, tabs_rev);
    // RG3: the old FlowHMR folder of the Mocap tab, when it is an RGB MoCap installation, is the engine's source
    if (!p->mocap_source_dir[0] && p->flowhmr_dir[0] && mocap_engine_is_install(p->flowhmr_dir)) {
        snprintf(p->mocap_source_dir, sizeof p->mocap_source_dir, "%s", p->flowhmr_dir);
        size_t l = strlen(p->mocap_source_dir); // without the separator at the end ("<drive>:\Mocap\toyxyz_RGBMocap\")
        while (l > 3 && (p->mocap_source_dir[l - 1] == '\\' || p->mocap_source_dir[l - 1] == '/')) p->mocap_source_dir[--l] = 0;
    }
    sanitize(p);
    return true;
}

// The interface part: theme, keymap, navigation, tabs and the customization (also a user interface preset's file).
static void write_interface(FILE* f, const Prefs* p) {
    fprintf(f, "\n[theme]\ntheme = %d\ntheme_preset = %s\ntheme_name = %s\n", p->theme, theme_preset_code(p->theme), p->theme_name);
    if (p->theme_over.light >= 0) fprintf(f, "theme.light = %d\n", p->theme_over.light);
    for (int i = 0; i < theme_field_count() && i < THEME_MAX_FIELDS; i++)
        if (p->theme_over.set[i]) {
            char h[16];
            theme_format_hex(p->theme_over.color[i], h, sizeof h);
            fprintf(f, "theme.%s = %s\n", theme_field(i)->id, h);
        }
    fprintf(f, "ui_preset = %d\nkeymap_preset = %d\nnav_style = %d\n", p->ui_preset, p->keymap_preset, p->nav_style);
    fprintf(f, "\n[workspaces]\ntabs_rev = %d\nactive_tab = %d\n", WORKSPACE_TABS_REV, p->tab_active);
    for (int t = 0; t < p->tab_count; t++) fprintf(f, "tab = %s\n", p->tabs[t]);
    if (!p->tab_count) // no tabs yet: the layouts of the old format stay
        for (int w = 0; w < PREFS_LAYOUTS; w++)
            if (p->layout[w][0]) fprintf(f, "workspace%d = %s\n", w, p->layout[w]);
    fprintf(f, "\n[customize]\n");
    fprintf(f, "editor_menu_style = %d\n", p->editor_menu_style);
    if (p->editor_menu_custom[0]) fprintf(f, "editor_menu_custom = %s\n", p->editor_menu_custom);
    for (int i = 0; i < p->ui_hidden_count; i++) fprintf(f, "hide = %s\n", p->ui_hidden[i]);
    for (int i = 0; i < p->ui_order_count; i++) fprintf(f, "order = %s\n", p->ui_order[i]);
    fprintf(f, "\n[keymap]\n");
    for (int a = 0; a < KM_ACTION_COUNT; a++) {
        char c0[64], c1[64];
        keymap_format_chord(p->keymap.chord[a][0], c0, sizeof c0);
        keymap_format_chord(p->keymap.chord[a][1], c1, sizeof c1);
        if (p->keymap.chord[a][1].key) fprintf(f, "key.%s = %s, %s\n", keymap_action_id((KmAction)a), c0, c1);
        else fprintf(f, "key.%s = %s\n", keymap_action_id((KmAction)a), c0);
    }
}

static bool save_file(const Prefs* p, const char* path, bool interface_only) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) return false;
    if (interface_only) {
        fprintf(f, "# Predefinição de interface do Tlender: tema, atalhos, navegação, abas e personalização\n");
        write_interface(f, p);
    } else {
        fprintf(f, "# Preferências do Tlender (gerado automaticamente)\n[interface]\n");
        fprintf(f, "language = %s\n", i18n_language_code(p->language));
        fprintf(f, "resolution_scale = %.3f\ntooltips = %d\ntooltip_shortcuts = %d\n", p->resolution_scale,
                p->tooltips, p->tooltip_shortcuts);
        fprintf(f, "touch_size = %.3f\nfont_size = %.3f\ntouchbar = %d\ntouchbar_size = %.3f\ntouchbar_side = %d\n",
                p->touch_size, p->font_size, p->touchbar, p->touchbar_size, p->touchbar_side);
        fprintf(f, "touch_two_fingers = %d\nprofile_terms = %d\ntheme_metrics = %d\nprofile_strips = %d\n", p->touch_two_fingers, p->profile_terms, p->theme_metrics, p->profile_strips);
        fprintf(f, "profile_menus = %d\necho_all_commands = %d\ntest_log = %d\n", p->profile_menus, p->echo_all_commands, p->test_log);
        fprintf(f, "profile_icons = %d\n", p->profile_icons);
        if (p->menu_set[0]) fprintf(f, "menu_set = %s\n", p->menu_set);
        if (p->shelf_tab[0]) fprintf(f, "shelf_tab = %s\n", p->shelf_tab);
        fprintf(f, "\n[input]\nemulate_numpad = %d\nemulate_3button = %d\norbit_sensitivity = %.3f\nzoom_sensitivity = %.3f\n",
                p->emulate_numpad, p->emulate_3button, p->orbit_sensitivity, p->zoom_sensitivity);
        fprintf(f, "invert_zoom = %d\norbit_selection = %d\nzoom_to_mouse = %d\n", p->invert_zoom, p->orbit_selection,
                p->zoom_to_mouse);
        fprintf(f, "continuous_grab = %d\n", p->continuous_grab);
        fprintf(f, "\n[viewport]\nshow_grid = %d\nshow_fps = %d\ngizmo_size = %.0f\n", p->show_grid, p->show_fps, p->gizmo_size);
        fprintf(f, "outline_width = %d\n", p->outline_width);
        fprintf(f, "vsync = %d\nfps_limit_on = %d\nfps_limit = %d\n", p->vsync, p->fps_limit_on, p->fps_limit);
        fprintf(f, "gpu_skinning = %d\nskin_influences = %d\n", p->gpu_skinning, p->skin_influences);
        fprintf(f, "pixel_size = %d\npixel_size_rev = 1\nviewport_aa = %d\n", p->pixel_size, p->viewport_aa);
        fprintf(f, "\n[save_load]\nautosave = %d\nautosave_minutes = %d\n", p->autosave, p->autosave_minutes);
        fprintf(f, "undo_steps = %d\nundo_memory_mb = %d\nundo_memory_rev = 1\nautosave_prefs = %d\n", p->undo_steps,
                p->undo_memory_mb, p->autosave_prefs);
        fprintf(f, "sim_cache_mb = %d\n", p->sim_cache_mb);
        // only what is not the default: the file of who never touched these stays as it was
        if (p->pose_tools || !p->cached_playback) fprintf(f, "\n[animation]\n");
        if (p->pose_tools) fprintf(f, "pose_tools = 1\n");
        if (!p->cached_playback) fprintf(f, "cached_playback = 0\n");
        // Preferences > AI: optional lines, only once the user touched them (an old file stays as it was)
        if (p->mcp_enabled || p->mcp_token[0] || p->mcp_port != 47823 || p->mcp_access || p->mcp_python || p->mcp_lan || p->mcp_log_file ||
            p->flowhmr_dir[0] || p->mocap_source_dir[0] || p->mocap_home_dir[0]) {
            fprintf(f, "\n[ai]\nmcp_enabled = %d\nmcp_port = %d\nmcp_token = %s\nmcp_access = %d\nmcp_python = %d\nmcp_lan = %d\nmcp_log_file = %d\n",
                    p->mcp_enabled, p->mcp_port, p->mcp_token, p->mcp_access, p->mcp_python, p->mcp_lan, p->mcp_log_file);
            if (p->flowhmr_dir[0]) fprintf(f, "flowhmr_dir = %s\n", p->flowhmr_dir);
            if (p->mocap_source_dir[0]) fprintf(f, "mocap_source_dir = %s\n", p->mocap_source_dir);
            if (p->mocap_home_dir[0]) fprintf(f, "mocap_home_dir = %s\n", p->mocap_home_dir);
        }
        fprintf(f, "\n[node_editor]\nrecent_nodes = %s\n", p->node_recent);
        fprintf(f, "\n[assets]\nuser_library = %s\nproject_library = %d\n", p->asset_user_library, p->asset_project_library);
        for (int i = 0; i < p->asset_lib_count; i++)
            fprintf(f, "library = %d|%s|%s\n", p->asset_libs[i].enabled, p->asset_libs[i].name, p->asset_libs[i].path);
        fprintf(f, "\n[favorites]\n");
        for (int i = 0; i < p->favorite_count; i++)
            fprintf(f, "favorite = %s %c %s\n", p->favorites[i].space, p->favorites[i].kind, p->favorites[i].data);
        write_interface(f, p);
    }
    bool ok = fflush(f) == 0;
    ok = (fclose(f) == 0) && ok;
    if (!ok) {
        tl_remove_file(tmp);
        return false;
    }
    return tl_replace_file(tmp, path);
}

bool prefs_save(const Prefs* p, const char* path) { return save_file(p, path, false); }
bool prefs_save_interface(const Prefs* p, const char* path) { return save_file(p, path, true); }

bool prefs_startup_path(char* out, size_t cap) {
    char dir[1024];
    if (!prefs_dir(dir, sizeof dir)) return false;
    snprintf(out, cap, "%s/startup.ini", dir);
    return true;
}

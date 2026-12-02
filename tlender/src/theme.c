// Interface themes (theme.h): the presets, the table of editable colors, overrides and Blender's theme XML.
// The industry presets follow the look of each program's default dark interface (backgrounds, fields, text, the
// selection accent, the viewport's background and selection colors); the values are our own approximations of those
// palettes, not files or code of the programs.
#include "theme.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

static uint32_t hex(uint32_t rgb) { return THEME_RGBA((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, 255); }
static uint32_t hexa(uint32_t rgb, int a) { return THEME_RGBA((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, a); }

// Mixes two colors (alpha too): t 0 = a, 1 = b.
static uint32_t mix(uint32_t a, uint32_t b, float t) {
    uint32_t out = 0;
    for (int k = 0; k < 4; k++) {
        float ca = (float)((a >> (k * 8)) & 255), cb = (float)((b >> (k * 8)) & 255);
        int r = (int)(ca + (cb - ca) * t + 0.5f);
        out |= (uint32_t)(r < 0 ? 0 : r > 255 ? 255 : r) << (k * 8);
    }
    return out;
}
static uint32_t with_alpha(uint32_t c, int a) { return (c & 0x00FFFFFFu) | ((uint32_t)a << 24); }

// --- Presets ---------------------------------------------------------------------------------------------------

typedef struct PresetInfo {
    const char* code;
    const char* name; // msgid
} PresetInfo;

static const PresetInfo PRESETS[THEME_COUNT] = {
    { "BLENDER_DARK", N_("Blender Escuro") },     { "BLENDER_LIGHT", N_("Blender Claro") },
    { "DEEP_DARK", N_("Escuro profundo") },       { "BLENDER_27X", N_("Blender 2.7x") },
    { "MINIMAL_DARK", N_("Escuro mínimo") },      { "PRINT_FRIENDLY", N_("Branco (para impressão)") },
    { "HIGH_CONTRAST", N_("Alto contraste") },    { "MAYA", "Maya" },
    { "UNREAL", "Unreal Engine" },                { "HOUDINI", "Houdini" },
    { "CINEMA4D", "Cinema 4D" },                  { "SFM", "Source Filmmaker" },
    { "MODO", "Modo" },                           { "XSI", "Softimage XSI" },
};

const char* theme_preset_name(int preset) { return preset >= 0 && preset < THEME_COUNT ? PRESETS[preset].name : "?"; }
const char* theme_preset_code(int preset) { return preset >= 0 && preset < THEME_COUNT ? PRESETS[preset].code : "?"; }

int theme_preset_from_code(const char* code) {
    for (int i = 0; code && i < THEME_COUNT; i++)
        if (strcmp(PRESETS[i].code, code) == 0) return i;
    return -1;
}

// The shared accents of every preset (Blender's keyframe yellow, data-type icon colors, viewport selection).
static void accents(Theme* t) {
    t->sel = hex(0x4772b3);
    t->playhead = hex(0x4772b3);
    t->key_sel = hex(0xffbe33);
    t->icon_object = hex(0xeda162);
    t->icon_data = hex(0x00d4a3);
    t->icon_collection = hex(0xe6e6e6);
    t->icon_world = hex(0xe36d6d);
    t->icon_modifier = hex(0x84b8ff);
    t->icon_render = hex(0xd9d9d9);
    t->corner = hexa(0x4772b3, 200);
    // the renderer's colors before themes existed (Blender's object/edit selection, Pose Mode blues)
    t->vp_obj_selected = THEME_RGBA(242, 117, 15, 255);
    t->vp_obj_active = THEME_RGBA(255, 171, 64, 255);
    t->vp_edit_selected = THEME_RGBA(255, 161, 0, 255);
    t->vp_edit_wire = THEME_RGBA(0, 0, 0, 255);
    t->vp_edit_face = THEME_RGBA(255, 161, 0, 56);
    t->vp_bone_pose = THEME_RGBA(79, 199, 255, 255);
    t->vp_bone_active = THEME_RGBA(140, 255, 255, 255);
}

// A palette's key colors; everything else follows from them (palette()).
typedef struct Palette {
    uint32_t screen, topbar, header, region, panel, tabs; // backgrounds, from the gaps to the panels
    uint32_t widget, widget_dark, text, text_dim, sel;
    uint32_t viewport, node_bg, menu;
    bool light;
} Palette;

static void palette(Theme* t, const Palette* p) {
    t->light = p->light;
    t->screen_bg = p->screen;
    t->topbar_bg = t->statusbar_bg = p->topbar;
    t->header_bg = p->header;
    t->region_bg = p->region;
    t->panel_bg = t->panel_header = p->panel;
    t->panel_header_hover = mix(p->panel, p->light ? hex(0xffffff) : p->text, p->light ? 0.25f : 0.06f);
    t->subpanel_bg = hexa(0x000000, p->light ? 18 : 31);
    t->tabs_bg = p->tabs;
    t->tab_active = p->region;
    t->tab_hover = mix(p->tabs, p->region, 0.5f);
    t->text = p->text;
    t->text_dim = p->text_dim;
    t->text_on_sel = hex(0xffffff);
    t->sel = p->sel;
    t->sel_soft = with_alpha(p->sel, p->light ? 120 : 110);
    t->widget = p->widget;
    t->widget_hover = mix(p->widget, p->light ? hex(0xffffff) : p->text, p->light ? 0.45f : 0.12f);
    t->widget_dark = p->widget_dark;
    t->widget_pressed = p->light ? mix(p->sel, hex(0xffffff), 0.1f) : mix(p->widget_dark, hex(0x000000), 0.0f);
    t->row_alt = p->light ? hexa(0x000000, 10) : hexa(0xffffff, 6);
    t->row_sel = mix(p->region, p->sel, p->light ? 0.55f : 0.45f);
    t->row_active = mix(p->region, p->sel, p->light ? 0.75f : 0.7f);
    t->icon = mix(p->text, p->light ? hex(0x000000) : hex(0xffffff), 0.1f);
    t->playhead = p->sel;
    t->corner = with_alpha(p->sel, 200);
    if (p->light) {
        t->icon_collection = mix(p->text, hex(0x000000), 0.2f);
        t->icon_render = mix(p->text, hex(0x000000), 0.1f);
    }
    t->timeline_bg = p->region;
    t->timeline_out = hexa(0x000000, p->light ? 40 : 70);
    t->timeline_ticks = mix(p->region, p->light ? hex(0x000000) : p->text, p->light ? 0.14f : 0.07f);
    t->key = mix(p->text, p->region, 0.1f);
    t->viewport_text = p->light ? hex(0x101010) : p->text;
    t->node_bg = p->node_bg;
    t->node_grid = mix(p->node_bg, p->light ? hex(0x000000) : p->text, 0.06f);
    t->node_body = with_alpha(p->light ? mix(p->region, hex(0xffffff), 0.2f) : p->region, 245);
    t->node_text = p->text;
    t->node_border = mix(p->node_bg, hex(0x000000), p->light ? 0.45f : 0.4f);
    t->node_shadow = hexa(0x000000, p->light ? 45 : 90);
    t->node_drag_link = p->light ? hex(0x202020) : hex(0xe6e6e6);
    t->menu_bg = p->menu;
    t->viewport = p->viewport;
}

void theme_finish(Theme* t) {
    t->viewport_bg[0] = (float)(t->viewport & 255) / 255.0f;
    t->viewport_bg[1] = (float)((t->viewport >> 8) & 255) / 255.0f;
    t->viewport_bg[2] = (float)((t->viewport >> 16) & 255) / 255.0f;
}

void theme_fill(int preset, Theme* t) {
    memset(t, 0, sizeof *t);
    accents(t);
    switch (preset) {
    case THEME_BLENDER_LIGHT:
        t->light = true;
        t->screen_bg = hex(0x6b6b6b);
        t->topbar_bg = hex(0x9f9f9f);
        t->statusbar_bg = hex(0x9f9f9f);
        t->header_bg = hex(0xb4b4b4);
        t->region_bg = hex(0xc4c4c4);
        t->panel_bg = hex(0xd3d3d3);
        t->panel_header = hex(0xd3d3d3);
        t->panel_header_hover = hex(0xdcdcdc);
        t->subpanel_bg = hexa(0x000000, 18);
        t->tabs_bg = hex(0x9c9c9c);
        t->tab_active = hex(0xc4c4c4);
        t->tab_hover = hex(0xb0b0b0);
        t->text = hex(0x141414);
        t->text_dim = hex(0x4d4d4d);
        t->text_on_sel = hex(0xffffff);
        t->sel_soft = hexa(0x4772b3, 120);
        t->widget = hex(0xeaeaea);
        t->widget_hover = hex(0xf6f6f6);
        t->widget_dark = hex(0xfafafa);
        t->widget_pressed = hex(0x5680c2);
        t->row_alt = hexa(0x000000, 10);
        t->row_sel = hex(0x8fa8d6);
        t->row_active = hex(0x7d9be0);
        t->icon = hex(0x202020);
        t->icon_collection = hex(0x202020);
        t->icon_render = hex(0x303030);
        t->timeline_bg = hex(0xc4c4c4);
        t->timeline_out = hexa(0x000000, 40);
        t->timeline_ticks = hex(0xa8a8a8);
        t->key = hex(0x303030);
        t->viewport_text = hex(0x101010);
        t->node_bg = hex(0x9e9e9e);
        t->node_grid = hex(0x939393);
        t->node_body = hexa(0xcfcfcf, 245);
        t->node_text = hex(0x141414);
        t->node_border = hex(0x5a5a5a);
        t->node_shadow = hexa(0x000000, 45);
        t->node_drag_link = hex(0x202020);
        t->menu_bg = hexa(0xe8e8e8, 250);
        t->viewport = hex(0x999999);
        break;
    case THEME_DEEP_DARK:
        t->screen_bg = hex(0x050505);
        t->topbar_bg = hex(0x101010);
        t->statusbar_bg = hex(0x101010);
        t->header_bg = hex(0x1c1c1c);
        t->region_bg = hex(0x1c1c1c);
        t->panel_bg = hex(0x262626);
        t->panel_header = hex(0x262626);
        t->panel_header_hover = hex(0x2e2e2e);
        t->subpanel_bg = hexa(0x000000, 40);
        t->tabs_bg = hex(0x111111);
        t->tab_active = hex(0x1c1c1c);
        t->tab_hover = hex(0x181818);
        t->text = hex(0xd9d9d9);
        t->text_dim = hex(0x8a8a8a);
        t->text_on_sel = hex(0xffffff);
        t->sel_soft = hexa(0x4772b3, 110);
        t->widget = hex(0x3a3a3a);
        t->widget_hover = hex(0x464646);
        t->widget_dark = hex(0x141414);
        t->widget_pressed = hex(0x101010);
        t->row_alt = hexa(0xffffff, 5);
        t->row_sel = hex(0x2b4170);
        t->row_active = hex(0x3a5a99);
        t->icon = hex(0xd0d0d0);
        t->timeline_bg = hex(0x1c1c1c);
        t->timeline_out = hexa(0x000000, 90);
        t->timeline_ticks = hex(0x2c2c2c);
        t->key = hex(0xd0d0d0);
        t->viewport_text = hex(0xdcdcdc);
        t->node_bg = hex(0x101010);
        t->node_grid = hex(0x1a1a1a);
        t->node_body = hexa(0x262626, 245);
        t->node_text = hex(0xd9d9d9);
        t->node_border = hex(0x050505);
        t->node_shadow = hexa(0x000000, 110);
        t->node_drag_link = hex(0xe6e6e6);
        t->menu_bg = hexa(0x181818, 248);
        t->viewport = THEME_RGBA(33, 33, 33, 255);
        break;
    case THEME_BLENDER_27: { // the grey theme of Blender 2.5x–2.7x: dark text on mid greys, the blue selection
        Palette p = { hex(0x3c3c3c), hex(0x727272), hex(0x727272), hex(0x727272), hex(0x7a7a7a), hex(0x5e5e5e),
                      hex(0x999999), hex(0x8f8f8f), hex(0x000000), hex(0x333333), hex(0x5680c2),
                      hex(0x393939), hex(0x737373), hexa(0xb4b4b4, 250), true };
        palette(t, &p);
        t->widget_pressed = hex(0x5680c2);
        break;
    }
    case THEME_MINIMAL_DARK: { // flat, low-contrast darks with a soft blue
        Palette p = { hex(0x111111), hex(0x161616), hex(0x1b1b1b), hex(0x1f1f1f), hex(0x262626), hex(0x151515),
                      hex(0x2f2f2f), hex(0x141414), hex(0xc4c4c4), hex(0x7a7a7a), hex(0x4a6fa5),
                      hex(0x262626), hex(0x181818), hexa(0x141414, 250), false };
        palette(t, &p);
        break;
    }
    case THEME_PRINT: { // white and light greys, black text (Blender's Print Friendly / White)
        Palette p = { hex(0xb0b0b0), hex(0xe6e6e6), hex(0xf0f0f0), hex(0xffffff), hex(0xf5f5f5), hex(0xdadada),
                      hex(0xe6e6e6), hex(0xffffff), hex(0x000000), hex(0x555555), hex(0x6699cc),
                      hex(0xe8e8e8), hex(0xf2f2f2), hexa(0xffffff, 252), true };
        palette(t, &p);
        t->vp_edit_wire = hex(0x404040);
        break;
    }
    case THEME_HIGH_CONTRAST: { // black backgrounds, white text, a yellow selection with black text on it
        Palette p = { hex(0x5a5a5a), hex(0x000000), hex(0x000000), hex(0x000000), hex(0x0a0a0a), hex(0x000000),
                      hex(0x262626), hex(0x000000), hex(0xffffff), hex(0xd0d0d0), hex(0xffd400),
                      hex(0x101010), hex(0x050505), hexa(0x000000, 255), false };
        palette(t, &p);
        t->text_on_sel = hex(0x000000);
        t->row_sel = hex(0x665500);
        t->row_active = hex(0x997f00);
        t->widget_hover = hex(0x404040);
        t->vp_obj_selected = hex(0xffd400);
        t->vp_obj_active = hex(0xffffff);
        t->vp_edit_selected = hex(0xffff00);
        t->vp_edit_wire = hex(0xa0a0a0);
        t->vp_edit_face = hexa(0xffff00, 64);
        break;
    }
    case THEME_MAYA: { // Maya's Qt palette: #444 windows, #5d5d5d buttons, #2b2b2b fields, the #5285a6 highlight
        Palette p = { hex(0x2b2b2b), hex(0x444444), hex(0x444444), hex(0x444444), hex(0x4f4f4f), hex(0x373737),
                      hex(0x5d5d5d), hex(0x2b2b2b), hex(0xc8c8c8), hex(0x8a8a8a), hex(0x5285a6),
                      hex(0x57636f), hex(0x2b2b2b), hexa(0x444444, 252), false };
        palette(t, &p);
        t->widget_pressed = hex(0x1d1d1d);
        t->playhead = hex(0xc8413f); // the red current-time marker of the Time Slider
        t->key = hex(0xcc3333);      // keys are red ticks
        t->key_sel = hex(0xffdd33);
        t->vp_obj_selected = hex(0xffffff); // selected objects white, the lead object light green
        t->vp_obj_active = hex(0x43ffa3);
        t->vp_edit_selected = hex(0xff8c1a);
        t->vp_edit_wire = hex(0x3d2a5a); // the violet of unselected components
        t->vp_edit_face = hexa(0xff8c1a, 56);
        t->vp_bone_pose = hex(0x43ffa3);
        t->vp_bone_active = hex(0xffffff);
        break;
    }
    case THEME_UNREAL: { // Unreal Engine 5's Slate style: #242424 panels, #0f0f0f inputs, the #0070e0 primary blue
        Palette p = { hex(0x0f0f0f), hex(0x151515), hex(0x151515), hex(0x242424), hex(0x2f2f2f), hex(0x151515),
                      hex(0x383838), hex(0x0f0f0f), hex(0xc0c0c0), hex(0x808080), hex(0x0070e0),
                      hex(0x303030), hex(0x1a1a1a), hexa(0x1a1a1a, 252), false };
        palette(t, &p);
        t->widget_hover = hex(0x575757);
        t->widget_pressed = hex(0x1a1a1a);
        t->playhead = hex(0xf05a28);
        t->key_sel = hex(0xffb800);
        t->vp_obj_selected = hex(0xf28c00); // the orange selection outline
        t->vp_obj_active = hex(0xffbf33);
        t->vp_edit_selected = hex(0xffa000);
        t->vp_edit_face = hexa(0xffa000, 56);
        t->vp_bone_pose = hex(0x26bbff);
        t->vp_bone_active = hex(0x9fe7ff);
        break;
    }
    case THEME_HOUDINI: { // Houdini Dark: #3a3a3a panes, dark fields, yellow selected geometry, orange current frame
        Palette p = { hex(0x232323), hex(0x383838), hex(0x383838), hex(0x3a3a3a), hex(0x444444), hex(0x2c2c2c),
                      hex(0x505050), hex(0x262626), hex(0xcbcbcb), hex(0x8c8c8c), hex(0x4a77a8),
                      hex(0x333333), hex(0x2f2f2f), hexa(0x3a3a3a, 252), false };
        palette(t, &p);
        t->playhead = hex(0xf0a830);
        t->key_sel = hex(0xffd23f);
        t->vp_obj_selected = hex(0xffff00);
        t->vp_obj_active = hex(0xffcc00);
        t->vp_edit_selected = hex(0xffff00);
        t->vp_edit_wire = hex(0x0b0b0b);
        t->vp_edit_face = hexa(0xffff00, 48);
        t->vp_bone_pose = hex(0xffff66);
        t->vp_bone_active = hex(0xffffff);
        break;
    }
    case THEME_CINEMA4D: { // Cinema 4D 2024's dark interface: #333 managers, blue accent, orange selection
        Palette p = { hex(0x1a1a1a), hex(0x262626), hex(0x2f2f2f), hex(0x333333), hex(0x3a3a3a), hex(0x262626),
                      hex(0x4a4a4a), hex(0x232323), hex(0xcfcfcf), hex(0x8c8c8c), hex(0x3d7fe0),
                      hex(0x3c3c3c), hex(0x262626), hexa(0x2b2b2b, 252), false };
        palette(t, &p);
        t->playhead = hex(0x4cc7e6);
        t->key = hex(0xb5b5b5);
        t->key_sel = hex(0xffcc00);
        t->vp_obj_selected = hex(0xff8000);
        t->vp_obj_active = hex(0xffa94d);
        t->vp_edit_selected = hex(0xff8a00);
        t->vp_edit_wire = hex(0x4d6a8c);
        t->vp_edit_face = hexa(0xff8a00, 56);
        t->vp_bone_pose = hex(0xff8000);
        t->vp_bone_active = hex(0xffc080);
        break;
    }
    case THEME_SFM: { // Source Filmmaker: neutral greys, an orange selection and red playhead
        Palette p = { hex(0x1c1c1c), hex(0x2d2d2d), hex(0x383838), hex(0x2f2f2f), hex(0x3a3a3a), hex(0x242424),
                      hex(0x474747), hex(0x1f1f1f), hex(0xd4d4d4), hex(0x8e8e8e), hex(0xc26a1f),
                      hex(0x1e1e1e), hex(0x262626), hexa(0x2d2d2d, 252), false };
        palette(t, &p);
        t->playhead = hex(0xe03030);
        t->key_sel = hex(0xffb347);
        t->vp_obj_selected = hex(0xff8a00);
        t->vp_obj_active = hex(0xffc266);
        t->vp_bone_pose = hex(0x7fd4ff);
        break;
    }
    case THEME_MODO: { // Modo's dark grey with the blue-grey viewport
        Palette p = { hex(0x1e1e1e), hex(0x2b2b2b), hex(0x2b2b2b), hex(0x353535), hex(0x3d3d3d), hex(0x262626),
                      hex(0x474747), hex(0x252525), hex(0xc8c8c8), hex(0x8a8a8a), hex(0x4c7fc4),
                      hex(0x3c4146), hex(0x2a2a2a), hexa(0x2b2b2b, 252), false };
        palette(t, &p);
        t->vp_obj_selected = hex(0xff9a00);
        t->vp_obj_active = hex(0xffc04d);
        break;
    }
    case THEME_XSI: { // Softimage XSI: light grey panels with black text, the mid-grey viewport, white selection
        Palette p = { hex(0x5f5f5f), hex(0x9a9a9a), hex(0x9a9a9a), hex(0xa8a8a8), hex(0xb2b2b2), hex(0x8c8c8c),
                      hex(0xc4c4c4), hex(0xd8d8d8), hex(0x000000), hex(0x404040), hex(0x3c6ea8),
                      hex(0x7f7f7f), hex(0x8a8a8a), hexa(0xc8c8c8, 252), true };
        palette(t, &p);
        t->vp_obj_selected = hex(0xffffff);
        t->vp_obj_active = hex(0xffffff);
        t->vp_edit_selected = hex(0xff3333);
        t->vp_edit_face = hexa(0xff3333, 56);
        break;
    }
    default: // Blender Dark
        t->screen_bg = hex(0x161616);
        t->topbar_bg = hex(0x181818);
        t->statusbar_bg = hex(0x181818);
        t->header_bg = hex(0x303030);
        t->region_bg = hex(0x303030);
        t->panel_bg = hex(0x3d3d3d);
        t->panel_header = hex(0x3d3d3d);
        t->panel_header_hover = hex(0x454545);
        t->subpanel_bg = hexa(0x000000, 31);
        t->tabs_bg = hex(0x1d1d1d);
        t->tab_active = hex(0x303030);
        t->tab_hover = hex(0x282828);
        t->text = hex(0xe6e6e6);
        t->text_dim = hex(0x9a9a9a);
        t->text_on_sel = hex(0xffffff);
        t->sel_soft = hexa(0x4772b3, 110);
        t->widget = hex(0x545454);
        t->widget_hover = hex(0x656565);
        t->widget_dark = hex(0x1d1d1d);
        t->widget_pressed = hex(0x222222);
        t->row_alt = hexa(0xffffff, 6);
        t->row_sel = hex(0x334d80);
        t->row_active = hex(0x476699);
        t->icon = hex(0xe0e0e0);
        t->timeline_bg = hex(0x303030);
        t->timeline_out = hexa(0x000000, 70);
        t->timeline_ticks = hex(0x3d3d3d);
        t->key = hex(0xdcdcdc);
        t->viewport_text = hex(0xe6e6e6);
        t->node_bg = hex(0x1d1d1d);
        t->node_grid = hex(0x282828);
        t->node_body = hexa(0x303030, 245);
        t->node_text = hex(0xdcdcdc);
        t->node_border = hex(0x141414);
        t->node_shadow = hexa(0x000000, 90);
        t->node_drag_link = hex(0xe6e6e6);
        t->menu_bg = hexa(0x181818, 248);
        t->viewport = THEME_RGBA(57, 57, 57, 255); // #393939
        break;
    }
    theme_finish(t);
}

// --- The editable colors -----------------------------------------------------------------------------------------

#define F(field, label, group, xml) { #field, label, group, offsetof(Theme, field), xml }
static const ThemeField FIELDS[] = {
    F(screen_bg, N_("Fundo entre as áreas"), TG_INTERFACE, "user_interface/editor_border"),
    F(topbar_bg, N_("Barra superior"), TG_INTERFACE, "topbar/space/back"),
    F(statusbar_bg, N_("Barra de status"), TG_INTERFACE, "statusbar/space/back"),
    F(header_bg, N_("Cabeçalho dos editores"), TG_INTERFACE, "view_3d/space/header"),
    F(region_bg, N_("Fundo dos editores"), TG_INTERFACE, "properties/space/back"),
    F(menu_bg, N_("Menus e popups"), TG_INTERFACE, "user_interface/wcol_menu_back/inner"),
    F(text, N_("Texto"), TG_INTERFACE, "properties/space/text"),
    F(text_dim, N_("Texto secundário"), TG_INTERFACE, NULL),
    F(text_on_sel, N_("Texto sobre a seleção"), TG_INTERFACE, "user_interface/wcol_regular/text_sel"),
    F(sel, N_("Seleção / destaque"), TG_INTERFACE, "user_interface/wcol_regular/inner_sel"),
    F(sel_soft, N_("Destaque ao passar o mouse"), TG_INTERFACE, NULL),
    F(corner, N_("Fresta ao arrastar"), TG_INTERFACE, NULL),
    F(panel_bg, N_("Painel"), TG_PANELS, "user_interface/panel_back|properties/space/panelcolors/back"),
    F(panel_header, N_("Cabeçalho do painel"), TG_PANELS, "user_interface/panel_header|properties/space/panelcolors/header"),
    F(panel_header_hover, N_("Cabeçalho do painel (mouse)"), TG_PANELS, NULL),
    F(subpanel_bg, N_("Subpainel"), TG_PANELS, "user_interface/panel_sub_back|properties/space/panelcolors/sub_back"),
    F(tabs_bg, N_("Fundo das abas"), TG_PANELS, "regions/sidebars/tab_back|properties/space/tab_back"),
    F(tab_active, N_("Aba ativa"), TG_PANELS, "properties/space/tab_active"),
    F(tab_hover, N_("Aba (mouse)"), TG_PANELS, "properties/space/tab_inactive"),
    F(row_alt, N_("Linhas alternadas"), TG_PANELS, NULL),
    F(row_sel, N_("Linha selecionada"), TG_PANELS, "outliner/selected_highlight"),
    F(row_active, N_("Linha ativa"), TG_PANELS, "outliner/active|outliner/active_highlight"),
    F(widget, N_("Botão"), TG_WIDGETS, "user_interface/wcol_regular/inner"),
    F(widget_hover, N_("Botão (mouse)"), TG_WIDGETS, NULL),
    F(widget_dark, N_("Campo de texto e lista"), TG_WIDGETS, "user_interface/wcol_text/inner"),
    F(widget_pressed, N_("Campo numérico ao arrastar"), TG_WIDGETS, "user_interface/wcol_num/inner_sel"),
    F(icon, N_("Ícones"), TG_ICONS, NULL),
    F(icon_object, N_("Ícone: objeto"), TG_ICONS, "user_interface/icon_object"),
    F(icon_data, N_("Ícone: dados do objeto"), TG_ICONS, "user_interface/icon_object_data"),
    F(icon_collection, N_("Ícone: coleção"), TG_ICONS, "user_interface/icon_collection"),
    F(icon_world, N_("Ícone: mundo e material"), TG_ICONS, "user_interface/icon_shading"),
    F(icon_modifier, N_("Ícone: modificador"), TG_ICONS, "user_interface/icon_modifier"),
    F(icon_render, N_("Ícone: render e cena"), TG_ICONS, "user_interface/icon_scene"),
    F(timeline_bg, N_("Fundo da linha do tempo"), TG_ANIMATION, "dopesheet_editor/space/back"),
    F(timeline_out, N_("Fora do intervalo"), TG_ANIMATION, NULL),
    F(timeline_ticks, N_("Marcas da régua"), TG_ANIMATION, "dopesheet_editor/grid"),
    F(playhead, N_("Quadro atual"), TG_ANIMATION, "common/anim/playhead|dopesheet_editor/frame_current"),
    F(key, N_("Keyframe"), TG_ANIMATION, "common/anim/keyframe|dopesheet_editor/keyframe"),
    F(key_sel, N_("Keyframe selecionado"), TG_ANIMATION, "common/anim/keyframe_selected|dopesheet_editor/keyframe_selected"),
    F(node_bg, N_("Fundo do editor de nodes"), TG_NODES, "node_editor/space/back"),
    F(node_grid, N_("Grade dos nodes"), TG_NODES, "node_editor/grid"),
    F(node_body, N_("Corpo do node"), TG_NODES, "node_editor/node_backdrop"),
    F(node_text, N_("Texto do node"), TG_NODES, "node_editor/space/text"),
    F(node_border, N_("Contorno do node"), TG_NODES, NULL),
    F(node_shadow, N_("Sombra do node"), TG_NODES, NULL),
    F(node_drag_link, N_("Ligação sendo arrastada"), TG_NODES, NULL),
    F(viewport, N_("Fundo da viewport"), TG_VIEWPORT, "view_3d/space/gradients/high_gradient"),
    F(viewport_text, N_("Texto da viewport"), TG_VIEWPORT, "view_3d/space/text"),
    F(vp_obj_selected, N_("Objeto selecionado"), TG_VIEWPORT, "view_3d/object_selected"),
    F(vp_obj_active, N_("Objeto ativo"), TG_VIEWPORT, "view_3d/object_active"),
    F(vp_edit_selected, N_("Vértice e aresta selecionados"), TG_VIEWPORT, "view_3d/vertex_select"),
    F(vp_edit_wire, N_("Aramado do Modo Edição"), TG_VIEWPORT, "view_3d/wire_edit"),
    F(vp_edit_face, N_("Face selecionada"), TG_VIEWPORT, "view_3d/face_select"),
    F(vp_bone_pose, N_("Osso no Modo Pose"), TG_VIEWPORT, "view_3d/bone_pose"),
    F(vp_bone_active, N_("Osso ativo no Modo Pose"), TG_VIEWPORT, "view_3d/bone_pose_active"),
};
#undef F
#define FIELD_COUNT ((int)(sizeof FIELDS / sizeof FIELDS[0]))

int theme_field_count(void) { return FIELD_COUNT; }
const ThemeField* theme_field(int i) { return i >= 0 && i < FIELD_COUNT ? &FIELDS[i] : NULL; }

int theme_field_find(const char* id) {
    for (int i = 0; id && i < FIELD_COUNT; i++)
        if (strcmp(FIELDS[i].id, id) == 0) return i;
    return -1;
}

uint32_t theme_get(const Theme* t, int field) {
    const ThemeField* f = theme_field(field);
    uint32_t v = 0;
    if (f) memcpy(&v, (const char*)t + f->offset, sizeof v);
    return v;
}

void theme_set(Theme* t, int field, uint32_t rgba) {
    const ThemeField* f = theme_field(field);
    if (f) memcpy((char*)t + f->offset, &rgba, sizeof rgba);
    if (f && f->offset == offsetof(Theme, viewport)) theme_finish(t);
}

const char* theme_group_name(int group) {
    static const char* names[TG_COUNT] = { N_("Interface"), N_("Painéis e listas"), N_("Botões e campos"), N_("Ícones"),
                                           N_("Linha do tempo e animação"), N_("Editor de nodes"), N_("Viewport 3D") };
    return group >= 0 && group < TG_COUNT ? names[group] : "?";
}

void theme_overrides_clear(ThemeOverrides* o) {
    memset(o, 0, sizeof *o);
    o->light = -1;
}

int theme_overrides_count(const ThemeOverrides* o) {
    int n = o->light >= 0;
    for (int i = 0; i < FIELD_COUNT; i++) n += o->set[i] != 0;
    return n;
}

void theme_apply_overrides(Theme* t, const ThemeOverrides* o) {
    for (int i = 0; i < FIELD_COUNT; i++)
        if (o->set[i]) theme_set(t, i, o->color[i]);
    if (o->light >= 0) t->light = o->light != 0;
    theme_finish(t);
}

void theme_overrides_from(ThemeOverrides* o, int preset, const Theme* t) {
    theme_overrides_clear(o);
    Theme base;
    theme_fill(preset, &base);
    for (int i = 0; i < FIELD_COUNT; i++) {
        uint32_t v = theme_get(t, i);
        if (v != theme_get(&base, i)) {
            o->color[i] = v;
            o->set[i] = 1;
        }
    }
    if (t->light != base.light) o->light = t->light;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool theme_parse_hex(const char* text, uint32_t* rgba) {
    if (!text) return false;
    while (*text == ' ') text++;
    if (*text != '#') return false;
    text++;
    int n = 0, v[8];
    while (n < 8 && hexval(text[n]) >= 0) {
        v[n] = hexval(text[n]);
        n++;
    }
    if ((n != 6 && n != 8) || (text[n] && text[n] != ' ' && text[n] != '"')) return false;
    int c[4] = { 0, 0, 0, 255 };
    for (int k = 0; k < n / 2; k++) c[k] = v[k * 2] * 16 + v[k * 2 + 1];
    *rgba = THEME_RGBA(c[0], c[1], c[2], c[3]);
    return true;
}

void theme_format_hex(uint32_t rgba, char* out, size_t cap) {
    snprintf(out, cap, "#%02x%02x%02x%02x", rgba & 255, (rgba >> 8) & 255, (rgba >> 16) & 255, (rgba >> 24) & 255);
}

// --- Blender's theme XML ------------------------------------------------------------------------------------------
// Blender writes nested <property><TypeName attr="#rrggbb"...> elements: property names start lowercase, type names
// uppercase. The path of an attribute is its property elements joined by '/' plus the attribute
// ("user_interface/wcol_regular/inner").

static bool path_matches(const char* list, const char* path) {
    // list: alternatives separated by '|'
    size_t n = strlen(path);
    for (const char* s = list; s && *s;) {
        const char* bar = strchr(s, '|');
        size_t len = bar ? (size_t)(bar - s) : strlen(s);
        if (len == n && strncmp(s, path, n) == 0) return true;
        s = bar ? bar + 1 : NULL;
    }
    return false;
}

static void apply_attr(Theme* t, const char* path, const char* value, bool* any) {
    uint32_t c;
    if (!theme_parse_hex(value, &c)) {
        // 3-component colors are "#rrggbb": theme_parse_hex already gives alpha 255
        return;
    }
    for (int i = 0; i < FIELD_COUNT; i++)
        if (FIELDS[i].xml && path_matches(FIELDS[i].xml, path)) {
            theme_set(t, i, c);
            *any = true;
        }
    // Tlender's own colors (<tlender><TlenderTheme field="..."/>), and the light flag
    if (strncmp(path, "tlender/", 8) == 0) {
        int f = theme_field_find(path + 8);
        if (f >= 0) {
            theme_set(t, f, c);
            *any = true;
        }
    }
}

bool theme_import_xml_text(const char* text, int base, Theme* out) {
    Theme t;
    theme_fill(base, &t);
    if (!text || !strstr(text, "<bpy")) return false;
    char stack[16][48];
    int depth = 0;
    bool any = false;
    const char* p = text;
    while ((p = strchr(p, '<')) != NULL) {
        p++;
        if (*p == '?' || *p == '!') { // declaration or comment
            const char* e = strstr(p, *p == '!' ? "-->" : "?>");
            if (!e) break;
            p = e;
            continue;
        }
        bool closing = *p == '/';
        if (closing) p++;
        char name[48];
        int n = 0;
        while (*p && *p != ' ' && *p != '>' && *p != '/' && *p != '\n' && *p != '\r' && *p != '\t' && n < 47) name[n++] = *p++;
        name[n] = '\0';
        bool lower = name[0] >= 'a' && name[0] <= 'z';
        if (closing) {
            if (lower && depth > 0) depth--;
            const char* e = strchr(p, '>');
            if (!e) break;
            p = e + 1;
            continue;
        }
        // attributes until '>' (or "/>")
        bool self_close = false;
        for (;;) {
            while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
            if (!*p) break;
            if (*p == '/' && p[1] == '>') {
                self_close = true;
                p += 2;
                break;
            }
            if (*p == '>') {
                p++;
                break;
            }
            char attr[64], val[64];
            int an = 0, vn = 0;
            while (*p && *p != '=' && *p != ' ' && *p != '>' && an < 63) attr[an++] = *p++;
            attr[an] = '\0';
            while (*p == ' ') p++;
            if (*p != '=') continue;
            p++;
            while (*p == ' ') p++;
            char q = *p;
            if (q != '"' && q != '\'') continue;
            p++;
            while (*p && *p != q && vn < 63) val[vn++] = *p++;
            val[vn] = '\0';
            while (*p && *p != q) p++;
            if (*p) p++;
            if (!lower) { // the attributes of a type element belong to the property path above it
                char path[512];
                size_t len = 0;
                path[0] = '\0';
                for (int i = 0; i < depth && i < 16; i++) len += (size_t)snprintf(path + len, sizeof path - len, "%s/", stack[i]);
                snprintf(path + len, sizeof path - len, "%s", attr);
                apply_attr(&t, path, val, &any);
                if (strcmp(path, "tlender/light") == 0) {
                    t.light = strcmp(val, "TRUE") == 0 || strcmp(val, "1") == 0;
                    any = true;
                }
            }
        }
        if (lower && !self_close && strcmp(name, "bpy") != 0) { // the root <bpy> is not a property
            if (depth < 16) snprintf(stack[depth], sizeof stack[0], "%s", name);
            depth++;
        }
    }
    theme_finish(&t);
    *out = t;
    (void)any;
    return true;
}

bool theme_import_xml(const char* path, int base, Theme* out) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > (64 << 20)) {
        fclose(f);
        return false;
    }
    char* text = malloc((size_t)size + 1);
    bool ok = text && fread(text, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    if (ok) {
        text[size] = '\0';
        ok = theme_import_xml_text(text, base, out);
    }
    free(text);
    return ok;
}

// The RNA type of each property element Blender writes.
static const char* xml_type(const char* prop) {
    static const char* const map[][2] = {
        { "user_interface", "ThemeUserInterface" }, { "regions", "ThemeRegions" }, { "sidebars", "ThemeRegionsSidebars" },
        { "common", "ThemeCommon" },  { "anim", "ThemeCommonAnim" },   { "topbar", "ThemeTopBar" },
        { "statusbar", "ThemeStatusBar" }, { "view_3d", "ThemeView3D" }, { "gradients", "ThemeGradientColors" },
        { "properties", "ThemeProperties" }, { "outliner", "ThemeOutliner" }, { "dopesheet_editor", "ThemeDopeSheet" },
        { "node_editor", "ThemeNodeEditor" }, { "panelcolors", "ThemePanelColors" },
    };
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (strcmp(map[i][0], prop) == 0) return map[i][1];
    if (strncmp(prop, "wcol_", 5) == 0) return "ThemeWidgetColors";
    return "ThemeSpaceGeneric"; // "space"
}

typedef struct XmlOut {
    char* out;
    size_t cap, len;
    bool full;
} XmlOut;

static void put(XmlOut* x, const char* fmt, ...) {
    if (x->full) return;
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(x->out + x->len, x->cap - x->len, fmt, ap);
    va_end(ap);
    if (w < 0 || (size_t)w >= x->cap - x->len) {
        x->full = true;
        return;
    }
    x->len += (size_t)w;
}

// The first alternative of a field's xml paths (the 5.x one).
static void first_path(const char* list, char* out, size_t cap) {
    const char* bar = strchr(list, '|');
    size_t n = bar ? (size_t)(bar - list) : strlen(list);
    snprintf(out, cap, "%.*s", (int)(n < cap ? n : cap - 1), list);
}

// Writes every field whose path starts with `prefix` (ends with '/'), at nesting `indent`, recursing into children.
static void write_node(XmlOut* x, const Theme* t, const char* prefix, int indent) {
    size_t plen = strlen(prefix);
    // attributes of this node: paths that are prefix + attr (no more '/')
    bool any_attr = false;
    for (int i = 0; i < FIELD_COUNT; i++) {
        if (!FIELDS[i].xml) continue;
        char path[160];
        first_path(FIELDS[i].xml, path, sizeof path);
        if (strncmp(path, prefix, plen) != 0 || strchr(path + plen, '/')) continue;
        char h[16];
        theme_format_hex(theme_get(t, i), h, sizeof h);
        put(x, "%*s%s=\"%s\"\n", indent + 2, "", path + plen, h);
        any_attr = true;
    }
    (void)any_attr;
    put(x, "%*s>\n", indent + 2, "");
    // children: distinct next path components
    char done[24][48];
    int ndone = 0;
    for (int i = 0; i < FIELD_COUNT; i++) {
        if (!FIELDS[i].xml) continue;
        char path[160];
        first_path(FIELDS[i].xml, path, sizeof path);
        if (strncmp(path, prefix, plen) != 0) continue;
        const char* rest = path + plen;
        const char* slash = strchr(rest, '/');
        if (!slash) continue;
        char child[48];
        snprintf(child, sizeof child, "%.*s", (int)(slash - rest), rest);
        bool seen = false;
        for (int k = 0; k < ndone; k++) seen |= strcmp(done[k], child) == 0;
        if (seen || ndone >= 24) continue;
        snprintf(done[ndone++], sizeof done[0], "%s", child);
        char sub[256];
        snprintf(sub, sizeof sub, "%s%s/", prefix, child);
        put(x, "%*s<%s>\n%*s<%s\n", indent + 2, "", child, indent + 4, "", xml_type(child));
        write_node(x, t, sub, indent + 4);
        put(x, "%*s</%s>\n%*s</%s>\n", indent + 4, "", xml_type(child), indent + 2, "", child);
    }
}

size_t theme_export_xml_text(const Theme* t, char* out, size_t cap) {
    XmlOut x = { out, cap, 0, false };
    if (cap) out[0] = '\0';
    put(&x, "<bpy>\n  <Theme>\n");
    // the top-level properties of Theme (user_interface, view_3d...): every distinct first component
    char done[24][48];
    int ndone = 0;
    for (int i = 0; i < FIELD_COUNT; i++) {
        if (!FIELDS[i].xml) continue;
        char path[160];
        first_path(FIELDS[i].xml, path, sizeof path);
        char* slash = strchr(path, '/');
        if (!slash) continue;
        *slash = '\0';
        bool seen = false;
        for (int k = 0; k < ndone; k++) seen |= strcmp(done[k], path) == 0;
        if (seen || ndone >= 24) continue;
        snprintf(done[ndone++], sizeof done[0], "%s", path);
        char prefix[64];
        snprintf(prefix, sizeof prefix, "%s/", path);
        put(&x, "    <%s>\n      <%s\n", path, xml_type(path));
        write_node(&x, t, prefix, 6);
        put(&x, "      </%s>\n    </%s>\n", xml_type(path), path);
    }
    put(&x, "  </Theme>\n  <ThemeStyle>\n  </ThemeStyle>\n");
    // Tlender's own colors: every field (Blender ignores the element)
    put(&x, "  <tlender>\n    <TlenderTheme\n      light=\"%s\"\n", t->light ? "TRUE" : "FALSE");
    for (int i = 0; i < FIELD_COUNT; i++) {
        char h[16];
        theme_format_hex(theme_get(t, i), h, sizeof h);
        put(&x, "      %s=\"%s\"\n", FIELDS[i].id, h);
    }
    put(&x, "      >\n    </TlenderTheme>\n  </tlender>\n</bpy>\n");
    return x.full ? 0 : x.len;
}

bool theme_export_xml(const Theme* t, const char* path) {
    size_t cap = 64 * 1024;
    char* buf = malloc(cap);
    if (!buf) return false;
    size_t n = theme_export_xml_text(t, buf, cap);
    bool ok = false;
    if (n) {
        char tmp[1100];
        snprintf(tmp, sizeof tmp, "%s.tmp", path);
        FILE* f = tl_fopen(tmp, "wb");
        if (f) {
            ok = fwrite(buf, 1, n, f) == n;
            ok = (fclose(f) == 0) && ok;
            ok = ok && tl_replace_file(tmp, path);
            if (!ok) tl_remove_file(tmp);
        }
    }
    free(buf);
    return ok;
}

// --- Viewport colors -------------------------------------------------------------------------------------------

ThemeViewportColors g_theme_vp = {
    { 0.95f, 0.46f, 0.06f, 1.0f }, { 1.0f, 0.67f, 0.25f, 1.0f }, { 1.0f, 0.63f, 0.0f, 1.0f }, { 0.0f, 0.0f, 0.0f, 1.0f },
    { 1.0f, 0.63f, 0.0f, 0.22f },  { 0.31f, 0.78f, 1.0f, 1.0f }, { 0.55f, 1.0f, 1.0f, 1.0f },
};

static void to_f4(uint32_t c, float out[4]) {
    out[0] = (float)(c & 255) / 255.0f;
    out[1] = (float)((c >> 8) & 255) / 255.0f;
    out[2] = (float)((c >> 16) & 255) / 255.0f;
    out[3] = (float)((c >> 24) & 255) / 255.0f;
}

void theme_vp_update(const Theme* t) {
    Theme dark;
    theme_fill(THEME_BLENDER_DARK, &dark);
    // Blender Dark keeps the renderer's exact floats (the theme's bytes round them)
    if (t->vp_obj_selected != dark.vp_obj_selected) to_f4(t->vp_obj_selected, g_theme_vp.obj_selected);
    else memcpy(g_theme_vp.obj_selected, (float[4]){ 0.95f, 0.46f, 0.06f, 1.0f }, sizeof(float[4]));
    if (t->vp_obj_active != dark.vp_obj_active) to_f4(t->vp_obj_active, g_theme_vp.obj_active);
    else memcpy(g_theme_vp.obj_active, (float[4]){ 1.0f, 0.67f, 0.25f, 1.0f }, sizeof(float[4]));
    if (t->vp_edit_selected != dark.vp_edit_selected) to_f4(t->vp_edit_selected, g_theme_vp.edit_selected);
    else memcpy(g_theme_vp.edit_selected, (float[4]){ 1.0f, 0.63f, 0.0f, 1.0f }, sizeof(float[4]));
    to_f4(t->vp_edit_wire, g_theme_vp.edit_wire);
    if (t->vp_edit_face != dark.vp_edit_face) to_f4(t->vp_edit_face, g_theme_vp.edit_face);
    else memcpy(g_theme_vp.edit_face, (float[4]){ 1.0f, 0.63f, 0.0f, 0.22f }, sizeof(float[4]));
    if (t->vp_bone_pose != dark.vp_bone_pose) to_f4(t->vp_bone_pose, g_theme_vp.bone_pose);
    else memcpy(g_theme_vp.bone_pose, (float[4]){ 0.31f, 0.78f, 1.0f, 1.0f }, sizeof(float[4]));
    if (t->vp_bone_active != dark.vp_bone_active) to_f4(t->vp_bone_active, g_theme_vp.bone_active);
    else memcpy(g_theme_vp.bone_active, (float[4]){ 0.55f, 1.0f, 1.0f, 1.0f }, sizeof(float[4]));
}

void theme_metrics_default(ThemeMetrics* m) {
    m->rounding = 4.0f;
    m->font_px = 15.0f;
    m->spacing[0] = 6.0f, m->spacing[1] = 3.0f;
    m->frame_pad[0] = 6.0f, m->frame_pad[1] = 3.0f;
    m->border = 0.0f;
    m->toolbar_px = 30.0f;
}

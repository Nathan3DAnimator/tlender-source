// Icon atlas: the vector icons of icons_raster.c rasterized at the UI's pixel size into one ImGui texture.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "icons_raster.h"

struct ImDrawList;

// Creates the atlas texture (call after the ImGui context exists) or re-rasterizes it for a new scale.
void icons_init(float ui_scale);
void icons_set_scale(float ui_scale);
void icons_shutdown(void); // after ImGui_ImplVulkan_Shutdown, before igDestroyContext

// The icons of an interface profile (plan item MI7; icon_pack.h): preset -1 = the program's own. The drawings of the
// profile's pack replace those icons, the rest stays; changing it re-rasterizes the atlas (cheap to call every frame).
void icons_set_profile(int preset);
int icons_profile(void);         // the preset whose icons are in the atlas, -1
bool icon_from_pack(IconId id);  // that icon is a drawing of the profile's pack
int icons_pack_count(void);      // how many icons come from the pack
int icons_pack_errors(void);     // drawings of the pack that did not read
// A drawing the profile's pack has only for itself (a lower-case file name, icon_pack.h): an id icon_draw draws, or
// ICON_NONE (no such drawing, or the profile's icons are off). icons_named: an icon by its name, either kind.
IconId icons_extra(const char* name);
IconId icons_named(const char* name);

// Pixel size of the regular (16 px at 1x) and large (24 px at 1x) icon sets.
float icon_size(void);
float icon_size_large(void);

// Draws an icon with its top-left corner at (x, y); size picks the closest rasterized set.
void icon_draw(struct ImDrawList* dl, IconId id, float x, float y, float size, uint32_t color);
// Draws an icon centered in a rectangle.
void icon_draw_centered(struct ImDrawList* dl, IconId id, float x0, float y0, float x1, float y1, float size, uint32_t color);

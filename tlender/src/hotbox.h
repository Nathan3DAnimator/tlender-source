// The Hotbox of the Maya profile (plan item MI18): holding Space opens, around the mouse, rows with every menu of the
// profile (the menu bar, the active menu set, the other sets) and five zones (north, east, south, west and the
// center) where pressing the left button opens that zone's marking menu. Letting Space go runs the menu item under the
// mouse and closes it. The zones are data of the profile, marking menus without "quando" (marking_menu.h):
//   "menus": { "hotbox": [ { "zona": "N", "nome": "...", "radial": { ... }, "lista": [ ... ] }, ... ] }
// The key comes from "teclas": ["@toque_segurar:Space", "AREA_MAXIMIZE", "@hotbox"] (a tap maximizes the panel,
// holding opens the Hotbox). Pure data and geometry here (no ImGui); ui_hotbox.c draws it.
#pragma once
#include <stdbool.h>

#include "ui_profile.h"

enum { HB_N = 0, HB_E, HB_S, HB_W, HB_C, HB_ZONES };
const char* hotbox_zone_code(int zone); // "N", "E", "S", "W", "C"
int hotbox_zone_from_code(const char* code); // -1
// The zone of a point at (dx, dy) from the center (y grows down): the center inside `center_r`, else the side the
// point is on (the diagonals split the quadrants).
int hotbox_zone_at(float dx, float dy, float center_r);
// The marking menu of a zone in the list, NULL.
const struct JsonValue* hotbox_zone_menu(const struct JsonValue* hotbox, int zone);
// What the reader has to say about "menus"."hotbox" (called by menus_check): false on an error.
bool hotbox_check(const struct JsonValue* hotbox, const char* who, UiProfileLog* log);

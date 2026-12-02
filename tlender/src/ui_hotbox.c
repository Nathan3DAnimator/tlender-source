// The Hotbox (plan item MI18; hotbox.h): while the tap x hold key of the profile is held, rows of menus around the
// point where it opened (the menu bar's menus, the active menu set's, the other sets) and five zones (N, E, S, W and
// the center) whose marking menu opens with the left button pressed in them. Letting the key go clicks the menu item
// under the mouse (a click sent to the interface, not to the system) and closes. Esc closes without running anything.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "hotbox.h"
#include "interface_preset.h"
#include "marking_menu.h"
#include "ui.h"
#include "ui_menus.h"

#define HB_ROWS 3
#define HB_ROW_MENUS 24
static struct {
    bool on;
    int key;              // ImGuiKey held, 0: stays until Esc or a click outside
    float cx, cy;         // where it opened
    int closing;          // frames left before it goes (the click on the item under the mouse is on its way)
    bool hovered_item;    // an item of a menu was under the mouse the last frame
    int rows, menus;      // drawn the last frame
    float menu_rect[HB_ROWS][HB_ROW_MENUS][4]; // the menus' rectangles on the screen (x0, y0, x1, y1)
    const JsonValue* row_menu[HB_ROWS][HB_ROW_MENUS];
    int row_count[HB_ROWS];
} s_hb;
static int s_runs;

bool ui_hotbox_active(void) { return s_hb.on; }
int ui_hotbox_runs(void) { return s_runs; }

static const JsonValue* list_of(App* app, const char* key) {
    if (!app->prefs.profile_menus) return NULL;
    return interface_preset_menus(app->prefs.ui_preset, key);
}

void ui_hotbox_open(App* app, int key) {
    if (s_hb.on || !json_len(list_of(app, "barra"))) return; // a profile without menus as data has no Hotbox
    ImGuiIO* io = igGetIO_Nil();
    memset(&s_hb, 0, sizeof s_hb);
    s_hb.on = true;
    s_hb.key = key;
    s_hb.cx = io->MousePos.x;
    s_hb.cy = io->MousePos.y;
}

void ui_hotbox_close(App* app, bool run) {
    (void)app;
    if (!s_hb.on || s_hb.closing) return;
    if (run && s_hb.hovered_item) { // the item under the mouse gets a click, then the Hotbox goes
        ImGuiIO* io = igGetIO_Nil();
        ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, true);
        ImGuiIO_AddMouseButtonEvent(io, ImGuiMouseButton_Left, false);
        s_hb.closing = 4;
        s_runs++;
        return;
    }
    s_hb.on = false;
}

bool ui_hotbox_zone_press(App* app, float x, float y) {
    if (!s_hb.on) return false;
    int zone = hotbox_zone_at(x - s_hb.cx, y - s_hb.cy, 40.0f * app->ui_scale);
    return ui_marking_menu_open(app, hotbox_zone_menu(list_of(app, "hotbox"), zone), ImGuiMouseButton_Left, x, y);
}

int ui_hotbox_rows(App* app, int* menus) {
    (void)app;
    if (menus) *menus = s_hb.menus;
    return s_hb.rows;
}

// The rectangle of a menu of a row by its name (for the in-app test); false when it was not drawn.
bool ui_hotbox_menu_rect(const char* name, float* r) {
    for (int row = 0; row < HB_ROWS; row++)
        for (int i = 0; i < s_hb.row_count[row]; i++)
            if (strcmp(ui_menus_label(s_hb.row_menu[row][i]), name) == 0) {
                memcpy(r, s_hb.menu_rect[row][i], sizeof s_hb.menu_rect[row][i]);
                return true;
            }
    return false;
}

// The menus of a row (the profile's own menus; the set slot is skipped)
static int row_menus(App* app, const JsonValue* list, const JsonValue** out, int cap) {
    int n = 0;
    for (size_t i = 0; i < json_len(list) && n < cap; i++)
        if (ui_menus_shows(app, json_at(list, i))) out[n++] = json_at(list, i);
    return n;
}

// The height of a row: its menu bar (the font, the frame padding) and a gap
static float row_height(App* app) { return igGetFontSize() + igGetStyle()->FramePadding.y * 2.0f + 4.0f * app->ui_scale; }

// One row: a small window with a menu bar, centered on the Hotbox at height y
static void draw_row(App* app, int row, const JsonValue** menus, int n, float y) {
    float sc = app->ui_scale, pad = igGetStyle()->FramePadding.x * 2.0f + igGetStyle()->ItemSpacing.x, w = 16.0f * sc;
    for (int i = 0; i < n; i++) w += igCalcTextSize(ui_menus_label(menus[i]), NULL, true, -1.0f).x + pad;
    char id[32];
    snprintf(id, sizeof id, "##hotbox_row%d", row);
    igSetNextWindowPos(V2(s_hb.cx - w * 0.5f, y), ImGuiCond_Always, V2(0, 0));
    igSetNextWindowSize(V2(w, row_height(app)), ImGuiCond_Always);
    igPushStyleColor_U32(ImGuiCol_MenuBarBg, COL32(46, 46, 46, 240));
    if (igBegin(id, NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                              ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) {
        if (igBeginMenuBar()) {
            for (int i = 0; i < n && i < HB_ROW_MENUS; i++) {
                igPushID_Int(i);
                bool open = igBeginMenu(ui_menus_label(menus[i]), true);
                ImVec2_c a = igGetItemRectMin(), b = igGetItemRectMax();
                float* r = s_hb.menu_rect[row][i];
                r[0] = a.x, r[1] = a.y, r[2] = b.x, r[3] = b.y;
                s_hb.row_menu[row][i] = menus[i];
                if (open) {
                    ui_menus_content(app, menus[i]);
                    if (igIsAnyItemHovered()) s_hb.hovered_item = true;
                    igEndMenu();
                }
                igPopID();
            }
            igEndMenuBar();
        }
    }
    igEnd();
    igPopStyleColor(1);
    s_hb.row_count[row] = n < HB_ROW_MENUS ? n : HB_ROW_MENUS;
    s_hb.rows++;
    s_hb.menus += s_hb.row_count[row];
}

// The other sets: one menu per set, its menus inside
static void draw_sets_row(App* app, const JsonValue* sets, int active, float y) {
    static const JsonValue* menus[HB_ROW_MENUS];
    int n = 0;
    for (int i = 0; i < menus_set_count(sets) && n < HB_ROW_MENUS; i++)
        if (i != active) menus[n++] = json_at(sets, (size_t)i);
    float sc = app->ui_scale, pad = igGetStyle()->FramePadding.x * 2.0f + igGetStyle()->ItemSpacing.x, w = 16.0f * sc;
    for (int i = 0; i < n; i++) w += igCalcTextSize(TR(menus_set_name(sets, (int)(menus[i] - json_at(sets, 0)))), NULL, true, -1.0f).x + pad;
    igSetNextWindowPos(V2(s_hb.cx - w * 0.5f, y), ImGuiCond_Always, V2(0, 0));
    igSetNextWindowSize(V2(w, row_height(app)), ImGuiCond_Always);
    igPushStyleColor_U32(ImGuiCol_MenuBarBg, COL32(46, 46, 46, 240));
    if (igBegin("##hotbox_sets", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                          ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) {
        if (igBeginMenuBar()) {
            for (int i = 0; i < n; i++) {
                int at = (int)(menus[i] - json_at(sets, 0));
                igPushID_Int(at);
                if (igBeginMenu(TR(menus_set_name(sets, at)), true)) {
                    const JsonValue* list = menus_set_menus(sets, at);
                    for (size_t k = 0; k < json_len(list); k++) {
                        if (!ui_menus_shows(app, json_at(list, k))) continue;
                        igPushID_Int((int)k);
                        if (igBeginMenu(ui_menus_label(json_at(list, k)), true)) {
                            ui_menus_content(app, json_at(list, k));
                            if (igIsAnyItemHovered()) s_hb.hovered_item = true;
                            igEndMenu();
                        }
                        igPopID();
                    }
                    if (igIsAnyItemHovered()) s_hb.hovered_item = true;
                    igEndMenu();
                }
                igPopID();
            }
            igEndMenuBar();
        }
    }
    igEnd();
    igPopStyleColor(1);
    s_hb.rows++;
    s_hb.menus += n;
}

void ui_hotbox_draw(App* app) {
    if (!s_hb.on) return;
    if (s_hb.closing && --s_hb.closing == 0) {
        s_hb.on = false;
        return;
    }
    ImGuiIO* io = igGetIO_Nil();
    float sc = app->ui_scale, h = igGetFrameHeight();
    if (!s_hb.closing) {
        if (s_hb.key && !igIsKeyDown_Nil((ImGuiKey)s_hb.key) && !ui_marking_menu_active()) { // the key let go: run what is under the mouse
            ui_hotbox_close(app, true);
        } else if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
            ui_hotbox_close(app, false);
            return;
        }
    }
    bool hovered_before = s_hb.hovered_item;
    s_hb.hovered_item = false;
    s_hb.rows = s_hb.menus = 0;
    // the background: dims the window, takes the clicks outside the rows (a zone's marking menu)
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowPos(vp->Pos, ImGuiCond_Always, V2(0, 0));
    igSetNextWindowSize(vp->Size, ImGuiCond_Always);
    igPushStyleColor_U32(ImGuiCol_WindowBg, COL32(0, 0, 0, 70));
    if (igBegin("##hotbox_bg", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBringToFrontOnFocus)) {
        igInvisibleButton("##hotbox_catch", vp->Size, ImGuiButtonFlags_MouseButtonLeft);
        if (igIsItemActivated() && !s_hb.closing) {
            if (!ui_hotbox_zone_press(app, io->MousePos.x, io->MousePos.y) && !s_hb.key) s_hb.on = false; // opened without a key: a click outside closes
        }
        // the zones: the names of their marking menus around the center
        ImDrawList* dl = igGetWindowDrawList();
        const JsonValue* zones = list_of(app, "hotbox");
        static const float dir[HB_ZONES][2] = { { 0, -1 }, { 1, 0 }, { 0, 1 }, { -1, 0 }, { 0, 0 } };
        for (int z = 0; z < HB_ZONES; z++) {
            const JsonValue* m = hotbox_zone_menu(zones, z);
            if (!m || z == HB_C) continue;
            const char* name = TR(json_get_str(m, "nome", hotbox_zone_code(z)));
            ImVec2_c ts = igCalcTextSize(name, NULL, false, -1.0f);
            float x = s_hb.cx + dir[z][0] * 260.0f * sc - ts.x * 0.5f, y = s_hb.cy + dir[z][1] * (z == HB_N ? 5.2f : 4.2f) * h - ts.y * 0.5f;
            ImDrawList_AddText_Vec2(dl, V2(x, y), COL32(220, 220, 220, 150), name, NULL);
        }
        ImDrawList_AddLine(dl, V2(s_hb.cx - 240 * sc, s_hb.cy - 240 * sc), V2(s_hb.cx + 240 * sc, s_hb.cy + 240 * sc), COL32(255, 255, 255, 18), 1.0f);
        ImDrawList_AddLine(dl, V2(s_hb.cx + 240 * sc, s_hb.cy - 240 * sc), V2(s_hb.cx - 240 * sc, s_hb.cy + 240 * sc), COL32(255, 255, 255, 18), 1.0f);
        // the center: the active menu set (its zone's marking menu opens there)
        const JsonValue* sets = list_of(app, "conjuntos");
        int active = ui_menus_set_active(app);
        char center[96];
        snprintf(center, sizeof center, "%s", menus_set_count(sets) ? TR(menus_set_name(sets, active)) : TR("Hotbox"));
        ImVec2_c ts = igCalcTextSize(center, NULL, false, -1.0f);
        ImDrawList_AddRectFilled(dl, V2(s_hb.cx - ts.x * 0.5f - 10 * sc, s_hb.cy - h * 0.5f), V2(s_hb.cx + ts.x * 0.5f + 10 * sc, s_hb.cy + h * 0.5f),
                                 COL32(70, 90, 110, 230), 3.0f * sc, 0);
        ImDrawList_AddText_Vec2(dl, V2(s_hb.cx - ts.x * 0.5f, s_hb.cy - ts.y * 0.5f), COL32(240, 240, 240, 255), center, NULL);
    }
    igEnd();
    igPopStyleColor(1);
    // the rows: the menu bar's menus, the active set's, the other sets
    static const JsonValue* menus[HB_ROW_MENUS];
    int n = row_menus(app, list_of(app, "barra"), menus, HB_ROW_MENUS);
    float rh = row_height(app) + 6.0f * sc; // a row and the gap to the next
    draw_row(app, 0, menus, n, s_hb.cy - h * 0.5f - 2.0f * rh - 4.0f * sc);
    const JsonValue* sets = list_of(app, "conjuntos");
    int active = ui_menus_set_active(app);
    if (menus_set_count(sets)) {
        n = row_menus(app, menus_set_menus(sets, active), menus, HB_ROW_MENUS);
        draw_row(app, 1, menus, n, s_hb.cy - h * 0.5f - rh - 4.0f * sc);
        if (menus_set_count(sets) > 1) draw_sets_row(app, sets, active, s_hb.cy + h * 0.5f + 10.0f * sc);
    }
    if (s_hb.closing) s_hb.hovered_item = hovered_before;
}

// Marking menus, drawn and followed (marking_menu.h; plan item MI17). The button goes down over the 3D view: if the
// profile has a marking menu for that button, modifiers and mode, it begins. Let go quickly after a stroke: the item
// in that direction runs without the menu being drawn (a stroke with a corner goes through a submenu). Held a moment:
// the menu is drawn around the point; moving over a submenu's item opens it there; letting go picks what is under
// the mouse (a direction of the ring or a row of the list). A quick click without moving leaves the menu open for a
// click. Esc or a click on nothing closes it.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "interface_preset.h"
#include "marking_menu.h"
#include "op_registry.h"
#include "ui.h"
#include "ui_menus.h"

#define MM_POINTS 96
static struct {
    bool on, tap;              // tap: the button went up at once, the menu waits for a click
    int button;                // ImGuiMouseButton
    int key;                   // ImGuiKey held instead of a button (a key's pie, ui_marking_menu_open_key), 0
    const JsonValue* root;     // the menu that began
    const JsonValue* menu;     // the one shown now (root or a submenu)
    float cx, cy;              // its center
    double t0;
    float points[MM_POINTS][2];
    int count;
    int popup_menu;            // a registered menu to open as a popup, -1
    bool popup_request;
} s_mm = { .popup_menu = -1 };
static int s_runs; // items run so far (the in-app test looks)

bool ui_marking_menu_active(void) { return s_mm.on; }
int ui_marking_menu_runs(void) { return s_runs; }

static unsigned mode_bit(const App* app) {
    switch (app->mode) {
    case MODE_OBJECT: return MENU_MODE_OBJECT;
    case MODE_EDIT: return MENU_MODE_EDIT;
    case MODE_POSE: return MENU_MODE_POSE;
    case MODE_SCULPT: return MENU_MODE_SCULPT;
    case MODE_TEXTURE_PAINT: return MENU_MODE_TEXPAINT;
    default: return MENU_MODE_OTHER;
    }
}

const JsonValue* ui_marking_menu_for(App* app, int button, unsigned mods) {
    if (!app->prefs.profile_menus || !interface_preset_marking(app->prefs.ui_preset)) return NULL;
    return mm_find(interface_preset_menus(app->prefs.ui_preset, "marking"), button, mods, mode_bit(app));
}

// The name an item shows.
static const char* item_label(const JsonValue* item, char* buf, size_t cap) {
    if (mm_is_submenu(item)) {
        snprintf(buf, cap, "%s  >", TR(json_get_str(item, "nome", "")));
        return buf;
    }
    MenuItem it;
    if (!menus_item_read(item, &it)) return "?";
    if (it.name && it.name[0]) return TR(it.name);
    if (it.kind == MENU_ITEM_ACTION) return keymap_action_label((KmAction)it.action);
    if (it.kind == MENU_ITEM_OP) return op_label(op_find(it.op));
    if (it.kind == MENU_ITEM_MENU) {
        const UiMenuDef* d = ui_menu_def(it.menu);
        snprintf(buf, cap, "%s...", d ? TR(d->label) : "?");
        return buf;
    }
    if (it.kind == MENU_ITEM_PATH) {
        const char* bar = strrchr(it.path, '|');
        return TR(bar ? bar + 1 : it.path);
    }
    return "?";
}

// Running an item: an action or an item by its path at once; a registered menu opens as a popup under the mouse.
static bool run_item(App* app, const JsonValue* item) {
    MenuItem it;
    if (!item || mm_is_submenu(item) || !menus_item_read(item, &it)) return false;
    char buf[160];
    if (it.kind == MENU_ITEM_MENU) {
        s_mm.popup_menu = it.menu;
        s_mm.popup_request = true;
    } else if (!ui_menus_activate(app, item)) {
        return false;
    }
    app_set_status(app, "%s", item_label(item, buf, sizeof buf));
    s_runs++;
    return true;
}

bool ui_marking_menu_stroke(App* app, const JsonValue* menu, const float (*points)[2], int count) {
    int slots[MM_DEPTH + 1];
    int n = mm_stroke(points, count, 14.0f * app->ui_scale, slots, MM_DEPTH + 1);
    if (n <= 0 || n > MM_DEPTH + 1) return false;
    return run_item(app, mm_walk(menu, slots, n));
}

bool ui_marking_menu_begin(App* app, int button, float x, float y) {
    ImGuiIO* io = igGetIO_Nil();
    if (s_mm.on || io->KeyAlt) return false; // Alt + button is the navigation
    unsigned mods = (io->KeyShift ? MM_MOD_SHIFT : 0) | (io->KeyCtrl ? MM_MOD_CTRL : 0);
    return ui_marking_menu_open(app, ui_marking_menu_for(app, button, mods), button, x, y);
}

// A given marking menu begins at (x, y) with the button held (the Hotbox's zones, MI18).
bool ui_marking_menu_open(App* app, const JsonValue* menu, int button, float x, float y) {
    (void)app;
    if (!menu || s_mm.on) return false;
    memset(&s_mm, 0, sizeof s_mm);
    s_mm.popup_menu = -1;
    s_mm.on = true;
    s_mm.button = button;
    s_mm.root = s_mm.menu = menu;
    s_mm.cx = x, s_mm.cy = y;
    s_mm.t0 = igGetTime();
    s_mm.points[0][0] = x, s_mm.points[0][1] = y;
    s_mm.count = 1;
    return true;
}

// A marking menu that opens while a key is held (the modeling pie, Shift+Q): letting the key go over an item runs it, a
// quick tap leaves it open for a click (Blender's pie menus). key 0: open at once waiting for a tap (the touch bar).
bool ui_marking_menu_open_key(App* app, const JsonValue* menu, int key, float x, float y) {
    if (!ui_marking_menu_open(app, menu, ImGuiMouseButton_Left, x, y)) return false;
    s_mm.key = key;
    if (!key) s_mm.tap = true;
    return true;
}

// The ring and the list of the menu shown; returns the item under the mouse (NULL).
static const JsonValue* draw_menu(App* app, bool* over_sub, float* sub_x, float* sub_y) {
    ImGuiIO* io = igGetIO_Nil();
    float sc = app->ui_scale, mx = io->MousePos.x, my = io->MousePos.y;
    ImGuiViewport* vp = igGetMainViewport();
    ImDrawList* dl = igGetForegroundDrawList_ViewportPtr(vp);
    MmMenu m;
    if (!mm_menu_read(s_mm.menu, &m)) return NULL;
    float radius = 92.0f * sc, h = igGetFrameHeight() + 4.0f * sc, dead = 14.0f * sc;
    const JsonValue* hot = NULL;
    int dir = mm_slot(mx - s_mm.cx, my - s_mm.cy, dead);
    ImDrawList_AddCircleFilled(dl, V2(s_mm.cx, s_mm.cy), 6.0f * sc, COL32(230, 230, 230, 220), 16);
    if (dir >= 0) ImDrawList_AddLine(dl, V2(s_mm.cx, s_mm.cy), V2(mx, my), COL32(230, 230, 230, 200), 2.0f * sc);
    char buf[160];
    // the list first (a row under the mouse wins over the direction)
    int list_hot = -1;
    float ly = s_mm.cy + radius * 0.8f + h * 1.4f, lw = 0.0f;
    for (size_t i = 0; i < json_len(m.list); i++) {
        MenuItem it;
        if (!menus_item_read(json_at(m.list, i), &it) || it.kind == MENU_ITEM_SEPARATOR) continue;
        float w = igCalcTextSize(item_label(json_at(m.list, i), buf, sizeof buf), NULL, false, -1.0f).x + 20.0f * sc;
        if (w > lw) lw = w;
    }
    float y = ly;
    for (size_t i = 0; i < json_len(m.list); i++) {
        const JsonValue* item = json_at(m.list, i);
        MenuItem it;
        if (!menus_item_read(item, &it)) continue;
        if (it.kind == MENU_ITEM_SEPARATOR) {
            y += 4.0f * sc;
            continue;
        }
        float x0 = s_mm.cx - lw * 0.5f;
        bool inside = mx >= x0 && mx <= x0 + lw && my >= y && my < y + h;
        if (inside) {
            list_hot = (int)i;
            hot = item;
        }
        ImDrawList_AddRectFilled(dl, V2(x0, y), V2(x0 + lw, y + h - 1.0f), inside ? theme_with_alpha(g_theme.sel, 0.95f) : COL32(38, 38, 38, 235), 3.0f * sc, 0);
        ImDrawList_AddText_Vec2(dl, V2(x0 + 10.0f * sc, y + (h - igGetFontSize()) * 0.5f), COL32(240, 240, 240, 255), item_label(item, buf, sizeof buf), NULL);
        y += h;
    }
    for (int i = 0; i < MM_SLOTS; i++) {
        const JsonValue* item = m.slot[i];
        if (!item) continue;
        const char* text = item_label(item, buf, sizeof buf);
        ImVec2_c ts = igCalcTextSize(text, NULL, false, -1.0f);
        float dx, dy, w = ts.x + 20.0f * sc;
        mm_slot_dir(i, &dx, &dy);
        float cx = s_mm.cx + dx * radius, cy = s_mm.cy + dy * radius * 0.8f;
        float x0 = dx < -0.1f ? cx - w : dx > 0.1f ? cx : cx - w * 0.5f, y0 = cy - h * 0.5f;
        bool lit = list_hot < 0 && dir == i;
        if (lit) {
            hot = item;
            if (mm_is_submenu(item) && hypotf(mx - s_mm.cx, my - s_mm.cy) > radius * 0.7f) {
                *over_sub = true;
                *sub_x = mx, *sub_y = my;
            }
        }
        ImDrawList_AddRectFilled(dl, V2(x0, y0), V2(x0 + w, y0 + h), lit ? theme_with_alpha(g_theme.sel, 0.95f) : COL32(38, 38, 38, 235), 5.0f * sc, 0);
        ImDrawList_AddRect(dl, V2(x0, y0), V2(x0 + w, y0 + h), COL32(0, 0, 0, 160), 5.0f * sc, 1.0f, 0);
        ImDrawList_AddText_Vec2(dl, V2(x0 + 10.0f * sc, y0 + (h - ts.y) * 0.5f), COL32(240, 240, 240, 255), text, NULL);
    }
    return hot;
}

void ui_marking_menu_draw(App* app) {
    // a registered menu picked from a marking menu: a popup under the mouse
    if (s_mm.popup_request) {
        igOpenPopup_Str("##mm_registered", 0);
        s_mm.popup_request = false;
    }
    if (igBeginPopup("##mm_registered", 0)) {
        if (s_mm.popup_menu >= 0) ui_menu_run(app, s_mm.popup_menu);
        igEndPopup();
    }
    if (!s_mm.on) return;
    ImGuiIO* io = igGetIO_Nil();
    float sc = app->ui_scale, mx = io->MousePos.x, my = io->MousePos.y;
    bool down = s_mm.key ? igIsKeyDown_Nil((ImGuiKey)s_mm.key) : igIsMouseDown_Nil(s_mm.button);
    bool shown = s_mm.tap || igGetTime() - s_mm.t0 > 0.22;
    if (!s_mm.tap && s_mm.count < MM_POINTS) { // the stroke (the frame the button goes up too: a flick ends moving)
        float* last = s_mm.points[s_mm.count - 1];
        if (fabsf(mx - last[0]) + fabsf(my - last[1]) > 2.0f) {
            s_mm.points[s_mm.count][0] = mx, s_mm.points[s_mm.count][1] = my;
            s_mm.count++;
        }
    }
    const JsonValue* hot = NULL;
    if (shown) {
        // a window over everything takes the mouse while the menu is open (the view below ignores it)
        ImGuiViewport* vp = igGetMainViewport();
        igSetNextWindowPos(vp->Pos, ImGuiCond_Always, V2(0, 0));
        igSetNextWindowSize(vp->Size, ImGuiCond_Always);
        igBegin("##marking_menu", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove |
                                            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        igInvisibleButton("##mm_catch", vp->Size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        igEnd();
        bool over_sub = false;
        float sx = 0, sy = 0;
        hot = draw_menu(app, &over_sub, &sx, &sy);
        if (over_sub && hot) { // onto a submenu's item: it opens there
            s_mm.menu = hot;
            s_mm.cx = sx, s_mm.cy = sy;
            return;
        }
    }
    if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
        s_mm.on = false;
        return;
    }
    if (s_mm.tap) { // waiting for a click: on an item it runs, anywhere else it closes
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) {
            if (hot && !mm_is_submenu(hot)) run_item(app, hot);
            if (!hot || !mm_is_submenu(hot)) s_mm.on = false;
        }
        return;
    }
    if (down) return;
    // the button went up
    if (!shown) {
        int slots[MM_DEPTH + 1];
        int n = mm_stroke((const float (*)[2])s_mm.points, s_mm.count, 14.0f * sc, slots, MM_DEPTH + 1);
        if (n == 0) { // a click without a stroke: the menu stays for a click
            s_mm.tap = true;
            return;
        }
        ui_marking_menu_stroke(app, s_mm.root, (const float (*)[2])s_mm.points, s_mm.count);
    } else if (hot && !mm_is_submenu(hot)) {
        run_item(app, hot);
    }
    s_mm.on = false;
}

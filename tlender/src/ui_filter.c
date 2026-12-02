// Search in every menu and dropdown, as in Blender 4.x: with a menu, a context menu or a dropdown open, typing filters
// its items (a search field shows at the top; a long dropdown shows it from the start). In a menu the submenus open in
// place while searching, so a query finds items at any depth ("Malha > Cubo"). Up / Down move the highlight, Enter
// picks it, Backspace deletes, Esc clears the query. Every igBeginMenu / igMenuItem / igSelectable / igBeginCombo /
// igCombo of the UI files comes here through the macros in ui.h, and the icon menu items of ui_theme.c ask
// ui_filter_item too, so menus written later get it for free.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui.h"

// The ImGui calls themselves (ui.h redirects them here)
#undef igBeginMenu
#undef igEndMenu
#undef igMenuItem_Bool
#undef igSelectable_Bool
#undef igSelectable_BoolPtr
#undef igSeparator
#undef igSeparatorText
#undef igBeginCombo
#undef igEndCombo
#undef igCombo_Str_arr

#define FILTER_DEPTH 32
#define FILTER_LONG 9 // dropdowns with more items show the field from the start

static struct {
    ImGuiID root;           // the popup window being searched (0: none)
    ImGuiID popup;          // its popup id (combos share one window: the id tells them apart)
    char query[64];
    int sel, count, shown;  // highlight, matches last frame, matches so far this frame
    bool enter, scroll;
    int field_frame;        // the field was drawn this frame
    int typing_frame;       // a query was active this frame (ui_filter_typing)
    // submenus opened in place while searching: their labels make the path of the items inside
    int depth;
    bool virt[FILTER_DEPTH];
    char path[FILTER_DEPTH][48];
    // items per popup window (last frame and this frame): a popup without items (a popover of fields) isn't searched
    ImGuiID count_win[16];
    int count_n[16], count_frame[16];
    ImGuiID long_win[16];   // dropdowns that had many items last frame
    int long_frame[16];
} s_f;

bool ui_filter_typing(void) { return s_f.typing_frame >= igGetFrameCount() - 1 && s_f.query[0]; }

static ImGuiWindow* cur_window(void) { return igGetCurrentContext()->CurrentWindow; }

// The current window belongs to the popup being searched (its root, or a child window in it).
// A popup's identity: its popup id (every combo uses the same window), else the window.
static ImGuiID popup_key(const ImGuiWindow* w) { return w->PopupId ? w->PopupId : w->ID; }

static bool in_root(void) {
    ImGuiWindow* w = cur_window();
    return s_f.root && w && (w->ID == s_f.root || (w->RootWindow && w->RootWindow->ID == s_f.root));
}

// Searching here: a query, in the searched popup, drawing (not a favorites pass).
static bool filtering(void) { return s_f.query[0] && in_root() && !ui_menu_passing(); }

bool ui_filter_active(void) { return filtering(); }

static int count_slot(ImGuiID id) {
    int frame = igGetFrameCount();
    for (int i = 0; i < 16; i++)
        if (s_f.count_win[i] == id && s_f.count_frame[i] >= frame - 2) return i;
    int best = 0;
    for (int i = 1; i < 16; i++)
        if (s_f.count_frame[i] < s_f.count_frame[best]) best = i;
    s_f.count_win[best] = id;
    s_f.count_n[best] = 0;
    s_f.count_frame[best] = frame;
    return best;
}

// An item of a popup was drawn (searchable popups have them).
static void count_item(void) {
    ImGuiWindow* w = cur_window();
    if (!w || !(w->Flags & ImGuiWindowFlags_Popup) || ui_menu_passing()) return;
    ImGuiWindow* r = w->RootWindow ? w->RootWindow : w;
    int i = count_slot(popup_key(r)), frame = igGetFrameCount();
    if (s_f.count_frame[i] != frame) {
        s_f.count_frame[i] = frame;
        s_f.count_n[i] = 0;
    }
    s_f.count_n[i]++;
}

static int items_last_frame(ImGuiID id) {
    int frame = igGetFrameCount();
    for (int i = 0; i < 16; i++)
        if (s_f.count_win[i] == id && s_f.count_frame[i] >= frame - 1) return s_f.count_n[i];
    return 0;
}

// The field at the top of the searched popup: a magnifier, the query and a caret (the keys come from ui_filter_new_frame:
// no text widget, so the keyboard navigation and the field never fight over the focus).
static void draw_field(bool forced) {
    int frame = igGetFrameCount();
    if (s_f.field_frame == frame || ui_menu_passing()) return;
    if (!forced && !filtering()) return;
    s_f.field_frame = frame;
    float h = igGetFrameHeight(), w = fmaxf(igGetContentRegionAvail().x, igGetFontSize() * 12.0f);
    ImVec2_c p = igGetCursorScreenPos();
    igDummy(V2(w, h));
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + h), g_theme.light ? COL32(255, 255, 255, 255) : COL32(29, 29, 29, 255),
                             igGetStyle()->FrameRounding, 0);
    float isz = igGetFontSize();
    icon_draw(dl, ICON_ZOOM, p.x + 4.0f, p.y + (h - isz) * 0.5f, isz, g_theme.icon);
    float tx = p.x + isz + 10.0f, ty = p.y + (h - igGetTextLineHeight()) * 0.5f;
    if (s_f.query[0]) {
        ImDrawList_AddText_Vec2(dl, V2(tx, ty), g_theme.text, s_f.query, NULL);
        float cw = igCalcTextSize(s_f.query, NULL, false, -1).x;
        if (fmodf((float)igGetTime(), 1.0f) < 0.6f)
            ImDrawList_AddLine(dl, V2(tx + cw + 1, ty), V2(tx + cw + 1, ty + igGetTextLineHeight()), g_theme.text, 1.0f);
    } else {
        ImDrawList_AddText_Vec2(dl, V2(tx, ty), g_theme.text_dim, TR("Digite para buscar..."), NULL);
    }
    igSpacing();
}

// The last item doesn't exist for IsItemHovered / tooltips (a hidden item must not lend its tooltip to the one before).
static void hide_last_item(void) {
    ImGuiContext* g = igGetCurrentContext();
    g->LastItemData.ID = 0;
    g->LastItemData.StatusFlags = 0;
    g->LastItemData.ItemFlags = 0;
}

int ui_filter_item(const char* label) {
    if (ui_menu_passing()) return UI_FILTER_DRAW;
    count_item();
    if (!filtering()) return UI_FILTER_DRAW;
    draw_field(true);
    char text[512];
    size_t n = 0;
    text[0] = '\0';
    for (int i = 0; i < s_f.depth && i < FILTER_DEPTH; i++)
        if (s_f.virt[i]) n += (size_t)snprintf(text + n, sizeof text - n, "%s ", s_f.path[i]);
    snprintf(text + n, sizeof text - n, "%s", label ? label : "");
    if (!ui_search_match(text, s_f.query)) {
        hide_last_item();
        return UI_FILTER_HIDE;
    }
    int index = s_f.shown++;
    if (index != s_f.sel) return UI_FILTER_MATCH;
    return s_f.enter ? UI_FILTER_PICK : UI_FILTER_HIGHLIGHT;
}

void ui_filter_item_drawn(int r) {
    if (r != UI_FILTER_HIGHLIGHT && r != UI_FILTER_PICK) return;
    ImVec2_c a = igGetItemRectMin(), b = igGetItemRectMax();
    ImDrawList* dl = igGetWindowDrawList();
    ImU32 c = igGetColorU32_Col(ImGuiCol_HeaderHovered, 0.55f);
    ImDrawList_AddRectFilled(dl, a, b, c, igGetStyle()->FrameRounding, 0);
    if (s_f.scroll) igSetScrollHereY(0.5f);
    if (r == UI_FILTER_PICK) igCloseCurrentPopup();
}

// "Malha > Cubo": the path of the submenus opened in place, for an item's label.
const char* ui_filter_label(const char* label, char* buf, size_t cap) {
    if (!filtering() || s_f.depth == 0) return label;
    size_t n = 0;
    buf[0] = '\0';
    for (int i = 0; i < s_f.depth && i < FILTER_DEPTH; i++)
        if (s_f.virt[i]) n += (size_t)snprintf(buf + n, cap - n, "%s > ", s_f.path[i]);
    if (n == 0) return label;
    snprintf(buf + n, cap - n, "%s", label);
    return buf;
}

// Every open submenu's label (msgid) at its depth, real or opened in place: the key of the hidden items.
static char s_mpath[FILTER_DEPTH][64];

static void mpath_set(int depth, const char* label) {
    if (depth < 0 || depth >= FILTER_DEPTH) return;
    const char* end = strstr(label, "##");
    char text[64];
    snprintf(text, sizeof text, "%.*s", end ? (int)(end - label) : (int)strlen(label), label);
    snprintf(s_mpath[depth], sizeof s_mpath[0], "%s", i18n_msgid(text));
}

bool ui_menu_custom_key(const char* label, char* out, size_t cap) {
    if (!label || !label[0] || cap < 8) return false;
    ImGuiContext* g = igGetCurrentContext();
    const char* root = NULL;
    char rootbuf[64];
    int reg = ui_menu_root();
    const UiMenuDef* d = reg >= 0 ? ui_menu_def(reg) : NULL;
    if (d) root = d->id;
    else if (g->BeginPopupStack.Size > 0 && g->BeginPopupStack.Data[0].Window) {
        // A menu of the main bar is named "<translated label>###Menu_00": key it by the msgid, so it survives a
        // language change.
        const char* name = g->BeginPopupStack.Data[0].Window->Name;
        const char* id = strstr(name, "###");
        if (id && id > name) {
            char text[64];
            snprintf(text, sizeof text, "%.*s", (int)(id - name), name);
            snprintf(rootbuf, sizeof rootbuf, "%s%s", i18n_msgid(text), id);
        } else snprintf(rootbuf, sizeof rootbuf, "%s", name);
        root = rootbuf;
    } else return false;
    size_t n = (size_t)snprintf(out, cap, "m:%s", root);
    for (int i = 0; i < s_f.depth && i < FILTER_DEPTH && n < cap; i++) n += (size_t)snprintf(out + n, cap - n, "|%s", s_mpath[i]);
    const char* end = strstr(label, "##");
    char text[96];
    snprintf(text, sizeof text, "%.*s", end ? (int)(end - label) : (int)strlen(label), label);
    if (n < cap) snprintf(out + n, cap - n, "|%s", i18n_msgid(text));
    return true;
}

// --- submenus --------------------------------------------------------------------------------------------------

bool ui_filter_menu_begin(const char* label, bool enabled) {
    if (!filtering()) return false;
    draw_field(true);
    if (!enabled) return false;
    if (s_f.depth < FILTER_DEPTH) {
        s_f.virt[s_f.depth] = true;
        const char* end = strstr(label, "##");
        int len = end ? (int)(end - label) : (int)strlen(label);
        snprintf(s_f.path[s_f.depth], sizeof s_f.path[0], "%.*s", len, label);
    }
    mpath_set(s_f.depth, label);
    s_f.depth++;
    return true;
}

void ui_filter_menu_opened(const char* label) {
    if (s_f.depth < FILTER_DEPTH) s_f.virt[s_f.depth] = false;
    mpath_set(s_f.depth, label ? label : "");
    s_f.depth++;
}

bool ui_filter_menu_end(void) { // true: the submenu was real (call igEndMenu)
    if (s_f.depth <= 0) return true;
    s_f.depth--;
    return s_f.depth >= FILTER_DEPTH || !s_f.virt[s_f.depth];
}

bool ui_begin_menu_f(const char* label, bool enabled) {
    if (ui_filter_menu_begin(label, enabled)) return true;
    if (filtering()) return false; // disabled while searching
    count_item();
    bool open = igBeginMenu(label, enabled);
    if (open) ui_filter_menu_opened(label);
    return open;
}

// Nothing matched in the searched popup (shown once, at its end).
static void nothing_found(void) {
    if (filtering() && s_f.shown == 0) igTextDisabled("%s", TR("Nada encontrado"));
}

void ui_end_menu_f(void) {
    if (ui_menu_passing()) { // a collect or replay pass of a registered menu (F3, favorites): no real menu opened there
        ui_end_menu();
        return;
    }
    bool real = ui_filter_menu_end();
    if (!real) return;
    ImGuiWindow* w = cur_window();
    if (w && w->ID == s_f.root) nothing_found(); // the end of the searched menu itself
    igEndMenu();
}

bool ui_menu_item_f(const char* label, const char* shortcut, bool selected, bool enabled) {
    int r = ui_filter_item(label);
    if (r == UI_FILTER_HIDE) return false;
    char buf[256];
    bool picked = igMenuItem_Bool(ui_filter_label(label, buf, sizeof buf), shortcut, selected, enabled);
    ui_filter_item_drawn(r);
    return picked || (r == UI_FILTER_PICK && enabled);
}

bool ui_selectable_f(const char* label, bool selected, ImGuiSelectableFlags flags, ImVec2_c size) {
    int r = in_root() ? ui_filter_item(label) : UI_FILTER_DRAW;
    if (r == UI_FILTER_HIDE) return false;
    bool picked = igSelectable_Bool(label, selected, flags, size);
    ui_filter_item_drawn(r);
    return picked || r == UI_FILTER_PICK;
}

bool ui_selectable_ptr_f(const char* label, bool* selected, ImGuiSelectableFlags flags, ImVec2_c size) {
    bool v = selected ? *selected : false;
    bool picked = ui_selectable_f(label, v, flags, size);
    if (picked && selected) *selected = !*selected;
    return picked;
}

void ui_separator_f(void) {
    if (filtering()) return;
    igSeparator();
}

void ui_separator_text_f(const char* label) {
    if (filtering()) return;
    igSeparatorText(label);
}

// --- dropdowns ---------------------------------------------------------------------------------------------------

static bool was_long(ImGuiID id) {
    int frame = igGetFrameCount();
    for (int i = 0; i < 16; i++)
        if (s_f.long_win[i] == id && s_f.long_frame[i] >= frame - 2) return true;
    return false;
}

bool ui_begin_combo_f(const char* label, const char* preview, ImGuiComboFlags flags) {
    if (!igBeginCombo(label, preview, flags)) return false;
    ImGuiWindow* w = cur_window();
    if (w && !ui_menu_passing()) {
        ImGuiID key = popup_key(w);
        int n = items_last_frame(key);
        if (n >= FILTER_LONG || was_long(key)) {
            int best = 0, frame = igGetFrameCount();
            for (int i = 0; i < 16; i++) {
                if (s_f.long_win[i] == key) {
                    best = i;
                    break;
                }
                if (s_f.long_frame[i] < s_f.long_frame[best]) best = i;
            }
            s_f.long_win[best] = key;
            s_f.long_frame[best] = frame;
            draw_field(true);
        } else if (filtering()) {
            draw_field(true);
        }
    }
    return true;
}

void ui_end_combo_f(void) {
    nothing_found();
    igEndCombo();
}

bool ui_combo_arr_f(const char* label, int* current, const char* const items[], int count, int height) {
    (void)height;
    const char* preview = current && *current >= 0 && *current < count ? items[*current] : "";
    uint32_t amask = 0;
    const void* real = ui_ap_real(current, &amask); // the alias is used up by the field
    ui_ap_pre(current, 0); // an animatable property's colors and keys (ui_animprop.c)
    bool open = ui_begin_combo_f(label, preview, 0);
    ui_ap_post(current, 0, 1, false);
    if (!open) return false;
    bool changed = false;
    for (int i = 0; i < count; i++) {
        igPushID_Int(i);
        if (ui_selectable_f(items[i], current && *current == i, 0, V2(0, 0)) && current) {
            *current = i;
            changed = true;
        }
        igPopID();
    }
    ui_end_combo_f();
    if (changed && real != current) ui_ap_edited_value(real, amask, (float)*current); // a byte drawn on an int copy
    else if (changed) ui_ap_edited(real, amask);
    return changed;
}

// --- typing ------------------------------------------------------------------------------------------------------

// The popup the keyboard searches: the top of the popup stack, or the menu under its open submenus.
static ImGuiWindow* search_root(int* level) {
    ImGuiContext* g = igGetCurrentContext();
    int n = g->OpenPopupStack.Size;
    if (n == 0) return NULL;
    int i = n - 1;
    ImGuiWindow* top = g->OpenPopupStack.Data[i].Window;
    if (!top) return NULL;
    bool combo = strncmp(top->Name, "##Combo_", 8) == 0;
    while (!combo && i > 0 && g->OpenPopupStack.Data[i].Window && (g->OpenPopupStack.Data[i].Window->Flags & ImGuiWindowFlags_ChildMenu))
        i--;
    ImGuiWindow* w = g->OpenPopupStack.Data[i].Window;
    if (!w || (w->Flags & ImGuiWindowFlags_Modal)) return NULL;
    *level = i;
    return w;
}


void ui_filter_new_frame(bool keys_free) {
    ImGuiIO* io = igGetIO_Nil();
    int level = 0;
    ImGuiWindow* root = search_root(&level);
    if (!root || ui_search_window_active(root->ID)) {
        s_f.root = 0;
        s_f.query[0] = '\0';
        s_f.depth = 0;
        return;
    }
    ImGuiID popup = igGetCurrentContext()->OpenPopupStack.Data[level].PopupId;
    if (root->ID != s_f.root || popup != s_f.popup) { // another popup: a new search
        s_f.popup = popup;
        s_f.root = root->ID;
        s_f.query[0] = '\0';
        s_f.sel = 0;
    }
    s_f.depth = 0;
    s_f.count = s_f.shown;
    s_f.shown = 0;
    s_f.enter = s_f.scroll = false;
    if (!keys_free || io->WantTextInput) return;
    bool searchable = items_last_frame(popup_key(root)) > 0;
    char before[sizeof s_f.query];
    memcpy(before, s_f.query, sizeof before);
    if (searchable && !io->KeyCtrl && !io->KeyAlt) {
        unsigned int chars[64];
        int nc = 0;
        for (int i = 0; i < io->InputQueueCharacters.Size && nc < 64; i++) chars[nc++] = io->InputQueueCharacters.Data[i];
        ui_query_type(s_f.query, sizeof s_f.query, chars, nc);
    }
    if (s_f.query[0]) {
        if (igIsKeyPressed_Bool(ImGuiKey_Backspace, true)) {
            if (io->KeyCtrl) s_f.query[0] = '\0';
            else ui_query_backspace(s_f.query);
        }
        if (igIsKeyPressed_Bool(ImGuiKey_Escape, false)) s_f.query[0] = '\0';
        if (igIsKeyPressed_Bool(ImGuiKey_DownArrow, true)) s_f.sel++, s_f.scroll = true;
        if (igIsKeyPressed_Bool(ImGuiKey_UpArrow, true)) s_f.sel--, s_f.scroll = true;
        if (igIsKeyPressed_Bool(ImGuiKey_Enter, false) || igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false)) s_f.enter = true;
    }
    if (strcmp(before, s_f.query) != 0) {
        s_f.sel = 0;
        // searching a menu: its open submenus close (their items show in place)
        if (s_f.query[0] && !before[0] && level + 1 < igGetCurrentContext()->OpenPopupStack.Size)
            igClosePopupToLevel(level + 1, false);
    }
    s_f.sel = ui_query_wrap(s_f.sel, s_f.count);
    if (s_f.query[0]) s_f.typing_frame = igGetFrameCount();
}

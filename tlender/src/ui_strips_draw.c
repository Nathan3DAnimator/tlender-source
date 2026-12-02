// The window's strips on screen (ui_strips.h, plan item MI8): the space they take before the areas are laid out and
// what is drawn in each one. The menu bar and the status bar are the two fixed strips (their thickness is said here,
// ui_strips_bars; they are drawn by the code they always had); the others come from the interface profile in use
// (Preferences > Customize turns them off). The Blender profile has none, so ui_strips_reserve leaves the rectangle
// as it got it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "interface_preset.h"
#include "ui.h"
#include "ui_strips.h"

static StripLayout s_layout;
static int s_preset = -2;         // the preset s_layout is of
static float s_rect[STRIP_MAX][4];
static float s_auto[STRIP_MAX];   // each strip's own thickness (screen pixels), before the user's
static bool s_collapsed[STRIP_MAX];
static int s_editor = ED_VIEW3D;  // the editor the mouse was over before it came to a strip: where a button's action runs
static int s_tool_box = -1;      // the open tool box strip of this frame (its rectangle is s_rect's), -1
static int s_tool_box_frames;
static int s_drag = -1;           // the strip whose inner edge is being dragged
static float s_drag_size;         // its thickness while dragged (screen pixels)

void ui_strips_bars(const App* app, float* menu_bar, float* status_bar) {
    *menu_bar = igGetFrameHeight();
    *status_bar = igGetFrameHeight() + 4.0f * app->ui_scale;
}

static void refresh(App* app) {
    int want = app->prefs.profile_strips ? app->prefs.ui_preset : -1;
    if (want == s_preset) return;
    s_preset = want;
    s_drag = -1;
    memset(&s_layout, 0, sizeof s_layout);
    if (want >= 0) interface_preset_strips(want, &s_layout);
}

static bool horizontal(const Strip* s) { return s->side == STRIP_TOP || s->side == STRIP_BOTTOM; }

// The user's thickness of a strip (pixels at 100%, kept with the reordered lists of the preferences), 0: none.
static void size_key(int index, char* out, size_t cap) {
    char key[PREFS_HIDDEN_LEN];
    strip_collapse_key(&s_layout, index, key, sizeof key);
    snprintf(out, cap, "tam-%s", key);
}

static float user_size(const App* app, int index) {
    char key[PREFS_HIDDEN_LEN + 8];
    size_key(index, key, sizeof key);
    const char* v = prefs_ui_order(&app->prefs, key);
    float px = v ? (float)atof(v) : 0.0f;
    return px >= 8.0f && px <= 400.0f ? px : 0.0f;
}

int ui_strips_count(App* app) {
    refresh(app);
    return s_layout.count;
}

void ui_strips_reserve(App* app, float* x, float* y, float* w, float* h) {
    refresh(app);
    if (!s_layout.count) return;
    float sc = app->ui_scale, thick[STRIP_MAX];
    for (int i = 0; i < s_layout.count; i++) {
        const Strip* s = &s_layout.items[i];
        char key[PREFS_HIDDEN_LEN];
        strip_collapse_key(&s_layout, i, key, sizeof key);
        s_collapsed[i] = prefs_ui_hidden(&app->prefs, key);
        if (s->size > 0.0f) s_auto[i] = s->size * sc;
        else if (s->kind == STRIP_TOOL_BOX) s_auto[i] = ui_toolbar_width(1) + 4.0f * sc; // one column of tools
        else if (s->kind == STRIP_CHANNEL_BOX) s_auto[i] = 250.0f * sc;
        else if (!horizontal(s)) s_auto[i] = 120.0f * sc;
        else if (s->kind == STRIP_SHELF) s_auto[i] = igGetTextLineHeight() + ui_shelf_row_height(app, s) + 14.0f * sc; // the tabs and the buttons
        else s_auto[i] = igGetFrameHeight() + (s->kind == STRIP_HELP ? 4.0f : 8.0f) * sc;
        float own = user_size(app, i) * sc;
        if (s_collapsed[i]) thick[i] = 8.0f * sc;
        else if (s_drag == i) thick[i] = s_drag_size;
        else thick[i] = own > 0.0f ? own : s_auto[i];
    }
    float rect[4] = { *x, *y, *w, *h };
    strips_place(&s_layout, thick, rect, s_rect);
    s_tool_box = -1;
    for (int i = 0; i < s_layout.count && s_tool_box < 0; i++)
        if (s_layout.items[i].kind == STRIP_TOOL_BOX && !s_collapsed[i] && s_rect[i][2] > 0.0f && s_rect[i][3] > 0.0f) s_tool_box = i;
    *x = rect[0], *y = rect[1], *w = rect[2], *h = rect[3];
}

bool ui_strips_tool_box(const App* app, float* x, float* top, float* bottom, int* columns) {
    if (s_tool_box < 0 || s_tool_box >= s_layout.count) return false;
    const float* r = s_rect[s_tool_box];
    float sc = app->ui_scale;
    int cols = ui_toolbar_columns_in(r[2] - 2.0f * sc);
    if (x) *x = r[0] + (r[2] - ui_toolbar_width(cols)) * 0.5f;
    if (top) *top = r[1] + 20.0f * sc; // under the strip's grip
    if (bottom) *bottom = r[1] + r[3] - 4.0f * sc;
    if (columns) *columns = cols;
    return true;
}

int ui_strips_tool_box_frames(void) { return s_tool_box_frames; }
void ui_strips_tool_box_drawn(void) { s_tool_box_frames++; }

const Strip* ui_strips_find(int kind) {
    for (int i = 0; i < s_layout.count; i++)
        if (s_layout.items[i].kind == kind) return &s_layout.items[i];
    return NULL;
}

bool ui_strips_shows(int kind) {
    for (int i = 0; i < s_layout.count; i++)
        if (s_layout.items[i].kind == kind && !s_collapsed[i] && s_rect[i][2] > 0.0f && s_rect[i][3] > 0.0f) return true;
    return false;
}

bool ui_strips_help_shown(void) {
    for (int i = 0; i < s_layout.count; i++)
        if (s_layout.items[i].kind == STRIP_HELP && !s_collapsed[i] && s_rect[i][2] > 0.0f && s_rect[i][3] > 0.0f) return true;
    return false;
}

void ui_strips_set_collapsed(App* app, int index, bool collapsed) {
    if (index < 0 || index >= s_layout.count) return;
    char key[PREFS_HIDDEN_LEN];
    strip_collapse_key(&s_layout, index, key, sizeof key);
    prefs_ui_set_hidden(&app->prefs, key, collapsed);
    app_prefs_changed(app);
}

void ui_strips_reset_sizes(App* app) {
    for (int i = 0; i < s_layout.count; i++) {
        char key[PREFS_HIDDEN_LEN + 8];
        size_key(i, key, sizeof key);
        prefs_ui_set_order(&app->prefs, key, NULL);
    }
    app_prefs_changed(app);
}

// The grip at the start of a strip: a click collapses it to a thin line, another brings it back.
static void grip(App* app, int index, float w, float h) {
    float sc = app->ui_scale;
    ImVec2_c p = igGetCursorScreenPos();
    bool click = igInvisibleButton("##grip", V2(w, h), 0);
    bool hover = igIsItemHovered(0);
    ImDrawList* dl = igGetWindowDrawList();
    ImU32 col = theme_with_alpha(g_theme.text, hover ? 0.8f : 0.3f);
    bool across = w >= h; // a collapsed top / bottom strip: the dots run along it
    for (int k = -1; k <= 1; k++) {
        float cx = p.x + w * 0.5f + (across ? k * 5.0f * sc : 0.0f), cy = p.y + h * 0.5f + (across ? 0.0f : k * 5.0f * sc);
        ImDrawList_AddCircleFilled(dl, V2(cx, cy), 1.3f * sc, col, 6);
    }
    ui_tooltip(s_collapsed[index] ? TR("Mostrar esta faixa") : TR("Recolher esta faixa"), -1);
    if (click) ui_strips_set_collapsed(app, index, !s_collapsed[index]);
}

static void run_action(App* app, int action) {
    ui_command_record(app, 'a', keymap_action_id((KmAction)action));
    app->inject_action = action;
    app->inject_age = 0;
    app->inject_editor = s_editor;
}

// The buttons of an action bar. Along the top or bottom the ones that don't fit go to a ">>" menu at the end (a narrow
// window, a phone); on a side they stack and the strip clips what is past its end.
static void draw_actions(App* app, const Strip* s, float inner_w, float right) {
    float sc = app->ui_scale, gap = 4.0f * sc, pad = igGetStyle()->FramePadding.x * 2.0f;
    igPushStyleColor_U32(ImGuiCol_Button, theme_with_alpha(g_theme.text, 0.06f));
    int first_hidden = s->action_count;
    if (horizontal(s)) {
        float more_w = igCalcTextSize(">>", NULL, false, -1.0f).x + pad + gap, x = igGetCursorScreenPos().x;
        for (int i = 0; i < s->action_count; i++) {
            float w = igCalcTextSize(keymap_action_label((KmAction)s->actions[i]), NULL, true, -1.0f).x + pad;
            float room = right - (i + 1 < s->action_count ? more_w : 0.0f);
            if (x + w > room) {
                first_hidden = i;
                break;
            }
            x += w + gap;
        }
    }
    for (int i = 0; i < first_hidden; i++) {
        int a = s->actions[i];
        const char* label = keymap_action_label((KmAction)a);
        igPushID_Int(i);
        if (horizontal(s) && i) igSameLine(0.0f, gap);
        if (igButton(label, V2(horizontal(s) ? 0.0f : inner_w, 0.0f))) run_action(app, a);
        ui_tooltip(label, a);
        igPopID();
    }
    if (first_hidden < s->action_count) {
        if (first_hidden) igSameLine(0.0f, gap);
        if (igButton(">>##more", V2(0, 0))) igOpenPopup_Str("##strip_more", 0);
        ui_tooltip(TR("Os botões que não couberam"), -1);
        if (igBeginPopup("##strip_more", 0)) {
            for (int i = first_hidden; i < s->action_count; i++) {
                int a = s->actions[i];
                if (ui_menu_item(ICON_NONE, keymap_action_label((KmAction)a), a, false, true)) run_action(app, a);
            }
            igEndPopup();
        }
    }
    igPopStyleColor(1);
}

// The inner edge of a strip (the one that faces the areas): dragged, it changes the strip's thickness; a double click
// gives back the strip's own.
static void edge(App* app, int index) {
    const Strip* s = &s_layout.items[index];
    const float* r = s_rect[index];
    float sc = app->ui_scale, t = 4.0f * sc;
    ImVec2_c pos, size;
    if (s->side == STRIP_TOP) pos = V2(r[0], r[1] + r[3] - t), size = V2(r[2], t);
    else if (s->side == STRIP_BOTTOM) pos = V2(r[0], r[1]), size = V2(r[2], t);
    else if (s->side == STRIP_LEFT) pos = V2(r[0] + r[2] - t, r[1]), size = V2(t, r[3]);
    else pos = V2(r[0], r[1]), size = V2(t, r[3]);
    igSetCursorScreenPos(pos);
    igInvisibleButton("##edge", size, 0);
    bool hover = igIsItemHovered(0), active = igIsItemActive();
    if (hover || active) {
        igSetMouseCursor(horizontal(s) ? ImGuiMouseCursor_ResizeNS : ImGuiMouseCursor_ResizeEW);
        ImDrawList_AddRectFilled(igGetWindowDrawList(), pos, V2(pos.x + size.x, pos.y + size.y), theme_with_alpha(g_theme.text, 0.25f), 0.0f, 0);
    }
    char key[PREFS_HIDDEN_LEN + 8];
    size_key(index, key, sizeof key);
    if (hover && igIsMouseDoubleClicked_Nil(ImGuiMouseButton_Left)) { // the strip's own thickness again
        prefs_ui_set_order(&app->prefs, key, NULL);
        app_prefs_changed(app);
        s_drag = -1;
        return;
    }
    if (active) {
        ImVec2_c m = igGetIO_Nil()->MousePos;
        float want = s->side == STRIP_TOP ? m.y - r[1] : s->side == STRIP_BOTTOM ? r[1] + r[3] - m.y
                     : s->side == STRIP_LEFT ? m.x - r[0] : r[0] + r[2] - m.x;
        float lo = horizontal(s) ? igGetFrameHeight() + 2.0f * sc : 40.0f * sc, hi = 400.0f * sc;
        s_drag = index;
        s_drag_size = want < lo ? lo : want > hi ? hi : want;
    } else if (s_drag == index) { // released: kept in the preferences, in pixels at 100%
        char value[16];
        snprintf(value, sizeof value, "%.0f", s_drag_size / sc);
        prefs_ui_set_order(&app->prefs, key, value);
        app_prefs_changed(app);
        s_drag = -1;
    }
}

void ui_strips_draw(App* app) {
    if (app->hover_editor >= 0 && app->hover_editor < ED_COUNT) s_editor = app->hover_editor;
    float sc = app->ui_scale;
    for (int i = 0; i < s_layout.count; i++) {
        const Strip* s = &s_layout.items[i];
        const float* r = s_rect[i];
        if (r[2] <= 0.0f || r[3] <= 0.0f) continue;
        char id[32];
        snprintf(id, sizeof id, "##strip%d", i);
        igSetNextWindowPos(V2(r[0], r[1]), ImGuiCond_Always, V2(0, 0));
        igSetNextWindowSize(V2(r[2], r[3]), ImGuiCond_Always);
        bool across = horizontal(s);
        float pad_x = s_collapsed[i] ? 0.0f : 4.0f * sc, pad_y = s_collapsed[i] ? 0.0f : (across ? (r[3] - igGetFrameHeight()) * 0.5f : 4.0f * sc);
        if (!s_collapsed[i] && s->kind == STRIP_SHELF) pad_y = 3.0f * sc; // two rows: from the top
        igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(pad_x, pad_y > 0.0f ? pad_y : 0.0f));
        igPushStyleVar_Float(ImGuiStyleVar_WindowBorderSize, 0.0f);
        igPushStyleVar_Float(ImGuiStyleVar_WindowRounding, 0.0f);
        igPushStyleColor_U32(ImGuiCol_WindowBg, g_theme.header_bg);
        ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                 ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav;
        if (igBegin(id, NULL, flags)) {
            if (s_collapsed[i]) {
                grip(app, i, r[2], r[3]);
            } else if (across) {
                grip(app, i, 10.0f * sc, igGetFrameHeight());
                igSameLine(0.0f, 6.0f * sc);
                if (s->kind == STRIP_ACTIONS) draw_actions(app, s, 0.0f, r[0] + r[2] - 6.0f * sc);
                else if (s->kind == STRIP_TIME_SLIDER) ui_time_slider_draw(app, r[0] + r[2] - 6.0f * sc);
                else if (s->kind == STRIP_RANGE_SLIDER) ui_range_slider_draw(app, r[0] + r[2] - 6.0f * sc);
                else if (s->kind == STRIP_COMMAND_LINE) ui_cmd_line_draw(app, r[0] + r[2] - 6.0f * sc);
                else if (s->kind == STRIP_STATUS_LINE) ui_status_line_draw(app, r[0] + r[2] - 6.0f * sc);
                else if (s->kind == STRIP_SHELF) ui_shelf_draw(app, s, r[0] + r[2] - 6.0f * sc);
                else if (s->kind == STRIP_HELP) {
                    igAlignTextToFramePadding();
                    // the profile's own line for the mode (Maya's Help Line), then the hints of always
                    const char* code = app->mode == MODE_OBJECT ? "objeto" : app->mode == MODE_EDIT ? "edicao" : app->mode == MODE_POSE ? "pose"
                                       : app->mode == MODE_SCULPT ? "escultura" : app->mode == MODE_TEXTURE_PAINT ? "pintura" : "outro";
                    const char* line = interface_preset_help_line(app->prefs.ui_preset, code);
                    if (line) {
                        igTextUnformatted(TR(line), NULL);
                        igSameLine(0.0f, 14.0f * sc);
                    }
                    ui_status_hints_draw(app, r[0] + r[2] - 8.0f * sc);
                }
                edge(app, i);
            } else {
                grip(app, i, r[2] - 8.0f * sc, 10.0f * sc);
                if (s->kind == STRIP_ACTIONS) draw_actions(app, s, r[2] - 8.0f * sc, 0.0f);
                else if (s->kind == STRIP_CHANNEL_BOX) ui_channel_box_draw(app, r[2] - 8.0f * sc, r[3] - 26.0f * sc);
                edge(app, i);
            }
        }
        igEnd();
        igPopStyleColor(1);
        igPopStyleVar(3);
    }
}

// Preferences > Customize: the strips of the profile, each one shown or collapsed, and their own sizes back.
void ui_strips_prefs(App* app) {
    refresh(app);
    if (!s_layout.count) {
        igTextDisabled("%s", TR("Este perfil não tem faixas além das barras de menus e de status."));
        return;
    }
    static const char* const sides[STRIP_SIDE_COUNT] = { N_("Topo"), N_("Base"), N_("Esquerda"), N_("Direita") };
    for (int i = 0; i < s_layout.count; i++) {
        const Strip* s = &s_layout.items[i];
        char label[160];
        if (s->kind == STRIP_ACTIONS) snprintf(label, sizeof label, TR("%s: botões de ação (%d)"), TR(sides[s->side]), s->action_count);
        else snprintf(label, sizeof label, TR("%s: dicas do mouse e das teclas"), TR(sides[s->side]));
        bool shown = !s_collapsed[i];
        igPushID_Int(i);
        if (ui_prop_check(label, &shown)) ui_strips_set_collapsed(app, i, !shown);
        igPopID();
    }
    if (ui_button(TR("Tamanhos das faixas do perfil"), ICON_NONE, 0)) ui_strips_reset_sizes(app);
    ui_tooltip(TR("Desfaz o que foi arrastado na borda de cada faixa (um duplo clique na borda faz o mesmo para uma)."), -1);
}

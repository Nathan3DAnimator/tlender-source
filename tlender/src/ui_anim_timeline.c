// The Animation Timeline's toolbar (ED_ANIM_TIMELINE, drawn by ui_anim.c's timeline): the animator's tools grouped by the
// stage of the work (subchat AN-B: Block -> Spline -> Polish, then View and Review), the frequent ones in sight and the
// rare ones in each group's flyout (▾), from the table in anim_ui.c (which also gives every tool its rich tooltip).
// Also here: the stage chooser, the blend slider (shared with the Graph Editor when no Animation Timeline is on
// screen), the sliders' HUD with exact typed values, the stage chip of the status bar and the Playblast window.
// The tools themselves are in animtools.c (through app_animtl.c).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "anim_space.h"
#include "anim_ui.h"
#include "animtools.h"
#include "app_animtl.h"
#include "charmap.h"
#include "channel_set.h"
#include "imageout.h"
#include "motion_check.h"
#include "ui.h"
#include "ui_anim_visual.h"
#include "videoout.h"

static struct {
    bool init;
    int blend_mode;
    float blend_factor;
    bool blend_cancelled;
    float blend_exact;  // the value asked for by the exact value box (%)
    float nudge;        // frames
    int inbetween;      // frames
    float retime;       // frames added to the selection's span
    bool ripple;
    float stagger;      // frames per target
    bool wrap;
    float overlap;      // frames per bone of the chain
    float reduce;       // % of the curve's range
    bool reduce_sel;
    float smooth;       // 0..1
    int steps;          // keys on twos
    bool stepped;
    bool character_markers; // only the active character's markers (and the global ones)
} s_tl;

static void init_state(void) {
    if (s_tl.init) return;
    s_tl.init = true;
    s_tl.blend_mode = AT_TWEEN;
    s_tl.blend_exact = 50.0f;
    s_tl.nudge = 1.0f;
    s_tl.inbetween = 1;
    s_tl.retime = 2.0f;
    s_tl.ripple = true;
    s_tl.stagger = 2.0f;
    s_tl.wrap = true;
    s_tl.overlap = 2.0f;
    s_tl.reduce = 1.0f;
    s_tl.smooth = 0.5f;
    s_tl.steps = 2;
    s_tl.character_markers = true;
}

const char* ui_animtl_marker_character(App* app) {
    init_state();
    if (!s_tl.character_markers) return NULL;
    const char* c = app_animtl_character(app);
    return c && c[0] ? c : NULL;
}

// --- Rich tooltips -------------------------------------------------------------------------------------------------------

void ui_anim_tooltip(App* app, const char* id, const char* note) {
    const AnimUiTool* t = anim_ui_find(id);
    if (!t || !app->prefs.tooltips) return;
    if (!igIsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) return;
    if (!igBeginTooltip()) return;
    float sc = ui_s();
    igPushTextWrapPos(igGetFontSize() * 26.0f);
    ImU32 col = (ImU32)anim_ui_stage_color(t->stage);
    ImVec2_c p = igGetCursorScreenPos();
    float sz = icon_size();
    icon_draw(igGetWindowDrawList(), (IconId)t->icon, p.x, p.y + (igGetTextLineHeight() - sz) * 0.5f, sz, col);
    igDummy(V2(sz + 4.0f * sc, igGetTextLineHeight()));
    igSameLine(0, 0);
    igPushStyleColor_U32(ImGuiCol_Text, col);
    igTextUnformatted(TR(t->name), NULL);
    igPopStyleColor(1);
    if (t->stage < ASTAGE_WORK_COUNT) {
        igSameLine(0, 8.0f * sc);
        igTextDisabled(TR("etapa %s"), TR(anim_ui_stage_name(t->stage)));
    }
    igTextUnformatted(TR(t->what), NULL);
    igTextDisabled(TR("Como usar: %s"), TR(t->how));
    if (note && note[0]) igTextUnformatted(note, NULL);
    if (t->action >= 0 && app->prefs.tooltip_shortcuts) {
        const char* k = ui_shortcut(app, t->action);
        if (k && k[0]) igTextDisabled(TR("Atalho: %s"), k);
    }
    igPopTextWrapPos();
    igEndTooltip();
}

// --- The sliders' HUD --------------------------------------------------------------------------------------------------

static char s_typed[16];

const char* ui_anim_hud_typed(void) { return s_typed; }
void ui_anim_hud_typed_clear(void) { s_typed[0] = '\0'; }

void ui_anim_hud_type_keys(void) {
    ImGuiIO* io = igGetIO_Nil();
    if (igIsKeyPressed_Bool(ImGuiKey_Backspace, true) && s_typed[0]) s_typed[strlen(s_typed) - 1] = '\0';
    for (int i = 0; i < io->InputQueueCharacters.Size; i++) {
        unsigned c = io->InputQueueCharacters.Data[i];
        size_t n = strlen(s_typed);
        bool ok = (c >= '0' && c <= '9') || c == '.' || c == ',' || (c == '-' && n == 0);
        if (ok && n + 1 < sizeof s_typed) {
            s_typed[n] = (char)c;
            s_typed[n + 1] = '\0';
        }
    }
}

void ui_anim_hud(App* app, float vx, float vy, float vw, float vh, int stage, const char* title, const char* mode, float factor,
                 bool half)
{
    float sc = app->ui_scale;
    ImDrawList* dl = igGetForegroundDrawList_ViewportPtr(igGetMainViewport());
    ImU32 col = (ImU32)anim_ui_stage_color(stage);
    char big[32], head[160], typed[64] = "";
    snprintf(big, sizeof big, "%.0f%%", factor * 100.0f);
    snprintf(head, sizeof head, mode && mode[0] ? "%s: %s" : "%s%s", title, mode ? mode : "");
    float pc;
    if (anim_ui_typed_percent(s_typed, &pc)) snprintf(typed, sizeof typed, TR("Digitado: %s%%  (Enter ou soltar aplica)"), s_typed);
    const char* hint = TR("0-9: valor exato   Ctrl: passos de 10%   Esc / botão direito: cancelar");
    ImVec2_c th = igCalcTextSize(head, NULL, false, -1), tn = igCalcTextSize(hint, NULL, false, -1), tt = igCalcTextSize(typed, NULL, false, -1);
    float lh = igGetTextLineHeight(), pad = 10.0f * sc, bar_h = 8.0f * sc;
    float w = fmaxf(fmaxf(th.x + 70.0f * sc, tn.x), tt.x) + pad * 2.0f;
    float h = pad * 2.0f + lh * (typed[0] ? 3.0f : 2.0f) + bar_h + 10.0f * sc;
    float x0 = vx + (vw - w) * 0.5f, y0 = vy + vh - h - 48.0f * sc;
    if (x0 < vx + 4.0f * sc) x0 = vx + 4.0f * sc;
    ImDrawList_AddRectFilled(dl, V2(x0, y0), V2(x0 + w, y0 + h), COL32(18, 18, 20, 225), 7.0f * sc, 0);
    ImDrawList_AddRect(dl, V2(x0, y0), V2(x0 + w, y0 + h), theme_with_alpha(col, 0.7f), 7.0f * sc, 1.5f * sc, 0);
    float y = y0 + pad;
    ImDrawList_AddText_Vec2(dl, V2(x0 + pad, y), COL32(235, 235, 235, 255), head, NULL);
    ImVec2_c tb = igCalcTextSize(big, NULL, false, -1);
    ImDrawList_AddText_Vec2(dl, V2(x0 + w - pad - tb.x, y), col, big, NULL);
    y += lh + 4.0f * sc;
    // the bar: -100..100 % (half: 0..100 %, the breakdown's), the zero line, the value
    float bx0 = x0 + pad, bx1 = x0 + w - pad, mid = half ? bx0 : (bx0 + bx1) * 0.5f, span = half ? bx1 - bx0 : (bx1 - bx0) * 0.5f;
    ImDrawList_AddRectFilled(dl, V2(bx0, y), V2(bx1, y + bar_h), COL32(60, 60, 64, 255), 3.0f * sc, 0);
    float f = factor < -1.25f ? -1.25f : factor > 1.25f ? 1.25f : factor;
    float vxp = mid + f * span;
    if (vxp < bx0) vxp = bx0;
    if (vxp > bx1) vxp = bx1;
    ImDrawList_AddRectFilled(dl, V2(fminf(mid, vxp), y), V2(fmaxf(mid, vxp), y + bar_h), theme_with_alpha(col, 0.85f), 3.0f * sc, 0);
    ImDrawList_AddLine(dl, V2(mid, y - 2.0f * sc), V2(mid, y + bar_h + 2.0f * sc), COL32(200, 200, 200, 200), 1.0f);
    y += bar_h + 6.0f * sc;
    if (typed[0]) {
        ImDrawList_AddText_Vec2(dl, V2(x0 + pad, y), col, typed, NULL);
        y += lh;
    }
    ImDrawList_AddText_Vec2(dl, V2(x0 + pad, y), COL32(170, 170, 175, 255), hint, NULL);
}

// The view the HUD goes over: the active 3D viewport, or (none) the given rect.
static void hud_over_view(App* app, float x, float y, float w, float h, const char* title, const char* mode, float factor) {
    const View3D* v = &app->view;
    if (v->w > 40.0f && v->h > 40.0f) ui_anim_hud(app, v->x, v->y, v->w, v->h, ASTAGE_SPLINE, title, mode, factor, false);
    else ui_anim_hud(app, x, y, w, h, ASTAGE_SPLINE, title, mode, factor, false);
}

// --- The status bar: the stage the animator is in ---------------------------------------------------------------------

bool ui_anim_stage_status(App* app, float max_x) {
    int ed = app->hover_editor;
    bool anim = ed == ED_TIMELINE || ed == ED_ANIM_TIMELINE || ed == ED_DOPESHEET || ed == ED_GRAPH || ed == ED_NLA ||
                ed == ED_POSELIB || ed == ED_PICKER || (ed == ED_VIEW3D && app->mode == MODE_POSE);
    if (!anim) return false;
    int st = anim_ui_stage();
    char t[256];
    snprintf(t, sizeof t, "%s: %s", TR(anim_ui_stage_name(st)), TR(anim_ui_stage_hint(st)));
    float sc = app->ui_scale;
    ImVec2_c p = igGetCursorScreenPos(), ts = igCalcTextSize(t, NULL, false, -1);
    float hgt = igGetTextLineHeight() + 4.0f * sc, yy = p.y + (igGetFrameHeight() - hgt) * 0.5f, w = ts.x + 14.0f * sc;
    if (p.x + w > max_x) { // narrow: only the stage's name
        snprintf(t, sizeof t, "%s", TR(anim_ui_stage_name(st)));
        ts = igCalcTextSize(t, NULL, false, -1);
        w = ts.x + 14.0f * sc;
        if (p.x + w > max_x) return false;
    }
    ImDrawList* dl = igGetWindowDrawList();
    ImU32 col = (ImU32)anim_ui_stage_color(st);
    ImDrawList_AddRectFilled(dl, V2(p.x, yy), V2(p.x + w, yy + hgt), theme_with_alpha(col, 0.22f), 4.0f * sc, 0);
    ImDrawList_AddRectFilled(dl, V2(p.x, yy), V2(p.x + 3.0f * sc, yy + hgt), col, 4.0f * sc, ImDrawFlags_RoundCornersLeft);
    ImDrawList_AddText_Vec2(dl, V2(p.x + 8.0f * sc, yy + 2.0f * sc), g_theme.text, t, NULL);
    igDummy(V2(w, igGetFrameHeight()));
    igSameLine(0.0f, 14.0f * sc);
    return true;
}

// --- Layout: the groups of the stages ---------------------------------------------------------------------------------
// Each group is a rounded strip with a bar of its stage's color on the left, its name (while the whole bar fits in one
// row) and its tools as icons in that color; the current stage's group is outlined. When the bar does not fit in one
// row (a narrow window, the phone), only the current stage's group of the work stays open (the stage chooser switches),
// with View and Review after it.

enum { G_BLOCK = ASTAGE_BLOCK, G_SPLINE = ASTAGE_SPLINE, G_POLISH = ASTAGE_POLISH, G_VIEW = ASTAGE_VIEW, G_REVIEW = ASTAGE_REVIEW,
       G_COUNT = ASTAGE_COUNT };

static ImU32 group_col(int g) { return g >= 0 ? (ImU32)anim_ui_stage_color(g) : g_theme.text; }

// Widths measured in the last frame, per area (two Animation Timelines of different widths, floating windows).
#define AREA_SLOTS 8
static struct {
    int area;
    int used;
    float group_w[G_COUNT]; // without the group's name
    float head_w;
} s_area[AREA_SLOTS];
static int s_slot;

static int area_slot(int area) {
    int frame = igGetFrameCount(), oldest = 0;
    for (int i = 0; i < AREA_SLOTS; i++) {
        if (s_area[i].used && s_area[i].area == area) {
            s_area[i].used = frame;
            return i;
        }
        if (s_area[i].used < s_area[oldest].used) oldest = i;
    }
    memset(&s_area[oldest], 0, sizeof s_area[oldest]);
    s_area[oldest].area = area;
    s_area[oldest].used = frame;
    return oldest;
}

static bool s_captions = true; // the groups' names (while the whole bar fits in one row)
static bool s_wide = true;     // every group open (the bar fits in one row)
static bool s_first, s_item_first;
static int s_group = -1;

static float caption_w(int g) { return igCalcTextSize(TR(anim_ui_stage_name(g)), NULL, false, -1).x + 6.0f * ui_s(); }

static bool group_open(int g) { return s_wide || g >= G_VIEW || g == anim_ui_stage(); }

static void layout_begin(void) {
    float sc = ui_s(), avail = igGetContentRegionAvail().x, need = s_area[s_slot].head_w, names = 0.0f;
    bool measured = s_area[s_slot].head_w > 0.0f;
    for (int g = 0; g < G_COUNT; g++) {
        if (s_area[s_slot].group_w[g] <= 0.0f) measured = false;
        need += s_area[s_slot].group_w[g] + 8.0f * sc;
        names += caption_w(g);
    }
    s_wide = !measured || need <= avail;
    s_captions = !measured || need + names <= avail;
    s_first = true;
    float row = need + (s_captions ? names : 0.0f);
    if (measured && s_wide && row < avail) igSetCursorPosX(igGetCursorPosX() + floorf((avail - row) * 0.5f));
}

static void group_begin(int g) {
    float sc = ui_s(), w = s_area[s_slot].group_w[g] + (s_captions ? caption_w(g) : 0.0f);
    if (!s_first) {
        igSameLine(0, 8.0f * sc);
        if (s_area[s_slot].group_w[g] > 0.0f && igGetContentRegionAvail().x < w) igNewLine();
    }
    s_first = false;
    s_group = g;
    s_item_first = true;
    igPushID_Int(g);
    ImDrawList_ChannelsSplit(igGetWindowDrawList(), 2);
    ImDrawList_ChannelsSetCurrent(igGetWindowDrawList(), 1);
    igBeginGroup();
    igDummy(V2(5.0f * sc, igGetFrameHeight())); // the color bar
    if (s_captions) {
        igSameLine(0, 2.0f * sc);
        igAlignTextToFramePadding();
        igPushStyleColor_U32(ImGuiCol_Text, theme_with_alpha(group_col(g), 0.95f));
        igTextUnformatted(TR(anim_ui_stage_name(g)), NULL);
        igPopStyleColor(1);
    }
}

static void group_end(void) {
    float sc = ui_s();
    igSameLine(0, 0);
    igDummy(V2(3.0f * sc, igGetFrameHeight()));
    igEndGroup();
    ImVec2_c a = igGetItemRectMin(), b = igGetItemRectMax();
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_ChannelsSetCurrent(dl, 0);
    float r = 4.0f * sc, pad = 1.5f * sc;
    ImU32 col = group_col(s_group);
    bool current = s_group == anim_ui_stage();
    ImDrawList_AddRectFilled(dl, V2(a.x, a.y - pad), V2(b.x, b.y + pad), theme_with_alpha(current ? col : g_theme.text, current ? 0.10f : 0.05f), r, 0);
    ImDrawList_AddRect(dl, V2(a.x, a.y - pad), V2(b.x, b.y + pad), theme_with_alpha(col, current ? 0.75f : 0.22f), r, current ? 1.5f : 1.0f, 0);
    ImDrawList_AddRectFilled(dl, V2(a.x, a.y - pad), V2(a.x + 3.0f * sc, b.y + pad), col, r, ImDrawFlags_RoundCornersLeft);
    ImDrawList_ChannelsMerge(dl);
    s_area[s_slot].group_w[s_group] = b.x - a.x - (s_captions ? caption_w(s_group) : 0.0f);
    igPopID();
    s_group = -1;
}

// Spacing before an item of a group; sub-groups of tools get a thin divider.
static void item_gap(bool divider) {
    float sc = ui_s();
    igSameLine(0, s_item_first ? 4.0f * sc : divider ? 9.0f * sc : 1.0f * sc);
    if (divider && !s_item_first) {
        ImVec2_c p = igGetCursorScreenPos();
        ImDrawList_AddLine(igGetWindowDrawList(), V2(p.x - 5.0f * sc, p.y + 4 * sc), V2(p.x - 5.0f * sc, p.y + igGetFrameHeight() - 4 * sc),
                           theme_with_alpha(g_theme.text_dim, 0.35f), 1.0f);
    }
    s_item_first = false;
}

// A tool of the table as an icon in its group's color; on = a toggle that is on (filled with the color).
static bool tool(App* app, const char* id, bool on, bool enabled, bool divider, const char* note) {
    const AnimUiTool* t = anim_ui_find(id);
    if (!t) return false;
    item_gap(divider);
    float fh = igGetFrameHeight(), w = fh * 1.2f;
    ImVec2_c p = igGetCursorScreenPos();
    igBeginDisabled(!enabled);
    bool r = igInvisibleButton(id, V2(w, fh), 0);
    igEndDisabled();
    bool hov = igIsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled), held = igIsItemActive();
    ImDrawList* dl = igGetWindowDrawList();
    ImU32 col = group_col(s_group);
    float rr = igGetStyle()->FrameRounding;
    if (on) ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + fh), theme_with_alpha(col, held ? 0.6f : hov ? 0.5f : 0.38f), rr, 0);
    else if (enabled && (hov || held)) ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + fh), held ? g_theme.widget_pressed : g_theme.widget_hover, rr, 0);
    ImU32 ic = !enabled ? theme_with_alpha(col, 0.3f) : on ? g_theme.text : col;
    icon_draw_centered(dl, (IconId)t->icon, p.x, p.y, p.x + w, p.y + fh, icon_size(), ic);
    if (t->action >= 0) ui_fav_item_context(app, t->action, TR(t->name));
    ui_anim_tooltip(app, id, note);
    anim_ui_drawn(id, ABAR_ANIM_TIMELINE);
    if (r && enabled) anim_ui_used(id);
    return r && enabled;
}

// A tool of the table as a row of a flyout.
static bool menu_tool(App* app, const char* id, bool enabled) {
    const AnimUiTool* t = anim_ui_find(id);
    if (!t) return false;
    bool r = ui_menu_item((IconId)t->icon, TR(t->name), t->action, false, enabled);
    ui_anim_tooltip(app, id, NULL);
    anim_ui_drawn(id, ABAR_ANIM_TIMELINE);
    if (r) anim_ui_used(id);
    return r;
}

// Opens popup_id under the last item (above it in the lower half of the screen: the timeline usually sits at the bottom).
static void place_popup_at_item(void) {
    ImVec2_c a = igGetItemRectMin(), b = igGetItemRectMax();
    const ImGuiViewport* vp = igGetWindowViewport();
    bool up = a.y > vp->Pos.y + vp->Size.y * 0.5f;
    igSetNextWindowPos(V2(a.x, up ? a.y - 2.0f * ui_s() : b.y + 2.0f * ui_s()), ImGuiCond_Appearing, V2(0.0f, up ? 1.0f : 0.0f));
}

// The group's flyout: a narrow ▾ that opens popup_id with the group's rare tools and settings.
static bool group_menu(const char* popup_id, const char* tip) {
    item_gap(false);
    float fh = igGetFrameHeight(), w = fh * 0.75f;
    ImVec2_c p = igGetCursorScreenPos();
    char id[64];
    snprintf(id, sizeof id, "##%s_btn", popup_id);
    bool r = igInvisibleButton(id, V2(w, fh), 0);
    bool hov = igIsItemHovered(0), open = igIsPopupOpen_Str(popup_id, 0);
    ImDrawList* dl = igGetWindowDrawList();
    if (hov || open) ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + fh), g_theme.widget_hover, igGetStyle()->FrameRounding, 0);
    icon_draw_centered(dl, ICON_DROPDOWN, p.x, p.y, p.x + w, p.y + fh, icon_size() * 0.85f, theme_with_alpha(g_theme.text, 0.75f));
    if (!open) ui_tooltip(tip, -1);
    if (r) igOpenPopup_Str(popup_id, 0);
    place_popup_at_item();
    return igBeginPopup(popup_id, 0);
}

// Rows of a group's menu: a title in the group's color, then "label  [field]" rows.
static void menu_title(IconId icon, const char* title) {
    if (igGetCursorPosY() > igGetStyle()->WindowPadding.y + 1.0f) igSpacing();
    ImVec2_c p = igGetCursorScreenPos();
    float sz = icon_size();
    icon_draw(igGetWindowDrawList(), icon, p.x, p.y + (igGetTextLineHeight() - sz) * 0.5f, sz, group_col(s_group));
    igDummy(V2(sz + 4.0f * ui_s(), igGetTextLineHeight()));
    igSameLine(0, 0);
    igPushStyleColor_U32(ImGuiCol_Text, group_col(s_group));
    igTextUnformatted(title, NULL);
    igPopStyleColor(1);
}

static void menu_label(const char* label) {
    float in = icon_size() + 4.0f * ui_s();
    igIndent(in);
    igAlignTextToFramePadding();
    igTextUnformatted(label, NULL);
    igUnindent(in); // (moves the cursor back: before the SameLine)
    float lw = igGetStyle()->WindowPadding.x + in + igCalcTextSize(label, NULL, false, -1).x + 10.0f * ui_s();
    igSameLine(fmaxf(170.0f * ui_s(), lw), 0);
    igSetNextItemWidth(80.0f * ui_s());
}

static void menu_check(const char* label, bool* v, const char* tip) {
    igIndent(icon_size() + 4.0f * ui_s());
    igCheckbox(label, v);
    igSetItemTooltip("%s", tip);
    igUnindent(icon_size() + 4.0f * ui_s());
}

// "(value)" notes of the tooltips: the setting the tool will use.
static const char* note_with(const char* fmt, double value) {
    static char buf[2][96];
    static int which;
    which ^= 1;
    char v[64];
    snprintf(v, sizeof v, fmt, value);
    snprintf(buf[which], sizeof buf[which], TR("Vai usar: %s"), v);
    return buf[which];
}

// --- The stage chooser and the pie button (the bar's head) -----------------------------------------------------------

static void head(App* app) {
    float sc = ui_s(), fh = igGetFrameHeight();
    igBeginGroup();
    igDummy(V2(0, fh));
    for (int st = 0; st < ASTAGE_WORK_COUNT; st++) {
        igSameLine(0, st ? 1.0f * sc : 0.0f);
        const char* name = TR(anim_ui_stage_name(st));
        ImVec2_c ts = igCalcTextSize(name, NULL, false, -1);
        float w = ts.x + 14.0f * sc;
        ImVec2_c p = igGetCursorScreenPos();
        igPushID_Int(st);
        bool r = igInvisibleButton("##stage", V2(w, fh), 0);
        igPopID();
        bool hov = igIsItemHovered(0), cur = anim_ui_stage() == st;
        ImU32 col = (ImU32)anim_ui_stage_color(st);
        ImDrawFlags corners = st == 0 ? ImDrawFlags_RoundCornersLeft : st == ASTAGE_WORK_COUNT - 1 ? ImDrawFlags_RoundCornersRight : ImDrawFlags_RoundCornersNone;
        ImDrawList* dl = igGetWindowDrawList();
        ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + fh), cur ? theme_with_alpha(col, 0.85f) : hov ? theme_with_alpha(col, 0.3f) : g_theme.widget_dark,
                                 igGetStyle()->FrameRounding, corners);
        ImDrawList_AddText_Vec2(dl, V2(p.x + 7.0f * sc, p.y + (fh - ts.y) * 0.5f), cur ? COL32(20, 20, 20, 255) : col, name, NULL);
        if (r) anim_ui_set_stage(st);
        if (hov && app->prefs.tooltips && igBeginTooltip()) {
            igPushTextWrapPos(igGetFontSize() * 24.0f);
            igPushStyleColor_U32(ImGuiCol_Text, col);
            igTextUnformatted(name, NULL);
            igPopStyleColor(1);
            igTextUnformatted(TR(anim_ui_stage_hint(st)), NULL);
            igTextDisabled("%s", TR("Clique para trabalhar nesta etapa: o grupo dela fica destacado (numa linha estreita, só ele fica aberto) "
                                    "e a barra de status mostra a etapa. Usar uma ferramenta também troca a etapa."));
            igPopTextWrapPos();
            igEndTooltip();
        }
    }
    s_group = -1;
    s_item_first = false;
    if (tool(app, "anim.pie", false, true, true, NULL)) {
        ImVec2_c m = igGetIO_Nil()->MousePos;
        ui_anim_pie_open(app, m.x, m.y);
    }
    igEndGroup();
    s_area[s_slot].head_w = igGetItemRectSize().x;
    s_first = false;
}

// --- The blend slider (Tween Machine / AnimBot's TweenMachine and Blend) ----------------------------------------------------

#define BLEND_RANGE 1.25f // the bar's ends: past 100 % overshoots

void ui_animtl_blend_slider(App* app, int bar) {
    init_state();
    float sc = ui_s(), w = 230.0f * sc, h = igGetFrameHeight();
    ImU32 col = (ImU32)anim_ui_stage_color(ASTAGE_SPLINE);
    if (bar == ABAR_ANIM_TIMELINE) item_gap(false);
    igPushID_Str("blend");
    igSetNextItemWidth(120.0f * sc);
    if (igBeginCombo("##blend_mode", TR(at_blend_name(s_tl.blend_mode)), 0)) {
        for (int m = 0; m < AT_BLEND_COUNT; m++) {
            if (igSelectable_Bool(TR(at_blend_name(m)), m == s_tl.blend_mode, 0, V2(0, 0))) s_tl.blend_mode = m;
            igSetItemTooltip("%s", TR(at_blend_tip(m)));
        }
        igEndCombo();
    }
    igSetItemTooltip("%s", TR(at_blend_tip(s_tl.blend_mode)));
    igSameLine(0, 3.0f * sc);
    ImVec2_c p = igGetCursorScreenPos();
    igInvisibleButton("##blend_bar", V2(w, h), ImGuiButtonFlags_MouseButtonLeft);
    bool hovered = igIsItemHovered(0), active = igIsItemActive();
    anim_ui_drawn("spline.blend", bar);
    ImDrawList* dl = igGetWindowDrawList();
    float cx = p.x + w * 0.5f, half = w * 0.5f, rr = igGetStyle()->FrameRounding;
    ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + h), hovered || active ? g_theme.widget_hover : g_theme.widget_dark, rr, 0);
    // past +-100 %: the overshoot zones, tinted
    float xo = half / BLEND_RANGE;
    ImDrawList_AddRectFilled(dl, p, V2(cx - xo, p.y + h), theme_with_alpha(col, 0.12f), rr, ImDrawFlags_RoundCornersLeft);
    ImDrawList_AddRectFilled(dl, V2(cx + xo, p.y), V2(p.x + w, p.y + h), theme_with_alpha(col, 0.12f), rr, ImDrawFlags_RoundCornersRight);
    static const float ticks[] = { -1.0f, -0.75f, -0.5f, -0.25f, 0.0f, 0.25f, 0.5f, 0.75f, 1.0f };
    for (int i = 0; i < (int)(sizeof ticks / sizeof ticks[0]); i++) {
        bool major = fabsf(ticks[i]) == 1.0f || ticks[i] == 0.0f;
        float x = cx + ticks[i] / BLEND_RANGE * half, th = major ? 0.5f : 0.18f;
        ImDrawList_AddLine(dl, V2(x, p.y + h * (1.0f - th)), V2(x, p.y + h), theme_with_alpha(major ? col : g_theme.text_dim, major ? 0.8f : 0.5f), 1.0f);
    }
    ImGuiIO* io = igGetIO_Nil();
    float f = (io->MousePos.x - cx) / half * BLEND_RANGE;
    if (f < -BLEND_RANGE) f = -BLEND_RANGE;
    if (f > BLEND_RANGE) f = BLEND_RANGE;
    if (io->KeyCtrl) f = roundf(f * 10.0f) / 10.0f; // 10 % steps
    if (igIsItemActivated()) {
        s_tl.blend_cancelled = false;
        ui_anim_hud_typed_clear();
        app_animtl_blend_begin(app);
        anim_ui_used("spline.blend");
    }
    if (active && app_animtl_blend_active(app)) {
        ui_anim_hud_type_keys(); // a number typed while dragging: the exact value
        float pc;
        if (anim_ui_typed_percent(ui_anim_hud_typed(), &pc)) f = pc / 100.0f;
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false)) {
            app_animtl_blend_end(app, false);
            s_tl.blend_cancelled = true;
        } else if (f != s_tl.blend_factor || igIsItemActivated()) {
            s_tl.blend_factor = f;
            app_animtl_blend_update(app, s_tl.blend_mode, f);
        }
        float hx = cx + fmaxf(-BLEND_RANGE, fminf(BLEND_RANGE, s_tl.blend_factor)) / BLEND_RANGE * half;
        ImDrawList_AddRectFilled(dl, V2(fminf(cx, hx), p.y + 2 * sc), V2(fmaxf(cx, hx), p.y + h - 2 * sc), theme_with_alpha(col, 0.8f), 2 * sc, 0);
        ImDrawList_AddLine(dl, V2(hx, p.y), V2(hx, p.y + h), COL32(255, 255, 255, 255), 2.0f * sc);
        char t[32];
        snprintf(t, sizeof t, "%+.0f%%", s_tl.blend_factor * 100.0f);
        ImVec2_c ts = igCalcTextSize(t, NULL, false, -1);
        ImDrawList_AddText_Vec2(dl, V2(cx - ts.x * 0.5f, p.y + (h - ts.y) * 0.5f), g_theme.text, t, NULL);
        if (!s_tl.blend_cancelled)
            hud_over_view(app, p.x, p.y - 200.0f * sc, w, 200.0f * sc, TR("Mistura"), TR(at_blend_name(s_tl.blend_mode)), s_tl.blend_factor);
    }
    if (igIsItemDeactivated()) {
        if (!s_tl.blend_cancelled) app_animtl_blend_end(app, true);
        ui_anim_hud_typed_clear();
    }
    if (!active) { // "◂ drag ▸"
        const char* mid = TR("arraste");
        ImVec2_c ts = igCalcTextSize(mid, NULL, false, -1);
        float ty = p.y + (h - ts.y) * 0.5f, cy = p.y + h * 0.5f, a = 3.0f * sc, gap = 8.0f * sc;
        ImU32 tc = theme_with_alpha(g_theme.text, hovered ? 0.8f : 0.55f);
        ImDrawList_AddText_Vec2(dl, V2(cx - ts.x * 0.5f, ty), tc, mid, NULL);
        float l = cx - ts.x * 0.5f - gap, r = cx + ts.x * 0.5f + gap;
        ImDrawList_AddTriangleFilled(dl, V2(l - a, cy), V2(l + a * 0.6f, cy - a), V2(l + a * 0.6f, cy + a), tc);
        ImDrawList_AddTriangleFilled(dl, V2(r + a, cy), V2(r - a * 0.6f, cy - a), V2(r - a * 0.6f, cy + a), tc);
    }
    if (hovered && !active) {
        ui_anim_tooltip(app, "spline.blend", NULL);
        if (igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) igOpenPopup_Str("##blend_exact", 0);
    }
    place_popup_at_item();
    if (igBeginPopup("##blend_exact", 0)) {
        igTextUnformatted(TR(at_blend_name(s_tl.blend_mode)), NULL);
        igSetNextItemWidth(110.0f * sc);
        if (igIsWindowAppearing()) igSetKeyboardFocusHere(0);
        bool go = igInputFloat("##exact", &s_tl.blend_exact, 5.0f, 25.0f, "%.1f%%", ImGuiInputTextFlags_EnterReturnsTrue);
        igSameLine(0, 4.0f * sc);
        go |= ui_button(TR("Aplicar"), ICON_CHECK, 0);
        if (go) {
            app_animtl_blend_step(app, s_tl.blend_mode, s_tl.blend_exact / 100.0f);
            anim_ui_used("spline.blend");
            igCloseCurrentPopup();
        }
        igTextDisabled("%s", TR("Valor exato em %: 0 = no meio (tween), 100 = a próxima key, -100 = a anterior; passa de 100 para exagerar"));
        igEndPopup();
    }
    igPopID();
}

// --- Key colors (the keyframe types) ---------------------------------------------------------------------------------------

static const ImU32 k_key_col[KEYTYPE_COUNT] = { COL32(232, 232, 232, 255), COL32(179, 219, 232, 255), COL32(92, 86, 86, 255),
                                                COL32(232, 179, 204, 255), COL32(148, 229, 117, 255), COL32(88, 88, 88, 255) };

static void key_color_button(App* app, const char* id, int t, bool divider) {
    item_gap(divider);
    float h = igGetFrameHeight(), w = h * 0.95f;
    ImVec2_c p = igGetCursorScreenPos();
    bool r = igInvisibleButton(id, V2(w, h), 0);
    bool hov = igIsItemHovered(0);
    ImDrawList* dl = igGetWindowDrawList();
    if (hov) ImDrawList_AddRectFilled(dl, p, V2(p.x + w, p.y + h), g_theme.widget_hover, igGetStyle()->FrameRounding, 0);
    float cx = p.x + w * 0.5f, cy = p.y + h * 0.5f, r0 = h * (t == KEYTYPE_EXTREME ? 0.34f : t == KEYTYPE_BREAKDOWN || t == KEYTYPE_JITTER ? 0.24f : 0.29f);
    ImDrawList_AddQuadFilled(dl, V2(cx, cy - r0), V2(cx + r0, cy), V2(cx, cy + r0), V2(cx - r0, cy), k_key_col[t]);
    ImDrawList_AddQuad(dl, V2(cx, cy - r0), V2(cx + r0, cy), V2(cx, cy + r0), V2(cx - r0, cy), COL32(0, 0, 0, 220), 1.0f);
    if (r) {
        if (igGetIO_Nil()->KeyShift) app_animtl_select_key_type(app, t, igGetIO_Nil()->KeyCtrl);
        else app_animtl_key_type(app, t);
        anim_ui_used(id);
    }
    ui_anim_tooltip(app, id, NULL);
    anim_ui_drawn(id, ABAR_ANIM_TIMELINE);
}

// --- The groups ------------------------------------------------------------------------------------------------------------

static int pose_object(App* app) {
    Scene* s = &app->scene;
    int o = app->mode == MODE_POSE && app->edit_object >= 0 ? app->edit_object : s->active;
    return o >= 0 && o < s->object_count ? o : -1;
}

static void group_block(App* app) {
    bool pose = app->mode == MODE_POSE;
    group_begin(G_BLOCK);
    if (!posemotion_enabled()) {
        if (tool(app, "block.char_tools", false, true, false, NULL)) igOpenPopup_Str("##char_tools_ask", 0);
    } else {
        bool on = ui_posedrag_switch(), ok = ui_posedrag_available(app);
        if (tool(app, "block.pose_drag", on, ok || on, false, ok ? NULL : TR("Entre no Modo Pose de um personagem para usar.")))
            ui_posedrag_set_on(app, !on);
    }
    if (igBeginPopup("##char_tools_ask", 0)) {
        igPushTextWrapPos(igGetFontSize() * 24.0f);
        menu_title(ICON_ARMATURE, TR("Ferramentas de personagem"));
        igTextUnformatted(TR("Liga a pose por arrasto (aba Pose por arrasto, N), as travas no tempo, o Motion Check, o mapeador de rig "
                             "e o retarget. Elas gravam keys comuns; as keys e curvas que você já tem não mudam."),
                          NULL);
        igTextDisabled("%s", TR("Desligar depois: o menu ▾ do Bloquear ou Preferências > Animação."));
        igPopTextWrapPos();
        if (ui_button(TR("Ligar"), ICON_CHECK, 0)) {
            app->prefs.pose_tools = true;
            app_prefs_changed(app);
            app_set_status(app, "%s", TR("Ferramentas de personagem ligadas"));
            igCloseCurrentPopup();
        }
        igSameLine(0, 6.0f * ui_s());
        if (ui_button(TR("Agora não"), ICON_NONE, 0)) igCloseCurrentPopup();
        igEndPopup();
    }
    if (tool(app, "block.pose_copy", false, pose, true, NULL)) app_pose_copy(app);
    if (tool(app, "block.pose_paste", false, pose, false, NULL)) app_pose_paste(app, false);
    if (tool(app, "block.pose_paste_mirror", false, pose, false, NULL)) app_pose_paste(app, true);
    if (tool(app, "block.poselib", false, true, false, NULL)) app_float_open(app, ED_POSELIB, NULL, NULL);
    key_color_button(app, "block.key_keyframe", KEYTYPE_KEYFRAME, true);
    key_color_button(app, "block.key_breakdown", KEYTYPE_BREAKDOWN, false);
    key_color_button(app, "block.key_extreme", KEYTYPE_EXTREME, false);
    if (group_menu("##block_menu", TR("Mais do Bloquear"))) {
        menu_title(ICON_AN_KT_KEYFRAME, TR("Tipo de key"));
        if (menu_tool(app, "block.key_hold", true)) app_animtl_key_type(app, KEYTYPE_MOVING_HOLD);
        if (menu_tool(app, "block.key_jitter", true)) app_animtl_key_type(app, KEYTYPE_JITTER);
        menu_title(ICON_ATL_STEPS, TR("Keys a cada N quadros"));
        if (menu_tool(app, "block.steps", true)) app_animtl_bake_steps(app, s_tl.steps, s_tl.stepped);
        menu_label(TR("N (quadros)"));
        igDragInt("##steps", &s_tl.steps, 0.1f, 1, 24, "%d", ImGuiSliderFlags_AlwaysClamp);
        igSetItemTooltip("%s", TR("De quantos em quantos quadros"));
        menu_check(TR("Degraus (blocking)"), &s_tl.stepped, TR("As keys novas ficam constantes (blocking)"));
        menu_title(ICON_AN_MIRROR_ANIM, TR("Espelhar"));
        {
            int o = pose_object(app);
            int act = o >= 0 ? app->scene.objects[o].layer_action[app->scene.layer_active] : -1;
            if (menu_tool(app, "block.mirror_anim", scene_action_c(&app->scene, act) != NULL)) ui_mirror_anim_request(app, act);
        }
        if (posemotion_enabled()) {
            igSeparator();
            if (ui_menu_item(ICON_ARMATURE, TR("Desligar as ferramentas de personagem"), -1, false, true)) {
                app->prefs.pose_tools = false;
                app_prefs_changed(app);
            }
        }
        igEndPopup();
    }
    group_end();
}

static void group_spline(App* app) {
    static const int interps[3] = { INTERP_CONSTANT, INTERP_LINEAR, INTERP_BEZIER };
    static const char* const interp_label[3] = { N_("Constante"), N_("Linear"), N_("Bézier") };
    static const char* const interp_tip[3] = { N_("Degraus: a pose fica até a próxima key (blocking)"),
                                               N_("Reta entre as keys: velocidade constante"),
                                               N_("Curva suave entre as keys (spline), com as tangentes") };
    static const char* const handle_label[HANDLE_COUNT] = { N_("Automática travada"), N_("Automática"), N_("Vetor"), N_("Alinhada"),
                                                            N_("Livre"), N_("Plateau") };
    group_begin(G_SPLINE);
    ui_animtl_blend_slider(app, ABAR_ANIM_TIMELINE);
    if (tool(app, "spline.interp", false, true, true, NULL)) igOpenPopup_Str("##interp_pop", 0);
    place_popup_at_item();
    if (igBeginPopup("##interp_pop", 0)) {
        menu_title(ICON_AN_IP_BEZIER, TR("Interpolação"));
        for (int i = 0; i < 3; i++) {
            if (ui_menu_item(ICON_NONE, TR(interp_label[i]), -1, false, true)) app_animtl_interp(app, interps[i]);
            igSetItemTooltip("%s", TR(interp_tip[i]));
        }
        igEndPopup();
    }
    if (tool(app, "spline.handles", false, true, false, NULL)) igOpenPopup_Str("##handles_pop", 0);
    place_popup_at_item();
    if (igBeginPopup("##handles_pop", 0)) {
        menu_title(ICON_AN_HD_AUTO_CLAMPED, TR("Tangentes"));
        for (int i = 0; i < HANDLE_COUNT; i++)
            if (ui_menu_item(ICON_NONE, TR(handle_label[i]), -1, false, true)) app_animtl_handles(app, i);
        igEndPopup();
    }
    if (tool(app, "spline.smart_key", false, true, true, NULL)) app_animtl_smart_key(app);
    if (tool(app, "spline.overlap", false, true, false, note_with(TR("%+.0f quadro(s) por osso"), s_tl.overlap))) app_animtl_overlap(app, s_tl.overlap);
    if (tool(app, "spline.stagger", false, true, false, note_with(TR("%+.0f quadro(s) por alvo"), s_tl.stagger)))
        app_animtl_stagger(app, s_tl.stagger, s_tl.wrap);
    if (group_menu("##spline_menu", TR("Mais do Spline"))) {
        menu_title(ICON_ATL_INB_ADD, TR("Intervalo"));
        if (menu_tool(app, "spline.inb_add", true)) app_animtl_inbetween(app, s_tl.inbetween);
        if (menu_tool(app, "spline.inb_remove", true)) app_animtl_inbetween(app, -s_tl.inbetween);
        menu_label(TR("Quadros"));
        igDragInt("##inbetween", &s_tl.inbetween, 0.1f, 1, 100, "%d", ImGuiSliderFlags_AlwaysClamp);
        menu_title(ICON_ATL_OVERLAP, TR("Overlap"));
        menu_label(TR("Quadros por osso"));
        igDragFloat("##overlap", &s_tl.overlap, 0.1f, -50.0f, 50.0f, "%+.0f", ImGuiSliderFlags_AlwaysClamp);
        igSetItemTooltip("%s", TR("Quadros de atraso por osso da cadeia"));
        menu_title(ICON_ATL_STAGGER, TR("Escalonar"));
        menu_label(TR("Quadros por alvo"));
        igDragFloat("##stagger", &s_tl.stagger, 0.1f, -100.0f, 100.0f, "%+.0f", ImGuiSliderFlags_AlwaysClamp);
        igSetItemTooltip("%s", TR("Quadros entre um alvo e o seguinte"));
        menu_check(TR("Ciclo"), &s_tl.wrap, TR("Em actions cíclicas as keys dão a volta dentro do ciclo"));
        igEndPopup();
    }
    group_end();
}

static void group_polish(App* app) {
    float sc = ui_s();
    group_begin(G_POLISH);
    const char* nn = note_with(TR("%.0f quadro(s)"), s_tl.nudge);
    if (tool(app, "polish.nudge_l", false, true, false, nn)) app_animtl_nudge(app, -s_tl.nudge);
    item_gap(false);
    igSetNextItemWidth(34.0f * sc);
    igDragFloat("##nudge", &s_tl.nudge, 0.1f, 1.0f, 100.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
    igSetItemTooltip("%s", TR("Quadros de cada empurrão"));
    if (tool(app, "polish.nudge_r", false, true, false, nn)) app_animtl_nudge(app, s_tl.nudge);
    if (tool(app, "polish.reduce", false, true, true, note_with("%.2f%%", s_tl.reduce))) app_animtl_reduce(app, s_tl.reduce / 100.0f, s_tl.reduce_sel);
    if (tool(app, "polish.smooth", false, true, false, note_with("%.0f%%", s_tl.smooth * 100.0f))) app_animtl_smooth(app, s_tl.smooth);
    if (tool(app, "polish.retime", false, true, false, note_with("%+.0f", s_tl.retime))) app_animtl_retime(app, s_tl.retime, s_tl.ripple);
    if (posemotion_enabled()) {
        int o = pose_object(app);
        bool arm = o >= 0 && app->scene.objects[o].type == OBJ_ARMATURE;
        if (tool(app, "polish.motion_check", false, arm, true, arm ? NULL : TR("Selecione um personagem (armature) para conferir."))) {
            int n = ui_motion_check_run(app, o);
            if (n >= 0) igOpenPopup_Str("##mc_pop", 0);
            else app_set_status(app, "%s", TR("Nada para conferir: o personagem precisa da definição de personagem"));
        }
        place_popup_at_item();
        if (igBeginPopup("##mc_pop", 0)) {
            int n = ui_motion_check_count();
            menu_title(ICON_CHECK, TR("Motion Check"));
            if (!n) igTextUnformatted(TR("Nenhum problema no intervalo."), NULL);
            for (int i = 0; i < n && i < 40; i++) {
                char line[192];
                motion_check_text(ui_motion_check_issue(i), line, sizeof line);
                igPushID_Int(i);
                if (igSelectable_Bool(line, false, ImGuiSelectableFlags_NoAutoClosePopups, V2(0, 0))) ui_motion_check_goto(app, i);
                igSetItemTooltip("%s", TR("Clique: vai ao pior quadro e seleciona o osso"));
                igSameLine(0, 8.0f * sc);
                if (igSmallButton(TR("Corrigir"))) ui_motion_check_fix(app, i);
                igPopID();
            }
            if (n > 1 && ui_button(TR("Corrigir todos"), ICON_CHECK, 0)) ui_motion_check_fix_all(app);
            igEndPopup();
        }
    }
    if (group_menu("##polish_menu", TR("Mais do Polir"))) {
        menu_title(ICON_ATL_EULER, TR("Rotações"));
        if (menu_tool(app, "polish.euler", true)) app_animtl_euler_filter(app);
        menu_title(ICON_ATL_NUDGE_R, TR("Empurrar"));
        menu_label(TR("Quadros"));
        igDragFloat("##nudge_m", &s_tl.nudge, 0.1f, 1.0f, 100.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
        menu_title(ICON_ATL_REDUCE, TR("Redutor de keys"));
        menu_label(TR("Tolerância"));
        igDragFloat("##reduce_m", &s_tl.reduce, 0.05f, 0.01f, 50.0f, "%.2f%%", ImGuiSliderFlags_AlwaysClamp);
        igSetItemTooltip("%s", TR("Tolerância do redutor (porcentagem da faixa de cada curva)"));
        menu_check(TR("Só keys selecionadas"), &s_tl.reduce_sel, TR("O redutor só tira keys selecionadas"));
        menu_title(ICON_MT_SMOOTH, TR("Suavizar keys"));
        menu_label(TR("Força"));
        igSliderFloat("##smooth", &s_tl.smooth, 0.05f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        menu_title(ICON_ATL_RETIME, TR("Retime"));
        menu_label(TR("Quadros"));
        igDragFloat("##retime", &s_tl.retime, 0.1f, -500.0f, 500.0f, "%+.0f", ImGuiSliderFlags_AlwaysClamp);
        igSetItemTooltip("%s", TR("Quadros somados à faixa selecionada"));
        menu_check(TR("Empurrar o resto"), &s_tl.ripple, TR("As keys depois da faixa acompanham (ripple)"));
        igEndPopup();
    }
    group_end();
}

static void space_tools(App* app); // AN-C: spaces and world transforms (below)

static void group_view(App* app) {
    group_begin(G_VIEW);
    if (tool(app, "view.onion", app->onion_on, true, false, NULL)) app->onion_on = !app->onion_on;
    if (tool(app, "view.paths", app->paths_on, true, false, NULL)) app->paths_on = !app->paths_on;
    // AN-D: the drawing over the view, the arc tracker, the spacing chart and the physics help (ui_anim_visual.c)
    if (tool(app, "view.drawover", ui_av_draw_armed(app), true, true, NULL)) ui_av_draw_arm(app, !ui_av_draw_armed(app));
    if (tool(app, "view.arc", ui_av_arc_on(), true, false, NULL)) ui_av_arc_set(app, !ui_av_arc_on(), -1, -1);
    if (tool(app, "view.spacing", *ui_av_spacing_open(), true, false, NULL)) *ui_av_spacing_open() = !*ui_av_spacing_open();
    if (tool(app, "view.physics", *ui_av_physics_on(), true, false, NULL)) *ui_av_physics_on() = !*ui_av_physics_on();
    if (tool(app, "view.pivot", app_animtl_temp_pivot_on(app), true, false, NULL)) app_animtl_temp_pivot(app);
    if (group_menu("##view_menu", TR("Locators"))) {
        menu_title(ICON_AN_LOCATOR, TR("Locators"));
        if (menu_tool(app, "view.locator", true)) app_animtl_locator(app, false);
        if (menu_tool(app, "view.aim", true)) app_animtl_locator(app, true);
        if (menu_tool(app, "view.loc_bake", app_animtl_has_locator(app))) app_animtl_locator_bake(app);
        igEndPopup();
    }
    space_tools(app); // AN-C: switch, temporary space, world copy / paste, sticky, smart bake, keying groups
    group_end();
}

static void group_review(App* app) {
    group_begin(G_REVIEW);
    if (tool(app, "review.marker", false, true, false, NULL)) app_animtl_marker_add(app, false);
    if (tool(app, "review.marker_char", false, true, false, NULL)) app_animtl_marker_add(app, true);
    if (tool(app, "review.marker_filter", s_tl.character_markers, true, false, NULL)) s_tl.character_markers = !s_tl.character_markers;
    if (tool(app, "review.playblast", false, true, true, NULL)) app->playblast_dialog = true;
    group_end();
}

// --- Space: the spaces and world-transform tools (anim_space.h, app_animspace.c) -----------------------------------------------

static char s_kg_name[64];

static bool hidden_helper(const char* name) { return strncmp(name, "LOC_", 4) == 0 || strcmp(name, AS_WORLD_EMPTY) == 0; }

// The spaces of the control, the active one checked; a click switches over the range keeping the world pose.
static void space_list_menu(App* app) {
    int o, b;
    if (!app_animspace_target(app, &o, &b)) {
        igTextDisabled("%s", TR("Selecione um controle (osso ativo no Modo Pose) ou um objeto"));
        return;
    }
    Scene* s = &app->scene;
    AsSpace list[24];
    int n = as_space_list(s, o, b, list, 24), cur = as_space_active(s, o, b, list, n);
    char t[160];
    snprintf(t, sizeof t, TR("Espaço de %s"), app_animspace_target_name(app));
    menu_title(ICON_AN_SPACE_SWITCH, t);
    AsRange r = app_animspace_range(app);
    igTextDisabled(TR("Quadros %d a %d; a pose no mundo não muda (keys compensadas)"), r.start, r.end);
    for (int i = 0; i < n; i++) {
        igPushID_Int(i);
        if (igMenuItem_Bool(list[i].label, NULL, i == cur, true)) app_animspace_switch(app, &list[i]);
        igPopID();
    }
    int so, sb;
    if (app_animspace_other(app, &so, &sb)) {
        AsSpace sp = as_space_toward(s, o, so, sb);
        char l[160];
        snprintf(l, sizeof l, TR("Controle selecionado: %s"), sp.label);
        snprintf(sp.label, sizeof sp.label, "%s", l);
        if (igMenuItem_Bool(l, NULL, false, true)) app_animspace_switch(app, &sp);
    }
    if (igBeginMenu(TR("Objeto"), true)) {
        for (int i = 0; i < s->object_count; i++) {
            if (i == o || hidden_helper(s->objects[i].name)) continue;
            igPushID_Int(i);
            if (igMenuItem_Bool(s->objects[i].name, NULL, false, true)) {
                AsSpace sp = as_space_toward(s, o, i, -1);
                app_animspace_switch(app, &sp);
            }
            igPopID();
        }
        igEndMenu();
    }
}

static void keying_groups_menu(App* app) {
    Scene* s = &app->scene;
    menu_title(ICON_AN_KEYING_GROUP, TR("Grupos de keys"));
    igTextDisabled("%s", TR("Uma key em um membro (I ou autokey) põe key em todos os membros"));
    int shown = 0;
    for (int g = 0; g < channel_set_count(s); g++) {
        ChannelSet* cs = channel_set_get(s, g);
        if (!cs || cs->kind != CHSET_KEYING_GROUP) continue;
        shown++;
        igPushID_Int(g);
        igAlignTextToFramePadding();
        igText("%s (%d)", cs->name, cs->count);
        igSameLine(0, 8.0f * ui_s());
        if (igSmallButton(TR("Key"))) app_keying_group_key(app, g);
        igSetItemTooltip("%s", TR("Key agora em todos os membros"));
        igSameLine(0, 4.0f * ui_s());
        if (igSmallButton(TR("Selecionar"))) channel_set_select_controls(s, g, false);
        igSameLine(0, 4.0f * ui_s());
        bool removed = igSmallButton("x");
        igSetItemTooltip("%s", TR("Apagar o grupo (as keys ficam)"));
        igPopID();
        if (removed) {
            channel_set_remove(s, g);
            undo_push(app, N_("Apagar grupo de keys"));
            break;
        }
    }
    if (!shown) igTextDisabled("%s", TR("Nenhum grupo ainda"));
    igSeparator();
    igSetNextItemWidth(170.0f * ui_s());
    igInputTextWithHint("##kgname", TR("Nome (ex. Braço esquerdo IK)"), s_kg_name, sizeof s_kg_name, 0, NULL, NULL);
    igSameLine(0, 4.0f * ui_s());
    if (igButton(TR("Novo com a seleção"), V2(0, 0)) && app_keying_group_new(app, s_kg_name) >= 0) s_kg_name[0] = '\0';
    igSetItemTooltip("%s", TR("Os controles selecionados viram um grupo de keys"));
}

static void space_tools(App* app) {
    AnimSpaceSettings* st = app_animspace_settings();
    int o = -1, b = -1;
    bool target = app_animspace_target(app, &o, &b);
    if (tool(app, "space.switch", false, target, true, NULL)) igOpenPopup_Str("##an_space_list", 0);
    if (igBeginPopup("##an_space_list", 0)) {
        space_list_menu(app);
        igEndPopup();
    }
    bool temp_on = target && app_animspace_temp_on(app);
    if (tool(app, "space.temp", temp_on, target, false,
             temp_on ? TR("Ligado: clique para assar o movimento de volta no controle e apagar o locator.") : NULL))
        app_animspace_temp(app);
    if (tool(app, "space.copy", false, target, false, NULL)) app_animspace_copy(app);
    bool clip = target && app_animspace_has_clip();
    if (tool(app, "space.paste", false, clip, false, NULL)) app_animspace_paste(app, false);
    if (clip && igIsItemHovered(0)) app_animspace_preview(app, AS_PREVIEW_PASTE);
    if (tool(app, "space.paste_mirror", false, clip, false, NULL)) app_animspace_paste(app, true);
    if (clip && igIsItemHovered(0)) app_animspace_preview(app, AS_PREVIEW_PASTE_MIRROR);
    if (tool(app, "space.sticky", false, target, false, note_with(TR("Entrada e saída de %.0f quadros"), (double)st->ease_in)))
        app_animspace_sticky(app);
    if (target && igIsItemHovered(0)) app_animspace_preview(app, AS_PREVIEW_STICKY);
    if (tool(app, "space.smart_bake", false, target && as_has_bakeable(&app->scene, o, b), false, NULL)) app_animspace_smart_bake(app);
    if (tool(app, "space.keying", false, true, false, NULL)) igOpenPopup_Str("##an_keying_list", 0);
    if (igBeginPopup("##an_keying_list", 0)) {
        keying_groups_menu(app);
        igEndPopup();
    }
    if (group_menu("##space_opts", TR("Opções do espaço e do mundo"))) {
        static const char* ranges[AS_RANGE_COUNT] = { N_("Do quadro atual ao fim"), N_("Intervalo de reprodução"),
                                                      N_("Só o quadro atual"), N_("Personalizado") };
        const char* rl[AS_RANGE_COUNT];
        for (int i = 0; i < AS_RANGE_COUNT; i++) rl[i] = TR(ranges[i]);
        const char* fl[AS_FRAMES_COUNT];
        for (int i = 0; i < AS_FRAMES_COUNT; i++) fl[i] = TR(as_frames_name(i));
        menu_title(ICON_AN_SPACE_SWITCH, TR("Intervalo"));
        menu_label(TR("Quadros"));
        igSetNextItemWidth(170.0f * ui_s());
        igCombo_Str_arr("##as_range", &st->range, rl, AS_RANGE_COUNT, -1);
        if (st->range == AS_RANGE_CUSTOM) {
            menu_label(TR("De / até"));
            igSetNextItemWidth(120.0f * ui_s());
            int se[2] = { st->start, st->end };
            if (igDragInt2("##as_se", se, 0.2f, -100000, 100000, "%d", 0)) st->start = se[0], st->end = se[1];
        }
        menu_label(TR("Keys"));
        igSetNextItemWidth(170.0f * ui_s());
        igCombo_Str_arr("##as_frames", &st->frames, fl, AS_FRAMES_COUNT, -1);
        igSetItemTooltip("%s", TR("Todo quadro: exato em cada quadro; só nas keys: mantém o espaçamento das keys; a cada N: keys a cada N quadros"));
        if (st->frames == AS_FRAMES_STEP) {
            menu_label(TR("N (quadros)"));
            igDragInt("##as_step", &st->step, 0.1f, 1, 48, "%d", ImGuiSliderFlags_AlwaysClamp);
        }
        menu_title(ICON_AN_STICKY, TR("Travar no mundo"));
        menu_label(TR("Entrada (quadros)"));
        igDragInt("##as_ein", &st->ease_in, 0.1f, 0, 100, "%d", ImGuiSliderFlags_AlwaysClamp);
        menu_label(TR("Saída (quadros)"));
        igDragInt("##as_eout", &st->ease_out, 0.1f, 0, 100, "%d", ImGuiSliderFlags_AlwaysClamp);
        menu_check(TR("Travar a rotação também"), &st->sticky_rotation, TR("Desligado: só o lugar fica; a rotação segue a animação"));
        menu_title(ICON_AN_COPY_WORLD, TR("Copiar e colar no mundo"));
        menu_check(TR("Copiar o intervalo inteiro"), &st->copy_range,
                   TR("Copia quadro a quadro o intervalo (colar repete o movimento a partir do início do intervalo)"));
        menu_title(ICON_AN_TEMP_SPACE, TR("Espaço temporário"));
        menu_check(TR("Locator no outro controle selecionado"), &st->temp_in_selected,
                   TR("O locator segue o outro controle selecionado (ex. a mão no espaço da cabeça) em vez do mundo"));
        igEndPopup();
    }
}

// --- The toolbar -------------------------------------------------------------------------------------------------------------

void ui_animtl_toolbar(App* app) {
    init_state();
    float sc = ui_s();
    s_slot = area_slot(ui_current_area());
    igPushStyleVar_Vec2(ImGuiStyleVar_ItemSpacing, V2(4.0f * sc, 5.0f * sc));
    igDummy(V2(0, 1.0f * sc));
    layout_begin();
    head(app);
    for (int g = 0; g < G_COUNT; g++) {
        if (!group_open(g)) continue;
        switch (g) {
        case G_BLOCK: group_block(app); break;
        case G_SPLINE: group_spline(app); break;
        case G_POLISH: group_polish(app); break;
        case G_VIEW: group_view(app); break;
        default: group_review(app); break;
        }
    }
    igPopStyleVar(1);
    // the timeline's keys after the toolbar
    igDummy(V2(0, 1.0f * sc));
}

// --- Playblast window -----------------------------------------------------------------------------------------------------

void ui_playblast_menu_item(App* app) {
    if (ui_menu_item(ICON_PLAYBLAST, TR("Playblast..."), -1, false, !app_playblast_running(app))) app->playblast_dialog = true;
}

void ui_playblast_window(App* app) {
    float sc = app->ui_scale;
    if (app_playblast_running(app)) { // progress at the bottom center, with Cancel
        ImGuiViewport* vp = igGetMainViewport();
        igSetNextWindowPos(V2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y - 90 * sc), ImGuiCond_Always,
                           V2(0.5f, 1.0f));
        igBegin("##playblast_progress", NULL,
                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                    ImGuiWindowFlags_NoFocusOnAppearing);
        char t[96];
        snprintf(t, sizeof t, TR("Playblast: quadro %d (%.0f%%)"), app->scene.frame_current, app_playblast_progress(app) * 100.0f);
        igTextUnformatted(t, NULL);
        igProgressBar(app_playblast_progress(app), V2(260 * sc, 0), "");
        if (ui_button(TR("Cancelar (Esc)"), ICON_CLOSE, 0)) app_playblast_cancel(app);
        igEnd();
        return;
    }
    if (!app->playblast_dialog) return;
    PlayblastSettings* p = &app->playblast;
    ImGuiViewport* vp = igGetMainViewport();
    igSetNextWindowPos(V2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.4f), ImGuiCond_Appearing,
                       V2(0.5f, 0.5f));
    bool open = true;
    if (igBegin(TR_ID("Playblast"), &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse)) {
        static const char* formats[PB_FORMAT_COUNT] = { N_("O da aba Saída"), N_("Vídeo (MPEG-4 H.264)"), N_("Imagens PNG") };
        const char* fl[PB_FORMAT_COUNT] = { TR(formats[0]), TR(formats[1]), TR(formats[2]) };
        igSetNextItemWidth(200 * sc);
        igCombo_Str_arr(TR("Formato"), &p->format, fl, PB_FORMAT_COUNT, -1);
        igCheckbox(TR("Pela câmera da cena"), &p->camera);
        igSetItemTooltip("%s", TR("Sem câmera (ou desligado) grava a vista 3D como está"));
        igSetNextItemWidth(200 * sc);
        igSliderInt(TR("Resolução %"), &p->percent, 10, 100, "%d%%", 0);
        igCheckbox(TR("Intervalo de prévia (quando ligado)"), &p->preview);
        igCheckbox(TR("Abrir ao terminar"), &p->open_after);
        ui_av_playblast_option(app); // AN-D: the 2D drawings over the frames
        const Scene* s = &app->scene;
        char dir[TL_PATH_MAX], path[TL_PATH_MAX];
        app_output_base_dir(app, dir, sizeof dir);
        bool video = p->format == PB_FORMAT_VIDEO || (p->format == PB_FORMAT_OUTPUT && imf_is_video(s->render.out.file_format));
        int a = p->preview && s->use_preview ? s->preview_start : s->frame_start;
        int b = p->preview && s->use_preview ? s->preview_end : s->frame_end;
        if (video) output_movie_path(&s->render.out, dir, a, b, video_extension(imf_is_video(s->render.out.file_format) ? s->render.out.video_container : VID_MPEG4), path, sizeof path);
        else output_frame_path(&s->render.out, dir, a, path, sizeof path);
        igSeparator();
        igTextDisabled(TR("Quadros %d a %d em:"), a, b);
        igTextDisabled("%s", path);
        igTextDisabled("%s", TR("Sem overlays nem gizmos; a vista Renderizada grava como Prévia do material"));
        igSeparator();
        if (ui_button(TR("Gravar playblast"), ICON_PLAYBLAST, 0)) {
            app->playblast_dialog = false;
            app_playblast_start(app);
        }
        igSameLine(0, 6 * sc);
        if (ui_button(TR("Cancelar"), ICON_NONE, 0)) app->playblast_dialog = false;
    }
    igEnd();
    if (!open) app->playblast_dialog = false;
}

// --- The previews of the space tools: the result's trail in the 3D view while a tool's button is hovered ------------------------

void ui_animspace_draw(App* app, ImDrawList* dl) {
    int n = 0, tool_id = 0;
    const vec3* p = app_animspace_preview_points(&n, &tool_id);
    if (!p || n <= 0) return;
    View3D* v = &app->view;
    float sc = app->ui_scale, px = 0, py = 0;
    ImU32 col = (ImU32)anim_ui_stage_color(ASTAGE_VIEW), halo = COL32(0, 0, 0, 150);
    bool have = false;
    for (int i = 0; i < n; i++) {
        float x, y;
        if (!view3d_project(v, p[i], &x, &y)) {
            have = false;
            continue;
        }
        if (have) {
            ImDrawList_AddLine(dl, V2(px, py), V2(x, y), halo, 4.0f * sc);
            ImDrawList_AddLine(dl, V2(px, py), V2(x, y), col, 2.0f * sc);
        }
        ImDrawList_AddCircleFilled(dl, V2(x, y), (i == 0 || i == n - 1 ? 4.0f : 2.2f) * sc, col, 10);
        px = x, py = y, have = true;
    }
}

// The same tools as menu entries (the Pose menu's "Espaços e mundo").
void ui_animspace_menu(App* app) {
    int o = -1, b = -1;
    bool target = app_animspace_target(app, &o, &b), clip = target && app_animspace_has_clip();
    if (ui_begin_menu(ICON_AN_SPACE_SWITCH, TR("Trocar espaço sem pulo"), target)) {
        space_list_menu(app);
        ui_end_menu();
    }
    if (ui_menu_item(ICON_AN_TEMP_SPACE, app_animspace_temp_on(app) ? TR("Espaço temporário: assar de volta") : TR("Espaço temporário"), -1,
                     false, target))
        app_animspace_temp(app);
    if (ui_menu_item(ICON_AN_COPY_WORLD, TR("Copiar transformação no mundo"), -1, false, target)) app_animspace_copy(app);
    if (ui_menu_item(ICON_AN_PASTE_WORLD, TR("Colar transformação no mundo"), -1, false, clip)) app_animspace_paste(app, false);
    if (clip && igIsItemHovered(0)) app_animspace_preview(app, AS_PREVIEW_PASTE);
    if (ui_menu_item(ICON_AN_POSE_MIRROR, TR("Colar transformação no mundo espelhada"), -1, false, clip)) app_animspace_paste(app, true);
    if (clip && igIsItemHovered(0)) app_animspace_preview(app, AS_PREVIEW_PASTE_MIRROR);
    if (ui_menu_item(ICON_AN_STICKY, TR("Travar no mundo (sticky)"), -1, false, target)) app_animspace_sticky(app);
    if (target && igIsItemHovered(0)) app_animspace_preview(app, AS_PREVIEW_STICKY);
    if (ui_menu_item(ICON_AN_SMART_BAKE, TR("Smart bake das restrições"), -1, false, target && as_has_bakeable(&app->scene, o, b)))
        app_animspace_smart_bake(app);
    if (ui_begin_menu(ICON_AN_KEYING_GROUP, TR("Grupos de keys"), true)) {
        keying_groups_menu(app);
        ui_end_menu();
    }
}

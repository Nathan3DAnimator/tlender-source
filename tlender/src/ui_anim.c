// Animation editors: the timeline, the Dope Sheet (with Blender's Action Editor) and the Graph Editor. They share a
// frame axis (zoom with Ctrl+wheel, pan with the middle button, Home frames everything), key shapes and colors of
// Blender's keyframe types, the playhead, markers and the preview range.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_playcache.h"
#include "anim_channels.h"
#include "channel_set.h"
#include "fcurve_studio.h"
#include "platform.h"
#include "animgraph.h"
#include "duplicate.h"
#include "rig.h"
#include "app_assets.h"
#include "app_audio.h"
#include "animtools.h"
#include "shots.h"
#include "ui_soundbake.h"
#include "anim_icons.h"
#include "anim_ui.h"
#include "gpencil_timeline.h"
#include "ui.h"

static const ImGuiWindowFlags AREA_WINDOW = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                                            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

// ---------------------------------------------------------------------------
// Shared: per-area views, frame axis, keys
// ---------------------------------------------------------------------------

typedef struct AnimView {
    int area;
    bool init;
    float f0, f1;        // frames at the left and right edges
    float v0, v1;        // Graph Editor: values at the bottom and top
    float scroll;        // channel list scroll (pixels)
    bool only_selected, all_layers, action_mode, show_handles;
    bool shapekey_mode;  // Dope Sheet: Blender's Shape Key Editor (the active object's shape key values)
    bool only_sel_curves; // Graph Editor: draw only the selected curves (all when none is selected)
    bool drivers;        // Graph Editor: the driver editor instead of the F-curves
    bool normalize, auto_normalize; // Graph Editor: curves on -1..1; recomputed after each edit (else frozen)
    // View menu (Blender's SpaceAction / SpaceGraph flags)
    bool show_markers, show_seconds;
    bool lock_time;      // Sync Visible Range: every animation editor with it on shows the same frames
    bool request_frame_all; // View > Frame All picked in a menu (applied where the view knows its extent)
    SidePanelState side;    // Graph Editor: the side panel (N)
} AnimView;

static AnimView s_views[48];
static int s_view_count;

static AnimView* anim_view(int area) {
    for (int i = 0; i < s_view_count; i++)
        if (s_views[i].area == area) return &s_views[i];
    int i = s_view_count < 48 ? s_view_count++ : 47;
    memset(&s_views[i], 0, sizeof s_views[i]);
    s_views[i].area = area;
    s_views[i].only_selected = true;
    s_views[i].show_handles = true;
    s_views[i].auto_normalize = true;
    s_views[i].show_markers = true;
    return &s_views[i];
}

// Sync Visible Range: the frames of a locked view go to the other locked views.
static void view_sync_locked(const AnimView* v) {
    if (!v->lock_time) return;
    for (int i = 0; i < s_view_count; i++)
        if (s_views[i].lock_time && &s_views[i] != v && s_views[i].init) {
            s_views[i].f0 = v->f0;
            s_views[i].f1 = v->f1;
        }
}

// Follow Current Frame: while playing, the view jumps a page when the playhead leaves it (Blender's screen.use_follow).
static void view_follow(App* app, AnimView* v) {
    if (!app->playing || !app->play_follow) return;
    float f = (float)app->scene.frame_current, span = v->f1 - v->f0;
    if (f < v->f0 || f > v->f1) {
        v->f0 = f - span * 0.05f;
        v->f1 = v->f0 + span;
        view_sync_locked(v);
    }
}

// Frame label of the ruler: the frame, or with Show Seconds the time as seconds+frames ("1+12", minutes "1:05+00").
static void time_label(const Scene* s, const AnimView* v, int frame, char* out, size_t cap) {
    if (!v || !v->show_seconds) {
        snprintf(out, cap, "%d", frame);
        return;
    }
    int fps = s->fps > 0.5f ? (int)lroundf(s->fps) : 24;
    int neg = frame < 0, af = neg ? -frame : frame;
    int sec = af / fps, fr = af % fps;
    if (sec >= 60) snprintf(out, cap, "%s%d:%02d+%02d", neg ? "-" : "", sec / 60, sec % 60, fr);
    else snprintf(out, cap, "%s%d+%02d", neg ? "-" : "", sec, fr);
}

typedef struct FrameMap {
    float x0, x1, f0, f1, ppf;
} FrameMap;

static FrameMap frame_map(float x0, float x1, float f0, float f1) {
    FrameMap m = { x0, x1, f0, f1, (x1 - x0) / fmaxf(f1 - f0, 1e-3f) };
    return m;
}
static float fx(const FrameMap* m, float f) { return m->x0 + (f - m->f0) * m->ppf; }
static float ff(const FrameMap* m, float x) { return m->f0 + (x - m->x0) / m->ppf; }

// The last timeline drawn: its frames and scrubbing ruler (the program's own test drags the ruler with mouse events)
static struct {
    bool drawn;
    FrameMap m;
    float ruler_y0, ruler_y1;
} g_tl_last;

bool ui_timeline_ruler_point(float frame, float* x, float* y) {
    if (!g_tl_last.drawn) return false;
    *x = fx(&g_tl_last.m, frame);
    *y = (g_tl_last.ruler_y0 + g_tl_last.ruler_y1) * 0.5f;
    return true;
}

static void view_frame_range(const Scene* s, AnimView* v) {
    float a = (float)(s->use_preview ? s->preview_start : s->frame_start);
    float b = (float)(s->use_preview ? s->preview_end : s->frame_end);
    float margin = fmaxf(1.0f, (b - a) * 0.04f);
    v->f0 = a - margin;
    v->f1 = b + margin;
}

// Blender's keyframe theme colors: (normal, selected) and a size factor for each key type.
static void key_style(int type, bool sel, ImU32* fill, float* size) {
    static const ImU32 NORMAL[KEYTYPE_COUNT] = { COL32(232, 232, 232, 255), COL32(179, 219, 232, 255), COL32(92, 86, 86, 255),
                                                 COL32(232, 179, 204, 255), COL32(148, 229, 117, 255), COL32(88, 88, 88, 255) };
    static const ImU32 SELECTED[KEYTYPE_COUNT] = { COL32(255, 190, 51, 255),  COL32(84, 191, 237, 255), COL32(255, 175, 35, 255),
                                                   COL32(242, 128, 128, 255), COL32(97, 192, 66, 255),  COL32(162, 137, 98, 255) };
    static const float SIZE[KEYTYPE_COUNT] = { 1.0f, 0.85f, 0.85f, 1.2f, 0.8f, 0.85f };
    int t = type >= 0 && type < KEYTYPE_COUNT ? type : 0;
    *fill = sel ? SELECTED[t] : NORMAL[t];
    *size = SIZE[t];
}

static void draw_key(ImDrawList* dl, float x, float y, float r, int type, bool sel) {
    ImU32 fill;
    float k;
    key_style(type, sel, &fill, &k);
    r *= k;
    ImDrawList_AddQuadFilled(dl, V2(x, y - r), V2(x + r, y), V2(x, y + r), V2(x - r, y), fill);
    ImDrawList_AddQuad(dl, V2(x, y - r), V2(x + r, y), V2(x, y + r), V2(x - r, y), COL32(0, 0, 0, 220), 1.0f);
}

// Frame grid: background, the out-of-range parts darker, the preview range, ticks with labels in the ruler.
static void draw_frame_grid(App* app, const AnimView* v, ImDrawList* dl, const FrameMap* m, float y0, float y1, float ruler_h) {
    const Scene* s = &app->scene;
    float sc = app->ui_scale;
    ImDrawList_AddRectFilled(dl, V2(m->x0, y0), V2(m->x1, y1), g_theme.timeline_bg, 0, 0);
    float a = fx(m, (float)s->frame_start), b = fx(m, (float)s->frame_end);
    if (a > m->x0) ImDrawList_AddRectFilled(dl, V2(m->x0, y0), V2(fminf(a, m->x1), y1), g_theme.timeline_out, 0, 0);
    if (b < m->x1) ImDrawList_AddRectFilled(dl, V2(fmaxf(b, m->x0), y0), V2(m->x1, y1), g_theme.timeline_out, 0, 0);
    if (s->use_preview) { // Blender darkens outside the preview range and tints it orange-ish
        float pa = fx(m, (float)s->preview_start), pb = fx(m, (float)s->preview_end);
        ImU32 dark = COL32(0, 0, 0, 60);
        if (pa > m->x0) ImDrawList_AddRectFilled(dl, V2(m->x0, y0), V2(fminf(pa, m->x1), y1), dark, 0, 0);
        if (pb < m->x1) ImDrawList_AddRectFilled(dl, V2(fmaxf(pb, m->x0), y0), V2(m->x1, y1), dark, 0, 0);
        ImDrawList_AddLine(dl, V2(pa, y0), V2(pa, y1), COL32(200, 120, 50, 200), 1.0f);
        ImDrawList_AddLine(dl, V2(pb, y0), V2(pb, y1), COL32(200, 120, 50, 200), 1.0f);
    }
    // The scrubbing region (Blender's time scrub): a band over the ruler; clicking or dragging there moves the playhead.
    ImDrawList_AddRectFilled(dl, V2(m->x0, y0), V2(m->x1, y0 + ruler_h), COL32(0, 0, 0, 45), 0, 0);
    ImDrawList_AddLine(dl, V2(m->x0, y0 + ruler_h), V2(m->x1, y0 + ruler_h), COL32(0, 0, 0, 90), 1.0f);
    // Cached playback (I9): the frames whose rigs are already computed, a thin line under the ruler
    if (app->prefs.cached_playback) {
        int f0 = (int)floorf(ff(m, m->x0)), f1 = (int)ceilf(ff(m, m->x1));
        if (f0 < s->frame_start) f0 = s->frame_start;
        if (f1 > s->frame_end) f1 = s->frame_end;
        float yb = y0 + ruler_h - 2.0f * sc;
        for (int f = f0; f <= f1; f++) {
            if (!app_playcache_frame_done(app, f)) continue;
            int e = f;
            while (e + 1 <= f1 && app_playcache_frame_done(app, e + 1)) e++;
            float xa = fmaxf(fx(m, (float)f - 0.5f), m->x0), xb = fminf(fx(m, (float)e + 0.5f), m->x1);
            if (xb > xa) ImDrawList_AddRectFilled(dl, V2(xa, yb), V2(xb, y0 + ruler_h), COL32(90, 190, 110, 200), 0, 0);
            f = e;
        }
    }
    static const int steps[] = { 1, 2, 5, 10, 20, 25, 50, 100, 200, 250, 500, 1000, 2500, 5000, 10000 };
    int fps = s->fps > 0.5f ? (int)lroundf(s->fps) : 24;
    // In seconds the ticks fall on whole seconds once a second is wide enough.
    int sec_steps[] = { 1, 2, 5, fps, 2 * fps, 5 * fps, 10 * fps, 30 * fps, 60 * fps, 300 * fps, 600 * fps, 3600 * fps };
    bool secs = v && v->show_seconds;
    const int* list = secs ? sec_steps : steps;
    int n = secs ? (int)(sizeof sec_steps / sizeof sec_steps[0]) : (int)(sizeof steps / sizeof steps[0]);
    int step = list[n - 1];
    for (int i = 0; i < n; i++)
        if (list[i] * m->ppf >= (secs ? 55.0f : 45.0f) * sc) {
            step = list[i];
            break;
        }
    int first = (int)floorf(m->f0 / step) * step;
    for (int f = first; f <= (int)ceilf(m->f1); f += step) {
        float x = fx(m, (float)f);
        if (x < m->x0 || x > m->x1) continue;
        ImDrawList_AddLine(dl, V2(x, y0 + ruler_h), V2(x, y1), g_theme.timeline_ticks, 1.0f);
        char label[16];
        time_label(s, v, f, label, sizeof label);
        ImDrawList_AddText_Vec2(dl, V2(x + 3 * sc, y0 + 2 * sc), g_theme.text_dim, label, NULL);
    }
}

static void draw_playhead(App* app, const AnimView* v, ImDrawList* dl, const FrameMap* m, float y0, float y1) {
    const Scene* s = &app->scene;
    float sc = app->ui_scale, lh = igGetTextLineHeight();
    float px = fx(m, (float)s->frame_current);
    if (px < m->x0 - 30 * sc || px > m->x1 + 30 * sc) return;
    ImDrawList_AddLine(dl, V2(px, y0), V2(px, y1), g_theme.playhead, 2.0f * sc);
    char cur[24];
    time_label(s, v, s->frame_current, cur, sizeof cur);
    ImVec2_c ts = igCalcTextSize(cur, NULL, false, -1.0f);
    ImDrawList_AddRectFilled(dl, V2(px - ts.x * 0.5f - 5 * sc, y0), V2(px + ts.x * 0.5f + 5 * sc, y0 + lh + 4 * sc),
                             g_theme.playhead, 4 * sc, 0);
    ImDrawList_AddText_Vec2(dl, V2(px - ts.x * 0.5f, y0 + 2 * sc), COL32(255, 255, 255, 255), cur, NULL);
}

// Markers along the bottom edge: a triangle and the name, selected ones brighter. The Animation Timeline (filter)
// shows the markers of every character and of `character` (NULL: all), a character's own ones in green.
static void draw_markers(App* app, ImDrawList* dl, const FrameMap* m, float y_bottom, bool filter, const char* character) {
    const Scene* s = &app->scene;
    float sc = app->ui_scale, r = 5.0f * sc;
    for (int i = 0; i < s->marker_count; i++) {
        const TimeMarker* mk = &s->markers[i];
        if (filter && character && !at_marker_shown(s, mk, character)) continue;
        float x = fx(m, (float)mk->frame);
        if (x < m->x0 - 60 * sc || x > m->x1) continue;
        ImU32 c = mk->select ? COL32(255, 255, 255, 255) : COL32(180, 180, 180, 220);
        if (mk->owner[0]) c = mk->select ? COL32(170, 255, 170, 255) : COL32(110, 200, 110, 230);
        ImDrawList_AddLine(dl, V2(x, y_bottom - 2 * r), V2(x, y_bottom - 30 * sc), theme_with_alpha(c, 0.25f), 1.0f);
        ImDrawList_AddTriangleFilled(dl, V2(x - r, y_bottom - 2 * r), V2(x + r, y_bottom - 2 * r), V2(x, y_bottom - 0.5f * r), c);
        float tx = x + r + 2 * sc, ty = y_bottom - 2 * r - igGetTextLineHeight() * 0.5f - 1;
        if (mk->camera[0]) { // a camera marker (Ctrl+B): the camera's icon and name, faded when the camera is gone or hidden
            if (marker_camera_object(s, mk) < 0) c = theme_with_alpha(c, 0.4f);
            float is = icon_size();
            icon_draw(dl, ICON_CAMERA, tx, ty + (igGetTextLineHeight() - is) * 0.5f, is, c);
            tx += is + 2 * sc;
        }
        char label[TL_NAME_LEN * 2 + 4];
        marker_label(mk, label, (int)sizeof label);
        ImDrawList_AddText_Vec2(dl, V2(tx, ty), c, label, NULL);
    }
}

// Navigation of a time axis, as in Blender's animation editors: the wheel zooms the time around the mouse, Ctrl+wheel
// scrolls through time, Shift+wheel scrolls the channels (rows, NULL in the timeline); the middle button pans (time,
// and the channels with rows), Ctrl+middle drag zooms the time around the press point.
static bool frame_view_nav(AnimView* v, const FrameMap* m, bool hovered, bool nav_hovered, float* rows, float row_step) {
    ImGuiIO* io = igGetIO_Nil();
    bool changed = false;
    if (hovered && io->MouseWheel != 0.0f)
        changed = (ui_time_wheel(&v->f0, &v->f1, m->x0, m->x1, io->MousePos.x, io->MouseWheel, io->KeyCtrl,
                                 io->KeyShift, rows, row_step, 4.0f) & UI_TW_TIME) != 0;
    static UiNav2D s_nav;
    float dx, dy, z, ax, ay;
    int nav = ui_nav2d(&s_nav, nav_hovered, true, &dx, &dy, &z, &ax, &ay);
    if (nav == UI_NAV_PAN) {
        float d = dx / m->ppf;
        v->f0 -= d;
        v->f1 -= d;
        if (rows) *rows -= dy;
        changed = true;
    } else if (nav == UI_NAV_ZOOM) {
        ui_axis_zoom(&v->f0, &v->f1, ff(m, ax), 1.0f / z);
        if (v->f1 - v->f0 < 4.0f) v->f1 = v->f0 + 4.0f;
        changed = true;
    }
    return changed;
}

// Keys of the curves that a filter shows, gathered per frame (for summary rows and the timeline).
typedef struct KeyCol {
    float frame;
    int type;
    bool sel;
    int count;
} KeyCol;

typedef struct KeyColList {
    KeyCol* k;
    int n, cap;
} KeyColList;

// The list is kept sorted by frame: a binary search per key (a rig's thousands of keys over a few hundred frames were a
// scan of every frame per key, ~5 ms of each frame of the Animation Timeline while playing; relatório #107).
static void keycol_add(KeyColList* l, float frame, int type, bool sel) {
    int lo = 0, hi = l->n; // the first column at or after frame - 0.01
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (l->k[mid].frame <= frame - 0.01f) lo = mid + 1;
        else hi = mid;
    }
    if (lo < l->n && fabsf(l->k[lo].frame - frame) < 0.01f) {
        KeyCol* c = &l->k[lo];
        if (type == KEYTYPE_EXTREME || (c->type != KEYTYPE_EXTREME && type < c->type)) c->type = type;
        c->sel |= sel;
        c->count++;
        return;
    }
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 64;
        KeyCol* k = realloc(l->k, sizeof *k * (size_t)cap);
        if (!k) return;
        l->k = k;
        l->cap = cap;
    }
    memmove(l->k + lo + 1, l->k + lo, sizeof *l->k * (size_t)(l->n - lo));
    KeyCol c = { frame, type, sel, 1 };
    l->k[lo] = c;
    l->n++;
}

static void keycol_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    for (int k = 0; k < r->curve->count; k++) {
        const BezKey* key = &r->curve->keys[k];
        keycol_add(u, key->frame, key->type, (key->select & KEY_SEL) != 0);
    }
}

// The Timeline's and the Dope Sheet's keys are the F-curves' and the Grease Pencil's (gpencil_timeline.h); the Graph
// Editor has no Grease Pencil keys. Each operator here does both.
static void gp_keycol_fn(void* u, int object, int layer, GpFrame* k) {
    (void)object, (void)layer;
    keycol_add(u, (float)k->frame, gp_anim_keytype_of(k->key_type), k->select);
}

static void keycol_gather(Scene* s, const AnimFilter* f, KeyColList* l) {
    anim_each_curve(s, f, keycol_fn, l);
    gp_anim_each_key(s, f, gp_keycol_fn, l);
}

static void ed_select_all(Scene* s, const AnimFilter* f, int action) {
    anim_keys_select_all(s, f, action);
    gp_anim_select_all(s, f, action);
}

static void ed_select_at(Scene* s, const AnimFilter* f, float frame, bool extend) {
    anim_keys_select_at(s, f, frame, extend);
    gp_anim_select_at(s, f, (int)lroundf(frame), extend);
}

static void ed_box(Scene* s, const AnimFilter* f, float f0, float f1, int mode) {
    anim_keys_box(s, f, f0, f1, mode);
    gp_anim_box(s, f, f0, f1, mode);
}

static void ed_select_side(Scene* s, const AnimFilter* f, float frame, bool right, bool extend) {
    anim_keys_select_side(s, f, frame, right, extend);
    gp_anim_select_side(s, f, (int)lroundf(frame), right, extend);
}

static int ed_selected_count(Scene* s, const AnimFilter* f) {
    return anim_keys_selected_count(s, f) + gp_anim_selected_count(s, f);
}

static int ed_delete_selected(Scene* s, const AnimFilter* f) {
    int gp = gp_anim_delete_selected(s, f);
    return anim_keys_delete_selected(s, f) + gp;
}

// Ctrl+C / Ctrl+V: each kind of key has its own clipboard
static int ed_copy(Scene* s, const AnimFilter* f) { return gp_anim_copy_editor(s, f, false); }

static bool ed_clipboard_empty(void) { return anim_clipboard_empty() && gp_anim_clipboard_empty(); }

// One undo step for both; the Graph Editor has no Grease Pencil keys
static void ed_paste(App* app, const AnimFilter* f, bool graph, bool flipped) {
    Scene* s = &app->scene;
    int n = anim_keys_paste(s, f, (float)s->frame_current, flipped), skipped = 0;
    if (!graph) n += gp_anim_paste(s, f, s->frame_current, &skipped);
    if (n) {
        app_anim_changed(app);
        undo_push(app, flipped ? N_("Colar keyframes espelhados") : N_("Colar keyframes"));
    }
    if (skipped)
        app_set_status(app, TR("Grease Pencil: %d camada(s) copiada(s) sem destino (precisa de camada destravada num objeto mostrado)"),
                       skipped);
}

static bool s_graph_menus; // the key menus being drawn are the Graph Editor's

static const char* interp_names[INTERP_COUNT] = { N_("Bézier"),  N_("Linear"),  N_("Constante"), N_("Seno"),   N_("Quadrática"),
                                                  N_("Cúbica"),  N_("Quártica"), N_("Quíntica"), N_("Exponencial"), N_("Circular"),
                                                  N_("Recuo (back)"), N_("Quique (bounce)"), N_("Elástica") };
static const char* easing_names[EASE_COUNT] = { N_("Automático"), N_("Entrada (ease in)"), N_("Saída (ease out)"),
                                                N_("Entrada e saída") };
static const char* handle_names[HANDLE_COUNT] = { N_("Automática travada"), N_("Automática"), N_("Vetor"), N_("Alinhada"),
                                                  N_("Livre"), N_("Plateau") };
static const char* keytype_names[KEYTYPE_COUNT] = { N_("Keyframe"), N_("Breakdown"), N_("Hold em movimento"), N_("Extremo"),
                                                    N_("Tremor (jitter)"), N_("Gerado") };
static const char* extrap_names[EXTRAP_COUNT] = { N_("Constante"), N_("Linear"), N_("Ciclo"), N_("Ciclo com deslocamento"),
                                                  N_("Ping-pong") };

// The key menus of the Dope Sheet and the Graph Editor, applied to the selected keys of a filter.
static void key_menus(App* app, const AnimFilter* f, int which) {
    Scene* s = &app->scene;
    bool changed = false;
    if (which == 0) {
        for (int i = 0; i < INTERP_COUNT; i++) {
            if (i == INTERP_SINE) igSeparatorText(TR("Easing (Robert Penner)"));
            if (i == INTERP_BACK) igSeparatorText(TR("Dinâmicas"));
            if (ui_menu_item(icon_interp(i), TR(interp_names[i]), -1, false, true)) {
                anim_keys_set_interp_selected(s, f, i);
                changed = true;
            }
        }
    } else if (which == 1) {
        for (int i = 0; i < HANDLE_COUNT; i++)
            if (ui_menu_item(icon_handle_type(i), TR(handle_names[i]), -1, false, true)) {
                anim_keys_set_handles_selected(s, f, i);
                changed = true;
            }
    } else if (which == 2) {
        for (int i = 0; i < KEYTYPE_COUNT; i++) {
            if (ui_menu_item(icon_key_type(i), TR(keytype_names[i]), -1, false, true)) { // its shape (anim_icons.c)
                anim_keys_set_type_selected(s, f, i);
                if (!s_graph_menus) gp_anim_set_type_selected(s, f, i);
                changed = true;
            }
        }
    } else if (which == 3) {
        for (int i = 0; i < EASE_COUNT; i++)
            if (ui_menu_item(icon_easing(i), TR(easing_names[i]), -1, false, true)) {
                anim_keys_set_easing_selected(s, f, i);
                changed = true;
            }
    } else if (which == 4) {
        for (int i = 0; i < EXTRAP_COUNT; i++)
            if (ui_menu_item(icon_extrapolation(i), TR(extrap_names[i]), -1, false, true)) {
                anim_curves_set_extrapolation(s, f, i, i, true);
                changed = true;
            }
    }
    if (changed) {
        app_anim_changed(app);
        undo_push(app, which == 0 ? N_("Interpolação") : which == 1 ? N_("Tipo de alça") : which == 2 ? N_("Tipo de keyframe")
                                       : which == 3 ? N_("Easing") : N_("Extrapolação"));
    }
}

// Modal grab / scale of keys in time (G / S in the Dope Sheet and the timeline).
typedef struct TimeModal {
    int mode;          // 0 none, 1 grab, 2 scale, 3 grab the selected markers
    int area;
    float start_x, applied, pivot;
    AnimFilter filter;
    const char* label;   // undo step of the confirm (msgid)
    bool push_on_cancel; // after Shift+D: cancelling drops the move only, the copies stay (one undo step either way)
    GpKeyDrag gp;        // the grab's (or Shift+D's) Grease Pencil keys
} TimeModal;
static TimeModal s_tmodal;

// duplicate (grab only): after Shift+D; the Grease Pencil copies are made by the drag itself
static void time_modal_begin(App* app, int mode, int area, const AnimFilter* f, bool duplicate) {
    if (!(mode == 1 ? ed_selected_count(&app->scene, f) : anim_keys_selected_count(&app->scene, f))) return;
    gp_anim_drag_end(&s_tmodal.gp);
    if (mode == 1) // Grease Pencil keys are not scaled
        (duplicate ? gp_anim_duplicate_begin : gp_anim_drag_begin)(&s_tmodal.gp, &app->scene, f);
    s_tmodal.mode = mode;
    s_tmodal.area = area;
    s_tmodal.start_x = igGetIO_Nil()->MousePos.x;
    s_tmodal.applied = mode == 2 ? 1.0f : 0.0f;
    s_tmodal.pivot = (float)app->scene.frame_current;
    s_tmodal.filter = *f;
    s_tmodal.label = mode == 2 ? N_("Escalar keyframes") : N_("Mover keyframes");
    s_tmodal.push_on_cancel = false;
}

// G / Shift+D in the Graph Editor: the selected keys follow the mouse (time and value) until a click or Enter; Esc or
// a right click cancels the move (Blender's transform.translate). Started by the Graph Editor's next draw.
static struct {
    bool pending;
    int area;
    const char* label;   // undo step (msgid)
    bool push_on_cancel; // Shift+D: the copies stay when the move is cancelled
} s_ge_grab = { false, -1, NULL, false };

static void graph_xf_request(int area, int mode); // R / S (defined with the Graph Editor below)

static void graph_grab_request(int area, const char* label, bool push_on_cancel) {
    s_ge_grab.pending = true;
    s_ge_grab.area = area;
    s_ge_grab.label = label;
    s_ge_grab.push_on_cancel = push_on_cancel;
}

// The selected markers follow the mouse (Blender's marker.move): after Shift+D over the markers (the copies stay when
// it is cancelled) or from the Marker menu.
static void marker_modal_begin(int area, const char* label, bool push_on_cancel) {
    s_tmodal.mode = 3;
    s_tmodal.area = area;
    s_tmodal.start_x = igGetIO_Nil()->MousePos.x;
    s_tmodal.applied = 0.0f;
    s_tmodal.label = label;
    s_tmodal.push_on_cancel = push_on_cancel;
}

void ui_marker_menu(App* app, int area) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    int sel = -1, nsel = 0, ncam = 0;
    for (int i = 0; i < s->marker_count; i++)
        if (s->markers[i].select) {
            sel = i;
            nsel++;
            ncam += s->markers[i].camera[0] != 0;
        }
    if (ui_menu_item(ICON_MARKER, TR("Adicionar marcador"), KM_TL_MARKER_ADD, false, true)) app_marker_add(app);
    bool unlocked = !s->lock_markers; // Blender's Lock Markers: no moving, deleting or renaming
    if (area >= 0 && ui_menu_item(ICON_NONE, TR("Mover marcador"), -1, false, nsel > 0 && unlocked))
        marker_modal_begin(area, N_("Mover marcadores"), false);
    if (ui_menu_item(ICON_NONE, TR("Excluir marcador"), -1, false, nsel > 0 && unlocked)) app_marker_remove_selected(app);
    if (sel >= 0 && unlocked) { // the last selected one's name (Blender's Rename Marker)
        char name[TL_NAME_LEN];
        snprintf(name, sizeof name, "%s", s->markers[sel].name);
        igSetNextItemWidth(180 * sc);
        if (igInputTextWithHint("##marker_rename", TR("Renomear marcador"), name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL)) {
            snprintf(s->markers[sel].name, sizeof s->markers[sel].name, "%s", name);
            undo_push(app, N_("Renomear marcador"));
            igCloseCurrentPopup();
        }
    }
    igSeparator();
    if (ui_menu_item(ICON_CAMERA, TR("Ligar câmera aos marcadores"), KM_AE_MARKER_CAMERA, false, true)) app_marker_camera_bind(app);
    ui_tooltip(TR("O marcador do quadro atual (criado se não houver) passa a filmar pela câmera ativa: a cena troca para ela a partir deste quadro"), -1);
    if (ui_menu_item(ICON_NONE, TR("Desligar câmera dos marcadores"), -1, false, ncam > 0)) app_marker_camera_unbind(app);
    igSeparator();
    if (igMenuItem_Bool(TR("Travar marcadores"), NULL, s->lock_markers, true)) {
        s->lock_markers = !s->lock_markers;
        app->modified = true;
    }
    ui_tooltip(TR("Os marcadores não podem ser movidos, excluídos nem renomeados"), -1);
}

// Runs the grab / scale; returns true while it is active (the editor ignores other clicks).
static bool time_modal_update(App* app, const FrameMap* m, int area) {
    if (!s_tmodal.mode || s_tmodal.area != area) return false;
    Scene* s = &app->scene;
    ImGuiIO* io = igGetIO_Nil();
    float dx = io->MousePos.x - s_tmodal.start_x;
    if (s_tmodal.mode == 3) {
        float want = roundf(dx / m->ppf);
        if (want != s_tmodal.applied) {
            for (int i = 0; i < s->marker_count; i++)
                if (s->markers[i].select) s->markers[i].frame += (int)(want - s_tmodal.applied);
            s_tmodal.applied = want;
        }
    } else if (s_tmodal.mode == 1) {
        float want = roundf(dx / m->ppf);
        // After Shift+D the copies never go back onto their originals while moving (they would join them)
        if (want != s_tmodal.applied && !(s_tmodal.push_on_cancel && want == 0.0f)) {
            anim_keys_move_selected(s, &s_tmodal.filter, want - s_tmodal.applied);
            gp_anim_drag_set(&s_tmodal.gp, s, &s_tmodal.filter, (int)want);
            s_tmodal.applied = want;
            app_anim_changed(app);
        }
    } else {
        float k = 1.0f + dx / (200.0f * app->ui_scale);
        if (k < 0.0f) k = 0.0f;
        // Scale relative to the last applied factor (keys snap to frames, so undoing it exactly would drift).
        if (fabsf(k - s_tmodal.applied) > 1e-3f && s_tmodal.applied > 1e-4f) {
            anim_keys_scale_selected(s, &s_tmodal.filter, s_tmodal.pivot, k / s_tmodal.applied);
            s_tmodal.applied = k;
            app_anim_changed(app);
        }
    }
    igSetMouseCursor(ImGuiMouseCursor_ResizeEW);
    char tip[64];
    if (s_tmodal.mode != 2) snprintf(tip, sizeof tip, TR("Mover: %+.0f quadro(s)"), s_tmodal.applied);
    else snprintf(tip, sizeof tip, TR("Escalar: %.2f"), s_tmodal.applied);
    igSetTooltip("%s", tip);
    bool confirm = igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || igIsKeyPressed_Bool(ImGuiKey_Enter, false);
    bool cancel = igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false);
    if (confirm) {
        if (s_tmodal.mode != 3) anim_keys_merge_doubles(s, &s_tmodal.filter);
        gp_anim_drag_end(&s_tmodal.gp);
        undo_push(app, s_tmodal.label);
        s_tmodal.mode = 0;
    } else if (cancel) {
        if (s_tmodal.mode == 3) {
            for (int i = 0; i < s->marker_count; i++)
                if (s->markers[i].select) s->markers[i].frame -= (int)s_tmodal.applied;
        } else if (s_tmodal.mode == 1) {
            anim_keys_move_selected(s, &s_tmodal.filter, -s_tmodal.applied);
            gp_anim_drag_set(&s_tmodal.gp, s, &s_tmodal.filter, 0);
            gp_anim_drag_end(&s_tmodal.gp);
        }
        else if (s_tmodal.applied > 1e-4f) anim_keys_scale_selected(s, &s_tmodal.filter, s_tmodal.pivot, 1.0f / s_tmodal.applied);
        app_anim_changed(app);
        if (s_tmodal.mode != 3) anim_keys_merge_doubles(s, &s_tmodal.filter);
        if (s_tmodal.push_on_cancel) undo_push(app, s_tmodal.label);
        s_tmodal.mode = 0;
    }
    return true;
}

// The keys every animation editor understands (KMC_ANIM_EDITOR), applied with the editor's filter. The timeline
// leaves out what its own context already does (A, Alt+A, X, I in input.c).
static void anim_editor_keys(App* app, const AnimFilter* f, int area, bool graph, bool timeline) {
    Scene* s = &app->scene;
    void (*select_all)(Scene*, const AnimFilter*, int) = graph ? anim_keys_select_all : ed_select_all;
    if (!timeline && input_action(app, KM_AE_SELECT_ALL)) select_all(s, f, 0);
    if (!timeline && input_action(app, KM_AE_DESELECT_ALL)) select_all(s, f, 1);
    if (input_action(app, KM_AE_SELECT_INVERT)) select_all(s, f, 2);
    if (!timeline && input_action(app, KM_AE_DELETE) &&
        (graph ? anim_keys_delete_selected(s, f) : ed_delete_selected(s, f))) {
        app_anim_changed(app);
        undo_push(app, N_("Excluir keyframes"));
    }
    if (!graph && input_action(app, KM_AE_GRAB)) time_modal_begin(app, 1, area, f, false);
    if (!graph && input_action(app, KM_AE_SCALE)) time_modal_begin(app, 2, area, f, false);
    if (input_action(app, KM_AE_DUPLICATE) &&
        (anim_keys_duplicate_selected(s, f, 0.0f) || (!graph && gp_anim_selected_count(s, f) > 0))) {
        app_anim_changed(app);
        // The move of the copies follows (Blender's duplicate_move): confirming or cancelling it makes one undo step
        if (graph) {
            graph_grab_request(area, N_("Duplicar keyframes"), true);
        } else {
            time_modal_begin(app, 1, area, f, true);
            s_tmodal.label = N_("Duplicar keyframes");
            s_tmodal.push_on_cancel = true;
        }
    }
    if (graph && input_action(app, KM_AE_GRAB)) graph_grab_request(area, N_("Mover keyframes"), false);
    if (graph && input_action(app, KM_AE_ROTATE)) graph_xf_request(area, 1); // keys and handles about the pivot
    if (graph && input_action(app, KM_AE_SCALE)) graph_xf_request(area, 2);
    if (input_action(app, KM_AE_COPY)) {
        int n = gp_anim_copy_editor(s, f, graph);
        app_set_status(app, TR("%d keyframe(s) copiado(s)"), n);
    }
    bool paste = input_action(app, KM_AE_PASTE), flipped = input_action(app, KM_AE_PASTE_FLIPPED);
    if (paste || flipped) ed_paste(app, f, graph, flipped);
    if (input_action(app, KM_AE_MIRROR)) {
        anim_keys_mirror_selected(s, f, (float)s->frame_current);
        app_anim_changed(app);
        undo_push(app, N_("Espelhar keyframes"));
    }
    if (input_action(app, KM_AE_SNAP)) {
        anim_keys_snap_selected(s, f);
        app_anim_changed(app);
        undo_push(app, N_("Encaixar keyframes"));
    }
    if (input_action(app, KM_AE_SMOOTH)) {
        anim_keys_smooth(s, f, 1.0f);
        app_anim_changed(app);
        undo_push(app, N_("Suavizar keyframes"));
    }
    if (input_action(app, KM_AE_CLEAN)) {
        int n = anim_keys_clean(s, f, 0.001f);
        app_anim_changed(app);
        undo_push(app, N_("Limpar canais"));
        app_set_status(app, TR("%d keyframe(s) redundante(s) removido(s)"), n);
    }
    if (!timeline && input_action(app, KM_AE_INSERT_KEY)) app_insert_keyframe(app);
    if (input_action(app, KM_AE_INTERP_MENU)) igOpenPopup_Str("##ae_interp", 0);
    if (input_action(app, KM_AE_HANDLE_MENU)) igOpenPopup_Str("##ae_handles", 0);
    // Blender: R is the keyframe type menu in the Dope Sheet, rotate in the Graph Editor (keymap_editor_exclusive)
    if (!graph && input_action(app, KM_AE_KEYTYPE_MENU)) igOpenPopup_Str("##ae_keytype", 0);
    if (input_action(app, KM_AE_EASING_MENU)) igOpenPopup_Str("##ae_easing", 0);
    if (input_action(app, KM_AE_EXTRAP_MENU)) igOpenPopup_Str("##ae_extrap", 0);
    if (input_action(app, KM_AE_MARKER_CAMERA)) app_marker_camera_bind(app); // Blender's Bind Camera to Markers
}

static void anim_editor_popups(App* app, const AnimFilter* f) {
    if (igBeginPopup("##ae_interp", 0)) {
        igSeparatorText(TR("Interpolação"));
        key_menus(app, f, 0);
        igEndPopup();
    }
    if (igBeginPopup("##ae_handles", 0)) {
        igSeparatorText(TR("Tipo de alça"));
        key_menus(app, f, 1);
        igEndPopup();
    }
    if (igBeginPopup("##ae_keytype", 0)) {
        igSeparatorText(TR("Tipo de keyframe"));
        key_menus(app, f, 2);
        igEndPopup();
    }
    if (igBeginPopup("##ae_easing", 0)) {
        igSeparatorText(TR("Easing"));
        key_menus(app, f, 3);
        igEndPopup();
    }
    if (igBeginPopup("##ae_extrap", 0)) {
        igSeparatorText(TR("Extrapolação"));
        key_menus(app, f, 4);
        igEndPopup();
    }
}

// ---------------------------------------------------------------------------
// Timeline
// ---------------------------------------------------------------------------

static bool transport_button(const char* id, IconId icon, const char* tip, int action) {
    float h = igGetFrameHeight();
    bool pressed = ui_icon_button_ex(id, icon, false, NULL, h * 1.25f, h, icon_size(), g_theme.widget, g_theme.sel);
    ui_tooltip(tip, action);
    return pressed;
}

// The transport: start, previous key, play / pause, next key, end (the timeline's header and the Time Slider strip).
void ui_transport_buttons(App* app) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    ui_set_next_corners(ImDrawFlags_RoundCornersLeft);
    if (transport_button("##start", ICON_AN_JUMP_START, TR("Ir para o início"), KM_FRAME_START)) app_set_frame(app, s->frame_start);
    igSameLine(0, 1 * sc);
    ui_set_next_corners(ImDrawFlags_RoundCornersNone);
    if (transport_button("##prevkey", ICON_AN_KEY_PREV, TR("Keyframe anterior"), KM_KEY_PREV)) app_jump_key(app, -1);
    igSameLine(0, 1 * sc);
    ui_set_next_corners(ImDrawFlags_RoundCornersNone);
    if (transport_button("##play", app->playing ? ICON_AN_PAUSE : ICON_AN_PLAY, TR("Reproduzir / pausar"), KM_PLAY)) app_toggle_play(app);
    igSameLine(0, 1 * sc);
    ui_set_next_corners(ImDrawFlags_RoundCornersNone);
    if (transport_button("##nextkey", ICON_AN_KEY_NEXT, TR("Próximo keyframe"), KM_KEY_NEXT)) app_jump_key(app, 1);
    igSameLine(0, 1 * sc);
    ui_set_next_corners(ImDrawFlags_RoundCornersRight);
    if (transport_button("##end", ICON_AN_JUMP_END, TR("Ir para o fim"), KM_FRAME_END)) app_set_frame(app, s->frame_end);
}

// Blender's TIME_PT_playback: sync, Limit to Frame Range, Follow Current Frame, then Tlender's play modes, the preview
// range and the stepped preview; Set Start / End Frame at the bottom.
static void playback_popover(App* app) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    igSeparatorText(TR("Reprodução"));
    // Blender's Sync menu (scene.sync_mode): Play Every Frame, Frame Dropping, Sync to Audio
    Sequencer* sq = app_seq(app);
    static const char* syncs[3] = { N_("Reproduzir todos os quadros"), N_("Pular quadros"), N_("Sincronizar com o áudio") };
    const char* sync_tr[3] = { TR(syncs[0]), TR(syncs[1]), TR(syncs[2]) };
    int sync = !sq ? (app->play_every_frame ? 0 : 1) : sq->sync == SEQ_SYNC_NONE ? 0 : sq->sync == SEQ_SYNC_FRAME_DROP ? 1 : 2;
    igSetNextItemWidth(190 * sc);
    if (igCombo_Str_arr(TR("Sincronia"), &sync, sync_tr, 3, -1)) {
        app->play_every_frame = sync == 0;
        if (sq) {
            sq->sync = sync == 0 ? SEQ_SYNC_NONE : sync == 1 ? SEQ_SYNC_FRAME_DROP : SEQ_SYNC_AUDIO;
            undo_push(app, N_("Sincronia da reprodução"));
        }
    }
    igSetItemTooltip(TR("Sincronizar com o áudio: o quadro segue o som (pula quadros quando a cena é pesada); Pular quadros mantém o tempo real; Reproduzir todos os quadros mostra cada um, mesmo mais devagar"));
    if (sq) { // Blender's Audio: Scrubbing and Mute
        igSeparatorText(TR("Áudio"));
        igCheckbox(TR("Scrubbing"), &sq->scrub);
        igSetItemTooltip(TR("Arrastar a agulha toca o som do quadro"));
        igSameLine(0, 12 * sc);
        if (igCheckbox(TR("Mudo"), &sq->mute)) seq_touch(sq);
        igSetNextItemWidth(140 * sc);
        if (ui_slider_float("##svol", &sq->volume, 0.0f, 2.0f, TR("Volume %.2f"))) seq_touch(sq);
        igCheckbox(TR("Forma de onda na linha do tempo"), &sq->timeline_waveform);
    }
    if (igCheckbox(TR("Limitar ao intervalo de quadros"), &s->lock_frame_range)) undo_push(app, N_("Limitar ao intervalo"));
    igSetItemTooltip(TR("Arrastar a agulha não sai do intervalo de prévia (o intervalo da cena sempre vale)"));
    igCheckbox(TR("Seguir o quadro atual"), &app->play_follow);
    igSetItemTooltip(TR("Na reprodução, os editores de animação passam a página quando a agulha sai da vista"));
    static const char* modes[PLAY_MODE_COUNT] = { N_("Repetir"), N_("Ping-pong (vai e volta)"), N_("Uma vez") };
    for (int i = 0; i < PLAY_MODE_COUNT; i++)
        if (igRadioButton_Bool(TR(modes[i]), app->play_mode == i)) app->play_mode = i;
    igSetNextItemWidth(140 * sc);
    ui_slider_float("##speed", &app->play_speed, 0.1f, 4.0f, TR("Velocidade %.2fx"));
    igSeparatorText(TR("Intervalo de prévia"));
    if (igCheckbox(TR("Usar intervalo de prévia"), &s->use_preview)) undo_push(app, N_("Intervalo de prévia"));
    igBeginDisabled(!s->use_preview);
    igSetNextItemWidth(70 * sc);
    igDragInt("##ps", &s->preview_start, 0.3f, 0, 1048574, TR("Início %d"), 0);
    igSameLine(0, 4 * sc);
    igSetNextItemWidth(70 * sc);
    igDragInt("##pe", &s->preview_end, 0.3f, 0, 1048574, TR("Fim %d"), 0);
    if (s->preview_end < s->preview_start) s->preview_end = s->preview_start;
    if (igButton(TR("Prévia = faixa das keys selecionadas"), V2(0, 0))) {
        AnimFilter f = app_anim_filter(app);
        KeyColList l = { 0 };
        anim_each_curve(s, &f, keycol_fn, &l);
        float a = 1e9f, b = -1e9f;
        for (int i = 0; i < l.n; i++)
            if (l.k[i].sel) {
                a = fminf(a, l.k[i].frame);
                b = fmaxf(b, l.k[i].frame);
            }
        free(l.k);
        if (a <= b) {
            s->preview_start = (int)floorf(a);
            s->preview_end = (int)ceilf(b);
            s->use_preview = true;
            undo_push(app, N_("Intervalo de prévia"));
        }
    }
    igEndDisabled();
    igSeparatorText(TR("Exibição"));
    if (igCheckbox(TR("Prévia em degraus (blocking)"), &s->anim_stepped)) app_anim_changed(app);
    igSetItemTooltip(TR("Toda curva mostrada como constante, sem mudar as keys: para revisar o blocking"));
    igSeparator();
    // anim.start_frame_set / end_frame_set: the (preview) range starts or ends on the current frame.
    if (igButton(TR("Definir início"), V2(0, 0))) {
        int* a = s->use_preview ? &s->preview_start : &s->frame_start;
        int* b = s->use_preview ? &s->preview_end : &s->frame_end;
        *a = s->frame_current;
        if (*b < *a) *b = *a;
        undo_push(app, N_("Definir quadro inicial"));
    }
    igSameLine(0, 4 * sc);
    if (igButton(TR("Definir fim"), V2(0, 0))) {
        int* a = s->use_preview ? &s->preview_start : &s->frame_start;
        int* b = s->use_preview ? &s->preview_end : &s->frame_end;
        *b = s->frame_current;
        if (*a > *b) *a = *b;
        undo_push(app, N_("Definir quadro final"));
    }
}

// Blender's TIME_PT_auto_keyframing: the mode (Add & Replace / Replace) and what gets keyed.
static void autokey_popover(App* app) {
    igSeparatorText(TR("Auto-keying"));
    if (igRadioButton_Bool(TR("Adicionar e substituir"), !app->autokey_replace)) app->autokey_replace = false;
    igSetItemTooltip(TR("Grava keys novas e substitui as que já existem no quadro"));
    if (igRadioButton_Bool(TR("Substituir"), app->autokey_replace)) app->autokey_replace = true;
    igSetItemTooltip(TR("Só substitui as keys que já existem no quadro"));
    igCheckbox(TR("Só canais já animados"), &app->autokey_available);
    igSetItemTooltip(TR("Grava só as curvas que já existem na camada (Only Insert Available)"));
    igCheckbox(TR("Só keys necessárias"), &app->autokey_needed);
    igSetItemTooltip(TR("Pula os canais cuja curva já tem esse valor no quadro (Only Insert Needed)"));
}

// The View menu of the timeline, Dope Sheet and Graph Editor (the checkboxes of Blender's TIME_MT_view).
static void view_menu_items(App* app, AnimView* v, bool timeline) {
    Scene* s = &app->scene;
    igCheckbox(TR("Mostrar marcadores"), &v->show_markers);
    igCheckbox(TR("Mostrar segundos"), &v->show_seconds);
    ui_tooltip(TR("Régua e quadro atual em segundos + quadros"), KM_AE_TOGGLE_SECONDS);
    if (igCheckbox(TR("Sincronizar intervalo visível"), &v->lock_time)) view_sync_locked(v);
    igSetItemTooltip(TR("Os editores de animação com esta opção mostram os mesmos quadros"));
    if (timeline) {
        igSeparator();
        bool only_sel = !s->keys_no_selonly;
        if (igCheckbox(TR("Só keys dos canais selecionados"), &only_sel)) {
            s->keys_no_selonly = !only_sel;
            undo_push(app, N_("Só keys dos canais selecionados"));
        }
        igSetItemTooltip(TR("Mostra (e pula para) só as keys dos objetos e ossos selecionados"));
    }
    igSeparator();
    if (ui_menu_item(ICON_NONE, TR("Enquadrar tudo"), KM_AE_FRAME_ALL, false, true)) v->request_frame_all = true;
    if (ui_menu_item(ICON_NONE, s->use_preview ? TR("Enquadrar o intervalo de prévia") : TR("Enquadrar o intervalo da cena"),
                     -1, false, true)) {
        view_frame_range(s, v);
        view_sync_locked(v);
    }
    if (ui_menu_item(ICON_NONE, TR("Ir para o quadro atual"), -1, false, true)) {
        float span = v->f1 - v->f0;
        v->f0 = (float)s->frame_current - span * 0.5f;
        v->f1 = v->f0 + span;
        view_sync_locked(v);
    }
}

// The playhead to a frame from the scrubbing region (Limit to Frame Range keeps it in the preview range too).
// Channel sets (channel_set.h, plan item I11): the header button of the Dope Sheet and the Graph Editor. The active set
// filters both editors; a set is made from the selected channels, the selected controls or a whole character, and it
// selects its controls. f is the editor's filter without the set.
static void channel_sets_button(App* app, const AnimFilter* f) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    const ChannelSet* act = channel_set_filter(s);
    char label[128];
    snprintf(label, sizeof label, "%s: %s", TR("Conjunto"), act ? act->name : TR("Nenhum"));
    if (ui_dropdown_button("##chsets", ICON_AN_CHANNEL_SET, label, 0.0f)) igOpenPopup_Str("##chsets_pop", 0);
    ui_tooltip(TR("Conjuntos de canais: mostra no Dope Sheet e no Editor de gráficos só os canais do conjunto ativo"), -1);
    if (!igBeginPopup("##chsets_pop", 0)) return;
    static char s_name[TL_CHSET_NAME_LEN];
    int cur = channel_set_active(s), posed = app->mode == MODE_POSE ? app->edit_object : -1;
    if (igMenuItem_Bool(TR("Nenhum (mostrar tudo)"), NULL, cur < 0, true)) channel_set_set_active(s, -1);
    for (int i = 0; i < channel_set_count(s); i++) {
        const ChannelSet* set = channel_set_get(s, i);
        char item[160];
        snprintf(item, sizeof item, "%s  (%s, %d)##cs%d", set->name, TR(channel_set_kind_name(set->kind)), set->count, i);
        if (igMenuItem_Bool(item, NULL, cur == i, true)) channel_set_set_active(s, i);
    }
    igSeparatorText(TR("Novo conjunto"));
    igSetNextItemWidth(220 * sc);
    igInputTextWithHint("##chname", TR("Nome do conjunto"), s_name, sizeof s_name, 0, NULL, NULL);
    int made = -1, added = 0;
    if (ui_menu_item(ICON_NONE, TR("Dos canais selecionados"), -1, false, true)) {
        made = channel_set_add(s, s_name[0] ? s_name : TR("Canais"), CHSET_CHANNELS);
        added = channel_set_add_selected_channels(s, made, f);
    }
    if (ui_menu_item(ICON_NONE, TR("Dos controles selecionados"), -1, false, true)) {
        made = channel_set_add(s, s_name[0] ? s_name : TR("Controles"), CHSET_CONTROLS);
        added = channel_set_add_selected_controls(s, made, posed);
    }
    int character = posed >= 0 ? posed : s->active;
    if (ui_menu_item(ICON_NONE, TR("Do personagem ativo (todos os controles)"), -1, false, character >= 0)) {
        made = channel_set_add(s, s_name[0] ? s_name : s->objects[character].name, CHSET_CHARACTER);
        added = channel_set_add_character(s, made, character);
    }
    if (made >= 0) {
        if (added) {
            channel_set_set_active(s, made);
            app_set_status(app, TR("Conjunto '%s': %d item(ns)"), channel_set_get(s, made)->name, added);
            undo_push(app, N_("Novo conjunto de canais"));
            s_name[0] = '\0';
        } else {
            channel_set_remove(s, made);
            app_set_status(app, "%s", TR("Nada selecionado para o conjunto"));
        }
    }
    cur = channel_set_active(s);
    if (cur >= 0) {
        igSeparatorText(channel_set_get(s, cur)->name);
        if (ui_menu_item(ICON_NONE, TR("Selecionar os controles do conjunto"), -1, false, true)) {
            int n = channel_set_select_controls(s, cur, igGetIO_Nil()->KeyShift);
            app_set_status(app, TR("%d controle(s) selecionado(s)"), n);
            undo_push(app, N_("Selecionar conjunto"));
        }
        if (ui_menu_item(ICON_NONE, TR("Adicionar os canais selecionados"), -1, false, true) &&
            channel_set_add_selected_channels(s, cur, f))
            undo_push(app, N_("Editar conjunto de canais"));
        if (ui_menu_item(ICON_NONE, TR("Adicionar os controles selecionados"), -1, false, true) &&
            channel_set_add_selected_controls(s, cur, posed))
            undo_push(app, N_("Editar conjunto de canais"));
        if (ui_menu_item(ICON_NONE, TR("Remover os canais selecionados"), -1, false, true) &&
            channel_set_remove_selected_channels(s, cur, f))
            undo_push(app, N_("Editar conjunto de canais"));
        if (ui_menu_item(ICON_NONE, TR("Renomear com o nome acima"), -1, false, s_name[0] != '\0')) {
            channel_set_rename(s, cur, s_name);
            s_name[0] = '\0';
            undo_push(app, N_("Renomear conjunto de canais"));
        }
        if (ui_menu_item(ICON_NONE, TR("Excluir conjunto"), -1, false, true)) {
            channel_set_remove(s, cur);
            undo_push(app, N_("Excluir conjunto de canais"));
        }
    }
    igEndPopup();
}

static void scrub_to(App* app, float frame) {
    const Scene* s = &app->scene;
    int f = (int)lroundf(frame);
    if (s->lock_frame_range && s->use_preview) f = f < s->preview_start ? s->preview_start : (f > s->preview_end ? s->preview_end : f);
    if (f != s->frame_current) app_set_frame(app, f);
}

static int s_tl_drag;   // 0 none, 1 scrubbing, 2 pressed on a key (moves past DRAG_PX), 3 moving markers, 4 box select
static bool s_tl_dragging;
static GpKeyDrag s_tl_gp; // the Grease Pencil keys of a drag
static float s_tl_origin, s_tl_applied, s_tl_x0, s_tl_y0;

// Insert Blank Keyframe on the active Grease Pencil object's active layer (the key menus of the editors).
static void gp_blank_menu_item(App* app) {
    const Scene* s = &app->scene;
    if (s->active < 0 || s->active >= s->object_count || !object_gpencil_c(s, &s->objects[s->active])) return;
    if (ui_menu_item(ICON_BRUSH, TR("Inserir chave em branco"), KM_GP_BLANK_FRAME, false, true)) app_gpencil_blank_frame(app);
    if (ui_menu_item(ICON_DUPLICATE, TR("Duplicar a chave ativa"), -1, false, true)) app_gpencil_duplicate_frame(app);
}

// The timeline, and with animtl the Animation Timeline (ED_ANIM_TIMELINE): the same header and keys, plus the
// animator's toolbar (ui_anim_timeline.c), a row of keys per animated target, bigger keys and the markers of the
// active character.
static void timeline_draw(App* app, float x, float y, float w, float h, bool animtl);

void ui_draw_timeline(App* app, float x, float y, float w, float h) { timeline_draw(app, x, y, w, h, false); }
void ui_draw_anim_timeline(App* app, float x, float y, float w, float h) { timeline_draw(app, x, y, w, h, true); }

// Keys of one target (an object's own curves, or a bone's) for the rows of the Animation Timeline.
typedef struct TargetRow {
    int object, bone;
    char label[96];
    KeyColList keys;
} TargetRow;

typedef struct TargetRows {
    TargetRow* r;
    int n, cap;
} TargetRows;

#define ANIMTL_MAX_ROWS 24

static TargetRow* target_row(Scene* s, TargetRows* l, int object, int bone) {
    for (int i = 0; i < l->n; i++)
        if (l->r[i].object == object && l->r[i].bone == bone) return &l->r[i];
    if (l->n >= ANIMTL_MAX_ROWS) return NULL;
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 8;
        TargetRow* nr = realloc(l->r, sizeof *nr * (size_t)cap);
        if (!nr) return NULL;
        l->r = nr;
        l->cap = cap;
    }
    TargetRow* t = &l->r[l->n++];
    memset(t, 0, sizeof *t);
    t->object = object;
    t->bone = bone;
    Armature* a = bone >= 0 ? anim_object_armature(s, object) : NULL;
    snprintf(t->label, sizeof t->label, "%s", a ? a->bones[bone].name : (object >= 0 ? s->objects[object].name : TR("Cena")));
    return t;
}

typedef struct GpTargets {
    Scene* s;
    TargetRows* rows;
} GpTargets;

static void gp_rows_fn(void* u, int object, int layer, GpFrame* key) {
    (void)layer;
    GpTargets* g = u;
    TargetRow* t = target_row(g->s, g->rows, object, -1);
    if (t) keycol_add(&t->keys, (float)key->frame, gp_anim_keytype_of(key->key_type), key->select);
}

static void rows_fn(Scene* s, const AnimCurveRef* ref, void* u) {
    TargetRow* t = target_row(s, u, ref->object, ref->bone);
    if (!t) return;
    for (int i = 0; i < ref->curve->count; i++) {
        const BezKey* key = &ref->curve->keys[i];
        keycol_add(&t->keys, key->frame, key->type, (key->select & KEY_SEL) != 0);
    }
}

// Selects the keys of one target's curves at frame (extend keeps the rest).
typedef struct RowSel {
    int object, bone;
    float frame;
    bool extend;
} RowSel;

static void row_sel_fn(Scene* s, const AnimCurveRef* ref, void* u) {
    (void)s;
    const RowSel* rs = u;
    bool mine = ref->object == rs->object && ref->bone == rs->bone;
    for (int i = 0; i < ref->curve->count; i++) {
        BezKey* key = &ref->curve->keys[i];
        bool at = mine && (isnan(rs->frame) || fabsf(key->frame - rs->frame) < 0.01f); // NAN: every frame
        if (at) key->select = KEY_SEL;
        else if (!rs->extend) key->select = 0;
    }
}

// A target's keys at rs->frame (NAN: all of them): the F-curves' and, on an object's row, its Grease Pencil's.
static void target_select(Scene* s, const AnimFilter* f, RowSel* rs) {
    anim_each_curve(s, f, row_sel_fn, rs);
    if (!rs->extend) gp_anim_select_all(s, f, 1);
    if (rs->bone >= 0 || rs->object < 0) return;
    GpAnimRow row = { rs->object, -1 };
    bool all = isnan(rs->frame);
    gp_anim_row_select(s, &row, all ? -INFINITY : rs->frame - 0.01f, all ? INFINITY : rs->frame + 0.01f, true);
}

static void timeline_draw(App* app, float x, float y, float w, float h, bool animtl) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 4 * sc));
    if (!ui_area_begin(animtl ? TR("Linha do tempo de animação") : TR("Linha do tempo"), animtl ? "animtl" : "timeline", x, y,
                       w, h, AREA_WINDOW)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    s_graph_menus = false;
    int area = ui_current_area();
    AnimView* view = anim_view(area);
    if (!view->init) {
        view_frame_range(s, view);
        view->init = true;
    }
    app->timeline_hovered |= igIsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);

    // --- Header
    ui_editor_button(app);
    igSameLine(0, 10 * sc);
    if (ui_dropdown_button("##tl_view", 0, TR("Exibir"), 0.0f)) igOpenPopup_Str("##tl_view_pop", 0);
    if (igBeginPopup("##tl_view_pop", 0)) {
        view_menu_items(app, view, true);
        igEndPopup();
    }
    igSameLine(0, 4 * sc);
    if (ui_dropdown_button("##playback", 0, TR("Reprodução"), 0.0f)) igOpenPopup_Str("##play_pop", 0);
    if (igBeginPopup("##play_pop", 0)) {
        playback_popover(app);
        igEndPopup();
    }
    igSameLine(0, 4 * sc);
    if (ui_dropdown_button("##tl_marker_menu", 0, TR("Marcador"), 0.0f)) igOpenPopup_Str("##tl_marker_pop", 0);
    if (igBeginPopup("##tl_marker_pop", 0)) {
        ui_marker_menu(app, area);
        igEndPopup();
    }
    igSameLine(0, 10 * sc);
    static UiRow headers[2]; // the timeline's and the Animation Timeline's
    ui_row_center_begin(&headers[animtl]);
    {
        float fh = igGetFrameHeight();
        bool clicked = ui_icon_button_ex("##autokey", ICON_AN_AUTOKEY, app->autokey, NULL, fh * 1.25f, fh, icon_size(), g_theme.widget,
                                         COL32(115, 31, 31, 255));
        ui_tooltip(app->autokey ? TR("Auto-keying ligado: transformações criam keyframes")
                                : TR("Auto-keying: gravar keyframes ao transformar"),
                   -1);
        if (clicked) app->autokey = !app->autokey;
        igSameLine(0, 0);
        if (ui_dropdown_button("##autokey_opts", 0, "", 0.0f)) igOpenPopup_Str("##autokey_pop", 0);
        if (igBeginPopup("##autokey_pop", 0)) {
            autokey_popover(app);
            igEndPopup();
        }
    }
    igSameLine(0, 10 * sc);
    ui_transport_buttons(app);

    igSameLine(0, 10 * sc);
    int frame = s->frame_current;
    igSetNextItemWidth(70 * sc);
    if (igDragInt("##frame", &frame, 0.3f, s->frame_start, s->frame_end, "%d", 0)) app_set_frame(app, frame);
    igSetItemTooltip(TR("Quadro atual"));
    igSameLine(0, 12 * sc);
    // The preview range toggle; Start / End show the preview range while it is on (as Blender's header).
    {
        float fh = igGetFrameHeight();
        bool clicked = ui_icon_button_ex("##use_preview", ICON_AN_PREVIEW_RANGE, s->use_preview, NULL, fh * 1.25f, fh, icon_size(),
                                         g_theme.widget, COL32(160, 95, 40, 255));
        ui_tooltip(TR("Intervalo de prévia: a reprodução repete só dentro dele"), -1);
        if (clicked) {
            s->use_preview = !s->use_preview;
            if (s->use_preview && s->preview_end <= s->preview_start) {
                s->preview_start = s->frame_start;
                s->preview_end = s->frame_end;
            }
            undo_push(app, N_("Intervalo de prévia"));
        }
    }
    int* pstart = s->use_preview ? &s->preview_start : &s->frame_start;
    int* pend = s->use_preview ? &s->preview_end : &s->frame_end;
    igSameLine(0, 4 * sc);
    igAlignTextToFramePadding();
    igTextUnformatted(TR("Início"), NULL);
    igSameLine(0, 4 * sc);
    igSetNextItemWidth(60 * sc);
    if (igDragInt("##fstart", pstart, 0.3f, 0, 1048574, "%d", 0)) {
        if (*pend < *pstart) *pend = *pstart;
        app_set_frame(app, s->frame_current);
    }
    igSameLine(0, 8 * sc);
    igTextUnformatted(TR("Fim"), NULL);
    igSameLine(0, 4 * sc);
    igSetNextItemWidth(60 * sc);
    if (igDragInt("##fend", pend, 0.3f, 0, 1048574, "%d", 0)) {
        if (*pstart > *pend) *pstart = *pend;
        app_set_frame(app, s->frame_current);
    }
    igSameLine(0, 8 * sc);
    igTextUnformatted("FPS", NULL);
    igSameLine(0, 4 * sc);
    igSetNextItemWidth(50 * sc);
    igDragFloat("##fps", &s->fps, 0.2f, 1.0f, 240.0f, "%.0f", 0);
    igSameLine(0, 14 * sc);
    ui_set_next_corners(ImDrawFlags_RoundCornersLeft);
    if (ui_button(TR("Inserir keyframe"), ICON_AN_KEY_INSERT, 0)) app_insert_keyframe(app);
    ui_tooltip(TR("Inserir keyframe de localização, rotação e escala na camada ativa"), KM_INSERT_KEY);
    igSameLine(0, 1 * sc);
    ui_set_next_corners(ImDrawFlags_RoundCornersRight);
    if (ui_button(TR("Remover"), ICON_AN_KEY_DELETE, 0)) app_delete_keyframe(app);
    ui_tooltip(TR("Remover os keyframes do quadro atual"), KM_DELETE_KEY);
    if (s->layer_count > 1) { // which layer gets the keys, in its color (Maya shows it in the time slider)
        const AnimLayer* L = &s->layers[s->layer_active];
        igSameLine(0, 10 * sc);
        ImVec2_c p = igGetCursorScreenPos();
        float fh = igGetFrameHeight();
        ImDrawList_AddRectFilled(igGetWindowDrawList(), V2(p.x, p.y + 3 * sc), V2(p.x + 6 * sc, p.y + fh - 3 * sc),
                                 igColorConvertFloat4ToU32(V4(L->color[0], L->color[1], L->color[2], 1)), 2 * sc, 0);
        igDummy(V2(8 * sc, fh));
        igSameLine(0, 2 * sc);
        igAlignTextToFramePadding();
        igTextUnformatted(L->name, NULL);
        igSetItemTooltip(TR("Camada de animação ativa: os keyframes vão para ela"));
    }
    ui_row_center_end(&headers[animtl]);
    if (animtl) ui_animtl_toolbar(app); // the animator's tools (ui_anim_timeline.c)

    // --- Scrubbing region (ruler) on top, keys below, markers along the bottom
    ImVec2_c p0 = igGetCursorScreenPos(), avail = igGetContentRegionAvail();
    if (avail.x < 10 || avail.y < 10) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    igInvisibleButton("##tl_area", avail, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    bool hovered = igIsItemHovered(0), active = igIsItemActive();
    ImDrawList* dl = igGetWindowDrawList();
    float x0 = p0.x, x1 = p0.x + avail.x, y0 = p0.y, y1 = p0.y + avail.y;
    // The Animation Timeline keeps a column of names on the left (summary, each target, markers); the frames start after it.
    float col_w = animtl ? fminf(160.0f * sc, avail.x * 0.3f) : 0.0f;
    x0 += col_w;
    float lh = igGetTextLineHeight(), ruler_h = lh + 4 * sc;
    ImGuiIO* io = igGetIO_Nil();
    view_follow(app, view);
    FrameMap m = frame_map(x0, x1, view->f0, view->f1);
    if (frame_view_nav(view, &m, hovered, hovered, NULL, 0.0f)) {
        view_sync_locked(view);
        m = frame_map(x0, x1, view->f0, view->f1);
    }
    if (view->request_frame_all || (hovered && igIsKeyPressed_Bool(ImGuiKey_Home, false) && !io->WantTextInput)) {
        view->request_frame_all = false;
        view_frame_range(s, view);
        view_sync_locked(view);
        m = frame_map(x0, x1, view->f0, view->f1);
    }
    if (hovered && !io->WantTextInput && input_action(app, KM_AE_TOGGLE_SECONDS)) view->show_seconds = !view->show_seconds;
    draw_frame_grid(app, view, dl, &m, y0, y1, ruler_h);

    AnimFilter filter = app_anim_filter(app);
    KeyColList keys = { 0 };
    keycol_gather(s, &filter, &keys);
    const char* character = animtl ? ui_animtl_marker_character(app) : NULL; // the active character's markers
    int shown_markers = 0;
    for (int i = 0; i < s->marker_count; i++) shown_markers += !animtl || !character || at_marker_shown(s, &s->markers[i], character);
    float marker_h = shown_markers && view->show_markers ? lh + 6 * sc : 0.0f;
    // The keys sit in a summary row right under the scrubbing region (Blender's timeline); the Animation Timeline
    // adds a row per animated target below it (the selected objects or bones).
    float key_y = y0 + ruler_h + igGetFrameHeight() * 0.5f + 2 * sc, kr = (animtl ? 6.5f : 5.5f) * sc;
    float hit_frame = 0.0f;
    bool hit = false;
    int hit_row = -1;
    ImVec2_c mouse = io->MousePos;
    bool in_col = animtl && mouse.x < x0; // the names column
    bool in_ruler = mouse.y < y0 + ruler_h && !in_col;
    g_tl_last.drawn = true, g_tl_last.m = m, g_tl_last.ruler_y0 = y0, g_tl_last.ruler_y1 = y0 + ruler_h;
    float summary_y1 = key_y + kr + 2 * sc;
    if (animtl) // the summary row's band
        ImDrawList_AddRectFilled(dl, V2(x0, y0 + ruler_h), V2(x1, summary_y1), theme_with_alpha(g_theme.text, 0.04f), 0, 0);
    for (int pass = 0; pass < 2; pass++) // unselected first, selected on top
        for (int i = 0; i < keys.n; i++) {
            const KeyCol* k = &keys.k[i];
            if (k->sel != (pass == 1)) continue;
            float kx = fx(&m, k->frame);
            if (kx < x0 - kr || kx > x1 + kr) continue;
            draw_key(dl, kx, key_y, kr, k->type, k->sel);
            if (!in_ruler && !in_col && fabsf(mouse.x - kx) <= kr + 2 * sc && fabsf(mouse.y - key_y) <= kr + 3 * sc) {
                hit = true;
                hit_frame = k->frame;
            }
        }
    free(keys.k);
    TargetRows rows = { 0 };
    float rows_bottom = key_y + kr;
    float rh = igGetFrameHeight() * 0.95f, rows_top = summary_y1 + 2 * sc;
    int rows_shown = 0, col_row = -1; // rows that fit; the row under the mouse in the names column (-2: the summary)
    if (animtl) {
        anim_each_curve(s, &filter, rows_fn, &rows);
        GpTargets gt = { s, &rows };
        gp_anim_each_key(s, &filter, gp_rows_fn, &gt);
        float rk = kr * 0.75f;
        for (int r = 0; r < rows.n; r++) {
            float ry = rows_top + rh * ((float)r + 0.5f);
            if (ry + rh * 0.5f > y1 - marker_h - 2 * sc) break;
            rows_shown = r + 1;
            if (r % 2 == 0) ImDrawList_AddRectFilled(dl, V2(x0, ry - rh * 0.5f), V2(x1, ry + rh * 0.5f), theme_with_alpha(g_theme.text, 0.03f), 0, 0);
            if (in_col && fabsf(mouse.y - ry) <= rh * 0.5f) col_row = r;
            for (int pass = 0; pass < 2; pass++)
                for (int i = 0; i < rows.r[r].keys.n; i++) {
                    const KeyCol* k = &rows.r[r].keys.k[i];
                    if (k->sel != (pass == 1)) continue;
                    float kx = fx(&m, k->frame);
                    if (kx < x0 - rk || kx > x1 + rk) continue;
                    draw_key(dl, kx, ry, rk, k->type, k->sel);
                    if (!in_ruler && !in_col && fabsf(mouse.x - kx) <= rk + 2 * sc && fabsf(mouse.y - ry) <= rh * 0.5f) {
                        hit = true;
                        hit_frame = k->frame;
                        hit_row = r;
                    }
                }
            rows_bottom = ry + rh * 0.5f;
        }
        if (in_col && mouse.y >= y0 + ruler_h && mouse.y < summary_y1) col_row = -2;
    }
    int hit_object = hit_row >= 0 ? rows.r[hit_row].object : -1, hit_bone = hit_row >= 0 ? rows.r[hit_row].bone : -1;
    int col_object = col_row >= 0 ? rows.r[col_row].object : -1, col_bone = col_row >= 0 ? rows.r[col_row].bone : -1;
    char col_label[96] = "";
    if (col_row >= 0) snprintf(col_label, sizeof col_label, "%s", rows.r[col_row].label);
    ui_sim_timeline_cache(app, dl, m.x0, m.x1, m.f0, m.ppf, y1 - marker_h); // simulation caches (sim.h)
    { // the sounds' waveform along the bottom (lip sync), over the markers' strip
        float band = fminf(28.0f * sc, (y1 - marker_h - rows_bottom) * 0.6f);
        if (band > 6.0f * sc) ui_seq_waveform_band(app, dl, x0, y1 - marker_h - band, x1, y1 - marker_h, m.f0, m.f1);
    }
    if (view->show_markers) draw_markers(app, dl, &m, y1, animtl, character);
    draw_playhead(app, view, dl, &m, y0, y1);
    if (animtl) { // the names column, over whatever reached past the frames' left edge
        float cx0 = p0.x, pad = 6 * sc, isz = icon_size();
        ImDrawList_AddRectFilled(dl, V2(cx0, y0), V2(x0, y1), g_theme.header_bg, 0, 0);
        ImDrawList_AddRectFilled(dl, V2(cx0, y0), V2(x0, y0 + ruler_h), theme_with_alpha(COL32(0, 0, 0, 255), 0.18f), 0, 0);
        ImDrawList_AddLine(dl, V2(x0 - 0.5f, y0), V2(x0 - 0.5f, y1), theme_with_alpha(COL32(0, 0, 0, 255), 0.45f), 1.0f);
        ImDrawList_PushClipRect(dl, V2(cx0, y0), V2(x0 - 1, y1), true);
        char t[64]; // the ruler's cell: the current frame
        snprintf(t, sizeof t, "%s %d", TR("Quadro"), s->frame_current);
        ImDrawList_AddText_Vec2(dl, V2(cx0 + pad, y0 + (ruler_h - lh) * 0.5f), theme_with_alpha(g_theme.text, 0.75f), t, NULL);
        // a row: hover highlight, icon, name
        #define COL_ROW(ya, yb, icon, icol, label, strong)                                                                          \
            do {                                                                                                                    \
                float ya_ = (ya), yb_ = (yb), cy_ = (ya_ + yb_) * 0.5f;                                                             \
                if (in_col && mouse.y >= ya_ && mouse.y < yb_ && hovered)                                                           \
                    ImDrawList_AddRectFilled(dl, V2(cx0, ya_), V2(x0 - 1, yb_), g_theme.sel_soft, 0, 0);                            \
                icon_draw(dl, (icon), cx0 + pad, cy_ - isz * 0.5f, isz, (icol));                                                    \
                ImDrawList_AddText_Vec2(dl, V2(cx0 + pad + isz + 5 * sc, cy_ - lh * 0.5f),                                          \
                                        (strong) ? g_theme.text : theme_with_alpha(g_theme.text, 0.8f), (label), NULL);             \
            } while (0)
        ImDrawList_AddRectFilled(dl, V2(cx0, y0 + ruler_h), V2(x0 - 1, summary_y1), theme_with_alpha(g_theme.text, 0.04f), 0, 0);
        COL_ROW(y0 + ruler_h, summary_y1, ICON_KEYFRAME_FILLED, g_theme.key, TR("Resumo"), true);
        for (int r = 0; r < rows_shown; r++) {
            float ry = rows_top + rh * ((float)r + 0.5f);
            if (r % 2 == 0) ImDrawList_AddRectFilled(dl, V2(cx0, ry - rh * 0.5f), V2(x0 - 1, ry + rh * 0.5f), theme_with_alpha(g_theme.text, 0.03f), 0, 0);
            bool bone = rows.r[r].bone >= 0;
            COL_ROW(ry - rh * 0.5f, ry + rh * 0.5f, bone ? ICON_BONE : ICON_OBJECT, bone ? g_theme.vp_bone_pose : g_theme.icon_object, rows.r[r].label,
                    false);
        }
        if (rows.n > rows_shown) { // more targets than fit: say how many are hidden
            snprintf(t, sizeof t, TR("+%d ocultos (aumente a área)"), rows.n - rows_shown);
            ImDrawList_AddText_Vec2(dl, V2(cx0 + pad, rows_top + rh * (float)rows_shown + 1 * sc), theme_with_alpha(g_theme.text, 0.45f), t, NULL);
        }
        if (marker_h > 0.0f) COL_ROW(y1 - marker_h, y1, ICON_MARKER, COL32(226, 196, 74, 255), TR("Marcadores"), false);
        #undef COL_ROW
        ImDrawList_PopClipRect(dl);
    }
    for (int r = 0; r < rows.n; r++) free(rows.r[r].keys.k);
    free(rows.r);

    // Markers under the mouse (bottom strip)
    int hit_marker = -1;
    if (marker_h > 0.0f && mouse.y >= y1 - marker_h && !in_col)
        for (int i = 0; i < s->marker_count; i++)
            if ((!animtl || !character || at_marker_shown(s, &s->markers[i], character)) &&
                fabsf(fx(&m, (float)s->markers[i].frame) - mouse.x) <= 6 * sc)
                hit_marker = i;

    // --- Interaction (Blender): the ruler scrubs; below, a click selects keys (Shift toggles, Alt the frame's
    // column, Ctrl the side of the playhead), a drag from a key moves the selection, a drag elsewhere is a box.
    const float DRAG_PX = 5.0f * sc;
    float mouse_frame = ff(&m, mouse.x);
    if (time_modal_update(app, &m, area)) {
        // grab / scale in progress
    } else if (hovered && igIsItemClicked(ImGuiMouseButton_Left)) {
        s_tl_x0 = mouse.x;
        s_tl_y0 = mouse.y;
        s_tl_dragging = false;
        s_tl_applied = 0.0f;
        if (in_col) { // the names column: a target's keys (all frames), or every key on the summary; Shift adds
            if (col_row >= 0) {
                RowSel rs = { col_object, col_bone, NAN, io->KeyShift };
                target_select(s, &filter, &rs);
            } else if (col_row == -2) {
                ed_select_all(s, &filter, 0);
            }
            s_tl_drag = 0;
        } else if (in_ruler) {
            s_tl_drag = 1;
        } else if (hit_marker >= 0) {
            if (!io->KeyShift)
                for (int i = 0; i < s->marker_count; i++) s->markers[i].select = false;
            s->markers[hit_marker].select = !io->KeyShift || !s->markers[hit_marker].select;
            s_tl_drag = s->lock_markers ? 0 : 3; // Lock Markers: selected, not moved
            s_tl_origin = mouse_frame;
        } else if (io->KeyCtrl && !hit) { // action.select_leftright (mode CHECK)
            ed_select_side(s, &filter, (float)s->frame_current, mouse_frame >= (float)s->frame_current, io->KeyShift);
            s_tl_drag = 0;
        } else if (hit && hit_row >= 0) { // a target's row: its keys at that frame (Shift adds), then drag to move
            RowSel rs = { hit_object, hit_bone, hit_frame, io->KeyShift };
            target_select(s, &filter, &rs);
            s_tl_drag = 2;
            s_tl_origin = roundf(hit_frame);
        } else if (hit) {
            bool already = false;
            KeyColList sel = { 0 };
            keycol_gather(s, &filter, &sel);
            for (int i = 0; i < sel.n; i++)
                if (fabsf(sel.k[i].frame - hit_frame) < 0.01f && sel.k[i].sel) already = true;
            free(sel.k);
            if (io->KeyShift && already) { // Shift+click on a selected key deselects it
                ed_box(s, &filter, hit_frame - 0.01f, hit_frame + 0.01f, 2);
            } else if (io->KeyShift || !already) {
                ed_select_at(s, &filter, hit_frame, io->KeyShift);
            }
            s_tl_drag = 2;
            s_tl_origin = roundf(hit_frame);
        } else {
            s_tl_drag = 4; // a click deselects on release, a drag boxes
        }
        gp_anim_drag_end(&s_tl_gp);
        if (s_tl_drag == 2) gp_anim_drag_begin(&s_tl_gp, s, &filter);
    }
    if (active && !s_tl_dragging && (s_tl_drag == 2 || s_tl_drag == 3 || s_tl_drag == 4) &&
        hypotf(mouse.x - s_tl_x0, mouse.y - s_tl_y0) > DRAG_PX)
        s_tl_dragging = true;
    if (active && s_tl_drag == 1) {
        scrub_to(app, mouse_frame);
        igSetMouseCursor(ImGuiMouseCursor_ResizeEW);
    }
    if (active && s_tl_drag == 2 && s_tl_dragging) {
        ui_wrap_request_window(); // continuous grab
        float delta = roundf(mouse_frame - s_tl_origin) - s_tl_applied;
        if (delta != 0.0f) {
            anim_keys_move_selected(s, &filter, delta);
            s_tl_applied += delta;
            gp_anim_drag_set(&s_tl_gp, s, &filter, (int)s_tl_applied);
            app_anim_changed(app);
        }
        igSetMouseCursor(ImGuiMouseCursor_ResizeEW);
    }
    if (active && s_tl_drag == 3 && s_tl_dragging) {
        float delta = roundf(mouse_frame - s_tl_origin) - s_tl_applied;
        if (delta != 0.0f) {
            for (int i = 0; i < s->marker_count; i++)
                if (s->markers[i].select) s->markers[i].frame += (int)delta;
            s_tl_applied += delta;
        }
        igSetMouseCursor(ImGuiMouseCursor_ResizeEW);
    }
    if (active && s_tl_drag == 4 && s_tl_dragging) {
        float r[4]; // under the ruler, in any direction (dragging upward gave the box no height)
        ui_select_box_rect(s_tl_x0, s_tl_y0, mouse.x, mouse.y, y0 + ruler_h, y1, r);
        ui_select_box_rect_draw(dl, r);
    }
    if (igIsItemDeactivated()) {
        if (s_tl_drag == 2 && s_tl_applied != 0.0f) {
            anim_keys_merge_doubles(s, &filter); // what stays on one frame joins (the moved key wins)
            undo_push(app, N_("Mover keyframes"));
        }
        if (s_tl_drag == 3 && s_tl_applied != 0.0f) undo_push(app, N_("Mover marcadores"));
        gp_anim_drag_end(&s_tl_gp);
        if (s_tl_drag == 4 && !s_tl_dragging && !io->KeyShift) ed_select_all(s, &filter, 1); // click on nothing
        if (s_tl_drag == 4 && s_tl_dragging) // one summary row: the box takes every key in its frames
            ed_box(s, &filter, ff(&m, s_tl_x0), mouse_frame, io->KeyCtrl ? 2 : io->KeyShift ? 1 : 0);
        s_tl_drag = 0;
        s_tl_dragging = false;
    }
    bool over_markers = marker_h > 0.0f && mouse.y >= y1 - marker_h;
    if (hovered && !active && !s_tmodal.mode && !io->WantTextInput && over_markers && !s->lock_markers &&
        input_action(app, KM_AE_DUPLICATE)) {
        // Shift+D over the markers duplicates the selected ones and moves the copies (Blender's Markers keymap)
        if (scene_markers_duplicate_selected(s)) marker_modal_begin(area, N_("Duplicar marcadores"), true);
    } else if (hovered && !active && !s_tmodal.mode && !io->WantTextInput) { // G, S, Shift+D, Ctrl+C / V... like the Dope Sheet
        anim_editor_keys(app, &filter, area, false, true);
        if (input_action(app, KM_AE_SELECT_LEFT)) ed_select_side(s, &filter, (float)s->frame_current, false, false);
        if (input_action(app, KM_AE_SELECT_RIGHT)) ed_select_side(s, &filter, (float)s->frame_current, true, false);
    }
    if (hit && !active)
        igSetTooltip(TR("Quadro %.0f — clique seleciona, arraste move; X exclui; botão direito: interpolação e tipo"), hit_frame);
    else if (hovered && !active && col_row >= 0)
        igSetTooltip(TR("%s — clique seleciona todas as keys dele; Shift soma"), col_label);
    else if (hovered && !active && col_row == -2)
        igSetTooltip("%s", TR("Resumo — clique seleciona todas as keys"));

    if (hovered && igIsItemClicked(ImGuiMouseButton_Right)) {
        if (hit_marker >= 0) {
            for (int i = 0; i < s->marker_count; i++) s->markers[i].select = i == hit_marker;
            igOpenPopup_Str("tl_marker", 0);
        } else {
            if (hit) ed_select_at(s, &filter, hit_frame, io->KeyShift || ed_selected_count(s, &filter) > 1);
            igOpenPopup_Str("tl_keys", ImGuiPopupFlags_None);
        }
    }
    if (igBeginPopup("tl_keys", 0)) {
        int n = ed_selected_count(s, &filter);
        igSeparatorText(n ? TR("Keyframes selecionados") : TR("Nenhum keyframe selecionado"));
        igBeginDisabled(n == 0);
        int kinds_n = 0;
        const KeyMenuKind* kinds = timeline_key_submenus(&kinds_n); // easy_flow.h: Extrapolation closes a cycle here too
        for (int i = 0; i < kinds_n; i++) {
            IconId icon = kinds[i] == KEYMENU_INTERP   ? ICON_AN_IP_BEZIER
                          : kinds[i] == KEYMENU_EASING ? ICON_AN_EASE_INOUT
                          : kinds[i] == KEYMENU_TYPE   ? ICON_AN_KT_KEYFRAME
                          : kinds[i] == KEYMENU_HANDLE ? ICON_AN_HD_AUTO_CLAMPED
                                                       : ICON_AN_EX_CYCLE;
            const char* label = kinds[i] == KEYMENU_INTERP   ? N_("Interpolação")
                                : kinds[i] == KEYMENU_EASING ? N_("Easing")
                                : kinds[i] == KEYMENU_TYPE   ? N_("Tipo de keyframe")
                                : kinds[i] == KEYMENU_HANDLE ? N_("Tipo de alça")
                                                             : N_("Extrapolação");
            if (ui_begin_menu(icon, TR(label), true)) {
                key_menus(app, &filter, (int)kinds[i]);
                igEndMenu();
            }
        }
        igSeparator();
        if (ui_menu_item(ICON_DUPLICATE, TR("Copiar"), KM_AE_COPY, false, true)) ed_copy(s, &filter);
        igEndDisabled();
        if (ui_menu_item(ICON_NONE, TR("Colar"), KM_AE_PASTE, false, !ed_clipboard_empty()))
            ed_paste(app, &filter, false, false);
        igBeginDisabled(n == 0);
        if (igMenuItem_Bool(TR("Excluir"), "X", false, true)) app_delete_selected_keys(app);
        igEndDisabled();
        igSeparator();
        if (igMenuItem_Bool(TR("Selecionar todos"), "A", false, true)) ed_select_all(s, &filter, 0);
        if (ui_menu_item(ICON_NONE, TR("Selecionar antes do quadro atual"), KM_AE_SELECT_LEFT, false, true))
            ed_select_side(s, &filter, (float)s->frame_current, false, false);
        if (ui_menu_item(ICON_NONE, TR("Selecionar depois do quadro atual"), KM_AE_SELECT_RIGHT, false, true))
            ed_select_side(s, &filter, (float)s->frame_current, true, false);
        gp_blank_menu_item(app);
        if (igMenuItem_Bool(TR("Adicionar marcador"), "M", false, true)) app_marker_add(app);
        igEndPopup();
    }
    anim_editor_popups(app, &filter);
    if (igBeginPopup("tl_marker", 0)) {
        int sel = -1;
        for (int i = 0; i < s->marker_count; i++)
            if (s->markers[i].select) sel = i;
        if (sel >= 0) {
            igSeparatorText(TR("Marcador"));
            char name[TL_NAME_LEN];
            snprintf(name, sizeof name, "%s", s->markers[sel].name);
            igSetNextItemWidth(160 * sc);
            if (igInputText("##mname", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue | (s->lock_markers ? ImGuiInputTextFlags_ReadOnly : 0), NULL, NULL) &&
                !s->lock_markers) {
                snprintf(s->markers[sel].name, sizeof s->markers[sel].name, "%s", name);
                undo_push(app, N_("Renomear marcador"));
                igCloseCurrentPopup();
            }
            if (igMenuItem_Bool(TR("Ir para o marcador"), NULL, false, true)) app_set_frame(app, s->markers[sel].frame);
            if (igMenuItem_Bool(TR("Excluir marcador"), NULL, false, !s->lock_markers)) app_marker_remove_selected(app);
            if (s->markers[sel].camera[0] && ui_menu_item(ICON_CAMERA, TR("Desligar câmera dos marcadores"), -1, false, true))
                app_marker_camera_unbind(app);
        }
        igEndPopup();
    }
    ui_area_end();
    igPopStyleVar(1);
}

// ---------------------------------------------------------------------------
// Channel rows (Dope Sheet and Graph Editor)
// ---------------------------------------------------------------------------

// The rows of the editor being drawn (anim_channels.h): rebuilt by each editor every frame; the expansion, the
// selection of bone rows and the active channel persist in it.
static AnimChannels s_ch;
static bool s_ch_ready;

static void build_rows(App* app, const AnimFilter* f, bool with_summary) {
    if (!s_ch_ready) {
        anim_channels_init(&s_ch);
        s_ch_ready = true;
    }
    anim_channels_build(&s_ch, &app->scene, f, with_summary, f->layer < 0 && app->scene.layer_count > 1);
}

static ImU32 channel_color(int ch) {
    switch (ch) {
    case CH_LOC_X: case CH_ROT_X: case CH_SCALE_X: return COL32(230, 82, 82, 255);
    case CH_LOC_Y: case CH_ROT_Y: case CH_SCALE_Y: return COL32(120, 210, 70, 255);
    case CH_LOC_Z: case CH_ROT_Z: case CH_SCALE_Z: return COL32(80, 140, 240, 255);
    case CH_ROT_W: return COL32(230, 200, 80, 255);
    default: return COL32(190, 130, 230, 255);
    }
}

static ImU32 row_color(const AnimRow* r) { return r->curve ? channel_color(r->curve->channel) : COL32(200, 200, 200, 255); }

// Selects the keys of a row's curves at frame (within half a frame).
static void row_select_at(const AnimRow* r, float frame, bool select) {
    for (int c = r->first; c < r->first + r->count; c++) {
        FCurve* cu = s_ch.refs[c].curve;
        for (int k = 0; k < cu->count; k++)
            if (fabsf(cu->keys[k].frame - frame) < 0.5f) cu->keys[k].select = select ? KEY_SEL : 0;
    }
}

static void row_select_range(const AnimRow* r, float f0, float f1, bool select) {
    for (int c = r->first; c < r->first + r->count; c++) {
        FCurve* cu = s_ch.refs[c].curve;
        for (int k = 0; k < cu->count; k++)
            if (cu->keys[k].frame >= f0 && cu->keys[k].frame <= f1) cu->keys[k].select = select ? KEY_SEL : 0;
    }
}

// A small checkbox (Blender's channel toggles); returns true when clicked.
static bool chan_checkbox(ImDrawList* dl, float x, float y, float size, bool on, bool hov_row, const char* tip) {
    ImGuiIO* io = igGetIO_Nil();
    bool hov = hov_row && io->MousePos.x >= x && io->MousePos.x < x + size && io->MousePos.y >= y && io->MousePos.y < y + size;
    ImDrawList_AddRectFilled(dl, V2(x, y), V2(x + size, y + size), hov ? g_theme.widget_hover : g_theme.widget, 3.0f, 0);
    if (on) icon_draw_centered(dl, ICON_CHECK, x, y, x + size, y + size, size, g_theme.text);
    if (hov && tip) igSetTooltip("%s", tip);
    return hov && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false);
}

// Channel list gesture: a press on a row selects on release (modifiers as Blender's anim.channels_click), a drag
// becomes a box over the rows, a double-click selects the row's keys and renames objects and bones.
static int s_cl_press = -1, s_cl_area = -1;
static float s_cl_y0;
static bool s_cl_box;
static ImGuiID s_cl_rename;
static int s_cl_rename_obj, s_cl_rename_bone;

// The channel list on the left: expand arrows, the Graph Editor's visibility checkboxes, curve colors, names, mute
// and lock. hovered: the mouse is over the list (and the editor takes input).
static void draw_channels(App* app, ImDrawList* dl, float x0, float y0, float x1, float y1, float row_h, float scroll,
                          bool graph, const AnimFilter* filter, int area, bool hovered) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    ImGuiIO* io = igGetIO_Nil();
    ImDrawList_AddRectFilled(dl, V2(x0, y0), V2(x1, y1), g_theme.region_bg, 0, 0);
    ImDrawList_PushClipRect(dl, V2(x0, y0), V2(x1, y1), true);
    bool click = hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false);
    bool dbl = hovered && igIsMouseDoubleClicked_Nil(ImGuiMouseButton_Left);
    int hover_row = hovered ? (int)floorf((io->MousePos.y - y0 + scroll) / row_h) : -1;
    if (hover_row >= s_ch.row_count) hover_row = -1;
    bool consumed = false; // a toggle took the click
    float box = row_h - 8 * sc;
    for (int i = 0; i < s_ch.row_count; i++) {
        AnimRow* r = &s_ch.rows[i];
        float ry = y0 + i * row_h - scroll;
        if (ry + row_h < y0 || ry > y1) continue;
        bool sel = anim_row_selected(&s_ch, s, r);
        ImU32 bg = r->kind == AROW_SUMMARY ? COL32(48, 66, 90, 255) : r->kind == AROW_OBJECT ? COL32(54, 54, 60, 255)
                   : r->kind == AROW_BONE                             ? COL32(46, 50, 46, 255)
                                                                      : (i & 1 ? COL32(40, 40, 40, 255) : COL32(44, 44, 44, 255));
        if (g_theme.light) bg = theme_with_alpha(bg, 0.25f);
        ImDrawList_AddRectFilled(dl, V2(x0, ry), V2(x1, ry + row_h - 1), bg, 0, 0);
        if (sel && r->kind != AROW_OBJECT) ImDrawList_AddRectFilled(dl, V2(x0, ry), V2(x1, ry + row_h - 1), COL32(90, 130, 200, 70), 0, 0);
        float tx = x0 + 6 * sc + r->indent * 14 * sc;
        bool hov = i == hover_row;
        if (r->expandable) {
            icon_draw(dl, r->expanded ? ICON_DISCLOSURE_DOWN : ICON_DISCLOSURE_RIGHT, tx, ry + (row_h - icon_size()) * 0.5f,
                      icon_size(), g_theme.icon);
            if (hov && click && io->MousePos.x < tx + icon_size()) {
                anim_channels_toggle_expand(&s_ch, r);
                consumed = true;
            }
            tx += icon_size() + 4 * sc;
        }
        // Graph Editor: the visibility checkbox (Blender's ACHANNEL_SETTING_VISIBLE; a group's sets all its curves).
        if (graph && r->kind != AROW_SUMMARY) {
            bool vis = anim_row_visible(&s_ch, r);
            if (chan_checkbox(dl, tx, ry + (row_h - box) * 0.5f, box, vis, hov, TR("Mostrar a curva no gráfico (H oculta, Alt+H mostra todas)"))) {
                anim_row_set_visible(&s_ch, r, !vis);
                undo_push(app, N_("Visibilidade da curva"));
                consumed = true;
            }
            tx += box + 5 * sc;
        }
        if (r->kind == AROW_CURVE) { // the curve's color, as in the graph
            ImDrawList_AddRectFilled(dl, V2(tx, ry + row_h * 0.25f), V2(tx + 4 * sc, ry + row_h * 0.75f), row_color(r), 1, 0);
            tx += 8 * sc;
        } else if (r->kind == AROW_BONE) {
            icon_draw(dl, ICON_BONE, tx, ry + (row_h - icon_size()) * 0.5f, icon_size(), g_theme.icon_data);
            tx += icon_size() + 4 * sc;
        } else if (r->kind == AROW_OBJECT) {
            icon_draw(dl, ICON_OBJECT, tx, ry + (row_h - icon_size()) * 0.5f, icon_size(), g_theme.icon_object);
            tx += icon_size() + 4 * sc;
        }
        bool dim = r->kind == AROW_CURVE && (r->curve->mute || (graph && r->curve->hide));
        ImU32 tc = dim ? g_theme.text_dim : sel ? COL32(255, 255, 255, 255) : g_theme.text;
        if (r->kind == AROW_OBJECT && sel) tc = COL32(255, 175, 60, 255); // a selected object, as the Outliner
        ImDrawList_AddText_Vec2(dl, V2(tx, ry + (row_h - igGetTextLineHeight()) * 0.5f), tc, r->label, NULL);
        // Mute and lock on the right of a curve row.
        if (r->kind == AROW_CURVE) {
            float bx = x1 - 4 * sc;
            for (int t = 0; t < 2; t++) {
                bx -= row_h;
                bool* flag = t == 0 ? &r->curve->lock : &r->curve->mute;
                const char* glyph = t == 0 ? (*flag ? "L" : "l") : (*flag ? "M" : "m");
                ImU32 c = *flag ? COL32(240, 170, 60, 255) : g_theme.text_dim;
                ImDrawList_AddText_Vec2(dl, V2(bx + row_h * 0.3f, ry + (row_h - igGetTextLineHeight()) * 0.5f), c, glyph, NULL);
                if (hov && io->MousePos.x >= bx && io->MousePos.x < bx + row_h) {
                    static const char* tips[2] = { N_("Travar (não editável)"), N_("Silenciar (não avalia)") };
                    igSetTooltip("%s", TR(tips[t]));
                    if (click) {
                        *flag = !*flag;
                        app_anim_changed(app);
                        undo_push(app, N_("Opções do canal"));
                        consumed = true;
                    }
                }
            }
        }
        if (hov && dbl && !consumed && (r->kind == AROW_OBJECT || r->kind == AROW_BONE) && r->object >= 0 &&
            io->MousePos.x >= tx - 4 * sc) {
            s_cl_rename = igGetID_Int(0x5100 + i);
            s_cl_rename_obj = r->object;
            s_cl_rename_bone = r->bone;
            ui_rename_start(s_cl_rename, r->label, tx - 2 * sc, ry, x1 - tx - 2 * row_h);
        }
    }
    // Press / release / drag on the rows (selection), double-click (keys).
    if (click && !consumed && hover_row >= 0) {
        s_cl_press = hover_row;
        s_cl_area = area;
        s_cl_y0 = io->MousePos.y;
        s_cl_box = false;
    } else if (click && !consumed) {
        s_cl_press = -2; // below the rows: a drag boxes, a click deselects
        s_cl_area = area;
        s_cl_y0 = io->MousePos.y;
        s_cl_box = false;
    }
    if (s_cl_area == area && s_cl_press != -1 && igIsMouseDown_Nil(ImGuiMouseButton_Left) && fabsf(io->MousePos.y - s_cl_y0) > 5 * sc)
        s_cl_box = true;
    if (s_cl_area == area && s_cl_press != -1 && s_cl_box && igIsMouseDown_Nil(ImGuiMouseButton_Left)) {
        float a = fminf(s_cl_y0, io->MousePos.y), b = fmaxf(s_cl_y0, io->MousePos.y);
        ui_select_box(dl, V2(x0, a), V2(x1, b));
    }
    if (dbl && hover_row >= 0 && !consumed) { // Blender's anim.channel_select_keys
        anim_channels_select_keys(&s_ch, s, hover_row, io->KeyShift);
        s_cl_press = -1;
    }
    if (s_cl_area == area && s_cl_press != -1 && igIsMouseReleased_Nil(ImGuiMouseButton_Left)) {
        if (s_cl_box) {
            int r0 = (int)floorf((fminf(s_cl_y0, io->MousePos.y) - y0 + scroll) / row_h);
            int r1 = (int)floorf((fmaxf(s_cl_y0, io->MousePos.y) - y0 + scroll) / row_h);
            anim_channels_select_rows(&s_ch, r0, r1, io->KeyCtrl ? 2 : io->KeyShift ? 1 : 0);
        } else if (s_cl_press >= 0) {
            int mode = io->KeyCtrl && io->KeyShift ? ACH_SELECT_CHILDREN
                       : io->KeyCtrl               ? ACH_SELECT_INVERT
                       : io->KeyShift              ? ACH_SELECT_RANGE
                                                   : ACH_SELECT_REPLACE;
            anim_channels_click(&s_ch, s, s_cl_press, mode, !filter->selected_only, app->mode == MODE_OBJECT);
        } else if (!io->KeyShift && !io->KeyCtrl) {
            anim_channels_deselect(&s_ch);
        }
        s_cl_press = -1;
        s_cl_box = false;
    }
    ImDrawList_PopClipRect(dl);
    // The rename field of a double-clicked object or bone (drawn every frame while it is open).
    char name[TL_NAME_LEN];
    if (s_cl_rename && ui_rename_field(s_cl_rename, name, (int)sizeof name)) {
        if (s_cl_rename_bone >= 0) {
            Armature* a = anim_object_armature(s, s_cl_rename_obj);
            if (a && s_cl_rename_bone < a->bone_count) app_rename_bone(app, a, s_cl_rename_bone, name);
        } else if (s_cl_rename_obj >= 0 && s_cl_rename_obj < s->object_count) {
            scene_rename_object(s, s_cl_rename_obj, name);
        }
        undo_push(app, N_("Renomear"));
        s_cl_rename = 0;
    }
}

// Keys over the channel list (Blender's Animation Channels keymap): A / Alt+A / Ctrl+I select channels, X deletes
// them; the Graph Editor's H / Shift+H / Alt+H work in the list and in the graph.
static void channel_keys(App* app, bool in_list, bool graph) {
    if (in_list) {
        if (input_action(app, KM_AE_SELECT_ALL)) anim_channels_select_all(&s_ch, 0);
        if (input_action(app, KM_AE_DESELECT_ALL)) anim_channels_select_all(&s_ch, 1);
        if (input_action(app, KM_AE_SELECT_INVERT)) anim_channels_select_all(&s_ch, 2);
        if (input_action(app, KM_AE_DELETE)) {
            int n = anim_channels_delete(&s_ch, &app->scene);
            if (n) {
                app_anim_changed(app);
                undo_push(app, N_("Excluir canais"));
                app_set_status(app, TR("%d canal(is) excluído(s)"), n);
            }
        }
    }
    if (!graph) return;
    bool hide = input_action(app, KM_AE_HIDE), hide_unsel = input_action(app, KM_AE_HIDE_UNSELECTED);
    if ((hide || hide_unsel) && anim_channels_hide(&s_ch, hide_unsel)) undo_push(app, N_("Ocultar curvas"));
    if (input_action(app, KM_AE_REVEAL) && anim_channels_reveal(&s_ch, true)) undo_push(app, N_("Mostrar curvas"));
}

static void channel_scroll(AnimView* v, bool hovered, float rows_h, float area_h) {
    ImGuiIO* io = igGetIO_Nil();
    if (hovered && io->MouseWheel != 0.0f && !io->KeyCtrl) v->scroll -= io->MouseWheel * 40.0f;
    float max = fmaxf(0.0f, rows_h - area_h);
    v->scroll = clampf(v->scroll, 0.0f, max);
}

// ---------------------------------------------------------------------------
// Dope Sheet / Action Editor
// ---------------------------------------------------------------------------

static void action_editor_header(App* app) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    int obj = app->mode == MODE_POSE ? app->edit_object : s->active;
    if (obj < 0 || obj >= s->object_count) {
        igTextDisabled(TR("Nenhum objeto ativo"));
        return;
    }
    int layer = s->layer_active;
    Object* o = &s->objects[obj];
    Action* act = scene_action(s, o->layer_action[layer]);
    igSetNextItemWidth(170 * sc);
    if (igBeginCombo("##action", act ? act->name : TR("(nenhuma action)"), 0)) {
        for (int i = 0; i < s->action_cap; i++) {
            if (!s->actions[i].used || s->actions[i].is_pose) continue;
            igPushID_Int(i);
            char label[96];
            snprintf(label, sizeof label, "%s%s", s->actions[i].name, scene_action_users(s, i) ? "" : " (0)");
            if (igSelectable_Bool(label, o->layer_action[layer] == i, 0, V2(0, 0))) {
                o->layer_action[layer] = i;
                app_anim_changed(app);
                undo_push(app, N_("Trocar action"));
            }
            igPopID();
        }
        igEndCombo();
    }
    igSetItemTooltip(TR("Action (clipe) do objeto na camada ativa: cada action vira um clipe no AnimGraph"));
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Nova"), ICON_ADD, 0)) {
        char name[TL_ACTION_NAME_LEN];
        snprintf(name, sizeof name, "%.50sAction", o->name);
        int a = act ? scene_copy_action(s, o->layer_action[layer]) : scene_add_action(s, name);
        if (a >= 0) {
            o->layer_action[layer] = a;
            undo_push(app, N_("Nova action"));
        }
    }
    ui_tooltip(TR("Nova action (uma cópia da atual, como no Blender)"), -1);
    igSameLine(0, 4 * sc);
    igBeginDisabled(!act);
    if (ui_icon_button("##action_asset", ICON_AS_BROWSER, false, TR("Marcar a action como asset")) && act)
        app_assets_mark_action(app, o->layer_action[layer]);
    igSameLine(0, 4 * sc);
    if (ui_button(TR("Desvincular"), ICON_CLOSE, 0)) {
        o->layer_action[layer] = -1;
        app_anim_changed(app);
        undo_push(app, N_("Desvincular action"));
    }
    igSameLine(0, 4 * sc);
    if (ui_dropdown_button("##action_ops", ICON_NONE, "", 0.0f)) igOpenPopup_Str("##action_ops_pop", 0);
    ui_tooltip(TR("Operações da action"), -1);
    if (igBeginPopup("##action_ops_pop", 0)) {
        if (ui_menu_item(ICON_AN_MIRROR_ANIM, TR("Espelhar animação..."), -1, false, true))
            ui_mirror_anim_request(app, o->layer_action[layer]);
        igEndPopup();
    }
    igEndDisabled();
    if (!act) return;
    igSameLine(0, 10 * sc);
    char name[TL_ACTION_NAME_LEN];
    snprintf(name, sizeof name, "%s", act->name);
    igSetNextItemWidth(130 * sc);
    if (igInputText("##aname", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue, NULL, NULL) && name[0]) {
        scene_rename_action(s, o->layer_action[layer], name);
        undo_push(app, N_("Renomear action"));
    }
    igSameLine(0, 10 * sc);
    if (igCheckbox(TR("Cíclica"), &act->cyclic)) undo_push(app, N_("Action cíclica"));
    igSetItemTooltip("%s", TR("O clipe repete no AnimGraph. Para repetir na linha do tempo da cena: selecione as keys, "
                              "botão direito > Extrapolação > Ciclo"));
    igSameLine(0, 10 * sc);
    if (igCheckbox(TR("Faixa manual"), &act->manual_range)) {
        if (act->manual_range && act->range_end <= act->range_start) action_key_range(act, &act->range_start, &act->range_end);
        undo_push(app, N_("Faixa da action"));
    }
    if (act->manual_range) {
        igSameLine(0, 4 * sc);
        igSetNextItemWidth(110 * sc);
        if (igDragFloat2("##arange", &act->range_start, 0.2f, -1e6f, 1e6f, "%.0f", 0)) act->revision++;
        if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Faixa da action"));
    }
}

// The Dope Sheet's Grease Pencil rows (gp_anim_rows), under the channel rows.
#define DS_GP_ROWS 128

// The row of a click or of a key on it: the keys with f0 <= frame <= f1.
static void gp_row_select(Scene* s, const GpAnimRow* r, float frame, bool select) {
    gp_anim_row_select(s, r, frame - 0.5f, frame + 0.5f, select);
}

static void gp_selected_at_fn(void* u, int object, int layer, GpFrame* k) {
    (void)object, (void)layer;
    RowSel* rs = u;
    if (k->select && fabsf((float)k->frame - rs->frame) < 0.5f) rs->extend = true; // found
}

static bool gp_row_selected_at(Scene* s, const GpAnimRow* r, float frame) {
    RowSel rs = { 0, 0, frame, false };
    gp_anim_row_each_key(s, r, gp_selected_at_fn, &rs);
    return rs.extend;
}

// Names, under draw_channels' list: an object's header, then its layers (top first). A click makes the object and the
// layer active; L locks the layer, H hides it.
static void draw_gp_channels(App* app, ImDrawList* dl, const GpAnimRow* rows, int n, float x0, float y0, float x1, float y1,
                             float first_y, float row_h, bool hovered) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    ImGuiIO* io = igGetIO_Nil();
    bool click = hovered && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false);
    ImDrawList_PushClipRect(dl, V2(x0, y0), V2(x1, y1), true);
    for (int i = 0; i < n; i++) {
        float ry = first_y + i * row_h;
        if (ry + row_h < y0 || ry > y1) continue;
        GpData* g = object_gpencil(s, &s->objects[rows[i].object]);
        if (!g) continue;
        GpLayer* l = rows[i].layer >= 0 ? &g->layers[rows[i].layer] : NULL;
        bool on = l && s->active == rows[i].object && g->layer_active == rows[i].layer;
        ImU32 bg = !l ? COL32(54, 54, 60, 255) : (i & 1 ? COL32(40, 40, 40, 255) : COL32(44, 44, 44, 255));
        if (g_theme.light) bg = theme_with_alpha(bg, 0.25f);
        ImDrawList_AddRectFilled(dl, V2(x0, ry), V2(x1, ry + row_h - 1), bg, 0, 0);
        if (on) ImDrawList_AddRectFilled(dl, V2(x0, ry), V2(x1, ry + row_h - 1), COL32(90, 130, 200, 70), 0, 0);
        float tx = x0 + 6 * sc + (l ? 14 * sc : 0.0f), ty = ry + (row_h - igGetTextLineHeight()) * 0.5f;
        if (!l) {
            icon_draw(dl, ICON_BRUSH, tx, ry + (row_h - icon_size()) * 0.5f, icon_size(), g_theme.icon_object);
            tx += icon_size() + 4 * sc;
        }
        ImU32 tc = !l && s->objects[rows[i].object].selected ? COL32(255, 175, 60, 255)
                   : l && l->hide                            ? g_theme.text_dim
                   : on                                      ? COL32(255, 255, 255, 255)
                                                             : g_theme.text;
        ImDrawList_AddText_Vec2(dl, V2(tx, ty), tc, l ? l->name : s->objects[rows[i].object].name, NULL);
        bool hov = hovered && io->MousePos.y >= ry && io->MousePos.y < ry + row_h && io->MousePos.y >= y0;
        bool consumed = false;
        if (l) {
            float bx = x1 - 4 * sc;
            for (int t = 0; t < 2; t++) {
                bx -= row_h;
                bool* flag = t == 0 ? &l->lock : &l->hide;
                IconId icon = t == 0 ? (*flag ? ICON_LOCKED : ICON_UNLOCKED) : (*flag ? ICON_EYE_CLOSED : ICON_EYE_OPEN);
                ImU32 c = *flag ? COL32(240, 170, 60, 255) : g_theme.text_dim;
                icon_draw_centered(dl, icon, bx, ry, bx + row_h, ry + row_h, fminf(icon_size(), row_h), c);
                if (hov && io->MousePos.x >= bx && io->MousePos.x < bx + row_h) {
                    igSetTooltip("%s", t == 0 ? TR("Travar") : TR("Ocultar camada"));
                    if (click) {
                        *flag = !*flag;
                        gp_settings_changed(g);
                        undo_push(app, N_("Camada do Grease Pencil"));
                        consumed = true;
                    }
                }
            }
        }
        if (hov && click && !consumed && app->mode == MODE_OBJECT) s->active = rows[i].object;
        if (hov && click && !consumed && l && s->active == rows[i].object) g->layer_active = rows[i].layer;
    }
    ImDrawList_PopClipRect(dl);
}

void ui_draw_dopesheet(App* app, float x, float y, float w, float h) {
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 4 * sc));
    if (!ui_area_begin(TR("Dope Sheet"), "dopesheet", x, y, w, h, AREA_WINDOW)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    s_graph_menus = false;
    int area = ui_current_area();
    AnimView* view = anim_view(area);
    if (!view->init) {
        view_frame_range(s, view);
        view->init = true;
    }
    bool win_hovered = igIsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    app->dopesheet_hovered |= win_hovered;

    // Header: editor, mode, filters
    ui_editor_button(app);
    igSameLine(0, 8 * sc);
    if (ui_dropdown_button("##ds_view", 0, TR("Exibir"), 0.0f)) igOpenPopup_Str("##ds_view_pop", 0);
    if (igBeginPopup("##ds_view_pop", 0)) {
        view_menu_items(app, view, false);
        igEndPopup();
    }
    igSameLine(0, 4 * sc);
    if (ui_dropdown_button("##ds_marker_menu", 0, TR("Marcador"), 0.0f)) igOpenPopup_Str("##ds_marker_pop", 0);
    if (igBeginPopup("##ds_marker_pop", 0)) {
        ui_marker_menu(app, area);
        igEndPopup();
    }
    igSameLine(0, 8 * sc);
    const char* modes[3] = { TR("Dope Sheet"), TR("Editor de action"), TR("Editor de shape keys") };
    int mode = view->shapekey_mode ? 2 : view->action_mode ? 1 : 0;
    igSetNextItemWidth(150 * sc);
    if (igCombo_Str_arr("##dsmode", &mode, modes, 3, -1)) {
        view->action_mode = mode == 1;
        view->shapekey_mode = mode == 2;
    }
    ui_anim_tooltip(app, "ds.mode", NULL);
    anim_ui_drawn("ds.mode", ABAR_DOPESHEET);
    igSameLine(0, 8 * sc);
    igCheckbox(TR("Só selecionados"), &view->only_selected);
    ui_anim_tooltip(app, "ds.only_sel", NULL);
    anim_ui_drawn("ds.only_sel", ABAR_DOPESHEET);
    igSameLine(0, 8 * sc);
    igCheckbox(TR("Todas as camadas"), &view->all_layers);
    ui_anim_tooltip(app, "ds.all_layers", NULL);
    anim_ui_drawn("ds.all_layers", ABAR_DOPESHEET);
    if (view->action_mode) {
        igSameLine(0, 12 * sc);
        action_editor_header(app);
    }
    AnimFilter filter = { view->only_selected, view->all_layers ? -1 : s->layer_active, !view->only_selected, -1 };
    if (view->action_mode) { // the active object's action on the active layer
        filter.object = app->mode == MODE_POSE ? app->edit_object : s->active;
        filter.layer = s->layer_active;
        filter.all_bones = true;
    }
    if (view->shapekey_mode) { // the active object's shape key values (key_blocks["name"].value)
        filter.object = app->mode == MODE_EDIT && app->edit_object >= 0 ? app->edit_object : s->active;
        filter.layer = s->layer_active;
        filter.shape_keys = true;
    }
    igSameLine(0, 8 * sc);
    channel_sets_button(app, &filter);
    filter.set = channel_set_filter(s);

    ImVec2_c p0 = igGetCursorScreenPos(), avail = igGetContentRegionAvail();
    if (avail.x < 60 || avail.y < 20) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    float list_w = fminf(240.0f * sc, avail.x * 0.4f), row_h = igGetFrameHeight();
    float lh = igGetTextLineHeight(), ruler_h = lh + 4 * sc;
    float kx0 = p0.x + list_w, kx1 = p0.x + avail.x, ky0 = p0.y, ky1 = p0.y + avail.y;
    build_rows(app, &filter, true);
    igInvisibleButton("##ds_area", avail, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                              ImGuiButtonFlags_MouseButtonMiddle);
    bool hovered = igIsItemHovered(0), active = igIsItemActive();
    ImGuiIO* io = igGetIO_Nil();
    bool in_keys = io->MousePos.x >= kx0;
    ImDrawList* dl = igGetWindowDrawList();
    view_follow(app, view);
    FrameMap m = frame_map(kx0, kx1, view->f0, view->f1);
    if (frame_view_nav(view, &m, hovered && in_keys, hovered, &view->scroll, 40.0f * sc)) {
        view_sync_locked(view);
        m = frame_map(kx0, kx1, view->f0, view->f1);
    }
    if (hovered && !io->WantTextInput && input_action(app, KM_AE_TOGGLE_SECONDS)) view->show_seconds = !view->show_seconds;
    static GpAnimRow gp_rows[DS_GP_ROWS];
    int gp_n = gp_anim_rows(s, &filter, gp_rows, DS_GP_ROWS);
    channel_scroll(view, hovered && !in_keys, (s_ch.row_count + gp_n) * row_h, ky1 - ky0 - ruler_h);
    draw_frame_grid(app, view, dl, &m, ky0, ky1, ruler_h);
    float rows_y0 = ky0 + ruler_h;

    // Keys per row
    ImDrawList_PushClipRect(dl, V2(kx0, rows_y0), V2(kx1, ky1), true);
    float kr = 5.0f * sc;
    int hit_row = -1;
    float hit_frame = 0.0f;
    KeyColList kc = { 0 };
    for (int i = 0; i < s_ch.row_count; i++) {
        const AnimRow* r = &s_ch.rows[i];
        float ry = rows_y0 + i * row_h - view->scroll, cy = ry + row_h * 0.5f;
        if (ry + row_h < rows_y0 || ry > ky1) continue;
        if (i & 1) ImDrawList_AddRectFilled(dl, V2(kx0, ry), V2(kx1, ry + row_h), COL32(255, 255, 255, 6), 0, 0);
        if (r->kind == AROW_SUMMARY) ImDrawList_AddRectFilled(dl, V2(kx0, ry), V2(kx1, ry + row_h), COL32(70, 100, 150, 40), 0, 0);
        if (r->kind == AROW_CURVE) {
            const FCurve* c = r->curve;
            for (int k = 0; k + 1 < c->count; k++) { // holds: the same value on both keys (Blender's long keyframes)
                if (fabsf(c->keys[k].value - c->keys[k + 1].value) > 1e-5f) continue;
                float a = fx(&m, c->keys[k].frame), b = fx(&m, c->keys[k + 1].frame);
                bool both = (c->keys[k].select & KEY_SEL) && (c->keys[k + 1].select & KEY_SEL);
                ImDrawList_AddRectFilled(dl, V2(a, cy - 2 * sc), V2(b, cy + 2 * sc), both ? COL32(220, 160, 60, 200) : COL32(120, 120, 120, 180), 0, 0);
            }
            for (int k = 0; k < c->count; k++) {
                const BezKey* key = &c->keys[k];
                float kx = fx(&m, key->frame);
                if (kx < kx0 - kr || kx > kx1 + kr) continue;
                draw_key(dl, kx, cy, kr, key->type, (key->select & KEY_SEL) != 0);
                if (fabsf(io->MousePos.x - kx) <= kr + 2 * sc && fabsf(io->MousePos.y - cy) <= row_h * 0.5f) {
                    hit_row = i;
                    hit_frame = key->frame;
                }
            }
        } else {
            kc.n = 0;
            for (int c = r->first; c < r->first + r->count; c++) {
                AnimCurveRef ref = s_ch.refs[c];
                keycol_fn(s, &ref, &kc);
            }
            if (r->kind == AROW_SUMMARY) gp_anim_each_key(s, &filter, gp_keycol_fn, &kc);
            for (int k = 0; k < kc.n; k++) {
                float kx = fx(&m, kc.k[k].frame);
                if (kx < kx0 - kr || kx > kx1 + kr) continue;
                draw_key(dl, kx, cy, kr * (r->kind == AROW_SUMMARY ? 1.1f : 1.0f), kc.k[k].type, kc.k[k].sel);
                if (fabsf(io->MousePos.x - kx) <= kr + 2 * sc && fabsf(io->MousePos.y - cy) <= row_h * 0.5f) {
                    hit_row = i;
                    hit_frame = kc.k[k].frame;
                }
            }
        }
    }
    int hit_gp = -1;
    for (int i = 0; i < gp_n; i++) {
        float ry = rows_y0 + (s_ch.row_count + i) * row_h - view->scroll, cy = ry + row_h * 0.5f;
        if (ry + row_h < rows_y0 || ry > ky1) continue;
        if (i & 1) ImDrawList_AddRectFilled(dl, V2(kx0, ry), V2(kx1, ry + row_h), COL32(255, 255, 255, 6), 0, 0);
        kc.n = 0;
        gp_anim_row_each_key(s, &gp_rows[i], gp_keycol_fn, &kc);
        for (int k = 0; k < kc.n; k++) {
            float kx = fx(&m, kc.k[k].frame);
            if (kx < kx0 - kr || kx > kx1 + kr) continue;
            draw_key(dl, kx, cy, kr, kc.k[k].type, kc.k[k].sel);
            if (fabsf(io->MousePos.x - kx) <= kr + 2 * sc && fabsf(io->MousePos.y - cy) <= row_h * 0.5f) {
                hit_gp = i;
                hit_frame = kc.k[k].frame;
            }
        }
    }
    free(kc.k);
    ImDrawList_PopClipRect(dl);
    if (view->show_markers) draw_markers(app, dl, &m, ky1, false, NULL);
    draw_playhead(app, view, dl, &m, ky0, ky1);
    draw_channels(app, dl, p0.x, rows_y0, kx0 - 1, ky1, row_h, view->scroll, false, &filter, area,
                  hovered && !in_keys && io->MousePos.y >= rows_y0);
    draw_gp_channels(app, dl, gp_rows, gp_n, p0.x, rows_y0, kx0 - 1, ky1, rows_y0 + s_ch.row_count * row_h - view->scroll,
                     row_h, hovered && !in_keys && io->MousePos.y >= rows_y0);
    ImDrawList_AddRectFilled(dl, V2(p0.x, ky0), V2(kx0 - 1, rows_y0), g_theme.header_bg, 0, 0);

    // Interaction in the key area
    static int s_ds_drag;   // 1 scrub, 2 move keys, 3 box
    static float s_ds_x0, s_ds_y0, s_ds_applied, s_ds_origin;
    static GpKeyDrag s_ds_gp;
    static int s_ds_area = -1;
    float mouse_frame = ff(&m, io->MousePos.x);
    bool modal = time_modal_update(app, &m, area);
    if (!modal && hovered && in_keys && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) {
        s_ds_area = area;
        if (io->MousePos.y < rows_y0) {
            s_ds_drag = 1; // the ruler scrubs
        } else if (hit_row >= 0) {
            AnimRow* r = &s_ch.rows[hit_row];
            bool already = false;
            for (int c = r->first; c < r->first + r->count && !already; c++) {
                const FCurve* cu = s_ch.refs[c].curve;
                int k = fcurve_find_key(cu, hit_frame);
                already = k >= 0 && (cu->keys[k].select & KEY_SEL);
            }
            bool summary = r->kind == AROW_SUMMARY;
            for (int i = 0; summary && !already && i < gp_n; i++) already = gp_row_selected_at(s, &gp_rows[i], hit_frame);
            if (!io->KeyShift && !already) ed_select_all(s, &filter, 1);
            bool on = !(io->KeyShift && already);
            row_select_at(r, hit_frame, on);
            if (summary) gp_anim_box(s, &filter, hit_frame - 0.5f, hit_frame + 0.5f, on ? 1 : 2);
            if (io->KeyAlt) { // Alt+click: every key on that frame (Blender's column select)
                for (int i = 0; i < s_ch.row_count; i++) row_select_at(&s_ch.rows[i], hit_frame, true);
                gp_anim_box(s, &filter, hit_frame - 0.5f, hit_frame + 0.5f, 1);
            }
            s_ds_drag = 2;
            s_ds_origin = roundf(hit_frame);
            s_ds_applied = 0.0f;
            gp_anim_drag_end(&s_ds_gp);
            gp_anim_drag_begin(&s_ds_gp, s, &filter);
        } else if (hit_gp >= 0) { // a Grease Pencil row's key
            bool already = gp_row_selected_at(s, &gp_rows[hit_gp], hit_frame);
            if (!io->KeyShift && !already) ed_select_all(s, &filter, 1);
            gp_row_select(s, &gp_rows[hit_gp], hit_frame, !(io->KeyShift && already));
            if (io->KeyAlt) {
                for (int i = 0; i < s_ch.row_count; i++) row_select_at(&s_ch.rows[i], hit_frame, true);
                gp_anim_box(s, &filter, hit_frame - 0.5f, hit_frame + 0.5f, 1);
            }
            s_ds_drag = 2;
            s_ds_origin = roundf(hit_frame);
            s_ds_applied = 0.0f;
            gp_anim_drag_end(&s_ds_gp);
            gp_anim_drag_begin(&s_ds_gp, s, &filter);
        } else if (io->KeyCtrl) { // action.select_leftright: the keys on the clicked side of the playhead
            ed_select_side(s, &filter, (float)s->frame_current, mouse_frame >= (float)s->frame_current, io->KeyShift);
            s_ds_drag = 0;
        } else {
            s_ds_drag = 3;
            s_ds_x0 = io->MousePos.x;
            s_ds_y0 = io->MousePos.y;
        }
    }
    if (s_ds_area == area && active) {
        if (s_ds_drag == 1) scrub_to(app, mouse_frame);
        if (s_ds_drag == 2) {
            float delta = roundf(mouse_frame - s_ds_origin) - s_ds_applied;
            if (delta != 0.0f) {
                anim_keys_move_selected(s, &filter, delta);
                s_ds_applied += delta;
                gp_anim_drag_set(&s_ds_gp, s, &filter, (int)s_ds_applied);
                app_anim_changed(app);
            }
            igSetMouseCursor(ImGuiMouseCursor_ResizeEW);
        }
        if (s_ds_drag == 3) {
            ui_select_box(dl, V2(s_ds_x0, s_ds_y0), io->MousePos);
        }
    }
    if (s_ds_area == area && igIsMouseReleased_Nil(ImGuiMouseButton_Left) && s_ds_drag) {
        if (s_ds_drag == 2 && s_ds_applied != 0.0f) {
            anim_keys_merge_doubles(s, &filter); // what stays on one frame joins (the moved key wins)
            undo_push(app, N_("Mover keyframes"));
        }
        gp_anim_drag_end(&s_ds_gp);
        if (s_ds_drag == 3) {
            float bx0 = fminf(s_ds_x0, io->MousePos.x), bx1 = fmaxf(s_ds_x0, io->MousePos.x);
            float by0 = fminf(s_ds_y0, io->MousePos.y), by1 = fmaxf(s_ds_y0, io->MousePos.y);
            bool moved = bx1 - bx0 > 3 * sc || by1 - by0 > 3 * sc;
            if (!io->KeyShift && !io->KeyCtrl) ed_select_all(s, &filter, 1);
            if (moved) {
                float f0 = ff(&m, bx0), f1 = ff(&m, bx1);
                for (int i = 0; i < s_ch.row_count; i++) {
                    float ry = rows_y0 + i * row_h - view->scroll;
                    if (ry + row_h < by0 || ry > by1) continue;
                    row_select_range(&s_ch.rows[i], f0, f1, !io->KeyCtrl);
                    if (s_ch.rows[i].kind == AROW_SUMMARY) gp_anim_box(s, &filter, f0, f1, io->KeyCtrl ? 2 : 1);
                }
                for (int i = 0; i < gp_n; i++) {
                    float ry = rows_y0 + (s_ch.row_count + i) * row_h - view->scroll;
                    if (ry + row_h < by0 || ry > by1) continue;
                    gp_anim_row_select(s, &gp_rows[i], f0, f1, !io->KeyCtrl);
                }
            }
        }
        s_ds_drag = 0;
    }
    if (hovered && !modal && !io->WantTextInput) {
        if (in_keys) {
            anim_editor_keys(app, &filter, area, false, false);
            if (input_action(app, KM_AE_SELECT_LEFT)) ed_select_side(s, &filter, (float)s->frame_current, false, false);
            if (input_action(app, KM_AE_SELECT_RIGHT)) ed_select_side(s, &filter, (float)s->frame_current, true, false);
        } else {
            channel_keys(app, true, false);
            if (s_ch.row_count == 0) hit_row = -1;
        }
        if (input_action(app, KM_AE_FRAME_ALL) || view->request_frame_all) {
            view->request_frame_all = false;
            KeyColList all = { 0 };
            keycol_gather(s, &filter, &all);
            if (all.n) {
                float a = 1e9f, b = -1e9f;
                for (int i = 0; i < all.n; i++) {
                    a = fminf(a, all.k[i].frame);
                    b = fmaxf(b, all.k[i].frame);
                }
                float mg = fmaxf(2.0f, (b - a) * 0.05f);
                view->f0 = a - mg;
                view->f1 = b + mg;
            } else {
                view_frame_range(s, view);
            }
            free(all.k);
        }
    }
    if (hovered && in_keys && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) && !modal) {
        if (hit_row >= 0) row_select_at(&s_ch.rows[hit_row], hit_frame, true);
        if (hit_gp >= 0) gp_row_select(s, &gp_rows[hit_gp], hit_frame, true);
        igOpenPopup_Str("##ds_menu", 0);
    }
    if (igBeginPopup("##ds_menu", 0)) {
        igSeparatorText(TR("Keyframes"));
        if (ui_begin_menu(ICON_AN_IP_BEZIER, TR("Interpolação"), true)) {
            key_menus(app, &filter, 0);
            igEndMenu();
        }
        if (ui_begin_menu(ICON_AN_EASE_INOUT, TR("Easing"), true)) {
            key_menus(app, &filter, 3);
            igEndMenu();
        }
        if (ui_begin_menu(ICON_AN_HD_AUTO_CLAMPED, TR("Tipo de alça"), true)) {
            key_menus(app, &filter, 1);
            igEndMenu();
        }
        if (ui_begin_menu(ICON_AN_KT_KEYFRAME, TR("Tipo de keyframe"), true)) {
            key_menus(app, &filter, 2);
            igEndMenu();
        }
        if (ui_begin_menu(ICON_AN_EX_CYCLE, TR("Extrapolação"), true)) {
            key_menus(app, &filter, 4);
            igEndMenu();
        }
        igSeparator();
        if (ui_menu_item(ICON_DUPLICATE, TR("Copiar"), KM_AE_COPY, false, true)) ed_copy(s, &filter);
        if (ui_menu_item(ICON_NONE, TR("Colar"), KM_AE_PASTE, false, !ed_clipboard_empty()))
            ed_paste(app, &filter, false, false);
        if (ui_menu_item(ICON_NONE, TR("Colar espelhado"), KM_AE_PASTE_FLIPPED, false, !ed_clipboard_empty()))
            ed_paste(app, &filter, false, true);
        if (ui_menu_item(ICON_NONE, TR("Espelhar no quadro atual"), KM_AE_MIRROR, false, true)) {
            anim_keys_mirror_selected(s, &filter, (float)s->frame_current);
            app_anim_changed(app);
            undo_push(app, N_("Espelhar keyframes"));
        }
        if (ui_menu_item(ICON_AN_MIRROR_ANIM, TR("Espelhar animação..."), -1, false, true)) ui_mirror_anim_request(app, -1);
        if (ui_menu_item(ICON_NONE, TR("Encaixar no quadro"), KM_AE_SNAP, false, true)) {
            anim_keys_snap_selected(s, &filter);
            app_anim_changed(app);
            undo_push(app, N_("Encaixar keyframes"));
        }
        if (ui_menu_item(ICON_NONE, TR("Limpar canais"), KM_AE_CLEAN, false, true)) {
            anim_keys_clean(s, &filter, 0.001f);
            app_anim_changed(app);
            undo_push(app, N_("Limpar canais"));
        }
        igSeparator();
        gp_blank_menu_item(app);
        if (ui_menu_item(ICON_TRASH, TR("Excluir"), KM_AE_DELETE, false, true) && ed_delete_selected(s, &filter)) {
            app_anim_changed(app);
            undo_push(app, N_("Excluir keyframes"));
        }
        igEndPopup();
    }
    anim_editor_popups(app, &filter);
    ui_area_end();
    igPopStyleVar(1);
}

// ---------------------------------------------------------------------------
// Graph Editor
// ---------------------------------------------------------------------------

typedef struct GraphMap {
    FrameMap fm;
    float y0, y1, v0, v1; // screen top / bottom and the values there (v1 at the top)
} GraphMap;

static float gy(const GraphMap* g, float v) { return g->y1 - (v - g->v0) / (g->v1 - g->v0) * (g->y1 - g->y0); }
static float gv(const GraphMap* g, float y) { return g->v0 + (g->y1 - y) / (g->y1 - g->y0) * (g->v1 - g->v0); }

// Graph Editor > Normalize: a curve drawn as (value - mid) / half, Blender's (value + offset) * factor. The factors
// are computed once per draw (norm_update) and read frozen everywhere else in it; while keys are dragged, and with
// Auto Normalization off, they are not recomputed, so the keys follow the mouse.
static bool s_norm_on;

static void curve_norm(FCurve* c, float* mid, float* half) {
    *mid = 0.0f;
    *half = 1.0f;
    if (!s_norm_on) return;
    float off, fac = fcurve_normalization(c, FCURVE_NORM_FREEZE, 0.0f, 0.0f, &off);
    *mid = -off;
    *half = 1.0f / fac;
}

// Set per Graph Editor draw: "Só curvas selecionadas" is on and some curve is selected.
static bool s_sel_curves_only;
static bool s_ge_moving; // keys were being dragged in the last Graph Editor draw (Normalize stays frozen)

static bool curve_shown(const AnimCurveRef* r) {
    return !r->curve->hide && (!s_sel_curves_only || r->curve->select);
}

// R / S in the Graph Editor (relatório #104, Blender's transform.rotate / resize there): the selected keys (with their
// handles) and handles turn or scale about the pivot, on screen (the curves as drawn: frames and normalized values), from
// a copy of the curves taken at the start (no drift; a right click or Esc puts it back). Pivot: the selection's
// bounding box center, the 2D cursor (the current frame, value 0) or each key's own point (individual centers).
static struct {
    bool pending, active;
    int area, mode;       // 1 rotate, 2 scale
    float px, py, a0, d0; // the pivot on screen; the mouse's angle and distance from it at the start
    int n;
    FCurve** curves;
    BezKey** keys;        // each curve's keys as they were
    int* counts;
} s_ge_xf;
static int s_ge_pivot; // 0 bounding box center, 1 2D cursor, 2 individual centers
// G and S of the Graph Editor constrained as Blender's: X only in time (frames), Y only in value; the same key again
// frees it. 0 free, 1 X, 2 Y (each modal starts free).
static int s_ge_axis;

// X / Y pressed during a G or S of the Graph Editor (the keys go to the modal, not to Delete or another tool)
static void graph_axis_keys(void) {
    if (igIsKeyPressed_Bool(ImGuiKey_X, false)) s_ge_axis = s_ge_axis == 1 ? 0 : 1;
    if (igIsKeyPressed_Bool(ImGuiKey_Y, false)) s_ge_axis = s_ge_axis == 2 ? 0 : 2;
}

// The constraint's line through (x, y) across the curves' area, as Blender draws it (time red, value green)
static void graph_axis_line(ImDrawList* dl, float x, float y, float x0, float y0, float x1, float y1, float sc) {
    if (s_ge_axis == 1) ImDrawList_AddLine(dl, V2(x0, y), V2(x1, y), COL32(230, 80, 80, 200), 1.0f * sc);
    if (s_ge_axis == 2) ImDrawList_AddLine(dl, V2(x, y0), V2(x, y1), COL32(110, 200, 90, 200), 1.0f * sc);
}

static void graph_xf_request(int area, int mode) {
    s_ge_xf.pending = true;
    s_ge_xf.area = area;
    s_ge_xf.mode = mode;
}

static void graph_xf_free(void) {
    for (int i = 0; i < s_ge_xf.n; i++) free(s_ge_xf.keys[i]);
    free(s_ge_xf.curves);
    free(s_ge_xf.keys);
    free(s_ge_xf.counts);
    s_ge_xf.curves = NULL;
    s_ge_xf.keys = NULL;
    s_ge_xf.counts = NULL;
    s_ge_xf.n = 0;
    s_ge_xf.active = false;
}

// A point (frame, value) of a curve moved on screen about (cx, cy): turned by ang (mode 1) or scaled by k.
static void graph_xf_point(const GraphMap* g, float mid, float half, float* f, float* v, float cx, float cy, float ang, float k) {
    float x = fx(&g->fm, *f), y = gy(g, (*v - mid) / half), dx = x - cx, dy = y - cy, nx, ny;
    if (s_ge_xf.mode == 1) {
        float c = cosf(ang), s = sinf(ang);
        nx = dx * c - dy * s;
        ny = dx * s + dy * c;
    } else { // S X: only in time; S Y: only in value
        nx = s_ge_axis == 2 ? dx : dx * k;
        ny = s_ge_axis == 1 ? dy : dy * k;
    }
    *f = g->fm.f0 + (cx + nx - g->fm.x0) / g->fm.ppf;
    *v = gv(g, cy + ny) * half + mid;
}

static bool graph_xf_begin(App* app, const GraphMap* g, float mx, float my) {
    graph_xf_free();
    int cap = s_ch.ref_count > 0 ? s_ch.ref_count : 1;
    s_ge_xf.curves = malloc(sizeof *s_ge_xf.curves * (size_t)cap);
    s_ge_xf.keys = calloc((size_t)cap, sizeof *s_ge_xf.keys);
    s_ge_xf.counts = malloc(sizeof *s_ge_xf.counts * (size_t)cap);
    if (!s_ge_xf.curves || !s_ge_xf.keys || !s_ge_xf.counts) {
        graph_xf_free();
        return false;
    }
    float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
    for (int i = 0; i < s_ch.ref_count; i++) {
        FCurve* c = s_ch.refs[i].curve;
        if (!curve_shown(&s_ch.refs[i]) || c->lock || !fcurve_has_selected(c)) continue;
        BezKey* copy = malloc(sizeof *copy * (size_t)(c->count ? c->count : 1));
        if (!copy) continue;
        memcpy(copy, c->keys, sizeof *copy * (size_t)c->count);
        int k = s_ge_xf.n++;
        s_ge_xf.curves[k] = c;
        s_ge_xf.keys[k] = copy;
        s_ge_xf.counts[k] = c->count;
        float mid, half;
        curve_norm(c, &mid, &half);
        for (int j = 0; j < c->count; j++) { // the selected points on screen
            const BezKey* key = &c->keys[j];
            float pts[3][2] = { { key->frame, key->value }, { key->lx, key->ly }, { key->rx, key->ry } };
            bool use[3] = { (key->select & KEY_SEL) != 0, (key->select & KEY_SEL_LEFT) != 0, (key->select & KEY_SEL_RIGHT) != 0 };
            for (int p = 0; p < 3; p++) {
                if (!use[p]) continue;
                float x = fx(&g->fm, pts[p][0]), y = gy(g, (pts[p][1] - mid) / half);
                x0 = fminf(x0, x), x1 = fmaxf(x1, x), y0 = fminf(y0, y), y1 = fmaxf(y1, y);
            }
        }
    }
    if (!s_ge_xf.n || x0 > x1) {
        graph_xf_free();
        return false;
    }
    if (s_ge_pivot == 1) {
        s_ge_xf.px = fx(&g->fm, (float)app->scene.frame_current);
        s_ge_xf.py = gy(g, 0.0f);
    } else {
        s_ge_xf.px = 0.5f * (x0 + x1);
        s_ge_xf.py = 0.5f * (y0 + y1);
    }
    s_ge_xf.a0 = atan2f(my - s_ge_xf.py, mx - s_ge_xf.px);
    s_ge_xf.d0 = fmaxf(hypotf(mx - s_ge_xf.px, my - s_ge_xf.py), 4.0f);
    s_ge_xf.active = true;
    s_ge_axis = 0;
    return true;
}

// The curves from their copies, transformed for the mouse at (mx, my) (Ctrl: 5 degree / 0.1 steps).
static void graph_xf_apply(const GraphMap* g, float mx, float my, bool snap, float* shown) {
    float ang = atan2f(my - s_ge_xf.py, mx - s_ge_xf.px) - s_ge_xf.a0;
    float k = hypotf(mx - s_ge_xf.px, my - s_ge_xf.py) / s_ge_xf.d0;
    if (snap) ang = roundf(ang / (5.0f * 3.14159265f / 180.0f)) * (5.0f * 3.14159265f / 180.0f), k = roundf(k * 10.0f) / 10.0f;
    *shown = s_ge_xf.mode == 1 ? -ang * 180.0f / 3.14159265f : k; // degrees counter-clockwise on screen, as Blender shows
    for (int i = 0; i < s_ge_xf.n; i++) {
        FCurve* c = s_ge_xf.curves[i];
        if (c->count != s_ge_xf.counts[i]) continue; // changed meanwhile (an undo): left alone
        memcpy(c->keys, s_ge_xf.keys[i], sizeof *c->keys * (size_t)c->count);
        float mid, half;
        curve_norm(c, &mid, &half);
        for (int j = 0; j < c->count; j++) {
            BezKey* key = &c->keys[j];
            if (!(key->select & KEY_SEL_ANY)) continue;
            float cx = s_ge_xf.px, cy = s_ge_xf.py;
            if (s_ge_pivot == 2) cx = fx(&g->fm, key->frame), cy = gy(g, (key->value - mid) / half);
            if (key->select & KEY_SEL) { // the key with its handles (about its own point they only turn)
                if (s_ge_pivot != 2) graph_xf_point(g, mid, half, &key->frame, &key->value, cx, cy, ang, k);
                graph_xf_point(g, mid, half, &key->lx, &key->ly, cx, cy, ang, k);
                graph_xf_point(g, mid, half, &key->rx, &key->ry, cx, cy, ang, k);
                if (s_ge_pivot == 2 && (key->hl == HANDLE_AUTO || key->hl == HANDLE_AUTO_CLAMPED || key->hl == HANDLE_PLATEAU)) key->hl = key->hr = HANDLE_ALIGNED;
            } else { // handles alone: auto ones become aligned, vector ones free (as moving them does)
                if (key->select & KEY_SEL_LEFT) {
                    graph_xf_point(g, mid, half, &key->lx, &key->ly, cx, cy, ang, k);
                    if (key->hl == HANDLE_AUTO || key->hl == HANDLE_AUTO_CLAMPED || key->hl == HANDLE_PLATEAU) key->hl = key->hr = HANDLE_ALIGNED;
                    if (key->hl == HANDLE_VECTOR) key->hl = HANDLE_FREE;
                }
                if (key->select & KEY_SEL_RIGHT) {
                    graph_xf_point(g, mid, half, &key->rx, &key->ry, cx, cy, ang, k);
                    if (key->hr == HANDLE_AUTO || key->hr == HANDLE_AUTO_CLAMPED || key->hr == HANDLE_PLATEAU) key->hl = key->hr = HANDLE_ALIGNED;
                    if (key->hr == HANDLE_VECTOR) key->hr = HANDLE_FREE;
                }
            }
            key->lx = fminf(key->lx, key->frame); // each handle stays on its side
            key->rx = fmaxf(key->rx, key->frame);
        }
        fcurve_sort_keep(c);
    }
}

static void deselect_curves(void) {
    for (int i = 0; i < s_ch.ref_count; i++)
        s_ch.refs[i].curve->select = false;
}

// Ghost curves (Maya's buffer curves, fcurve_studio.h): a stored copy of curves, drawn faint behind the live ones,
// that can be swapped with them. "Curva fantasma ao editar" stores the selected curves when a drag of keys begins, so
// the curve of before the edit stays visible.
static CurveGhosts s_buffer;
static bool s_auto_ghost;

static void buffer_store(App* app, const AnimFilter* f) {
    int n = curve_ghosts_store(&s_buffer, &app->scene, f, true);
    app_set_status(app, TR("Buffer: %d curva(s) guardada(s)"), n);
}

static void buffer_swap(App* app) {
    if (curve_ghosts_swap(&s_buffer, &app->scene)) {
        app_anim_changed(app);
        undo_push(app, N_("Trocar com o buffer"));
    }
}

static void draw_curve(ImDrawList* dl, const GraphMap* g, const FCurve* c, bool stepped, float mid, float half, ImU32 col,
                       float thick) {
    float x = g->fm.x0, step = 2.0f;
    ImVec2_c pts[1024];
    int n = 0;
    for (; x <= g->fm.x1 + step && n < 1024; x += step) {
        float f = ff(&g->fm, x);
        float v = stepped ? fcurve_eval_stepped(c, f) : fcurve_eval(c, f);
        pts[n++] = V2(x, gy(g, (v - mid) / half));
    }
    if (n >= 2) ImDrawList_AddPolyline(dl, pts, n, col, thick, 0);
}

// The Graph Editor's side panel (N, ui_sidebar.c): the active F-curve and its active keyframe, as Blender's F-Curve tab.
static void graph_side_tab(App* app) {
    const AnimCurveRef* r = NULL;
    for (int i = 0; i < s_ch.ref_count && !r; i++)
        if (s_ch.refs[i].curve == s_ch.active_curve) r = &s_ch.refs[i];
    for (int i = 0; i < s_ch.ref_count && !r; i++) // no active channel: the first selected curve
        if (s_ch.refs[i].curve->select) r = &s_ch.refs[i];
    if (!r) {
        igTextDisabled("%s", TR("Nenhuma curva ativa: clique num canal."));
        return;
    }
    FCurve* c = r->curve;
    char label[160];
    rig_channel_label(&app->scene, r->object, c->bone, c->channel, c->prop, label, sizeof label);
    igSeparatorText(TR("F-curve"));
    igTextWrapped("%s", label);
    bool changed = false, done = false;
    int ex = c->pre;
    const char* en[EXTRAP_COUNT];
    for (int i = 0; i < EXTRAP_COUNT; i++) en[i] = TR(extrap_names[i]);
    if (ui_prop_combo(TR("Extrapolação"), &ex, en, EXTRAP_COUNT)) {
        c->pre = c->post = (uint8_t)ex;
        changed = done = true;
    }
    int k = -1; // the active keyframe: the last selected key of the curve
    for (int i = 0; i < c->count; i++)
        if (c->keys[i].select & KEY_SEL) k = i;
    igSeparatorText(TR("Keyframe ativo"));
    if (k < 0) {
        igTextDisabled("%s", TR("Nenhuma key selecionada nesta curva."));
    } else {
        BezKey* key = &c->keys[k];
        float frame = key->frame, value = key->value;
        if (ui_prop_float(TR("Quadro"), &frame, 0.1f, -1e6f, 1e6f, "%.2f")) { // the handles move with the key
            key->lx += frame - key->frame;
            key->rx += frame - key->frame;
            key->frame = frame;
            changed = true;
        }
        done |= ui_prop_edited();
        if (ui_prop_float(TR("Valor"), &value, 0.01f, -1e9f, 1e9f, "%.3f")) {
            key->ly += value - key->value;
            key->ry += value - key->value;
            key->value = value;
            changed = true;
        }
        done |= ui_prop_edited();
        const char* names[INTERP_COUNT];
        for (int i = 0; i < INTERP_COUNT; i++) names[i] = TR(interp_names[i]);
        int v = key->interp;
        if (ui_prop_combo(TR("Interpolação"), &v, names, INTERP_COUNT)) key->interp = (uint8_t)v, changed = done = true;
        if (key->interp >= INTERP_SINE) {
            for (int i = 0; i < EASE_COUNT; i++) names[i] = TR(easing_names[i]);
            v = key->easing;
            if (ui_prop_combo(TR("Easing"), &v, names, EASE_COUNT)) key->easing = (uint8_t)v, changed = done = true;
        }
        for (int i = 0; i < HANDLE_COUNT; i++) names[i] = TR(handle_names[i]);
        v = key->hl;
        if (ui_prop_combo(TR("Alça esquerda"), &v, names, HANDLE_COUNT)) key->hl = (uint8_t)v, changed = done = true;
        v = key->hr;
        if (ui_prop_combo(TR("Alça direita"), &v, names, HANDLE_COUNT)) key->hr = (uint8_t)v, changed = done = true;
        for (int i = 0; i < KEYTYPE_COUNT; i++) names[i] = TR(keytype_names[i]);
        v = key->type;
        if (ui_prop_combo(TR("Tipo"), &v, names, KEYTYPE_COUNT)) key->type = (uint8_t)v, changed = done = true;
    }
    if (changed) {
        fcurve_sort(c);
        fcurve_handles_recalc(c);
        action_touch(r->action);
        app_anim_changed(app);
    }
    if (done) undo_push(app, N_("Keyframe"));
}

void ui_draw_graph_editor(App* app, float x, float y, float w, float h) {
    s_graph_menus = true;
    Scene* s = &app->scene;
    float sc = app->ui_scale;
    igPushStyleVar_Vec2(ImGuiStyleVar_WindowPadding, V2(6 * sc, 4 * sc));
    if (!ui_area_begin(TR("Editor de gráficos"), "graph", x, y, w, h, AREA_WINDOW)) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    int area = ui_current_area();
    AnimView* view = anim_view(area);
    if (!view->init) {
        view_frame_range(s, view);
        view->v0 = -2.0f;
        view->v1 = 2.0f;
        view->init = true;
    }
    app->graph_hovered |= igIsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    AnimFilter filter = { view->only_selected, view->all_layers ? -1 : s->layer_active, !view->only_selected, -1 };

    // Header: F-curves or Drivers (Blender's Drivers editor is a mode of the Graph Editor)
    if (app->driver_editor_request) {
        view->drivers = true;
        app->driver_editor_request = false;
    }
    ui_editor_button(app);
    igSameLine(0, 8 * sc);
    {
        static const char* gmodes[2] = { N_("F-curves"), N_("Drivers") };
        const char* gm[2] = { TR(gmodes[0]), TR(gmodes[1]) };
        int gmode = view->drivers ? 1 : 0;
        igSetNextItemWidth(110 * sc);
        if (igCombo_Str_arr("##gmode", &gmode, gm, 2, -1)) view->drivers = gmode == 1;
    }
    igSameLine(0, 8 * sc);
    if (view->drivers) {
        igCheckbox(TR("Só selecionados"), &view->only_selected);
        ui_draw_driver_editor(app, view->only_selected);
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    int hide_request = 0;
    if (ui_dropdown_button("##ge_view", 0, TR("Exibir"), 0.0f)) igOpenPopup_Str("##ge_view_pop", 0);
    if (igBeginPopup("##ge_view_pop", 0)) {
        view_menu_items(app, view, false);
        igSeparator();
        // Applied once the rows of this editor are built (below).
        if (ui_menu_item(ICON_EYE_CLOSED, TR("Ocultar curvas selecionadas"), KM_AE_HIDE, false, true)) hide_request = 1;
        if (ui_menu_item(ICON_EYE_CLOSED, TR("Ocultar curvas não selecionadas"), KM_AE_HIDE_UNSELECTED, false, true))
            hide_request = 2;
        if (ui_menu_item(ICON_EYE_OPEN, TR("Mostrar curvas ocultas"), KM_AE_REVEAL, false, true)) hide_request = 3;
        igSeparator();
        if (igCheckbox(TR("Prévia em degraus (blocking)"), &s->anim_stepped)) app_anim_changed(app);
        igCheckbox(TR("Curva fantasma ao editar"), &s_auto_ghost);
        igSetItemTooltip(TR("Ao arrastar, girar ou escalar keyframes, guarda no buffer a curva de antes (mostrada em cinza)"));
        igEndPopup();
    }
    igSameLine(0, 4 * sc);
    if (ui_dropdown_button("##ge_marker_menu", 0, TR("Marcador"), 0.0f)) igOpenPopup_Str("##ge_marker_pop", 0);
    if (igBeginPopup("##ge_marker_pop", 0)) {
        ui_marker_menu(app, -1); // the Graph Editor has no marker strip to move them along
        igEndPopup();
    }
    igSameLine(0, 8 * sc);
    channel_sets_button(app, &filter);
    filter.set = channel_set_filter(s);
    igSameLine(0, 8 * sc);
    igCheckbox(TR("Só selecionados"), &view->only_selected);
    igSameLine(0, 8 * sc);
    // Blender's Normalize toggle with its Auto (use_auto_normalization) next to it.
    igCheckbox(TR("Normalizar"), &view->normalize);
    ui_anim_tooltip(app, "graph.normalize", NULL);
    anim_ui_drawn("graph.normalize", ABAR_GRAPH);
    igSameLine(0, 4 * sc);
    igBeginDisabled(!view->normalize);
    igCheckbox(TR("Auto##norm"), &view->auto_normalize);
    igEndDisabled();
    igSetItemTooltip(TR("Recalcula a normalização depois de cada edição (desligado: a escala fica congelada)"));
    igSameLine(0, 8 * sc);
    igCheckbox(TR("Alças"), &view->show_handles);
    ui_anim_tooltip(app, "graph.handles_show", NULL);
    anim_ui_drawn("graph.handles_show", ABAR_GRAPH);
    igSameLine(0, 8 * sc);
    // Blender's Pivot Point of the Graph Editor (R and S turn and scale about it)
    static const char* const pivots[3] = { N_("Centro da caixa"), N_("Cursor 2D"), N_("Centros individuais") };
    igSetNextItemWidth(130 * sc);
    if (igBeginCombo("##gepivot", TR(pivots[s_ge_pivot]), 0)) {
        for (int i = 0; i < 3; i++)
            if (igSelectable_Bool(TR(pivots[i]), s_ge_pivot == i, 0, V2(0, 0))) s_ge_pivot = i;
        igEndCombo();
    }
    ui_anim_tooltip(app, "graph.pivot", NULL);
    anim_ui_drawn("graph.pivot", ABAR_GRAPH);
    igSameLine(0, 8 * sc);
    igCheckbox(TR("Só curvas selecionadas"), &view->only_sel_curves);
    ui_anim_tooltip(app, "graph.only_sel_curves", NULL);
    anim_ui_drawn("graph.only_sel_curves", ABAR_GRAPH);
    igSameLine(0, 12 * sc);
    // The blend slider (Tween Machine and the other blends, subchat AN-B): it lives on the Animation Timeline's Spline
    // group; the Graph Editor shows it only while no Animation Timeline drew it (no tool twice on screen).
    if (!anim_ui_drawn_last_frame("spline.blend", ABAR_ANIM_TIMELINE)) {
        ui_animtl_blend_slider(app, ABAR_GRAPH);
        igSameLine(0, 10 * sc);
    }
    igSameLine(0, 10 * sc);
    if (ui_button(TR("Guardar buffer"), ICON_FILE_SAVE, 0)) {
        buffer_store(app, &filter);
        anim_ui_used("graph.buffer_store");
    }
    ui_anim_tooltip(app, "graph.buffer_store", NULL);
    anim_ui_drawn("graph.buffer_store", ABAR_GRAPH);
    igSameLine(0, 4 * sc);
    igBeginDisabled(s_buffer.count == 0);
    if (ui_button(TR("Trocar"), ICON_LOOP, 0)) buffer_swap(app);
    igEndDisabled();
    ui_anim_tooltip(app, "graph.buffer_swap", NULL);
    anim_ui_drawn("graph.buffer_swap", ABAR_GRAPH);
    igSameLine(0, 10 * sc);
    if (ui_dropdown_button("##gtools", 0, TR("Curvas"), 0.0f)) igOpenPopup_Str("##graph_tools", 0);

    ImVec2_c p0 = igGetCursorScreenPos(), avail = igGetContentRegionAvail();
    if (avail.x < 60 || avail.y < 20) {
        ui_area_end();
        igPopStyleVar(1);
        return;
    }
    float list_w = fminf(240.0f * sc, avail.x * 0.4f), row_h = igGetFrameHeight();
    float lh = igGetTextLineHeight(), ruler_h = lh + 4 * sc;
    float kx0 = p0.x + list_w, kx1 = p0.x + avail.x, ky0 = p0.y, ky1 = p0.y + avail.y;
    build_rows(app, &filter, false);
    if (hide_request == 1 || hide_request == 2) {
        if (anim_channels_hide(&s_ch, hide_request == 2)) undo_push(app, N_("Ocultar curvas"));
    } else if (hide_request == 3 && anim_channels_reveal(&s_ch, true)) {
        undo_push(app, N_("Mostrar curvas"));
    }
    // Normalize: the factors of this draw (frozen while keys are dragged, or with Auto off).
    s_norm_on = view->normalize;
    if (s_norm_on && view->auto_normalize && !s_ge_moving) {
        int nf = s->use_preview ? FCURVE_NORM_PREVIEW : 0;
        for (int i = 0; i < s_ch.ref_count; i++)
            fcurve_normalization(s_ch.refs[i].curve, nf, (float)s->preview_start, (float)s->preview_end, NULL);
        for (int i = 0; i < s_buffer.count; i++)
            fcurve_normalization(&s_buffer.items[i].copy, nf, (float)s->preview_start, (float)s->preview_end, NULL);
    }
    s_sel_curves_only = false;
    if (view->only_sel_curves)
        for (int i = 0; i < s_ch.ref_count && !s_sel_curves_only; i++)
            s_sel_curves_only = !s_ch.refs[i].curve->hide && s_ch.refs[i].curve->select;
    igInvisibleButton("##ge_area", avail, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                              ImGuiButtonFlags_MouseButtonMiddle);
    bool hovered = igIsItemHovered(0), active = igIsItemActive();
    ImGuiIO* io = igGetIO_Nil();
    bool in_curves = io->MousePos.x >= kx0;
    ImDrawList* dl = igGetWindowDrawList();
    view_follow(app, view);
    GraphMap g = { frame_map(kx0, kx1, view->f0, view->f1), ky0 + ruler_h, ky1, view->v0, view->v1 };
    // Navigation, as Blender's Graph Editor: the wheel zooms time and values around the mouse, Ctrl+wheel scrolls
    // through time, Shift+wheel scrolls the values; the middle button pans both, Ctrl+middle drag zooms (horizontal
    // motion the time, vertical the values) around the press point.
    {
        static UiNav2D s_gnav;
        float ndx, ndy, nz, nax, nay;
        int nav = ui_nav2d(&s_gnav, hovered && in_curves, true, &ndx, &ndy, &nz, &nax, &nay);
        float vspan = view->v1 - view->v0, h = g.y1 - g.y0 > 1.0f ? g.y1 - g.y0 : 1.0f;
        if (hovered && in_curves && io->MouseWheel != 0.0f) {
            if (io->KeyShift) {
                float dv = io->MouseWheel * vspan * 0.1f;
                view->v0 += dv;
                view->v1 += dv;
            } else {
                float vat = gv(&g, io->MousePos.y);
                ui_time_wheel(&view->f0, &view->f1, kx0, kx1, io->MousePos.x, io->MouseWheel, io->KeyCtrl, false, NULL,
                              0.0f, 0.01f);
                if (!io->KeyCtrl) ui_axis_zoom(&view->v0, &view->v1, vat, powf(0.85f, io->MouseWheel));
            }
        }
        if (nav == UI_NAV_PAN) {
            float df = ndx / g.fm.ppf, dv = ndy / h * vspan;
            view->f0 -= df;
            view->f1 -= df;
            view->v0 += dv;
            view->v1 += dv;
        } else if (nav == UI_NAV_ZOOM) {
            const Prefs* pr = &app->prefs;
            float kf = ui_nav_zoom_factor(io->MouseDelta.x, 0.0f, pr->zoom_sensitivity, pr->invert_zoom);
            float kv = ui_nav_zoom_factor(0.0f, io->MouseDelta.y, pr->zoom_sensitivity, pr->invert_zoom);
            ui_axis_zoom(&view->f0, &view->f1, ff(&g.fm, nax), 1.0f / kf);
            ui_axis_zoom(&view->v0, &view->v1, gv(&g, nay), 1.0f / kv);
        }
        if (view->f1 - view->f0 < 0.01f) view->f1 = view->f0 + 0.01f;
        if (view->v1 - view->v0 < 1e-5f) view->v1 = view->v0 + 1e-5f;
        g.fm = frame_map(kx0, kx1, view->f0, view->f1);
        g.v0 = view->v0;
        g.v1 = view->v1;
    }
    view_sync_locked(view);
    if (hovered && !io->WantTextInput && input_action(app, KM_AE_SIDEBAR)) view->side.open = !view->side.open;
    if (hovered && !io->WantTextInput && input_action(app, KM_AE_TOGGLE_SECONDS)) view->show_seconds = !view->show_seconds;
    channel_scroll(view, hovered && !in_curves, s_ch.row_count * row_h, ky1 - ky0 - ruler_h);
    draw_frame_grid(app, view, dl, &g.fm, ky0, ky1, ruler_h);
    ImDrawList_PushClipRect(dl, V2(kx0, g.y0), V2(kx1, g.y1), true);
    // Value grid
    float span = view->v1 - view->v0, vstep = powf(10.0f, floorf(log10f(span / 4.0f)));
    if (span / vstep > 10.0f) vstep *= 2.0f;
    if (span / vstep > 10.0f) vstep *= 2.5f;
    for (float v = floorf(view->v0 / vstep) * vstep; v <= view->v1; v += vstep) {
        float yy = gy(&g, v);
        ImDrawList_AddLine(dl, V2(kx0, yy), V2(kx1, yy), fabsf(v) < vstep * 0.01f ? COL32(255, 255, 255, 40) : COL32(255, 255, 255, 14), 1.0f);
        char lbl[32];
        snprintf(lbl, sizeof lbl, "%g", fabsf(v) < vstep * 0.01f ? 0.0f : v);
        ImDrawList_AddText_Vec2(dl, V2(kx0 + 3 * sc, yy - lh - 1), g_theme.text_dim, lbl, NULL);
    }
    // Buffer curves (faint), then the curves: unselected first, the selected on top with their keys and handles.
    for (int i = 0; i < s_buffer.count; i++) {
        float mid, half;
        curve_norm(&s_buffer.items[i].copy, &mid, &half);
        draw_curve(dl, &g, &s_buffer.items[i].copy, false, mid, half, COL32(160, 160, 160, 70), 1.5f * sc);
    }
    float kr = 4.0f * sc, hr = 3.0f * sc;
    typedef struct Hit {
        FCurve* curve;
        int key, part; // part: 0 key, 1 left handle, 2 right handle, -1 curve body
        float mid, half;
    } Hit;
    // Keys and handles win over the curve body whenever one is within reach (a near miss must not take the whole curve).
    const float key_reach = 12.0f * sc, handle_reach = 10.0f * sc, body_reach = 5.0f * sc;
    Hit hit = { NULL, -1, -1, 0, 1 }, body = { NULL, -1, -1, 0, 1 };
    float best = 1e9f, best_body = 1e9f;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < s_ch.ref_count; i++) {
            const AnimCurveRef* r = &s_ch.refs[i];
            if (!curve_shown(r)) continue;
            FCurve* c = r->curve;
            bool csel = c->select || fcurve_has_selected(c);
            if (csel != (pass == 1)) continue;
            float mid, half;
            curve_norm(c, &mid, &half);
            ImU32 col = csel ? channel_color(c->channel) : theme_with_alpha(channel_color(c->channel), 0.45f);
            if (c->mute) col = theme_with_alpha(col, 0.3f);
            draw_curve(dl, &g, c, s->anim_stepped, mid, half, col, csel ? 2.0f * sc : 1.3f * sc);
            // The curve body under the mouse (for selecting a curve and Ctrl+click keying)
            float cyv = gy(&g, (fcurve_eval(c, ff(&g.fm, io->MousePos.x)) - mid) / half);
            float d = fabsf(cyv - io->MousePos.y);
            if (d < body_reach && d < best_body) {
                best_body = d;
                body.curve = c;
                body.mid = mid;
                body.half = half;
            }
            for (int k = 0; k < c->count; k++) {
                const BezKey* key = &c->keys[k];
                float px = fx(&g.fm, key->frame), py = gy(&g, (key->value - mid) / half);
                bool ksel = (key->select & KEY_SEL) != 0;
                bool handles = view->show_handles && csel && key->interp == INTERP_BEZIER && (key->select & KEY_SEL_ANY);
                if (handles || (view->show_handles && csel && k > 0 && c->keys[k - 1].interp == INTERP_BEZIER &&
                                (key->select & KEY_SEL_ANY))) {
                    for (int side = 0; side < 2; side++) {
                        if (side == 0 && k == 0) continue;
                        float hx = fx(&g.fm, side ? key->rx : key->lx), hy = gy(&g, ((side ? key->ry : key->ly) - mid) / half);
                        bool hs = (key->select & (side ? KEY_SEL_RIGHT : KEY_SEL_LEFT)) != 0;
                        ImDrawList_AddLine(dl, V2(px, py), V2(hx, hy), hs ? COL32(255, 200, 120, 220) : COL32(200, 200, 200, 120), 1.0f);
                        ImDrawList_AddCircleFilled(dl, V2(hx, hy), hr, hs ? COL32(255, 200, 120, 255) : COL32(30, 30, 30, 255), 10);
                        ImDrawList_AddCircle(dl, V2(hx, hy), hr, COL32(220, 220, 220, 220), 10, 1.0f);
                        float hd = hypotf(hx - io->MousePos.x, hy - io->MousePos.y);
                        if (hd < handle_reach && hd < best) {
                            best = hd;
                            hit.curve = c;
                            hit.key = k;
                            hit.part = side ? 2 : 1;
                            hit.mid = mid;
                            hit.half = half;
                        }
                    }
                }
                ImU32 kc;
                float ks;
                key_style(key->type, ksel, &kc, &ks);
                ImDrawList_AddCircleFilled(dl, V2(px, py), kr * ks, ksel ? kc : COL32(20, 20, 20, 255), 12);
                ImDrawList_AddCircle(dl, V2(px, py), kr * ks, ksel ? COL32(0, 0, 0, 255) : COL32(230, 230, 230, 255), 12, 1.0f);
                float kd = hypotf(px - io->MousePos.x, py - io->MousePos.y);
                if (kd < key_reach && kd < best + 2 * sc) { // a key just behind its own handle still wins
                    best = kd;
                    hit.curve = c;
                    hit.key = k;
                    hit.part = 0;
                    hit.mid = mid;
                    hit.half = half;
                }
            }
        }
    if (!hit.curve) hit = body;
    // Gesture state. 1 scrub, 2 move keys, 3 box select, 4 pressed on a curve body (a click selects the curve, a drag
    // becomes a box). Moving keys and the box start only past DRAG_PX, so a slightly shaky click stays a click.
    static int s_ge_drag;
    static bool s_ge_dragging;
    static float s_ge_x0, s_ge_y0, s_ge_df, s_ge_dv;
    static int s_ge_area = -1;
    static FCurve* s_ge_curve;
    const float DRAG_PX = 5.0f * sc;
    // Hover feedback: the key or handle a click would take, else the curve.
    if (hovered && in_curves && io->MousePos.y >= g.y0 && hit.curve && s_ge_drag == 0) {
        if (hit.key >= 0) {
            const BezKey* key = &hit.curve->keys[hit.key];
            float hf = hit.part == 0 ? key->frame : hit.part == 1 ? key->lx : key->rx;
            float hv = hit.part == 0 ? key->value : hit.part == 1 ? key->ly : key->ry;
            ImDrawList_AddCircle(dl, V2(fx(&g.fm, hf), gy(&g, (hv - hit.mid) / hit.half)), (hit.part == 0 ? kr : hr) + 3.0f * sc,
                                 COL32(255, 255, 255, 200), 16, 1.5f * sc);
        } else {
            draw_curve(dl, &g, hit.curve, s->anim_stepped, hit.mid, hit.half, COL32(255, 255, 255, 60), 4.0f * sc);
        }
    }
    ImDrawList_PopClipRect(dl);
    draw_playhead(app, view, dl, &g.fm, ky0, ky1);
    draw_channels(app, dl, p0.x, g.y0, kx0 - 1, ky1, row_h, view->scroll, true, &filter, area,
                  hovered && !in_curves && io->MousePos.y >= g.y0);
    ImDrawList_AddRectFilled(dl, V2(p0.x, ky0), V2(kx0 - 1, g.y0), g_theme.header_bg, 0, 0);

    // Interaction: click selects (keys, handles, curves), drag moves the selection, empty drag boxes, the ruler scrubs.
    bool keys_ok = hovered && in_curves && !io->WantTextInput;
    if (s_ge_grab.pending && s_ge_grab.area == area) { // G / Shift+D: the modal move starts at the mouse
        s_ge_grab.pending = false;
        s_ge_area = area;
        s_ge_x0 = io->MousePos.x;
        s_ge_y0 = io->MousePos.y;
        s_ge_df = s_ge_dv = 0.0f;
        s_ge_drag = 5;
        s_ge_dragging = true;
        s_ge_axis = 0;
        if (s_auto_ghost) curve_ghosts_store(&s_buffer, s, &filter, true);
    }
    bool ge_grab = s_ge_drag == 5 && s_ge_area == area;
    if (ge_grab) {
        ui_wrap_request_window();
        float total_df = (io->MousePos.x - s_ge_x0) / g.fm.ppf;
        float total_dv = -(io->MousePos.y - s_ge_y0) / (g.y1 - g.y0) * (view->v1 - view->v0);
        bool confirm = igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || igIsKeyPressed_Bool(ImGuiKey_Enter, false) ||
                       igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false);
        bool cancel = igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false);
        graph_axis_keys(); // G X: only in time, G Y: only in value
        if (s_ge_axis == 1) total_dv = 0.0f;
        if (s_ge_axis == 2) total_df = 0.0f;
        graph_axis_line(dl, s_ge_x0, s_ge_y0, kx0, g.y0, kx1, g.y1, sc);
        if (cancel) total_df = total_dv = 0.0f; // back where they started
        float sdf = roundf(total_df);
        // Copies still on their originals' frames would join them when the curve is sorted: after Shift+D the value
        // waits until they leave the frame (or the confirm, where a key moved on its own frame replaces the original)
        if (s_ge_grab.push_on_cancel && sdf == 0.0f && !confirm && !cancel) {
            sdf = s_ge_df;
            total_dv = s_ge_dv;
        }
        float ddf = sdf - s_ge_df, ddv = total_dv - s_ge_dv;
        if (ddf != 0.0f || ddv != 0.0f) {
            for (int i = 0; i < s_ch.ref_count; i++) {
                const AnimCurveRef* r = &s_ch.refs[i];
                if (!curve_shown(r) || r->curve->lock || !fcurve_has_selected(r->curve)) continue;
                float mid, half;
                curve_norm(r->curve, &mid, &half);
                fcurve_translate_selected(r->curve, ddf, ddv * half);
                if (r->action) action_touch(r->action);
            }
            s_ge_df = sdf;
            s_ge_dv = total_dv;
            app_anim_changed(app);
        }
        igSetMouseCursor(ImGuiMouseCursor_ResizeAll);
        if (confirm || cancel) {
            anim_keys_merge_doubles(s, &filter);
            if (confirm || s_ge_grab.push_on_cancel) undo_push(app, s_ge_grab.label);
            s_ge_drag = 0;
            s_ge_dragging = false;
        }
    }
    // R / S: rotate or scale the selected keys and handles about the pivot (graph_xf_*)
    if (s_ge_xf.pending && s_ge_xf.area == area) {
        s_ge_xf.pending = false;
        if (s_auto_ghost && !ge_grab) curve_ghosts_store(&s_buffer, s, &filter, true);
        if (!ge_grab && !graph_xf_begin(app, &g, io->MousePos.x, io->MousePos.y))
            app_set_status(app, "%s", TR("Selecione keyframes ou alças"));
    }
    bool xf_busy = s_ge_xf.active && s_ge_xf.area == area;
    if (xf_busy) {
        bool confirm = igIsMouseClicked_Bool(ImGuiMouseButton_Left, false) || igIsKeyPressed_Bool(ImGuiKey_Enter, false) ||
                       igIsKeyPressed_Bool(ImGuiKey_KeypadEnter, false);
        bool cancel = igIsMouseClicked_Bool(ImGuiMouseButton_Right, false) || igIsKeyPressed_Bool(ImGuiKey_Escape, false);
        float shown = 0.0f;
        if (cancel) { // as they were
            for (int i = 0; i < s_ge_xf.n; i++)
                if (s_ge_xf.curves[i]->count == s_ge_xf.counts[i]) {
                    memcpy(s_ge_xf.curves[i]->keys, s_ge_xf.keys[i], sizeof(BezKey) * (size_t)s_ge_xf.counts[i]);
                    fcurve_sort_keep(s_ge_xf.curves[i]);
                }
        } else {
            if (s_ge_xf.mode == 2) graph_axis_keys(); // S X / S Y (a turn has no axis in a 2D editor, as in Blender)
            graph_xf_apply(&g, io->MousePos.x, io->MousePos.y, io->KeyCtrl, &shown);
        }
        if (s_ge_xf.mode == 2) graph_axis_line(dl, s_ge_xf.px, s_ge_xf.py, kx0, g.y0, kx1, g.y1, sc);
        for (int i = 0; i < s_ch.ref_count; i++)
            for (int k = 0; k < s_ge_xf.n; k++)
                if (s_ch.refs[i].curve == s_ge_xf.curves[k] && s_ch.refs[i].action) action_touch(s_ch.refs[i].action);
        app_anim_changed(app);
        // the pivot and the line to the mouse, as Blender draws them
        ImU32 pc = COL32(255, 255, 255, 200);
        ImDrawList_AddLine(dl, V2(s_ge_xf.px - 6 * sc, s_ge_xf.py), V2(s_ge_xf.px + 6 * sc, s_ge_xf.py), pc, 1.5f * sc);
        ImDrawList_AddLine(dl, V2(s_ge_xf.px, s_ge_xf.py - 6 * sc), V2(s_ge_xf.px, s_ge_xf.py + 6 * sc), pc, 1.5f * sc);
        ImDrawList_AddLine(dl, V2(s_ge_xf.px, s_ge_xf.py), io->MousePos, COL32(255, 255, 255, 90), 1.0f * sc);
        char tip[64];
        if (s_ge_xf.mode == 1) snprintf(tip, sizeof tip, TR("Girar: %.1f°  (Ctrl: passos de 5°)"), shown);
        else if (s_ge_axis == 1) snprintf(tip, sizeof tip, TR("Escalar no tempo (X): %.2f"), shown);
        else if (s_ge_axis == 2) snprintf(tip, sizeof tip, TR("Escalar no valor (Y): %.2f"), shown);
        else snprintf(tip, sizeof tip, TR("Escalar: %.2f  (Ctrl: passos de 0,1)"), shown);
        igSetTooltip("%s", tip);
        if (confirm) {
            anim_keys_merge_doubles(s, &filter);
            undo_push(app, s_ge_xf.mode == 1 ? N_("Girar keyframes") : N_("Escalar keyframes"));
            graph_xf_free();
        } else if (cancel) {
            graph_xf_free();
        }
    }
    if (!ge_grab && !xf_busy && keys_ok && igIsMouseClicked_Bool(ImGuiMouseButton_Left, false)) {
        s_ge_area = area;
        s_ge_x0 = io->MousePos.x;
        s_ge_y0 = io->MousePos.y;
        s_ge_df = s_ge_dv = 0.0f;
        s_ge_dragging = false;
        s_ge_curve = NULL;
        if (io->MousePos.y < g.y0) {
            s_ge_drag = 1;
        } else if (io->KeyCtrl && hit.curve) { // Ctrl+click on a curve: a key there, on the curve's value
            float f = roundf(ff(&g.fm, io->MousePos.x));
            int k = fcurve_insert(hit.curve, f, fcurve_eval(hit.curve, f));
            if (k >= 0) {
                app_anim_changed(app);
                undo_push(app, N_("Inserir keyframe"));
            }
            s_ge_drag = 0;
        } else if (hit.curve && hit.key >= 0) {
            BezKey* key = &hit.curve->keys[hit.key];
            uint8_t bit = hit.part == 0 ? KEY_SEL : hit.part == 1 ? KEY_SEL_LEFT : KEY_SEL_RIGHT;
            bool already = (key->select & bit) != 0;
            if (!io->KeyShift && !already) {
                anim_keys_select_all(s, &filter, 1);
                deselect_curves();
            }
            if (io->KeyShift && already) key->select &= (uint8_t)~bit;
            else key->select |= bit;
            hit.curve->select = true;
            s_ge_drag = 2;
        } else if (hit.curve) { // the curve body: decided on release (click selects it, drag boxes)
            s_ge_curve = hit.curve;
            s_ge_drag = 4;
        } else {
            s_ge_drag = 3;
        }
    }
    if (s_ge_area == area && active && !s_ge_dragging && (s_ge_drag == 2 || s_ge_drag == 3 || s_ge_drag == 4) &&
        hypotf(io->MousePos.x - s_ge_x0, io->MousePos.y - s_ge_y0) > DRAG_PX) {
        s_ge_dragging = true;
        if (s_ge_drag == 4) s_ge_drag = 3;
        if (s_ge_drag == 2 && s_auto_ghost) curve_ghosts_store(&s_buffer, s, &filter, true);
    }
    if (s_ge_area == area && active) {
        if (s_ge_drag == 1) scrub_to(app, ff(&g.fm, io->MousePos.x));
        if (s_ge_drag == 2 && s_ge_dragging) {
            ui_wrap_request_window(); // continuous grab
            // Time snaps to whole frames for keys; values follow the mouse (in each curve's normalized units).
            float total_df = (io->MousePos.x - s_ge_x0) / g.fm.ppf;
            float total_dv = -(io->MousePos.y - s_ge_y0) / (g.y1 - g.y0) * (view->v1 - view->v0);
            if (io->KeyShift && fabsf(io->MousePos.x - s_ge_x0) > fabsf(io->MousePos.y - s_ge_y0)) total_dv = 0.0f;
            else if (io->KeyShift) total_df = 0.0f;
            float sdf = roundf(total_df);
            float ddf = sdf - s_ge_df, ddv = total_dv - s_ge_dv;
            if (ddf != 0.0f || ddv != 0.0f) {
                for (int i = 0; i < s_ch.ref_count; i++) {
                    const AnimCurveRef* r = &s_ch.refs[i];
                    if (!curve_shown(r) || r->curve->lock || !fcurve_has_selected(r->curve)) continue;
                    float mid, half;
                    curve_norm(r->curve, &mid, &half);
                    fcurve_translate_selected(r->curve, ddf, ddv * half);
                    if (r->action) action_touch(r->action);
                }
                s_ge_df = sdf;
                s_ge_dv = total_dv;
                app_anim_changed(app);
            }
        }
        if (s_ge_drag == 3 && s_ge_dragging) {
            ui_select_box(dl, V2(s_ge_x0, s_ge_y0), io->MousePos);
        }
    }
    if (s_ge_area == area && igIsMouseReleased_Nil(ImGuiMouseButton_Left) && s_ge_drag) {
        if (s_ge_drag == 2 && (s_ge_df != 0.0f || s_ge_dv != 0.0f)) {
            anim_keys_merge_doubles(s, &filter); // what stays on one frame joins (the moved key wins)
            undo_push(app, N_("Mover keyframes"));
        }
        if (s_ge_drag == 4) { // clicked a curve: select it with all its keys (if it is still listed)
            for (int i = 0; i < s_ch.ref_count; i++) {
                if (s_ch.refs[i].curve != s_ge_curve) continue;
                if (!io->KeyShift) {
                    anim_keys_select_all(s, &filter, 1);
                    deselect_curves();
                }
                s_ge_curve->select = true;
                fcurve_select_all(s_ge_curve, true);
                break;
            }
        }
        if (s_ge_drag == 3 && !s_ge_dragging) { // a click on empty space: deselect (Shift/Ctrl keep it)
            if (!io->KeyShift && !io->KeyCtrl) anim_keys_select_all(s, &filter, 1);
        } else if (s_ge_drag == 3) {
            float bx0 = fminf(s_ge_x0, io->MousePos.x), bx1 = fmaxf(s_ge_x0, io->MousePos.x);
            float by0 = fminf(s_ge_y0, io->MousePos.y), by1 = fmaxf(s_ge_y0, io->MousePos.y);
            if (!io->KeyShift && !io->KeyCtrl) anim_keys_select_all(s, &filter, 1);
            for (int i = 0; i < s_ch.ref_count; i++) {
                const AnimCurveRef* r = &s_ch.refs[i];
                if (!curve_shown(r)) continue;
                float mid, half;
                curve_norm(r->curve, &mid, &half);
                for (int k = 0; k < r->curve->count; k++) {
                    BezKey* key = &r->curve->keys[k];
                    float px = fx(&g.fm, key->frame), py = gy(&g, (key->value - mid) / half);
                    if (px < bx0 || px > bx1 || py < by0 || py > by1) continue;
                    if (io->KeyCtrl) key->select = 0;
                    else key->select |= KEY_SEL;
                }
            }
        }
        s_ge_drag = 0;
    }
    s_ge_moving = (s_ge_drag == 2 || s_ge_drag == 5) && s_ge_dragging;
    if (hovered && !io->WantTextInput) {
        // during G, R or S the keys belong to the modal (X / Y constrain it, X no longer deletes the keys)
        if (in_curves && !ge_grab && !xf_busy) anim_editor_keys(app, &filter, area, true, false);
        channel_keys(app, !in_curves, true);
        bool all = input_action(app, KM_AE_FRAME_ALL) || view->request_frame_all, sel = input_action(app, KM_AE_FRAME_SELECTED);
        view->request_frame_all = false;
        if (all || sel) { // frame the visible curves' keys (the selected ones)
            float f0 = 1e9f, f1 = -1e9f, v0 = 1e9f, v1 = -1e9f;
            for (int i = 0; i < s_ch.ref_count; i++) {
                const AnimCurveRef* r = &s_ch.refs[i];
                if (!curve_shown(r)) continue;
                float mid, half;
                curve_norm(r->curve, &mid, &half);
                for (int k = 0; k < r->curve->count; k++) {
                    const BezKey* key = &r->curve->keys[k];
                    if (sel && !(key->select & KEY_SEL_ANY)) continue;
                    f0 = fminf(f0, key->frame);
                    f1 = fmaxf(f1, key->frame);
                    float a = (key->value - mid) / half;
                    v0 = fminf(v0, a);
                    v1 = fmaxf(v1, a);
                }
            }
            if (f0 <= f1) {
                float mf = fmaxf(2.0f, (f1 - f0) * 0.08f), mv = fmaxf(0.1f, (v1 - v0) * 0.12f);
                view->f0 = f0 - mf;
                view->f1 = f1 + mf;
                view->v0 = v0 - mv;
                view->v1 = v1 + mv;
            }
        }
    }
    if (hovered && in_curves && igIsMouseClicked_Bool(ImGuiMouseButton_Right, false)) igOpenPopup_Str("##graph_tools", 0);
    if (igBeginPopup("##graph_tools", 0)) {
        igSeparatorText(TR("Keyframes"));
        if (ui_begin_menu(ICON_AN_IP_BEZIER, TR("Interpolação"), true)) {
            key_menus(app, &filter, 0);
            igEndMenu();
        }
        if (ui_begin_menu(ICON_AN_EASE_INOUT, TR("Easing"), true)) {
            key_menus(app, &filter, 3);
            igEndMenu();
        }
        if (ui_begin_menu(ICON_AN_HD_AUTO_CLAMPED, TR("Tipo de alça"), true)) {
            key_menus(app, &filter, 1);
            igEndMenu();
        }
        if (ui_begin_menu(ICON_AN_KT_KEYFRAME, TR("Tipo de keyframe"), true)) {
            key_menus(app, &filter, 2);
            igEndMenu();
        }
        if (ui_begin_menu(ICON_AN_EX_CYCLE, TR("Extrapolação"), true)) {
            key_menus(app, &filter, 4);
            igEndMenu();
        }
        igSeparatorText(TR("Curvas"));
        if (ui_menu_item(ICON_NONE, TR("Suavizar"), KM_AE_SMOOTH, false, true)) {
            anim_keys_smooth(s, &filter, 1.0f);
            app_anim_changed(app);
            undo_push(app, N_("Suavizar keyframes"));
        }
        if (ui_menu_item(ICON_SPEAKER, TR("Assar som em F-curves..."), -1, false, s->active >= 0)) ui_soundbake_open(); // I38
        if (ui_menu_item(ICON_NONE, TR("Dizimar (metade das keys)"), -1, false, true)) {
            int n = anim_keys_decimate(s, &filter, 0.5f);
            app_anim_changed(app);
            undo_push(app, N_("Dizimar keyframes"));
            app_set_status(app, TR("%d keyframe(s) removido(s)"), n);
        }
        if (ui_menu_item(ICON_NONE, TR("Limpar canais"), KM_AE_CLEAN, false, true)) {
            int n = anim_keys_clean(s, &filter, 0.001f);
            app_anim_changed(app);
            undo_push(app, N_("Limpar canais"));
            app_set_status(app, TR("%d keyframe(s) redundante(s) removido(s)"), n);
        }
        if (ui_menu_item(ICON_NONE, TR("Filtro de Euler (sem saltos de 360°)"), -1, false, true)) {
            anim_keys_select_all(s, &filter, 0);
            int n = anim_keys_euler_filter(s, &filter);
            app_anim_changed(app);
            undo_push(app, N_("Filtro de Euler"));
            app_set_status(app, TR("Filtro de Euler: %d keyframe(s) corrigido(s)"), n);
        }
        if (ui_menu_item(ICON_NONE, TR("Encaixar no quadro"), KM_AE_SNAP, false, true)) {
            anim_keys_snap_selected(s, &filter);
            app_anim_changed(app);
            undo_push(app, N_("Encaixar keyframes"));
        }
        if (ui_menu_item(ICON_NONE, TR("Espelhar no quadro atual"), KM_AE_MIRROR, false, true)) {
            anim_keys_mirror_selected(s, &filter, (float)s->frame_current);
            app_anim_changed(app);
            undo_push(app, N_("Espelhar keyframes"));
        }
        if (ui_begin_menu(ICON_NONE, TR("Filtro Butterworth (passa-baixa)"), true)) {
            static float cutoff = 3.0f, blend = 1.0f;
            static int order = 4;
            float fps = s->fps > 0.0f ? s->fps : 24.0f;
            igSetNextItemWidth(190 * sc);
            igDragFloat("##bwc", &cutoff, 0.05f, 0.05f, fps * 0.49f, TR("Corte %.2f Hz"), ImGuiSliderFlags_AlwaysClamp);
            igSetItemTooltip(TR("Movimentos mais rápidos que esta frequência são suavizados (a taxa de quadros da cena dá o tempo)"));
            igSetNextItemWidth(190 * sc);
            if (igSliderInt("##bwo", &order, 2, 8, TR("Ordem %d"), ImGuiSliderFlags_AlwaysClamp)) order = (order + 1) & ~1;
            igSetItemTooltip(TR("Ordem do filtro (2, 4, 6 ou 8): quanto maior, mais brusco o corte"));
            igSetNextItemWidth(190 * sc);
            igSliderFloat("##bwb", &blend, 0.0f, 1.0f, TR("Mistura %.2f"), ImGuiSliderFlags_AlwaysClamp);
            if (igMenuItem_Bool(TR("Aplicar nas keys selecionadas"), NULL, false, true)) {
                int n = anim_keys_butterworth(s, &filter, cutoff, fps, order, blend);
                app_anim_changed(app);
                undo_push(app, N_("Filtro Butterworth"));
                app_set_status(app, TR("Filtro Butterworth: %d keyframe(s) filtrado(s)"), n);
            }
            igEndMenu();
        }
        if (ui_begin_menu(ICON_NONE, TR("Reamostrar"), true)) {
            static float step = 1.0f;
            igSetNextItemWidth(190 * sc);
            igDragFloat("##rss", &step, 0.05f, 0.05f, 1000.0f, TR("Passo %.2f quadros"), ImGuiSliderFlags_AlwaysClamp);
            if (igMenuItem_Bool(TR("Aplicar no intervalo das keys selecionadas"), NULL, false, true)) {
                int n = anim_keys_resample(s, &filter, step);
                app_anim_changed(app);
                undo_push(app, N_("Reamostrar curvas"));
                app_set_status(app, TR("Reamostrar: %d keyframe(s) criado(s)"), n);
            }
            igEndMenu();
        }
        igSeparatorText(TR("Ruído (tremor de câmera)"));
        int sel_curve = -1;
        for (int i = 0; i < s_ch.ref_count; i++)
            if (s_ch.refs[i].curve->select) sel_curve = i;
        igBeginDisabled(sel_curve < 0);
        if (sel_curve >= 0) {
            FCurve* c = s_ch.refs[sel_curve].curve;
            igSetNextItemWidth(160 * sc);
            bool ch = igDragFloat("##nstr", &c->noise_strength, 0.005f, 0.0f, 100.0f, TR("Força %.3f"), 0);
            igSetNextItemWidth(160 * sc);
            ch |= igDragFloat("##nsc", &c->noise_scale, 0.05f, 0.05f, 1000.0f, TR("Escala %.2f quadros"), 0);
            igSetNextItemWidth(160 * sc);
            ch |= igDragFloat("##nph", &c->noise_phase, 0.01f, -1000.0f, 1000.0f, TR("Fase %.2f"), 0);
            if (ch) app_anim_changed(app);
            if (igIsItemDeactivatedAfterEdit()) undo_push(app, N_("Ruído da curva"));
        } else {
            igTextDisabled(TR("Selecione uma curva"));
        }
        igEndDisabled();
        igEndPopup();
    }
    ui_soundbake_draw(app); // I38: the Bake Sound to F-Curves popup, opened from the menu above
    if (!view->drivers) { // the side panel (N): the active curve and keyframe
        const UiSidebarTab tabs[1] = { { 0, TR("F-curve") } };
        if (ui_sidebar_begin("graph_side", &view->side, kx0, g.y0, kx1, g.y1, tabs, 1, KM_AE_SIDEBAR)) graph_side_tab(app);
        ui_sidebar_end();
    }
    anim_editor_popups(app, &filter);
    ui_area_end();
    igPopStyleVar(1);
}

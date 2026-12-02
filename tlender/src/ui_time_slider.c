// The Time Slider and the Range Slider strips (time_slider.h; plan item MI15), drawn inside a window strip
// (ui_strips_draw.c). Time Slider: a click or a drag scrubs; Shift + drag picks an interval of frames (a double click:
// the whole range); dragging the middle of the interval moves its keys, dragging an end scales them. The keys of the
// selection are the red marks. Range Slider: the animation's start and end in the fields at the ends, the playback
// range in the inner fields and in the bar between them.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "time_slider.h"
#include "ui.h"

enum { TSD_NONE = 0, TSD_SCRUB, TSD_SELECT, TSD_MOVE, TSD_SCALE_LEFT, TSD_SCALE_RIGHT };

static TimeRange s_range;
static int s_drag;
static float s_anchor, s_applied; // the frame the drag began at; the frames already moved
static bool s_changed;
static uint8_t* s_marks;
static int s_marks_cap;
static int s_drawn[2]; // frames each strip was drawn (the in-app test looks)

int ui_time_slider_drawn(int range_slider) { return s_drawn[range_slider ? 1 : 0]; }
bool ui_time_slider_range(float* f0, float* f1) {
    if (f0) *f0 = s_range.f0;
    if (f1) *f1 = s_range.f1;
    return s_range.on;
}

int ui_time_slider_pick(App* app, float f0, float f1) {
    AnimFilter f = anim_filter_timeline(&app->scene);
    ts_range_set(&s_range, f0, f1);
    return ts_range_select(&app->scene, &f, &s_range);
}

static void range_done(App* app, const char* label) {
    AnimFilter f = anim_filter_timeline(&app->scene);
    ts_range_finish(&app->scene, &f, &s_range);
    app_set_frame(app, app->scene.frame_current); // the scene at the frame, with the keys where they are now
    undo_push(app, label);
}

bool ui_time_slider_move(App* app, float delta) {
    AnimFilter f = anim_filter_timeline(&app->scene);
    if (!ts_range_select(&app->scene, &f, &s_range) || !ts_range_move(&app->scene, &f, &s_range, roundf(delta))) return false;
    range_done(app, N_("Mover keyframes"));
    return true;
}

bool ui_time_slider_scale(App* app, bool left_edge, float new_edge) {
    AnimFilter f = anim_filter_timeline(&app->scene);
    if (!ts_range_select(&app->scene, &f, &s_range) || !ts_range_scale(&app->scene, &f, &s_range, left_edge, roundf(new_edge))) return false;
    range_done(app, N_("Escalar keyframes"));
    return true;
}

static int clampi(int v, int a, int b) { return v < a ? a : v > b ? b : v; }

static void ruler(App* app, float width) {
    Scene* s = &app->scene;
    ImGuiIO* io = igGetIO_Nil();
    float sc = app->ui_scale, h = igGetFrameHeight();
    ImVec2_c p = igGetCursorScreenPos();
    igInvisibleButton("##ts_ruler", V2(width, h), 0);
    bool hovered = igIsItemHovered(0), active = igIsItemActive(), pressed = igIsItemActivated(), released = igIsItemDeactivated();
    int a, b;
    ts_play_range(s, &a, &b);
    AnimFilter f = anim_filter_timeline(s);
    float cell = width / (float)(b - a + 1), mouse_frame = ts_x_frame(p.x, width, a, b, io->MousePos.x);
    int hit = hovered || active ? ts_range_hit(&s_range, p.x, width, a, b, io->MousePos.x, 7.0f * sc) : TS_HIT_NONE;

    if (pressed) {
        s_changed = false;
        s_applied = 0.0f;
        s_anchor = mouse_frame;
        if (io->KeyShift) { // a new interval, from the frame under the mouse
            s_drag = TSD_SELECT;
            s_anchor = roundf(mouse_frame);
            ts_range_set(&s_range, s_anchor, s_anchor);
        } else if (hit != TS_HIT_NONE) {
            s_drag = hit == TS_HIT_LEFT ? TSD_SCALE_LEFT : hit == TS_HIT_RIGHT ? TSD_SCALE_RIGHT : TSD_MOVE;
            ts_range_select(s, &f, &s_range);
        } else {
            s_drag = TSD_SCRUB;
            s_range.on = false;
        }
    }
    if (hovered && igIsMouseDoubleClicked_Nil(ImGuiMouseButton_Left)) { // the whole range
        ts_range_set(&s_range, (float)a, (float)b);
        ts_range_select(s, &f, &s_range);
        s_drag = TSD_NONE;
    }
    if (active) {
        if (s_drag == TSD_SCRUB) {
            int frame = clampi((int)lroundf(mouse_frame), a, b);
            if (frame != s->frame_current) app_set_frame(app, frame);
        } else if (s_drag == TSD_SELECT) {
            ts_range_set(&s_range, s_anchor, (float)clampi((int)lroundf(mouse_frame), a, b));
        } else if (s_drag == TSD_MOVE) {
            float want = roundf(mouse_frame - s_anchor);
            if (ts_range_move(s, &f, &s_range, want - s_applied)) {
                s_applied = want;
                s_changed = true;
                app_set_frame(app, s->frame_current);
            }
        } else if (s_drag == TSD_SCALE_LEFT || s_drag == TSD_SCALE_RIGHT) {
            if (ts_range_scale(s, &f, &s_range, s_drag == TSD_SCALE_LEFT, roundf(mouse_frame))) {
                s_changed = true;
                app_set_frame(app, s->frame_current);
            }
        }
    }
    if (released) {
        if (s_drag == TSD_SELECT) ts_range_select(s, &f, &s_range);
        else if (s_drag == TSD_MOVE && s_changed) range_done(app, N_("Mover keyframes"));
        else if ((s_drag == TSD_SCALE_LEFT || s_drag == TSD_SCALE_RIGHT) && s_changed) range_done(app, N_("Escalar keyframes"));
        s_drag = TSD_NONE;
    }
    if (hit == TS_HIT_LEFT || hit == TS_HIT_RIGHT || s_drag == TSD_SCALE_LEFT || s_drag == TSD_SCALE_RIGHT)
        igSetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (hovered && s_drag == TSD_NONE && !io->MouseDown[0])
        ui_tooltip(TR("Arrastar muda o quadro. Shift + arrastar escolhe um intervalo (duplo clique: tudo); arrastar o meio do "
                      "intervalo move as keys dele, arrastar uma ponta escala."), -1);

    // the drawing: the track, the numbers, the keys in red, the interval, the current frame
    ImDrawList* dl = igGetWindowDrawList();
    ImDrawList_AddRectFilled(dl, V2(p.x, p.y), V2(p.x + width, p.y + h), theme_with_alpha(g_theme.text, 0.07f), 2.0f * sc, 0);
    ImDrawList_PushClipRect(dl, V2(p.x, p.y), V2(p.x + width, p.y + h), true);
    int step = ts_tick_step(width, a, b, 44.0f * sc);
    for (int frame = a - a % step; frame <= b; frame += step) {
        if (frame < a) continue;
        float x = ts_frame_x(p.x, width, a, b, (float)frame) - cell * 0.5f;
        char num[16];
        snprintf(num, sizeof num, "%d", frame);
        ImDrawList_AddLine(dl, V2(x, p.y + h * 0.55f), V2(x, p.y + h), theme_with_alpha(g_theme.text, 0.35f), 1.0f);
        ImDrawList_AddText_Vec2(dl, V2(x + 3.0f * sc, p.y + 1.0f * sc), g_theme.text_dim, num, NULL);
    }
    int n = b - a + 1;
    if (n > s_marks_cap) {
        uint8_t* grown = realloc(s_marks, (size_t)n);
        if (grown) {
            s_marks = grown;
            s_marks_cap = n;
        }
    }
    if (n <= s_marks_cap && ts_key_marks(s, &f, a, b, s_marks) > 0) {
        float kw = fminf(fmaxf(cell * 0.5f, 1.5f * sc), 3.0f * sc);
        for (int i = 0; i < n; i++) {
            if (!s_marks[i]) continue;
            float x = ts_frame_x(p.x, width, a, b, (float)(a + i));
            ImDrawList_AddRectFilled(dl, V2(x - kw * 0.5f, p.y + 2.0f * sc), V2(x + kw * 0.5f, p.y + h - 1.0f), COL32(220, 50, 50, 255), 0.0f, 0);
        }
    }
    if (s_range.on) {
        float x0 = ts_frame_x(p.x, width, a, b, s_range.f0) - cell * 0.5f, x1 = ts_frame_x(p.x, width, a, b, s_range.f1) + cell * 0.5f;
        ImDrawList_AddRectFilled(dl, V2(x0, p.y), V2(x1, p.y + h), COL32(220, 50, 50, 70), 0.0f, 0);
        ImDrawList_AddRect(dl, V2(x0, p.y), V2(x1, p.y + h), COL32(220, 50, 50, 200), 0.0f, 1.0f, 0);
        float hw = fminf(5.0f * sc, (x1 - x0) / 3.0f); // the ends: what scales
        ImDrawList_AddRectFilled(dl, V2(x0, p.y), V2(x0 + hw, p.y + h), COL32(220, 50, 50, 190), 0.0f, 0);
        ImDrawList_AddRectFilled(dl, V2(x1 - hw, p.y), V2(x1, p.y + h), COL32(220, 50, 50, 190), 0.0f, 0);
    }
    {
        float x = ts_frame_x(p.x, width, a, b, (float)s->frame_current);
        float half = fmaxf(cell * 0.5f, 2.0f * sc);
        char num[16];
        snprintf(num, sizeof num, "%d", s->frame_current);
        ImVec2_c ts = igCalcTextSize(num, NULL, false, -1.0f);
        ImDrawList_AddRectFilled(dl, V2(x - half, p.y), V2(x + half, p.y + h), theme_with_alpha(g_theme.text, 0.45f), 0.0f, 0);
        float tx = x + half + 3.0f * sc;
        if (tx + ts.x > p.x + width) tx = x - half - 3.0f * sc - ts.x;
        ImDrawList_AddText_Vec2(dl, V2(tx, p.y + h - ts.y), g_theme.text, num, NULL);
    }
    ImDrawList_PopClipRect(dl);
}

void ui_time_slider_draw(App* app, float right) {
    Scene* s = &app->scene;
    float sc = app->ui_scale, h = igGetFrameHeight();
    s_drawn[0]++;
    float tools = 5.0f * (h * 1.25f + 1.0f * sc) + 62.0f * sc + 16.0f * sc; // the transport and the frame field
    float width = right - tools - igGetCursorScreenPos().x;
    if (width < 60.0f * sc) { // a narrow window: only the ruler
        width = right - igGetCursorScreenPos().x;
        tools = 0.0f;
    }
    if (width < 8.0f) return;
    ruler(app, width);
    if (tools <= 0.0f) return;
    igSameLine(0.0f, 8.0f * sc);
    int frame = s->frame_current;
    igSetNextItemWidth(62.0f * sc);
    if (igDragInt("##ts_frame", &frame, 0.3f, s->frame_start, s->frame_end, "%d", 0)) app_set_frame(app, frame);
    igSetItemTooltip("%s", TR("Quadro atual"));
    igSameLine(0.0f, 8.0f * sc);
    ui_transport_buttons(app);
}

// --- the Range Slider -----------------------------------------------------------------------------------------------------

static bool frame_field(const char* id, int* v, int lo, int hi, const char* tip, float w) {
    igSetNextItemWidth(w);
    bool changed = igDragInt(id, v, 0.3f, lo, hi, "%d", 0);
    igSetItemTooltip("%s", tip);
    return changed;
}

void ui_range_slider_draw(App* app, float right) {
    Scene* s = &app->scene;
    ImGuiIO* io = igGetIO_Nil();
    float sc = app->ui_scale, h = igGetFrameHeight(), fw = 56.0f * sc, gap = 4.0f * sc;
    s_drawn[1]++;
    int a, b;
    ts_play_range(s, &a, &b);
    bool edited = false, done = false;
    int fs = s->frame_start, fe = s->frame_end, pa = a, pb = b;
    if (frame_field("##rs_start", &fs, 0, 1048574, TR("Início da animação"), fw)) {
        s->frame_start = fs;
        if (s->frame_end < fs) s->frame_end = fs;
        edited = true;
    }
    done |= igIsItemDeactivatedAfterEdit();
    igSameLine(0.0f, gap);
    if (frame_field("##rs_pstart", &pa, s->frame_start, s->frame_end, TR("Início do intervalo de reprodução"), fw)) {
        ts_set_play_range(s, pa, pa > b ? pa : b);
        edited = true;
    }
    done |= igIsItemDeactivatedAfterEdit();
    igSameLine(0.0f, gap);

    // the bar: the playback range inside the animation; an end or the middle is dragged
    float bar_w = right - igGetCursorScreenPos().x - 2.0f * (fw + gap);
    static int drag;       // 0, 1 the left end, 2 the right end, 3 the middle
    static float grab;     // the frame under the mouse when the drag began
    static int a0, b0;     // the range when the drag began
    static bool moved;
    if (bar_w > 30.0f * sc) {
        ImVec2_c p = igGetCursorScreenPos();
        igInvisibleButton("##rs_bar", V2(bar_w, h), 0);
        bool hovered = igIsItemHovered(0), active = igIsItemActive();
        int lo = s->frame_start, hi = s->frame_end;
        float cell = bar_w / (float)(hi - lo + 1);
        float x0 = ts_frame_x(p.x, bar_w, lo, hi, (float)a) - cell * 0.5f, x1 = ts_frame_x(p.x, bar_w, lo, hi, (float)b) + cell * 0.5f;
        if (x1 - x0 < 12.0f * sc) x1 = x0 + 12.0f * sc; // always something to grab
        float mouse_frame = ts_x_frame(p.x, bar_w, lo, hi, io->MousePos.x), mx = io->MousePos.x, hw = fminf(7.0f * sc, (x1 - x0) / 3.0f);
        int over = mx >= x0 && mx <= x1 ? (mx <= x0 + hw ? 1 : mx >= x1 - hw ? 2 : 3) : 0;
        if (igIsItemActivated()) {
            drag = over;
            grab = mouse_frame;
            a0 = a, b0 = b;
            moved = false;
        }
        if (active && drag) {
            int na = a0, nb = b0, d = (int)lroundf(mouse_frame - grab);
            if (drag == 1) na = clampi(a0 + d, lo, b0);
            else if (drag == 2) nb = clampi(b0 + d, a0, hi);
            else {
                d = clampi(d, lo - a0, hi - b0);
                na = a0 + d, nb = b0 + d;
            }
            if (na != a || nb != b) {
                ts_set_play_range(s, na, nb);
                moved = true;
            }
        }
        if (igIsItemDeactivated()) {
            if (drag && moved) done = edited = true;
            drag = 0;
        }
        if ((hovered && (over == 1 || over == 2)) || drag == 1 || drag == 2) igSetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (hovered && !io->MouseDown[0]) ui_tooltip(TR("Intervalo de reprodução: arraste o meio para deslizar, uma ponta para encurtar ou esticar"), -1);
        ImDrawList* dl = igGetWindowDrawList();
        ImDrawList_AddRectFilled(dl, V2(p.x, p.y + h * 0.2f), V2(p.x + bar_w, p.y + h * 0.8f), theme_with_alpha(g_theme.text, 0.07f), h * 0.3f, 0);
        ImU32 thumb = active && drag ? g_theme.sel : theme_with_alpha(g_theme.text, hovered && over ? 0.38f : 0.26f);
        ImDrawList_AddRectFilled(dl, V2(x0, p.y + 1.0f), V2(x1, p.y + h - 1.0f), thumb, 3.0f * sc, 0);
        ImDrawList_AddRectFilled(dl, V2(x0, p.y + 1.0f), V2(x0 + hw, p.y + h - 1.0f), theme_with_alpha(g_theme.text, 0.35f), 3.0f * sc, 0);
        ImDrawList_AddRectFilled(dl, V2(x1 - hw, p.y + 1.0f), V2(x1, p.y + h - 1.0f), theme_with_alpha(g_theme.text, 0.35f), 3.0f * sc, 0);
        igSameLine(0.0f, gap);
    }
    ts_play_range(s, &a, &b);
    pb = b;
    if (frame_field("##rs_pend", &pb, s->frame_start, s->frame_end, TR("Fim do intervalo de reprodução"), fw)) {
        ts_set_play_range(s, pb < a ? pb : a, pb);
        edited = true;
    }
    done |= igIsItemDeactivatedAfterEdit();
    igSameLine(0.0f, gap);
    if (frame_field("##rs_end", &fe, 0, 1048574, TR("Fim da animação"), fw)) {
        s->frame_end = fe;
        if (s->frame_start > fe) s->frame_start = fe;
        edited = true;
    }
    done |= igIsItemDeactivatedAfterEdit();
    if (edited) { // the playback range stays inside the animation
        ts_play_range(s, &a, &b);
        if (s->use_preview) ts_set_play_range(s, a, b);
        if (s->frame_current < s->frame_start || s->frame_current > s->frame_end) app_set_frame(app, s->frame_current);
    }
    if (done) undo_push(app, N_("Intervalo de quadros"));
}

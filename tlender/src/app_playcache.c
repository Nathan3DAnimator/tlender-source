// Cached playback in the app (I9; the memo is the rig graph's: rig.h). While the timeline plays, the rig's nodes take
// their results from the last time the same frame was evaluated; while the program is idle the play range is evaluated
// a few frames per interface frame, so that the first playback already finds them (the timeline's ruler shows the
// frames done). Anything changed empties the list of frames done: they are visited again, and only what the change
// reaches is computed again (the memo's keys are the nodes' inputs). Off while something is being edited: a drag, a
// modal tool, a render.
#include "app_playcache.h"

#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "anim_trail.h"
#include "app.h"
#include "platform.h"
#include "rig.h"
#include "ui.h"

static struct {
    uint8_t* done;      // per frame of the range: evaluated with the memo on since the last change
    int a, b;           // the range the list is for
    int undo_pos;       // the undo position the list is for (anything undoable changed: start again)
    int count;
    double last_input;  // when the program last saw the user do something
    int entries;        // the memo's entries after the last fill (fewer: it was emptied)
} g_pc;

static void pc_range(const Scene* s, int* a, int* b) {
    *a = s->use_preview ? s->preview_start : s->frame_start;
    *b = s->use_preview ? s->preview_end : s->frame_end;
    if (*b < *a) *b = *a;
    if (*b - *a > 20000) *b = *a + 20000;
}

static bool pc_sync(App* app) {
    const Scene* s = &app->scene;
    int a, b;
    pc_range(s, &a, &b);
    int n = b - a + 1;
    RigMemoStats st = rig_memo_stats(s);
    if (g_pc.done && g_pc.a == a && g_pc.b == b && g_pc.undo_pos == app->undo_pos && st.entries >= g_pc.entries) return true;
    uint8_t* d = realloc(g_pc.done, (size_t)n);
    if (!d) return false;
    memset(d, 0, (size_t)n);
    g_pc.done = d;
    g_pc.a = a, g_pc.b = b;
    g_pc.undo_pos = app->undo_pos;
    g_pc.count = 0;
    g_pc.entries = 0;
    return true;
}

static void pc_mark(int frame) {
    if (!g_pc.done || frame < g_pc.a || frame > g_pc.b) return;
    if (!g_pc.done[frame - g_pc.a]) g_pc.count++;
    g_pc.done[frame - g_pc.a] = 1;
}

bool app_playcache_frame_done(const App* app, int frame) {
    (void)app;
    return g_pc.done && frame >= g_pc.a && frame <= g_pc.b && g_pc.done[frame - g_pc.a];
}

void app_playcache_progress(const App* app, int* done, int* total) {
    (void)app;
    *done = g_pc.done ? g_pc.count : 0;
    *total = g_pc.done ? g_pc.b - g_pc.a + 1 : 0;
}

void app_playcache_tick(App* app) {
    Scene* s = &app->scene;
    bool want = app->prefs.cached_playback;
    bool busy = app->view.modal != MODAL_NONE || app->anim_render || app->pose_slider || app_render_running(app) ||
                (app->mode != MODE_OBJECT && app->mode != MODE_POSE);
    if (!want || busy) {
        if (rig_memo_enabled(s)) rig_memo_enable(s, false);
        if (busy) g_pc.last_input = tl_time_seconds();
        return;
    }
    if (!pc_sync(app)) return;
    if (app->playing) { // the frames playback shows are remembered as it goes (and found the next time around)
        if (!rig_memo_enabled(s)) rig_memo_enable(s, true);
        pc_mark(s->frame_current);
        g_pc.entries = rig_memo_stats(s).entries;
        g_pc.last_input = tl_time_seconds();
        return;
    }
    ImGuiIO* io = igGetIO_Nil();
    double now = tl_time_seconds();
    if (io->MouseDown[0] || io->MouseDown[1] || io->MouseDown[2] || io->WantTextInput || igIsAnyItemActive()) g_pc.last_input = now;
    bool idle = now - g_pc.last_input > 0.4; // the program does not fight the user for the frame's time
    int total = g_pc.b - g_pc.a + 1;
    if (!idle || g_pc.count >= total) {
        if (rig_memo_enabled(s)) rig_memo_enable(s, false); // edits are evaluated as always
        return;
    }
    // A slice of the range, in the background of the interface: a few milliseconds, then the scene back where it was
    AnimStateSave st;
    if (!anim_state_save(s, &st)) return;
    int cur = s->frame_current;
    rig_memo_enable(s, true);
    double t0 = tl_time_seconds();
    for (int f = g_pc.a; f <= g_pc.b && tl_time_seconds() - t0 < 0.004; f++) {
        if (g_pc.done[f - g_pc.a]) continue;
        s->frame_current = f;
        anim_evaluate_scene(s, (float)f);
        pc_mark(f);
    }
    g_pc.entries = rig_memo_stats(s).entries;
    rig_memo_enable(s, false);
    // back to the frame (every animated channel), then the transforms as they were (unkeyed edits survive)
    s->frame_current = cur;
    anim_evaluate_scene(s, (float)cur);
    anim_state_restore(s, &st);
}

void app_playcache_free(void) {
    free(g_pc.done);
    memset(&g_pc, 0, sizeof g_pc);
}

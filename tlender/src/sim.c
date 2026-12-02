// Simulation registry (sim.h).
#include "sim.h"
#include "sim_bake.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "platform.h"
#include "scene.h"
#include "tasks.h"

#define SIM_MAX_TYPES 32

static SimType g_types[SIM_MAX_TYPES];
static int g_count;
static bool g_builtin_done, g_builtin_running;

static void ensure_builtin(void) {
    if (g_builtin_done || g_builtin_running) return;
    g_builtin_running = true;
    sim_register_builtin();
    g_builtin_running = false;
    g_builtin_done = true;
}

bool sim_type_register(const SimType* t) {
    if (!t || !t->id || !t->id[0]) return false;
    for (int i = 0; i < g_count; i++)
        if (strcmp(g_types[i].id, t->id) == 0) {
            g_types[i] = *t;
            return true;
        }
    if (g_count >= SIM_MAX_TYPES) return false;
    // Kept sorted by (stage, order): evaluation and Bake all walk the array.
    int at = g_count;
    while (at > 0 && (g_types[at - 1].stage > t->stage || (g_types[at - 1].stage == t->stage && g_types[at - 1].order > t->order))) {
        g_types[at] = g_types[at - 1];
        at--;
    }
    g_types[at] = *t;
    g_count++;
    return true;
}

int sim_type_count(void) {
    ensure_builtin();
    return g_count;
}

const SimType* sim_type_at(int i) {
    ensure_builtin();
    return i >= 0 && i < g_count ? &g_types[i] : NULL;
}

const SimType* sim_type_find(const char* id) {
    ensure_builtin();
    if (!id) return NULL;
    for (int i = 0; i < g_count; i++)
        if (strcmp(g_types[i].id, id) == 0) return &g_types[i];
    return NULL;
}

void sim_evaluate_stage(struct Scene* s, int stage) {
    ensure_builtin();
    for (int i = 0; i < g_count; i++)
        if (g_types[i].stage == stage && g_types[i].evaluate) g_types[i].evaluate(s);
}

static bool g_ticking;
bool sim_ticking(void) { return g_ticking; }

int sim_catch_up(struct Scene* s, int frame) {
    ensure_builtin();
    int n = 0;
    bool ticking = g_ticking;
    g_ticking = true; // the frames before `frame`: not shown (the caller evaluates the scene at `frame` after)
    for (int i = 0; i < g_count; i++)
        if (g_types[i].catch_up) n += g_types[i].catch_up(s, frame);
    g_ticking = ticking;
    return n;
}

bool sim_bake_all(struct Scene* s, int task_id, char* err, int cap) {
    ensure_builtin();
    int total = 0, done = 0;
    for (int i = 0; i < g_count; i++)
        if (g_types[i].bake && g_types[i].count) total += g_types[i].count(s);
    if (err && cap > 0) err[0] = 0;
    for (int i = 0; i < g_count; i++) {
        const SimType* t = &g_types[i];
        if (!t->bake || !t->count) continue;
        int n = t->count(s);
        for (int k = 0; k < n; k++) {
            if (task_id && task_cancel_requested(task_id)) {
                if (err && cap > 0) snprintf(err, (size_t)cap, "%s", "Cancelado");
                return false;
            }
            if (total > 0) task_step_push((float)done / (float)total, (float)(done + 1) / (float)total); // the bar over every bake
            bool ok = t->bake(s, k, task_id, err, cap);
            if (total > 0) task_step_pop();
            if (!ok) return false;
            done++;
            if (task_id && total > 0) task_set_progress(task_id, (float)done / (float)total);
        }
    }
    return true;
}

void sim_free_all_bakes(struct Scene* s) {
    ensure_builtin();
    for (int i = 0; i < g_count; i++) {
        const SimType* t = &g_types[i];
        if (!t->free_bake || !t->count) continue;
        int n = t->count(s);
        for (int k = 0; k < n; k++) t->free_bake(s, k);
    }
}

void sim_reset_all(struct Scene* s) {
    ensure_builtin();
    for (int i = 0; i < g_count; i++)
        if (g_types[i].reset) g_types[i].reset(s, -1);
}

void sim_scene_freed(struct Scene* s) {
    ensure_builtin();
    sim_queue_scene_freed(s);
    for (int i = 0; i < g_count; i++)
        if (g_types[i].scene_freed) g_types[i].scene_freed(s);
}

void sim_stats_total(const struct Scene* s, SimStats* out) {
    ensure_builtin();
    memset(out, 0, sizeof *out);
    for (int i = 0; i < g_count; i++) {
        const SimType* t = &g_types[i];
        if (!t->stats || !t->count) continue;
        int n = t->count(s);
        for (int k = 0; k < n; k++) {
            SimStats st;
            memset(&st, 0, sizeof st);
            t->stats(s, k, &st);
            out->elements += st.elements;
            out->frames_cached += st.frames_cached;
            out->memory += st.memory;
            out->ms_step += st.ms_step;
            out->gpu |= st.gpu;
            out->baked |= st.baked;
        }
    }
}

// --- Moving simulations, simulating between UI frames ----------------------------------------------------------------

static bool g_interactive, g_deferred;
static int g_tick_frame = INT_MIN, g_tick_from = INT_MAX, g_tick_stuck; // the last tick's target and first frame
static const struct Scene* g_tick_scene;

void sim_set_interactive(bool on) {
    if (g_interactive && !on) g_tick_stuck = 0, g_tick_frame = INT_MIN; // a move ended: what it changed is new work
    g_interactive = on;
}
bool sim_interactive(void) { return g_interactive; }
static int g_posing = -1;
void sim_set_posing(int object) { g_posing = object; }
int sim_posing(void) { return g_posing; }
void sim_set_deferred(bool on) { g_deferred = on; }
bool sim_deferred(void) { return g_deferred; }

int sim_pending(struct Scene* s, int frame) {
    ensure_builtin();
    int from = INT_MAX;
    for (int i = 0; i < g_count; i++)
        if (g_types[i].pending) {
            int f = g_types[i].pending(s, frame);
            if (f < from) from = f;
        }
    return from;
}

bool sim_owns_mesh(const struct Scene* s, int object) {
    ensure_builtin();
    for (int i = 0; i < g_count; i++)
        if (g_types[i].owns_mesh && g_types[i].owns_mesh(s, object)) return true;
    return false;
}

void sim_eval_frame(struct Scene* s, int frame) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    scene_evaluate(s, -1);
}
static void eval_at(struct Scene* s, int frame) { sim_eval_frame(s, frame); }

bool sim_background_tick(struct Scene* s, double budget) {
    if (g_interactive) return false;
    int target = s->frame_current;
    int from = sim_pending(s, target);
    if (from == INT_MAX || from > target) {
        g_tick_frame = INT_MIN;
        return false;
    }
    // A type that says it needs frames but does not advance when they are evaluated: given up for this frame (it
    // shows what it has) until the frame or what it needs changes.
    if (s == g_tick_scene && target == g_tick_frame && from <= g_tick_from) { // the last tick started at the same frame or later: no progress
        if (++g_tick_stuck > 2) return false;
    } else g_tick_stuck = 0;
    g_tick_frame = target;
    g_tick_from = from;
    g_tick_scene = s;
    double t0 = tl_time_seconds();
    int f = from;
    bool deferred = g_deferred;
    g_deferred = true; // the frames below step one each, nobody catches up on its own
    g_ticking = true;
    for (; f < target; f++) {
        eval_at(s, f);
        if (tl_time_seconds() - t0 > budget) {
            f++;
            break;
        }
    }
    g_ticking = false;
    eval_at(s, target); // the scene back at its frame (and that frame stepped when the one before is there)
    g_deferred = deferred;
    int left = sim_pending(s, target);
    if (left > from) g_tick_stuck = 0; // it moved on
    static int trace = -1;
    if (trace < 0) trace = getenv("TLENDER_SIM_TRACE") != NULL;
    if (trace) printf("[sim] tick: quadro %d, de %d até %d em %.1f ms, falta desde %d\n", target, from, f, (tl_time_seconds() - t0) * 1e3, left);
    return left != INT_MAX && left <= target;
}

static int g_sim_fast = -1;
void sim_set_fast(bool on) { g_sim_fast = on ? 1 : 0; }
bool sim_fast(void) {
    if (g_sim_fast < 0) {
        const char* e = getenv("TLENDER_SIM_LEGACY");
        g_sim_fast = (e && e[0] && e[0] != '0') ? 0 : 1;
    }
    return g_sim_fast != 0;
}

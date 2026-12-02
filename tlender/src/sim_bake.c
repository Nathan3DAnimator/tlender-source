// Bakes a frame at a time and the bake queue (sim_bake.h).
#include "sim_bake.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"
#include "scene.h"
#include "simcache.h"
#include "tasks.h"

struct SimBake {
    struct Scene* scene;
    const SimType* type;
    int instance;
    int start, end, next, resumed;
    bool legacy, done, ended;
};

bool sim_type_stepped(const SimType* t) { return t && t->bake_begin && t->bake_frame && t->bake_end; }

void sim_set_scene_file(const char* tlend_path) { simcache_set_scene_file(tlend_path); }

SimBake* sim_bake_start(struct Scene* s, const SimType* t, int i, char* err, int cap) {
    if (err && cap > 0) err[0] = '\0';
    if (!t || (!t->bake && !sim_type_stepped(t))) {
        if (err) snprintf(err, (size_t)cap, "%s", N_("esta simulação não tem bake"));
        return NULL;
    }
    SimBake* b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->scene = s;
    b->type = t;
    b->instance = i;
    b->legacy = !sim_type_stepped(t);
    if (b->legacy) return b;
    bool deferred = sim_deferred();
    sim_set_deferred(false); // the frames a type must simulate to start are simulated now
    bool ok = t->bake_begin(s, i, &b->start, &b->end, &b->next, err, cap);
    sim_set_deferred(deferred);
    if (!ok) {
        free(b);
        return NULL;
    }
    b->resumed = b->next > b->start ? b->next - b->start - 1 : 0; // the start frame is the input itself, never simulated
    return b;
}

static void bake_end(SimBake* b, bool done) {
    if (b->ended) return;
    b->ended = true;
    b->done = done;
    if (!b->legacy) b->type->bake_end(b->scene, b->instance, done);
}

SimBakeState sim_bake_step(SimBake* b, double budget, bool restore, char* err, int cap) {
    if (err && cap > 0) err[0] = '\0';
    if (b->ended) return b->done ? SIM_BAKE_DONE : SIM_BAKE_FAILED;
    struct Scene* s = b->scene;
    if (b->legacy) {
        bool ok = b->type->bake(s, b->instance, task_busy_id(), err, cap);
        b->ended = true;
        b->done = ok;
        return ok ? SIM_BAKE_DONE : SIM_BAKE_FAILED;
    }
    if (b->next > b->end) {
        bake_end(b, true);
        return SIM_BAKE_DONE;
    }
    int keep = s->frame_current;
    double t0 = tl_time_seconds();
    bool deferred = sim_deferred();
    sim_set_deferred(false);
    // The scene was somewhere else since the last slice: the frame before the next one is shown again (from the file),
    // so the next one starts from its inputs.
    if (restore && b->next > b->start) sim_eval_frame(s, b->next - 1);
    bool ok = true;
    for (;;) {
        sim_eval_frame(s, b->next);
        ok = b->type->bake_frame(s, b->instance, b->next, err, cap);
        if (!ok) break;
        b->next++;
        if (b->next > b->end || budget <= 0.0 || tl_time_seconds() - t0 > budget) break;
    }
    sim_set_deferred(deferred);
    if (!ok) {
        bake_end(b, false);
        if (restore) sim_eval_frame(s, keep);
        return SIM_BAKE_FAILED;
    }
    bool finished = b->next > b->end;
    if (finished) bake_end(b, true);
    if (restore) sim_eval_frame(s, keep);
    return finished ? SIM_BAKE_DONE : SIM_BAKE_RUNNING;
}

void sim_bake_finish(SimBake* b) {
    if (!b) return;
    bake_end(b, false);
    free(b);
}

void sim_bake_progress(const SimBake* b, int* start, int* end, int* next, int* resumed) {
    if (start) *start = b->start;
    if (end) *end = b->end;
    if (next) *next = b->next;
    if (resumed) *resumed = b->resumed;
}

bool sim_bake_run(struct Scene* s, const SimType* t, int i, int task_id, char* err, int cap) {
    int keep = s->frame_current;
    SimBake* b = sim_bake_start(s, t, i, err, cap);
    if (!b) {
        if (s->frame_current != keep) sim_eval_frame(s, keep);
        return false;
    }
    SimBakeState st = SIM_BAKE_RUNNING;
    bool cancelled = false;
    while (st == SIM_BAKE_RUNNING) {
        st = sim_bake_step(b, 0.0, false, err, cap);
        if (task_id && !b->legacy) {
            float p = b->end > b->start ? (float)(b->next - b->start) / (float)(b->end - b->start + 1) : 1.0f;
            task_set_progress(task_id, p);
            task_step(p);
            if (st == SIM_BAKE_RUNNING && task_cancel_requested(task_id)) {
                cancelled = true;
                break;
            }
        }
    }
    sim_bake_finish(b);
    if (cancelled && err) snprintf(err, (size_t)cap, "%s", N_("cancelado"));
    sim_eval_frame(s, keep);
    return st == SIM_BAKE_DONE;
}

// --- The queue ---------------------------------------------------------------------------------------------------------

static SimBakeItem* g_items;
static int g_item_count, g_item_cap;
static struct Scene* g_scene;
static SimBake* g_job;
static int g_running = -1;

static void job_drop(void) {
    if (g_job) sim_bake_finish(g_job);
    g_job = NULL;
    g_running = -1;
}

void sim_queue_clear(void) {
    job_drop();
    g_item_count = 0;
    g_scene = NULL;
}

void sim_queue_scene_freed(const struct Scene* s) {
    if (g_scene != s) return;
    // The runtimes are going: nothing to end in them.
    free(g_job);
    g_job = NULL;
    g_running = -1;
    g_item_count = 0;
    g_scene = NULL;
}

int sim_queue_count(void) { return g_item_count; }
const SimBakeItem* sim_queue_item(int i) { return i >= 0 && i < g_item_count ? &g_items[i] : NULL; }
int sim_queue_running(void) { return g_running; }

bool sim_queue_active(void) {
    for (int i = 0; i < g_item_count; i++)
        if (g_items[i].state == SIM_BAKE_WAITING || g_items[i].state == SIM_BAKE_RUNNING) return true;
    return false;
}

static bool add_one(const SimType* t, const char* name) {
    for (int i = 0; i < g_item_count; i++)
        if ((g_items[i].state == SIM_BAKE_WAITING || g_items[i].state == SIM_BAKE_RUNNING) && !strcmp(g_items[i].type, t->id) &&
            !strcmp(g_items[i].name, name))
            return false;
    if (g_item_count >= g_item_cap) {
        int nc = g_item_cap ? g_item_cap * 2 : 16;
        SimBakeItem* n = realloc(g_items, sizeof *n * (size_t)nc);
        if (!n) return false;
        g_items = n;
        g_item_cap = nc;
    }
    SimBakeItem* it = &g_items[g_item_count++];
    memset(it, 0, sizeof *it);
    snprintf(it->type, sizeof it->type, "%s", t->id);
    snprintf(it->name, sizeof it->name, "%s", name);
    it->stepped = sim_type_stepped(t);
    return true;
}

int sim_queue_add(struct Scene* s, const char* type_id, const char* name) {
    if (g_scene && g_scene != s) sim_queue_clear();
    g_scene = s;
    int added = 0;
    for (int k = 0; k < sim_type_count(); k++) {
        const SimType* t = sim_type_at(k);
        if (!t->count || !t->instance || (!t->bake && !sim_type_stepped(t))) continue;
        if (type_id && type_id[0] && strcmp(type_id, t->id)) continue;
        int n = t->count(s);
        for (int i = 0; i < n; i++) {
            char nm[128] = "";
            t->instance(s, i, nm, sizeof nm, NULL);
            if (name && name[0] && strcmp(name, nm)) continue;
            added += add_one(t, nm);
        }
    }
    return added;
}

static int next_waiting(void) {
    for (int i = 0; i < g_item_count; i++)
        if (g_items[i].state == SIM_BAKE_WAITING) return i;
    return -1;
}

static int find_instance(struct Scene* s, const SimType* t, const char* name) {
    int n = t->count ? t->count(s) : 0;
    for (int i = 0; i < n; i++) {
        char nm[128] = "";
        t->instance(s, i, nm, sizeof nm, NULL);
        if (!strcmp(nm, name)) return i;
    }
    return -1;
}

bool sim_queue_next_blocks(void) {
    if (g_job) return false;
    int i = next_waiting();
    return i >= 0 && !g_items[i].stepped;
}

static void item_sync(SimBakeItem* it, const SimBake* b) { sim_bake_progress(b, &it->start, &it->end, &it->next, &it->resumed); }

bool sim_queue_tick(struct Scene* s, double budget, bool restore) {
    if (g_scene != s) return false;
    double t0 = tl_time_seconds();
    int keep = s->frame_current;
    bool moved = false; // a bake started in this slice: it left the scene at its first frame
    for (;;) {
        if (!g_job) {
            int i = next_waiting();
            if (i < 0) break;
            SimBakeItem* it = &g_items[i];
            const SimType* t = sim_type_find(it->type);
            int inst = t ? find_instance(s, t, it->name) : -1;
            char err[200] = "";
            if (inst < 0) snprintf(err, sizeof err, "%s", N_("a simulação não existe mais na cena"));
            else {
                g_job = sim_bake_start(s, t, inst, err, sizeof err);
                moved = true;
                if (restore) s->frame_current = keep; // what the step below goes back to
            }
            if (!g_job) {
                it->state = SIM_BAKE_FAILED;
                snprintf(it->msg, sizeof it->msg, "%s", err[0] ? err : N_("o bake não pôde começar"));
                continue;
            }
            g_running = i;
            it->state = SIM_BAKE_RUNNING;
            item_sync(it, g_job);
        }
        SimBakeItem* it = &g_items[g_running];
        char err[200] = "";
        double left = budget <= 0.0 ? 0.0 : budget - (tl_time_seconds() - t0);
        SimBakeState st = sim_bake_step(g_job, left > 0.001 ? left : (budget <= 0.0 ? 0.0 : 0.001), restore, err, sizeof err);
        item_sync(it, g_job);
        if (st != SIM_BAKE_RUNNING) {
            it->state = st;
            if (st == SIM_BAKE_FAILED) snprintf(it->msg, sizeof it->msg, "%s", err[0] ? err : N_("o bake falhou"));
            job_drop();
        }
        if (budget <= 0.0 || tl_time_seconds() - t0 >= budget) break;
    }
    if (restore && moved) sim_eval_frame(s, keep);
    return sim_queue_active();
}

void sim_queue_stop(void) {
    if (g_running >= 0) g_items[g_running].state = SIM_BAKE_STOPPED;
    job_drop();
    for (int i = 0; i < g_item_count; i++)
        if (g_items[i].state == SIM_BAKE_WAITING) g_items[i].state = SIM_BAKE_STOPPED;
}

float sim_queue_progress(void) {
    if (!g_item_count) return 0.0f;
    float sum = 0.0f;
    for (int i = 0; i < g_item_count; i++) {
        const SimBakeItem* it = &g_items[i];
        if (it->state == SIM_BAKE_DONE || it->state == SIM_BAKE_FAILED) sum += 1.0f;
        else if (it->state == SIM_BAKE_RUNNING && it->end >= it->start) sum += (float)(it->next - it->start) / (float)(it->end - it->start + 1);
    }
    return sum / (float)g_item_count;
}

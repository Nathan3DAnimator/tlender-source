// Simulation panels and presets registry (app_sim.h) and the Physics tab's scene-wide actions.
#include "app_sim.h"

#include <stdio.h>
#include <string.h>

#include "app.h"
#include "i18n.h"
#include "sim.h"
#include "sim_bake.h"
#include "simcache.h"
#include "tasks.h"

#define MAX_PANELS 64
#define MAX_PRESETS 1024

static SimPanel g_panels[MAX_PANELS];
static int g_panel_count;
static SimPreset g_presets[MAX_PRESETS];
static int g_preset_count;
static bool g_done, g_running;

static void ensure(void) {
    if (g_done || g_running) return;
    g_running = true;
    app_sim_register_builtin();
    g_running = false;
    g_done = true;
}

bool app_sim_panel_register(const SimPanel* p) {
    if (!p || !p->id) return false;
    for (int i = 0; i < g_panel_count; i++)
        if (strcmp(g_panels[i].id, p->id) == 0) {
            g_panels[i] = *p;
            return true;
        }
    if (g_panel_count >= MAX_PANELS) return false;
    int at = g_panel_count;
    while (at > 0 && g_panels[at - 1].order > p->order) {
        g_panels[at] = g_panels[at - 1];
        at--;
    }
    g_panels[at] = *p;
    g_panel_count++;
    return true;
}

bool app_sim_preset_register(const SimPreset* p) {
    if (!p || !p->name || !p->apply || g_preset_count >= MAX_PRESETS) return false;
    g_presets[g_preset_count++] = *p;
    return true;
}

int app_sim_panel_count(void) {
    ensure();
    return g_panel_count;
}
const SimPanel* app_sim_panel_at(int i) {
    ensure();
    return i >= 0 && i < g_panel_count ? &g_panels[i] : NULL;
}
int app_sim_preset_count(void) {
    ensure();
    return g_preset_count;
}
const SimPreset* app_sim_preset_at(int i) {
    ensure();
    return i >= 0 && i < g_preset_count ? &g_presets[i] : NULL;
}

static void bake_all(App* app, void* user);
static void bake_all_deferred(App* app, void* user) {
    (void)user;
    app_busy_run(app, N_("Bake das simulações"), NULL, TASK_CANCELLABLE, bake_all, NULL);
}

static void bake_all(App* app, void* user) {
    (void)user;
    char err[256];
    int id = task_busy_id();
    if (sim_bake_all(&app->scene, id, err, sizeof err)) {
        app_set_status(app, "%s", TR("Bake das simulações concluído"));
    } else {
        app_set_status(app, "%s: %s", TR("Bake das simulações"), err[0] ? TR(err) : TR("falhou"));
    }
}

void app_sim_bake_all(App* app) { app_defer(app, bake_all_deferred, NULL); } // between UI frames, never inside one

void app_sim_free_all_bakes(App* app) {
    sim_free_all_bakes(&app->scene);
    app_set_status(app, "%s", TR("Bakes das simulações liberados"));
}

void app_sim_reset_all(App* app) {
    sim_reset_all(&app->scene);
    app_set_status(app, "%s", TR("Caches das simulações limpos"));
}

// --- The bake queue, in the background -----------------------------------------------------------------------------------

static int g_queue_task;

void app_sim_queue_all(App* app) {
    if (!sim_queue_active()) sim_queue_clear();
    int n = sim_queue_add(&app->scene, NULL, NULL);
    if (n) app_set_status(app, TR("%d bake(s) na fila"), n);
    else app_set_status(app, "%s", TR("Nada para pôr na fila de bakes"));
}

void app_sim_queue_one(App* app, const char* type_id, const char* name) {
    if (!sim_queue_active()) sim_queue_clear();
    if (sim_queue_add(&app->scene, type_id, name)) app_set_status(app, "%s: %s", TR("Na fila de bakes"), name);
}

void app_sim_queue_stop(App* app) {
    sim_queue_stop();
    app_set_status(app, "%s", TR("Fila de bakes interrompida: o que foi feito fica no disco e continua no próximo bake"));
}

static void queue_blocking(App* app, void* user) { // a type that bakes in one call: under the busy bar
    (void)user;
    sim_queue_tick(&app->scene, 0.0, true);
}
static void queue_blocking_deferred(App* app, void* user) {
    (void)user;
    app_busy_run(app, N_("Bake das simulações"), NULL, TASK_CANCELLABLE, queue_blocking, NULL);
}

// True while the queue has work (the simulations' own catching up waits).
static bool queue_tick(App* app, bool free_now) {
    static bool was_active;
    Scene* s = &app->scene;
    bool active = sim_queue_active();
    if (active && !g_queue_task) g_queue_task = task_begin(N_("Bake das simulações"), TASK_CANCELLABLE);
    if (active && g_queue_task && task_cancel_requested(g_queue_task)) {
        app_sim_queue_stop(app);
        active = false;
    }
    if (active && free_now) {
        if (sim_queue_next_blocks()) app_defer(app, queue_blocking_deferred, NULL);
        else sim_queue_tick(s, 0.025, true);
        active = sim_queue_active();
    }
    if (active && g_queue_task) {
        int r = sim_queue_running();
        const SimBakeItem* it = sim_queue_item(r);
        char d[220];
        if (it && it->stepped) snprintf(d, sizeof d, TR("%s: quadro %d de %d"), it->name, it->next - 1, it->end);
        else snprintf(d, sizeof d, "%s", free_now ? "" : TR("em pausa"));
        task_set_detail(g_queue_task, d);
        task_set_progress(g_queue_task, sim_queue_progress());
    }
    if (!active && g_queue_task) {
        task_end(g_queue_task);
        g_queue_task = 0;
    }
    if (was_active && !active) { // it ended: say how
        int done = 0, failed = 0, stopped = 0;
        const char* why = "";
        for (int i = 0; i < sim_queue_count(); i++) {
            const SimBakeItem* it = sim_queue_item(i);
            done += it->state == SIM_BAKE_DONE;
            stopped += it->state == SIM_BAKE_STOPPED;
            if (it->state == SIM_BAKE_FAILED) {
                failed++;
                why = it->msg;
            }
        }
        if (failed) app_set_status(app, TR("Fila de bakes: %d pronto(s), %d falha(s): %s"), done, failed, TR(why));
        else if (!stopped) app_set_status(app, TR("Fila de bakes concluída: %d bake(s)"), done);
    }
    was_active = active;
    return active;
}

// Between UI frames (main.c, before the scene's evaluation): a move in progress holds the simulations (they show their
// frame carried along), and what a move or a setting left to simulate is simulated a slice at a time, with a task in
// the corner while it lasts, so the UI never freezes.
static bool g_sim_busy;

void app_sim_tick(App* app) {
    static int task, from0;
    sim_set_deferred(true);
    sim_set_interactive(app->view.modal != MODAL_NONE);
    // Pose Mode with the timeline stopped: that armature shows its animation (the physics would hold the bones posed)
    Object* posed = app->mode == MODE_POSE && !app->playing ? app_mode_object(app) : NULL;
    sim_set_posing(posed ? (int)(posed - app->scene.objects) : -1);
    bool work = false;
    bool free_now = !app->view.modal && !app->busy && !app->playing && app->mode == MODE_OBJECT && !app_render_running(app);
    if ((size_t)app->prefs.sim_cache_mb << 20 != simcache_budget()) simcache_set_budget((size_t)app->prefs.sim_cache_mb << 20);
    if (queue_tick(app, free_now)) { // a bake runs: nothing else simulates meanwhile
        g_sim_busy = true;
        if (task) {
            task_end(task);
            task = 0;
        }
        return;
    }
    if (free_now) {
        Scene* s = &app->scene;
        int target = s->frame_current;
        work = sim_background_tick(s, 0.025);
        if (work) {
            int from = sim_pending(s, target);
            if (!task) {
                task = task_begin(N_("Simulando"), 0);
                from0 = from;
            }
            char d[64];
            snprintf(d, sizeof d, TR("quadro %d de %d"), from, target);
            task_set_detail(task, d);
            task_set_progress(task, target > from0 ? (float)(from - from0) / (float)(target - from0) : -1.0f);
        }
    }
    if (!work && task) {
        task_end(task);
        task = 0;
    }
    g_sim_busy = work;
}

bool app_sim_busy(void) { return g_sim_busy; }

vec3 app_sim_preset_anchor(App* app, vec3* size) {
    Scene* s = &app->scene;
    if (size) *size = v3(0, 0, 0);
    int a = s->active;
    if (a < 0 || a >= s->object_count || !s->objects[a].selected || !s->objects[a].visible) return s->cursor;
    vec3 lo, hi;
    object_world_bounds(s, &s->objects[a], &lo, &hi);
    if (!(hi.x >= lo.x && hi.y >= lo.y && hi.z >= lo.z)) return s->cursor;
    if (size) *size = v3_sub(hi, lo);
    return v3(0.5f * (lo.x + hi.x), 0.5f * (lo.y + hi.y), lo.z);
}

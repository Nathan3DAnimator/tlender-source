// The Real-Time engine's prewarm in the program (plan item M8a): when a heavy scene is opened with that engine, its
// conversion for the final render starts at once. The part that reads the scene runs right there, inside the opening
// (about a seventh of the time); the levels of detail, the clusters and the material averages, most of it, run on a
// background thread that touches nothing of the scene. The first F12 then only weighs the lights, uploads and builds
// the acceleration structures. The interface never waits for the thread; F12 does, when it is still running (what is
// left of it is less than starting over).
//
// The prewarmed scene is the one that was opened: it is used only while nothing was edited and the frame is the same;
// otherwise it is dropped and F12 converts as before. It is also dropped after ten minutes without an F12 (it holds
// memory).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "i18n.h"
#include "platform.h"
#include "rt_engine.h"

#define PREWARM_MIN_TRIS 300000u  // below this the conversion takes well under a second
#define PREWARM_KEEP_SECONDS 600.0

enum { RUN_RUNNING = 1, RUN_DONE };

typedef struct PrewarmRun {
    TlThread* thread;
    volatile int32_t state;
    RtPrewarm* p;
    int frame;
    unsigned serial;   // App.edit_serial when it began
    double t0, t_done;
} PrewarmRun;

static PrewarmRun* g_run;        // the open scene's
static bool g_wanted;            // a file was opened: started in the first frame the GPU device is there
static bool g_recovery;          // ...and it was the autosave
static PrewarmRun* g_reap[8];    // abandoned while running: joined and freed once they end

static int prewarm_worker(void* arg) {
    PrewarmRun* r = arg;
    rt_prewarm_work(r->p);
    r->t_done = tl_time_seconds();
    tl_atomic_store(&r->state, RUN_DONE);
    return 0;
}

static void run_free(PrewarmRun* r) {
    tl_thread_join(r->thread);
    rt_prewarm_free(r->p);
    free(r);
}

static void reap(void) {
    for (int i = 0; i < 8; i++)
        if (g_reap[i] && tl_atomic_load(&g_reap[i]->state) == RUN_DONE) {
            run_free(g_reap[i]);
            g_reap[i] = NULL;
        }
}

void app_rt_prewarm_drop(App* app) {
    (void)app;
    g_wanted = false;
    if (!g_run) return;
    if (tl_atomic_load(&g_run->state) == RUN_DONE) run_free(g_run);
    else {
        int at = -1;
        for (int i = 0; i < 8 && at < 0; i++)
            if (!g_reap[i]) at = i;
        if (at >= 0) g_reap[at] = g_run;
        else run_free(g_run); // the list is full: waits for this one
    }
    g_run = NULL;
}

static void prewarm_begin(App* app, void* user) {
    RtPrewarm** out = user;
    char err[200] = "";
    app_evaluate(app); // as F12 does before converting
    *out = rt_prewarm_begin(&app->scene, err, sizeof err);
    if (!*out) printf("[Tlender] Tempo real: sem pré-aquecimento (%s)\n", err);
}

// A file was opened. The work starts in app_rt_prewarm_tick: a file given on the command line opens before the GPU
// device exists.
void app_rt_prewarm_start(App* app, const char* path) {
    app_rt_prewarm_drop(app);
    g_wanted = true;
    g_recovery = path && strcmp(path, app->autosave_path) == 0;
}

static void prewarm_start_now(App* app) {
    reap();
    const char* why = NULL; // why not, for the log
    double free_gb = tl_free_memory_gb();
    uint32_t tris = 0;
    if (getenv("TLENDER_RT_NO_PREWARM")) why = "desligado por TLENDER_RT_NO_PREWARM";
    else if (app->scene.render.engine != RENDER_ENGINE_REALTIME) return; // another engine: nothing to say
    else if (g_recovery) why = "arquivo de recuperação"; // the user decides what to do with it first
    else if (app->view.shading == VP_RENDERED) why = "a vista ativa é Renderizada e empresta a cena dela";
    else if ((tris = scene_stats(&app->scene).tris) < PREWARM_MIN_TRIS) return; // a light scene converts in a moment
    else if (free_gb > 0.0 && free_gb < 4.0) why = "pouca memória livre"; // the converted scene sits in memory until F12
    for (int i = 0; i < TL_MAX_VIEW3D && !why; i++) // a viewport already converted it: F12 borrows that one
        if (app->area3d[i].used && rt_view_has_scene(app->area3d[i].vpr.rt)) why = "uma vista Renderizada já tem a cena";
    if (why) {
        printf("[Tlender] Tempo real: sem pré-aquecimento (%s)\n", why);
        return;
    }
    PrewarmRun* r = calloc(1, sizeof *r);
    if (!r) return;
    r->t0 = tl_time_seconds();
    app_busy_run(app, N_("Preparando a cena do render"), NULL, 0, prewarm_begin, &r->p);
    if (!r->p) {
        free(r);
        return;
    }
    r->frame = app->scene.frame_current;
    r->serial = app->edit_serial;
    r->state = RUN_RUNNING;
    r->thread = tl_thread_start(prewarm_worker, r);
    if (!r->thread) {
        rt_prewarm_free(r->p);
        free(r);
        return;
    }
    g_run = r;
    printf("[Tlender] Tempo real: cena do render lida em %.2f s; os níveis de detalhe seguem em segundo plano\n", tl_time_seconds() - r->t0);
}

static bool run_valid(const App* app) {
    return g_run && app->scene.render.engine == RENDER_ENGINE_REALTIME && app->edit_serial == g_run->serial &&
           app->scene.frame_current == g_run->frame;
}

void app_rt_prewarm_tick(App* app) {
    reap();
    if (g_wanted && app->gpu_dev_ok && app->view.modal == MODAL_NONE) {
        g_wanted = false;
        prewarm_start_now(app);
    }
    if (!g_run) return;
    bool lender = false; // a Rendered viewport took the scene meanwhile: F12 borrows that one
    for (int i = 0; i < TL_MAX_VIEW3D && !lender; i++) lender = app->area3d[i].used && rt_view_has_scene(app->area3d[i].vpr.rt);
    if (!run_valid(app) || lender) app_rt_prewarm_drop(app); // or the scene is no longer the one opened: F12 converts it as it is
    else if (tl_atomic_load(&g_run->state) == RUN_DONE && tl_time_seconds() - g_run->t_done > PREWARM_KEEP_SECONDS) app_rt_prewarm_drop(app);
}

RtPrewarm* app_rt_prewarm_take(App* app) {
    if (!g_run) return NULL;
    if (!run_valid(app)) {
        app_rt_prewarm_drop(app);
        return NULL;
    }
    bool waited = tl_atomic_load(&g_run->state) == RUN_RUNNING;
    while (tl_atomic_load(&g_run->state) == RUN_RUNNING) tl_sleep_seconds(0.002); // F12 came first: the rest of it
    RtPrewarm* p = g_run->p;
    g_run->p = NULL;
    printf("[Tlender] Tempo real: cena pré-aquecida em %.2f s%s\n", g_run->t_done - g_run->t0, waited ? " (o F12 esperou o fim)" : "");
    run_free(g_run);
    g_run = NULL;
    return p;
}

bool app_rt_prewarm_pending(const App* app) {
    (void)app;
    return g_run != NULL || g_wanted;
}

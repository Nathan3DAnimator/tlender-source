// Background work shown with a progress bar (tasks.h) and the blocking work that runs between frames.
//
// What runs on other threads (the GPU kernel compiles, the Render X prepass, the denoiser, the automatic weights)
// only updates its task. What has to run on the main thread because it reads or changes the scene (a render's scene
// build and acceleration structure, an import) is deferred to the start of the next loop iteration, outside the
// ImGui frame, and runs as a "busy" task: whenever it reports with task_step, the pump draws a frame of the UI as it
// was (no input reaches it, so nothing changes the scene under the work) with the progress in front, and keeps the
// window answering the OS.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <GLFW/glfw3.h>

#include "app.h"
#include "crashlog.h"
#include "denoise.h"
#include "platform.h"
#include "rt_engine.h"
#include "tasks.h"
#include "ui.h"

#include <cimgui_impl.h>

#define BUSY_FRAME_SECONDS (1.0 / 30.0) // the pump redraws at most this often
#define BUSY_FIRST_FRAME 0.12           // and not before: quick work shows nothing

bool app_defer(App* app, void (*fn)(App* app, void* user), void* user) {
    int cap = (int)(sizeof app->deferred / sizeof app->deferred[0]);
    if (!fn || app->deferred_count >= cap) return false;
    app->deferred[app->deferred_count].fn = fn;
    app->deferred[app->deferred_count].user = user;
    app->deferred_count++;
    return true;
}

void app_run_deferred(App* app) {
    // What runs may defer more (an animation render's next frame): that waits for the next loop iteration.
    int n = app->deferred_count;
    if (n <= 0) return;
    struct AppDeferred list[sizeof app->deferred / sizeof app->deferred[0]];
    memcpy(list, app->deferred, sizeof list[0] * (size_t)n);
    app->deferred_count = 0;
    for (int i = 0; i < n; i++) list[i].fn(app, list[i].user);
}

bool app_in_frame(void) {
    ImGuiContext* g = igGetCurrentContext();
    return g && g->WithinFrameScope;
}

static void busy_pump(void* user) {
    App* app = user;
    double now = tl_time_seconds();
    if (app_in_frame()) return; // inside a frame: nothing drawn, the window does not answer (a hang for the watchdog)
    tl_watchdog_beat(); // the work goes on with its progress bar: not a hang (crashlog.h)
    if (now - app->busy_last_frame < BUSY_FRAME_SECONDS) return;
    app->busy_last_frame = now;
    glfwPollEvents(); // the window keeps answering (Windows marks a window "not responding" after 5 s)
    if (glfwGetKey(app->window, GLFW_KEY_ESCAPE) == GLFW_PRESS) task_request_cancel(app->busy_task);
    int fbw = 0, fbh = 0;
    glfwGetFramebufferSize(app->window, &fbw, &fbh);
    if (fbw == 0 || fbh == 0 || glfwGetWindowAttrib(app->window, GLFW_ICONIFIED)) return;
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    igGetCurrentContext()->InputEventsQueue.Size = 0; // the UI only shows: clicks and keys made now are dropped
    igNewFrame();
    ImGuiIO* io = igGetIO_Nil();
    float vx, vy, vw, vh;
    ui_layout(app, &vx, &vy, &vw, &vh);
    view3d_set_rect(&app->view, vx, vy, vw, vh, io->DisplayFramebufferScale.x, io->DisplayFramebufferScale.y);
    view3d_update(&app->view);
    ui_draw(app); // with app->busy: the progress in front, nothing that would run an operation
    igRender();
    app_frame_present(app);
}

void app_busy_run(App* app, const char* name_msgid, const char* detail, int flags, void (*fn)(App* app, void* user),
                  void* user) {
    if (app->busy) { // already inside one: its bar goes on
        fn(app, user);
        return;
    }
    int id = task_begin(name_msgid, flags);
    if (detail) task_set_detail(id, detail);
    task_set_progress(id, 0.0f);
    app->busy = true;
    app->busy_task = id;
    app->busy_last_frame = tl_time_seconds() + BUSY_FIRST_FRAME - BUSY_FRAME_SECONDS;
    task_busy_begin(id, busy_pump, app);
    fn(app, user);
    task_busy_end();
    task_end(id);
    app->busy = false;
    app->busy_task = 0;
}

// --- Tasks of the background work that has no owner polling it ---

static void sync_task(int* id, bool running, const char* name_msgid, float progress, const char* detail) {
    if (!running) {
        task_end(*id);
        *id = 0;
        return;
    }
    if (!*id || !task_alive(*id)) *id = task_begin(name_msgid, 0);
    task_set_progress(*id, progress);
    task_set_detail(*id, detail ? detail : "");
}

void app_tasks_tick(App* app) {
    char detail[64] = "";
    // The GPU kernels: the path tracers' (the warm-up at start-up, the scene's, any a render asks for) and the Tempo
    // real's, in one bar. The driver gives no progress: the bar counts seconds of work (tasks.h: TaskCompileBatch), the
    // real time of what finished and runs, the expected time of what waits scaled by how the others did, and says how
    // long is left. (Before: 2 s expected per kernel, and a 166 s compile left the bar at 99.9% for minutes.)
    GpuKernelsProgress kp = { 0 };
    bool compiling = app->gpu_dev_ok && gpu_kernels_progress(&app->gpu_dev, &kp, &app->pipe_bar);
    if (compiling) {
        char left[32];
        task_format_remaining(kp.remaining, left, sizeof left);
        // a compile far past its time near the end is nearly all that is left: the bar only creeps, the text says why
        if (kp.overrun > 0.0 && kp.remaining < 2.0 * kp.overrun) {
            task_format_duration(kp.overrun, left, sizeof left);
            snprintf(detail, sizeof detail, TR("%d de %d, um kernel há %s (mais que o esperado)"), kp.done, kp.total, left);
        } else if (left[0]) snprintf(detail, sizeof detail, TR("%d de %d, falta %s"), kp.done, kp.total, left);
        else snprintf(detail, sizeof detail, TR("%d de %d"), kp.done, kp.total);
    }
    float frac = kp.fraction;
    sync_task(&app->pipe_task, compiling, N_("Compilando os kernels da GPU"), frac, detail);

    // The Render X irradiance cache of the render in progress.
    const RenderStatus* st = &app->render_status;
    bool prepass = app_render_running(app) && st->prepass_total > 0 && st->prepass_fraction < 1.0f && !st->compiling;
    if (prepass) snprintf(detail, sizeof detail, TR("%d de %d passes"), st->prepass_done, st->prepass_total);
    sync_task(&app->prepass_task, prepass, N_("Pré-passe do cache (Render X)"),
              st->prepass_fraction, detail);

    // The denoiser: its device warming up during a render, then the final image (on a thread, denoise.h).
    if (app->denoise_warm && denoise_job_done(app->denoise_warm)) {
        denoise_job_finish(app->denoise_warm, NULL, NULL, 0);
        app->denoise_warm = NULL;
    }
    DenoiseJob* dj = app->denoise_job ? app->denoise_job : app->denoise_warm;
    bool starting = dj && denoise_job_starting(dj);
    sync_task(&app->denoise_task, dj != NULL, starting ? N_("Iniciando o denoiser (OIDN)") : N_("Denoiser"),
              starting ? -1.0f : denoise_job_progress(dj), NULL);
    if (app->denoise_task) task_set_name(app->denoise_task, starting ? N_("Iniciando o denoiser (OIDN)") : N_("Denoiser"));
}

#include "tasks.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#ifdef __ANDROID__
#include "tl_android.h"
#endif

// Cost per UI frame matters (the modelers' meshes take millions of triangles, the frame budget is the scene's): with
// nothing running, a snapshot is one atomic load. A task's id names its slot (id - 1 = generation * 32 + slot), so the
// calls a worker makes often (progress, cancel polling) are atomics on the slot, no lock and no search; the lock only
// guards begin/end and the texts (name, detail), a few times per task.
typedef struct Task {
    volatile int32_t id;       // 0: free
    volatile int32_t progress; // millionths, -1 unknown
    volatile int32_t cancel;
    TaskInfo info;             // name, detail, flags, start (under the lock)
} Task;

static Task g_tasks[TL_MAX_TASKS];
static int32_t g_gen;
static volatile int32_t g_count; // live tasks
static volatile int32_t g_lock;

static void lock(void) {
    while (!tl_atomic_cas(&g_lock, 0, 1)) tl_cpu_relax();
}
static void unlock(void) { tl_atomic_store(&g_lock, 0); }

// The slot of a live id (a stale id, of a task that ended, finds nothing).
static Task* slot_of(int id) {
    if (id <= 0) return NULL;
    Task* t = &g_tasks[(id - 1) % TL_MAX_TASKS];
    return tl_atomic_load(&t->id) == id ? t : NULL;
}

static int32_t encode_progress(float progress) {
    if (!(progress == progress && progress >= 0.0f)) return -1; // unknown (also NaN)
    return (int32_t)(fminf(progress, 1.0f) * 1e6f + 0.5f);
}

int task_begin(const char* name_msgid, int flags) {
    double now = tl_time_seconds();
    lock();
    int id = 0;
    for (int i = 0; i < TL_MAX_TASKS; i++) {
        Task* t = &g_tasks[i];
        if (tl_atomic_load(&t->id)) continue;
        memset(&t->info, 0, sizeof t->info);
        snprintf(t->info.name, sizeof t->info.name, "%s", name_msgid ? name_msgid : "");
        t->info.flags = flags;
        t->info.start = now;
        tl_atomic_store(&t->progress, -1);
        tl_atomic_store(&t->cancel, 0);
        g_gen = (g_gen + 1) & 0x3ffffff;
        id = g_gen * TL_MAX_TASKS + i + 1;
        t->info.id = id;
        tl_atomic_store(&t->id, id);
        tl_atomic_add(&g_count, 1);
        break;
    }
    unlock();
    return id;
}

void task_set_name(int id, const char* name_msgid) {
    if (!slot_of(id)) return;
    lock();
    Task* t = slot_of(id);
    if (t && strcmp(t->info.name, name_msgid ? name_msgid : "") != 0)
        snprintf(t->info.name, sizeof t->info.name, "%s", name_msgid ? name_msgid : "");
    unlock();
}

void task_set_detail(int id, const char* detail) {
    if (!slot_of(id)) return;
    lock();
    Task* t = slot_of(id);
    if (t) snprintf(t->info.detail, sizeof t->info.detail, "%s", detail ? detail : "");
    unlock();
}

void task_set_progress(int id, float progress) {
    Task* t = slot_of(id);
    if (t) tl_atomic_store(&t->progress, encode_progress(progress));
}

void task_end(int id) {
    if (!slot_of(id)) return;
    lock();
    Task* t = slot_of(id);
    if (t) {
        tl_atomic_store(&t->id, 0);
        tl_atomic_add(&g_count, -1);
    }
    unlock();
}

bool task_alive(int id) { return slot_of(id) != NULL; }

void task_request_cancel(int id) {
    Task* t = slot_of(id);
    if (t && (t->info.flags & TASK_CANCELLABLE)) tl_atomic_store(&t->cancel, 1);
}

bool task_cancel_requested(int id) {
    Task* t = slot_of(id);
    return t && tl_atomic_load(&t->cancel) != 0;
}

static void read_task(const Task* t, TaskInfo* out) {
    *out = t->info;
    int32_t p = tl_atomic_load((volatile int32_t*)&t->progress);
    out->progress = p < 0 ? -1.0f : (float)p * 1e-6f;
    out->cancel_requested = tl_atomic_load((volatile int32_t*)&t->cancel) != 0;
}

int task_snapshot(TaskInfo* out, int cap) {
    if (tl_atomic_load(&g_count) <= 0) return 0; // the usual frame: nothing runs
    lock();
    int n = 0;
    for (int i = 0; i < TL_MAX_TASKS && n < cap; i++)
        if (tl_atomic_load(&g_tasks[i].id)) read_task(&g_tasks[i], &out[n++]);
    unlock();
    // oldest first
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && (out[j - 1].start > out[j].start ||
                                  (out[j - 1].start == out[j].start && out[j - 1].id > out[j].id)); j--) {
            TaskInfo tmp = out[j];
            out[j] = out[j - 1];
            out[j - 1] = tmp;
        }
    return n;
}

int task_count(void) { return tl_atomic_load(&g_count); }

bool task_visible(const TaskInfo* t, double now) { return now - t->start >= TASK_SHOW_DELAY; }

float task_estimate(double elapsed, double expected, float cap) {
    if (elapsed <= 0.0) return 0.0f;
    if (expected <= 0.0) expected = 1.0;
    double r = elapsed / expected;
    // Linear to 80% of the cap at the expected time, then it approaches the cap (5% left at twice the time).
    double f = r <= 1.0 ? 0.8 * r : 1.0 - 0.2 * exp(-(r - 1.0) * 1.4);
    return (float)(f * cap);
}

void task_compile_done(TaskCompileBatch* b, double real, double expected) {
    if (real < 0.0) real = 0.0;
    b->done_real += real;
    if (real > 0.5 && expected > 0.0) { // a pipeline the driver compiled (a hit of a big kernel takes ~0.3 s)
        b->fit_real += real;
        b->fit_expected += expected;
    }
    b->done++;
    b->total++;
}

void task_compile_running(TaskCompileBatch* b, double elapsed, double expected) {
    if (b->running < TASK_COMPILE_RUNNING) {
        b->run_elapsed[b->running] = elapsed > 0.0 ? elapsed : 0.0;
        b->run_expected[b->running] = expected > 0.05 ? expected : 0.05;
        b->running++;
    } else b->wait_expected += expected;
    b->total++;
}

void task_compile_waiting(TaskCompileBatch* b, double expected) {
    b->wait_expected += expected > 0.05 ? expected : 0.05;
    b->total++;
}

void task_compile_merge(TaskCompileBatch* dst, const TaskCompileBatch* src) {
    dst->done_real += src->done_real;
    dst->fit_real += src->fit_real;
    dst->fit_expected += src->fit_expected;
    for (int i = 0; i < src->running; i++) {
        if (dst->running < TASK_COMPILE_RUNNING) {
            dst->run_elapsed[dst->running] = src->run_elapsed[i];
            dst->run_expected[dst->running++] = src->run_expected[i];
        } else dst->wait_expected += src->run_expected[i];
    }
    dst->wait_expected += src->wait_expected;
    dst->done += src->done;
    dst->total += src->total;
}

// How much slower (or faster) than expected the compiles go: the finished ones, and at least as slow as the running
// ones that all went past their time (the first minutes of a cold start, before any finished).
static double compile_factor(const TaskCompileBatch* b) {
    double factor = b->fit_expected > 0.0 ? b->fit_real / b->fit_expected : 1.0;
    if (b->running > 0) {
        double lo = 1e30;
        for (int i = 0; i < b->running; i++) {
            double r = b->run_elapsed[i] / b->run_expected[i];
            if (r < lo) lo = r;
        }
        if (lo > factor) factor = lo;
    }
    return factor < 0.2 ? 0.2 : (factor > 50.0 ? 50.0 : factor);
}

double task_compile_overrun(const TaskCompileBatch* b) {
    if (b->total <= b->done) return -1.0;
    double factor = compile_factor(b), longest = -1.0;
    for (int i = 0; i < b->running; i++)
        if (b->run_elapsed[i] > 1.25 * b->run_expected[i] * factor + 2.0 && b->run_elapsed[i] > longest)
            longest = b->run_elapsed[i];
    return longest;
}

float task_compile_fraction(const TaskCompileBatch* b, int threads, double* remaining) {
    double factor = compile_factor(b);
    double done = b->done_real, total = b->done_real, run_left = 0.0, longest = 0.0;
    for (int i = 0; i < b->running; i++) {
        double e = b->run_elapsed[i], x = b->run_expected[i] * factor;
        // one past its time (even scaled) still needs a while: a guess that grows with it, so the bar keeps moving
        double left = x > e ? x - e : 0.25 * e + 0.5;
        done += e;
        total += e + left;
        run_left += left;
        if (left > longest) longest = left;
    }
    double wait = b->wait_expected * factor;
    total += wait;
    if (threads < 1) threads = 1;
    if (remaining) {
        double spread = (run_left + wait) / (double)threads;
        *remaining = b->total > b->done ? (longest > spread ? longest : spread) : 0.0;
    }
    float f = total > 0.0 ? (float)(done / total) : 0.0f;
    return f > 0.99f ? 0.99f : f;
}

float task_compile_shown(float* shown, double* t, float f, double now) {
    // Never back within a batch (an estimate that grew), and never still: below what was shown it creeps on toward
    // the end (half the way in ~80 s) until the estimate catches up.
    double dt = *t > 0.0 && now > *t ? now - *t : 0.0;
    *t = now;
    if (f > *shown) *shown = f;
    else if (*shown < 0.995f) *shown += (0.995f - *shown) * (float)(1.0 - exp(-dt / 120.0));
    return *shown;
}

void task_format_duration(double s, char* out, int cap) {
    if (cap <= 0) return;
    if (s < 0.0) s = 0.0;
    if (s < 60.0) snprintf(out, (size_t)cap, "%.0f s", s);
    else if (s < 3600.0) snprintf(out, (size_t)cap, "%d min %02d s", (int)(s / 60.0), (int)s % 60);
    else snprintf(out, (size_t)cap, "%d h %02d min", (int)(s / 3600.0), (int)(s / 60.0) % 60);
}

void task_format_remaining(double s, char* out, int cap) {
    if (cap <= 0) return;
    out[0] = '\0';
    if (!(s >= 0.0) || s > 6.0 * 3600.0) return;
    if (s < 1.5) snprintf(out, (size_t)cap, "<1 s");
    else if (s < 60.0) snprintf(out, (size_t)cap, "~%.0f s", s < 10.0 ? s : 5.0 * floor(s / 5.0 + 0.5));
    else if (s < 3600.0) {
        int m = (int)(s / 60.0), r = (int)(s - m * 60.0) / 10 * 10;
        if (m < 5 && r > 0) snprintf(out, (size_t)cap, "~%d min %d s", m, r);
        else snprintf(out, (size_t)cap, "~%d min", (int)(s / 60.0 + 0.5));
    } else snprintf(out, (size_t)cap, "~%d h %02d min", (int)(s / 3600.0), (int)(s / 60.0) % 60);
}

// --- Blocking work ---

static int g_busy;
static void (*g_pump)(void* user);
static void* g_pump_user;
static uint32_t g_busy_thread;
// The steps' ranges of the calling thread: the busy task's on the main thread, a bound worker's own (task_worker_bind)
static __declspec(thread) float t_lo[8] = { 0.0f }, t_hi[8] = { 1.0f };
static __declspec(thread) int t_depth;
static __declspec(thread) int t_bound;

static int g_cancel_after; // the in-app test (TLENDER_SMOKE): the next busy task is cancelled at this step (0: never)

void task_test_cancel_after(int steps) { g_cancel_after = steps; }

void task_busy_begin(int id, void (*pump)(void* user), void* user) {
    g_busy = id;
    g_busy_thread = tl_thread_id();
    g_pump = pump;
    g_pump_user = user;
    t_depth = 0;
}

void task_busy_end(void) {
    g_busy = 0;
    g_pump = NULL;
    g_pump_user = NULL;
}

int task_busy_id(void) { return g_busy; }

void task_worker_bind(int id) {
    t_bound = id;
    t_depth = 0;
    t_lo[0] = 0.0f, t_hi[0] = 1.0f;
}

int task_current_id(void) { return t_bound ? t_bound : g_busy; }

static bool on_busy_thread(void) { return g_busy && tl_thread_id() == g_busy_thread; }

// The task the calling thread's steps fill: its bound task, or the busy one on the busy thread (0: none)
static int step_task(void) { return t_bound ? t_bound : on_busy_thread() ? g_busy : 0; }

bool task_cancelled(void) {
    int id = step_task();
    return id && task_cancel_requested(id);
}

static void step_pump(void) {
    if (!t_bound && g_pump) g_pump(g_pump_user); // a worker never draws
}

void task_step_push(float lo, float hi) {
    if (!step_task()) return;
    lo = fmaxf(0.0f, fminf(lo, 1.0f));
    hi = fmaxf(lo, fminf(hi, 1.0f));
    float a = t_lo[t_depth], b = t_hi[t_depth];
    if (t_depth + 1 < (int)(sizeof t_lo / sizeof t_lo[0])) t_depth++;
    t_lo[t_depth] = a + (b - a) * lo;
    t_hi[t_depth] = a + (b - a) * hi;
}

void task_step_pop(void) {
    if (step_task() && t_depth > 0) t_depth--;
}

void task_step(float f) {
    int id = step_task();
    if (!id) return; // nothing busy, or a pool worker inside the busy work: not its steps
    f = f == f ? fmaxf(0.0f, fminf(f, 1.0f)) : 0.0f;
    task_set_progress(id, t_lo[t_depth] + (t_hi[t_depth] - t_lo[t_depth]) * f);
    if (g_cancel_after > 0 && id == g_busy && --g_cancel_after == 0) task_request_cancel(id);
    step_pump();
}

void task_step_detail(const char* detail) {
    int id = step_task();
    if (!id) return; // nothing busy, or a pool worker inside the busy work: not its steps
    task_set_detail(id, detail);
    step_pump();
}

bool task_get(int id, TaskInfo* out) {
    if (!slot_of(id)) return false;
    lock();
    Task* t = slot_of(id);
    if (t) read_task(t, out);
    unlock();
    return t != NULL;
}

void task_pump(void) {
    if (on_busy_thread() && !t_bound && g_pump) g_pump(g_pump_user);
}

void startup_mark(const char* step) {
    static double t0, prev;
    static int on = -1;
    double now = tl_time_seconds();
    if (on < 0) on = getenv("TLENDER_STARTUP_PROFILE") != NULL;
    if (!step) {
        t0 = prev = now;
        return;
    }
    if (on) printf("[abertura] %-26s %7.1f ms  (total %7.1f ms)\n", step, (now - prev) * 1000.0, (now - t0) * 1000.0);
    else if (now - prev > 1.0) printf("[abertura] lenta: %s %.1f s (total %.1f s)\n", step, now - prev, now - t0);
    if (on || now - prev > 1.0) fflush(stdout);
    prev = now;
    startup_pump();
}

static bool g_startup_pump;
void startup_set_pump(bool on) { g_startup_pump = on; }
void startup_pump(void) {
#ifdef __ANDROID__
    if (g_startup_pump) tl_android_pump_events();
#endif
}

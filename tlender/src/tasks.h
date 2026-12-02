// Background work the UI shows with a progress bar: the notices in the bottom-right corner (name, progress, time,
// cancel) and a summary in the status bar. Anything that runs for a while registers here: the automatic weights,
// the GPU kernel compiles, a render's scene build and Render X prepass, the denoiser's start-up, imports.
//
// Thread-safe: a worker thread may update its own task (progress, detail) and poll for a cancel request; the UI reads
// a snapshot each frame. Names are msgids (N_("...")), translated where they are shown; details are plain text.
#pragma once
#include <stdbool.h>

#define TL_MAX_TASKS 32
#define TASK_NAME_LEN 96
#define TASK_DETAIL_LEN 96

enum {
    TASK_CANCELLABLE = 1 << 0, // the notice shows a cancel button (the owner polls task_cancel_requested)
};

typedef struct TaskInfo {
    int id;
    char name[TASK_NAME_LEN];     // msgid
    char detail[TASK_DETAIL_LEN]; // plain text (an object, "3 / 16"...), may be empty
    float progress;               // 0..1, or < 0 when unknown (a spinner instead of a bar)
    int flags;
    double start;                 // tl_time_seconds() when it began
    bool cancel_requested;
} TaskInfo;

// Starts a task (progress unknown). Returns its id (> 0), or 0 when the table is full: every other call accepts 0 and
// does nothing, so a caller never has to check.
int task_begin(const char* name_msgid, int flags);
void task_set_name(int id, const char* name_msgid);
void task_set_detail(int id, const char* detail);
void task_set_progress(int id, float progress); // clamped to 0..1; < 0 = unknown
void task_end(int id);
bool task_alive(int id);

// The UI's cancel button; the owner sees it with task_cancel_requested and ends the task.
void task_request_cancel(int id);
bool task_cancel_requested(int id);

// The running tasks, oldest first. Returns how many were written.
int task_snapshot(TaskInfo* out, int cap);
int task_count(void);
bool task_get(int id, TaskInfo* out); // false when it ended

// A notice appears only after this long, so that work finishing at once (a compiled kernel already in the cache)
// doesn't flash a bar.
#define TASK_SHOW_DELAY 0.3
bool task_visible(const TaskInfo* t, double now);

// Progress of a step the code can't measure (a driver compile, a library's start-up) from its expected duration:
// grows with the elapsed time and slows down as it nears `cap`, never reaching it, so a slower run than expected
// still moves and never shows done before it is.
float task_estimate(double elapsed, double expected, float cap);

// A batch of compiles the driver gives no progress for (the GPU kernels), measured in seconds of work: what finished
// counts by the time it really took, what runs by its time so far, what waits by its expected time. The expected times
// are scaled by how the finished ones (and the running ones past theirs) did against theirs, so a slower machine, a
// loaded CPU or a kernel that grew since the times were learned moves the bar by the real time, not by a guess that
// ran out (before: each running compile approached its share and the bar sat at 99% for minutes).
#define TASK_COMPILE_RUNNING 16
typedef struct TaskCompileBatch {
    double done_real;                  // seconds the finished ones took
    double fit_real, fit_expected;     // ...the ones the driver really compiled (a cache hit says nothing), and their expected
    int running;
    double run_elapsed[TASK_COMPILE_RUNNING], run_expected[TASK_COMPILE_RUNNING];
    double wait_expected;              // sum of the waiting ones
    int done, total;
} TaskCompileBatch;
void task_compile_done(TaskCompileBatch* b, double real, double expected);
void task_compile_running(TaskCompileBatch* b, double elapsed, double expected);
void task_compile_waiting(TaskCompileBatch* b, double expected);
void task_compile_merge(TaskCompileBatch* dst, const TaskCompileBatch* src); // two pools of compiles in one bar
// How long the compile that went furthest past its (scaled) expected time has been running, < 0 when none did: near the
// end such a compile is nearly all that is left, the bar can only creep, and the text says why.
double task_compile_overrun(const TaskCompileBatch* b);
// The fraction (0..0.99) and the seconds left with `threads` compiling side by side (< 0: nothing to go on).
float task_compile_fraction(const TaskCompileBatch* b, int threads, double* remaining);
// What the bar shows of fraction f (*shown, *t: its state, 0 at a batch's start): never back, never still (below what
// it showed, it creeps on until the estimate catches up).
float task_compile_shown(float* shown, double* t, float f, double now);
void task_format_duration(double seconds, char* out, int cap); // "45 s", "2 min 46 s"
// The remaining time as the bar says it ("~40 s", "~2 min"), "" when unknown.
void task_format_remaining(double seconds, char* out, int cap);

// --- Blocking work on the main thread (a render's scene build, an import) ---
// The app runs it between frames and registers a pump that redraws the window (input blocked) with the progress.
// Code deep inside reports with task_step: no-op when nothing is busy (or on another thread), so the same functions
// serve the tests, the Rendered viewport and the app. Steps fill the current range of the task (0..1 at first):
// task_step_push narrows it for a sub-step (nested), task_step_pop goes back.
void task_busy_begin(int id, void (*pump)(void* user), void* user);
void task_busy_end(void);
int task_busy_id(void);
void task_step_push(float lo, float hi); // the following steps fill [lo, hi] of the current range
void task_step_pop(void);
void task_step(float f);
void task_step_detail(const char* detail);
// Only lets the pump redraw (the progress stays): long phases inside shared code (mesh_rebuild) that don't know their
// share of the bar keep the window answering.
void task_pump(void);

// --- Work on a thread of its own (the program keeps answering) ---
// A worker thread binds its task: the task_step* calls of the same shared code then fill that task's bar (never a
// pump), and task_current_id gives it to the cancel checks. 0 unbinds.
void task_worker_bind(int id);
// The calling thread's bound task, else the busy one (0: none).
int task_current_id(void);
// The cancel button (or Esc while busy) of the task the calling code's steps fill (task_step): readers poll it between
// steps and give up, leaving the scene as it was. False when nothing is busy (tests, the command line).
bool task_cancelled(void);
// The in-app test only: the busy task that runs next is cancelled at its n-th step (as its notice's button would).
void task_test_cancel_after(int steps);

// TLENDER_STARTUP_PROFILE=1: prints how long each step of the startup took (stdout). startup_mark(NULL) starts the clock.
// A step over 1 s is printed even without it (a bug report's log then shows where a slow start went).
void startup_mark(const char* step);
// Tlender Mobile: between startup_set_pump(true) and (false) (the device made, the main loop not yet running),
// startup_mark and startup_pump read Android's input and lifecycle events, so a slow start-up never leaves a touch
// unanswered for 5 s ("not responding", bug #138). Nothing on the PC.
void startup_set_pump(bool on);
void startup_pump(void);

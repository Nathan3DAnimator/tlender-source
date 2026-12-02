// The Mocap tab's progress while it reconstructs (PC): which step of the queue runs ("Etapa 3 de 8: ExMR - pontos 2D"),
// how far the step is when the worker says (current/total; a moving bar when it does not: loading a model, `0/N`),
// the whole queue's percentage and the time left. As RGB MoCap's window does it (mocap/task_progress.py TaskProgress and
// gui.py task_descriptor / update_task_progress):
//   - a step's estimate is the time the same stage took before: the `stages.<stage>.elapsed` of every earlier project in
//     the engine's projects folder (project.json; the same numbers its `*_receipt.json` keep) fitted against the frames
//     (seconds = a + b * frames, per model and stage), this session's own steps, and a small table measured on the
//     user's PC (RTX 3060) when nothing else is known;
//   - while a step reports current/total the rate measured from its last samples (model loading excluded: only samples
//     after the first positive count) says the step's time left; else its estimate minus the time it ran;
//   - the time left is the step's plus every queued step's estimate; the percentage is the elapsed time over the elapsed
//     plus the left, never going back.
// A job of the session can be several steps: `exmr_batch` runs exmr_preprocess, exmr_features and exmr in one process
// (its `batch_item_start` events move the step), a people batch runs a stage for several takes (index/count).
// Pure logic, no ImGui: the interface (ui_mocap_progress.c) polls mpr_status.
#pragma once
#include <stdbool.h>
#include <stddef.h>

struct MocapEvent;

#define MPR_MAX_STEPS 192
#define MPR_HISTORY 96

typedef struct MprStep {
    char stage[48]; // the worker's stage ("track", "exmr_preprocess"...), "@rotate", "@fit", "@people_scene"
    int frames;     // the frames it works on (one take)
    int items;      // takes in a batch (1 for a single job)
} MprStep;

typedef struct MprFit { // seconds = a + b * frames for one (model, stage)
    char model[16], stage[48];
    double n, sx, sy, sxx, sxy; // the sums of the observations
} MprFit;

typedef struct MocapProgress {
    bool active;
    double started;            // the queue's start (seconds, tl_time_seconds)
    int completed;             // steps finished
    char model[16];            // "exmr", "flowhmr", "gvhmr"
    // the step running
    bool in_step;
    MprStep step;
    double step_started, estimate; // estimate < 0: unknown
    double current, total;     // the worker's last progress (total 0: it did not say)
    char phase[128];           // the progress phase the samples belong to (a new phase restarts the rate)
    char message[256];         // the worker's last message
    double sample_t[12], sample_c[12];
    int nsamples;
    double rate;               // units a second (0: not measured)
    int item, items;           // a batch: the take running (1-based) and how many
    bool cached;
    // what comes after it
    int nqueued;
    MprStep queued[MPR_MAX_STEPS];
    float shown;               // the overall fraction shown so far (it never goes back)
    // the estimates
    int nfits;
    MprFit fits[MPR_HISTORY];
    bool learned;              // the projects folder was read
    const char* title;         // msgid of what the queue does ("Mocap: reconstruindo em 3D"): the task's name
} MocapProgress;

typedef struct MprStatus {
    bool active;
    int step, steps;           // 1-based step and the steps in all
    char label[128];           // the step in words ("ExMR: pontos 2D do corpo")
    char message[256];         // the worker's message (English: RGB MoCap's)
    int item, items;           // a batch's take
    float step_fraction;       // 0..1, < 0 unknown (the bar moves back and forth)
    float fraction;            // the queue, 0..1
    double remaining;          // seconds, < 0 unknown
    bool remaining_total;      // the remaining time covers every step (else only this one)
    double elapsed;            // since the queue started
} MprStatus;

void mpr_init(MocapProgress* p);
// The queue starts (forgets the steps; keeps what it learned).
void mpr_reset(MocapProgress* p, double now, const char* model);
// Learns from every earlier project under dir (the engine's <home>/projects): project.json "stages" with "elapsed" and
// its "frames" and "pipeline.model". Once per session (cheap afterwards). Returns the observations read.
int mpr_learn_projects(MocapProgress* p, const char* dir);
// One observation (the tests; a finished step does it itself).
void mpr_learn(MocapProgress* p, const char* model, const char* stage, int frames, double seconds);
// The estimate of a step (seconds; < 0 unknown).
double mpr_estimate(const MocapProgress* p, const char* model, const char* stage, int frames, int items);

// A step starts / ends (ok: it finished; its time is learned unless the worker said it came from the cache).
void mpr_begin(MocapProgress* p, double now, const MprStep* step);
void mpr_end(MocapProgress* p, double now, bool ok);
// The steps still queued after the running one (replaces the list).
void mpr_set_queued(MocapProgress* p, const MprStep* steps, int n);
// A worker event: progress (current/total, message, phase), batch_item_start (moves to its stage, the take),
// complete (cached).
void mpr_event(MocapProgress* p, const struct MocapEvent* ev, double now);
// The queue ended (the bar goes away).
void mpr_finish(MocapProgress* p);
void mpr_status(MocapProgress* p, double now, MprStatus* out);

// A stage in words (translated), e.g. "exmr_preprocess" -> "ExMR: pontos 2D do corpo".
const char* mpr_stage_label(const char* stage);
// Whether a stage is one step the user sees (the small helpers "@people options" are not).
bool mpr_stage_counts(const char* stage);
// The stages a batch job runs, in order (exmr_batch: 3; flow_batch "all": 2...). phase: the request's ("all" or one).
int mpr_batch_stages(const char* stage, const char* phase, const char* (*out)[4]);

// --- The session's queue as steps (mocap_session_progress.c; hooks of mocap_session.c) ---
struct MocapSession;
MocapProgress* ms_progress(struct MocapSession* ms); // created on first use
void ms_progress_free(struct MocapSession* ms);
void ms_progress_start(struct MocapSession* ms);              // ms_start_queue: the queue's steps, the estimates
void ms_progress_job(struct MocapSession* ms, int first_job); // a job started: the jobs [first_job, head) are its steps
void ms_progress_event(struct MocapSession* ms, const struct MocapEvent* ev);
void ms_progress_job_end(struct MocapSession* ms, bool ok);
void ms_progress_fit(struct MocapSession* ms);                // the step after the export runs (ms_fit_poll)
void ms_progress_finish(struct MocapSession* ms, bool ok);    // done, failed or cancelled

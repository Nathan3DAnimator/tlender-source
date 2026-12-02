// The mocap engine (plan RG, notas-dev/mocap-rgbmocap-embutido-plano.md): RGB MoCap's code (MIT) lives in the Tlender
// package (<exe>/mocap_engine, a copy without changes; ours is only in mocap_engine/_tlender) and runs as RGB MoCap
// runs it: one process per stage (`worker_boot.py <stage> ...` on the Python runtime its registry picks), progress as
// JSON lines prefixed "@@MOCAP@@".
//
// The Python runtimes (~12 GB) and the models (~29 GB) do not go in the package: they come from an RGB MoCap
// installation (the "source", Preferences > AI). The engine folder (the "home", by default <source's parent>/Tlender-Motor)
// joins our code with the source's runtimes, models and weights through junctions and hardlinks
// (_tlender/tlender_home.py), so the source installation is never changed and nothing is downloaded again. Tlender's
// projects and caches live in the home. PC only (CUDA + PyTorch): the Android build keeps the ONNX pipeline.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "io_json.h"

typedef struct MocapEngine {
    char source[1024]; // the RGB MoCap installation (runtime/python.exe, worker_boot.py, models/)
    char home[1024];   // the engine folder (mounted from code + source)
    char code[1024];   // RGB MoCap's code inside Tlender (<exe>/mocap_engine; TLENDER_MOCAP_ENGINE_CODE: another one)
} MocapEngine;

// Whether dir is an RGB MoCap installation (worker_boot.py, mocap/worker.py, runtime/python.exe).
bool mocap_engine_is_install(const char* dir);
// The code folder next to the executable (or TLENDER_MOCAP_ENGINE_CODE); false when it is missing.
bool mocap_engine_code_dir(char* out, size_t cap);
// The default home for a source: <its parent>/Tlender-Motor (same drive: hardlinks work, nothing is copied).
void mocap_engine_default_home(const char* source, char* out, size_t cap);
// Fills e (home "" = the default) and mounts the home when it is not up to date with the code and the source (a
// check is fast; a full mount copies ~2600 code files once, seconds). False with the reason.
bool mocap_engine_open(MocapEngine* e, const char* source, const char* home, char* err, size_t cap);
// Whether the installed runtimes match this code (`tlender_run.py --check`: RGB MoCap's own installer hashes).
bool mocap_engine_check(const MocapEngine* e, char* err, size_t cap);

// What the interface shows, read from RGB MoCap's own tables (`tlender_run.py --info`): {"tools": [{key, label,
// reconstruction, refinement, live, stages}], "models": [{key, name, relative, url, ready, bytes, minimum_bytes, manual,
// downloadable}], "stage_requirements": {stage: [model keys]}, "runtimes": {folder: installed}}. json_free it.
bool mocap_engine_info(const MocapEngine* e, JsonDoc* doc, char* err, size_t cap);

// --- One stage as a process --------------------------------------------------------------------------------------------
typedef enum MocapEventKind {
    MEV_PROGRESS = 0, // current/total (total 0: unknown), message
    MEV_INFO,         // message
    MEV_COMPLETE,     // output (the stage's result path)
    MEV_FAILED,       // message
    MEV_BLOCKED,      // message (a missing model, a resource limit)
    MEV_OTHER,        // any other event (people_found, compute_plan, resource_mode...): only type and json
    MEV_LOG,          // a plain output line (no prefix): message
} MocapEventKind;

typedef struct MocapEvent {
    MocapEventKind kind;
    char type[48];      // the event's "type" ("" for MEV_LOG)
    char stage[48];     // its "stage" when it says one
    char message[512];  // "message" (or "phase"); for MEV_LOG the line
    char output[1024];  // "complete": "output"
    double current, total;
    char json[2048];    // the event's JSON as it came (cut at the size)
} MocapEvent;

typedef struct MocapJob MocapJob;
// Starts `stage args...` (each arg one argument; quoted here) through _tlender/tlender_run.py with the home's shared
// Python. NULL with the reason.
MocapJob* mocap_engine_start(const MocapEngine* e, const char* stage, const char* const* args, int nargs, char* err, size_t cap);
// The same with environment variables for the worker ("KEY=VALUE"; only RGB_MOCAP_*, PYTORCH_*, CUDA_* pass), as the
// app's GUI sets them (RGB_MOCAP_COMPUTE_MODE, RGB_MOCAP_EXMR_OPTIONS, RGB_MOCAP_FLOW_*...).
MocapJob* mocap_engine_start_env(const MocapEngine* e, const char* const* env, int nenv, const char* stage, const char* const* args, int nargs,
                                 char* err, size_t cap);
// Any program as a job (argv[0] the executable; each item one argument) in folder cwd (NULL: the current one): the
// helper scripts and the tests.
MocapJob* mocap_engine_start_argv(const char* const* argv, int n, const char* cwd, char* err, size_t cap);
// The next event read so far (never blocks); false when there is none now.
bool mocap_job_next(MocapJob* j, MocapEvent* ev);
// Whether the process ended (exit code in *code); read the remaining events with mocap_job_next after it.
bool mocap_job_done(MocapJob* j, int* code);
// Kills it and every process it started (the Job Object).
void mocap_job_cancel(MocapJob* j);
void mocap_job_free(MocapJob* j);
// The last plain output lines (the console tail, for an error message).
const char* mocap_job_log_tail(const MocapJob* j);

// Runs a stage to the end. on_event (may be NULL) sees every event; returning false cancels. On success *output (if
// given) is the "complete" event's output. False with the reason (the "failed" message, or the console's last line).
typedef bool (*MocapEventFn)(void* user, const MocapEvent* ev);
bool mocap_engine_run(const MocapEngine* e, const char* stage, const char* const* args, int nargs, MocapEventFn on_event,
                      void* user, char* output, size_t output_cap, char* err, size_t err_cap);

// Parses one output line (exposed for the tests): "@@MOCAP@@{...}" fills an event, anything else is MEV_LOG.
void mocap_engine_parse_line(const char* line, MocapEvent* ev);

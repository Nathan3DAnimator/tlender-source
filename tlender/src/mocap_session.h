// The Mocap tab's session (plan RG4, PC): the same job queue RGB MoCap's window runs (mocap/gui.py: input_jobs,
// run_full, apply_correction, next_job; mocap/queue_groups.py: join_single_pipeline), on the engine of mocap_engine.h.
// One worker process at a time; every stage gets the environment the window gives it (resource mode, ExMR and FlowHMR
// options). "Reconstruct 3D" for one person:
//   prepare --video V --start s --end e [--project root] --motion-tool M --result K [correction arguments]
//   track, then ExMR: exmr_batch (exmr_preprocess + exmr_features + exmr in one process, a request file)
//               FlowHMR: flow_camera, flow_batch (flow_features + flowhmr)     GVHMR: gvhmr
//   [correct --result K], export / flow_export --result K, and rig --result K when the export left no rig
// with K = initial or corrected_initial. The prepared project is the folder `prepare` reports; the result is
// `<project>/<K>_mixamo.json` (mocap_engine_scene.h puts it in the scene). Pure logic: the interface polls it.
#pragma once
#include "mocap_engine.h"
#include <stdbool.h>
#include <stddef.h>

#define MS_MAX_JOBS 96 // several people: a person per row, batches, correct/export of every take (mocap_people.h)
#define MS_MAX_ARGS 24

typedef enum MsState { MS_IDLE = 0, MS_RUNNING, MS_DONE, MS_FAILED, MS_CANCELLED } MsState;

typedef struct MsJob {
    char stage[48];
    int nargs;
    char args[MS_MAX_ARGS][1100];
    bool with_project; // "--project <the prepared project>" goes first when it runs
} MsJob;

typedef struct MsSettings {
    char model[32];         // "exmr" (the default, as in RGB MoCap), "flowhmr", "gvhmr"
    bool low_memory;        // Resource Mode: Low Memory (else Automatic)
    bool resource_safety;   // on by default
    // ExMR
    bool exmr_moving;       // Camera: Moving (else Static)
    bool exmr_smooth;       // Smooth Motion (global smoothing)
    // FlowHMR
    int flow_interval;      // Camera/Sampling: 0 every frame, -1 static (no VGGT), 1 2 5 10 30
    bool flow_fast_sam, flow_batch4, flow_gpu_crop, flow_hand_stride4, flow_hamer;
    // Motion Correction
    bool correction;
    char preset[16];        // weak | normal | strong
    bool multi_level;       // Correction Mode: multi_level (else flat)
    bool foot_lock, hand_lock;
    bool auto_floor;
    float floor, pelvis_offset;
    // "Ajustar à imagem" (mocap_engine_fit.h): the body re-placed by the picture's 2D after the export (on by default)
    bool fit_image;
    int fit_2d;             // MefSource: 0 automatic, 1 RGB MoCap's (Sapiens2), 2 RTMW-x
    float fit_hfov;         // the camera's horizontal field of view (degrees; 0: automatic, mef_project_lens)
} MsSettings;

typedef struct MocapSession {
    MocapEngine eng;
    bool engine_ok;
    MsSettings set;
    char video[1024];
    double start, end;           // seconds of the source (end <= start: to the end)
    char root[1024];             // the workspace root once known (projects/<stem>_<key>_project)
    char project[1024];          // the model's project `prepare` made
    char kind[64];               // the result being made (initial / corrected_initial)
    MsJob jobs[MS_MAX_JOBS];
    int njobs, head;
    MocapJob* job;
    char stage[48];              // the stage running
    char request[1100];          // a batch request file to remove when its job ends
    MsState state;
    char status[512];            // what is happening (the last progress message, or the failure)
    double current, total;       // progress of the stage (total 0: unknown)
    char console[8192];          // the worker's output tail
    bool result_ready;           // <project>/<kind>_mixamo.json exists after the queue
    int result_serial;           // grows each time a result becomes ready
    struct MsPeople* people;     // Find person and several people (mocap_people.h); NULL until used
    struct MefJob* fit_job;      // the step after the export (mocap_engine_fit.h): RGB MoCap's camera, "Ajustar à imagem"
    int fit_state;               // 0 to run, 1 running, 2 done
    char fit_note[512];          // what it did
    char original[1024];         // the video as opened when the engine gets a turned copy in `video` (mocap_rotate.h)
    int rotation;                // degrees clockwise on top of the file's own: 0, 90, 180, 270
    bool face_only;              // the queue is ms_prepare_face's: done after face_track (no motion, no rig)
    struct MocapProgress* progress; // the steps, the percentage and the time left (mocap_progress.h)
} MocapSession;

void ms_defaults(MsSettings* s);
void ms_init(MocapSession* ms);
void ms_free(MocapSession* ms); // cancels a running job
// The engine from an RGB MoCap installation (Preferences > AI); false with the reason in ms->status.
bool ms_open_engine(MocapSession* ms, const char* source, const char* home);
void ms_set_video(MocapSession* ms, const char* path, double start, double end);
// The result kind the settings make: "corrected_initial" or "initial".
const char* ms_result_kind(const MsSettings* s);
// Queues and starts "Reconstruct 3D"; false (with ms->status) when it cannot start.
bool ms_reconstruct(MocapSession* ms);
// A face-only video (the Mocap tab's video list): the clip prepared as "Reconstruct 3D" would (its project) and the
// face tracked on it (face_track: MediaPipe on the CPU, `<project>/face_capture.npz`), no body. Ends as a result does
// (result_serial grows) with ms->project set; false (ms->status) when it cannot start.
bool ms_prepare_face(MocapSession* ms);
// "Apply Correction" on the prepared project: saves the settings into its project.json and runs correct + export.
bool ms_apply_correction(MocapSession* ms);
void ms_cancel(MocapSession* ms);
// Advances the queue (non-blocking); true when something changed (status, state, a new result).
bool ms_poll(MocapSession* ms);
bool ms_busy(const MocapSession* ms);
// Starts the queue already in ms->jobs (mocap_people.c builds its own); false with ms->status.
bool ms_start_queue(MocapSession* ms);

// The environment a stage gets (exposed for the tests): "KEY=VALUE" strings into env (n returned).
int ms_stage_env(const MsSettings* s, char env[][256], int cap);
// The queue "Reconstruct 3D" builds (exposed for the tests); false when the model is unknown.
bool ms_build_reconstruct(MocapSession* ms);

// "Find person" and several people on the Mocap tab (plan RG4, PC): RGB MoCap's people workflow on the session's queue
// (mocap_session.h). As its window does (mocap/people_ui.py, person_tracking.py, queue_groups.py, gui.py):
//   Find person:   prepare --video --start --end [--project root] --motion-tool M      (no --result), then
//                  people --project P   or   sam31_people --project P --sam31-options {"prompt", "time", "points"}
//                  (just `people --project <root>` when the trim is the group's). The worker writes <P>/people.json
//                  (people with id, name, color, checked, first/last, preview, takes) and people/<gen>/person_XXXX/
//                  (thumbnail.png, tracking.npz with the boxes) and says `people_found`.
//   Reconstruct:   the model's options (and the shared floor) into <root>/project.json, then for every checked person
//                  person --project <root> --person-id N --first-frame F --end-frame E --result K + correction
//                  (each says `person_prepared` with its takes); after the last one the model stages of every take,
//                  grouped in batches (exmr_batch / flow_batch / gvhmr_batch with a request file in
//                  <home>/cache/worker_jobs/, queue_groups.grouped_jobs), then correct / export of every take.
//   Afterwards:    rig for a take whose export left no <K>_mixamo.json, and the shared scene (scene_camera.py +
//                  scene_export.context): where each take stands, as RGB MoCap places it.
// people.json is written by RGB MoCap's own code (_tlender/tlender_people.py: its `input` holds a nanosecond mtime a
// double cannot keep), off the interface thread. Pure logic: the interface (ui_mocap_people.c) polls it.
#pragma once
#include <stdbool.h>
#include <stddef.h>

struct MocapSession;
struct MocapEvent;
struct MsJob;

#define MSP_MAX_PEOPLE 64
#define MSP_MAX_TAKES 16  // per person
#define MSP_MAX_POINTS 16 // SAM 3.1 clicks (its prompt dialog's limit)
#define MSP_MAX_RUN 128   // takes one run handles (queue_groups.MAX_ITEMS)
#define MSP_PATH 1024

typedef struct MspTake {
    char project[MSP_PATH]; // absolute
    int first, end;         // frames of the group's working video
} MspTake;

typedef struct MspPerson {
    int id;
    char name[128];
    char color[8]; // "#rrggbb"
    bool checked;
    int first, last, observations;
    char preview[MSP_PATH]; // absolute: thumbnail.png, tracking.npz
    int ntakes;
    MspTake takes[MSP_MAX_TAKES];
} MspPerson;

typedef enum MspMode { MSP_NONE = 0, MSP_FIND, MSP_RECONSTRUCT, MSP_CORRECT } MspMode;

// A take of the run that just ended, where RGB MoCap's shared scene puts it
typedef struct MspPlaced {
    int person;
    char name[128];
    char color[8];
    char project[MSP_PATH];
    int first, end;
    bool placed;         // false: the take stays where its model put it (error says why)
    float transform[16]; // row major, RGB MoCap's axes (Y up, metres): the take's world into the scene's
    char error[256];
} MspPlaced;

typedef struct MsPeople {
    // the group (people.json and the root's project.json)
    char root[MSP_PATH];
    bool loaded;
    double start, end, fps; // seconds of the source the group covers; its working fps
    int frames, width, height;
    char model[32];         // the motion model the group was prepared for (another model: Find person again)
    int count;
    MspPerson people[MSP_MAX_PEOPLE];
    int active;
    char method[96];
    // Find person's method
    bool sam31;
    char prompt[128];
    float points[MSP_MAX_POINTS][2]; // normalized (x, y) on the frame
    int npoints;
    double mark_time;                // the source's second the points were marked on
    // the run
    MspMode mode, finished;          // finished: the mode of the run that just ended (the interface takes it)
    char kind[64];
    int first_frame, end_frame;      // the run's range in the group's frames
    int nrun;
    char run[MSP_MAX_RUN][MSP_PATH]; // the takes of this run (person_prepared)
    int run_person[MSP_MAX_RUN];
    bool rig_tried, scene_done, broken; // broken: the takes could not be queued (ms->status)
    int pending_person;              // a person whose person_prepared did not fit the event: its takes from people.json
    char requests[32][MSP_PATH];     // batch requests written ahead (removed when the run ends)
    int nrequests;
    int nplaced;
    MspPlaced placed[MSP_MAX_RUN];
    // edits waiting for people.json (one helper at a time, never while the queue runs)
    char edit_patch[8192];
    void* edit_job;
} MsPeople;

MsPeople* msp_get(struct MocapSession* ms); // created on first use
void msp_free(struct MocapSession* ms);
void msp_clear(struct MocapSession* ms); // forgets the group (another video)
// A group exists with people in it: Reconstruct 3D and Apply Correction work on the checked people.
bool msp_active(const struct MocapSession* ms);
// Reads <root>/people.json and <root>/project.json. False with the reason.
bool msp_load(struct MocapSession* ms, const char* root, char* err, size_t cap);
// Whether SAM 3.1 can run (its runtime and checkpoint in the engine's home).
bool msp_sam31_ready(const struct MocapSession* ms, char* why, size_t cap);

// Find person on the video's trim (ms->start/end): queues and starts. False with ms->status.
bool msp_find(struct MocapSession* ms);
// The queue Find person builds (exposed for the tests).
bool msp_build_find(struct MocapSession* ms);
// Reconstruct 3D for the checked people / Apply Correction on every take of the group.
bool msp_reconstruct(struct MocapSession* ms);
bool msp_build_reconstruct(struct MocapSession* ms); // the tests: without starting
bool msp_apply_correction(struct MocapSession* ms);

// Edits written to people.json (the list's check box, name, color, the active row)
void msp_set_checked(struct MocapSession* ms, int id, bool on);
void msp_rename(struct MocapSession* ms, int id, const char* name);
void msp_set_color(struct MocapSession* ms, int id, const char* hex);
void msp_poll_edits(struct MocapSession* ms);  // starts the next helper when idle
void msp_flush_edits(struct MocapSession* ms); // waits for the edits (the tests; the queues use the two below)
// A queue just built: the edits still to write go first ("@people edit"), so the click never waits for Python
void msp_edits_into_queue(struct MocapSession* ms);
// No helper is writing people.json now (the queue waits for it before its first job)
bool msp_edits_idle(struct MocapSession* ms);
MspPerson* msp_person(struct MocapSession* ms, int id);

// queue_groups.grouped_jobs: the model stages of the takes (stage x project, in order) as worker jobs; batches carry
// the items (indices into projects) and a phase.
typedef struct MspGroupJob {
    char stage[48];
    char phase[24]; // "" for a single job
    int nitems;
    int items[MSP_MAX_RUN];
} MspGroupJob;
int msp_group(const char (*stages)[48], const int* project_of, int n, int nprojects, MspGroupJob* out, int cap);
// The request file of a batch (queue_groups.write_request): {"version": 1, "root", "phase", "jobs": [...]}; malloc'd.
char* msp_request_json(const char* root, const char* phase, const char* const* projects, int n, const char* result);

// --- The session's hooks (mocap_session.c) ---
void msp_on_event(struct MocapSession* ms, const struct MocapEvent* ev);
// The queue ran out: 1 more jobs were queued, 0 the run is done, -1 it failed (ms->status).
int msp_queue_end(struct MocapSession* ms);
// Starts a helper job ("@people <args>"); false with ms->status.
bool msp_start_helper(struct MocapSession* ms, struct MsJob* j);
void msp_run_ended(struct MocapSession* ms, bool ok); // cancelled / failed / done: the requests written ahead go

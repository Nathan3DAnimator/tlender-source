// Bakes a frame at a time and the bake queue (plan items S3 and S6).
//
// A bake here is driven from outside: sim_bake_step simulates frames for a slice of time and returns, so the app runs
// it between UI frames (the window keeps answering, the bake is "in the background") and the command line runs it to
// the end. The simulation types that have the stepped callbacks (SimType.bake_begin/bake_frame/bake_end) write each
// frame into their .tlsim as it ends (simcache.h): stopping at any moment loses nothing, and starting the same bake
// again goes on from the last frame in the file. The other types still bake in one blocking call (SimType.bake).
//
// The queue is a list of bakes (type + instance name) of one scene, run one after the other. Main thread only.
#pragma once
#include <stdbool.h>

#include "sim.h"

typedef enum SimBakeState {
    SIM_BAKE_WAITING = 0,
    SIM_BAKE_RUNNING = 1,
    SIM_BAKE_DONE = 2,
    SIM_BAKE_FAILED = 3,
    SIM_BAKE_STOPPED = 4, // interrupted: what is done stays in the file
} SimBakeState;

typedef struct SimBake SimBake;

// True when the type bakes a frame at a time into a .tlsim (resumable).
bool sim_type_stepped(const SimType* t);
// Starts (or resumes) the bake of instance `i` of a type. NULL with the reason when it cannot start.
SimBake* sim_bake_start(struct Scene* s, const SimType* t, int i, char* err, int cap);
// Simulates frames for about `budget` seconds (<= 0: one frame). `restore`: the scene goes back to the frame it was at
// when the slice ends (the app; the frames of the next slice are then prepared again). RUNNING, DONE or FAILED (err).
SimBakeState sim_bake_step(SimBake* b, double budget, bool restore, char* err, int cap);
// Ends it: a bake that is not done is closed as interrupted (its frames stay on disk). Frees `b`.
void sim_bake_finish(SimBake* b);
// Where it is: the frame range, the next frame to simulate and the simulated frames this run found already done (the
// start frame, which is the input itself, is not counted).
void sim_bake_progress(const SimBake* b, int* start, int* end, int* next, int* resumed);
// The whole bake in one call (the Bake buttons, Bake all): progress and cancel through tasks.h (task_id may be 0).
bool sim_bake_run(struct Scene* s, const SimType* t, int i, int task_id, char* err, int cap);

// --- The queue ---------------------------------------------------------------------------------------------------------

typedef struct SimBakeItem {
    char type[16];
    char name[128];  // the instance's name (SimType.instance)
    SimBakeState state;
    int start, end, next; // while it runs and after
    int resumed;          // frames found already done when it started
    bool stepped;         // the type bakes into a .tlsim
    char msg[200];        // why it failed
} SimBakeItem;

void sim_queue_clear(void);
// Adds the bake of an instance by name (NULL or "": every instance of the type; type NULL: every type that bakes).
// Returns how many were added (an instance already waiting is not added twice).
int sim_queue_add(struct Scene* s, const char* type_id, const char* name);
int sim_queue_count(void);
const SimBakeItem* sim_queue_item(int i);
// Something waits or runs.
bool sim_queue_active(void);
// The next step would run a type without the stepped callbacks: one blocking call for its whole bake (the app shows
// its busy bar around the tick).
bool sim_queue_next_blocks(void);
// Runs the queue for about `budget` seconds (<= 0: one frame). True while something is left.
bool sim_queue_tick(struct Scene* s, double budget, bool restore);
// Stops: the running bake is interrupted (resumable) and the ones waiting are marked stopped.
void sim_queue_stop(void);
void sim_queue_scene_freed(const struct Scene* s);
// The item that runs (or -1) and the whole queue's progress, 0..1.
int sim_queue_running(void);
float sim_queue_progress(void);

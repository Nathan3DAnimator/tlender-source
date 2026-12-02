// The Mocap tab's assistant (plan item MC11 of notas-dev/mocap-por-video-plano.md, section 3): the six steps from the
// videos to the character, and what each step keeps so it can be redone without losing the others.
//   1. Fontes       the take's sources (video files, webcams, phones), each with its role (body / face / both); added
//                   sources are analyzed in the background (the 2D networks on every frame, the brightness, a
//                   thumbnail) and the role is suggested (a big face = Face).
//   2. Sincronizar  MC2 on the sound, the brightness and the motion of the 2D points, the clap marks; a source dragged
//                   by hand keeps its offset.
//   3. Calibrar     MC5: the cameras by the actor alone (2+ cameras), the floor and the scale by the actor's height;
//                   one camera is solved with the tracking (MC6).
//   4. Rastrear     the body (MC5 triangulation + skeleton, or MC6 from one camera), the fingers (MC8), the face (MC7),
//                   and the quality of every moment with its reason.
//   5. Limpar       MC9 through mocap_wizard_ext.h.
//   6. Aplicar      MC10 through mocap_wizard_ext.h.
// The heavy work runs on one thread (a job at a time); its results are handed over by mw_poll on the UI's thread, so
// what the interface reads never changes under it. Pure of UI (no ImGui); no Scene except through mwx_apply.
#ifndef TLENDER_MOCAP_WIZARD_H
#define TLENDER_MOCAP_WIZARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mocap_body.h"
#include "mocap_face.h"
#include "mocap_sync.h"
#include "mocap_take.h"
#include "mocap_wizard_ext.h"

#define MW_MAX_SOURCES MOCAP_MAX_SOURCES
#define MW_MAX_SEGMENTS 256
#define MW_THUMB_W 256

enum { MW_STEP_SOURCES = 0, MW_STEP_SYNC, MW_STEP_CALIB, MW_STEP_TRACK, MW_STEP_CLEAN, MW_STEP_APPLY, MW_STEP_COUNT };
enum { MW_TODO = 0, MW_RUNNING, MW_DONE, MW_FAILED, MW_STALE };
enum { MW_JOB_NONE = 0, MW_JOB_ANALYZE, MW_JOB_SYNC, MW_JOB_CALIB, MW_JOB_TRACK, MW_JOB_CLEAN };
// How the body is solved
enum { MW_MODE_NONE = 0, MW_MODE_MULTI, MW_MODE_MONO, MW_MODE_FACE_ONLY };
// A moment's quality and its reason
enum { MW_Q_GOOD = 0, MW_Q_FAIR, MW_Q_BAD };
enum { MW_WHY_NONE = 0, MW_WHY_OCCLUDED, MW_WHY_OUT_OF_FRAME, MW_WHY_BLURRY, MW_WHY_NO_PERSON, MW_WHY_FEW_VIEWS, MW_WHY_COUNT };

const char* mw_step_label(int step);   // msgid ("Fontes", "Sincronizar"...)
const char* mw_step_hint(int step);    // msgid: one line on what the step does
const char* mw_reason_label(int why);  // msgid ("oclusão", "fora do quadro"...)

typedef struct MwSource {
    // what the analysis found (published by mw_poll)
    bool analyzed;
    int frames;               // = the take source's frame_count
    float* kp;                // frames * MBD_POINTS * 3: x, y (pixels), confidence
    float* kp_seen;           // the same with the points the picture does not really show at confidence 0
                              // (mocap_presence_points): the cameras' calibration and triangulation
    float* luma;              // frames: the mean brightness (MC2's sync by image)
    float* motion;            // frames: the person's speed (0..1), drawn on the sync's timeline
    float* wave;              // the sound's envelope (0..1) at wave_rate per source second (after the sync job)
    int wave_count;
    double wave_rate;
    uint8_t* thumb;           // RGBA top row first, the middle frame
    int thumb_w, thumb_h, thumb_rev;
    int suggested_role;       // MOCAP_ROLE_*
    bool role_user;           // the user chose the role (no more suggestions)
    float face_frac;          // the face's height over the frame's (median of the frames with a person)
    float person_frac;        // frames with a person
    // fine tuning
    bool moving;              // the camera moves (a drone, a phone in the hand)
    bool manual;              // the sync was set by hand (dragged): kept by the automatic sync
    bool has_mark;            // a clap marked
    double mark_t;            // its time on the source's clock
    float progress;           // the analysis of this source (0..1), written by the worker
    char note[160];           // what went wrong
} MwSource;

typedef struct MwSegment {
    double t0, t1;
    int level;                // MW_Q_*
    int why;                  // MW_WHY_*
} MwSegment;

typedef struct MwSettings {
    int set;                  // MOCAP_SET_HIGH (after recording) or MOCAP_SET_LIVE (quicker)
    float actor_height;       // meters, 0: found from the take (1.75 when it can't)
    float hfov_deg;           // one camera without a known lens: its horizontal field of view (60)
    bool hands, face;         // the fingers and the face too
    bool claude;              // one camera: key frames checked by Claude (mocap_claude.h: the facing, what is on the
                              // picture); needs the user's API key and the internet
    float smooth_ms;          // the skeleton's smoothing (MC5: 60 ms)
    double rate;              // the motion's grid (60 Hz)
    int offscreen;            // a body part out of the frame: MOCAP_PRESENCE_AUTO (hold up to 2 s, then the T pose),
                              // _HOLD (the pose seen before / after), _REST (the T pose)
    char cache_dir[1024];     // the 2D results of each video are kept here ("": not kept)
} MwSettings;
void mw_settings_default(MwSettings* s);

typedef struct MwJobOut MwJobOut; // the worker's results before mw_poll hands them over

typedef struct MocapWizard {
    MocapTake take;
    MwSource src[MW_MAX_SOURCES];
    MwSettings set;
    int state[MW_STEP_COUNT];       // MW_TODO...
    char report[MW_STEP_COUNT][320]; // the last run of each step, in words
    // 2. sync
    MocapSyncResult* sync;          // the last automatic run (NULL before); the timeline's confidences
    // 3. calibration
    int mode;                       // MW_MODE_*
    int mono_source;                // MW_MODE_MONO: the source solved
    MocapCamCalib cam[MW_MAX_SOURCES];
    bool cam_ok[MW_MAX_SOURCES];
    float calib_rms_px;
    float found_height;             // the actor's height used (m)
    // 4. tracking
    MwMotion motion;
    MwFace face;
    float* mono_cam;                // MW_MODE_MONO: the camera per motion frame (12 floats: R camera -> world, C)
    float* quality;                 // motion.frames: 0..1
    uint8_t* why;                   // motion.frames: MW_WHY_*
    MwSegment seg[MW_MAX_SEGMENTS];
    int seg_count;
    bool presence;                  // the parts the video does not show were held (mocap_presence.h)
    uint8_t body_seen[MBJ_COUNT];   // which joints the take shows somewhere (the others at rest)
    // 5. cleanup
    MwxCleanOptions clean_opt;
    MwMotion clean;
    double clean_span[2];           // the cleanup job redoes only this span (t0 < t1), else everything
    // 6. applying
    MwxApplyReport applied;
    bool has_applied;
    // the job
    struct TlThread* thread;
    volatile int32_t job, cancel, finished;
    float progress;                 // 0..1 of the running job
    char status[256];               // what it is doing now
    MwJobOut* out;
    bool chain;                     // "Fazer tudo": the next step starts when one ends (until Aplicar)
    double time;                    // the playhead (take seconds)
} MocapWizard;

void mw_init(MocapWizard* w);
void mw_free(MocapWizard* w);          // stops the job first
void mw_reset(MocapWizard* w);         // empty take, settings kept

// --- Sources (the UI's thread; not while a job runs: mw_busy) -----------------------------------------------------
// A video file into the take: its index, -1 with err. The thumbnail is made now; the analysis by mw_start(ANALYZE).
int mw_add_video(MocapWizard* w, const char* path, char* err, size_t cap);
// A recorded source (webcam / phone: its times and clock sync already set)
int mw_add_source(MocapWizard* w, const MocapSource* s);
void mw_remove_source(MocapWizard* w, int i);
// Sources put into w->take by someone else (mocap_link_collect: the phones' recordings) from index first on.
void mw_adopt(MocapWizard* w, int first);
// The take from a .tlmocap (its sources; the analysis runs again, from the cache when it was done before), and the take
// saved with the results as its tracks ("body133" per source, "body3d" and "arkit52" of the take). False with err.
bool mw_load_take(MocapWizard* w, const char* path, char* err, size_t cap);
bool mw_save_take(MocapWizard* w, const char* path, char* err, size_t cap);
void mw_set_role(MocapWizard* w, int i, int role); // by the user
// The take's span of all its sources (take seconds)
void mw_span(const MocapWizard* w, double* t0, double* t1);
bool mw_needs_analysis(const MocapWizard* w);

// --- Sync edits ---------------------------------------------------------------------------------------------------
// The source dragged on the timeline: its offset moved by dt seconds (manual from now on).
void mw_nudge_sync(MocapWizard* w, int i, double dt);
// A clap at take time t, marked in every source (snapped to the sharpest sound or flash near it by the next sync).
void mw_mark_clap(MocapWizard* w, double t);
void mw_clear_marks(MocapWizard* w);

// --- Jobs ---------------------------------------------------------------------------------------------------------
// Starts a job (false when one runs or its step can't run yet: why in w->status). The steps after it go stale.
bool mw_start(MocapWizard* w, int job);
// The step a job belongs to, and the job of a step (MW_JOB_NONE for Aplicar)
int mw_job_step(int job);
int mw_step_job(int step);
// Whether a step can run now (its inputs are there), and why not (msgid) when it can't.
bool mw_can_run(const MocapWizard* w, int step, const char** why);
bool mw_busy(const MocapWizard* w);
void mw_cancel(MocapWizard* w);
// Every redraw on the UI's thread: a finished job's results handed over (true when something changed); with chain,
// the next step started.
bool mw_poll(MocapWizard* w);
// "Fazer tudo": the first step not done yet, and the next ones after it (chain) up to the cleanup. False when nothing
// could start.
bool mw_start_all(MocapWizard* w);
// Runs a job to its end on this thread (the tests): mw_start + wait + mw_poll. False when it failed.
bool mw_run(MocapWizard* w, int job);

// The motion the later steps use: the cleaned one when the cleanup is done, else the tracked one.
const MwMotion* mw_result(const MocapWizard* w);
// The quality at a take time (MW_Q_*, -1 outside) and its reason
int mw_quality_at(const MocapWizard* w, double t, int* why);
// A source's frame shown at a take time (-1 outside its span)
int mw_source_frame(const MocapWizard* w, int i, double t);

// Applies the result (Aplicar): mwx_apply with the take's motion and face. False with err.
bool mw_apply(MocapWizard* w, struct Scene* s, const MwxApplyOptions* o, char* err, size_t cap);

#endif

// Several videos on the Mocap tab (PC; notas-dev/mocap-motor-embutido.md, "Vários vídeos"): a list of videos, each
// marked as
//   - "Pessoa nova" (a new person): reconstructed on its own, its armature of its own; the videos of different people
//     stand side by side in the scene;
//   - "Outro ângulo de <X>" (another angle of video X): the same scene filmed by another camera; grouped with X (the
//     group's reference), synchronized (mocap_fuse.h: sound, 2D movement, brightness; or the user's delay) and fused
//     into one motion (the best of the angles, mocap_fuse.h).
// The video the tab shows (and "Achar pessoas", the trim, the contacts work on) is the list's active one. "Reconstruir 3D"
// with two or more videos runs the session's queue (mocap_session.h) for each video in turn (its trim, its people when
// "Achar pessoas" found them there), then the fit step's 2D for every take that lacks it; the interface puts the groups
// in the scene when the run is through. Pure logic: no UI, no scene.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define MV_MAX 16
#define MV_MAX_TAKES 16 // the people of one video that one run reconstructed

struct MocapSession;

typedef enum MvRole { MV_ROLE_PERSON = 0, MV_ROLE_ANGLE = 1 } MvRole;
// What a video is for (21/11/2026): the body and the face (the default, as before), the body only (its face is not
// used), or the face only (a close camera on the face: no body reconstruction, only the project and the face's
// tracking; never fused nor put in the scene as an armature; synchronized with its group's reference by the sound, or
// the user's delay; its face is the group's face)
typedef enum MvContent { MV_CONTENT_BOTH = 0, MV_CONTENT_BODY = 1, MV_CONTENT_FACE = 2, MV_CONTENT_COUNT } MvContent;

// A take one video's run made: one person (the whole video's when no people were found)
typedef struct MvTake {
    char project[1024]; // the model project (or the person's take)
    char name[128];     // the person's ("" for the video's own)
    char color[8];
    int person;         // the person's id (-1: the video's own)
    double start;       // the take's first second in the video's clip (the group's working video)
    bool placed;        // RGB MoCap's shared scene placed it (transform)
    float transform[16];
} MvTake;

typedef struct MvItem {
    int id;                 // stable (the roles refer to it)
    char path[1024];
    double duration, fps;   // the video's
    int width, height;
    int role;               // MvRole
    int content;            // MvContent
    int angle_of;           // the id of the video this is another angle of (role ANGLE)
    float trim0, trim1;     // seconds of the video (trim1 <= trim0: to the end)
    // the sync with its group's reference: the reference's clip second = offset + this clip's second
    double offset;
    bool offset_manual;     // the user's delay (the automatic sync leaves it)
    bool synced;            // offset measured (or manual)
    float sync_conf;
    int sync_method;        // MOCAP_SYNC_*
    // "Achar pessoas" found a group in this video (its root): the run reconstructs its checked people
    bool people;
    char root[1024];
    // the last run's result
    char kind[64];
    int ntakes;
    MvTake takes[MV_MAX_TAKES];
    int result_serial;      // grows with each result of this video
} MvItem;

typedef struct MvList {
    int count;
    MvItem items[MV_MAX];
    int active;             // the video the tab shows (-1: none)
    int next_id;
} MvList;

void mv_init(MvList* l);
// A video added at the end (its role "new person"); the index, or the existing one when the path is already there, -1 when
// the list is full.
int mv_add(MvList* l, const char* path, double duration, double fps, int width, int height);
// Removed: the angles of a reference go with the first of them as the new reference.
void mv_remove(MvList* l, int index);
int mv_find_id(const MvList* l, int id); // the index (-1)
// "Pessoa nova", or "Outro ângulo de" the video at index `of` (its group's reference when `of` is itself an angle). A
// reference that becomes an angle takes its own angles along. False when `of` is the video itself or not in the list.
bool mv_set_role(MvList* l, int index, MvRole role, int of);
int mv_reference(const MvList* l, int index);                  // the index of its group's reference
int mv_group(const MvList* l, int reference, int* out, int cap); // the group's indices (the reference first)
int mv_groups(const MvList* l, int* refs, int cap);            // every group's reference, in the list's order
const char* mv_content_name(int content); // msgid: "Corpo e rosto", "Só corpo", "Só rosto"
// Sets what the video is for. A face-only video that is a group's reference with angles hands the reference to its
// first angle; a face-only video alone, with another video in the list that has the body, joins that video's group (the
// face of that body). Returns whether anything changed.
bool mv_set_content(MvList* l, int index, MvContent content);
bool mv_has_body(const MvList* l, int index); // the video's body is reconstructed and put in the scene
// The video whose face the group of `index` uses: the group's first face-only video, else the group's first video with
// the body and the face (the reference first); -1 when the group has no face (every video "Só corpo").
int mv_face_source(const MvList* l, int index);
// The text of an item's role ("Pessoa nova" / "Outro ângulo de <name>")
void mv_role_label(const MvList* l, int index, char* out, size_t cap);
void mv_file_name(const char* path, char* out, size_t cap); // the file's name without the folder

// Saved as JSON (the list, the roles, the trims, the delays, the people's roots); the results stay on disk in the projects
bool mv_save(const MvList* l, const char* path, char* err, size_t cap);
bool mv_load(MvList* l, const char* path, char* err, size_t cap);

// --- The run over the list ----------------------------------------------------------------------------------------------
typedef enum MvRunState { MVR_IDLE = 0, MVR_RUNNING, MVR_DONE, MVR_FAILED } MvRunState;

typedef struct MvRun {
    MvRunState state;
    int order[MV_MAX], n, at; // the videos in the order they run
    int phase;                // 0 the reconstruction of order[at]; 1 the 2D of its takes (the fit step)
    int take;                 // phase 1: the next take
    int serial;               // the session's result_serial seen
    char message[512];
} MvRun;

// The tab's hooks into the session: switching the active video keeps each video's trim, project and people
typedef struct MvSessionHooks {
    void (*open_video)(void* user, const char* path); // the tab shows the video (its duration, the session's video)
    void (*set_trim)(void* user, float start, float end);
    void* user;
} MvSessionHooks;
// The active video becomes `index`: the session's people group (when "Achar pessoas" ran on the old one) is kept in the
// old item; the new one's trim and people come back.
void mv_activate(MvList* l, struct MocapSession* ms, int index, const MvSessionHooks* h);
// Remembers what the session knows of the active video (its people group, its trim) into its item
void mv_store_active(MvList* l, struct MocapSession* ms, float trim0, float trim1);

// Starts "Reconstruir 3D" over every video (false with run->message: nothing to run, the engine not ready...).
bool mv_run_start(MvList* l, struct MocapSession* ms, MvRun* run, const MvSessionHooks* h);
// After ms_poll: records the result of the video that ran and starts the next one. 1 running, 0 done (every video has
// its takes), -1 failed or cancelled (run->message).
int mv_run_poll(MvList* l, struct MocapSession* ms, MvRun* run, const MvSessionHooks* h);
bool mv_run_active(const MvRun* run);
void mv_run_cancel(MvRun* run, struct MocapSession* ms);

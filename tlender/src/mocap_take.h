// Mocap by video (notas-dev/mocap-por-video-plano.md), item MC1: the take. A take is what was filmed of one
// performance: its sources (video files, the PC's webcams, phones over Wi-Fi), each with the real time of every frame
// on its own clock, how that clock maps onto the take's (the sync, MC2), and the results computed from them (the 2D
// points of each source, the 3D joints of the take, the face's curves: MC3, MC5..MC8).
//
// Clocks and times:
//   - A source's frame_time[i] is when its frame i (0-based; the movie's frame i + 1 in video_in.h) was taken, in
//     seconds on the source's own clock, the first frame usually at 0. Phones record with a variable frame rate (a
//     frame dropped, a wandering rate), so the times are kept one by one and never derived from the fps.
//   - The take's clock: take time = sync_offset + sync_scale * frame_time (sync_scale ~ 1 absorbs a clock that runs a
//     little fast or slow: the drift). Sources recorded by Tlender (webcam, phone) come with the offset already set
//     from a common clock (sync_method MOCAP_SYNC_CLOCK); MC2 sets or refines it from the sound, the image or the motion.
//
// Files: the take is saved as a .tlmocap (binary, chunks that older programs skip, every unknown chunk kept as it was
// on a later save); the scene (.tlend) lists the takes it uses by their .tlmocap file (MocapTakeRefs below).
// Pure: no UI, no devices (mocap_cam.h records, mocap_link.h talks to the phones).
#ifndef TLENDER_MOCAP_TAKE_H
#define TLENDER_MOCAP_TAKE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define MOCAP_TAKE_EXT ".tlmocap"
#define MOCAP_TAKE_VERSION 1
#define MOCAP_MAX_SOURCES 16 // the plan aims at 1 to 8 cameras; room for a face camera per actor on top

// MocapSource.kind
enum { MOCAP_SRC_FILE = 0, MOCAP_SRC_WEBCAM = 1, MOCAP_SRC_PHONE = 2, MOCAP_SRC_KIND_COUNT };
// MocapSource.role: what the source is used for (the card's Body / Face / Both)
enum { MOCAP_ROLE_BODY = 0, MOCAP_ROLE_FACE = 1, MOCAP_ROLE_BOTH = 2, MOCAP_ROLE_COUNT };
// MocapSource.sync_method: who set sync_offset / sync_scale
enum {
    MOCAP_SYNC_NONE = 0,   // nobody yet (offset 0, scale 1)
    MOCAP_SYNC_CLOCK,      // the recorder's common clock (the PC's own for webcams, NTP-style for phones)
    MOCAP_SYNC_AUDIO,      // MC2: the sound tracks (GCC-PHAT)
    MOCAP_SYNC_IMAGE,      // MC2: a flash, a sudden change of brightness
    MOCAP_SYNC_MOTION,     // MC2: the motion of the 2D points between views
    MOCAP_SYNC_MANUAL,     // the user (dragged on the timeline, a clap marked)
    MOCAP_SYNC_METHOD_COUNT
};

// The contract of wave 1 (MC1 owns it; MC2, MC3 and MC4 program against these fields and their names).
typedef struct MocapSource {
    char path[1024]; int kind;            // MOCAP_SRC_FILE / _WEBCAM / _PHONE
    int role;                             // MOCAP_ROLE_BODY / _FACE / _BOTH
    int width, height; double fps_nominal;
    int frame_count; double* frame_time;  // segundos no relógio da fonte (fps variável)
    double sync_offset, sync_scale;       // tempo do take = offset + scale * tempo da fonte (MC2 preenche)
    float sync_confidence;
    /* calibração (onda 2): intrínsecos, distorção, pose por quadro */
    // MC1, after the contract's fields:
    int sync_method;      // MOCAP_SYNC_*
    char name[64];        // the card's name ("Webcam: C920", "Celular: SM-S918B", the file's name)
    char device[256];     // the camera it was recorded from (webcam id, phone's name); "" for files
    int rotation;         // degrees clockwise to show the frames upright (a phone held upright: 90); 0, 90, 180, 270
    bool has_audio;       // the file has a sound track (MC2's sync by sound)
    double clock_error;   // MOCAP_SYNC_CLOCK: the clock estimate's uncertainty (seconds, half the best round trip)
} MocapSource;

// MocapTrack.kind
enum {
    MOCAP_TRACK_2D = 0,   // points on a source's frames: x, y in pixels (top-left origin), confidence 0..1
    MOCAP_TRACK_3D,       // joints on the take's frames (take->fps from take time 0): x, y, z in meters (Z up), conf.
    MOCAP_TRACK_CURVES,   // values per frame (the 52 ARKit shapes...): of a source (source >= 0) or of the take (-1)
    MOCAP_TRACK_KIND_COUNT
};

// A result: one array of frame_count x point_count x channels floats.
typedef struct MocapTrack {
    char name[48];     // what it holds, by its layout ("body133", "face478", "arkit52", "body3d")
    int kind;          // MOCAP_TRACK_*
    int source;        // the source it was computed on (2D, curves of a source); -1: the take (3D)
    int frame_count;   // the source's frames (frame i = frame_time[i]) or the take's frames
    int point_count;   // points, joints or curves
    int channels;      // floats per point (2D: 3, 3D: 4, curves: 1)
    float* data;       // frame-major: data[(frame * point_count + point) * channels + c]
} MocapTrack;

// A chunk of the file this program does not know (written by a later one): kept and written back as it was.
typedef struct MocapChunk {
    char tag[4];
    uint32_t version;
    uint64_t size;
    uint8_t* data;
} MocapChunk;

typedef struct MocapTake {
    char name[64];
    char path[1024];      // the .tlmocap it was last saved to or read from ("" until saved)
    double created;       // when it was made (seconds since 1970, UTC)
    double fps;           // the take's frame rate for its own frames (3D tracks; default 30)
    double duration;      // seconds on the take clock covered by the sources (mocap_take_update_duration)
    double clock_origin;  // recorded takes: the take clock's 0 on the recording PC's clock (tl_time_seconds); else 0
    int source_count;
    MocapSource sources[MOCAP_MAX_SOURCES];
    int track_count, track_cap;
    MocapTrack* tracks;
    int extra_count;
    MocapChunk* extra;
} MocapTake;

const char* mocap_source_kind_id(int kind);  // "file", "webcam", "phone"
const char* mocap_source_kind_label(int kind); // msgid ("Arquivo de vídeo", "Webcam", "Celular")
const char* mocap_role_label(int role);       // msgid ("Corpo", "Rosto", "Os dois")
const char* mocap_sync_method_label(int m);   // msgid

// --- Sources ---------------------------------------------------------------------------------------------------
void mocap_source_init(MocapSource* s); // zero, scale 1, role BODY
void mocap_source_free(MocapSource* s); // its times (the struct stays usable, empty)
bool mocap_source_copy(MocapSource* dst, const MocapSource* src); // deep (dst must not hold times)
// Replaces the frame times (copied). Times must not go back (a frame is never before the one before it): false then.
bool mocap_source_set_times(MocapSource* s, const double* t, int count);
// A source from a video file: its size, frame rate and the real time of every frame (video_in.h: the file's own
// sample times, exact with a variable frame rate). kind FILE, name = the file's name. False with err (msgid-free text).
bool mocap_source_from_video(MocapSource* s, const char* path, char* err, size_t err_cap);
// Take time of a frame of the source (0-based; clamped)
double mocap_source_take_time(const MocapSource* s, int frame);
// The source's own clock at a take time (the inverse of the sync)
double mocap_source_local_time(const MocapSource* s, double take_time);
// The frame shown at a take time: the last one taken at or before it (-1 before the first, frame_count - 1 after the
// last). Binary search: exact with a variable frame rate.
int mocap_source_frame_at(const MocapSource* s, double take_time);
// The frame nearest to a take time (0..frame_count-1; -1 with no frames)
int mocap_source_frame_nearest(const MocapSource* s, double take_time);
// The source's measured mean rate (frames / span) and whether its frames are unevenly spaced (any gap more than 25%
// off the median): phones and dropped frames.
double mocap_source_measured_fps(const MocapSource* s);
bool mocap_source_variable_rate(const MocapSource* s);
// Take times the source covers
void mocap_source_take_span(const MocapSource* s, double* start, double* end);

// --- The take ---------------------------------------------------------------------------------------------------
void mocap_take_init(MocapTake* k);   // empty, fps 30, created now
void mocap_take_free(MocapTake* k);   // everything; k is left empty (init again to reuse)
bool mocap_take_copy(MocapTake* dst, const MocapTake* src); // deep; dst must be empty or freed
// Adds a copy of the source (its times copied): its index, -1 when full or out of memory.
int mocap_take_add_source(MocapTake* k, const MocapSource* s);
// Removes a source; tracks of it are removed, tracks of later sources renumbered.
void mocap_take_remove_source(MocapTake* k, int index);
// The take's duration from its sources (end of the latest one, from take time 0 or the earliest start)
void mocap_take_update_duration(MocapTake* k);
// A new track (data zeroed): its index, -1 without memory. Replaces a track of the same name and source.
int mocap_take_add_track(MocapTake* k, const char* name, int kind, int source, int frame_count, int point_count,
                         int channels);
int mocap_take_find_track(const MocapTake* k, const char* name, int source); // -1
void mocap_take_remove_track(MocapTake* k, int index);
float* mocap_track_at(MocapTrack* t, int frame, int point); // the point's channels (NULL out of range)

// --- The .tlmocap file ------------------------------------------------------------------------------------------
// Writes the take (atomically: a temporary file renamed over the old one). Source paths inside the file's folder are
// stored relative to it, so a take moved with its videos still opens. Sets k->path.
bool mocap_take_save(MocapTake* k, const char* path, char* err, size_t err_cap);
// Reads a take into k (k is freed first). False with err on a broken or foreign file; a newer file opens with the
// chunks this program knows (the others are kept for the next save).
bool mocap_take_load(MocapTake* k, const char* path, char* err, size_t err_cap);
// The take's folder for its recordings: "<file without .tlmocap>_fontes" (the webcam and phone videos go there)
void mocap_take_media_dir(const char* take_path, char* out, size_t cap);

// --- The scene's takes (the .tlend's block) ---------------------------------------------------------------------
#define MOCAP_TAKEREF_MAX 64
typedef struct MocapTakeRef {
    char name[64];
    char path[1024]; // the .tlmocap (absolute in memory; relative to the .tlend in the file when under its folder)
} MocapTakeRef;
typedef struct MocapTakeRefs {
    int count, active;
    MocapTakeRef items[MOCAP_TAKEREF_MAX];
} MocapTakeRefs;
// Adds (or finds) a take by its file: the index, -1 when full. *refs is allocated when NULL.
int mocap_refs_add(MocapTakeRefs** refs, const char* name, const char* path);
void mocap_refs_remove(MocapTakeRefs* refs, int index);
// The .tlend lines (fileio.c, v98): "mocaptakes <count> <active>" then "mocaptake <name>\t<path>" per take; nothing
// when there are none. tlend_path: the file being written (paths under its folder go relative).
void mocap_refs_write(FILE* f, const MocapTakeRefs* refs, const char* tlend_path);
// Parses the header line ("mocaptakes ..."): the count, -1 when malformed.
int mocap_refs_parse_header(const char* line, int* active);
// Parses one "mocaptake" line into refs (allocated when NULL). False when malformed.
bool mocap_refs_parse_line(MocapTakeRefs** refs, const char* line, const char* tlend_path);

// --- Paths ------------------------------------------------------------------------------------------------------
// path relative to base_dir when it is inside it ("fontes/cam1.avi"), else a copy. Slashes as given. (Paths in memory
// are absolute in the app; a relative one is taken as relative to the same folder base_dir is relative to.)
void mocap_path_relative(const char* path, const char* base_dir, char* out, size_t cap);
// A relative path joined to base_dir; absolute paths ("C:\...", "/...", "\\server") stay as they are.
void mocap_path_resolve(const char* path, const char* base_dir, char* out, size_t cap);
void mocap_path_dir(const char* path, char* out, size_t cap); // the folder of a file ("" for a bare name)

#endif

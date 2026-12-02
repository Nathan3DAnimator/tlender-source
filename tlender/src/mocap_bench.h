// The mocap test bench (plan item MC4 of notas-dev/mocap-por-video-plano.md): the ground truth every later step of
// the video mocap is measured against.
//
// mocap_synth.c renders test takes with Tlender's own renderer: a mannequin with a known motion (it walks on a curve,
// swings the arms, turns the head, waves), whose head is a face with the 52 ARKit shape keys animated, and a second
// character, a bust whose face has real bones (jaw, lips, corners, lids, brows, cheeks, eyes) plus a few shape keys (a
// mixed rig); up to 4 fixed cameras, a drone that flies around the mannequin and a close camera on each face, each
// with its own frame rate, start time and
// clock drift; a sound track per source (claps, a voice that follows jawOpen, the drone's propellers) delayed by the
// same known start time. It writes each source as a movie (with its sound) plus a WAV, and the truth: the joints in 3D
// (meters, world, Z up), the feet's contacts, the 52 face values, every source's timing and its camera per frame with
// the joints projected into its pixels, and the face bones' poses per frame.
//
// mocap_metrics.c compares a result (same text format as the truth: joints in 3D on any time grid, face values,
// estimated source timing) with the truth: MPJPE (world and root aligned), PA-MPJPE (per frame Procrustes with
// scale), jerk, foot sliding during the true contacts, face shape error, the time lag of the result and the error of
// the sync offsets.
//
// The truth files are plain text ("tlmocap_verdade 1"); MC1's .tlmocap will hold the take (sources, timing,
// calibration, results), notas-dev/onda-mocap-1/mc4.md says how they map. Times: take seconds = offset + scale *
// source seconds (the onda 1 contract's sync_offset / sync_scale); source frame k is at k / fps_nominal seconds.
#ifndef TLENDER_MOCAP_BENCH_H
#define TLENDER_MOCAP_BENCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MB_FACE_COUNT 52    // ARKit blend shapes, in face_arkit_name order
#define MB_MAX_JOINTS 32
#define MB_MAX_SOURCES 8
#define MB_NAME_LEN 48
#define MB_PATH_LEN 512
#define MB_MAX_FACE_BONES 24
#define MB_FBONE_FLOATS 7   // per face bone and frame: position x y z (m, world), rotation w x y z (the bone's pose, world)

// The bench's joints: each one the head of the humanoid bone of the same name (Unity's HumanBodyBones names, as
// livecap.h), plus the ends of the head, hands and toes.
typedef enum MbJoint {
    MBJ_HIPS = 0, MBJ_SPINE, MBJ_CHEST, MBJ_UPPER_CHEST, MBJ_NECK, MBJ_HEAD, MBJ_HEAD_TOP,
    MBJ_L_SHOULDER, MBJ_L_UPPER_ARM, MBJ_L_LOWER_ARM, MBJ_L_HAND, MBJ_L_HAND_TIP,
    MBJ_R_SHOULDER, MBJ_R_UPPER_ARM, MBJ_R_LOWER_ARM, MBJ_R_HAND, MBJ_R_HAND_TIP,
    MBJ_L_UPPER_LEG, MBJ_L_LOWER_LEG, MBJ_L_FOOT, MBJ_L_TOES, MBJ_L_TOE_TIP,
    MBJ_R_UPPER_LEG, MBJ_R_LOWER_LEG, MBJ_R_FOOT, MBJ_R_TOES, MBJ_R_TOE_TIP,
    MBJ_COUNT
} MbJoint;
const char* mb_joint_name(int j);   // "Hips", "LeftUpperArm" (the shoulder joint), "LeftHandTip"...
int mb_joint_parent(int j);         // -1 for the hips
int mb_joint_find(const char* name); // -1

// MB_SRC_FACE: the close on the mannequin's face (52 shape keys); MB_SRC_FACE_BONES: the close on the second character,
// a bust whose face is a mixed rig: real face bones (skinned) plus a few shape keys.
typedef enum MbSourceKind { MB_SRC_FIXED = 0, MB_SRC_DRONE, MB_SRC_FACE, MB_SRC_FACE_BONES } MbSourceKind;
typedef enum MbSourceRole { MB_ROLE_BODY = 0, MB_ROLE_FACE, MB_ROLE_BOTH } MbSourceRole; // as MOCAP_ROLE_*

// One camera of a take: its timing (the contract's MocapSource fields) and, per frame, the camera and the joints in
// its pixels (cam/uv NULL when only the summary was read).
typedef struct MbSource {
    char name[MB_NAME_LEN];
    char video[MB_PATH_LEN], wav[MB_PATH_LEN]; // file names next to the truth ("" when not written)
    int kind, role;
    int width, height;
    double fps_nominal;
    int frame_count;
    double sync_offset, sync_scale; // take seconds = offset + scale * source seconds
    float lens_mm;
    // per frame (frame_count): pos(3) fwd(3) right(3) up(3) half_w half_h = MB_CAM_FLOATS; the projection: a world
    // point P at d = P - pos maps to sx = dot(d, right) / dot(d, fwd) / half_w, sy = the same with up and half_h, and
    // to pixel (u, v) = ((sx + 1) / 2 * width, (1 - sy) / 2 * height) (pixel centers at i + 0.5, row 0 on top)
    float* cam;
    float* uv; // per frame, per joint: u v (pixels); -1 -1 behind the camera
} MbSource;
#define MB_CAM_FLOATS 14
#define MB_FLASH_SECONDS 0.06
#define MB_AUDIO_RATE 48000

// A take: the truth, or a result to measure (same format; what a result does not have stays empty).
typedef struct MbTake {
    char scene[MB_NAME_LEN];
    double duration;      // seconds of the take
    float ground_z;       // the floor (m)
    // the joints in 3D: frames on any time grid (t ascending), joint_count of them (names matched by mb_joint_find)
    int joint_count;
    int joint_id[MB_MAX_JOINTS]; // MbJoint of each column (-1 unknown name)
    int frames;
    double* t;            // frames
    float* joints;        // frames * joint_count * 3
    uint8_t* contact;     // frames * 2: left and right foot on the floor (truth only; NULL in a result)
    // the face (MB_FACE_COUNT values 0..1 per frame)
    int face_frames;
    double* face_t;
    float* face;          // face_frames * MB_FACE_COUNT
    // the face bones of the second character (MB_SRC_FACE_BONES): per frame each bone's pose in the world (its head
    // and its rotation, the rest orientation included: the armature space of a Blender pose bone's matrix). The first
    // bone is the head (the root); the metrics compare the others relative to it.
    int fbone_count;
    char fbone_name[MB_MAX_FACE_BONES][MB_NAME_LEN];
    int fbone_frames;
    double* fbone_t;
    float* fbone;         // fbone_frames * fbone_count * MB_FBONE_FLOATS
    // the known events (take seconds): claps in the sound, flashes of the light in the images (MB_FLASH_SECONDS long)
    int clap_count, flash_count;
    double clap[16], flash[16];
    int source_count;
    MbSource src[MB_MAX_SOURCES];
} MbTake;

void mb_take_free(MbTake* k);
// Writes the take as text ("verdade.txt" or a result) and each source's per frame camera into <dir>/<source>.txt
// (when cam is set). false with the reason.
bool mb_take_write(const MbTake* k, const char* dir, const char* file, char* err, size_t err_cap);
// Reads one back (with_cameras: also each source's per frame file). false with the reason.
bool mb_take_read(MbTake* k, const char* dir, const char* file, bool with_cameras, char* err, size_t err_cap);
// The joints of take k at time t (linear between frames, clamped at the ends): out[MBJ_COUNT * 3], has[MBJ_COUNT].
void mb_take_joints_at(const MbTake* k, double t, float* out, bool* has);
void mb_take_face_at(const MbTake* k, double t, float* out);
// Projects a world point through frame f of source s: pixel (u, v); false behind the camera.
bool mb_source_project(const MbSource* s, int f, const float p[3], float* u, float* v);

struct Scene;
struct RenderCamera;

// --- Generation (mocap_synth.c) -----------------------------------------------------------------------------------
typedef enum MbLook { MB_LOOK_STUDIO = 0, MB_LOOK_OUTDOOR, MB_LOOK_INDOOR, MB_LOOK_COUNT } MbLook;
// Who acts (MC5): the mannequin of ellipsoids on the source skeleton itself, or a human character (a body surface
// skinned to its own rig with Mixamo's names and a character definition, clothes, ears and hair; the motion put on it
// by the retarget of AM11 from the source skeleton, same proportions, so the truth's joints are its joints).
typedef enum MbCharacter { MB_CHAR_MANNEQUIN = 0, MB_CHAR_HUMAN } MbCharacter;

typedef struct MbSynthSettings {
    char scene[MB_NAME_LEN]; // folder and name ("estudio")
    int look;                // MbLook: light, sky, floor, clothes, scattered props
    double duration;         // take seconds
    double truth_rate;       // the truth's grid (Hz)
    int fixed_cameras;       // 0..4
    bool drone, face_cam;
    bool face_bones_cam;     // the second character (a bust with face bones and a few shape keys) and its close camera
    int width, height;       // body cameras
    int face_size;           // the face camera's square image
    int samples, bounces;    // path tracer
    bool write_video;        // movies (mp4 by Media Foundation, else AVI MJPEG); false: only WAV, truth, a PNG per source
    uint32_t seed;           // the face's curves and the props
    int character;           // MbCharacter (the mannequin by default)
    bool hair;               // the human's hair strands (on the hair cap; MB_CHAR_HUMAN only)
    // The renderer (NULL: the CPU path tracer): one image of the scene through the camera, 8-bit RGBA, top row first.
    // The tests hand the GPU path tracer here for the full bank.
    bool (*render)(void* user, const struct Scene* s, const struct RenderCamera* cam, uint8_t* rgba, char* err, size_t err_cap);
    void* render_user;
} MbSynthSettings;

// The settings of the two banks: 0 = small (seconds, a quick check), 1 = full (longer, 3 looks are 3 scenes).
void mb_synth_defaults(MbSynthSettings* o, int bank, int look);

typedef struct MbSynthReport {
    int frames_rendered;
    double seconds_total, seconds_render, seconds_encode;
    int sources;
    bool video_ok;          // every movie written
    char video_kind[16];    // "mp4", "avi", "-"
    float max_foot_slide_m; // the truth's own feet while in contact (should be ~0)
    float pose_check_m;     // the posed armature against the bench's own kinematics (largest gap)
    float fbone_check_m;    // the face bones' posed heads against the truth (largest gap)
    // the middle frame of each body source: the shirt's color at the projected chest (the face: the skin at the
    // projected center of the head), a check of the truth's projection against the render
    int proj_checks, proj_hits;
    // the human (MB_CHAR_HUMAN): its character definition and the body surface
    int char_roles, char_main, char_main_total; // roles mapped by the analysis, main roles mapped / in all
    int body_verts, body_faces;
} MbSynthReport;

// Generates one take into <out_dir>/<scene>/ (folders made). The truth is also returned in *truth (NULL: not kept).
// progress (NULL: none) gets the frames done and the total. false with the reason.
bool mb_synth_generate(const MbSynthSettings* o, const char* out_dir, MbTake* truth, MbSynthReport* rep,
                       void (*progress)(void* user, int done, int total), void* user, char* err, size_t err_cap);

// The known motion itself (no scene): the joints at take time t, the face values, the sound of the world.
void mb_motion_joints(double t, float* out); // MBJ_COUNT * 3, world
void mb_motion_face(double t, uint32_t seed, float* out); // MB_FACE_COUNT

// --- Metrics (mocap_metrics.c) ------------------------------------------------------------------------------------
typedef struct MbMetrics {
    int frames, joints;           // compared (the truth's frames inside the result's time span, joints in both)
    double mpjpe_world_mm;        // mean joint distance, world space
    double mpjpe_mm;              // root aligned (hips subtracted from both: Human3.6M's protocol 1)
    double pa_mpjpe_mm;           // after the best similarity per frame (rotation, translation, scale: protocol 2)
    double pck_100mm;             // fraction of joints within 10 cm (world)
    double jerk_result, jerk_truth; // mean |third derivative| (m/s^3) on the truth's grid
    double accel_err;             // mean |acceleration difference| (m/s^2)
    double foot_slide_cm;         // mean horizontal travel of a foot per true contact (cm)
    double foot_slide_truth_cm;   // the same on the truth (the floor of this measure)
    int contacts;                 // contact spans counted
    double face_mae, face_rmse, face_max; // the 52 values (0..1)
    int face_frames;
    // the face bones (by name), each relative to the head bone: rotation (degrees) and position (mm); the head itself in
    // the world
    int fbones, fbone_frames;
    double fbone_rot_deg, fbone_rot_max_deg, fbone_pos_mm, fbone_pos_max_mm;
    double fhead_rot_deg, fhead_pos_mm;
    double lag_ms;                // the result's motion behind the truth (+ late), by cross correlation
    double lag_confidence;        // 0..1 (the correlation peak)
    int sync_sources;
    char sync_name[MB_MAX_SOURCES][MB_NAME_LEN];
    double sync_err_ms[MB_MAX_SOURCES], sync_err_frames[MB_MAX_SOURCES], sync_scale_err_ppm[MB_MAX_SOURCES];
    double sync_err_max_ms;
} MbMetrics;

// The pose of face bone b at time t (linear position, slerp rotation): out[MB_FBONE_FLOATS]; false without it.
bool mb_take_fbone_at(const MbTake* k, int b, double t, float* out);
// Compares result with truth (either may lack the face or the joints; those metrics stay -1).
void mb_metrics_compute(const MbTake* truth, const MbTake* result, MbMetrics* out);
// The table (pt-BR): one line per metric, with its unit.
void mb_metrics_print(const MbMetrics* m, const char* title);

// The pieces, for tests and for other measures: arrays of frames * joints * 3 floats on the same grid.
double mb_mpjpe(const float* a, const float* b, int frames, int joints, int root); // root -1: world
double mb_pa_mpjpe(const float* a, const float* b, int frames, int joints);
double mb_jerk(const float* x, int frames, int joints, double rate);
// Best similarity (Umeyama) mapping a onto b: b ~ s * R * a + t. R row major 3x3.
void mb_procrustes(const float* a, const float* b, int n, float R[9], float* s, float t[3]);
// Lag (seconds) of a behind b, both sampled at rate: argmax (parabola through the peak) of the correlation of the
// root relative positions (the first joint is the root) within +-max_lag.
double mb_lag(const float* a, const float* b, int frames, int joints, double rate, double max_lag, double* confidence);

#endif

// The face of the video mocap (plan item MC7 of notas-dev/mocap-por-video-plano.md): from the face network's points
// (mocap_nn.h: 478 points + 52 shapes, on any source: a webcam, or the face cut out of a body video and enlarged) to the
// head, the 52 ARKit values, the eyes and lids, and the character's own face: its shape keys (morph targets), its real
// face bones (jaw, lips, corners, lids, brows, cheeks, eyes...) or both, and rigs whose face is moved by controls (a
// faceboard, drivers).
//
//  - mocap_face.c: the tracker. The head's pose from the stable points (perspective, the actor's own neutral shape),
//    every point in the head's space, the eyes' gaze and the lids' opening from the points (steadier and more exact than
//    the network's eye shapes), the actor's calibration (neutral face, range of motion), temporal filters (One Euro),
//    finding a face in any frame (the detector, zoomed tiles for a small face, the body's points) and the results put on
//    the take's clock by MC2's sync.
//  - mocap_face_solve.c: the character. Each point bound to the character's surface (rays of a front render through the
//    network, or given points); the actor's motion moved onto the character (relative to each one's neutral); a bounded
//    least squares (Levenberg-Marquardt) over the character's own parameters: shape keys (any, not only the 52), the
//    face bones' local channels (skinned on the deformed mesh, with each bone's locks and limits) and, for a rig with
//    controls, the controls themselves (through the rig's drivers and constraints).
//  - mocap_synth_face.c: the bench's realistic head (a sculpted head, eyeballs, lids, a mouth that opens, hair) in four
//    rigs: the 52 ARKit shape keys + 2 of its own, real face bones, both (mixed) and the mixed rig moved by a faceboard;
//    a known motion (neutral, range of motion, a performance) rendered with the truth.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "math3d.h"
#include "mocap_bench.h"
#include "mocap_nn.h"

#define MF_LM MOCAP_FACE_POINTS // 478
#define MF_ARKIT 52             // ARKit's shapes, in face_arkit_name order
#define MF_MAX_KEYS 96
#define MF_MAX_BONES 48
#define MF_MAX_CTRL 48
#define MF_MAX_MESHES 8

// MediaPipe's face mesh points the tracker reads (the subject's right eye is the one at 33/133).
enum {
    MF_P_EYE_R_OUT = 33, MF_P_EYE_R_IN = 133, MF_P_EYE_L_OUT = 263, MF_P_EYE_L_IN = 362,
    MF_P_LID_R_UP = 159, MF_P_LID_R_DN = 145, MF_P_LID_L_UP = 386, MF_P_LID_L_DN = 374,
    MF_P_IRIS_A = 468, MF_P_IRIS_B = 473, // the two iris centers (which eye: the nearer one)
    MF_P_NOSE_TIP = 1, MF_P_CHIN = 152, MF_P_FOREHEAD = 10, MF_P_MOUTH_R = 61, MF_P_MOUTH_L = 291,
    MF_P_LIP_UP_IN = 13, MF_P_LIP_DN_IN = 14,
};

// --- The actor (calibration) -----------------------------------------------------------------------------------------
// The head's space ("canonical"): metres, X the actor's left, Y back (the face looks to -Y), Z up, the origin between
// the outer eye corners; the same axes as a Tlender face. Made once per actor from a few seconds of neutral face; the
// range of motion (ROM) from a few seconds of every expression.
typedef struct MfActor {
    bool has_neutral, has_rom;
    int neutral_frames, rom_frames;
    float eye_span_m;              // the outer eye corners' distance (default 0.090 m: the scale of the head)
    float neutral[MF_LM][3];       // the neutral face in the head's space
    float shapes0[MF_ARKIT];       // the network's values on the neutral face (ARKit order)
    float rom_max[MF_ARKIT];       // the largest value (neutral subtracted) seen in the ROM; 0: not seen
    // eyes (0 the actor's right, 1 the left): the eyeball's center and radius (head space), the neutral lid opening
    // (lids' distance / eye width), the ROM's gaze extents (radians: in, out, up, down) and lid extents
    float eye_center[2][3], eye_radius;
    float aperture0[2], aperture_min[2], aperture_max[2];
    float gaze_rom[2][4];
} MfActor;

void mf_actor_init(MfActor* a);
bool mf_actor_save(const MfActor* a, const char* path, char* err, size_t cap);
bool mf_actor_load(MfActor* a, const char* path, char* err, size_t cap);

// --- The tracker ---------------------------------------------------------------------------------------------------
typedef struct MfTrackOptions {
    float focal_px;            // the camera's focal length in pixels (0: from hfov_deg and the frame's width)
    float hfov_deg;            // horizontal field of view when focal_px is 0 (a webcam: about 60)
    bool geometric_eyes;       // gaze and lids from the points (true), else the network's eye shapes
    bool independent_eyes;     // each eye its own gaze (false: both the same, the less foreshortened eye weighing more)
    bool smooth;               // One Euro filters on the head, the shapes and the eyes
    float min_cutoff, beta;    // the head and the shapes (Hz, s/unit)
    bool shape_profiles;       // the shapes with RGBMocap's cutoffs per channel (mf_shape_cutoff) instead of min_cutoff / beta
    float eye_min_cutoff, eye_beta; // the eyes: steady when fixating, quick on a saccade
} MfTrackOptions;
void mf_track_defaults(MfTrackOptions* o);

typedef struct MfFrame {
    bool ok;
    double t;                  // seconds (the source's clock, or the take's after mf_frames_to_take)
    float R[9], T[3];          // the head in the camera (OpenCV axes: x right, y down, z forward): p = R h + T (m)
    float lm[MF_LM][3];        // every point in the head's space (m)
    float raw[MF_ARKIT];       // the network's shapes (ARKit order)
    float arkit[MF_ARKIT];     // calibrated (neutral and ROM), eyes from the points when geometric
    float gaze[2][2];          // yaw (+ to the actor's left), pitch (+ up), radians, from the neutral gaze
    float aperture[2];         // the lids' opening / the neutral's (1 open as neutral, 0 closed)
    float fit_px;              // the head's fit: RMS of the stable points (pixels)
    float conf;                // the network's presence
} MfFrame;

typedef struct MfTracker MfTracker;
// actor: the calibration (copied; NULL: the first frames make a provisional neutral). NULL without memory.
MfTracker* mf_tracker_new(const MfTrackOptions* o, const MfActor* actor);
void mf_tracker_free(MfTracker* t);
void mf_tracker_reset(MfTracker* t);   // the filters and the previous pose forgotten (a cut, a new take)
const MfActor* mf_tracker_actor(const MfTracker* t);
// One frame of the face network's result (pixels of a w x h frame) at time t. False when no face.
bool mf_track(MfTracker* t, const MocapFace2D* in, int img_w, int img_h, double t_seconds, MfFrame* out);
// The One Euro cutoffs RGBMocap gives an ARKit shape (Hz, s/unit): the eyes quick (9, 3.2), the jaw and the mouth (not
// the smiles, frowns and dimples) 4.5 / 1.8, the rest 2.4 / 0.9.
void mf_shape_cutoff(int arkit_index, float* min_cutoff, float* beta);
// The shapes of a whole take smoothed afterwards (arkit: frames * MF_ARKIT in place, ok[frames]: the tracked frames, the
// others left alone and skipped): MF_SMOOTH_WINDOW a centered mean of about 50 ms (no lag), MF_SMOOTH_EURO the One Euro
// per channel (mf_shape_cutoff; causal, as RGBMocap's export), MF_SMOOTH_EURO_ZERO the same run forward and backward,
// averaged (no lag).
enum { MF_SMOOTH_NONE = 0, MF_SMOOTH_WINDOW, MF_SMOOTH_EURO, MF_SMOOTH_EURO_ZERO };
void mf_smooth_shapes(float* arkit, const uint8_t* ok, int frames, float rate, int mode);

// Calibration from frames of the network's results: the neutral face (n frames: the mean shape after each one's head
// is taken out, the network's neutral values, the eyes), then the range of motion (frames tracked with the neutral).
bool mf_actor_neutral(MfActor* a, const MocapFace2D* frames, int n, int img_w, int img_h, const MfTrackOptions* o,
                      char* err, size_t cap);
void mf_actor_rom(MfActor* a, const MfFrame* frames, int n);

// --- Finding the face in any frame ----------------------------------------------------------------------------------
// The region of the face in a frame: tracked from the last points (prev, NULL: none), else the face detector on the
// whole frame, else on zoomed tiles (a small face in a body video: the tile enlarged so the detector sees it), else
// from the body's face points (body, NULL: none). False when nothing was found. how (NULL ok): "pontos", "detector",
// "zoom", "corpo".
bool mf_find_face(MocapNn* nn, const MocapImage* img, const MocapFace2D* prev, const MocapBody2D* body, MocapFaceRoi* out,
                  const char** how, char* err, size_t cap);

// The stable points (indices into the 478) the head's pose is fitted to; returns how many.
int mf_stable_points(const int** out);
// The best similarity b ~ s R a + t (Horn), weights w (NULL: 1); R row major; with_scale false: s = 1.
void mf_similarity_pub(const float (*a)[3], const float (*b)[3], const float* w, int n, bool with_scale, float R[9], float* s, float t[3]);

// --- The take's clock (MC2) -----------------------------------------------------------------------------------------
// The frames of one source onto the take's clock: t_take = offset + scale * t_source (the source's MC2 sync), then
// resampled at the take's rate from take time 0 (gaps longer than max_gap seconds left out: ok = false). Returns the
// frames written (at most cap).
int mf_frames_to_take(const MfFrame* in, int n, double sync_offset, double sync_scale, double take_fps, double duration,
                      double max_gap, MfFrame* out, int cap);

// --- The character --------------------------------------------------------------------------------------------------
typedef enum MfFaceKind { MF_FACE_SHAPES = 1, MF_FACE_BONES = 2, MF_FACE_MIXED = 3 } MfFaceKind; // bits
typedef struct MfChar MfChar;
struct Scene;
struct RenderCamera;

// The character's face: the armature (arm_obj, -1 for a mesh-only character) with its head bone (by name; "": the
// bone named like a head), the meshes (deformed by the armature and/or with shape keys). Reads the face bones (bones
// that deform the meshes under the head), each one's free channels and limits (locks; Limit Rotation / Location;
// defaults), the shape keys (every one but the basis, by name across the meshes) and the controls (with_controls: the
// faceboard of the rig, face_rig.h, else none). NULL with err.
MfChar* mf_char_new(struct Scene* s, int arm_obj, const int* mesh_objs, int mesh_count, const char* head_bone,
                    bool with_controls, char* err, size_t cap);
void mf_char_free(MfChar* c);
int mf_char_kind(const MfChar* c);      // MfFaceKind bits
int mf_char_key_count(const MfChar* c);
const char* mf_char_key_name(const MfChar* c, int k);
int mf_char_bone_count(const MfChar* c);  // the face bones (the head excluded)
const char* mf_char_head_name(const MfChar* c);
const char* mf_char_bone_name(const MfChar* c, int b);
int mf_char_ctrl_count(const MfChar* c);
const char* mf_char_ctrl_name(const MfChar* c, int i);
void mf_char_summary(const MfChar* c, char* out, size_t cap); // "52 shape keys, 18 face bones (63 channels)..."

// Binds each point of the actor's neutral to the character: rays through a render of the character at rest (cam, the
// network's points on it: lm px) hitting its meshes; points that miss are left out. Returns how many are bound.
int mf_char_bind_rays(MfChar* c, const struct RenderCamera* cam, const float (*lm)[3], const bool* use);
// Binds point i to the nearest surface point of p[i] (armature space at rest; use NULL: all). Returns how many.
int mf_char_bind_points(MfChar* c, const vec3* p, const bool* use);
// The bound points at rest (armature space); false for one that is not bound.
bool mf_char_bound(const MfChar* c, int i, vec3* p);
// The actor's neutral against the character's (bound points): the similarity actor -> character (scale = the
// character's size over the actor's). Call after binding (and after a new calibration).
bool mf_char_fit_actor(MfChar* c, const MfActor* a);

typedef struct MfSolveOptions {
    int iterations;            // Levenberg-Marquardt steps per frame (warm started from the last frame)
    float w_depth;             // weight of the points' depth (the network's z is the least certain)
    float w_prior;             // keys named as ARKit's pulled toward the tracker's values (default 0.5; 0: the points only)
    float w_reg;               // every parameter toward rest (keeps the answer unique)
    float w_temporal;          // toward the last frame's answer
    bool eyes_from_gaze;       // eye bones turned by the tracked gaze directly (else fitted to the iris points)
    bool controls;             // solve the controls (a rig with a faceboard) instead of the bones and keys
} MfSolveOptions;
void mf_solve_defaults(MfSolveOptions* o);

typedef struct MfPose {
    float key[MF_MAX_KEYS];         // the character's keys (mf_char_key_name)
    float loc[MF_MAX_BONES][3];     // each face bone's location channel (bone space)
    float rot[MF_MAX_BONES][3];     // its rotation channel as a rotation vector (bone space, radians)
    float ctrl[MF_MAX_CTRL];        // the controls (knob x / y, sliders)
    float head[16];                 // the head bone's pose (world; column major mat4)
    float rms_mm;                   // the points' fit after the solve (mm on the character)
    int iterations;
} MfPose;

// Solves one tracked frame onto the character (cam_to_world: the camera's matrix, column major, OpenCV axes -> world;
// NULL: the camera at the origin). pose holds the last frame's answer (warm start) and gets the new one.
bool mf_solve(MfChar* c, const MfFrame* f, const float cam_to_world[16], const MfSolveOptions* o, MfPose* pose);
void mf_pose_rest(const MfChar* c, MfPose* pose);
// Writes the answer into the scene: key values, bone channels (and the head bone's pose), controls.
void mf_char_apply(struct Scene* s, MfChar* c, const MfPose* pose);
// The face bones' poses (world: head bone first, then mf_char_bone_name order) as the bench's records (position +
// rotation, MB_FBONE_FLOATS each). Returns how many bones.
int mf_char_bone_records(const MfChar* c, const MfPose* pose, float* out);
// The character's pose as the scene has it now: key values, the face bones' channels (after constraints and drivers),
// the head bone's world pose. Controls are left at 0.
void mf_char_pose_from_scene(const MfChar* c, MfPose* pose);
// The bound points on the scene's meshes as they are now (world: the scene's own deformation, keys and armature).
void mf_char_scene_points(const MfChar* c, vec3* out);
// The bound points of the character posed by `pose` (armature space, the head at rest); for checks against the scene.
void mf_char_eval_points(const MfChar* c, const MfPose* pose, vec3* out);

// --- The bench's head (mocap_synth_face.c) ----------------------------------------------------------------------------
typedef enum MfRigKind { MF_RIG_SHAPES = 0, MF_RIG_BONES, MF_RIG_MIXED, MF_RIG_CONTROLS, MF_RIG_COUNT } MfRigKind;
const char* mf_rig_name(int rig); // "formas", "ossos", "misto", "controles"

#define MF_EXTRA_KEYS 2 // the shapes-rig's own keys beyond ARKit's: "Narinas_abertas", "Bochecha_sugada"
const char* mf_extra_key_name(int i);

// The known motion: segments of neutral, range of motion (each expression in turn) and a performance.
typedef struct MfMotion {
    double neutral_s, rom_s, perf_s;
    uint32_t seed;
} MfMotion;
double mf_motion_duration(const MfMotion* m);
// The values at time t: the 52 ARKit, the extra keys, the head's turn (yaw, pitch, roll, radians) and shift (m).
void mf_motion_at(const MfMotion* m, double t, float* arkit, float* extra, float head_rot[3], float head_pos[3]);
int mf_motion_segment(const MfMotion* m, double t); // 0 neutral, 1 ROM, 2 performance

typedef struct MfHead {
    struct Scene* s;
    int rig, arm, mesh[3];   // the head and the two eyeballs
    int mesh_count;
    int bone[MF_MAX_BONES];  // the face bones (bench order; mf_head_bone_name), -1 when the rig has none
    int bone_count;
    int ctrl_bone[MF_MAX_CTRL];
    int ctrl_count;
    int cam, sun;
    vec3 center;             // the head's center at rest
    float eye_span;          // the outer eye corners' distance at rest (m)
} MfHead;
const char* mf_head_bone_name(int b); // "Cabeca", "Mandibula"...

// Builds the head of a rig in an empty scene (with a camera, lights, sky). False with err.
bool mf_head_build(struct Scene* s, int rig, MfHead* h, char* err, size_t cap);
// Back to rest: no keys, bones and controls at rest, the head still. Evaluates the scene.
void mf_head_rest(MfHead* h);
// Poses it at motion time t (keys, bones, controls; the head turns). truth_bones (NULL ok): the face bones' records
// (world, head first); truth_ctrl (NULL ok): the controls' values. Evaluates the scene.
void mf_head_pose(MfHead* h, const MfMotion* m, double t, float* truth_bones, float* truth_ctrl);
// The rest pose's front render camera (for binding) and the close camera at time t (the camera follows the head a
// little, like a webcam on a desk; wide: a body camera far away, the face small).
void mf_head_camera(MfHead* h, double t, bool wide, int w, int h_px, struct RenderCamera* out);

// The head's points as the face network names them (world, at rest): what the tests use without the networks. Returns
// how many (use[i] marks them).
int mf_head_landmarks(const MfHead* h, vec3* out, bool* use);

typedef struct MfSynthSettings {
    int rig;
    MfMotion motion;
    double fps;
    int size;                 // the close camera's square frame
    bool wide; int wide_w, wide_h; // the face small in a body camera's frame instead
    int samples, bounces;
    double sync_offset, sync_scale; // the source's clock on the take's (MC2's answer)
    bool (*render)(void* user, const struct Scene* s, const struct RenderCamera* cam, uint8_t* rgba, char* err, size_t cap);
    void* render_user;
} MfSynthSettings;
void mf_synth_defaults(MfSynthSettings* o, int rig, bool small);

// The truth of one rendered face take, on the source's frames (frame k at k / fps source seconds; take time = offset +
// scale * that).
typedef struct MfTruth {
    int rig, frames;
    double fps, sync_offset, sync_scale;
    int width, height;
    float* arkit;          // frames * 52
    float* extra;          // frames * MF_EXTRA_KEYS
    int bone_count;        // records (head first) per frame, MB_FBONE_FLOATS each
    char bone_name[MF_MAX_BONES][MB_NAME_LEN];
    float* bones;          // frames * bone_count * MB_FBONE_FLOATS
    int ctrl_count;
    char ctrl_name[MF_MAX_CTRL][MB_NAME_LEN];
    float* ctrl;           // frames * ctrl_count
    int key_count;         // the head mesh's keys (their values as the scene evaluated them: drivers included)
    char key_name[MF_MAX_KEYS][64];
    float* keys;           // frames * key_count
    float* cam;            // frames * MB_CAM_FLOATS (the render camera, as mocap_bench.h)
    float eye_span;
    uint8_t* rgba;         // frames * width * height * 4 (when kept)
    float lm_rest[MF_LM][3]; // unused by the generator (the tests fill it)
} MfTruth;
void mf_truth_free(MfTruth* t);
// A scene for the bench's head (allocated here: the tests' translation unit must not size Scene itself).
struct Scene* mf_scene_new(void);
void mf_scene_free(struct Scene* s);
size_t mf_scene_size(void);
// The CPU path tracer (the default renderer): one 8-bit RGBA image, top row first.
bool mf_render_cpu(const struct Scene* s, const struct RenderCamera* cam, uint8_t* rgba, char* err, size_t cap);
// Renders a take of the head (the frames kept in truth->rgba; a movie too when path is set). progress may be NULL.
bool mf_synth_generate(const MfSynthSettings* o, MfTruth* truth, const char* video_path,
                       void (*progress)(void* user, int done, int total), void* user, char* err, size_t cap);

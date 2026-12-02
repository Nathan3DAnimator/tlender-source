// "Ajustar à imagem" for the mocap engine's result (plan RG4, PC; notas-dev/mocap-motor-embutido.md): RGB MoCap's models
// pose the body well (PA ~51 mm on the webcam take) but its place and its turn in the world drift (no one still camera
// fits the whole take). The body is put back on the picture's 2D, as the old flow did on its MwMotion
// (flowhmr_fit_to_picture, mocap_mono.c: 162/143 -> 94/99 mm), now on the "Humanoid52" armature of the result
// (mocap_engine_scene.h):
//   1. the 2D of the same frames, only where the picture really shows the point (mocap_presence_points and strictly down
//      each chain): from RGB MoCap itself (ExMR's Sapiens2 points, exmr_keypoints.pt, exported by
//      _tlender/tlender_view.py) or from Tlender's RTMW-x (mocap_nn.h) on the project's input.mp4 in the tracked box;
//   2. the still camera that maps the result's world onto the picture: a robust perspective-n-point over the take
//      (a ring of viewpoints, three rounds dropping the pairs that disagree); the lens: RGB MoCap's K is only a guess (the
//      diagonal), so 60 degrees across unless the user gives the field of view (mef_project_lens);
//   3. per frame the camera that puts that frame's body on its 2D, read as a rigid move of the body in the world, the
//      moves smoothed over 0.6 s; only shoulders, elbows, wrists, hips and the nose on the head (knees and ankles a webcam
//      makes up spoiled it: 150 -> 91 mm without them).
// The moves change only the bones' world matrices as one body (the root's place and the body's turn): the pose stays
// the model's. Saved as <project>/<kind>_tlender_fit.json next to the result and applied when it goes into the scene.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mocap_engine_scene.h"

// The fit's points: the first MEF_MOVE_POINTS move the body per frame; the knees and ankles only help the still camera
enum {
    MEF_L_SHOULDER, MEF_R_SHOULDER, MEF_L_ELBOW, MEF_R_ELBOW, MEF_L_WRIST, MEF_R_WRIST, MEF_L_HIP, MEF_R_HIP, MEF_NOSE,
    MEF_MOVE_POINTS,
    MEF_L_KNEE = MEF_MOVE_POINTS, MEF_R_KNEE, MEF_L_ANKLE, MEF_R_ANKLE,
    MEF_POINTS
};

// A pinhole camera: the result's world (RGB MoCap's: Y up, metres) -> the camera's axes (OpenCV's: x right, y down,
// z forward); pixels u = fx x / z + cx.
typedef struct MefCamera {
    float fx, fy, cx, cy;
    int width, height;
    float R[9]; // world -> camera, row major
    float t[3];
} MefCamera;

// Where the 2D comes from
typedef enum MefSource {
    MEF_2D_AUTO = 0, // RGB MoCap's own when the model saved them (ExMR), else RTMW-x
    MEF_2D_ENGINE,   // RGB MoCap's (ExMR's Sapiens2)
    MEF_2D_RTMW,     // Tlender's RTMW-x on the project's video
} MefSource;

typedef struct MefFit {
    int frames;
    float fps;
    float* moves;        // frames * 6: the rotation vector and the shift of the body's move (world): X' = exp(w) X + s
    MefCamera cam;       // the take's still camera (the moved body sits on the picture under it)
    float px_before;     // the median 2D distance of the moving points under the still camera, before the moves
    float px_after;      // and after them
    int own;             // frames that had their own move (the others take their neighbors')
    char source[16];     // "sapiens2" / "rtmw-x"
} MefFit;
void mef_fit_free(MefFit* f);

// COCO-WholeBody's first 23 points of one frame (x, y in pixels, confidence) as the fit's 2D (MEF_POINTS * 3: u, v,
// confidence; 0 where the picture does not show the point).
void mef_points_from_coco(const float* kp23, int width, int height, float* out);
// The fit's points of the result (frames * MEF_POINTS * 3, the result's world): the bones' heads (the nose on the head's).
// False when the armature lacks one of them.
bool mef_points_from_rig(const MocapRigMotion* m, float* out);

// The still camera from the pairs of the whole take (pts and obs: frames * MEF_POINTS * 3). cam: the lens in, R and t out.
// px: NULL or the median 2D distance after the fit. False when fewer than 30 pairs tie the result to the picture.
bool mef_still_camera(const float* pts, const float* obs, int frames, MefCamera* cam, float* px);
// The per frame moves under the still camera, smoothed over smooth_s seconds (frames without 6 seen points take their
// neighbors'): moves frames * 6 (zeros where no frame near has one). Returns the frames with their own move.
int mef_body_moves(const float* pts, const float* obs, int frames, double fps, const MefCamera* cam, float smooth_s, float* moves);
// 1-3 above. False with the reason.
bool mef_fit(const float* pts, const float* obs, int frames, double fps, const MefCamera* lens, float smooth_s, MefFit* out,
             char* err, size_t cap);
// The moves applied to the result's bones (every bone of a frame by its frame's move).
void mef_apply(MocapRigMotion* m, const MefFit* f);
// A point moved by frame k's move
void mef_move_point(const MefFit* f, int k, const float in[3], float out[3]);

// <project>/<kind>_tlender_fit.json, tied to the result's files (their size and time: a new export makes it stale)
void mef_fit_path(const char* project, const char* kind, char* out, size_t cap);
bool mef_save(const char* project, const char* kind, const MefFit* f, char* err, size_t cap);
bool mef_load(const char* project, const char* kind, MefFit* f, char* err, size_t cap); // false when missing or stale

// The project's 2D (RGB MoCap's points exported by tlender_view.py, or RTMW-x on input.mp4) as the fit's obs
// (frames * MEF_POINTS * 3, malloc'd). progress (may be NULL) gets 0..1; cancel (may be NULL) stops it. False with err.
typedef bool (*MefProgress)(void* user, float done);
float* mef_project_2d(const char* project, MefSource src, int frames, int* width, int* height, char used[16], MefProgress progress,
                      void* user, char* err, size_t cap);
// The lens of the project's video: hfov_deg > 0 that horizontal field of view; 0 automatic: RGB MoCap's K
// (tracking.npz) unless it is its default guess (the diagonal as the focal length), then 60 degrees.
bool mef_project_lens(const char* project, int width, int height, float hfov_deg, MefCamera* cam);

// --- The step in the tab's queue (mocap_session.h) ----------------------------------------------------------------------
// After the export: _tlender/tlender_view.py (RGB MoCap's camera and 2D for the preview) and, with "Ajustar à imagem",
// the fit, in a thread. ms_fit_poll is called by ms_poll when the queue is through: true while the step works (the
// session stays running), false when it is over (or not wanted). ms_fit_only runs only this step on the last result.
struct MocapSession;
bool ms_fit_poll(struct MocapSession* ms);
bool ms_fit_only(struct MocapSession* ms);
void ms_fit_cancel(struct MocapSession* ms);
// <project>/tlender_camera.json and tlender_points.npz (what tlender_view.py writes)
void mef_view_paths(const char* project, char* camera, char* points, size_t cap);

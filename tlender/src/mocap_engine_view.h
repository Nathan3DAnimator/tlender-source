// The Mocap tab's camera preview (plan RG4, PC): the result's bones projected over the video, the tracked person's box,
// and the camera that puts them there, as RGB MoCap's "Camera Preview" (mocap/camera_ui.py: each bone's head and the
// leaves' tips through the saved world -> camera matrix and K, near plane at 3 cm; mocap/viewer.py: the tracking box,
// solid where the person was seen, dashed where not). The camera: with "Ajustar à imagem" the fit's still camera (the
// moved body sits on the picture under it); without, RGB MoCap's own (mocap.camera_tracks.load, exported by
// _tlender/tlender_view.py as <project>/tlender_camera.json: ExMR's paired camera and its rotation path, FlowHMR's VGGT
// camera...). Pure: no UI (ui_mocap_engine_view.c draws it).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mocap_engine_fit.h"
#include "mocap_engine_scene.h"

typedef struct MevCamera {
    float fx, fy, cx, cy;
    int width, height;
    int count;      // matrices: 1 (a still camera) or one per frame
    float* w2c;     // count * 16, row major: the result's world -> the camera (OpenCV's axes)
    double start, fps;
    bool still;
    char note[256];
} MevCamera;
void mev_camera_free(MevCamera* c);
// <project>/tlender_camera.json (the first camera). False with the reason.
bool mev_camera_load(const char* path, MevCamera* out, char* err, size_t cap);
// The fit's still camera as one
void mev_camera_from_fit(const MefFit* f, MevCamera* out);

typedef struct MocapEngineView {
    char project[1024], kind[64];
    MocapRigMotion rig;     // the result as it is in the scene (moved when the fit was applied)
    bool have_rig;
    bool fitted;            // the fit was applied (the camera is its still one)
    MevCamera cam;
    bool have_cam;
    float* boxes;           // nboxes * 4 (x0 y0 x1 y1, the project video's pixels)
    uint8_t* observed;      // nboxes
    int nboxes;
    char note[512];         // why something is missing
} MocapEngineView;

void mev_free(MocapEngineView* v);
// Takes the result (moved by the fit or not: the caller applied it) and loads the camera and the boxes of its project.
// fit: the fit applied (NULL: none). rig is copied.
void mev_set(MocapEngineView* v, const char* project, const char* kind, const MocapRigMotion* rig, const MefFit* fit);
// The camera at a result frame (world -> camera, row major 4x4); false when the frame is outside its timing.
bool mev_camera_at(const MocapEngineView* v, int frame, float w2c[16]);
// The bones of a result frame projected: segments (x0 y0 x1 y1, the camera's pixels) into seg (cap of them); returns
// how many. Each bone's head to its parent's; the leaves' tips too.
int mev_project_bones(const MocapEngineView* v, int frame, float* seg, int cap);
// A world point (the result's) to the camera's pixels at a frame; false behind the camera.
bool mev_project_point(const MocapEngineView* v, int frame, const float X[3], float uv[2]);
// The tracking box of a result frame; false when there is none.
bool mev_box_at(const MocapEngineView* v, int frame, float box[4], bool* seen);

// The scene camera of a world -> camera matrix (OpenCV's axes in RGB MoCap's Y-up world) in Tlender's axes (Z up): a
// column major mat4 as float[16] whose -Z looks where the camera looks and +Y is the picture's up (Blender's camera).
void mev_camera_world_tl(const float w2c[16], float out[16]);
// The lens of a pinhole for Tlender's camera (36 mm sensor, Auto fit: across the larger side) and its shift.
void mev_camera_lens_tl(const MevCamera* c, float* lens_mm, float* shift_x, float* shift_y);

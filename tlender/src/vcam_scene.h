// The phone as a virtual camera, applied to a scene (vcam.h has the math): which camera it moves (the one filming at
// this frame, so a cut of the Ctrl+B markers hands the phone over to the next camera), the camera placed through the
// world (under a parent too, as app_camera_place_at_view), the take that keys it while the play runs, and the cancel
// that puts every camera it touched back as it was. No App: app_vcam.c adds the network, undo and the play.
#ifndef TLENDER_VCAM_SCENE_H
#define TLENDER_VCAM_SCENE_H

#include <stdbool.h>

#include "action.h"
#include "scene.h"
#include "vcam.h"

#define VCAM_MAX_CAMS 16

typedef struct VcamSaved {
    int object;
    char name[TL_NAME_LEN]; // the object still has this name (an undo or a delete between: not restored)
    vec3 loc, rot, scale;
    float lens, focus, fstop;
    bool dof;
} VcamSaved;

typedef struct VcamTakeCam {
    int object;
    int layer;
    bool had_action;   // the camera had an action on the layer before the take
    Action action;     // its copy (the cancel puts it back)
    int first_frame;
    int prev_frame;    // the last frame keyed before this one
    // the camera's properties the phone changes (VCAM_TAKE_PROPS: the lens, the focus, the aperture, the depth of field):
    // the value on its first frame in the take, and whether the property is keyed through the take (it changed, or
    // was animated already)
    float first[4];
    bool keyed[4];
} VcamTakeCam;
#define VCAM_TAKE_PROPS 4

typedef struct VcamSession {
    Vcam rig;
    int target;        // -1: the camera filming (render_find_camera: the cuts), else that camera object
    int camera;        // the camera moved now (-1: none)
    uint32_t camera_serial;
    bool active;       // the phone moves the camera (false: paused, after a cancel)
    float lens_hold;   // the phone's zoom when the camera was taken: ignored until it moves (it showed another lens)
    float focus_hold, fstop_hold; // the same for its focus and aperture
    VcamSaved saved[VCAM_MAX_CAMS];
    int saved_count;
    VcamRecord rec;
    VcamTakeCam take[VCAM_MAX_CAMS];
    int take_count;
    int take_layer;
    char err[128];     // why the take stopped (a locked layer)
} VcamSession;

void vcam_session_init(VcamSession* vs, const VcamSettings* set);
void vcam_session_free(VcamSession* vs); // the take's copies
// The camera the phone should move now: the target when it is a camera, else the one filming; -1
int vcam_session_pick(const Scene* s, const VcamSession* vs);
// One step: the camera picked (a new one is remembered as it is and the phone's reference starts from it, no jump),
// moved and its lens set. The camera's index, -1 (no camera, or paused). The scene's world matrices are the caller's
// (scene_update_world after it).
int vcam_session_apply(VcamSession* vs, Scene* s, const VcamInput* in, float dt);
// The phone's orientation now becomes the reference again, from where the camera is
void vcam_session_recenter(VcamSession* vs, Scene* s, const VcamInput* in);
// The phone's depth of field button: on / off on the camera moved now
void vcam_session_toggle_dof(VcamSession* vs, Scene* s);
// The cameras touched since the control started: back as they were (place, lens), the take dropped; control paused
void vcam_session_cancel(VcamSession* vs, Scene* s);
// Keeps the cameras where they are and forgets what they were (a confirm)
void vcam_session_release(VcamSession* vs);

// --- The take -----------------------------------------------------------------------------------------------------
void vcam_session_record_begin(VcamSession* vs, Scene* s);
// Each UI frame while recording: keys location and rotation (and the lens when it moves) of the camera moved now on
// the scene's current frame, once per frame. VCAM_REC_* (END: the play stopped or looped, or the layer is locked).
int vcam_session_record_tick(VcamSession* vs, Scene* s, bool playing);
// The take ends: keep false puts back the actions the take changed (an Esc while recording)
void vcam_session_record_end(VcamSession* vs, Scene* s, bool keep);
bool vcam_session_recording(const VcamSession* vs);

#endif

// The phone's position for the virtual camera (vcam.h): Google's ARCore (the "Google Play Services for AR" app on the
// phone; its C API from tools/fetch_arcore.ps1, opened with dlopen so the app runs without it). A thread of its own
// runs the session with a tiny EGL context (ARCore wants a GL texture for the camera's image even when nobody draws it)
// and keeps the latest pose oriented to the screen (vcam_ar_to_zup turns it into the Z-up world). The PC has no
// ARCore: open says why and gives NULL.
#ifndef TLENDER_VCAM_ARCORE_H
#define TLENDER_VCAM_ARCORE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct VcamAr VcamAr;

typedef enum VcamArState {
    VAR_STARTING = 0, // checking ARCore, the camera's permission, the session starting
    VAR_TRACKING,     // the pose is good
    VAR_LOST,         // ARCore runs but lost the tracking (too dark, covered, moved too fast)
    VAR_NEEDS_INSTALL,// "Google Play Services for AR" is missing or too old (vcam_ar_install opens the Play Store)
    VAR_ERROR,        // unsupported phone, no library, no permission
} VcamArState;

VcamAr* vcam_ar_open(char* err, int err_cap);
void vcam_ar_close(VcamAr* a);
// VcamArState and what it says in words
int vcam_ar_state(VcamAr* a, char* msg, int cap);
// The latest pose: rotation (w, x, y, z, the screen's frame) and position (m) in the Z-up world; false unless tracking
bool vcam_ar_read(VcamAr* a, float q[4], float pos[3]);
// The screen's rotation (0, 90, 180, 270) and size in pixels (the pose is oriented to it; the main thread)
void vcam_ar_set_display(VcamAr* a, int rotation_deg, int w, int h);
// The Play Store's page of "Google Play Services for AR"
void vcam_ar_install(void);

// --- (B4) Capture: ARCore's CPU image of every frame with its pose, for a camera tracking take (artake.h) ---------------
// The same session thread, configured as the RealScan's recorder: the back camera's largest CPU image (30 fps, or 60
// when asked and there), planes (horizontal and vertical), depth when the phone has it, fixed focus. For every new frame
// the callback gets everything below on the session's thread; the image and the depth map are valid only during it.
typedef struct VcamArFrame {
    const uint8_t *y, *u, *v;   // the CPU image, YUV 4:2:0 (u/v interleaved when pix_uv is 2)
    int w, h, row_y, row_uv, pix_uv;
    int64_t ts_ns;              // the camera sensor's clock
    bool tracking;
    int fail;                   // ArTrackingFailureReason while not tracking
    float view[16];             // world (ARCore, Y up, meters) -> sensor camera (OpenCV), column-major
    float intr[4];              // fx fy cx cy of the CPU image
    int64_t exposure_ns, frame_ns, skew_ns;
    int iso;
    float focus_d;
    int ois, eis, af_state, ae_state; // -1 unknown
    int features;               // ARCore's points on this frame
    // a new depth map (depth NULL: none on this frame)
    const uint16_t* depth;      // mm, dw x dh
    const uint8_t* depth_conf;  // NULL without it
    int dw, dh;
    float dintr[4];
    float dview[16];
    int64_t dts;
    // (B5) a new light estimate (ARCore's Environmental HDR, about one a second, as the RealScan records it; light_new
    // false: none on this frame). ARCore's world.
    bool light_new;
    int64_t light_ts;
    float light_dir[3];         // towards the main light
    float light_rgb[3];         // the main light's intensity
    float light_sh[27];         // the ambient's spherical harmonics (9 x RGB)
    float light_pixel, light_cc[4];
    int cube_size;              // the HDR cubemap's side (0: none)
    const uint16_t* cube;       // 6 faces (+X -X +Y -Y +Z -Z), cube_size^2 half RGBA each
} VcamArFrame;
typedef void (*VcamArFrameFn)(void* user, const VcamArFrame* f);
typedef struct VcamArCaptureOpts {
    bool fps60, depth;
    bool light; // (B5) ARCore's Environmental HDR light estimate (off when the phone refuses it)
    int max_h; // the CPU image's largest height (0: the largest)
} VcamArCaptureOpts;
VcamAr* vcam_ar_open_capture(const VcamArCaptureOpts* o, VcamArFrameFn fn, void* user, char* err, int err_cap);
// The CPU image's size, the frame rate and whether depth runs, once the session started (false before)
bool vcam_ar_capture_info(VcamAr* a, int* w, int* h, int* fps, bool* depth);
// The planes found so far into path (the take's planos.json), written by the session's thread; the count, -1 when it
// could not (waits up to 2 s)
int vcam_ar_write_planes(VcamAr* a, const char* path);

#endif

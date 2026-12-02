// Mocap by video, MC1: the cameras Tlender records from. One interface for:
//   - the PC's webcams through Windows' Media Foundation (mocap_cam_win.c): listed with their modes (size, frame
//     rate, format), opened, a live preview, recorded to a file (MP4 H.264 through the system's encoder, AVI Motion
//     JPEG when it has none) with the real time of every frame;
//   - the device's cameras in Tlender Mobile through Camera2 of the NDK (mocap_cam_android.c): the same, recorded in
//     high quality by the phone's hardware encoder (MP4 H.264), the preview from a small second stream;
//   - a synthetic camera on every platform ("synth:" ids, mocap_cam.c), for the tests: a moving pattern with each
//     frame's number drawn in it, optionally with dropped and late frames like a phone.
// Every frame time is on the device's tl_time_seconds() clock (the PC's performance counter, the phone's monotonic
// clock): the same clock mocap_link.h syncs between the phone and the PC, so a recording made at the same moment on
// several devices comes already lined up.
// Threads: each open camera delivers frames on a thread of its own; every function here is called from one thread
// (the UI's, or the phone link's).
#ifndef TLENDER_MOCAP_CAM_H
#define TLENDER_MOCAP_CAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mocap_take.h"

#define MOCAP_CAM_MAX_MODES 256

typedef struct MocapCamMode {
    int width, height;
    double fps;        // the highest the mode gives
    char format[8];    // "NV12", "YUY2", "MJPG", "H264"... (what the camera itself sends)
} MocapCamMode;

typedef struct MocapCamDevice {
    char id[512];      // what mocap_cam_open takes ("synth:..." for the synthetic one)
    char name[128];    // the camera's name ("Logitech C920", "Traseira 0", "Sintética")
    int facing;        // 0 unknown/external, 1 front (selfie), 2 back
    int rotation;      // degrees clockwise the frames need to stand upright (the phone's sensor orientation)
    int mode_count;
    MocapCamMode modes[MOCAP_CAM_MAX_MODES]; // biggest first, then the fastest
} MocapCamDevice;

// The cameras there are now (devices: room for cap): the count. synthetic: the test camera too, listed last.
int mocap_cam_list(MocapCamDevice* out, int cap, bool synthetic);
// The mode closest to what is asked (the size first, then the rate): its index, -1 with no modes. 0 means "any".
int mocap_cam_pick_mode(const MocapCamDevice* d, int width, int height, double fps);
// Whether this platform has a camera backend (the Media Foundation; Camera2 on Android)
bool mocap_cam_available(void);

typedef struct MocapCam MocapCam;

// Opens a camera in the mode closest to width x height at fps (0: the device's best) and starts delivering frames.
// The synthetic camera's id: "synth:WxH@FPS[:jitter][:drop]" ("synth:160x120@30:drop": a frame dropped now and
// then, like a phone; ":jitter" moves each frame's time a few ms).
MocapCam* mocap_cam_open(const char* id, int width, int height, double fps, char* err, size_t err_cap);
void mocap_cam_close(MocapCam* c);
void mocap_cam_mode(const MocapCam* c, int* width, int* height, double* fps);
const char* mocap_cam_name(const MocapCam* c);
int mocap_cam_rotation(const MocapCam* c);
// The latest frame for a preview, top row first RGBA, at most max_w wide (scaled down keeping its shape; 0: full
// size), when it is newer than *serial (updated). *rgba is (re)allocated by this call: free it when done. time: when
// the frame was taken (tl_time_seconds).
bool mocap_cam_preview(MocapCam* c, int max_w, uint8_t** rgba, int* w, int* h, int* serial, double* time);
// Frames delivered since opened (the preview's), and the measured rate of the last second
int mocap_cam_frames_seen(const MocapCam* c);
double mocap_cam_rate(const MocapCam* c);

// Records from now on into path (the extension picks the file: ".mp4" H.264, ".avi" Motion JPEG; "" picks the best
// the platform writes and appends it: the final name comes back from mocap_cam_record_stop).
bool mocap_cam_record_start(MocapCam* c, const char* path, char* err, size_t err_cap);
bool mocap_cam_recording(const MocapCam* c);
int mocap_cam_frames_recorded(const MocapCam* c);
int mocap_cam_frames_dropped(const MocapCam* c); // frames the recorder could not keep up with (this recording)
// Stops and finishes the file. The source gets the file, the camera's size and nominal rate, and the time of every
// frame written (relative to the first, which is at *first_time on the tl_time_seconds clock). kind is left to the
// caller (WEBCAM on the PC, PHONE when it goes over the link).
bool mocap_cam_record_stop(MocapCam* c, MocapSource* out, double* first_time, char* err, size_t err_cap);

// --- For the backends (mocap_cam_*.c) ---------------------------------------------------------------------------
typedef struct MocapCamOps {
    void (*close)(MocapCam* c);   // stops the device's thread and frees impl
    // A backend that records by itself (Android's hardware encoder); NULL: the common recorder gets the frames
    bool (*record_start)(MocapCam* c, const char* path, char* err, size_t err_cap);
    // Fills times (malloc'd, the device's clock) and the file's final path
    bool (*record_stop)(MocapCam* c, double** times, int* count, char* path, size_t path_cap, char* err, size_t err_cap);
} MocapCamOps;
MocapCam* mocap_cam_new(const MocapCamOps* ops, void* impl, const char* name, int w, int h, double fps, int rotation);
void* mocap_cam_impl(MocapCam* c);
// A frame from the device's thread: top row first RGBA (stride in bytes), taken at time (tl_time_seconds). Kept for
// the preview and, while recording through the common recorder, queued for the file (a full queue drops it: then it
// is neither written nor timed, so the file and the times stay one to one).
void mocap_cam_deliver(MocapCam* c, const uint8_t* rgba, int w, int h, int stride, double time);
// The same for a preview-only frame (a backend that records by itself)
void mocap_cam_deliver_preview(MocapCam* c, const uint8_t* rgba, int w, int h, int stride, double time);
void mocap_cam_set_mode(MocapCam* c, int w, int h, double fps);

// Platform backends
int mocap_cam_list_platform(MocapCamDevice* out, int cap);
MocapCam* mocap_cam_open_platform(const char* id, int width, int height, double fps, char* err, size_t err_cap);

#endif

// Playblast (Blender's View > Viewport Render Animation): every frame of the range drawn by the viewport, without
// overlays or gizmos, into an offscreen image and saved where the Output properties say (an image per frame, or one
// movie with the scene's sound). It runs a frame per UI frame, so the timeline and the view show where it is.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

typedef struct App App;

typedef enum PlayblastFormat {
    PB_FORMAT_OUTPUT = 0, // the Output properties' format (images or movie)
    PB_FORMAT_VIDEO,      // an MPEG-4 H.264 movie (Output's video settings otherwise)
    PB_FORMAT_IMAGES,     // a PNG per frame
    PB_FORMAT_COUNT
} PlayblastFormat;

typedef struct PlayblastSettings {
    int format;       // PlayblastFormat
    bool camera;      // through the scene camera (else the 3D view as it is)
    int percent;      // of the Output resolution (camera), or of the view's size
    bool preview;     // the preview range when it is on (else the scene's)
    bool open_after;  // the result opened in the system's player / viewer
    bool solid;       // a Rendered view of the path tracers plays as Material Preview (too slow); the Real-Time engine's is
                      // rendered by it (playblast.c: rt_frame, sugestão #167)
} PlayblastSettings;

void playblast_settings_default(PlayblastSettings* p);
// Starts with these settings (the App keeps them: App.playblast). False with the reason in the status bar.
bool app_playblast_start(App* app);
void app_playblast_cancel(App* app);
bool app_playblast_running(const App* app);
float app_playblast_progress(const App* app); // 0..1
// Each UI frame before the scene is evaluated: saves the frame drawn last time and moves to the next one.
void app_playblast_tick(App* app);
// From app_frame_present, before the main render pass: records the offscreen view of the current frame when one
// is wanted.
void app_playblast_record(App* app, VkCommandBuffer cmd);
void app_playblast_shutdown(App* app); // device idle: frees the offscreen targets
// One still of the 3D view as the playblast draws it (no overlays; Rendered as Material Preview), or through the
// scene camera, at most max_size pixels on its longer side: the MCP server's capture_viewport. start: false with why
// (a playblast running, no camera). poll each frame: 1 ready (*rgba malloc'd, top row first), 0 not yet, -1 failed.
bool app_viewshot_start(App* app, int max_size, bool camera, char* err, size_t cap);
// The same through a camera object (-1: the one filming), the virtual camera's monitor on the phone (ui_vcam.c). Its
// poll never blocks the frame for long: until the GPU is done with the frame it was drawn in it says 0 (up to 1/4 s).
bool app_viewshot_start_camera(App* app, int max_size, int camera, char* err, size_t cap);
int app_viewshot_poll(App* app, uint8_t** rgba, int* w, int* h, char* err, size_t cap);

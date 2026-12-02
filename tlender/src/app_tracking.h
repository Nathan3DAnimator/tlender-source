// Motion tracking operations of the app (app_tracking.c): open a clip, track, detect, solve, orient, set up the scene,
// reconstruct, estimate the light and compose, each one a step of undo. "Tudo automático" runs the whole chain from a
// clip to a composed shot. The long ones (Tudo automático, the reconstruction, the automatic tracking, the solve) run
// in the background on a copy of the clip, the program free meanwhile; the result comes back in app_track_bg_tick.
#pragma once
#include <stdbool.h>
#include <stddef.h>

struct App;
struct MovieClip;
struct ReconSettings;

struct MovieClip* app_clip_active(struct App* app);          // the active clip, or NULL
int app_clip_frame(struct App* app, const struct MovieClip* c); // the clip frame the scene shows
void app_clip_open(struct App* app);                         // file dialog: a video or an image sequence
void app_clip_set_scene_frames(struct App* app);             // the scene's range = the clip's (Blender's Set Scene Frames)
void app_track_markers(struct App* app, int dir, bool one_step); // the selected trackers from the current frame
void app_track_detect(struct App* app);                      // Detect Features on the current frame
// Opens a clip (a video, an image sequence or an ARCore take: its folder, tomada.json or video, artake.h) as the active one
bool app_clip_open_path(struct App* app, const char* path);
void app_track_auto(struct App* app);                        // detect and track the whole clip (background)
void app_track_solve(struct App* app);                       // camera (or the active object's) solve (background)
void app_track_orient(struct App* app, int what);            // 0 auto, 1 floor, 2 origin, 3 X axis, 4 Y axis, 5 reset
void app_track_setup_scene(struct App* app);                 // camera, background, keys
void app_track_ground(struct App* app);                      // the shadow catcher floor
void app_track_reconstruct(struct App* app);                 // the dense mesh of the scene (background)
void app_track_light(struct App* app);                       // grain, blur, sun, world from the footage
void app_track_arcore_scene(struct App* app);                // B5: the ARCore take's floor, planes and light
void app_track_composite(struct App* app);                   // view layers and the compositor tree of the shot
void app_track_everything(struct App* app);                  // all of the above, one button (background)
void app_track_delete_selected(struct App* app);
void app_track_clear_path(struct App* app, int dir);
void app_track_join(struct App* app);
// Quality of the solve (B2, as the RealScan's): leave the clip frames first..last out of the solve (on) or put them
// back; clear all the stretches; hide the tracks whose error is above max_px and solve again (background).
void app_track_exclude_range(struct App* app, int first, int last, bool on);
void app_track_exclude_clear(struct App* app);
void app_track_hide_above(struct App* app, float max_px);

// --- The background job (one at a time) ---
void app_track_bg_tick(struct App* app);     // every frame: applies a finished job (main.c)
void app_track_bg_cancel(struct App* app);   // stops and drops it (new or opened file, quit)
bool app_track_bg_running(const struct App* app);
// Its progress (0..1, < 0 unknown) and the step it is in; false when none runs.
bool app_track_bg_progress(float* progress, char* detail, size_t cap);
void app_track_bg_request_cancel(void);
// The reconstruction's parameters (the Scene tab of the clip editor; not saved in the file).
struct ReconSettings* app_track_recon_settings(void);

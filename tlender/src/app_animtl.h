// The app side of the Animation Timeline (ui_anim_timeline.c): the animator's tools of animtools.h on the timeline's
// filter with undo steps and status messages, the blend slider's drag, the locators, the temporary pivot, the markers
// by character, and the pose library's square previews rendered in the background (posethumb.h).
#pragma once
#include <stdbool.h>
#include <vulkan/vulkan.h>

#include "app.h"

// The blend slider: a drag starts a session (keys inserted at the current frame where needed), every move applies
// the factor from the original values, the release keeps it (one undo step) or cancels it.
void app_animtl_blend_begin(App* app);
void app_animtl_blend_update(App* app, int mode, float factor);
void app_animtl_blend_end(App* app, bool keep);
bool app_animtl_blend_active(const App* app);
// A step of a mode at once (the buttons at 25 %, 50 %...).
void app_animtl_blend_step(App* app, int mode, float factor);

void app_animtl_nudge(App* app, float delta);
void app_animtl_inbetween(App* app, int delta);
void app_animtl_retime(App* app, float delta, bool ripple);
void app_animtl_stagger(App* app, float step, bool wrap);
void app_animtl_overlap(App* app, float step);
void app_animtl_reduce(App* app, float tolerance, bool selected_only);
void app_animtl_smart_key(App* app);
void app_animtl_bake_steps(App* app, int step, bool stepped);
void app_animtl_key_type(App* app, int type);
void app_animtl_select_key_type(App* app, int type, bool extend);
void app_animtl_euler_filter(App* app);
// The Spline and Polish stages and the animator's pie (subchat AN-B): the interpolation (KeyInterp) / handle type
// (HandleType) of the selected keys (none: the keys at the current frame), a smoothing pass, and flipping the pose of
// the selected bones and their mirrors (Pose Mode).
void app_animtl_interp(App* app, int interp);
void app_animtl_handles(App* app, int handle_type);
void app_animtl_smooth(App* app, float factor);
void app_pose_flip(App* app);
// The active bone (Pose Mode) or object to a locator (aim: an aim locator) over the playback range, and back.
void app_animtl_locator(App* app, bool aim);
void app_animtl_locator_bake(App* app);
bool app_animtl_has_locator(App* app);
// AnimBot's Temp Pivot: the pivot point becomes the 3D cursor, put at the selection the first time; again: back.
void app_animtl_temp_pivot(App* app);
bool app_animtl_temp_pivot_on(const App* app);
// A marker at the current frame for every character, or for the active one's character.
void app_animtl_marker_add(App* app, bool character);
const char* app_animtl_character(App* app); // the active object's character ("" none)

// --- Spaces and world transforms (app_animspace.c over anim_space.h) -------------------------------------------------------
typedef enum AnimSpaceRange {
    AS_RANGE_FROM_FRAME = 0, // from the current frame to the end of the playback range
    AS_RANGE_PLAYBACK,       // the playback (or preview) range
    AS_RANGE_FRAME,          // only the current frame
    AS_RANGE_CUSTOM,         // start..end of the settings
    AS_RANGE_COUNT
} AnimSpaceRange;
typedef struct AnimSpaceSettings {
    int range;              // AnimSpaceRange
    int start, end;         // AS_RANGE_CUSTOM
    int frames, step;       // AsFrames and its N
    int ease_in, ease_out;  // sticky fades (frames)
    bool sticky_rotation;   // sticky holds the orientation too
    bool copy_range;        // copy the world transform of the whole range (else the current frame's)
    bool temp_in_selected;  // the temporary locator follows the other selected control
} AnimSpaceSettings;
typedef struct AsSpace AsSpace;
typedef struct AsRange AsRange;
typedef struct AsWorldClip AsWorldClip;
AnimSpaceSettings* app_animspace_settings(void);
// The control the tools act on (the active bone in Pose Mode, else the active object) and another selected one.
bool app_animspace_target(App* app, int* object, int* bone);
bool app_animspace_other(App* app, int* object, int* bone);
const char* app_animspace_target_name(App* app);
AsRange app_animspace_range(App* app);
AsRange app_animspace_paste_range(App* app);
void app_animspace_switch(App* app, const AsSpace* space);
void app_animspace_temp(App* app); // there and back
bool app_animspace_temp_on(App* app);
void app_animspace_copy(App* app);
void app_animspace_paste(App* app, bool mirror);
bool app_animspace_has_clip(void);
const AsWorldClip* app_animspace_clip(void);
void app_animspace_sticky(App* app);
void app_animspace_smart_bake(App* app);
int app_keying_group_new(App* app, const char* name); // from the selected controls; the set's index, -1
void app_keying_group_key(App* app, int set);
// After a key on a control (bone "" = the object): its keying groups key their other members (anim_space.h).
void app_keying_groups_after_key(App* app, int object, const char* bone, int flags);
// Previews: the hovered tool's result trail (computed once per change), drawn by the 3D view.
enum { AS_PREVIEW_NONE = 0, AS_PREVIEW_STICKY, AS_PREVIEW_PASTE, AS_PREVIEW_PASTE_MIRROR };
void app_animspace_preview(App* app, int tool);
const vec3* app_animspace_preview_points(int* n, int* tool); // consumes this frame's request

// --- Pose library previews ---------------------------------------------------------------------------------------------
// Renders (again) the preview of a pose action through the scene camera (the 3D view without one).
void app_pose_thumb_refresh(App* app, int action);
bool app_pose_thumb_busy(const App* app, int action);
float app_pose_thumb_progress(const App* app, int action);
// The preview as an ImGui texture (top row first: draw uv 0,0 - 1,1), VK_NULL_HANDLE when there is none.
VkDescriptorSet app_pose_thumb_texture(App* app, int action);
void app_animtl_tick(App* app); // collects finished previews
void app_animtl_free(App* app);

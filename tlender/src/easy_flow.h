// F2 Facilidade (notas-dev/f2-facilidade.md): the decisions behind the beginner fixes, without UI nor App, so the tests
// reach them (tlender_tests facilidade). ui.c, ui_anim.c, ui_output.c and app_output.c draw from what these answer.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "imageout.h"
#include "scene.h"
#include "videoout.h"

#define EASY_PATH_MAX 1024

// --- Trap 1: what Render Animation is about to write -----------------------------------------------------------------
typedef struct RenderPlan {
    int first, last, frames;
    bool video;
    char path[EASY_PATH_MAX]; // the movie, or the folder of the image files
} RenderPlan;
// base_dir: what Blender's "//" stands for (app_output_base_dir). Changes nothing in the scene.
void render_plan(const Scene* s, const char* base_dir, RenderPlan* p);
// One translated line: how many frames, as what, where.
void render_plan_text(const Scene* s, const RenderPlan* p, char* out, size_t cap);
// The "Record a video" button (only on a click): MPEG-4 H.264 when it can be recorded here, else AVI Motion JPEG.
void render_set_video(OutputSettings* o, VideoPlatform platform, bool have_ffmpeg);

// --- Trap 4: Ctrl+P's "Armature Deform" entries ----------------------------------------------------------------------
typedef enum ParentArmMenu {
    PARENT_ARM_HIDDEN = 0,  // no armature in the selection
    PARENT_ARM_ENABLED,     // the active object is the armature
    PARENT_ARM_WRONG_ORDER, // an armature is selected but is not the active one: shown disabled, with the reason
} ParentArmMenu;
ParentArmMenu parent_arm_menu(const Scene* s);

// --- Trap 5: the submenus of the Timeline's key menu -----------------------------------------------------------------
typedef enum KeyMenuKind { KEYMENU_INTERP = 0, KEYMENU_HANDLE, KEYMENU_TYPE, KEYMENU_EASING, KEYMENU_EXTRAP } KeyMenuKind;
const KeyMenuKind* timeline_key_submenus(int* count);

// --- Trap 7: what the last animation render wrote ---------------------------------------------------------------------
typedef struct RenderDone {
    bool valid, video;
    int frames;
    char path[EASY_PATH_MAX]; // the movie, or the last image written
} RenderDone;
void render_done_set(RenderDone* d, const char* path, int frames, bool video); // nothing written: not valid
void render_done_folder(const RenderDone* d, char* out, size_t cap);
const char* render_done_name(const RenderDone* d); // the file's name, without the folder
// Copies the written file to dst (Android's "Save a copy": the app's own folder is out of the user's reach). False when
// it could not; copying onto itself is refused (it would empty the file).
bool render_done_copy(const RenderDone* d, const char* dst);

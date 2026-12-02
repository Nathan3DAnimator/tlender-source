// Takes (plan item I37, after Cinema 4D's Take System): named variations of one scene. A take holds a camera and a
// list of overrides (an object's material in a slot, an object hidden from or shown in the render), and optionally its
// own samples and resolution percentage. The scene as it is stays the main version; a take is applied on top of it
// when it is rendered (cli.h: --take, --takes; a shot may name its take) or, in the program, by "Apply" as one undo
// step. A scene without takes works as before.
// Plain data (fixed arrays): a copy is the undo step.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "material.h"
#include "scene.h"

#define TL_TAKE_NAME_LEN 64
#define TL_MAX_TAKES 32
#define TL_TAKE_OVERRIDES 96

typedef enum TakeOverrideKind { TAKE_OV_MATERIAL = 0, TAKE_OV_HIDE_RENDER } TakeOverrideKind;

typedef struct TakeOverride {
    uint8_t kind;                    // TakeOverrideKind
    bool hide;                       // TAKE_OV_HIDE_RENDER: hidden from the render (false: shown)
    int16_t slot;                    // TAKE_OV_MATERIAL: the material slot
    char object[TL_NAME_LEN];
    char material[TL_MAT_NAME_LEN];  // TAKE_OV_MATERIAL: the material's name ("": the slot empty)
} TakeOverride;

typedef struct Take {
    char name[TL_TAKE_NAME_LEN];     // also the folder and the file name of its frames
    char camera[TL_NAME_LEN];        // the camera object's name; "": the scene's (or the shot's)
    int samples, percent;            // 0: the scene's
    bool enabled;                    // rendered by --takes
    int ov_count;
    TakeOverride ov[TL_TAKE_OVERRIDES];
} Take;

typedef struct TakeList {
    Take takes[TL_MAX_TAKES];
    int count, active;
    int applied;                     // the take applied to the scene now (its camera is the render's), -1: none
} TakeList;

TakeList* takes_ensure(Scene* s);    // the scene's list (made empty), NULL without memory
int take_add(Scene* s, const char* name); // "": "Take 1"...; made unique; -1 when full
void take_remove(Scene* s, int index);
void take_rename(Scene* s, int index, const char* name);
int take_find(const Scene* s, const char* name); // -1
// The take takes what the scene shows now: the camera (object index, -1: none) and, for every selected object (all
// objects when none is selected and all_when_none), its materials by slot and its render visibility. Overrides of
// other objects stay. Returns how many overrides the take has now; -1 when they do not fit.
int take_capture(Scene* s, int index, int camera, bool all_when_none);
// Applies the take to the scene: materials (by name; a missing object or material is skipped and counted in *missing),
// render visibility, samples and percentage; its camera becomes the render's (takes_camera). The scene is changed.
bool take_apply(Scene* s, int index, int* missing);
// The camera object of the applied take; -1: none (no take applied, or it names no camera).
int takes_camera(const Scene* s);
// What a take may change on the objects, kept and put back (the queue renders several takes of one loaded scene).
typedef struct TakeBase TakeBase;
TakeBase* takes_base_capture(const Scene* s);
void takes_base_restore(Scene* s, const TakeBase* b); // also: no take applied
void takes_base_free(TakeBase* b);
void take_file_name(const Take* t, char* out, int cap); // safe for a folder and a file
// Upkeep (scene.c): an object or a material renamed keeps its overrides.
void takes_object_renamed(Scene* s, const char* from, const char* to);
void takes_material_renamed(Scene* s, const char* from, const char* to);

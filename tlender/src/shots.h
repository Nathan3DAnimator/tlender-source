// The shots of a scene (plan item P4, the cinema side of the sequencer): the cut list of an episode. A shot is a name,
// a frame range and the camera that films it; with "use" on, the scene's render camera at a frame is the camera of
// the shot that holds that frame (the cut), in the viewport's camera view, in F12, in animation renders and in the
// command line. A scene without shots (or with "use" off) works as before: one camera, picked as always.
//
// The render queue takes the shots one by one (cli.h: --shots): each shot's frames go into a folder of its own and a
// queue that was interrupted continues from the frame where it stopped; --video joins them into the episode's movie.
// Plain data (a fixed array): a copy is the undo step.
#pragma once
#include <stdbool.h>

#include "scene.h"

#define TL_SHOT_NAME_LEN 64
#define TL_MAX_SHOTS 256

typedef struct Shot {
    char name[TL_SHOT_NAME_LEN];    // also the folder and the file name of its frames ("sh010")
    int start, end;                 // frames of the scene, both in the shot
    char camera[TL_NAME_LEN];       // the camera object's name; "": the scene's usual camera
    char take[TL_SHOT_NAME_LEN];    // the take rendered for it (I37); "": the scene as it is
    bool enabled;                   // rendered by the queue
} Shot;

typedef struct ShotList {
    Shot shots[TL_MAX_SHOTS];
    int count;
    int active;
    bool use;                       // the cut follows the shots (the render camera of a frame is its shot's)
} ShotList;

ShotList* shots_ensure(Scene* s);                 // the scene's list (made empty, "use" on), NULL without memory
// A shot named `name` ("": "sh010", "sh020"...; made unique) over [start, end] with the camera object `camera` (-1:
// none). Kept in order of start. Returns its index, -1 when full.
int shot_add(Scene* s, const char* name, int start, int end, int camera);
void shot_remove(Scene* s, int index);
void shot_rename(Scene* s, int index, const char* name);
// Keeps start <= end and the list in order of start; returns the shot's new index.
int shot_set_range(Scene* s, int index, int start, int end);
void shot_set_camera(Scene* s, int index, int camera); // an object index, -1: none
// The shot that holds `frame` (the last one that starts at or before it and has not ended), -1.
int shot_at(const Scene* s, int frame);
// The camera object of the cut at `frame`: its shot's camera when "use" is on and that object is a camera; -1 else.
int shots_camera_at(const Scene* s, int frame);
// A name safe for a folder and a file (letters, digits, - and _; the rest becomes _).
void shot_file_name(const Shot* sh, char* out, int cap);
// Upkeep (scene.c): an object renamed keeps its shots.
void shots_object_renamed(Scene* s, const char* from, const char* to);

// --- Camera markers (Blender's marker.camera: Bind Camera to Markers, Ctrl+B in the timeline) ----------------------
// A timeline marker may carry a camera (TimeMarker.camera, by the object's name). The scene then films through the
// camera of the last such marker at or before the frame; before the first one, through the first one's camera (as
// Blender's camera switch). Markers whose camera is gone, is not a camera or is hidden from the render are skipped.
// The cut of the shots (above) comes first; the camera markers come before the take's camera and the active camera
// (render.c: render_find_camera).

// The camera object of a marker (its name resolved), -1: none, missing, not a camera or hidden from the render.
int marker_camera_object(const Scene* s, const TimeMarker* m);
// The camera of the camera markers at `frame`, -1 when no marker has a usable camera.
int markers_camera_at(const Scene* s, int frame);
// How many markers carry a camera (usable or not).
int markers_camera_count(const Scene* s);
// Binds `camera` (an object index of a camera) to the marker at `frame` (the first one there), or to a new marker
// there (no name: it shows its camera's). That marker becomes the only selected one. Returns its index, -1 when
// `camera` is not a camera or there is no memory.
int marker_camera_bind(Scene* s, int frame, int camera);
// The selected markers lose their camera; returns how many had one.
int markers_camera_unbind_selected(Scene* s);
// The text a marker shows: its name; a marker with a camera and no name shows the camera's name, with a name both
// ("name (camera)").
void marker_label(const TimeMarker* m, char* out, int cap);
// Upkeep (scene.c): an object renamed keeps its markers.
void markers_object_renamed(Scene* s, const char* from, const char* to);

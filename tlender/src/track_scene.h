// What a solved clip does to the scene (Blender's Setup Tracking Scene, Set Floor / Origin / Axis / Scale, the 2D
// stabilization). No UI here (also in the tests).
//
// A tracking object's orientation (TrackObject.orient, a similarity) maps its reconstruction space to the world; the
// camera's default is the Tlender's world with the first keyframe looking along +Y. The scene's camera follows the
// solution through keys on every solved frame (loc / rot, linear); a moving object's scene object the same way.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "movieclip.h"

struct Scene;

// The camera object's world matrix (Tlender convention: looks down -Z, Y up) at a clip frame; false when unsolved.
bool track_camera_world(const MovieClip* c, float clip_frame, mat4* out);
// A moving object's world matrix (its reconstruction in meters through TrackObject.scale) at a clip frame.
bool track_object_world(const MovieClip* c, int object, float clip_frame, mat4* out);
// A bundle in the world (camera tracks through the camera's orientation; object tracks at the object's pose of
// `clip_frame`).
vec3 track_bundle_world(const MovieClip* c, const MovieTrack* t, float clip_frame);

typedef struct TrackSetupOptions {
    bool set_render;     // the scene's resolution, frame rate and range from the clip (true)
    bool background;     // the clip as the camera's background image (true)
    bool keys;           // keys for the camera and the objects (true)
} TrackSetupOptions;
void track_setup_defaults(TrackSetupOptions* o);
// Setup Tracking Scene: the scene camera (made when the camera object has none) with the solved lens and its keys,
// the moving objects' empties with theirs. Returns the camera's object index, -1 with err set.
int track_setup_scene(struct Scene* s, int clip_index, const TrackSetupOptions* o, char* err, size_t err_cap);
// Only the keys again (after a new solve / orientation).
bool track_update_keys(struct Scene* s, int clip_index);

// --- Orientation (the camera object, or a moving object for origin / scale) -----------------------------------------
void track_orient_reset(MovieClip* c, int object);
// Set Floor: the plane through the given tracks' bundles becomes the floor (Z up, the cameras above it), the origin
// at their centroid. False with fewer than 3 bundles.
bool track_set_floor(MovieClip* c, const int* tracks, int n);
// Set Origin: the bundles' centroid becomes the world origin.
bool track_set_origin(MovieClip* c, const int* tracks, int n);
// Set X / Y Axis: the track's direction from the origin (on the floor) becomes the axis (0: X, 1: Y).
bool track_set_axis(MovieClip* c, int track, int axis);
// Set Scale: the two tracks' bundles end up `distance` meters apart (object: its own scale).
bool track_set_scale(MovieClip* c, int a, int b, float distance);
// Automatic: the dominant plane of the bundles under the camera becomes the floor (RANSAC), X along the first
// camera's right, the origin at the floor points' center, the scale so the camera's mean height is camera_height
// (meters; 0 keeps the scale). False without a usable plane (the up axis then comes from the cameras).
bool track_orient_auto(MovieClip* c, float camera_height);

// --- 2D stabilization (Blender's) -----------------------------------------------------------------------------------
// The transform that stabilizes a clip frame: translation (pixels, x right, y down), rotation (radians) and scale
// around the frame's center. False when off / no stabilization tracks.
bool clip_stabilization(const MovieClip* c, int frame, float* tx, float* ty, float* angle, float* scale);

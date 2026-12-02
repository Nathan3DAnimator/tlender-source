// The velocity brush of the directed simulation (S29 of the plan): a stroke painted over a simulation that is playing
// becomes an animated force. The stroke is a list of world positions with the frame each one was painted at; it is
// turned into an Empty with a Wind force field that travels along the stroke, one key of location, rotation and scale
// per frame (the wind blows along the stroke's direction there; before the stroke's first frame and after its last one
// the scale is keyed to zero, and a field scaled to nothing does nothing: physics.c). The simulations read the scene's
// force fields as always, so simulating again follows the stroke, and the keys can be edited like any animation.
#pragma once
#include <stdbool.h>

#include "math3d.h"

struct Scene;

typedef struct SimStrokeSample {
    vec3 pos;    // world
    float frame; // the scene's frame when it was painted
} SimStrokeSample;

typedef struct SimStroke {
    SimStrokeSample* s;
    int count, cap;
} SimStroke;

void sim_stroke_clear(SimStroke* st); // keeps the memory
void sim_stroke_free(SimStroke* st);
// A sample at the end (one closer than `min_dist` to the last one at the same frame is left out). False without memory.
bool sim_stroke_add(SimStroke* st, vec3 pos, float frame, float min_dist);
float sim_stroke_length(const SimStroke* st);

typedef struct SimBrushSettings {
    float strength;  // the wind's strength (m/s^2), 12
    float radius;    // m: the field reaches this far from the stroke, fading out, 0.5
    int still_frames; // a stroke painted with the timeline stopped is spread over this many frames, 12
} SimBrushSettings;
void sim_brush_defaults(SimBrushSettings* b);

// The stroke's place and direction (unit) at a frame, by the samples' frames; a stroke painted at one frame only is
// spread over still_frames by its length. False for an empty stroke. *first / *last: the frames it covers.
bool sim_stroke_range(const SimStroke* st, int still_frames, int* first, int* last);
bool sim_stroke_at(const SimStroke* st, int still_frames, float frame, vec3* pos, vec3* dir);

// Makes the force of a stroke: a new Empty ("Traço de velocidade") with the Wind field and its keys on the base
// animation layer. Returns the object (-1: an empty stroke, one shorter than a millimeter, or no memory). The scene is
// left evaluated at its current frame. The caller pushes the undo step and outdates the simulations' caches.
int sim_stroke_to_force(struct Scene* s, const SimStroke* st, const SimBrushSettings* b);

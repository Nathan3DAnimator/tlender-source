// Weight Paint (Blender's): a brush that paints the active vertex group of a mesh, on the surface the viewport shows
// (the Armature modifier's result when there is one). Pure data, no UI: input.c turns mouse motion into dabs.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "mesh.h"

typedef enum WPaintBlend { WP_MIX = 0, WP_ADD, WP_SUBTRACT, WP_BLUR, WP_BLEND_COUNT } WPaintBlend;

// Blender's default Draw brush: weight 1, radius 50 px, strength 1, smooth falloff, Accumulate off.
typedef struct WPaintBrush {
    float weight;
    float radius;        // pixels
    float strength;
    int blend;           // WPaintBlend
    bool auto_normalize; // other deform groups are scaled so every vertex sums to 1
    bool front_faces;    // only vertices facing the view
} WPaintBrush;

// One stroke (press to release). Without Accumulate a stroke never paints a vertex past what its strongest dab
// gives it, however many dabs pass over it: every dab works from the weights at the stroke's start.
typedef struct WPaintStroke {
    bool active;
    int group;
    uint32_t count;
    float* orig;         // active group weights at the start
    float* alpha;        // strongest dab so far, per vertex
    uint32_t* adj_start; // blur: vertex neighbors (CSR over the edges)
    uint32_t* adj;
    float last_x, last_y; // last dab (screen), for the spacing
    uint32_t painted;    // vertices changed by the dabs so far
} WPaintStroke;

void wpaint_brush_default(WPaintBrush* b);
// Blender's weight colors (blue 0 -> cyan -> green -> yellow -> red 1).
void wpaint_weight_color(float w, float rgb[3]);
// Smooth falloff of a dab at distance d of radius r (1 at the center, 0 at the edge).
float wpaint_falloff(float d, float r);

// Starts a stroke on the active group of m (false without one).
bool wpaint_stroke_begin(WPaintStroke* st, Mesh* m);
void wpaint_stroke_end(WPaintStroke* st);
// One dab around center (world) of radius (world). drawn: the mesh as shown (positions and topology of m), model: its
// object matrix, view_dir: from the eye toward the dab (front faces only). deform: groups the Auto Normalize may
// change (NULL = all). Returns the number of vertices painted.
int wpaint_dab(WPaintStroke* st, Mesh* m, const Mesh* drawn, mat4 model, vec3 center, float radius, vec3 view_dir,
               const WPaintBrush* b, const bool* deform);
// Auto Normalize of one vertex: the groups in deform other than keep scale so the vertex sums to 1.
void wpaint_normalize_vertex(Mesh* m, uint32_t v, int keep, const bool* deform);

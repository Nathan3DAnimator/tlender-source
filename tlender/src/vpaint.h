// Vertex Paint (Blender's): a brush that paints the active color attribute of a mesh (mesh_attr.h: its first color
// attribute, on the corners or the points; the colors are linear, the brush color is picked in sRGB as Blender's), on
// the surface the viewport shows. Pure data, no UI: app.c turns mouse motion into dabs, as for Weight Paint (wpaint.h).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "mesh.h"

typedef enum VPaintTool { VP_TOOL_DRAW = 0, VP_TOOL_BLUR, VP_TOOL_AVERAGE, VP_TOOL_SMEAR, VP_TOOL_COUNT } VPaintTool;
// Draw's blend modes (Blender's brush blend: Mix, Add, Subtract, Multiply, Lighten, Darken, Erase / Add Alpha)
typedef enum VPaintBlend {
    VPB_MIX = 0, VPB_ADD, VPB_SUBTRACT, VPB_MULTIPLY, VPB_LIGHTEN, VPB_DARKEN, VPB_ERASE_ALPHA, VPB_ADD_ALPHA, VPB_COUNT
} VPaintBlend;

// Blender's default Draw brush of Vertex Paint: white, radius 50 px, strength 1, smooth falloff, Accumulate off.
typedef struct VPaintBrush {
    int tool;            // VPaintTool
    int blend;           // VPaintBlend
    float color[3];      // sRGB (the color picker's)
    float secondary[3];  // the second color (X swaps them)
    float radius;        // pixels
    float strength;
    bool front_faces;    // only the corners facing the view
    bool accumulate;     // dabs add up within a stroke (off: never past what the strongest dab gives)
    bool face_mask;      // only the selected faces (Blender's Face Selection Masking)
} VPaintBrush;

typedef struct VPaintStroke {
    bool active;
    char attr[64];       // the attribute painted
    uint32_t count;      // its elements (corners or points)
    bool corners;        // its domain
    float* orig;         // rgba at the stroke's start
    float* alpha;        // strongest dab so far, per element
    uint32_t* adj_start; // vertex neighbors (CSR over the edges): Blur and Smear
    uint32_t* adj;
    float last_x, last_y; // last dab (screen), for the spacing
    vec3 last_hit;       // last dab (world): Smear's direction
    bool have_last;
    uint32_t painted;
} VPaintStroke;

void vpaint_brush_default(VPaintBrush* b);
// The color attribute painted (made white on the corners when the mesh has none: Blender's "Color"); NULL without memory.
const char* vpaint_ensure_attribute(Mesh* m);
bool vpaint_stroke_begin(VPaintStroke* st, Mesh* m);
void vpaint_stroke_end(VPaintStroke* st);
// One dab around center (world) of radius (world), as wpaint_dab. Returns the number of elements painted.
int vpaint_dab(VPaintStroke* st, Mesh* m, const Mesh* drawn, mat4 model, vec3 center, float radius, vec3 view_dir,
               const VPaintBrush* b);
// Set Color (Shift+K): every element (the selected faces' with face_mask) gets the brush color. False without one.
bool vpaint_fill(Mesh* m, const float srgb[3], bool face_mask);
// The color of face `face` of `drawn` nearest to the world point `hit` (its corner's, or its point's), as sRGB.
bool vpaint_sample(const Mesh* m, const Mesh* drawn, mat4 model, uint32_t face, vec3 hit, float srgb[3]);
float vpaint_srgb_to_linear(float c);
float vpaint_linear_to_srgb(float c);

// Grooming: the brushes of Blender's Sculpt Mode for curves (Comb, Delete, Add, Density, Snake Hook, Grow/Shrink,
// Pinch, Puff, Smooth, Slide), on the guides. A brush works where the strands are seen (on the deformed surface) in
// screen space, with a radius in pixels, a strength and a smooth falloff; X symmetry repeats it mirrored in the hair's
// space. The guides keep their rest shapes: each dab maps them to the posed surface, edits them there and maps them
// back (hair_guides_map).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "hair.h"

typedef enum HairBrushType {
    HBRUSH_COMB = 0,
    HBRUSH_DELETE,
    HBRUSH_ADD,
    HBRUSH_DENSITY,
    HBRUSH_SNAKE_HOOK,
    HBRUSH_GROW,
    HBRUSH_PINCH,
    HBRUSH_PUFF,
    HBRUSH_SMOOTH,
    HBRUSH_SLIDE,
    HBRUSH_COUNT
} HairBrushType;

typedef struct HairBrush {
    int type;            // HairBrushType
    float radius;        // pixels (Blender's default 50)
    float strength;      // 0..1
    bool invert;         // Ctrl: Grow -> Shrink, Pinch -> Spread, Density -> remove, Puff -> flatten
    bool symmetry_x;
    // Add and Density
    int add_count;       // curves per dab (Add: 1)
    float add_length;    // m, when not interpolated
    int add_points;      // points of a new curve
    bool add_interpolate; // length, shape and point count from the curves around (Blender's Interpolate options)
    float density_dist;  // Density: the minimum distance between roots (m)
} HairBrush;

void hair_brush_defaults(HairBrush* b, int type);
const char* hair_brush_name(int type); // msgid

// Where the brush is: the view (world to clip and its inverse, the viewport size in pixels) and the hair object's
// world matrix; the mouse now and at the previous dab, in pixels from the viewport's top left.
typedef struct HairStrokeView {
    mat4 viewproj, inv_viewproj;
    float width, height;
    mat4 world;          // the hair object's (the guides' space to world)
} HairStrokeView;

// The changes of a dab (what the caller must refresh).
typedef enum HairDabResult { HDAB_NONE = 0, HDAB_SHAPES = 1, HDAB_TOPOLOGY = 2 } HairDabResult;

// One dab of brush b at mouse (mx, my) (previous position px, py) on hair h over its surface (rest, deformed vertices
// def or NULL). seed varies the random roots of Add. Returns HairDabResult; the hair's revisions are bumped.
int hair_sculpt_dab(Hair* h, const Mesh* rest, const vec3* def, const HairBrush* b, const HairStrokeView* v, float mx,
                    float my, float px, float py, uint32_t seed);

// The closest surface hit under the mouse (deformed surface, or rest): its triangle and barycentric coordinates and
// the world point. False when the ray misses.
bool hair_surface_raycast(const Mesh* rest, const vec3* def, const HairStrokeView* v, float mx, float my, uint32_t* tri,
                          float bary[2], vec3* world_hit);

// UV unwrapping, like Blender's UV menu (Unwrap, Smart UV Project, Cube/Cylinder/Sphere/View projections, Reset,
// Pack Islands, Average Islands Scale, Minimize Stretch, Seams from Islands), plus an automatic unwrap that places
// its own seams (uv_auto_unwrap). The mesh's UV map is per loop (Mesh.uv); seams are edge flags (MESH_EDGE_SEAM) and
// pins loop flags (MESH_LOOP_UV_PIN). Every operation works on all faces, or only the selected ones (Edit Mode).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "mesh.h"

// Unwrap methods. Conformal is Blender's (LSCM: keeps angles); Minimum Stretch starts from it and relaxes toward
// equal lengths and areas (as-rigid-as-possible iterations: Blender's SLIM plays the same role).
typedef enum UvMethod { UV_CONFORMAL = 0, UV_MIN_STRETCH, UV_METHOD_COUNT } UvMethod;

typedef struct UvUnwrapOptions {
    int method;         // UvMethod
    int iterations;     // Minimum Stretch: relaxation steps (Blender's 10)
    float margin;       // space between packed islands, in UV units (Blender's 0.001)
    bool selected_only; // only the selected faces (the rest keeps its UVs)
    bool pack;          // islands scaled to their 3D size and packed into [0, 1] (islands with pins stay)
    bool rotate;        // packing may turn islands (to their tightest box, and by 90 degrees)
} UvUnwrapOptions;

typedef struct UvAutoOptions {
    float sharp_angle;    // degrees: creases sharper than this are preferred places for seams (60)
    float max_distortion; // accepted stretch of an island (symmetric Dirichlet above isometry; 0.08)
    float margin;         // packing margin (0.005)
    bool keep_seams;      // the seams already marked stay (and bound the islands)
    bool straighten;      // islands of quads in a grid become rectangles when that does not stretch them more
    bool selected_only;
} UvAutoOptions;

typedef struct UvResult {
    int islands;
    uint32_t faces;    // faces unwrapped
    uint32_t seams;    // automatic unwrap: seam edges placed
    int flipped;       // triangles mirrored in UV (0 for a clean unwrap)
    int straightened;  // islands made of rectangles
    float distortion;  // area-weighted stretch of the result (0 = every face keeps its shape and relative size)
    double seconds;
} UvResult;

void uv_unwrap_defaults(UvUnwrapOptions* o);
void uv_auto_defaults(UvAutoOptions* o);

// U > Unwrap: islands bounded by seams (and the selection), flattened, then packed. False when nothing to do.
bool uv_unwrap(Mesh* m, const UvUnwrapOptions* o, UvResult* r);
// U > Automatic Unwrap: finds seams (creases, then the fewest and least visible cuts that flatten each part within
// max_distortion: closed parts and tubes are cut open, bigger islands are merged while they stay clean), marks them,
// unwraps, straightens grids of quads and packs. The seams stay marked for the user to adjust and unwrap again.
bool uv_auto_unwrap(Mesh* m, const UvAutoOptions* o, UvResult* r);
// Blender's Smart UV Project: faces grouped by direction (angle_limit, degrees), each group projected flat.
bool uv_smart_project(Mesh* m, float angle_limit, float margin, bool selected_only, UvResult* r);
// Projections in the object's space. Cube: each face along its main axis (uv = co / size + 0.5). Cylinder and sphere
// wrap around Z through the center of the faces. View: obj_to_clip maps object space to clip space and aspect is the
// view's width / height (the faces' bounds fill [0, 1] when to_bounds, else the view's height does).
void uv_project_cube(Mesh* m, float size, bool selected_only);
void uv_project_cylinder(Mesh* m, bool selected_only);
void uv_project_sphere(Mesh* m, bool selected_only);
void uv_project_view(Mesh* m, mat4 obj_to_clip, float aspect, bool to_bounds, bool selected_only);
void uv_reset(Mesh* m, bool selected_only); // every face fills the whole [0, 1] square

// Islands as the UV Editor sees them: faces joined where their shared edge has the same UVs on both sides. face_mask
// (NULL = all faces) limits the faces; face_island gets the island of each face (-1 outside). Returns the count.
int uv_islands(const Mesh* m, const bool* face_mask, int* face_island);
// Pack Islands (Ctrl+P in the UV Editor) and Average Islands Scale (Ctrl+A) on the islands of the masked faces that
// have a selected UV (all of them when only_selected_uv is false).
void uv_pack(Mesh* m, const bool* face_mask, bool only_selected_uv, float margin, bool rotate);
// The same into UDIM tile (tx, ty): the islands packed in [0, 1] move by whole tiles (Blender's Pack to: a UDIM tile).
void uv_pack_tile(Mesh* m, const bool* face_mask, bool only_selected_uv, float margin, bool rotate, int tx, int ty);
// Blender's Pack to "Closest UDIM": the tile nearest to the center of those islands, among `tiles` (count > 0: an image's
// tile numbers) or in the grid of grid_x x grid_y tiles from 1001. 1001 without UVs.
int uv_closest_tile(const Mesh* m, const bool* face_mask, bool only_selected_uv, const int* tiles, int count, int grid_x,
                    int grid_y);
void uv_average_scale(Mesh* m, const bool* face_mask, bool only_selected_uv);
// Minimize Stretch: relaxes the islands with a selected UV (pinned UVs stay put).
void uv_minimize_stretch(Mesh* m, const bool* face_mask, int iterations);
// Live Unwrap (Blender's UV Editor option, plan item M7d): the islands that have a pinned corner are flattened again
// with their pins where they are now; nothing is packed and the islands without pins stay. moved (n of them; NULL:
// every island with a pin): only the islands of those corners that are pinned (the ones a transform just moved). The
// islands are the UV Editor's (cut at the seams and where the UV map is already cut), among the masked faces (NULL:
// all). Returns how many islands were flattened.
int uv_live_unwrap(Mesh* m, const bool* face_mask, const uint32_t* moved, uint32_t n, int method, int iterations);
// Seams from Islands: marks the edges where the UV map is cut. Returns how many seams were added.
uint32_t uv_seams_from_islands(Mesh* m, bool selected_only);

// Distortion of each face (Blender's Display Stretch): 0 = like the 3D face, 1 = very stretched. area: relative size
// against the whole map; else angles. out has face_count entries (faces with no area get 0).
void uv_face_stretch(const Mesh* m, bool area, float* out);
// Area-weighted stretch of the masked faces, as UvResult.distortion, and the mirrored faces.
float uv_distortion(const Mesh* m, const bool* face_mask, int* flipped);

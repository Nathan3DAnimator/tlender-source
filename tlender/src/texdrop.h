// Dropping a texturing asset on the painted mesh (Substance Painter's drag and drop on the viewport): the region under
// the mouse is highlighted while dragging and the asset goes onto it. The region is the texture set under the mouse
// (its material slot), the ID map's color there (a Color Selection mask, like Substance's "Add mask with color
// selection"), the UV island or the mesh part (a painted mask, like Polygon Fill). Automatic picks the ID region when
// the set has a baked ID map with more than one color, else the texture set. No UI, no GPU; also in the tests.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "texpaint.h"

struct Scene;
struct TexDepth;

typedef enum TexDropMode {
    TDROP_AUTO = 0,  // the ID region when the set has an ID map with several colors, else the texture set
    TDROP_SET,       // the whole texture set (the material slot under the mouse)
    TDROP_ID,        // the ID map's color under the mouse (a Color Selection mask)
    TDROP_UV_ISLAND, // the UV island under the mouse (a painted mask)
    TDROP_MESH_PART, // the connected mesh part under the mouse (a painted mask)
    TDROP_COUNT
} TexDropMode;
const char* texdrop_mode_name(int mode); // msgid

typedef struct TexDropTarget {
    bool valid;
    int set;          // the texture set's index in the project
    int mode;         // the resolved mode (never TDROP_AUTO)
    uint32_t tri;     // the render triangle under the mouse
    float id[3];      // TDROP_ID: the ID color (linear, as the ID map stores it)
    int group;        // TDROP_UV_ISLAND / TDROP_MESH_PART: the group of the triangle
} TexDropTarget;

// What the highlight and the masks reuse between frames (the groups of the mesh, the last region's triangles).
typedef struct TexDropCache {
    const void* mesh;     // the mesh the groups were made for
    uint64_t mesh_key;
    int* groups[2];       // [0] mesh parts, [1] UV islands (per render triangle), made on first use
    uint32_t ntri;
    uint64_t region_key;  // the target the indices below are for
    uint32_t* idx;        // the region's triangles as render indices (3 per triangle), for the highlight
    uint32_t idx_count, idx_cap;
    uint8_t* on;          // per render triangle: in the region
} TexDropCache;

void texdrop_cache_free(TexDropCache* c);

// The ID color of a set at a UV point (its baked ID map), false without one.
bool texdrop_id_at(const TexSet* t, float u, float v, float out[3]);
// The number of distinct colors of a set's ID map (up to `cap`, a sample of its texels): Automatic's choice.
int texdrop_id_colors(const TexSet* t, int cap);

// The target under a view pixel (the occlusion buffer of the view, made for the project's mesh). False: nothing.
bool texdrop_pick(struct Scene* s, TexProject* p, const struct TexDepth* depth, float x, float y, int mode,
                  TexDropCache* c, TexDropTarget* out);
// The region's triangles (render indices into the mesh's rindices: 3 per triangle) for the highlight; `key` changes
// when the region does. False when it can't be made.
bool texdrop_region(struct Scene* s, TexProject* p, const TexDropTarget* tg, TexDropCache* c, const uint32_t** idx,
                    uint32_t* count, uint64_t* key);
// After an asset put layer `layer` on the target's set: its mask made from the region (nothing for TDROP_SET):
// a Color Selection of the ID color, or the UV island / mesh part painted white on a black mask. One texset_touch.
bool texdrop_mask_layer(struct Scene* s, TexProject* p, TexSet* t, int layer, const TexDropTarget* tg, TexDropCache* c);

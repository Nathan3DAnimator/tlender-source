// Painting a texture set (the Substance Painter tools), no UI, also in the tests. A brush dab is evaluated per texel:
// the texel's surface point (the position map) is projected to the screen, tested against the brush (falloff, alpha,
// rotation), the view's occlusion buffer and the back faces, so strokes cross UV seams without showing them. The stroke
// keeps the targets as they were at its start (plane copies: copy on write) and an opacity per texel, so Flow builds up
// to the Stroke opacity like in Substance, and the undo step of a stroke is just the planes' block tables.
//
// Tools: Paint (every enabled channel of the brush at once, the "material" of the brush: values or a fill), Eraser,
// Projection (a screen stencil image), Polygon Fill (triangle, polygon, UV chunk, mesh part, whole set), Smudge, Clone,
// and the Color Picker (the composite under the mouse).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "texgeom.h"
#include "texpaint.h"

struct Scene;
struct Mesh;

typedef enum TexTool {
    TT_PAINT = 0, TT_ERASER, TT_PROJECTION, TT_POLYFILL, TT_SMUDGE, TT_CLONE, TT_PICKER, TT_COUNT
} TexTool;

typedef enum TexFillMode { TFM_TRIANGLE = 0, TFM_POLYGON, TFM_UV_CHUNK, TFM_MESH, TFM_OBJECT, TFM_COUNT } TexFillMode;

typedef struct TexBrushChannel {
    bool on;
    float value[3];          // the color / value it paints (stored space: sRGB for color channels)
} TexBrushChannel;

typedef struct TexBrush {
    float size;              // radius in pixels
    float flow;              // per dab
    float opacity;           // stroke opacity (the most a stroke reaches)
    float hardness;          // 0 soft .. 1 hard
    float spacing;           // between dabs, fraction of the diameter
    float angle;             // radians
    bool follow_path;        // the angle follows the stroke
    float size_jitter, flow_jitter, angle_jitter, pos_jitter;
    bool pressure_size, pressure_flow;
    bool backface;           // paint faces turned away (off: Substance's "Backface culling" on)
    bool occlusion;          // only what the eye sees
    float angle_fade;        // 0..1: fades the paint where the surface turns away
    int symmetry;            // bits: 1 X, 2 Y, 4 Z (object space)
    char alpha[64];          // library alpha id ("" round)
    const TexImage* alpha_img; // runtime: the alpha's image (1 channel), NULL round
    TexBrushChannel ch[TCH_COUNT];
    float mask_value;        // painting a mask: the gray value (1 white reveals, 0 black hides)
    // Material painting: a fill whose sources (per channel) replace the values (TexFill.src kind NONE: the value)
    bool use_fill;
    TexFill fill;
    // Projection: the stencil image on the screen
    char stencil[TL_IMAGE_PATH_LEN];
    float stencil_x, stencil_y, stencil_scale, stencil_angle; // center (pixels), pixels per image width, radians
    bool stencil_tile;
    // Smudge and Clone
    float smudge;            // how far the paint is dragged (0..1)
    float clone_dx, clone_dy;// the source's offset on the screen (pixels)
    int fill_mode;           // TexFillMode (Polygon Fill)
    uint32_t seed;
} TexBrush;

void texbrush_default(TexBrush* b);

// What a stroke sees: the object's matrix and the view.
typedef struct TexView {
    mat4 mvp;                // object -> clip
    int width, height;       // pixels
    vec3 eye;                // object space eye (perspective) or the view direction toward the eye (ortho)
    bool ortho;
} TexView;

typedef struct TexStroke {
    TexProject* p;
    TexSet* t;
    int layer;
    bool mask;               // the layer's mask
    int effect;              // the paint effect (-1: the topmost)
    int tool;                // TexTool
    TexBrush brush;
    TexView view;
    const struct Mesh* mesh;
    TexPosMap* pm;
    TexDepth* depth;         // borrowed (the caller keeps it current with the view)
    TexPlane* target[TCH_COUNT]; // the planes written (the mask: target[0])
    TexPlane* before[TCH_COUNT]; // copies at the stroke's start (shared blocks)
    const TexPlane* fill_src[TCH_COUNT]; // material painting: the fill's channel planes (or NULL)
    float** alpha;           // per position-map block: the stroke opacity of its texels (lazy)
    int nblocks;
    uint8_t* dirty;          // per block: written by the stroke
    int dirty_count;
    float last_x, last_y;    // the last dab
    float dist;              // pixels since it (spacing)
    bool has_last;
    int dabs;
    double dab_ms;           // time of the last dab
    uint32_t rng;
    // Smudge: the value under the previous dab
    // Clone: the source planes are the composite channels (read at the offset point)
    const TexPlane* clone_src[TCH_COUNT];
    struct Scene* scene;
    // The 2D view (texstroke_set_uv_view): dabs in UV space, no occlusion, back faces or symmetry
    bool uv2d;
    float uv2d_x, uv2d_y, uv2d_scale; // screen point of UV (0, 0) and pixels per UV unit (v grows up)
} TexStroke;

// Paints in the 2D view: a dab at a screen point covers the texels whose UV square position is in the circle (the
// texture set's tiles side by side as in the UV Editor). Call after texstroke_begin.
void texstroke_set_uv_view(TexStroke* st, float x0, float y0, float pixels_per_uv);
// The screen point of a texel's center in a tile of the 2D view (the tile's UDIM number places it).
void texstroke_uv_screen(const TexStroke* st, int tile, int x, int y, float* sx, float* sy);

// Starts a stroke on the active layer (its content or mask) of set t. depth: the occlusion buffer of this view (may be
// NULL: no occlusion). False when the layer has nothing to paint into (a fill layer without a paint effect gets one).
bool texstroke_begin(TexStroke* st, struct Scene* s, TexProject* p, TexSet* t, int tool, const TexBrush* brush,
                     const TexView* view, TexDepth* depth);
// One dab at a screen point with a pen pressure (1 with a mouse).
void texstroke_dab(TexStroke* st, float x, float y, float pressure);
// Dabs along the mouse path from the last point (spacing, jitter; Shift lines use the same).
void texstroke_to(TexStroke* st, float x, float y, float pressure);
// Ends the stroke: blocks that came out unchanged are shared back with the copies (no memory spent), the layer and
// the set get a new revision. Returns the blocks written.
int texstroke_end(TexStroke* st);
void texstroke_cancel(TexStroke* st); // the targets back as they were
// Drops a stroke whose set is gone (the scene was replaced or freed): frees only what the stroke owns, never touches
// the scene.
void texstroke_abandon(TexStroke* st);

// Polygon Fill at a screen point: fills the triangle / polygon / UV chunk / mesh part / set under it with the brush
// (stroke opacity). False when nothing is under the point.
bool texpaint_polyfill(struct Scene* s, TexProject* p, TexSet* t, const TexBrush* brush, const TexView* view,
                       TexDepth* depth, float x, float y);
// The active layer's target (content or mask, as a stroke's) filled with the brush on the render triangles whose
// `on` is set (rindex_count / 3 bytes). Drops on a UV island or a mesh part (texdrop.h) use it.
bool texpaint_fill_tris(struct Scene* s, TexProject* p, TexSet* t, const TexBrush* brush, const uint8_t* on);
// Groups of the render triangles (malloc'd, rindex_count / 3 ints): by shared mesh vertex (mesh parts) or by shared
// vertex and UV (UV islands). NULL without memory.
int* texpaint_tri_groups(const struct Mesh* m, bool by_uv);
// The composite of every channel at a screen point (the color picker): values of the enabled channels into ch.
bool texpaint_pick(struct Scene* s, TexProject* p, TexSet* t, const TexDepth* depth, float x, float y,
                   TexBrushChannel ch[TCH_COUNT]);
// The texel under a screen point: tile and texel coordinates (false: not on the set's faces).
bool texpaint_texel_at(struct Scene* s, TexProject* p, TexSet* t, const TexDepth* depth, float x, float y, int* tile,
                       int* tx, int* ty);

// The object space bounds of the dab's sphere on the screen: the blocks a dab visits (tests, bench).
int texstroke_candidates(const TexStroke* st, float x, float y, float radius, int* out, int cap);

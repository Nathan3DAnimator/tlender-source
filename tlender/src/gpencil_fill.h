// Grease Pencil Fill tool (Onda 4, slices F1 / F2 of notas-dev/grease-pencil.md "Onda 4: contratos"): Blender 4.5's Fill
// (grease_pencil.fill, LMB in the Fill tool; "Grease Pencil Fill Tool" keymap). A click inside an area closed by the
// visible strokes makes ONE new closed stroke whose outline follows that area, on the drawing plane, with the active
// material. Everything on the CPU, no GPU readback (Blender renders an offscreen image; here the strokes are rasterized
// into a byte grid), deterministic: the same scene, view and click give the same points, bit for bit, on every run,
// platform and thread count.
//
// Slice F1 has no gap closure: gp_fill_at ignores gap_px, gp_fill_raster gathers no ends, and gp_fill_close_gaps and
// gp_fill_aids have no body yet (F2).
//
// Pipeline (gp_fill_at runs it; each stage is public for the tests):
//   1. grid = the view's size in UI px x precision (fill_factor), at most GP_FILL_MAX_PIXELS (the scale is lowered to fit,
//      never the view cut: stats->scale says the one used).
//   2. boundary: the LINES of the strokes shown at the frame on the layers picked by GpFillSettings.layers (relative to
//      the active layer; hidden layers never), only strokes whose material shows the stroke (show_stroke: a fill-only
//      outline is not a boundary [inference: Blender's "Strokes" boundary uses the visible strokes]). Each segment is a
//      capsule of its points' screen radius (at least 0.5 grid px) written with the "pixel center inside" rule. Blocks and
//      strokes rejected by their projected boxes (gp_block_bounds); points projected once.
//   3. gap closure (gap_px > 0): EXTEND: every open stroke end is prolonged along its end direction (the last two points
//      at least 2 grid px apart) by gap_px, as a 1-grid-px line; with `collide` it stops at the first boundary pixel it
//      meets past its own stroke. RADIUS: every open end is joined by a 1-grid-px line to the nearest OTHER open end
//      (or the other end of its own stroke) within gap_px, ties by (stroke order, start before end), each pair once.
//      Ends gathered in draw order; a uniform hash grid keeps it O(ends).
//   4. flood (4-connected, scanline with an explicit stack in the grid's scratch) from the click: a boundary pixel under
//      the click is GP_FILLR_ON_LINE; the area reaching the grid's border is GP_FILLR_OPEN (Blender: "unclosed area").
//   5. dilate (dilate_px > 0, square structuring element, separable) or contract (< 0) the area, never past the grid.
//   6. outline: the area's OUTER border traced (Moore neighbor, 8-connected, from its first pixel in row-major order,
//      counter-clockwise on screen) as pixel centers; islands inside the area are covered (no holes: Blender's holdout is
//      out of the core). An area of fewer than GP_FILL_MIN_PIXELS is GP_FILLR_TOO_SMALL.
//   7. simplify (default level 1, the "Fill" brush's): gp_simplify (gpencil_stroke.h) on the closed ring opened at its start, tol = 0.5 x simplify grid px
//      (0: every border pixel stays) [Blender's fill_simplify_level is an iteration count of its own C simplifier: the
//      tolerance mapping is Tlender's].
//   8. points: grid px / scale -> UI px -> gp_pointer_to_world (the SAME drawing plane as the pencil: placement and plane
//      of GpToolSettings) -> object space; radius gp_radius_px_to_object(thickness_px), opacity 1. Any point off the
//      plane: GP_FILLR_OFF_PLANE (nothing made). The stroke is cyclic, caps round, appended (Blender appends; the 2D
//      Animation file keeps its fills on the "Fills" layer under "Lines": the status bar says so when the active layer has
//      a layer named "Fills" below it).
//   9. commit: gp_frame_for_drawing (autokey, additive: the pencil's rules), gp_frame_drawing_mutable,
//      gp_drawing_add_stroke(cyclic). The fill triangles come from the cache as for any stroke (gp_block_fill).
//
// Not here (out of Onda 4): Ctrl+click Inverted fill_direction, Alt fill guides (Edit Lines boundary and
// use_auto_remove_fill_guides), fill_threshold, use_fill_limit, holes, the fill of several areas at once.
//
// Memory: GpFillGrid owns its arrays (malloc'd by gp_fill_grid_init, freed by gp_fill_grid_free); gp_fill_at makes and
// frees its own. Peak: 2 bytes per grid pixel + 8 bytes per border pixel + 16 bytes per projected point (1080p, 1 M
// points: ~20 MiB, freed before returning). Thread: main thread (the Scene); the grid functions touch only the grid.
// Undo: the app pushes ONE step "Preencher" when gp_fill_at returns GP_FILLR_OK; nothing changes otherwise.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "gpencil_draw.h"

struct Scene;
struct View3D;

#define GP_FILL_MAX_PIXELS (16 * 1024 * 1024) // the grid's cap (4096 x 4096): the scale is lowered to fit
#define GP_FILL_MIN_PIXELS 4                  // a smaller area makes nothing

typedef enum GpFillResult {
    GP_FILLR_OK = 0,
    GP_FILLR_ON_LINE,    // the click is on a boundary line (status: "Clique dentro de uma área fechada")
    GP_FILLR_OPEN,       // the area reaches the view's border ("Área aberta: feche o contorno ou aumente Fechar vãos")
    GP_FILLR_TOO_SMALL,
    GP_FILLR_OFF_PLANE,  // the outline does not land on the drawing plane (edge on, behind the eye): gpx_plane_edge_on's text
    GP_FILLR_REFUSED,    // gp_frame_for_drawing refused (*why: GpRefusal: no layer, locked, hidden)
    GP_FILLR_MEMORY
} GpFillResult;
const char* gp_fill_result_msgid(int r); // N_() status text, "" for GP_FILLR_OK

// Bit values of GpFillGrid.cell
enum { GP_FILL_LINE = 1u << 0, GP_FILL_GAP = 1u << 1, GP_FILL_AREA = 1u << 2 };

typedef struct GpFillGrid {
    int w, h;            // grid pixels
    float scale;         // grid px per UI px (precision, or less when capped)
    float ox, oy;        // the view's top-left in UI px (grid (0, 0) is its pixel center + 0.5 / scale)
    uint8_t* cell;       // w * h, GP_FILL_* bits, row 0 at the top; owned
    int32_t* scratch;    // the flood's stack and the trace's ring (grown as needed); owned
    int scratch_cap;
} GpFillGrid;
// Into a zeroed / freed grid: w = ceil(view_w * scale) etc. False without memory (the grid left empty).
bool gp_fill_grid_init(GpFillGrid* g, float view_x, float view_y, float view_w, float view_h, float precision);
void gp_fill_grid_free(GpFillGrid* g); // NULL-safe

// Stage 2 for the tests and the rasterizer: a capsule (grid px, radius >= 0.5) written as GP_FILL_LINE (or `bits`).
void gp_fill_grid_capsule(GpFillGrid* g, float x0, float y0, float x1, float y1, float r, uint8_t bits);
// An open stroke's end, in grid px: the point and the direction it leaves the stroke (unit), and its stroke's order.
typedef struct GpFillEnd {
    float x, y, dx, dy;
    int stroke;          // the order the boundary strokes were rasterized in
    bool is_end;         // false: the stroke's start
} GpFillEnd;
// Stage 2 on the scene: the boundary of object's strokes at scene_frame into g (ends: their open ends, grown with
// malloc, *end_count; may be NULL when gap closure is off). Returns the strokes rasterized, -1 without memory.
int gp_fill_raster(GpFillGrid* g, struct Scene* s, int object, const struct View3D* v, int scene_frame,
                   const GpFillSettings* fs, GpFillEnd** ends, int* end_count);
// Stage 3: GP_FILL_GAP lines from the ends (gap in grid px). Returns how many lines were written.
int gp_fill_close_gaps(GpFillGrid* g, const GpFillEnd* ends, int n, int mode, float gap, bool collide);
// Stages 4-5: GP_FILL_AREA from (x, y) (grid px) then dilated. GP_FILLR_OK / ON_LINE / OPEN / TOO_SMALL / MEMORY;
// *pixels: the area's size after the dilation.
int gp_fill_flood(GpFillGrid* g, int x, int y, int dilate_px, int* pixels);
// Stage 6-7: the outer border of GP_FILL_AREA as a closed ring of pixel centers (grid px), simplified by tol (grid px).
// *ring malloc'd (the caller frees), *n its count (>= 3). False without memory or with no area.
bool gp_fill_outline(const GpFillGrid* g, float tol, float** ring_xy, int* n);

typedef struct GpFillStats {
    int grid_w, grid_h;
    float scale;
    int strokes, points;     // rasterized as boundary
    int gaps;                // gap lines written
    int area_px, ring_px, points_out;
    double ms_raster, ms_gaps, ms_flood, ms_outline, ms_commit; // the bench's split
} GpFillStats;
// The whole tool at (mx, my) UI px in view v on `object` (the active one, in Draw Mode). On GP_FILLR_OK *stroke (may be
// NULL) is the new stroke's index in the drawing it went to. *why (may be NULL): the GpRefusal of GP_FILLR_REFUSED.
// st (may be NULL): what it did and the time of each stage.
int gp_fill_at(struct Scene* s, int object, const struct View3D* v, int scene_frame, float mx, float my,
               const GpToolSettings* t, bool autokey, bool additive, int* stroke, int* why, GpFillStats* st);
// show_aids (Visual Aids): the gap lines stages 2-3 would write for the view now, as UI-px segments (x0 y0 x1 y1 each)
// for ui_gpencil.c to draw while the Fill tool is active (cyan, as Blender). *segs malloc'd (caller frees). Made only
// when the view's or the data's key changes (the app keeps the last one); count, -1 without memory.
int gp_fill_aids(struct Scene* s, int object, const struct View3D* v, int scene_frame, const GpFillSettings* fs,
                 float** segs);
// A hash of everything gp_fill_aids reads (the view, the object, the shown drawings of the picked layers, which
// materials show their stroke, the gap settings): the same key, the same segments (added in slice F2; no allocation).
uint64_t gp_fill_aids_key(struct Scene* s, int object, const struct View3D* v, int scene_frame, const GpFillSettings* fs);
// What the app and the view ask before and after a fill (added in slice F1; main thread, no allocation).
// The object's active material shows a fill (a Grease Pencil material with show_fill and a fill alpha > 0): without it
// the app does not fill and the view offers gpx_new_material(GPX_MAT_FILL).
bool gp_fill_material_fills(const struct Scene* s, int object);
// The index of a layer named "Fills" below the active one (the 2D Animation file's), -1: the status bar's hint.
int gp_fill_layer_below(const GpData* g);

// Grease Pencil (OBJ_GPENCIL, Blender 4.3's GreasePencil; plan F7, notas-dev/grease-pencil.md): 2D drawing in 3D space,
// animated by drawing keyframes. The object's data is a slot of Scene.gpencils (like the hairs and volumes): layers,
// each with its keyframes (GpFrame) on the timeline; a keyframe holds a drawing (GpDrawing: strokes of points). A
// keyframe shows from its frame until the next keyframe of the layer (Blender's rule); before the first one the layer
// shows nothing.
//
// Core only (F7): no stroke sculpting, modifiers, interpolation, Edit Mode or import/export. Fields that exist for those
// (GpStroke.select) stay zero. Onda 4 (item 4, notas-dev/grease-pencil.md "Onda 4: contratos") adds the Fill tool
// (gpencil_fill.h), the shapes (gpencil_shape.h), Edit Mode by whole strokes (gpencil_edit.h), interpolation
// (gpencil_interp.h) and the keys' duplicate / copy / paste (gpencil_timeline.h), each in its slice.
//
// Memory and ownership (every rule below is part of the contract):
// - GpData (a slot): owned by Scene.gpencils, allocated by scene_alloc_gpencil, freed by gp_data_free (scene_clear,
//   delete of its last object, undo). Objects reference it by index (Object.gpencil) and count in GpData.refcount
//   (Alt+D shares a slot, Shift+D copies it).
// - GpLayer.frames and GpData.layers: malloc'd arrays owned by their GpData (gp_data_free frees them).
// - GpDrawing (Onda 1, 27/11): a malloc'd header with a reference count holding an array of GpBlock pointers (the
//   strokes, in draw order, split in blocks). Owners: the GpFrame that points to it (one reference each) and the undo
//   steps' copies of the slots (gp_data_copy shares the drawings). The last gp_drawing_release frees it (and releases its
//   blocks). A drawing with refcount > 1 is IMMUTABLE: every change goes through gp_frame_drawing_mutable (copy on
//   write of the HEADER: the block array copied, the blocks shared, O(blocks)).
// - GpBlock: a malloc'd run of strokes and their points with its own reference count. Owners: the drawings whose array
//   holds it (one reference per entry). The last release (inside gp_drawing_release / a replaced entry) frees it. A block
//   with refcount > 1 is IMMUTABLE: a change goes through gp_drawing_block_mutable (clones only that block). So a new
//   stroke after an undo step clones the drawing's last block (<= GP_BLOCK_POINTS points), never the whole drawing; the
//   eraser clones only the blocks it cuts. Nothing outside gpencil.c / gpencil_draw.c writes a block's arrays directly:
//   writers use gp_drawing_stroke_mut / gp_drawing_add_stroke / gp_drawing_replace_stroke (they keep the caches right).
// - Block caches (fills, bounds, mark): runtime, not content: made lazily on the main thread, ALSO inside shared blocks
//   (they don't change what the block holds; every copy that shares the block reuses them), dropped when the block is
//   made mutable. Never read on other threads (the F12 snapshot copies, gpencil_render.h).
// - Thread: everything in this header is MAIN THREAD ONLY (the refcounts are plain ints, the revision counter is a
//   plain global). The only reader on other threads is the F12 composite, through a snapshot built on the main thread
//   that owns copies (gpencil_render.h). No GPU handle lives here: the viewport's buffers are in gpencil_gpu.h, keyed by
//   GpBlock.revision (and GpData.uid + the drawings' revisions for an object's draw list).
//
// Undo (app.c's UndoState, like the hairs): the capture copies every used slot with gp_data_copy (layers and frames
// copied, drawings shared: an undo step costs the frames, not the points); the restore frees the scene's slots and copies
// the step's back the same way. One undo step per finished stroke, per erase drag (on release) and per layer / frame
// operation. A stroke being drawn is not in the scene: undo cancels it first (app_gpencil_cancel). The undo memory limit
// counts the blocks only the steps hold (gp_undo_bytes, gpencil_undo.h).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "math3d.h"

struct Scene;
struct Object;

#define GP_NAME_LEN 64 // layer names (TL_NAME_LEN)

// Blender's keyframe_type (BEZT_KEYTYPE_*, same values): only how the key is drawn in the timeline and the onion filter.
typedef enum GpKeyType {
    GP_KEY_KEYFRAME = 0, GP_KEY_EXTREME = 1, GP_KEY_BREAKDOWN = 2, GP_KEY_JITTER = 3, GP_KEY_MOVING_HOLD = 4, GP_KEY_COUNT
} GpKeyType;
// Blender's start_cap / end_cap (GP_STROKE_CAP_TYPE_*, same values).
typedef enum GpCap { GP_CAP_ROUND = 0, GP_CAP_FLAT = 1 } GpCap;
// Blender's onion_skinning_settings.mode (GP_ONION_SKINNING_MODE_*, same values): Frames = scene frames around the
// current one, Keyframes = the neighboring keyframes, Selected = the selected keyframes.
typedef enum GpOnionMode { GP_ONION_FRAMES = 0, GP_ONION_KEYFRAMES = 1, GP_ONION_SELECTED = 2, GP_ONION_MODE_COUNT } GpOnionMode;
// Blender's stroke_depth_order: 2D Layers (draw order: layers bottom to top, strokes in order; the default) or 3D
// Location (strokes depth tested among themselves). The core draws both in order; 3D is kept for the file.
typedef enum GpDepthOrder { GP_DEPTH_2D = 0, GP_DEPTH_3D = 1 } GpDepthOrder;

// A point of a stroke (Blender 4.3's position / radius / opacity attributes). Object space; radius in object units
// (Blender 4.3: the brush's pixel size is turned into a world radius at the stroke's depth when drawing).
typedef struct GpPoint {
    vec3 co;
    float radius;  // > 0 (half the line's width)
    float opacity; // 0..1 (the pen's strength x pressure); multiplies the material's stroke alpha
} GpPoint;
_Static_assert(sizeof(GpPoint) == 20, "GpPoint: 5 floats (the .tlend writes them one by one, no padding expected)");

// A stroke: a range of its BLOCK's points (Blender's curve offsets, local to the block).
typedef struct GpStroke {
    int first, count;    // block->points[first .. first + count - 1]; count >= 1 (1: a dot)
    int mat;             // material slot of the object (Blender's material_index), 0 .. slot_count - 1 (clamped when drawn)
    uint8_t cyclic;      // closed (Blender's cyclic)
    uint8_t cap_start, cap_end; // GpCap (round)
    uint8_t select;      // reserved: always 0. Onda 4's Edit Mode keeps the selection in GpDrawing.sel, NOT here (a
                         //   flag in the block would clone the block and re-upload its GPU data on every click)
    float softness;      // 0..1, Blender 4.3's softness (the edge's falloff; 0 = hard)
    float fill_opacity;  // 0..1 (1): multiplies the material's fill alpha
} GpStroke;

// Block size (soft limits): gp_drawing_add_stroke appends to the last block while it keeps <= GP_BLOCK_POINTS points and
// <= GP_BLOCK_STROKES strokes, else starts a new block; a longer stroke gets a block of its own. The eraser's pieces stay
// in their stroke's block (it may pass the soft limit). Picked for the bench (notas-dev/grease-pencil.md, Onda 1): an
// undo step after a stroke holds one partial block (<= 2048 points) more, a GPU upload after a stroke is one block.
#define GP_BLOCK_POINTS 2048
#define GP_BLOCK_STROKES 128

// GpBlock.fill_state per stroke
enum { GP_FILL_NONE = 0, GP_FILL_MADE = 1, GP_FILL_CAPPED = 2 /* the cost cap finished it as a fan (see gp_block_fill) */ };

// A run of strokes and their points, shared between drawings (see the header comment). Content: strokes, points (and
// the revision naming them). Everything below "runtime" is a cache.
typedef struct GpBlock {
    int refcount;        // >= 1 while alive: the drawings' entries holding it; main thread only
    uint64_t revision;   // unique for the content (gp_new_revision): new at creation, clone and gp_drawing_block_mutable;
                         //   the key of the block's GPU data (gpencil_gpu.h)
    GpStroke* strokes;   // stroke_count in use (>= 1 in a drawing), stroke_cap allocated; owned
    int stroke_count, stroke_cap;
    GpPoint* points;     // point_count in use, point_cap allocated; owned; strokes' ranges contiguous and in order
    int point_count, point_cap; // a clone is allocated to its count (+ the stroke being added): no doubling slack
    // runtime, main thread, made lazily (also in shared blocks), dropped by gp_drawing_block_mutable; owned (free):
    vec3* bounds;        // 2 per stroke (lo, hi), object space, points grown by their radius; NULL until made
    vec3 lo, hi;         // the block's box (valid while bounds != NULL)
    uint32_t* fill_tris; // 3 indices (block-local, into points) per triangle; NULL until a fill is made
    int* fill_first;     // stroke_count + 1 offsets in triangles (max(count - 2, 0) per stroke); made with fill_tris
    uint8_t* fill_state; // stroke_count GP_FILL_*; made with fill_tris
    uint32_t mark;       // gp_undo_bytes' visit stamp (no other use)
} GpBlock;

// The strokes of one keyframe: blocks in draw order. Shared and copy on write (see the header comment). Reading every
// stroke in order:
//   for (int b = 0; b < d->block_count; b++) {
//       const GpBlock* bk = d->blocks[b];
//       for (int k = 0; k < bk->stroke_count; k++) { const GpStroke* st = &bk->strokes[k]; const GpPoint* p = bk->points + st->first; ... }
//   }
// The drawing's stroke index (0 .. stroke_count - 1, what gp_drawing_add_stroke returns) of block b's stroke k is
// block_first[b] + k.
typedef struct GpDrawing {
    int refcount;        // >= 1 while alive; main thread only
    uint64_t revision;   // unique for the content: a new value on every change (gp_frame_drawing_mutable), never reused
    GpBlock** blocks;    // block_count in use, block_cap allocated; owned array, one reference per entry; no empty block
    int block_count, block_cap;
    int* block_first;    // block_cap + 1 allocated, block_count + 1 used: prefix of the blocks' stroke counts; owned
    int stroke_count, point_count; // totals over the blocks
    // Onda 4 (slice M1, Edit Mode by whole strokes; gpencil_edit.h). The selection is NOT content: it lives in the header
    // (copied with it, O(strokes) bytes), so selecting never clones a block, never renews a revision and never uploads
    // anything to the GPU. Owned (free) by the header; zero (NULL) in a drawing nobody selected in (calloc'd headers:
    // the code before M1 never touches these fields).
    uint8_t* sel;        // stroke_count bytes in use (sel_cap allocated), 1 = selected; NULL = none selected
    int sel_cap;
    int sel_count;       // how many are 1 (0 with sel NULL)
    uint32_t sel_rev;    // bumped on every selection change (tests, the overlay's log); not part of revision
} GpDrawing;

// A keyframe of a layer.
typedef struct GpFrame {
    int frame;           // scene frame; unique in its layer, the layer's frames sorted by it
    uint8_t key_type;    // GpKeyType
    bool select;         // selected in the timeline / Dope Sheet
    GpDrawing* drawing;  // never NULL (an empty drawing is a blank keyframe); one reference owned by the frame
} GpFrame;

typedef struct GpLayer {
    char name[GP_NAME_LEN]; // unique in its GpData ("Layer", "Layer.001")
    bool hide;           // not drawn, not rendered (Blender's hide)
    bool lock;           // can't be drawn on or erased (Blender's lock)
    bool use_onion;      // shows onion skins (Blender's use_onion_skinning, true)
    float opacity;       // 0..1 (1), multiplies every stroke and fill of the layer
    float tint[4];       // Blender's tint_color (rgb, linear) and tint_factor (a, 0): color = mix(color, tint.rgb, tint.a)
    GpFrame* frames;     // frame_count in use, frame_cap allocated; owned by the GpData
    int frame_count, frame_cap;
} GpLayer;

// Blender 4.3's GreasePencilOnionSkinningSettings (its defaults in gp_data_init).
typedef struct GpOnion {
    uint8_t mode;        // GpOnionMode (Keyframes)
    int before, after;   // how many (1, 1)
    float opacity;       // 0.5
    bool use_fade;       // farther ghosts fainter (true)
    bool use_colors;     // ghosts take color_before / color_after (Blender's use_onion_skinning custom colors, true)
    float color_before[3]; // linear (0.145098, 0.419608, 0.137255)
    float color_after[3];  // linear (0.125490, 0.082353, 0.529412)
    uint8_t key_filter;  // bit per GpKeyType shown as a ghost (all: (1 << GP_KEY_COUNT) - 1)
} GpOnion;

// A Grease Pencil data slot (Scene.gpencils).
typedef struct GpData {
    bool used;
    int refcount;        // objects using the slot
    uint32_t uid;        // runtime key of the GPU caches (gpencil_gpu.h); gp_data_copy keeps it (undo), duplicates get gp_new_uid
    GpLayer* layers;     // layer_count in use, bottom first (drawn in this order); owned
    int layer_count, layer_cap;
    int layer_active;    // where strokes go, -1 only with no layers
    GpOnion onion;
    uint8_t depth_order; // GpDepthOrder
    bool in_front;       // Blender's object In Front, for the strokes: the viewport draws them over the scene's meshes
                         //   (F12 always composes them on top). File: a 4th field "1" on the "gpencil" line, only if set
    uint32_t settings_rev; // bumped on every change of layers' / onion settings (hide, opacity, tint, order...). NOT in
                           //   the GPU key: what changes the geometry is hashed itself (gp_build_key)
} GpData;

// --- Slots and lifetime ------------------------------------------------------------------------------------------------
// Blender's defaults into a zeroed slot: one layer "Layer" (opacity 1, onion on), no frames, the onion settings above,
// 2D Layers; used = true, refcount 0, a new uid. False without memory (the slot stays unused, zeroed).
bool gp_data_init(GpData* g);
// Releases every drawing of every frame, frees the arrays and zeroes the slot (used = false). NULL-safe.
void gp_data_free(GpData* g);
// dst (zeroed / freed) becomes a copy of src: layers and frames copied, drawings SHARED (refcount + 1 each). The uid and
// refcount are copied too (undo); a duplicate sets dst->uid = gp_new_uid() and its own refcount. False without memory
// (dst zeroed, nothing retained).
bool gp_data_copy(GpData* dst, const GpData* src);
uint32_t gp_new_uid(void);
uint64_t gp_new_revision(void); // main thread

GpDrawing* gp_drawing_new(void);                    // empty, refcount 1, a new revision; NULL without memory
void gp_drawing_retain(GpDrawing* d);               // refcount + 1 (NULL-safe)
void gp_drawing_release(GpDrawing* d);              // refcount - 1; at 0 its blocks are released and it is freed (NULL-safe)
// A copy of the header (refcount 1, a new revision): the block array copied, every block SHARED (refcount + 1). O(blocks),
// no point copied. NULL without memory (nothing retained).
GpDrawing* gp_drawing_clone(const GpDrawing* d);
// Copy on write: the frame's drawing made exclusive (cloned when shared: the frame's reference moves to the clone) and
// its revision renewed. Call before ANY change of the drawing (the block-level writers below then clone only the blocks
// they touch). NULL without memory (the frame keeps its drawing, unchanged).
GpDrawing* gp_frame_drawing_mutable(GpFrame* f);
// Block b of an EXCLUSIVE drawing (refcount 1) made exclusive: cloned when shared (the entry's reference moves to the
// clone, allocated to its size), its revision renewed, its caches dropped. NULL without memory (unchanged).
GpBlock* gp_drawing_block_mutable(GpDrawing* d, int b);
// The block holding the drawing's stroke k and k's index in it (*local); -1 for a bad k. O(log blocks).
int gp_drawing_block_of(const GpDrawing* d, int k, int* local);
// Stroke k of the drawing and its points (*pts, may be NULL): read only. NULL for a bad k.
const GpStroke* gp_drawing_stroke(const GpDrawing* d, int k, const GpPoint** pts);
// The same for writing (settings or points; never count or first): d exclusive; its block made mutable first
// (gp_drawing_block_mutable). NULL for a bad k or without memory (nothing changed).
GpStroke* gp_drawing_stroke_mut(GpDrawing* d, int k, GpPoint** pts);
// Bytes held by every live block (strokes, points, caches; capacities), kept as they are allocated and freed (main
// thread). Plus counters for the tests and the bench.
size_t gp_block_memory(void);
int gp_debug_live_drawings(void);
int gp_debug_live_blocks(void);
int64_t gp_debug_point_cap(void);                   // sum of point_cap over the live blocks (bench: undo memory / P)

// --- Layers ------------------------------------------------------------------------------------------------------------
// A new layer above the active one, made active (name made unique; NULL: "Layer"). Index, -1 without memory.
int gp_layer_add(GpData* g, const char* name);
void gp_layer_remove(GpData* g, int layer);         // its frames' drawings released; the active one moves down
bool gp_layer_move(GpData* g, int layer, int dir);  // dir -1 down, +1 up; false at the end
void gp_layer_rename(GpData* g, int layer, const char* name); // unique among the layers (".001")
// Every change of a layer's or the onion's settings made from outside (UI, scripts) calls this (settings_rev).
static inline void gp_settings_changed(GpData* g) { g->settings_rev++; }

// --- Keyframes -----------------------------------------------------------------------------------------------------------
int gp_layer_frame_find(const GpLayer* l, int frame); // the keyframe exactly on frame, -1
// The keyframe shown at scene frame: the last one at or before it; -1 before the first (or none).
int gp_layer_frame_at(const GpLayer* l, int frame);
// A keyframe at frame (Blender's Insert Blank Keyframe / Duplicate when copy_from is given: its drawing is SHARED, copy
// on write). The existing keyframe is returned unchanged when there is one. Index (the array may move), -1 without memory.
int gp_layer_frame_insert(GpLayer* l, int frame, int key_type, GpDrawing* copy_from);
void gp_layer_frame_remove(GpLayer* l, int index);  // its drawing released
// Moves the selected keyframes by delta frames (the timeline's G); a moved keyframe landing on an unselected one replaces
// it (Blender). Returns how many moved.
int gp_layer_frames_move_selected(GpLayer* l, int delta);
int gp_layer_frames_delete_selected(GpLayer* l);     // the timeline's X; how many went
// The frame a new stroke goes to (Blender 4.3's ensure_active_keyframe): none at or before scene_frame -> a blank
// keyframe at scene_frame; autokey and the shown keyframe is on another frame -> a new keyframe at scene_frame, blank or
// (additive) sharing the shown drawing; else the shown keyframe. -1: no active layer, a locked or hidden layer
// (the caller says why: gp_draw_refusal) or without memory. *inserted (may be NULL): a keyframe was made.
int gp_frame_for_drawing(GpData* g, int scene_frame, bool autokey, bool additive, bool* inserted);

// --- Strokes (on a drawing made mutable first: refcount 1) -----------------------------------------------------------------
// Appends a stroke (pts copied; caps round, softness 0, fill_opacity 1) to the last block when it is in the soft limits
// (made mutable: a shared last block is cloned, <= GP_BLOCK_POINTS points copied), else to a new block. The other blocks
// are untouched (their caches and GPU data stay). The drawing's stroke index, -1 without memory (drawing unchanged).
int gp_drawing_add_stroke(GpDrawing* d, const GpPoint* pts, int n, int mat, bool cyclic);
void gp_drawing_remove_stroke(GpDrawing* d, int stroke); // its block made mutable (a block left empty is dropped)
// Stroke k replaced, in place (draw order kept, same block), by `pieces` OPEN strokes of counts[i] points taken one after
// the other from pts, each with k's mat, caps, softness and fill_opacity (the Point eraser). pieces 0 removes k. Returns
// pieces, -1 without memory (unchanged).
int gp_drawing_replace_stroke(GpDrawing* d, int k, const GpPoint* pts, const int* counts, int pieces);

// --- Onda 4 (gpencil_edit.h, gpencil_interp.h, gpencil_timeline.h): writers the new tools need ----------------------------
// Every content writer above and below keeps GpDrawing.sel in step when it is not NULL (M1): add / append push a 0,
// remove drops the entry, replace gives each piece the replaced stroke's flag (0 pieces: dropped); sel_count follows.
// Slice M1 changes gp_drawing_clone and gp_frame_drawing_mutable to copy sel / sel_count / sel_rev with the header.
//
// Appends a stroke like `like` (its mat, cyclic, caps, softness and fill_opacity; first / count ignored) with n points
// from pts, by gp_drawing_add_stroke's rules (last block when in the soft limits, else a new one). Duplicate, paste,
// interpolate. The drawing's stroke index, -1 without memory (unchanged).
int gp_drawing_append_stroke(GpDrawing* d, const GpStroke* like, const GpPoint* pts, int n);
// Removes every stroke k with drop[k] != 0 (drop: stroke_count bytes, the caller's) in ONE pass: each block with a
// dropped stroke made mutable once and compacted (a block left empty goes), the others untouched (caches and GPU data
// kept). Delete in Edit Mode, the box eraser's Stroke mode. Returns how many went, -1 without memory (unchanged).
// O(points of the touched blocks + blocks).
int gp_drawing_remove_strokes(GpDrawing* d, const uint8_t* drop);
// The selection (Edit Mode, whole strokes). Main thread.
// The frame's drawing header made exclusive for a SELECTION change only: when shared, a header clone that KEEPS the
// revision (same blocks = same content: the GPU's draw list and the layer pass are not remade) and copies sel; the
// frame's reference moves to it. Never call it before a content change (that is gp_frame_drawing_mutable). NULL without
// memory (unchanged).
GpDrawing* gp_frame_drawing_sel_mutable(GpFrame* f);
// d exclusive (refcount 1). sel made on the first selection (stroke_count bytes); sel_rev + 1 when the flag changes.
// False only without memory (nothing changed).
bool gp_drawing_sel_set(GpDrawing* d, int k, bool on);
void gp_drawing_sel_clear(GpDrawing* d);            // d exclusive: every flag 0 (sel_rev + 1 when any was set)
static inline bool gp_drawing_sel_get(const GpDrawing* d, int k) {
    return d && d->sel && k >= 0 && k < d->stroke_count && d->sel[k];
}

// Fill triangles of block-local stroke `local` (count - 2 triangles; block-local point indices), made on first use:
// ear clipping in the stroke's best-fit plane (Newell normal), as Blender's BLI_polyfill_calc, with a COST CAP: the ring
// steps of the clipping are counted and, past GP_FILL_WORK(count), the rest of the polygon is closed as a fan from the
// current vertex (fill_state GP_FILL_CAPPED). That bounds a self-crossing or collinear outline (O(n^3) before) to O(n^2)
// with a small constant; the even-odd fill of a crossing outline is item 2 of the plan (quality). The build asks only for
// the strokes whose material shows a fill (gpencil_gpu.h). Main thread; the block may be shared (a cache, not content).
// Returns the triangle count (0 below 3 points) with *tris, -1 without memory (*tris NULL, nothing cached).
#define GP_FILL_WORK(n) (2 * (int64_t)(n) * (n) + 4096)
int gp_block_fill(GpBlock* b, int local, const uint32_t** tris);
// Every stroke's fill of every block (tests and the bench only: the build never fills what no material shows). False
// without memory.
bool gp_drawing_fill(GpDrawing* d);
// Object-space boxes, points grown by their radius, made on first use (main thread; const: a cache). False for an empty
// block / a bad stroke or without memory (then the caller must not reject anything by the box).
bool gp_block_bounds(const GpBlock* b, vec3* lo, vec3* hi);
bool gp_block_stroke_bounds(const GpBlock* b, int local, vec3* lo, vec3* hi);

// --- What shows at a frame ---------------------------------------------------------------------------------------------
// The onion ghosts of a layer at scene_frame (never including the shown keyframe): keyframe index, side (-1 before,
// +1 after), the distance rank (1 = nearest) and the alpha factor (opacity, x (1 - (rank - 1) / count) with fade).
// Empty when the layer or the data has onion off. Returns how many (at most cap).
typedef struct GpGhost {
    int frame_index;
    int side, rank;
    float alpha;
} GpGhost;
int gp_onion_ghosts(const GpData* g, int layer, int scene_frame, GpGhost* out, int cap);
// Bounds in object space of what shows at scene_frame (points grown by their radius): the union of the shown blocks'
// boxes (gp_block_bounds), O(blocks) once made. False when nothing shows.
bool gp_data_bounds(const GpData* g, int scene_frame, vec3* lo, vec3* hi);
int gp_data_point_count(const GpData* g, int scene_frame); // points shown (status bar, tests)

// --- Scene (gpencil.c) -------------------------------------------------------------------------------------------------
bool scene_reserve_gpencils(struct Scene* s, int count);
int scene_alloc_gpencil(struct Scene* s);           // a slot with gp_data_init's defaults (refcount 0), -1
GpData* object_gpencil(struct Scene* s, const struct Object* o);  // NULL for other types or a bad slot
const GpData* object_gpencil_c(const struct Scene* s, const struct Object* o);
// Blender's Add > Grease Pencil > Blank at `at` (the 3D cursor): an OBJ_GPENCIL object named "GPencil" with a new slot
// and one material slot holding a Grease Pencil material "Black" (gpencil_material.h; reused when the scene has one by
// that name that is a GP material). Selected and active, Object Mode. Index, -1 without memory (nothing left behind).
int scene_add_gpencil(struct Scene* s, vec3 at);
// Every slot freed (scene_clear).
void gpencil_scene_freed(struct Scene* s);

// --- File (.tlend v106; fileio.c) --------------------------------------------------------------------------------------
// A slot as text: "gpencil <layers> <active> <depth_order>", "gponion ...", then per layer "gplayer ..." and its frames
// "gpframe <frame> <key_type> <strokes> <points>", "gps ..." per stroke, "gpp x y z radius opacity" per point (floats
// with %.9g: exact round trip). Layout in notas-dev/grease-pencil.md. Each frame writes its own drawing (shared drawings
// are written once per frame: they read back as copies, the same content). The blocks are NOT in the file (v106 as is:
// strokes in draw order, "first" implicit): reading appends with gp_drawing_add_stroke, which makes the blocks again.
void gp_data_write_text(FILE* f, const GpData* g);
// Into a slot from scene_alloc_gpencil: its default layer is replaced, the uid kept. False when malformed (the slot then
// holds its defaults again, nothing leaked).
bool gp_data_read_text(FILE* f, GpData* g);

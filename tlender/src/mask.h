// Rotoscoping masks (Blender's Mask datablock, with what Silhouette, Mocha, Nuke's Roto and After Effects add): no UI
// here (also in the tests).
//
// A mask has layers; a layer has splines (Bézier with handles, or uniform cubic B-splines through control points) or,
// for the automatic rotoscoping (roto_auto.h), a matte: an alpha image per frame. Points live in the clip's normalized
// space (0..1 in x and y, y up, the clip's bottom-left at 0, 0), so a mask rasterizes at any size.
//
// Animation, as the roto tools do it: every point has its own keys (position, handles, feather). "Key the shape"
// keys every point of the splines at a frame (Blender's shape keys); "key the points" only the selected ones; a point
// without keys stays where it is. Keys interpolate Linear, Smooth (Catmull-Rom through the neighbors, Mocha's and
// Silhouette's default) or Constant.
//
// Feather: a signed width per point (normalized units of the clip's larger side), interpolated smoothly along the
// curve: positive softens outwards (the curve is 1, the feather edge 0), negative inwards. The layer's falloff shapes
// the gradient (Blender's PROP_* falloffs).
//
// Planar tracking (roto_track.h, Mocha's way): a layer can carry a track, a homography per frame from the layer's
// reference frame to that frame, applied to every point of the layer. Points are stored in the reference frame's
// space; an edit at another frame goes through the inverse.
//
// Layers blend like Blender's (MASK_BLEND_*, the DNA's values), with alpha, invert and Holes (the splines of a layer
// subtract where they overlap, the even-odd rule) or Union (max).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MASK_NAME_LEN 64
#define MASK_PATH_LEN 1024

// Blender's DNA values (DNA_mask_types.h)
typedef enum MaskBlend {
    MASK_BLEND_ADD = 0,
    MASK_BLEND_SUBTRACT = 1,
    MASK_BLEND_LIGHTEN = 2,
    MASK_BLEND_DARKEN = 3,
    MASK_BLEND_MUL = 4,
    MASK_BLEND_REPLACE = 5,
    MASK_BLEND_DIFFERENCE = 6,
    MASK_BLEND_MERGE_ADD = 7,
    MASK_BLEND_MERGE_SUBTRACT = 8,
    MASK_BLEND_COUNT
} MaskBlend;

// Blender's PROP_* falloffs (layer->falloff)
typedef enum MaskFalloff {
    MASK_FALLOFF_SMOOTH = 0,
    MASK_FALLOFF_SPHERE = 1,
    MASK_FALLOFF_ROOT = 2,
    MASK_FALLOFF_SHARP = 3,
    MASK_FALLOFF_LINEAR = 4,
    MASK_FALLOFF_CONSTANT = 5,
    MASK_FALLOFF_INVSQUARE = 7,
} MaskFalloff;

// Blender's HD_* handle types
typedef enum MaskHandle { MASK_HANDLE_FREE = 0, MASK_HANDLE_AUTO = 1, MASK_HANDLE_VECTOR = 2, MASK_HANDLE_ALIGNED = 3 } MaskHandle;
typedef enum MaskSplineType { MASK_SPLINE_BEZIER = 0, MASK_SPLINE_BSPLINE = 1 } MaskSplineType;
typedef enum MaskInterp { MASK_INTERP_SMOOTH = 0, MASK_INTERP_LINEAR = 1, MASK_INTERP_CONSTANT = 2 } MaskInterp;
typedef enum MaskLayerKind { MASK_LAYER_SPLINES = 0, MASK_LAYER_MATTE = 1 } MaskLayerKind;

// Selection bits of a point
enum { MASK_SEL_POINT = 1, MASK_SEL_H1 = 2, MASK_SEL_H2 = 4 };

// The animated values of a point: position, the two handles (absolute), the feather width.
typedef struct MaskPointValue {
    float co[2], h1[2], h2[2];
    float feather;
} MaskPointValue;

typedef struct MaskPointKey {
    int frame;
    uint8_t interp; // MaskInterp of the segment that starts here
    MaskPointValue v;
} MaskPointKey;

typedef struct MaskPoint {
    MaskPointValue v; // the value without keys (and what an edit writes: keyed when the point has keys at the frame)
    uint8_t handle;   // MaskHandle
    uint8_t select;   // MASK_SEL_*
    int key_count, key_cap;
    MaskPointKey* keys; // by frame
} MaskPoint;

typedef struct MaskSpline {
    int type;        // MaskSplineType
    bool cyclic;     // closed (open splines rasterize as strokes)
    bool fill;       // closed splines: filled (else only the feather band)
    int resolution;  // 0: adaptive (a quarter of a pixel); else segments per span
    float stroke;    // open splines: the stroke's half width at feather 0 (normalized)
    int point_count, point_cap;
    MaskPoint* points;
} MaskSpline;

// A homography per frame (row major 3x3, reference frame's clip pixels -> that frame's clip pixels).
typedef struct MaskTrack {
    int first, count; // frames first .. first + count - 1
    float (*h)[9];
    uint8_t* valid;   // tracked frames
    int ref_frame;    // the frame whose space the points are stored in
    bool enabled;
} MaskTrack;

// An automatic matte: one compressed alpha per frame (reference counted: undo shares them). 8 bits (the segmentation)
// or 16 bits (the key's continuous alpha from the matting, roto_matte.h: hair and soft edges without banding).
typedef struct MaskMatteFrame {
    volatile int32_t refs;
    int width, height; // the matte's resolution (the clip's)
    int bits;          // 8 or 16
    size_t len;        // compressed bytes
    uint8_t data[];
} MaskMatteFrame;

// What the user gave the automatic rotoscoping at a frame (kept so a run can be repeated). The points are pins: circles
// that include (label 1) or exclude (label 0) everything inside them, each with its radius (v103; 0: the default).
typedef struct MaskSeed {
    int frame;
    float box[4];      // x0 y0 x1 y1 normalized (box[2] <= box[0]: none)
    int count;         // points
    float (*pts)[3];   // x, y normalized, label (1 foreground, 0 background)
    float* radius;     // per point: the pin's radius in units of the clip's larger side (NULL or 0: the default)
} MaskSeed;
// A pin's radius at its default (units of the clip's larger side: 1.2%, the clicks before v103).
#define MASK_PIN_RADIUS_DEFAULT 0.012f
// A seed point's radius (normalized), the default when it has none.
float mask_seed_radius(const MaskSeed* s, int i);

typedef struct MaskMatte {
    int first, count;
    MaskMatteFrame** frames; // NULL: no matte at that frame
    int seed_count;
    MaskSeed* seeds;
} MaskMatte;

typedef struct MaskLayer {
    char name[MASK_NAME_LEN];
    int kind;          // MaskLayerKind
    float alpha;       // 0..1
    int blend;         // MaskBlend
    int falloff;       // MaskFalloff
    bool invert, holes, hide, hide_render, locked;
    float color[3];    // the editor's overlay color
    int spline_count, spline_cap;
    MaskSpline* splines;
    int active_spline;
    MaskTrack track;
    MaskMatte matte;
} MaskLayer;

typedef struct Mask {
    char name[MASK_NAME_LEN];
    char clip[MASK_PATH_LEN]; // the scene image the mask is drawn over (a movie, a sequence, a still); "" none
    int width, height;        // the clip's size (the mask's aspect and pixel space)
    int frame_start, frame_end;
    int layer_count, layer_cap;
    MaskLayer* layers;
    int active_layer;
    uint32_t revision;        // bumped by mask_touch (caches downstream)
} Mask;

typedef struct MaskSet {
    int count, cap;
    Mask* masks;
    int active;
} MaskSet;

// --- Datablocks --------------------------------------------------------------------------------------------------------
void mask_set_init(MaskSet* s);
void mask_set_free(MaskSet* s);
bool mask_set_copy(MaskSet* dst, const MaskSet* src); // deep (matte frames shared)
int mask_set_add(MaskSet* s, const char* name);         // a new mask with one layer (unique name), its index; -1
void mask_set_remove(MaskSet* s, int index);
int mask_set_find(const MaskSet* s, const char* name);
bool mask_set_rename(MaskSet* s, int index, const char* name); // unique ".001" names
Mask* mask_set_active(MaskSet* s);

void mask_init(Mask* m, const char* name);
void mask_free(Mask* m);
bool mask_copy(Mask* dst, const Mask* src);
void mask_touch(Mask* m); // after an edit
int mask_add_layer(Mask* m, const char* name, int kind); // index, -1
void mask_remove_layer(Mask* m, int index);
void mask_move_layer(Mask* m, int index, int to);
void mask_layer_defaults(MaskLayer* l);
void mask_layer_free(MaskLayer* l);
bool mask_layer_copy(MaskLayer* dst, const MaskLayer* src);
int mask_layer_add_spline(MaskLayer* l, int type); // index, -1
void mask_layer_remove_spline(MaskLayer* l, int index);
int mask_spline_add_point(MaskSpline* sp, int at, const MaskPointValue* v, int handle); // at -1: the end
void mask_spline_remove_point(MaskSpline* sp, int index);
bool mask_spline_copy(MaskSpline* dst, const MaskSpline* src);
void mask_spline_free(MaskSpline* sp);
// Aspect of the mask's normalized space: width / height of the clip (1 without one).
float mask_aspect(const Mask* m);

// --- Animation ---------------------------------------------------------------------------------------------------------
// The point's values at a frame (its keys interpolated; neighbors' keys give the Smooth tangents).
void mask_point_eval(const MaskPoint* p, float frame, MaskPointValue* out);
// Keys the point's current values (v) at frame (replacing a key there).
void mask_point_key(MaskPoint* p, int frame, int interp);
bool mask_point_unkey(MaskPoint* p, int frame); // true when a key was there
bool mask_point_has_key(const MaskPoint* p, int frame);
// Sets the point's editable values for frame: written to v and, when the point has keys, keyed at frame (autokey of
// an animated point, like the roto tools).
void mask_point_set(MaskPoint* p, int frame, const MaskPointValue* v);
// Keys every point of the layer's splines at frame with its value there (the shape key); selected_only: only the
// points with MASK_SEL_POINT. Returns the points keyed.
int mask_layer_key(MaskLayer* l, int frame, bool selected_only, int interp);
int mask_layer_unkey(MaskLayer* l, int frame, bool selected_only);
// The frames where the layer has keys (sorted, unique), how many (up to cap).
int mask_layer_key_frames(const MaskLayer* l, int* out, int cap);
// Recomputes Auto / Vector handles of a spline's points at their current values (v) and keys.
void mask_spline_calc_handles(MaskSpline* sp);
// Auto handles of evaluated values (n points, cyclic or not), Blender's calchandleNurb-like (1/3 of the chord).
void mask_values_calc_handles(MaskPointValue* v, const uint8_t* handle, int n, bool cyclic);

// --- Tracks ------------------------------------------------------------------------------------------------------------
void mask_track_clear(MaskTrack* t);
bool mask_track_set(MaskTrack* t, int frame, const float h[9]); // grows the range
bool mask_track_get(const MaskTrack* t, int frame, float h[9]); // false when not tracked (h = identity)
// The homography at a (fractional) frame: nearest tracked frames, interpolated element-wise between neighbors and the
// held ends (identity without a track or disabled).
void mask_track_eval(const MaskTrack* t, float frame, float h[9]);
void mat3_identity(float h[9]);
void mat3_mul(const float a[9], const float b[9], float out[9]);
bool mat3_inverse(const float a[9], float out[9]);
void mat3_apply(const float h[9], float x, float y, float* ox, float* oy);

// --- Evaluation --------------------------------------------------------------------------------------------------------
// A spline's points at a frame, in clip pixels (y up), the layer's track applied: n values (malloc'd, caller frees).
MaskPointValue* mask_spline_eval(const Mask* m, const MaskLayer* l, const MaskSpline* sp, float frame, int* n);
// Clip pixels <-> normalized
void mask_to_pixels(const Mask* m, float nx, float ny, float* px, float* py);
void mask_from_pixels(const Mask* m, float px, float py, float* nx, float* ny);
// The feather scale: normalized feather units -> clip pixels (the clip's larger side).
float mask_feather_scale(const Mask* m);
// Flattens a spline at a frame into a polyline in clip pixels: xy (2 per sample) and the feather (pixels) per sample.
// tol: flatness in pixels. Returns samples (malloc'd arrays, caller frees), 0 for none.
int mask_spline_flatten(const Mask* m, const MaskLayer* l, const MaskSpline* sp, float frame, float tol, float** xy,
                        float** feather);
uint64_t mask_hash(const Mask* m, float frame); // what the raster depends on

// --- Rasterization (mask_raster.c) -------------------------------------------------------------------------------------
typedef struct MaskRasterOptions {
    int width, height;     // output size (the mask's normalized space maps onto it, stretched)
    float frame;
    bool feather;          // feathers on (Blender's Mask node "Feather")
    bool motion_blur;      // average of samples over the shutter
    int samples;           // motion blur samples (2..64)
    float shutter;         // frames
    bool render;           // hide_render instead of hide
    int only_layer;        // >= 0: that layer alone (blended over 0, alpha 1, normal)
} MaskRasterOptions;
void mask_raster_options_default(MaskRasterOptions* o, int w, int h, float frame);
// The mask's value per pixel (w * h floats, row 0 at the bottom, 0..1). False without memory.
bool mask_rasterize(const Mask* m, const MaskRasterOptions* o, float* out);
// One layer's raw value (before alpha / invert / blend).
bool mask_rasterize_layer(const Mask* m, int layer, float frame, int w, int h, bool feather, float* out);

// --- Mattes ------------------------------------------------------------------------------------------------------------
// Stores an 8-bit alpha (w * h, row 0 at the bottom) as the layer's matte at frame (compressed).
bool mask_matte_set(MaskLayer* l, int frame, const uint8_t* alpha, int w, int h);
// The same with a 16-bit alpha (0..65535): the continuous alpha of the matting.
bool mask_matte_set16(MaskLayer* l, int frame, const uint16_t* alpha, int w, int h);
// The matte at frame decompressed (malloc'd), NULL without one; a 16-bit matte is rounded to 8 bits.
uint8_t* mask_matte_get(const MaskLayer* l, int frame, int* w, int* h);
// The matte at frame as 16 bits (an 8-bit one widened exactly: v * 257), malloc'd, NULL without one.
uint16_t* mask_matte_get16(const MaskLayer* l, int frame, int* w, int* h);
int mask_matte_bits(const MaskLayer* l, int frame); // 8, 16, 0 without a matte
bool mask_matte_has(const MaskLayer* l, int frame);
void mask_matte_clear(MaskMatte* mt);
void mask_matte_frame_release(MaskMatteFrame* f);
int mask_matte_frames(const MaskLayer* l); // frames with a matte
// The compressed matte of a frame taken out of a layer (the caller owns it; the layer keeps no matte there), NULL
// without one; and a compressed matte put into a layer (replacing the one there; the layer owns it, freed on failure).
// The automatic roto's thread makes its frames in a layer of its own and the main thread moves them in (roto_auto.h).
MaskMatteFrame* mask_matte_take(MaskLayer* l, int frame);
bool mask_matte_put(MaskLayer* l, int frame, MaskMatteFrame* f);
void mask_seed_set(MaskLayer* l, const MaskSeed* s); // replaces the seed of s->frame
const MaskSeed* mask_seed_get(const MaskLayer* l, int frame);
void mask_seed_free(MaskSeed* s);

// --- Files (mask_io.c) -------------------------------------------------------------------------------------------------
#include <stdio.h>
// .tlend v81: the block "masks <count> <active>" + per mask "mk ...", "mkclip <path>", per layer "ml ...", "mlname",
// "mltrack" + "mt" lines, "mlseed" (v103: + "mlpins" with the pins' radii), per spline "ms ...", per point "mp ..." +
// "mk..." keys. The mattes go to a sidecar "<file>.tlroto" (binary, compressed; TLROTO2 since v103: 8 or 16 bits per
// frame, TLROTO1 files still read).
void mask_save_tlend(FILE* f, const MaskSet* s);
// line holds "masks ..."; reads the block. False on a malformed block.
bool mask_load_tlend(FILE* f, char** line, size_t* cap, MaskSet* s);
bool mask_save_mattes(const MaskSet* s, const char* tlend_path, char* err, size_t err_cap); // nothing to write: deletes
bool mask_load_mattes(MaskSet* s, const char* tlend_path); // a missing sidecar is fine
// Exports a mask as images, one per frame (first..last): path with '#' for the frame ("//" not resolved here),
// format IMF_PNG (8 / 16-bit grey) or IMF_OPEN_EXR (float). Returns frames written, -1 with err.
// A frame's file of an export path: the last run of '#' becomes the zero-padded frame (no '#': 4 digits appended).
void mask_frame_path(const char* path, int frame, char* out, size_t cap);
int mask_export_images(const Mask* m, const MaskRasterOptions* base, int first, int last, const char* path, int format,
                       int depth, char* err, size_t err_cap);

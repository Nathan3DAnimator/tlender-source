// The texturing's compositor on the CPU (texpaint.h): the layer stack of each channel becomes a program
// (kernel/texpaint_kernel.h's TKO_* ops, the same that texcomp.comp runs on the GPU) over a table of planes. What the
// program cannot do per texel is made here first, as derived planes cached by a key of their inputs: fills with an
// image or a procedural (any projection), generators (texgen.h, from the mesh maps), filters (texgen.h, on the stack
// below them), color selections (the ID map). The composite of a channel is a plane per set, made block by block in
// parallel and cached by the program's hash; the render, the exporters and the image cache read it.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "texgeom.h"
#include "texpaint.h"

struct Scene;
struct Mesh;

typedef struct TexProgram {
    uint32_t* ops;          // TKO_OP_WORDS per op, TKO_END at the end
    int words, cap;
    const TexPlane** planes; // the table the ops index
    int plane_count, plane_cap;
    int kind;               // TexChannelKind
    uint64_t hash;          // the ops, the planes and their revisions
} TexProgram;

typedef struct TexRuntime TexRuntime;
TexRuntime* texcomp_runtime(TexPaintData* d); // made on first use
void texcomp_runtime_free(TexRuntime* rt);
// Drops the caches of layers, effects and sets that no longer exist (after undo, deletes).
void texcomp_gc(struct Scene* s);
// Statistics: derived planes cached, composites cached, their bytes.
void texcomp_stats(struct Scene* s, int* derived, int* results, size_t* bytes);

// The mesh the project paints (the object's evaluated mesh, render data current), NULL.
const struct Mesh* texcomp_mesh(struct Scene* s, const TexProject* p, int* object);
// The set's position map (cached, rebuilt when the mesh, its UVs or the set's size change). NULL without UVs.
TexPosMap* texcomp_posmap(struct Scene* s, TexProject* p, TexSet* t);
// The maps generators read for a tile: the baked ones (TexSet.maps) or, when nothing was baked, the geometry maps
// (position, object normal, coverage) at up to 1024 texels. NULL without them.
const MeshMapSet* texcomp_maps(struct Scene* s, TexProject* p, TexSet* t, int tile, int* w, int* h);

void texprogram_init(TexProgram* pr);
void texprogram_free(TexProgram* pr);
// The program of channel ch (derived planes made / brought up to date first). False without memory.
bool texcomp_program(struct Scene* s, TexProject* p, TexSet* t, int ch, TexProgram* out);
// The program of the active layer's mask alone (the mask view): the value is the mask (white over black).
bool texcomp_mask_program(struct Scene* s, TexProject* p, TexSet* t, int layer, TexProgram* out);

// Runs a program for one texel on the CPU (value rgb, alpha).
void texcomp_run_texel(const TexProgram* pr, int tile, int x, int y, float out[4]);
// The composite of channel ch, a plane with the value in rgb (RGBA8 for 8-bit channels, else RGBA16F); cached.
// TCH_NORMAL: the normal channel alone (texcomp_normal_final adds the height). NULL without memory.
const TexPlane* texcomp_channel(struct Scene* s, TexProject* p, TexSet* t, int ch);
// The normal channel with the height channel's detail (height -> normal times TexSet.height_strength, combined).
const TexPlane* texcomp_normal_final(struct Scene* s, TexProject* p, TexSet* t);
// A tile of a channel as RGBA8, top row first (the image cache; TCH_NORMAL is the final normal). malloc'd.
uint8_t* texcomp_channel_rgba8(struct Scene* s, TexProject* p, TexSet* t, int ch, int tile, int* w, int* h);
// A tile of a channel as floats (channels 1 or 3, row 0 the bottom; the exporter). False without memory.
bool texcomp_channel_float(struct Scene* s, TexProject* p, TexSet* t, int ch, int tile, TexImage* out);
// Composites `program` into a dense float image of the set's size (4 channels, row 0 the bottom): filters' inputs.
bool texcomp_run_dense(const TexProgram* pr, int width, int height, int tile, float* out);

// Time of the last channel composite (ms) and how many blocks it computed / found constant (bench).
extern double texcomp_last_ms;
extern int texcomp_last_blocks, texcomp_last_const_blocks;

// The plane a fill (not in the stack: the brush's material, the shelf's previews) gives channel ch, cached under the
// pseudo effect uid `uid` (one per user). NULL for a uniform or empty source.
const TexPlane* texcomp_fill_plane(struct Scene* s, TexProject* p, TexSet* t, const TexFill* fill, uint32_t uid, int ch);
// While a stroke runs the derived planes (filters, generators, fills of images and procedurals) keep their last result
// even if their inputs changed (they are made again after the stroke): set by the app around strokes.
extern bool texcomp_freeze_derived;

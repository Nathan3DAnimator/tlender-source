// Pixel storage of the texturing (texpaint.h): planes made of square blocks of TEX_BLOCK x TEX_BLOCK texels, allocated
// only where something was painted or generated (an empty block reads as the plane's default value). Blocks are
// reference counted and copied on write: copying a plane (an undo step, a duplicated layer) shares every block, and the
// first write to a shared block makes it the plane's own. Pure CPU data, also in the tests; the GPU keeps a mirror of
// the blocks it reads (texgpu.c: each block remembers its slot in the device's pool and the version uploaded there).
//
// Texels are stored in 32-bit words, in the formats of TexPlaneFormat (kernel/texpaint_kernel.h decodes them the same
// way on the CPU and in the compute shaders): a block is TEX_BLOCK_TEXELS texels, row by row, row 0 = the bottom (v 0).
// A plane covers every UV tile of its texture set (tile slices of bw x bh blocks each).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TEX_BLOCK 128
#define TEX_BLOCK_TEXELS (TEX_BLOCK * TEX_BLOCK)
#define TEX_NO_SLOT 0xffffffffu

typedef enum TexPlaneFormat {
    TPF_R8 = 0, // masks
    TPF_RG8,    // a grayscale channel: value + coverage
    TPF_RGBA8,  // a color channel: value + coverage
    TPF_R16F,   // high precision masks, height
    TPF_RG16F,  // grayscale 16-bit channel: value + coverage
    TPF_RGBA16F,
    TPF_R32F,   // the stroke's opacity (runtime)
    TPF_COUNT
} TexPlaneFormat;

int texfmt_bytes(int fmt);       // bytes per texel (1, 2, 4 or 8)
int texfmt_channels(int fmt);    // 1, 2 or 4
size_t texfmt_block_words(int fmt); // 32-bit words of one block

typedef struct TexBlock {
    int32_t refs;
    uint32_t gen;      // bumped on every write (the GPU copy follows it)
    uint32_t gpu_slot; // the device pool's word offset (TEX_NO_SLOT), valid while gpu_dev is the device's id
    uint32_t gpu_gen;  // gen of the copy there
    uint16_t gpu_dev;
    uint8_t fmt;
    uint8_t flags;     // TEXBLOCK_* (runtime)
    uint32_t data[];   // texfmt_block_words(fmt) words
} TexBlock;

enum { TEXBLOCK_GPU_NEWER = 1 }; // the GPU painted it: the words here are stale until read back

typedef struct TexPlane {
    uint8_t fmt;
    int width, height;   // texels of one tile (multiples of TEX_BLOCK)
    int bw, bh, tiles;   // blocks across and down, tile slices
    TexBlock** blocks;   // bw * bh * tiles, tile-major then row-major; NULL = the default value
    float def[4];        // the value of an empty block (decoded)
    uint32_t revision;   // bumped on every change (the composite caches and the GPU mirror follow it)
} TexPlane;

TexPlane* texplane_create(int fmt, int width, int height, int tiles, const float def[4]);
void texplane_free(TexPlane* p);
TexPlane* texplane_copy(const TexPlane* p); // shares the blocks (NULL without memory)
void texplane_clear(TexPlane* p);           // every block back to the default
void texplane_set_default(TexPlane* p, const float def[4]);
static inline int texplane_block_index(const TexPlane* p, int tile, int bx, int by) {
    return (tile * p->bh + by) * p->bw + bx;
}
static inline const TexBlock* texplane_block(const TexPlane* p, int tile, int bx, int by) {
    return p->blocks[texplane_block_index(p, tile, bx, by)];
}
// The block for writing: made (filled with the default) when empty, copied when shared. NULL without memory.
TexBlock* texplane_block_write(TexPlane* p, int tile, int bx, int by);
void texplane_block_drop(TexPlane* p, int tile, int bx, int by); // back to the default

// Texel access (decoded to floats; slow paths: tests, the CPU compositor uses texstore_fetch on blocks).
void texplane_fetch(const TexPlane* p, int tile, int x, int y, float out[4]);
bool texplane_store(TexPlane* p, int tile, int x, int y, const float v[4]);
void texblock_fetch(const TexBlock* b, int fmt, int i, float out[4]); // i: texel index in the block (b NULL: not here)
void texblock_store(TexBlock* b, int fmt, int i, const float v[4]);
void texblock_fill(TexBlock* b, int fmt, const float v[4]);
// Whole tile slice to / from floats (channels 4 per texel, row 0 the bottom): import, caches, tests. Blocks that come out
// equal to the default everywhere are dropped by texplane_write_dense.
bool texplane_read_dense(const TexPlane* p, int tile, float* out);
bool texplane_write_dense(TexPlane* p, int tile, const float* in);

size_t texplane_bytes(const TexPlane* p, bool own_only); // memory of the allocated blocks (own_only: refs == 1)
int texplane_block_count(const TexPlane* p);              // allocated blocks

// Releasing the last reference of a block that had a GPU slot puts the slot here, for the device to reuse
// (texgpu.c takes them every frame). Main thread.
typedef struct TexDeadSlot { uint16_t dev; uint8_t fmt; uint32_t slot; } TexDeadSlot;
int texstore_take_dead(TexDeadSlot* out, int cap);
// Counters (bench and the status bar): blocks alive and their bytes.
void texstore_stats(int64_t* blocks, int64_t* bytes);

// Half floats (IEEE 754 binary16, round to nearest even).
uint16_t tex_f32_to_f16(float f);
float tex_f16_to_f32(uint16_t h);

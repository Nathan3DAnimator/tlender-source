// Block-sparse texel planes with copy-on-write blocks (texstore.h).
#include "texstore.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define TK_BASE_T const uint32_t*
#define TK_WORD(base, i) ((base)[i])
#define TK_SAMPLE(plane, x, y, tile) tk4(0.0f, 0.0f, 0.0f, 0.0f)
#define TK_OP(i) 0u
#include "kernel/texpaint_kernel.h"

// A plane's revision is unique among all the planes the program ever had (never 1, 2, 3 per plane): the caches key by
// a plane's address and revision (texcomp.c's program_hash), and a plane made again often comes back at the address
// of the one just freed; starting at 1 again, the cache took it for the old texels and returned the stale result
// (test_texsubstance.c failed that way in the full suite, with the heap in another state than when it runs alone).
#include "platform.h"
static volatile int32_t g_plane_rev;
static uint32_t plane_rev(void) {
    uint32_t r = (uint32_t)tl_atomic_add(&g_plane_rev, 1);
    return r ? r : (uint32_t)tl_atomic_add(&g_plane_rev, 1);
}

static const int FMT_BYTES[TPF_COUNT] = { 1, 2, 4, 2, 4, 8, 4 };
static const int FMT_CHANNELS[TPF_COUNT] = { 1, 2, 4, 1, 2, 4, 1 };

int texfmt_bytes(int fmt) { return fmt >= 0 && fmt < TPF_COUNT ? FMT_BYTES[fmt] : 4; }
int texfmt_channels(int fmt) { return fmt >= 0 && fmt < TPF_COUNT ? FMT_CHANNELS[fmt] : 4; }
size_t texfmt_block_words(int fmt) { return (size_t)TEX_BLOCK_TEXELS * (size_t)texfmt_bytes(fmt) / 4; }

// --- Half floats ---

uint16_t tex_f32_to_f16(float f) {
    uint32_t x;
    memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000u;
    int32_t e = (int32_t)((x >> 23) & 0xff) - 127 + 15;
    uint32_t m = x & 0x7fffffu;
    if (((x >> 23) & 0xff) == 0xff) return (uint16_t)(sign | 0x7c00u | (m ? 0x200u : 0u));
    if (e >= 31) return (uint16_t)(sign | 0x7bffu); // the largest half instead of infinity
    if (e <= 0) {
        if (e < -10) return (uint16_t)sign;
        m |= 0x800000u;
        uint32_t shift = (uint32_t)(14 - e);
        uint32_t half = m >> shift, rem = m & ((1u << shift) - 1u), mid = 1u << (shift - 1);
        if (rem > mid || (rem == mid && (half & 1u))) half++;
        return (uint16_t)(sign | half);
    }
    uint32_t half = sign | ((uint32_t)e << 10) | (m >> 13);
    uint32_t rem = m & 0x1fffu;
    if (rem > 0x1000u || (rem == 0x1000u && (half & 1u))) half++;
    return (uint16_t)half;
}

float tex_f16_to_f32(uint16_t h) { return tk_half(h, 0); }

// --- Dead GPU slots and counters ---

static TexDeadSlot* g_dead;
static int g_dead_count, g_dead_cap;
static int64_t g_blocks, g_bytes;

int texstore_take_dead(TexDeadSlot* out, int cap) {
    int n = g_dead_count < cap ? g_dead_count : cap;
    memcpy(out, g_dead + (g_dead_count - n), sizeof *out * (size_t)n);
    g_dead_count -= n;
    return n;
}

void texstore_stats(int64_t* blocks, int64_t* bytes) {
    if (blocks) *blocks = g_blocks;
    if (bytes) *bytes = g_bytes;
}

static TexBlock* block_new(int fmt) {
    size_t words = texfmt_block_words(fmt);
    TexBlock* b = malloc(sizeof(TexBlock) + words * 4);
    if (!b) return NULL;
    b->refs = 1;
    b->gen = 1;
    b->gpu_slot = TEX_NO_SLOT;
    b->gpu_gen = 0;
    b->gpu_dev = 0;
    b->fmt = (uint8_t)fmt;
    b->flags = 0;
    g_blocks++;
    g_bytes += (int64_t)(words * 4);
    return b;
}

static void block_unref(TexBlock* b) {
    if (!b || --b->refs > 0) return;
    if (b->gpu_slot != TEX_NO_SLOT) {
        if (g_dead_count == g_dead_cap) {
            int cap = g_dead_cap ? g_dead_cap * 2 : 256;
            TexDeadSlot* d = realloc(g_dead, sizeof *d * (size_t)cap);
            if (d) {
                g_dead = d;
                g_dead_cap = cap;
            }
        }
        if (g_dead_count < g_dead_cap) g_dead[g_dead_count++] = (TexDeadSlot){ b->gpu_dev, b->fmt, b->gpu_slot };
    }
    g_blocks--;
    g_bytes -= (int64_t)(texfmt_block_words(b->fmt) * 4);
    free(b);
}

// --- Texel encoding ---

void texblock_store(TexBlock* b, int fmt, int i, const float v[4]) {
    uint32_t* w = b->data;
    switch (fmt) {
    case TPF_R8: {
        uint32_t sh = (uint32_t)(i & 3) * 8u;
        w[i >> 2] = (w[i >> 2] & ~(255u << sh)) | (tk_pack_unorm8(v[0]) << sh);
        break;
    }
    case TPF_RG8: {
        uint32_t sh = (uint32_t)(i & 1) * 16u;
        uint32_t px = tk_pack_unorm8(v[0]) | (tk_pack_unorm8(v[3]) << 8);
        w[i >> 1] = (w[i >> 1] & ~(0xffffu << sh)) | (px << sh);
        break;
    }
    case TPF_RGBA8:
        w[i] = tk_pack_unorm8(v[0]) | (tk_pack_unorm8(v[1]) << 8) | (tk_pack_unorm8(v[2]) << 16) |
               (tk_pack_unorm8(v[3]) << 24);
        break;
    case TPF_R16F: {
        uint32_t sh = (uint32_t)(i & 1) * 16u;
        w[i >> 1] = (w[i >> 1] & ~(0xffffu << sh)) | ((uint32_t)tex_f32_to_f16(v[0]) << sh);
        break;
    }
    case TPF_RG16F: w[i] = (uint32_t)tex_f32_to_f16(v[0]) | ((uint32_t)tex_f32_to_f16(v[3]) << 16); break;
    case TPF_RGBA16F:
        w[2 * i] = (uint32_t)tex_f32_to_f16(v[0]) | ((uint32_t)tex_f32_to_f16(v[1]) << 16);
        w[2 * i + 1] = (uint32_t)tex_f32_to_f16(v[2]) | ((uint32_t)tex_f32_to_f16(v[3]) << 16);
        break;
    default: memcpy(&w[i], &v[0], 4); break;
    }
}

void texblock_fetch(const TexBlock* b, int fmt, int i, float out[4]) {
    TK4 t = tk_decode(fmt, b->data, i);
    out[0] = t.x;
    out[1] = t.y;
    out[2] = t.z;
    out[3] = t.w;
}

void texblock_fill(TexBlock* b, int fmt, const float v[4]) {
    // encode one texel's words, then repeat them (every format packs a whole number of texels per word or two)
    TexBlock* probe = b;
    for (int i = 0; i < 4; i++) texblock_store(probe, fmt, i, v);
    size_t words = texfmt_block_words(fmt);
    if (texfmt_bytes(fmt) == 8) {
        uint32_t a = b->data[0], c = b->data[1];
        for (size_t k = 0; k < words; k += 2) {
            b->data[k] = a;
            b->data[k + 1] = c;
        }
    } else {
        uint32_t a = b->data[0];
        for (size_t k = 1; k < words; k++) b->data[k] = a;
    }
    b->gen++;
}

// --- Planes ---

TexPlane* texplane_create(int fmt, int width, int height, int tiles, const float def[4]) {
    if (fmt < 0 || fmt >= TPF_COUNT || width < 1 || height < 1 || tiles < 1) return NULL;
    TexPlane* p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->fmt = (uint8_t)fmt;
    p->width = width;
    p->height = height;
    p->bw = (width + TEX_BLOCK - 1) / TEX_BLOCK;
    p->bh = (height + TEX_BLOCK - 1) / TEX_BLOCK;
    p->tiles = tiles;
    p->blocks = calloc((size_t)p->bw * p->bh * tiles, sizeof *p->blocks);
    if (!p->blocks) {
        free(p);
        return NULL;
    }
    if (def) memcpy(p->def, def, sizeof p->def);
    p->revision = plane_rev();
    return p;
}

void texplane_free(TexPlane* p) {
    if (!p) return;
    int n = p->bw * p->bh * p->tiles;
    for (int i = 0; i < n; i++) block_unref(p->blocks[i]);
    free(p->blocks);
    free(p);
}

TexPlane* texplane_copy(const TexPlane* p) {
    if (!p) return NULL;
    TexPlane* c = malloc(sizeof *c);
    if (!c) return NULL;
    *c = *p;
    int n = p->bw * p->bh * p->tiles;
    c->blocks = malloc(sizeof *c->blocks * (size_t)(n ? n : 1));
    if (!c->blocks) {
        free(c);
        return NULL;
    }
    memcpy(c->blocks, p->blocks, sizeof *c->blocks * (size_t)n);
    for (int i = 0; i < n; i++)
        if (c->blocks[i]) c->blocks[i]->refs++;
    return c;
}

void texplane_clear(TexPlane* p) {
    int n = p->bw * p->bh * p->tiles;
    for (int i = 0; i < n; i++) {
        block_unref(p->blocks[i]);
        p->blocks[i] = NULL;
    }
    p->revision = plane_rev();
}

void texplane_set_default(TexPlane* p, const float def[4]) {
    memcpy(p->def, def, sizeof p->def);
    p->revision = plane_rev();
}

TexBlock* texplane_block_write(TexPlane* p, int tile, int bx, int by) {
    int i = texplane_block_index(p, tile, bx, by);
    TexBlock* b = p->blocks[i];
    if (b && b->refs == 1) {
        b->gen++;
        p->revision = plane_rev();
        return b;
    }
    TexBlock* n = block_new(p->fmt);
    if (!n) return NULL;
    if (b) {
        memcpy(n->data, b->data, texfmt_block_words(p->fmt) * 4);
        b->refs--; // still referenced elsewhere (refs was > 1)
    } else {
        texblock_fill(n, p->fmt, p->def);
    }
    n->gen = 1;
    p->blocks[i] = n;
    p->revision = plane_rev();
    return n;
}

void texplane_block_drop(TexPlane* p, int tile, int bx, int by) {
    int i = texplane_block_index(p, tile, bx, by);
    if (!p->blocks[i]) return;
    block_unref(p->blocks[i]);
    p->blocks[i] = NULL;
    p->revision = plane_rev();
}

void texplane_fetch(const TexPlane* p, int tile, int x, int y, float out[4]) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= p->width) x = p->width - 1;
    if (y >= p->height) y = p->height - 1;
    if (tile < 0 || tile >= p->tiles) tile = 0;
    const TexBlock* b = texplane_block(p, tile, x / TEX_BLOCK, y / TEX_BLOCK);
    if (!b) {
        memcpy(out, p->def, sizeof(float) * 4);
        return;
    }
    texblock_fetch(b, p->fmt, (y % TEX_BLOCK) * TEX_BLOCK + (x % TEX_BLOCK), out);
}

bool texplane_store(TexPlane* p, int tile, int x, int y, const float v[4]) {
    if (x < 0 || y < 0 || x >= p->width || y >= p->height || tile < 0 || tile >= p->tiles) return false;
    TexBlock* b = texplane_block_write(p, tile, x / TEX_BLOCK, y / TEX_BLOCK);
    if (!b) return false;
    texblock_store(b, p->fmt, (y % TEX_BLOCK) * TEX_BLOCK + (x % TEX_BLOCK), v);
    return true;
}

bool texplane_read_dense(const TexPlane* p, int tile, float* out) {
    if (tile < 0 || tile >= p->tiles) return false;
    for (int by = 0; by < p->bh; by++)
        for (int bx = 0; bx < p->bw; bx++) {
            const TexBlock* b = texplane_block(p, tile, bx, by);
            for (int y = 0; y < TEX_BLOCK; y++) {
                int py = by * TEX_BLOCK + y;
                if (py >= p->height) break;
                for (int x = 0; x < TEX_BLOCK; x++) {
                    int px = bx * TEX_BLOCK + x;
                    if (px >= p->width) break;
                    float* o = out + ((size_t)py * p->width + px) * 4;
                    if (b) texblock_fetch(b, p->fmt, y * TEX_BLOCK + x, o);
                    else memcpy(o, p->def, sizeof(float) * 4);
                }
            }
        }
    return true;
}

bool texplane_write_dense(TexPlane* p, int tile, const float* in) {
    if (tile < 0 || tile >= p->tiles) return false;
    for (int by = 0; by < p->bh; by++)
        for (int bx = 0; bx < p->bw; bx++) {
            // a block equal to the default everywhere stays (or becomes) empty
            bool all_def = true;
            for (int y = 0; y < TEX_BLOCK && all_def; y++) {
                int py = by * TEX_BLOCK + y;
                if (py >= p->height) break;
                for (int x = 0; x < TEX_BLOCK; x++) {
                    int px = bx * TEX_BLOCK + x;
                    if (px >= p->width) break;
                    const float* v = in + ((size_t)py * p->width + px) * 4;
                    int nc = texfmt_channels(p->fmt);
                    bool same = fabsf(v[0] - p->def[0]) < 1e-6f;
                    if (nc == 4) same = same && fabsf(v[1] - p->def[1]) < 1e-6f && fabsf(v[2] - p->def[2]) < 1e-6f;
                    if (nc >= 2) same = same && fabsf(v[3] - p->def[3]) < 1e-6f;
                    if (!same) {
                        all_def = false;
                        break;
                    }
                }
            }
            if (all_def) {
                texplane_block_drop(p, tile, bx, by);
                continue;
            }
            TexBlock* b = texplane_block_write(p, tile, bx, by);
            if (!b) return false;
            for (int y = 0; y < TEX_BLOCK; y++) {
                int py = by * TEX_BLOCK + y;
                if (py >= p->height) break;
                for (int x = 0; x < TEX_BLOCK; x++) {
                    int px = bx * TEX_BLOCK + x;
                    if (px >= p->width) break;
                    texblock_store(b, p->fmt, y * TEX_BLOCK + x, in + ((size_t)py * p->width + px) * 4);
                }
            }
        }
    return true;
}

size_t texplane_bytes(const TexPlane* p, bool own_only) {
    if (!p) return 0;
    size_t n = 0, bw = texfmt_block_words(p->fmt) * 4;
    int c = p->bw * p->bh * p->tiles;
    for (int i = 0; i < c; i++)
        if (p->blocks[i] && (!own_only || p->blocks[i]->refs == 1)) n += bw;
    return n;
}

int texplane_block_count(const TexPlane* p) {
    int n = 0, c = p->bw * p->bh * p->tiles;
    for (int i = 0; i < c; i++) n += p->blocks[i] != NULL;
    return n;
}

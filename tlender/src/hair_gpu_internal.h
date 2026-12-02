// hair_gpu.c's state shared with hair_draw.c (the viewport's frames: the renderer's side).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#include "hair.h"
#include "hair_gpu.h"

#define HG_SLOTS 2 // frames in flight

typedef struct DrawPush {
    float mvp[16];
    float n0[4], n1[4], n2[4];
    float color[4];
} DrawPush;

typedef struct HBuf {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceSize size;
    void* map;
} HBuf;

struct HairGpu {
    uint32_t uid;
    uint64_t last_frame;
    HBuf rec, rest, out;
    uint64_t rec_key, rest_key;
    uint32_t rec_count, rest_verts;
    HBuf guides[HG_SLOTS], params[HG_SLOTS], def[HG_SLOTS], cpu_out[HG_SLOTS];
    uint32_t guide_serial[HG_SLOTS];
    uint64_t def_key[HG_SLOTS];
    uint64_t out_key;       // the inputs `out` (or cpu_out) was made from
    bool out_cpu;           // the points come from the CPU (guides only)
    uint32_t out_slot;      // cpu_out's slot in use
    VkDescriptorPool pool;
    VkDescriptorSet cset[HG_SLOTS], dset[HG_SLOTS];
    VkBuffer dset_buf[HG_SLOTS]; // what each draw set points at
    uint32_t drawn;         // strands (with segs) or instances made
    uint32_t segs;
    bool instances;
    uint32_t obj_start[HAIR_MAX_INSTANCE_OBJECTS + 1];
    // Per-strand colors of the material modes (hair_shade_viewport): rgb floats per child (or guide), the draw set's
    // binding 1 (a dummy buffer without them)
    HBuf colors;
    uint64_t colors_key;
    uint32_t colors_count;
    VkBuffer dset_colors[HG_SLOTS];
};

// The inputs of one hair this frame
typedef struct HairIn {
    Hair* h;
    const Mesh* rest;
    const vec3* def;     // CPU deformed vertices, NULL
    VkBuffer def_buf;    // GPU skinned vertices (wins over def), VK_NULL_HANDLE
    uint64_t def_key;
    bool full;           // every child (tests), not the display fraction
    uint32_t limit;      // at most this many strands (the prefix; 0: no limit)
} HairIn;

HairGpu* hg_gpu_get(HairDevice* d, Hair* h);        // made on the first use
HairGpu* hg_gpu_find(HairDevice* d, const Hair* h); // NULL when it has none
// Brings g up to date and records its compute when an input changed. False when the hair can't be shown.
bool hg_gpu_update(HairDevice* d, HairGpu* g, VkCommandBuffer cmd, uint32_t slot, const HairIn* in);
// The per-strand colors (n rgb, key: what they were made from; NULL: none) uploaded when they changed.
void hg_colors_sync(HairDevice* d, HairGpu* g, const float* rgb, uint32_t n, uint64_t key);
void hg_write_set(HairDevice* d, VkDescriptorSet set, uint32_t binding, VkBuffer buf);
uint64_t hg_fnv(uint64_t h, const void* p, size_t n);
// Room for `bytes` of line vertices in this frame's buffer (slot): the mapped pointer, the buffer and its offset.
// The used part starts over at each hair_gpu_prepare. NULL without memory.
void* hg_lines_alloc(HairDevice* d, uint32_t slot, VkDeviceSize bytes, VkBuffer* buf, VkDeviceSize* offset);

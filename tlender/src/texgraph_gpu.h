// The Texture Graph evaluated on the GPU (Vulkan compute; texgraph.h is the CPU's): every node type of the graph (the
// texgen kernels: procedurals, generators with the graph's neutral mesh maps, filters; Uniform color, Blend, Output) as
// compute shaders (shaders/texgraph.comp, texgraph_box.comp, texgraph_poisson.comp) that match the CPU's images.
//
// - Images stay on the GPU as float buffers (the CPU's TexImage layout), taken from a pool and given back; a Uniform
//   color is a constant (no buffer).
// - Each node remembers its image and a hash of what made it (its type, values and the hashes of its inputs, the size
//   and seed): an evaluation only runs the nodes whose hash changed (an animated value redoes that node and the ones
//   after it). Results are kept within a memory budget, the animated nodes' first to go.
// - An Output can be packed into the renderers' texels (KIMG_FORMAT_*: RGBA8 as image.c makes them, or two words of
//   16 bits) in a buffer of its own that the GPU renderers copy from (texgraph_gpu_packed), with no read back to the
//   CPU; the CPU renderers read it back (texgraph_gpu_read_packed).
// - A node the GPU cannot do (texgraph_gpu_node_supported: an odd size for Height from normal, an image larger than
//   the device's storage buffers...) runs on the CPU by itself: its inputs read back, texgen_eval, the result uploaded;
//   texgraph_gpu_stats counts it and texgraph_gpu_warning says which.
// - Work is recorded into command buffers of its own and submitted on the queue without waiting (later submissions on
//   the same queue see it: their barriers cover it). texgraph_gpu_wait waits.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#include "kernel/kernel_types.h"
#include "texgraph.h"

#ifndef KIMG_FORMAT_RGBA16
#define KIMG_FORMAT_RGBA16 2 // 16 bits per channel, two words per texel (kernel_image.h's 16-bit images)
#endif

typedef struct TexGraphGpu TexGraphGpu;

TexGraphGpu* texgraph_gpu_create(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family);
void texgraph_gpu_destroy(TexGraphGpu* g); // waits for its work
bool texgraph_gpu_ok(const TexGraphGpu* g);
const char* texgraph_gpu_error(const TexGraphGpu* g);

// Whether the GPU evaluates this node at that size (false: the CPU does it, inside a GPU evaluation).
bool texgraph_gpu_node_supported(const TexGraphGpu* g, const NodeTree* t, int node, int width, int height);
// Tests: the nodes of this texgen kernel id go to the CPU as if the GPU could not run them (NULL: none).
void texgraph_gpu_force_cpu(TexGraphGpu* g, const char* kernel_id);

#define TEXG_PACK_NONE (-1)
// Evaluates the nodes `nodes` (count n; NULL: every Output node) of the graph `key` (any stable id of a tree: one
// cache per key) at ctx (ctx->maps must be NULL: the graph's neutral maps). pack: for each of `nodes`, the KIMG_FORMAT_*
// its packed texels are wanted in (NULL or TEXG_PACK_NONE: not packed). Recorded and submitted, not waited. False with
// the first node's error (a cycle, a missing input; the CPU's messages).
bool texgraph_gpu_eval(TexGraphGpu* g, uint64_t key, const NodeTree* t, const TexGraphCtx* ctx, const int* nodes, int n,
                       const int* pack, char* err, size_t cap);
void texgraph_gpu_wait(TexGraphGpu* g);
// A node's last image read back to the CPU (waits), allocated into out like texgraph_eval_node.
bool texgraph_gpu_read(TexGraphGpu* g, uint64_t key, int node, TexImage* out);

// An Output's packed texels on the GPU: the buffer, its size in bytes, the KIMG_FORMAT, the image size and a revision
// that goes up with every evaluation that changed it. False when the node has none (not packed yet).
typedef struct TexGraphGpuPacked {
    VkBuffer buffer;
    VkDeviceSize bytes;
    int format, width, height;
    uint32_t rev;
} TexGraphGpuPacked;
bool texgraph_gpu_packed(const TexGraphGpu* g, uint64_t key, int node, TexGraphGpuPacked* out);
// The packed texels read back (waits): bytes / 4 words.
bool texgraph_gpu_read_packed(TexGraphGpu* g, uint64_t key, int node, uint32_t* words, size_t count);
// Forgets a graph's images (a graph removed, or another tree under that key).
void texgraph_gpu_forget(TexGraphGpu* g, uint64_t key);
// Frees every pooled image not in use and the results kept beyond `keep_bytes` (memory pressure).
void texgraph_gpu_trim(TexGraphGpu* g, int64_t keep_bytes);

typedef struct TexGraphGpuStats {
    int dispatches;    // compute dispatches of the last evaluation
    int nodes_run;     // nodes evaluated (their hash changed)
    int nodes_reused;  // nodes whose kept image served
    int nodes_cpu;     // nodes done on the CPU
    double cpu_ms;     // the CPU's time recording (and any CPU node)
    double gpu_ms;     // the GPU's time of the last evaluation (timestamps; after texgraph_gpu_wait)
    int64_t pool_bytes, kept_bytes;
} TexGraphGpuStats;
void texgraph_gpu_stats(TexGraphGpu* g, TexGraphGpuStats* out);
// The last evaluation's warning (a node that went to the CPU), "" none.
const char* texgraph_gpu_warning(const TexGraphGpu* g);
// Memory kept for node results (default 2 GB): over it, the results of the nodes that changed most recently go first.
void texgraph_gpu_set_budget(TexGraphGpu* g, int64_t bytes);

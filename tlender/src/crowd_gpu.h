// Crowds in the viewport (crowd.h): each agent type's pose cache in GPU memory (uploaded once per change: position and
// normal of every face corner at every frame of every clip, the corners' leg weights for the foot IK, the coarser LOD
// meshes' triangles, the impostor atlas), and per view one record per visible agent (place, heading, tilt, scale, its
// colors, its pose samples, its legs' IK) written by the CPU; shaders/crowd.vert blends the samples per vertex. The
// agents are sorted by distance into the full mesh, LOD 1, LOD 2 and impostors (shaders/crowd_imp.*: cards from 16
// angles), one instanced draw per (type, level, part, material): tens of thousands of agents cost a few draws. They cast
// and take the Solid view's shadow.
#pragma once
#include <stdbool.h>
#include <vulkan/vulkan.h>

#include "math3d.h"

struct VkCtx;
struct Scene;
struct View3D;

typedef struct CrowdGpu CrowdGpu;

// main_pass: the renderer's render pass; view_layout: its set 0 (view.glsl). NULL without memory or pipelines.
CrowdGpu* crowd_gpu_create(struct VkCtx* ctx, VkRenderPass main_pass, VkDescriptorSetLayout view_layout);
void crowd_gpu_destroy(CrowdGpu* g, struct VkCtx* ctx);
// Before the render pass: the pose caches that changed go up (and the impostor atlases the crowds use).
void crowd_gpu_prepare(CrowdGpu* g, struct VkCtx* ctx, VkCommandBuffer cmd, struct Scene* s);
// The crowds in a view (set 0, the view block, already bound with a compatible layout).
void crowd_gpu_draw(CrowdGpu* g, struct VkCtx* ctx, VkCommandBuffer cmd, struct Scene* s, const struct View3D* v);
// Into the Solid view's shadow map (its render pass and matrix; the view picks the levels of detail).
void crowd_gpu_draw_shadow(CrowdGpu* g, struct VkCtx* ctx, VkCommandBuffer cmd, struct Scene* s, const struct View3D* v,
                           VkRenderPass shadow_pass, mat4 viewproj);
// The last frame's numbers (every view): agents and triangles drawn, draws, the CPU time of the records (ms).
void crowd_gpu_stats(const CrowdGpu* g, int* agents, double* tris, int* draws, double* ms);
// The agents of each level the last frame (full, LOD 1, LOD 2, impostors) and those with their legs solved.
void crowd_gpu_lod_stats(const CrowdGpu* g, int out[4], int* ik);

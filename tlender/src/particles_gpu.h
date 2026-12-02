// Particle simulation on the GPU (shaders/particles.comp, the kernel particles.c runs on the CPU): the viewport keeps
// each system's particles in device buffers and steps them there, without coming back to the CPU; the display reads
// the same buffers (renderer_particles.c). Systems the GPU can't run (boids, the expression module, baked ones) are
// simulated on the CPU and their state uploaded when it changes.
//   - Playing forward: one step per frame. Jumping: from the GPU checkpoint before the frame (copies of the state kept
//     in VRAM, a budget like the CPU cache's) or from the start, a limited number of steps per UI frame so the UI keeps
//     running (the view shows the frames on the way).
//   - The render, the exporters and the tests read a frame through part_gpu_sync (blocking: steps there, reads back).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#include "particles.h"

#define PART_GPU_SLOTS 2 // per frame in flight (TL_FRAMES_IN_FLIGHT)
#define PART_DISP_OBJ 48 // the display buffer: the settings, then per instanced object a 3x4 part (16 floats each)
#define PART_DISP_FLOATS (PART_DISP_OBJ + 16 * TL_PART_MAX_PICK)

typedef struct PartGpuSys PartGpuSys;

typedef struct PartGpuDevice {
    VkPhysicalDevice gpu;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    VkPhysicalDeviceMemoryProperties mem;
    VkDeviceSize max_storage;
    VkCommandPool pool; // blocking work (part_gpu_sync)
    VkFence fence;
    VkDescriptorSetLayout dsl; // bindings 0..6, storage buffers (compute and vertex stages)
    VkPipelineLayout layout;
    VkPipeline pipeline;
    // particles_contact.comp: collisions between particles (same layout), one pipeline per pass (13) and variant (bit 0
    // object shapes, bit 1 mesh colliders: only the solver passes have them; the others use [pass][0])
    VkPipeline contact_pipeline[13][4];
    double contact_ms;          // blocking syncs: GPU time of the contacts (benchmarks), 0 when not measured
    VkDescriptorPool dpool;
    PartGpuSys** sys;
    int sys_count, sys_cap;
    uint64_t frame;        // frames recorded (deferred destruction)
    struct PartGpuDead* dead;
    int dead_count, dead_cap;
    size_t checkpoint_budget; // bytes of VRAM for checkpoints per system (256 MB)
    uint64_t steps_per_frame; // particle-steps a UI frame may record (40 M): the jump budget
    double last_ms;           // CPU time of the last part_gpu_frame
    int last_steps;           // steps recorded by it
    bool ok;
    char error[128];
} PartGpuDevice;

bool part_gpu_init(PartGpuDevice* d, VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family);
void part_gpu_destroy(PartGpuDevice* d); // the device must be idle
void part_gpu_collect(PartGpuDevice* d, uint32_t frames); // destroys what was freed `frames` frames ago

// The settings the GPU runs (Newtonian or none, no expression).
bool part_gpu_supported(const ParticleSettings* ps);
// The frame's work, recorded into cmd outside a render pass (after particles_evaluate): every system's GPU state
// toward the scene's frame, or its CPU state uploaded; the display settings of the slot. It sets the runtimes' on_gpu.
void part_gpu_frame(PartGpuDevice* d, VkCommandBuffer cmd, struct Scene* s, uint32_t slot);
PartGpuSys* part_gpu_find(PartGpuDevice* d, uint32_t uid);
VkDescriptorSet part_gpu_set(const PartGpuSys* g, uint32_t slot); // bindings 2 pos, 3 vel, 4 rot, 6 display
int part_gpu_count(const PartGpuSys* g);
bool part_gpu_has_rot(const PartGpuSys* g);
bool part_gpu_ready(const PartGpuSys* g); // has a state to draw
// Collection render picking an object per particle: the particles grouped by object in the pick list (binding 7), the
// groups' starts; returns the objects (0: no pick list)
int part_gpu_pick_groups(const PartGpuSys* g, uint32_t start[TL_PART_MAX_PICK + 1]);
// Blocking: the system's GPU state at frame (stepped there in submissions of bounded size), read back into its CPU
// runtime (particles_runtime). False when the GPU can't (the CPU then simulates). gpu_ms: GPU time of the steps (may be
// NULL).
bool part_gpu_sync(PartGpuDevice* d, struct Scene* s, int system, float frame, double* gpu_ms);
// The same without reading back when readback is false (the GPU state stepped there: benchmarks).
bool part_gpu_sync_ex(PartGpuDevice* d, struct Scene* s, int system, float frame, bool readback, double* gpu_ms);
// Drops every system's GPU state (a new scene).
void part_gpu_reset_all(PartGpuDevice* d);

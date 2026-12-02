// Vulkan context: instance, device, swapchain, render pass and per-frame sync.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

struct GLFWwindow;

#define TL_FRAMES_IN_FLIGHT 2
#define TL_MAX_SWAP_IMAGES 8

typedef struct GpuBuffer {
    VkBuffer buffer;
    VkDeviceMemory memory;
    VkDeviceSize size;
} GpuBuffer;

typedef struct VkCtx {
    struct GLFWwindow* window;
    VkInstance instance;
    VkDebugUtilsMessengerEXT messenger;
    VkSurfaceKHR surface;
    VkPhysicalDevice gpu;
    VkPhysicalDeviceProperties gpu_props;
    VkPhysicalDeviceFeatures gpu_features;
    VkDevice device;
    uint32_t queue_family;
    VkQueue queue;
    bool wide_lines;
    bool large_points;
    bool ray_query; // VK_KHR_ray_query + acceleration structures enabled
    bool multi_draw; // multiDrawIndirect and drawIndirectFirstInstance enabled (the grass's multi-draw)
    uint64_t frame_number; // incremented after every submitted frame

    VkSwapchainKHR swapchain;
    VkFormat color_format;
    VkFormat depth_format;
    VkExtent2D extent;
    uint32_t min_image_count;
    uint32_t image_count;
    VkImage images[TL_MAX_SWAP_IMAGES];
    VkImageView views[TL_MAX_SWAP_IMAGES];
    VkFramebuffer framebuffers[TL_MAX_SWAP_IMAGES];
    VkSemaphore render_done[TL_MAX_SWAP_IMAGES];
    VkImage depth_image;
    VkDeviceMemory depth_memory;
    VkImageView depth_view;
    VkRenderPass render_pass;
    // Anti-aliasing of the window (Preferences > Viewport > Quality): with samples > 1 the pass draws into a multisampled
    // color image (and depth) resolved into the swapchain image at its end
    VkSampleCountFlagBits samples;
    VkImage msaa_image;
    VkDeviceMemory msaa_memory;
    VkImageView msaa_view;

    VkCommandPool cmd_pool;
    VkCommandBuffer cmd[TL_FRAMES_IN_FLIGHT];
    VkSemaphore image_ready[TL_FRAMES_IN_FLIGHT];
    VkFence in_flight[TL_FRAMES_IN_FLIGHT];
    uint32_t frame;
    uint32_t image_index;
    bool swapchain_dirty;
    bool vsync;      // FIFO; off: MAILBOX (or IMMEDIATE) so the frame rate can pass the monitor's
    float clear_color[3];
} VkCtx;

void vk_check(VkResult result, const char* what);
const char* vk_result_name(VkResult r); // "VK_ERROR_DEVICE_LOST"
// The MSAA samples the next vkctx_init asks for (1, 2, 4 or 8; clamped to what the GPU supports). Default 1.
void vkctx_request_samples(int samples);
int vkctx_requested_samples(void);
// The samples a pipeline drawn in render pass rp must take: the window's for its main pass, 1 for any other pass.
VkSampleCountFlagBits vkctx_samples_for(VkRenderPass rp);
void vkctx_set_main_pass(VkRenderPass rp, VkSampleCountFlagBits samples); // vkctx.c, when it makes the pass
bool vkctx_init(VkCtx* ctx, struct GLFWwindow* window, bool validation);
void vkctx_shutdown(VkCtx* ctx);
// Rebuilds the swapchain for the current window size. Returns false while minimized.
bool vkctx_recreate_swapchain(VkCtx* ctx);
// Starts a frame's command buffer (work outside the render pass goes first: the GPU skinning). Returns VK_NULL_HANDLE
// when the frame must be skipped; else call vkctx_begin_pass to begin the main render pass.
VkCommandBuffer vkctx_begin_frame(VkCtx* ctx);
void vkctx_begin_pass(VkCtx* ctx);
void vkctx_end_frame(VkCtx* ctx);

uint32_t vkctx_find_memory(VkCtx* ctx, uint32_t type_bits, VkMemoryPropertyFlags props);
bool gpu_buffer_create(VkCtx* ctx, GpuBuffer* buf, const void* data, VkDeviceSize size, VkBufferUsageFlags usage);
// A buffer in device memory (fast for the GPU to read, not mapped): filled by copies from a staging buffer
// (TRANSFER_DST is added to usage). False without memory.
bool gpu_buffer_create_device(VkCtx* ctx, GpuBuffer* buf, VkDeviceSize size, VkBufferUsageFlags usage);
void gpu_buffer_destroy(VkCtx* ctx, GpuBuffer* buf);
// A simulated GPU memory shortage (tests and the smoke): allocations above above_bytes fail, and 1 in one_in (0: off).
// Also from the environment: TLENDER_GPU_FAIL_ABOVE_MB, TLENDER_GPU_FAIL_ONE_IN.
void vk_debug_alloc_fail_set(uint64_t above_bytes, uint32_t one_in);
bool vk_debug_alloc_fails(uint64_t size);

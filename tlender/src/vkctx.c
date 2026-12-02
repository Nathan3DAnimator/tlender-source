#include "vkctx.h"
#include "tasks.h"

#include "gpu_render.h"
#include "crashlog.h"
#include "dlss.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

const char* vk_result_name(VkResult r) {
    switch (r) {
    case VK_SUCCESS: return "VK_SUCCESS";
    case VK_NOT_READY: return "VK_NOT_READY";
    case VK_TIMEOUT: return "VK_TIMEOUT";
    case VK_INCOMPLETE: return "VK_INCOMPLETE";
    case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
    case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
    case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
    case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
    case VK_ERROR_FRAGMENTED_POOL: return "VK_ERROR_FRAGMENTED_POOL";
    case VK_ERROR_OUT_OF_POOL_MEMORY: return "VK_ERROR_OUT_OF_POOL_MEMORY";
    case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
    default: return "VkResult desconhecido";
    }
}

void vk_check(VkResult result, const char* what) {
    if (result == VK_SUCCESS) return;
    fprintf(stderr, "[Tlender] Vulkan error %d (%s) em %s\n", (int)result, vk_result_name(result), what ? what : "?");
    if (result >= 0) return;
    // Fatal: a crash report (crashlog.h) says which call and why (the GPU gone, out of memory)
    const char* kind = result == VK_ERROR_DEVICE_LOST ? "A GPU parou de responder (VK_ERROR_DEVICE_LOST)"
                       : (result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY)
                           ? "Falta de memória (Vulkan)"
                           : "Erro fatal do Vulkan";
    crash_fatal(kind, "%s (%d) em %s", vk_result_name(result), (int)result, what ? what : "?");
}

static VKAPI_ATTR VkBool32 VKAPI_CALL debug_callback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                     VkDebugUtilsMessageTypeFlagsEXT type,
                                                     const VkDebugUtilsMessengerCallbackDataEXT* data, void* user) {
    (void)type; (void)user;
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
        fprintf(stderr, "[Vulkan] %s\n", data->pMessage);
    return VK_FALSE;
}

static bool layer_available(const char* name) {
    uint32_t count = 0;
    vkEnumerateInstanceLayerProperties(&count, NULL);
    VkLayerProperties* layers = calloc(count ? count : 1, sizeof *layers);
    vkEnumerateInstanceLayerProperties(&count, layers);
    bool found = false;
    for (uint32_t i = 0; i < count; i++)
        if (strcmp(layers[i].layerName, name) == 0) found = true;
    free(layers);
    return found;
}

static bool create_instance(VkCtx* ctx, bool validation) {
    uint32_t glfw_ext_count = 0;
    const char** glfw_exts = glfwGetRequiredInstanceExtensions(&glfw_ext_count);
    if (!glfw_exts) {
        fprintf(stderr, "[Tlender] GLFW não encontrou suporte a Vulkan.\n");
        return false;
    }
    const char* exts[32];
    uint32_t ext_count = 0;
    for (uint32_t i = 0; i < glfw_ext_count && ext_count < 15; i++) exts[ext_count++] = glfw_exts[i];
    const char* dl[12]; // what DLSS asks of the instance (dlss.h; none without the SDK)
    int ndl = dlss_instance_extensions(dl, 12);
    for (int i = 0; i < ndl; i++) {
        bool dup = false;
        for (uint32_t k = 0; k < ext_count; k++) dup = dup || strcmp(exts[k], dl[i]) == 0;
        if (!dup && ext_count < 30) exts[ext_count++] = dl[i];
    }

    const char* layer = "VK_LAYER_KHRONOS_validation";
    bool use_validation = validation && layer_available(layer);
    if (use_validation) exts[ext_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;

    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    app.pApplicationName = "Tlender";
    app.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app.pEngineName = "Tlender";
    app.apiVersion = VK_API_VERSION_1_2;

    VkInstanceCreateInfo ci = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ci.pApplicationInfo = &app;
    ci.enabledExtensionCount = ext_count;
    ci.ppEnabledExtensionNames = exts;
    if (use_validation) {
        ci.enabledLayerCount = 1;
        ci.ppEnabledLayerNames = &layer;
    }
    if (vkCreateInstance(&ci, NULL, &ctx->instance) != VK_SUCCESS) {
        fprintf(stderr, "[Tlender] vkCreateInstance falhou.\n");
        return false;
    }

    if (use_validation) {
        PFN_vkCreateDebugUtilsMessengerEXT create_messenger =
            (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(ctx->instance, "vkCreateDebugUtilsMessengerEXT");
        if (create_messenger) {
            VkDebugUtilsMessengerCreateInfoEXT mi = { VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT };
            mi.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
            mi.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                             VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
            mi.pfnUserCallback = debug_callback;
            create_messenger(ctx->instance, &mi, NULL, &ctx->messenger);
        }
        printf("[Tlender] Camada de validação Vulkan ativa.\n");
    }
    return true;
}

static bool pick_gpu(VkCtx* ctx) {
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(ctx->instance, &count, NULL);
    if (count == 0) {
        fprintf(stderr, "[Tlender] Nenhuma GPU com Vulkan encontrada.\n");
        return false;
    }
    VkPhysicalDevice* gpus = calloc(count, sizeof *gpus);
    vkEnumeratePhysicalDevices(ctx->instance, &count, gpus);

    int best_score = -1;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t qcount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpus[i], &qcount, NULL);
        VkQueueFamilyProperties* qprops = calloc(qcount ? qcount : 1, sizeof *qprops);
        vkGetPhysicalDeviceQueueFamilyProperties(gpus[i], &qcount, qprops);
        int family = -1;
        for (uint32_t q = 0; q < qcount; q++) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(gpus[i], q, ctx->surface, &present);
            if ((qprops[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) { family = (int)q; break; }
        }
        free(qprops);
        if (family < 0) continue;

        uint32_t ecount = 0;
        vkEnumerateDeviceExtensionProperties(gpus[i], NULL, &ecount, NULL);
        VkExtensionProperties* eprops = calloc(ecount ? ecount : 1, sizeof *eprops);
        vkEnumerateDeviceExtensionProperties(gpus[i], NULL, &ecount, eprops);
        bool has_swapchain = false;
        for (uint32_t e = 0; e < ecount; e++)
            if (strcmp(eprops[e].extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) has_swapchain = true;
        free(eprops);
        if (!has_swapchain) continue;

        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(gpus[i], &props);
        int score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3
                  : props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
        if (score > best_score) {
            best_score = score;
            ctx->gpu = gpus[i];
            ctx->queue_family = (uint32_t)family;
        }
    }
    free(gpus);
    if (best_score < 0) {
        fprintf(stderr, "[Tlender] Nenhuma GPU compatível (gráficos + apresentação + swapchain).\n");
        return false;
    }
    vkGetPhysicalDeviceProperties(ctx->gpu, &ctx->gpu_props);
    vkGetPhysicalDeviceFeatures(ctx->gpu, &ctx->gpu_features);
    printf("[Tlender] GPU: %s\n", ctx->gpu_props.deviceName);
    return true;
}

static bool create_device(VkCtx* ctx) {
    float priority = 1.0f;
    VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    qi.queueFamilyIndex = ctx->queue_family;
    qi.queueCount = 1;
    qi.pQueuePriorities = &priority;

    VkPhysicalDeviceFeatures features = { 0 };
    ctx->wide_lines = ctx->gpu_features.wideLines == VK_TRUE;
    features.wideLines = ctx->wide_lines ? VK_TRUE : VK_FALSE;
    ctx->large_points = ctx->gpu_features.largePoints == VK_TRUE;
    features.largePoints = ctx->large_points ? VK_TRUE : VK_FALSE;
    ctx->multi_draw = ctx->gpu_features.multiDrawIndirect && ctx->gpu_features.drawIndirectFirstInstance;
    features.multiDrawIndirect = features.drawIndirectFirstInstance = ctx->multi_draw ? VK_TRUE : VK_FALSE;
    // DLSS: NGX's shaders write and read storage images without a format qualifier
    features.shaderStorageImageWriteWithoutFormat = ctx->gpu_features.shaderStorageImageWriteWithoutFormat;
    features.shaderStorageImageReadWithoutFormat = ctx->gpu_features.shaderStorageImageReadWithoutFormat;
    features.fragmentStoresAndAtomics = ctx->gpu_features.fragmentStoresAndAtomics; // the Real-Time engine's overdraw view
    features.independentBlend = ctx->gpu_features.independentBlend; // Grease Pencil's layer pass (renderer_gpencil.c)

    const char* exts[1 + GPU_RT_EXTENSION_COUNT + 16] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    uint32_t ext_count = 1;
    VkDeviceCreateInfo ci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    ci.queueCreateInfoCount = 1;
    ci.pQueueCreateInfos = &qi;
    // Hardware ray tracing (ray queries) for the GPU renderer, when the device has it.
    RtFeatureChain rt;
    ctx->ray_query = gpu_rt_supported(ctx->gpu);
    if (ctx->ray_query) {
        for (int i = 0; i < GPU_RT_EXTENSION_COUNT; i++) exts[ext_count++] = GPU_RT_EXTENSIONS[i];
        // DLSS (dlss.h): the extensions NGX asks of the device, when the device has all of them (none without the SDK)
        const char* dl[16];
        int ndl = dlss_device_extensions(ctx->instance, ctx->gpu, dl, 16);
        for (int i = 0; i < ndl; i++) {
            bool dup = false;
            for (uint32_t k = 0; k < ext_count; k++) dup = dup || strcmp(exts[k], dl[i]) == 0;
            if (!dup) exts[ext_count++] = dl[i];
        }
        gpu_rt_chain_init(&rt, &features);
        ci.pNext = &rt.f2; // features go through VkPhysicalDeviceFeatures2
    } else {
        ci.pEnabledFeatures = &features;
    }
    ci.enabledExtensionCount = ext_count;
    ci.ppEnabledExtensionNames = exts;
    printf("[Tlender] Ray tracing por hardware: %s\n", ctx->ray_query ? "disponível" : "indisponível");
    if (vkCreateDevice(ctx->gpu, &ci, NULL, &ctx->device) != VK_SUCCESS) {
        fprintf(stderr, "[Tlender] vkCreateDevice falhou.\n");
        return false;
    }
    vkGetDeviceQueue(ctx->device, ctx->queue_family, 0, &ctx->queue);
    return true;
}

static void choose_formats(VkCtx* ctx) {
    uint32_t count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(ctx->gpu, ctx->surface, &count, NULL);
    VkSurfaceFormatKHR* formats = calloc(count ? count : 1, sizeof *formats);
    vkGetPhysicalDeviceSurfaceFormatsKHR(ctx->gpu, ctx->surface, &count, formats);
    // UNORM keeps ImGui colors as designed (the UI is authored in display space).
    ctx->color_format = count ? formats[0].format : VK_FORMAT_B8G8R8A8_UNORM;
    for (uint32_t i = 0; i < count; i++) {
        if ((formats[i].format == VK_FORMAT_B8G8R8A8_UNORM || formats[i].format == VK_FORMAT_R8G8B8A8_UNORM) &&
            formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            ctx->color_format = formats[i].format;
            break;
        }
    }
    free(formats);

    const VkFormat depth_candidates[] = { VK_FORMAT_D32_SFLOAT, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D16_UNORM };
    ctx->depth_format = VK_FORMAT_D16_UNORM;
    for (int i = 0; i < 3; i++) {
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(ctx->gpu, depth_candidates[i], &props);
        if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            ctx->depth_format = depth_candidates[i];
            break;
        }
    }
}

// The window's anti-aliasing (MSAA, vksamples.c): the most samples up to the ones asked before vkctx_init (main.c, from
// the preferences) that the color and depth attachments both support.
static void choose_samples(VkCtx* ctx) {
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(ctx->gpu, &props);
    VkSampleCountFlags ok = props.limits.framebufferColorSampleCounts & props.limits.framebufferDepthSampleCounts;
    ctx->samples = VK_SAMPLE_COUNT_1_BIT;
    for (int s = 8; s >= 2; s /= 2)
        if (s <= vkctx_requested_samples() && (ok & (VkSampleCountFlags)s)) {
            ctx->samples = (VkSampleCountFlagBits)s;
            break;
        }
}

static bool create_render_pass(VkCtx* ctx) {
    bool msaa = ctx->samples > VK_SAMPLE_COUNT_1_BIT;
    VkAttachmentDescription att[3] = { 0 };
    att[0].format = ctx->color_format;
    att[0].samples = ctx->samples;
    att[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att[0].storeOp = msaa ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
    att[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att[0].finalLayout = msaa ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    // MSAA: the swapchain image receives the resolve
    att[2].format = ctx->color_format;
    att[2].samples = VK_SAMPLE_COUNT_1_BIT;
    att[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att[2].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[2].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[2].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att[2].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    att[1].format = ctx->depth_format;
    att[1].samples = ctx->samples;
    att[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference color_ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference depth_ref = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkAttachmentReference resolve_ref = { 2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = { 0 };
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &color_ref;
    sub.pResolveAttachments = msaa ? &resolve_ref : NULL;
    sub.pDepthStencilAttachment = &depth_ref;

    VkSubpassDependency dep = { 0 };
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dep.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo ci = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    ci.attachmentCount = msaa ? 3 : 2;
    ci.pAttachments = att;
    ci.subpassCount = 1;
    ci.pSubpasses = &sub;
    ci.dependencyCount = 1;
    ci.pDependencies = &dep;
    bool ok = vkCreateRenderPass(ctx->device, &ci, NULL, &ctx->render_pass) == VK_SUCCESS;
    vkctx_set_main_pass(ok ? ctx->render_pass : VK_NULL_HANDLE, ctx->samples);
    return ok;
}

// The multisampled color image of the pass (MSAA only): transient, lazily allocated where the GPU can (tilers).
static void create_msaa_color(VkCtx* ctx) {
    if (ctx->samples <= VK_SAMPLE_COUNT_1_BIT) return;
    VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = ctx->color_format;
    ii.extent = (VkExtent3D){ ctx->extent.width, ctx->extent.height, 1 };
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = ctx->samples;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    vk_check(vkCreateImage(ctx->device, &ii, NULL, &ctx->msaa_image), "vkCreateImage(msaa)");
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->device, ctx->msaa_image, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    VkPhysicalDeviceMemoryProperties mem;
    vkGetPhysicalDeviceMemoryProperties(ctx->gpu, &mem);
    ai.memoryTypeIndex = UINT32_MAX;
    for (uint32_t i = 0; i < mem.memoryTypeCount && ai.memoryTypeIndex == UINT32_MAX; i++) // lazily allocated first
        if ((req.memoryTypeBits & (1u << i)) &&
            (mem.memoryTypes[i].propertyFlags & (VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT)) ==
                (VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT))
            ai.memoryTypeIndex = i;
    if (ai.memoryTypeIndex == UINT32_MAX)
        ai.memoryTypeIndex = vkctx_find_memory(ctx, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    vk_check(vkAllocateMemory(ctx->device, &ai, NULL, &ctx->msaa_memory), "vkAllocateMemory(msaa)");
    vk_check(vkBindImageMemory(ctx->device, ctx->msaa_image, ctx->msaa_memory, 0), "vkBindImageMemory(msaa)");
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = ctx->msaa_image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = ctx->color_format;
    vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vi.subresourceRange.levelCount = 1;
    vi.subresourceRange.layerCount = 1;
    vk_check(vkCreateImageView(ctx->device, &vi, NULL, &ctx->msaa_view), "vkCreateImageView(msaa)");
}

uint32_t vkctx_find_memory(VkCtx* ctx, uint32_t type_bits, VkMemoryPropertyFlags props) {
    VkPhysicalDeviceMemoryProperties mem;
    vkGetPhysicalDeviceMemoryProperties(ctx->gpu, &mem);
    for (uint32_t i = 0; i < mem.memoryTypeCount; i++)
        if ((type_bits & (1u << i)) && (mem.memoryTypes[i].propertyFlags & props) == props) return i;
    fprintf(stderr, "[Tlender] Nenhum tipo de memória compatível.\n");
    abort();
}

static void destroy_swapchain_resources(VkCtx* ctx) {
    for (uint32_t i = 0; i < ctx->image_count; i++) {
        if (ctx->framebuffers[i]) vkDestroyFramebuffer(ctx->device, ctx->framebuffers[i], NULL);
        if (ctx->views[i]) vkDestroyImageView(ctx->device, ctx->views[i], NULL);
        if (ctx->render_done[i]) vkDestroySemaphore(ctx->device, ctx->render_done[i], NULL);
        ctx->framebuffers[i] = VK_NULL_HANDLE;
        ctx->views[i] = VK_NULL_HANDLE;
        ctx->render_done[i] = VK_NULL_HANDLE;
    }
    if (ctx->depth_view) vkDestroyImageView(ctx->device, ctx->depth_view, NULL);
    if (ctx->depth_image) vkDestroyImage(ctx->device, ctx->depth_image, NULL);
    if (ctx->depth_memory) vkFreeMemory(ctx->device, ctx->depth_memory, NULL);
    ctx->depth_view = VK_NULL_HANDLE;
    ctx->depth_image = VK_NULL_HANDLE;
    ctx->depth_memory = VK_NULL_HANDLE;
    if (ctx->msaa_view) vkDestroyImageView(ctx->device, ctx->msaa_view, NULL);
    if (ctx->msaa_image) vkDestroyImage(ctx->device, ctx->msaa_image, NULL);
    if (ctx->msaa_memory) vkFreeMemory(ctx->device, ctx->msaa_memory, NULL);
    ctx->msaa_view = VK_NULL_HANDLE;
    ctx->msaa_image = VK_NULL_HANDLE;
    ctx->msaa_memory = VK_NULL_HANDLE;
}

static void create_depth(VkCtx* ctx) {
    VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = ctx->depth_format;
    ii.extent = (VkExtent3D){ ctx->extent.width, ctx->extent.height, 1 };
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = ctx->samples > VK_SAMPLE_COUNT_1_BIT ? ctx->samples : VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    vk_check(vkCreateImage(ctx->device, &ii, NULL, &ctx->depth_image), "vkCreateImage(depth)");

    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx->device, ctx->depth_image, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = vkctx_find_memory(ctx, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    vk_check(vkAllocateMemory(ctx->device, &ai, NULL, &ctx->depth_memory), "vkAllocateMemory(depth)");
    vk_check(vkBindImageMemory(ctx->device, ctx->depth_image, ctx->depth_memory, 0), "vkBindImageMemory(depth)");

    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = ctx->depth_image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = ctx->depth_format;
    vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    vi.subresourceRange.levelCount = 1;
    vi.subresourceRange.layerCount = 1;
    vk_check(vkCreateImageView(ctx->device, &vi, NULL, &ctx->depth_view), "vkCreateImageView(depth)");
}

bool vkctx_recreate_swapchain(VkCtx* ctx) {
    int w = 0, h = 0;
    glfwGetFramebufferSize(ctx->window, &w, &h);
    if (w <= 0 || h <= 0 || !ctx->surface) return false;

    vkDeviceWaitIdle(ctx->device);
    destroy_swapchain_resources(ctx);

    VkSurfaceCapabilitiesKHR caps;
    vk_check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(ctx->gpu, ctx->surface, &caps), "surface caps");
#ifdef __ANDROID__
    // Android reports currentExtent in the screen's natural orientation: with the identity transform (the compositor
    // turns the image) the swapchain takes the window's own size, portrait or landscape.
    caps.currentExtent.width = UINT32_MAX;
#endif
    if (caps.currentExtent.width != UINT32_MAX) {
        ctx->extent = caps.currentExtent;
    } else {
        ctx->extent.width = (uint32_t)w;
        ctx->extent.height = (uint32_t)h;
        if (ctx->extent.width < caps.minImageExtent.width) ctx->extent.width = caps.minImageExtent.width;
        if (ctx->extent.height < caps.minImageExtent.height) ctx->extent.height = caps.minImageExtent.height;
        if (ctx->extent.width > caps.maxImageExtent.width) ctx->extent.width = caps.maxImageExtent.width;
        if (ctx->extent.height > caps.maxImageExtent.height) ctx->extent.height = caps.maxImageExtent.height;
    }
    if (ctx->extent.width == 0 || ctx->extent.height == 0) return false;

    uint32_t images = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && images > caps.maxImageCount) images = caps.maxImageCount;
    if (images > TL_MAX_SWAP_IMAGES) images = TL_MAX_SWAP_IMAGES;
    ctx->min_image_count = caps.minImageCount < 2 ? 2 : caps.minImageCount;

    VkSwapchainCreateInfoKHR ci = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    ci.surface = ctx->surface;
    ci.minImageCount = images;
    ci.imageFormat = ctx->color_format;
    ci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    ci.imageExtent = ctx->extent;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                          ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
    ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    ci.presentMode = VK_PRESENT_MODE_FIFO_KHR; // vsync, always available
    if (!ctx->vsync) { // Preferences > Viewport > Frame Rate: mailbox (no tearing) or immediate
        VkPresentModeKHR modes[16];
        uint32_t nm = 16;
        vkGetPhysicalDeviceSurfacePresentModesKHR(ctx->gpu, ctx->surface, &nm, modes);
        for (uint32_t i = 0; i < nm; i++)
            if (modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR && ci.presentMode == VK_PRESENT_MODE_FIFO_KHR)
                ci.presentMode = modes[i];
        for (uint32_t i = 0; i < nm; i++)
            if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR) ci.presentMode = modes[i];
    }
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = ctx->swapchain;

    VkSwapchainKHR new_swapchain = VK_NULL_HANDLE;
    vk_check(vkCreateSwapchainKHR(ctx->device, &ci, NULL, &new_swapchain), "vkCreateSwapchainKHR");
    if (ctx->swapchain) vkDestroySwapchainKHR(ctx->device, ctx->swapchain, NULL);
    ctx->swapchain = new_swapchain;

    ctx->image_count = 0;
    vkGetSwapchainImagesKHR(ctx->device, ctx->swapchain, &ctx->image_count, NULL);
    if (ctx->image_count > TL_MAX_SWAP_IMAGES) ctx->image_count = TL_MAX_SWAP_IMAGES;
    vkGetSwapchainImagesKHR(ctx->device, ctx->swapchain, &ctx->image_count, ctx->images);

    create_depth(ctx);
    create_msaa_color(ctx);

    for (uint32_t i = 0; i < ctx->image_count; i++) {
        VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        vi.image = ctx->images[i];
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = ctx->color_format;
        vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vi.subresourceRange.levelCount = 1;
        vi.subresourceRange.layerCount = 1;
        vk_check(vkCreateImageView(ctx->device, &vi, NULL, &ctx->views[i]), "vkCreateImageView(swapchain)");

        bool msaa = ctx->msaa_view != VK_NULL_HANDLE; // the multisampled image, resolved into the swapchain's
        VkImageView attachments[3] = { msaa ? ctx->msaa_view : ctx->views[i], ctx->depth_view, ctx->views[i] };
        VkFramebufferCreateInfo fi = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        fi.renderPass = ctx->render_pass;
        fi.attachmentCount = msaa ? 3 : 2;
        fi.pAttachments = attachments;
        fi.width = ctx->extent.width;
        fi.height = ctx->extent.height;
        fi.layers = 1;
        vk_check(vkCreateFramebuffer(ctx->device, &fi, NULL, &ctx->framebuffers[i]), "vkCreateFramebuffer");

        VkSemaphoreCreateInfo si = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        vk_check(vkCreateSemaphore(ctx->device, &si, NULL, &ctx->render_done[i]), "vkCreateSemaphore");
    }
    ctx->swapchain_dirty = false;
    return true;
}

#ifdef __ANDROID__
#include "tl_android.h"
// The window goes away when the app leaves the screen (another app, a file picker): the swapchain and the surface first.
static void android_surface_lost(void* user) {
    VkCtx* ctx = user;
    if (!ctx->device) return;
    vkDeviceWaitIdle(ctx->device);
    destroy_swapchain_resources(ctx);
    if (ctx->swapchain) vkDestroySwapchainKHR(ctx->device, ctx->swapchain, NULL);
    if (ctx->surface) vkDestroySurfaceKHR(ctx->instance, ctx->surface, NULL);
    ctx->swapchain = VK_NULL_HANDLE;
    ctx->surface = VK_NULL_HANDLE;
    ctx->swapchain_dirty = true;
}

static void android_surface_gained(void* user) {
    VkCtx* ctx = user;
    if (!ctx->instance || ctx->surface) return;
    if (glfwCreateWindowSurface(ctx->instance, ctx->window, NULL, &ctx->surface) != VK_SUCCESS) ctx->surface = VK_NULL_HANDLE;
    ctx->swapchain_dirty = true;
}
#endif

bool vkctx_init(VkCtx* ctx, GLFWwindow* window, bool validation) {
    memset(ctx, 0, sizeof *ctx);
    ctx->window = window;
    ctx->clear_color[0] = ctx->clear_color[1] = ctx->clear_color[2] = 0.239f;
    ctx->vsync = true;

    if (!create_instance(ctx, validation)) return false;
    startup_mark("  vk: instancia");
    if (glfwCreateWindowSurface(ctx->instance, window, NULL, &ctx->surface) != VK_SUCCESS) {
        fprintf(stderr, "[Tlender] Não foi possível criar a superfície da janela.\n");
        return false;
    }
    startup_mark("  vk: superficie");
#ifdef __ANDROID__
    tl_android_set_surface_callbacks(android_surface_lost, android_surface_gained, ctx);
#endif
    if (!pick_gpu(ctx)) return false;
    startup_mark("  vk: escolher a GPU");
    if (!create_device(ctx)) return false;
    startup_mark("  vk: device");
    choose_formats(ctx);
    choose_samples(ctx);
    if (!create_render_pass(ctx)) return false;

    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pi.queueFamilyIndex = ctx->queue_family;
    vk_check(vkCreateCommandPool(ctx->device, &pi, NULL, &ctx->cmd_pool), "vkCreateCommandPool");

    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ai.commandPool = ctx->cmd_pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = TL_FRAMES_IN_FLIGHT;
    vk_check(vkAllocateCommandBuffers(ctx->device, &ai, ctx->cmd), "vkAllocateCommandBuffers");

    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) {
        VkSemaphoreCreateInfo si = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        vk_check(vkCreateSemaphore(ctx->device, &si, NULL, &ctx->image_ready[i]), "vkCreateSemaphore");
        VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        vk_check(vkCreateFence(ctx->device, &fi, NULL, &ctx->in_flight[i]), "vkCreateFence");
    }

    startup_mark("  vk: render pass e filas");
    if (!vkctx_recreate_swapchain(ctx)) {
        // Window starts minimized: the swapchain is created on the first visible frame.
        ctx->swapchain_dirty = true;
    }
    return true;
}

void vkctx_shutdown(VkCtx* ctx) {
    if (!ctx->device) return;
    vkDeviceWaitIdle(ctx->device);
    destroy_swapchain_resources(ctx);
    if (ctx->swapchain) vkDestroySwapchainKHR(ctx->device, ctx->swapchain, NULL);
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) {
        vkDestroySemaphore(ctx->device, ctx->image_ready[i], NULL);
        vkDestroyFence(ctx->device, ctx->in_flight[i], NULL);
    }
    vkDestroyCommandPool(ctx->device, ctx->cmd_pool, NULL);
    vkDestroyRenderPass(ctx->device, ctx->render_pass, NULL);
    vkDestroyDevice(ctx->device, NULL);
    if (ctx->surface) vkDestroySurfaceKHR(ctx->instance, ctx->surface, NULL);
    if (ctx->messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy_messenger =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(ctx->instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy_messenger) destroy_messenger(ctx->instance, ctx->messenger, NULL);
    }
    vkDestroyInstance(ctx->instance, NULL);
    memset(ctx, 0, sizeof *ctx);
}

// Android answers VK_SUBOPTIMAL_KHR on every frame while the device is turned from its natural orientation: the
// swapchain keeps the identity transform and the compositor turns the image (vkctx_recreate_swapchain). Recreating it
// then would rebuild the swapchain each frame (9 FPS sideways against 60 upright on the emulator; the S23 Ultra's
// "FPS muito baixo"); a real size change is caught by vkctx_begin_frame's window size check.
static bool suboptimal_recreates(void) {
#ifdef __ANDROID__
    return false;
#else
    return true;
#endif
}

VkCommandBuffer vkctx_begin_frame(VkCtx* ctx) {
#ifdef __ANDROID__
    if (!ctx->surface) return VK_NULL_HANDLE; // in the background: no window to draw in
    { // turning the device resizes the window without OUT_OF_DATE on some drivers
        int w = 0, h = 0;
        glfwGetFramebufferSize(ctx->window, &w, &h);
        if ((uint32_t)w != ctx->extent.width || (uint32_t)h != ctx->extent.height) ctx->swapchain_dirty = true;
    }
#endif
    if (ctx->swapchain_dirty || !ctx->swapchain) {
        if (!vkctx_recreate_swapchain(ctx)) return VK_NULL_HANDLE;
    }

    uint32_t f = ctx->frame;
    vk_check(vkWaitForFences(ctx->device, 1, &ctx->in_flight[f], VK_TRUE, UINT64_MAX), "vkWaitForFences");

    VkResult r = vkAcquireNextImageKHR(ctx->device, ctx->swapchain, UINT64_MAX, ctx->image_ready[f], VK_NULL_HANDLE,
                                       &ctx->image_index);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        ctx->swapchain_dirty = true;
        return VK_NULL_HANDLE;
    }
    if (r == VK_SUBOPTIMAL_KHR) ctx->swapchain_dirty |= suboptimal_recreates();
    else vk_check(r, "vkAcquireNextImageKHR");

    vk_check(vkResetFences(ctx->device, 1, &ctx->in_flight[f]), "vkResetFences");
    VkCommandBuffer cmd = ctx->cmd[f];
    vk_check(vkResetCommandBuffer(cmd, 0), "vkResetCommandBuffer");
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vk_check(vkBeginCommandBuffer(cmd, &bi), "vkBeginCommandBuffer");
    return cmd;
}

void vkctx_begin_pass(VkCtx* ctx) {
    VkCommandBuffer cmd = ctx->cmd[ctx->frame];
    VkClearValue clears[2];
    clears[0].color.float32[0] = ctx->clear_color[0];
    clears[0].color.float32[1] = ctx->clear_color[1];
    clears[0].color.float32[2] = ctx->clear_color[2];
    clears[0].color.float32[3] = 1.0f;
    clears[1].depthStencil.depth = 1.0f;
    clears[1].depthStencil.stencil = 0;

    VkRenderPassBeginInfo rp = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    rp.renderPass = ctx->render_pass;
    rp.framebuffer = ctx->framebuffers[ctx->image_index];
    rp.renderArea.extent = ctx->extent;
    rp.clearValueCount = 2;
    rp.pClearValues = clears;
    vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
}

void vkctx_end_frame(VkCtx* ctx) {
    uint32_t f = ctx->frame;
    VkCommandBuffer cmd = ctx->cmd[f];
    vkCmdEndRenderPass(cmd);
    vk_check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &ctx->image_ready[f];
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &ctx->render_done[ctx->image_index];
    vk_check(vkQueueSubmit(ctx->queue, 1, &si, ctx->in_flight[f]), "vkQueueSubmit");

    VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &ctx->render_done[ctx->image_index];
    pi.swapchainCount = 1;
    pi.pSwapchains = &ctx->swapchain;
    pi.pImageIndices = &ctx->image_index;
    VkResult r = vkQueuePresentKHR(ctx->queue, &pi);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) ctx->swapchain_dirty = true;
    else if (r == VK_SUBOPTIMAL_KHR) ctx->swapchain_dirty |= suboptimal_recreates();
    else vk_check(r, "vkQueuePresentKHR");

    ctx->frame = (ctx->frame + 1) % TL_FRAMES_IN_FLIGHT;
    ctx->frame_number++;
}


bool gpu_buffer_create(VkCtx* ctx, GpuBuffer* buf, const void* data, VkDeviceSize size, VkBufferUsageFlags usage) {
    memset(buf, 0, sizeof *buf);
    if (size == 0) return true;
    if (vk_debug_alloc_fails(size)) return false;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(ctx->device, &bi, NULL, &buf->buffer) != VK_SUCCESS) return false;

    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(ctx->device, buf->buffer, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = vkctx_find_memory(ctx, req.memoryTypeBits,
                                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (vkAllocateMemory(ctx->device, &ai, NULL, &buf->memory) != VK_SUCCESS) {
        vkDestroyBuffer(ctx->device, buf->buffer, NULL);
        buf->buffer = VK_NULL_HANDLE;
        return false;
    }
    vk_check(vkBindBufferMemory(ctx->device, buf->buffer, buf->memory, 0), "vkBindBufferMemory");
    if (data) {
        void* mapped = NULL;
        if (vkMapMemory(ctx->device, buf->memory, 0, size, 0, &mapped) != VK_SUCCESS || !mapped) {
            gpu_buffer_destroy(ctx, buf); // a huge mapping can fail: no buffer, not a crash
            return false;
        }
        memcpy(mapped, data, (size_t)size);
        vkUnmapMemory(ctx->device, buf->memory);
    }
    buf->size = size;
    return true;
}

void gpu_buffer_destroy(VkCtx* ctx, GpuBuffer* buf) {
    if (buf->buffer) vkDestroyBuffer(ctx->device, buf->buffer, NULL);
    if (buf->memory) vkFreeMemory(ctx->device, buf->memory, NULL);
    memset(buf, 0, sizeof *buf);
}

bool gpu_buffer_create_device(VkCtx* ctx, GpuBuffer* buf, VkDeviceSize size, VkBufferUsageFlags usage) {
    memset(buf, 0, sizeof *buf);
    if (size == 0) return true;
    if (vk_debug_alloc_fails(size)) return false;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(ctx->device, &bi, NULL, &buf->buffer) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(ctx->device, buf->buffer, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = vkctx_find_memory(ctx, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(ctx->device, &ai, NULL, &buf->memory) != VK_SUCCESS) {
        vkDestroyBuffer(ctx->device, buf->buffer, NULL);
        buf->buffer = VK_NULL_HANDLE;
        return false;
    }
    vk_check(vkBindBufferMemory(ctx->device, buf->buffer, buf->memory, 0), "vkBindBufferMemory");
    buf->size = size;
    return true;
}

#ifdef __ANDROID__
// tl_compat.h: vkGetBufferDeviceAddress (Vulkan 1.2 core) is not exported by Android's loader.
VkDeviceAddress tl_vkGetBufferDeviceAddress(VkDevice device, const VkBufferDeviceAddressInfo* info) {
    static PFN_vkGetBufferDeviceAddress fn;
    static VkDevice fn_device;
    if (!fn || fn_device != device) {
        fn = (PFN_vkGetBufferDeviceAddress)vkGetDeviceProcAddr(device, "vkGetBufferDeviceAddress");
        if (!fn) fn = (PFN_vkGetBufferDeviceAddress)vkGetDeviceProcAddr(device, "vkGetBufferDeviceAddressKHR");
        fn_device = device;
    }
    return fn ? fn(device, info) : 0;
}
#endif

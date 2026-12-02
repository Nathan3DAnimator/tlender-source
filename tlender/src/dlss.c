// NVIDIA DLSS through NGX (dlss.h). The NGX part is compiled only with the official SDK in external/dlss
// (TL_HAVE_NGX); without it the same calls report DLSS as unavailable.
#include "dlss.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

static const float k_scale[DLSS_QUALITY_COUNT] = { 1.0f, 0.6667f, 0.58f, 0.5f, 0.3333f };
static const char* const k_quality_name[DLSS_QUALITY_COUNT] = { N_("DLAA (100%)"), N_("Qualidade (67%)"),
                                                                N_("Equilibrado (58%)"), N_("Desempenho (50%)"),
                                                                N_("Ultra desempenho (33%)") };

const char* dlss_quality_name(DlssQuality q) { return k_quality_name[q >= 0 && q < DLSS_QUALITY_COUNT ? q : 0]; }

float dlss_render_scale(DlssQuality q) { return k_scale[q >= 0 && q < DLSS_QUALITY_COUNT ? q : 0]; }

static void scaled_size(DlssQuality q, int out_w, int out_h, int* in_w, int* in_h) {
    float s = dlss_render_scale(q);
    *in_w = (int)((float)out_w * s + 0.5f);
    *in_h = (int)((float)out_h * s + 0.5f);
    if (*in_w < 1) *in_w = 1;
    if (*in_h < 1) *in_h = 1;
}

struct DlssFeature {
    DlssMode mode;
    DlssQuality quality;
    int in_w, in_h, out_w, out_h;
    unsigned flags;
    void* handle; // NVSDK_NGX_Handle*
};

void dlss_feature_size(const DlssFeature* f, int* in_w, int* in_h, int* out_w, int* out_h) {
    if (in_w) *in_w = f ? f->in_w : 0;
    if (in_h) *in_h = f ? f->in_h : 0;
    if (out_w) *out_w = f ? f->out_w : 0;
    if (out_h) *out_h = f ? f->out_h : 0;
}

DlssMode dlss_feature_mode(const DlssFeature* f) { return f ? f->mode : DLSS_MODE_SR; }

#ifndef TL_HAVE_NGX

bool dlss_compiled(void) { return false; }
int dlss_instance_extensions(const char** out, int cap) {
    (void)out;
    (void)cap;
    return 0;
}
int dlss_device_extensions(VkInstance instance, VkPhysicalDevice gpu, const char** out, int cap) {
    (void)instance;
    (void)gpu;
    (void)out;
    (void)cap;
    return 0;
}
bool dlss_init(VkInstance instance, VkPhysicalDevice gpu, VkDevice device, const char* data_dir_utf8) {
    (void)instance;
    (void)gpu;
    (void)device;
    (void)data_dir_utf8;
    return false;
}
void dlss_init_async(VkInstance instance, VkPhysicalDevice gpu, VkDevice device, const char* data_dir_utf8) {
    dlss_init(instance, gpu, device, data_dir_utf8);
}
void dlss_shutdown(VkDevice device) { (void)device; }
bool dlss_available(DlssMode mode) {
    (void)mode;
    return false;
}
const char* dlss_status(void) { return N_("DLSS indisponível: esta versão foi compilada sem o SDK da NVIDIA"); }
void dlss_render_size(DlssMode mode, DlssQuality q, int out_w, int out_h, int* in_w, int* in_h) {
    (void)mode;
    scaled_size(q, out_w, out_h, in_w, in_h);
}
DlssFeature* dlss_feature_create(VkCommandBuffer cmd, DlssMode mode, DlssQuality q, int in_w, int in_h, int out_w,
                                 int out_h, unsigned flags) {
    (void)cmd;
    (void)mode;
    (void)q;
    (void)in_w;
    (void)in_h;
    (void)out_w;
    (void)out_h;
    (void)flags;
    return NULL;
}
void dlss_feature_free(DlssFeature* f) { free(f); }
bool dlss_evaluate(VkCommandBuffer cmd, DlssFeature* f, const DlssEval* e) {
    (void)cmd;
    (void)f;
    (void)e;
    return false;
}
int dlss_ngx_fixed_images(void) { return 0; }

#else // TL_HAVE_NGX

#include <wchar.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "nvsdk_ngx_helpers_vk.h"       // (first: it defines the GBuffer the DLSSD helpers use)
#include "nvsdk_ngx_helpers_dlssd_vk.h"

// The project id NGX asks of a custom engine (GUID-like; the Tlender's own).
#define TL_NGX_PROJECT_ID "6d00bbc4-71e3-4a3e-9b0e-7e1e5d3d4c70"

static struct {
    VkInstance instance;
    VkPhysicalDevice gpu;
    VkDevice device;
    bool init;
    bool available[DLSS_MODE_COUNT];
    NVSDK_NGX_Parameter* caps;
    const char* status;
    char status_buf[256];
    wchar_t data_dir[1024];
    wchar_t dll_dir[1024];
} g_ngx = { .status = N_("DLSS indisponível: não iniciado") };

bool dlss_compiled(void) { return true; }

// --- NGX's own images left in UNDEFINED -----------------------------------------------------------------------------
// A feature's creation makes ~20 images of its own (histories, scratch) and records their UNDEFINED -> GENERAL
// transitions into the creation's command buffer, except for two R16G16_SFLOAT images at the render size (both DLSS-SR
// and RR, NGX 310.x): its first evaluation reads them in GENERAL in a draw, and the validation layer reported
// VUID-vkCmdDraw-None-09600 once per image and feature (the image is really UNDEFINED there: on NVIDIA that can mean
// its compression metadata was never initialised). NGX reaches the device through the vkGetInstanceProcAddr /
// vkGetDeviceProcAddr given to its Init: these wrappers note, during dlss_feature_create on this thread, the images
// NGX creates and every image its barriers name; the images no barrier named get UNDEFINED -> GENERAL right after the
// creation, in the same command buffer (an image NGX moved itself is never touched: its contents stay).
enum { NGX_CAPTURE_MAX = 128 };
typedef struct NgxCapture {
    int count;
    VkImage image[NGX_CAPTURE_MAX];
    VkImageAspectFlags aspect[NGX_CAPTURE_MAX];
    bool named[NGX_CAPTURE_MAX]; // a barrier of NGX's named it
    int transitioned;            // the images given the transition (dlss_ngx_fixed_images)
} NgxCapture;
static _Thread_local NgxCapture* t_capture;
static int g_ngx_fixed_images; // since the process started (tests)
static PFN_vkCreateImage g_real_create_image;
static PFN_vkCmdPipelineBarrier g_real_barrier;
static PFN_vkCmdPipelineBarrier2 g_real_barrier2;
static PFN_vkCmdPipelineBarrier2 g_real_barrier2_khr;

static VkImageAspectFlags format_aspect(VkFormat f) {
    switch (f) {
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D32_SFLOAT: return VK_IMAGE_ASPECT_DEPTH_BIT;
    case VK_FORMAT_S8_UINT: return VK_IMAGE_ASPECT_STENCIL_BIT;
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT: return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    default: return VK_IMAGE_ASPECT_COLOR_BIT;
    }
}

static void capture_named(VkImage img) {
    NgxCapture* c = t_capture;
    if (!c) return;
    for (int i = 0; i < c->count; i++)
        if (c->image[i] == img) c->named[i] = true;
}

static VKAPI_ATTR VkResult VKAPI_CALL ngx_create_image(VkDevice device, const VkImageCreateInfo* ci,
                                                       const VkAllocationCallbacks* alloc, VkImage* out) {
    VkResult r = g_real_create_image(device, ci, alloc, out);
    NgxCapture* c = t_capture;
    if (r == VK_SUCCESS && c && c->count < NGX_CAPTURE_MAX) {
        c->image[c->count] = *out;
        c->aspect[c->count] = format_aspect(ci->format);
        c->named[c->count] = ci->initialLayout != VK_IMAGE_LAYOUT_UNDEFINED; // (PREINITIALIZED: NGX's own business)
        c->count++;
    }
    return r;
}

static VKAPI_ATTR void VKAPI_CALL ngx_barrier(VkCommandBuffer cmd, VkPipelineStageFlags src, VkPipelineStageFlags dst,
                                              VkDependencyFlags dep, uint32_t nm, const VkMemoryBarrier* m, uint32_t nb,
                                              const VkBufferMemoryBarrier* b, uint32_t ni, const VkImageMemoryBarrier* im) {
    g_real_barrier(cmd, src, dst, dep, nm, m, nb, b, ni, im);
    for (uint32_t i = 0; i < ni && t_capture; i++) capture_named(im[i].image);
}

static void dep_named(const VkDependencyInfo* d) {
    for (uint32_t i = 0; d && i < d->imageMemoryBarrierCount && t_capture; i++) capture_named(d->pImageMemoryBarriers[i].image);
}
static VKAPI_ATTR void VKAPI_CALL ngx_barrier2(VkCommandBuffer cmd, const VkDependencyInfo* d) {
    g_real_barrier2(cmd, d);
    dep_named(d);
}
static VKAPI_ATTR void VKAPI_CALL ngx_barrier2_khr(VkCommandBuffer cmd, const VkDependencyInfo* d) {
    g_real_barrier2_khr(cmd, d);
    dep_named(d);
}

// The wrapped functions in place of the real ones (NULL: not one of them, or the real one does not exist).
static PFN_vkVoidFunction ngx_wrap(const char* name, PFN_vkVoidFunction real) {
    if (!name || !real) return real;
    if (strcmp(name, "vkCreateImage") == 0) {
        g_real_create_image = (PFN_vkCreateImage)real;
        return (PFN_vkVoidFunction)ngx_create_image;
    }
    if (strcmp(name, "vkCmdPipelineBarrier") == 0) {
        g_real_barrier = (PFN_vkCmdPipelineBarrier)real;
        return (PFN_vkVoidFunction)ngx_barrier;
    }
    if (strcmp(name, "vkCmdPipelineBarrier2") == 0) {
        g_real_barrier2 = (PFN_vkCmdPipelineBarrier2)real;
        return (PFN_vkVoidFunction)ngx_barrier2;
    }
    if (strcmp(name, "vkCmdPipelineBarrier2KHR") == 0) {
        g_real_barrier2_khr = (PFN_vkCmdPipelineBarrier2)real;
        return (PFN_vkVoidFunction)ngx_barrier2_khr;
    }
    return real;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL ngx_get_device_proc(VkDevice device, const char* name) {
    if (name && strcmp(name, "vkGetDeviceProcAddr") == 0) return (PFN_vkVoidFunction)ngx_get_device_proc;
    return ngx_wrap(name, vkGetDeviceProcAddr(device, name));
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL ngx_get_instance_proc(VkInstance instance, const char* name) {
    if (name && strcmp(name, "vkGetInstanceProcAddr") == 0) return (PFN_vkVoidFunction)ngx_get_instance_proc;
    if (name && strcmp(name, "vkGetDeviceProcAddr") == 0) return (PFN_vkVoidFunction)ngx_get_device_proc;
    return ngx_wrap(name, vkGetInstanceProcAddr(instance, name));
}

// After NGX recorded a creation into cmd: its images no barrier named go UNDEFINED -> GENERAL.
static void capture_finish(VkCommandBuffer cmd, NgxCapture* c) {
    VkImageMemoryBarrier b[NGX_CAPTURE_MAX];
    uint32_t n = 0;
    for (int i = 0; i < c->count; i++) {
        if (c->named[i]) continue;
        VkImageMemoryBarrier* x = &b[n++];
        memset(x, 0, sizeof *x);
        x->sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        x->dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        x->oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        x->newLayout = VK_IMAGE_LAYOUT_GENERAL;
        x->srcQueueFamilyIndex = x->dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        x->image = c->image[i];
        x->subresourceRange = (VkImageSubresourceRange){ c->aspect[i], 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS };
    }
    // (all commands: the tests' queue may be compute only)
    if (n) vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, n, b);
    c->transitioned = (int)n;
    g_ngx_fixed_images += (int)n;
}

int dlss_ngx_fixed_images(void) { return g_ngx_fixed_images; }

// The executable's folder: NGX looks for nvngx_dlss.dll / nvngx_dlssd.dll there (and in the paths of FeatureInfo).
static void exe_dir(wchar_t* out, size_t cap) {
    DWORD n = GetModuleFileNameW(NULL, out, (DWORD)cap);
    if (n == 0 || n >= cap) {
        out[0] = 0;
        return;
    }
    while (n > 0 && out[n - 1] != L'\\' && out[n - 1] != L'/') n--;
    out[n > 0 ? n - 1 : 0] = 0;
}

static void discovery_info(NVSDK_NGX_FeatureDiscoveryInfo* di, NVSDK_NGX_Feature feature, NVSDK_NGX_FeatureCommonInfo* ci,
                           const wchar_t** paths) {
    memset(di, 0, sizeof *di);
    memset(ci, 0, sizeof *ci);
    if (!g_ngx.dll_dir[0]) exe_dir(g_ngx.dll_dir, sizeof g_ngx.dll_dir / sizeof g_ngx.dll_dir[0]);
    paths[0] = g_ngx.dll_dir;
    ci->PathListInfo.Path = paths;
    ci->PathListInfo.Length = g_ngx.dll_dir[0] ? 1 : 0;
    di->SDKVersion = NVSDK_NGX_Version_API;
    di->FeatureID = feature;
    di->Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
    di->Identifier.v.ProjectDesc.ProjectId = TL_NGX_PROJECT_ID;
    di->Identifier.v.ProjectDesc.EngineType = NVSDK_NGX_ENGINE_TYPE_CUSTOM;
    di->Identifier.v.ProjectDesc.EngineVersion = "0.07";
    di->ApplicationDataPath = g_ngx.data_dir[0] ? g_ngx.data_dir : L".";
    di->FeatureInfo = ci;
}

static int add_unique(const char** out, int n, int cap, const char* name) {
    for (int i = 0; i < n; i++)
        if (strcmp(out[i], name) == 0) return n;
    if (n < cap) out[n++] = name;
    return n;
}

// Extension names live in NGX's arrays; they are copied into static storage (the caller keeps the pointers).
static char g_names[64][VK_MAX_EXTENSION_NAME_SIZE];
static int g_name_count;

static const char* keep_name(const char* s) {
    for (int i = 0; i < g_name_count; i++)
        if (strcmp(g_names[i], s) == 0) return g_names[i];
    if (g_name_count >= 64) return NULL;
    snprintf(g_names[g_name_count], VK_MAX_EXTENSION_NAME_SIZE, "%s", s);
    return g_names[g_name_count++];
}

int dlss_instance_extensions(const char** out, int cap) {
    uint32_t count = 0;
    VkExtensionProperties* props = NULL;
    uint32_t avail_n = 0;
    vkEnumerateInstanceExtensionProperties(NULL, &avail_n, NULL);
    VkExtensionProperties* avail = calloc(avail_n ? avail_n : 1, sizeof *avail);
    if (avail) vkEnumerateInstanceExtensionProperties(NULL, &avail_n, avail);
    int n = 0;
    NVSDK_NGX_Feature feats[2] = { NVSDK_NGX_Feature_SuperSampling, NVSDK_NGX_Feature_RayReconstruction };
    for (int f = 0; f < 2 && avail; f++) {
        NVSDK_NGX_FeatureDiscoveryInfo di;
        NVSDK_NGX_FeatureCommonInfo ci;
        const wchar_t* paths[1];
        discovery_info(&di, feats[f], &ci, paths);
        count = 0;
        props = NULL;
        if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&di, &count, &props)) || !props)
            continue;
        for (uint32_t i = 0; i < count; i++)
            for (uint32_t a = 0; a < avail_n; a++)
                if (strcmp(avail[a].extensionName, props[i].extensionName) == 0) {
                    const char* k = keep_name(props[i].extensionName);
                    if (k) n = add_unique(out, n, cap, k);
                }
    }
    free(avail);
    return n;
}

int dlss_device_extensions(VkInstance instance, VkPhysicalDevice gpu, const char** out, int cap) {
    uint32_t avail_n = 0;
    vkEnumerateDeviceExtensionProperties(gpu, NULL, &avail_n, NULL);
    VkExtensionProperties* avail = calloc(avail_n ? avail_n : 1, sizeof *avail);
    if (!avail) return 0;
    vkEnumerateDeviceExtensionProperties(gpu, NULL, &avail_n, avail);
    int n = 0;
    NVSDK_NGX_Feature feats[2] = { NVSDK_NGX_Feature_SuperSampling, NVSDK_NGX_Feature_RayReconstruction };
    for (int f = 0; f < 2; f++) {
        NVSDK_NGX_FeatureDiscoveryInfo di;
        NVSDK_NGX_FeatureCommonInfo ci;
        const wchar_t* paths[1];
        discovery_info(&di, feats[f], &ci, paths);
        uint32_t count = 0;
        VkExtensionProperties* props = NULL;
        if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(instance, gpu, &di, &count, &props)) ||
            !props)
            continue;
        // All of a feature's extensions or none of them (a missing one would fail at the feature's creation anyway)
        bool all = true;
        for (uint32_t i = 0; i < count && all; i++) {
            bool found = false;
            for (uint32_t a = 0; a < avail_n && !found; a++) found = strcmp(avail[a].extensionName, props[i].extensionName) == 0;
            all = found;
        }
        if (!all) continue;
        for (uint32_t i = 0; i < count; i++) {
            const char* k = keep_name(props[i].extensionName);
            if (k) n = add_unique(out, n, cap, k);
        }
    }
    free(avail);
    return n;
}

static void set_status(const char* msgid, NVSDK_NGX_Result r) {
    if (!r) {
        g_ngx.status = msgid;
        return;
    }
    snprintf(g_ngx.status_buf, sizeof g_ngx.status_buf, "%s (NGX 0x%08X)", TR(msgid), (unsigned)r);
    g_ngx.status = g_ngx.status_buf;
}

bool dlss_init(VkInstance instance, VkPhysicalDevice gpu, VkDevice device, const char* data_dir_utf8) {
    if (g_ngx.init) return g_ngx.device == device && (g_ngx.available[0] || g_ngx.available[1]);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    if (props.vendorID != 0x10DE) { // NVIDIA's PCI id: the license allows DLSS only on NVIDIA GPUs
        set_status(N_("DLSS indisponível: precisa de uma GPU NVIDIA RTX"), 0);
        return false;
    }
    g_ngx.data_dir[0] = 0;
    if (data_dir_utf8 && data_dir_utf8[0]) {
        if (!MultiByteToWideChar(CP_UTF8, 0, data_dir_utf8, -1, g_ngx.data_dir, (int)(sizeof g_ngx.data_dir / sizeof g_ngx.data_dir[0])))
            g_ngx.data_dir[0] = 0;
        if (g_ngx.data_dir[0]) CreateDirectoryW(g_ngx.data_dir, NULL);
    }
    if (!g_ngx.dll_dir[0]) exe_dir(g_ngx.dll_dir, sizeof g_ngx.dll_dir / sizeof g_ngx.dll_dir[0]);
    const wchar_t* paths[1] = { g_ngx.dll_dir };
    NVSDK_NGX_FeatureCommonInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.PathListInfo.Path = paths;
    ci.PathListInfo.Length = g_ngx.dll_dir[0] ? 1 : 0;
    ci.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_OFF;
    NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_Init_with_ProjectID(
        TL_NGX_PROJECT_ID, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "0.07", g_ngx.data_dir[0] ? g_ngx.data_dir : L".", instance, gpu,
        device, ngx_get_instance_proc, ngx_get_device_proc, &ci, NVSDK_NGX_Version_API); // (wrappers: NgxCapture above)
    if (NVSDK_NGX_FAILED(r)) {
        set_status(N_("DLSS indisponível: o driver da NVIDIA não iniciou o NGX"), r);
        return false;
    }
    g_ngx.init = true;
    g_ngx.instance = instance;
    g_ngx.gpu = gpu;
    g_ngx.device = device;
    r = NVSDK_NGX_VULKAN_GetCapabilityParameters(&g_ngx.caps);
    if (NVSDK_NGX_FAILED(r) || !g_ngx.caps) {
        set_status(N_("DLSS indisponível: o NGX não informou os recursos"), r);
        return false;
    }
    int sr = 0, rr = 0, sr_drv = 0, rr_drv = 0;
    NVSDK_NGX_Parameter_GetI(g_ngx.caps, NVSDK_NGX_Parameter_SuperSampling_Available, &sr);
    NVSDK_NGX_Parameter_GetI(g_ngx.caps, NVSDK_NGX_Parameter_SuperSamplingDenoising_Available, &rr);
    NVSDK_NGX_Parameter_GetI(g_ngx.caps, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &sr_drv);
    NVSDK_NGX_Parameter_GetI(g_ngx.caps, NVSDK_NGX_Parameter_SuperSamplingDenoising_NeedsUpdatedDriver, &rr_drv);
    g_ngx.available[DLSS_MODE_SR] = sr != 0;
    g_ngx.available[DLSS_MODE_RR] = rr != 0;
    if (!sr && !rr) {
        if (sr_drv || rr_drv) set_status(N_("DLSS indisponível: atualize o driver da NVIDIA"), 0);
        else set_status(N_("DLSS indisponível: GPU sem DLSS ou nvngx_dlss.dll / nvngx_dlssd.dll ausentes"), 0);
        return false;
    }
    g_ngx.status = "";
    return true;
}

// dlss_init on a thread: readers see nothing until g_async_done (dlss_available), then the fields it wrote.
typedef struct AsyncInit {
    VkInstance instance;
    VkPhysicalDevice gpu;
    VkDevice device;
    char dir[1024];
} AsyncInit;
static AsyncInit g_async;
static TlThread* g_async_thread;
static volatile int32_t g_async_done = 1; // 1: no init running

static int async_init_main(void* arg) {
    AsyncInit* a = arg;
    dlss_init(a->instance, a->gpu, a->device, a->dir[0] ? a->dir : NULL);
    tl_atomic_add(&g_async_done, 1);
    return 0;
}

static void async_join(void) {
    if (!g_async_thread) return;
    tl_thread_join(g_async_thread);
    g_async_thread = NULL;
}

void dlss_init_async(VkInstance instance, VkPhysicalDevice gpu, VkDevice device, const char* data_dir_utf8) {
    if (g_async_thread || g_ngx.init) return;
    g_async.instance = instance, g_async.gpu = gpu, g_async.device = device;
    snprintf(g_async.dir, sizeof g_async.dir, "%s", data_dir_utf8 ? data_dir_utf8 : "");
    g_ngx.status = N_("DLSS: iniciando (o OIDN é usado enquanto isso)");
    g_async_done = 0;
    g_async_thread = tl_thread_start(async_init_main, &g_async);
    if (!g_async_thread) { // no thread: right here
        g_async_done = 1;
        dlss_init(instance, gpu, device, data_dir_utf8);
    }
}

static bool async_ready(void) { return tl_atomic_load(&g_async_done) != 0; }

void dlss_shutdown(VkDevice device) {
    async_join();
    if (!g_ngx.init || (device && device != g_ngx.device)) return;
    if (g_ngx.caps) NVSDK_NGX_VULKAN_DestroyParameters(g_ngx.caps);
    NVSDK_NGX_VULKAN_Shutdown1(g_ngx.device);
    memset(g_ngx.available, 0, sizeof g_ngx.available);
    g_ngx.caps = NULL;
    g_ngx.init = false;
    g_ngx.device = VK_NULL_HANDLE;
    g_ngx.status = N_("DLSS indisponível: não iniciado");
}

bool dlss_available(DlssMode mode) {
    return async_ready() && g_ngx.init && mode >= 0 && mode < DLSS_MODE_COUNT && g_ngx.available[mode];
}

const char* dlss_status(void) { return g_ngx.status; }

static NVSDK_NGX_PerfQuality_Value ngx_quality(DlssQuality q) {
    switch (q) {
    case DLSS_QUALITY_QUALITY: return NVSDK_NGX_PerfQuality_Value_MaxQuality;
    case DLSS_QUALITY_BALANCED: return NVSDK_NGX_PerfQuality_Value_Balanced;
    case DLSS_QUALITY_PERFORMANCE: return NVSDK_NGX_PerfQuality_Value_MaxPerf;
    case DLSS_QUALITY_ULTRA_PERF: return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
    default: return NVSDK_NGX_PerfQuality_Value_DLAA;
    }
}

void dlss_render_size(DlssMode mode, DlssQuality q, int out_w, int out_h, int* in_w, int* in_h) {
    scaled_size(q, out_w, out_h, in_w, in_h);
    if (!dlss_available(mode) || q == DLSS_QUALITY_DLAA) return;
    // The optimal settings callback of the feature (what the SDK's GET_OPTIMAL_SETTINGS helpers call; the RR one lives
    // in its D3D/CUDA helper headers only)
    void* cb = NULL;
    NVSDK_NGX_Parameter_GetVoidPointer(g_ngx.caps, mode == DLSS_MODE_RR ? NVSDK_NGX_Parameter_DLSSDOptimalSettingsCallback
                                                                         : NVSDK_NGX_Parameter_DLSSOptimalSettingsCallback,
                                       &cb);
    if (!cb) return;
    NVSDK_NGX_Parameter_SetUI(g_ngx.caps, NVSDK_NGX_Parameter_Width, (unsigned)out_w);
    NVSDK_NGX_Parameter_SetUI(g_ngx.caps, NVSDK_NGX_Parameter_Height, (unsigned)out_h);
    NVSDK_NGX_Parameter_SetI(g_ngx.caps, NVSDK_NGX_Parameter_PerfQualityValue, ngx_quality(q));
    NVSDK_NGX_Parameter_SetI(g_ngx.caps, NVSDK_NGX_Parameter_RTXValue, 0);
    NVSDK_NGX_Result r = ((PFN_NVSDK_NGX_DLSS_GetOptimalSettingsCallback)cb)(g_ngx.caps);
    unsigned ow = 0, oh = 0;
    if (NVSDK_NGX_SUCCEED(r)) {
        NVSDK_NGX_Parameter_GetUI(g_ngx.caps, NVSDK_NGX_Parameter_OutWidth, &ow);
        NVSDK_NGX_Parameter_GetUI(g_ngx.caps, NVSDK_NGX_Parameter_OutHeight, &oh);
    }
    if (NVSDK_NGX_SUCCEED(r) && ow > 0 && oh > 0) {
        *in_w = (int)ow;
        *in_h = (int)oh;
    }
}

DlssFeature* dlss_feature_create(VkCommandBuffer cmd, DlssMode mode, DlssQuality q, int in_w, int in_h, int out_w,
                                 int out_h, unsigned flags) {
    if (!dlss_available(mode)) return NULL;
    DlssFeature* f = calloc(1, sizeof *f);
    if (!f) return NULL;
    f->mode = mode;
    f->quality = q;
    f->in_w = in_w;
    f->in_h = in_h;
    f->out_w = out_w;
    f->out_h = out_h;
    f->flags = flags;
    NVSDK_NGX_Parameter* p = NULL;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_AllocateParameters(&p)) || !p) {
        free(f);
        return NULL;
    }
    int cf = 0;
    if (flags & DLSS_FLAG_HDR) cf |= NVSDK_NGX_DLSS_Feature_Flags_IsHDR;
    if (flags & DLSS_FLAG_DEPTH_INVERTED) cf |= NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;
    if (flags & DLSS_FLAG_AUTO_EXPOSURE) cf |= NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
    if (flags & DLSS_FLAG_MV_JITTERED) cf |= NVSDK_NGX_DLSS_Feature_Flags_MVJittered;
    if (flags & DLSS_FLAG_MV_LOW_RES) cf |= NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
    NVSDK_NGX_Handle* h = NULL;
    NVSDK_NGX_Result r;
    NgxCapture* cap = calloc(1, sizeof *cap); // (no memory: NGX's images as it leaves them)
    t_capture = cap;
    if (mode == DLSS_MODE_RR) {
        NVSDK_NGX_DLSSD_Create_Params cp;
        memset(&cp, 0, sizeof cp);
        cp.InDenoiseMode = NVSDK_NGX_DLSS_Denoise_Mode_DLUnified;
        cp.InRoughnessMode = NVSDK_NGX_DLSS_Roughness_Mode_Packed;
        cp.InUseHWDepth = NVSDK_NGX_DLSS_Depth_Type_Linear;
        cp.InWidth = (unsigned)in_w;
        cp.InHeight = (unsigned)in_h;
        cp.InTargetWidth = (unsigned)out_w;
        cp.InTargetHeight = (unsigned)out_h;
        cp.InPerfQualityValue = ngx_quality(q);
        cp.InFeatureCreateFlags = cf;
        r = NGX_VULKAN_CREATE_DLSSD_EXT1(g_ngx.device, cmd, 1, 1, &h, p, &cp);
    } else {
        NVSDK_NGX_DLSS_Create_Params cp;
        memset(&cp, 0, sizeof cp);
        cp.Feature.InWidth = (unsigned)in_w;
        cp.Feature.InHeight = (unsigned)in_h;
        cp.Feature.InTargetWidth = (unsigned)out_w;
        cp.Feature.InTargetHeight = (unsigned)out_h;
        cp.Feature.InPerfQualityValue = ngx_quality(q);
        cp.InFeatureCreateFlags = cf;
        r = NGX_VULKAN_CREATE_DLSS_EXT1(g_ngx.device, cmd, 1, 1, &h, p, &cp);
    }
    t_capture = NULL;
    if (cap && NVSDK_NGX_SUCCEED(r) && h) capture_finish(cmd, cap);
    free(cap);
    NVSDK_NGX_VULKAN_DestroyParameters(p);
    if (NVSDK_NGX_FAILED(r) || !h) {
        set_status(N_("DLSS: o NGX recusou criar o recurso"), r);
        free(f);
        return NULL;
    }
    f->handle = h;
    return f;
}

void dlss_feature_free(DlssFeature* f) {
    if (!f) return;
    if (f->handle && g_ngx.init) NVSDK_NGX_VULKAN_ReleaseFeature((NVSDK_NGX_Handle*)f->handle);
    free(f);
}

static NVSDK_NGX_Resource_VK resource(const DlssImage* im, bool rw) {
    bool depth = im->format == VK_FORMAT_D32_SFLOAT || im->format == VK_FORMAT_D16_UNORM || im->format == VK_FORMAT_X8_D24_UNORM_PACK32;
    VkImageSubresourceRange range = { depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    return NVSDK_NGX_Create_ImageView_Resource_VK(im->view, im->image, range, im->format, (unsigned)im->width,
                                                  (unsigned)im->height, rw);
}

bool dlss_evaluate(VkCommandBuffer cmd, DlssFeature* f, const DlssEval* e) {
    if (!f || !f->handle || !g_ngx.init) return false;
    NVSDK_NGX_Parameter* p = NULL;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_AllocateParameters(&p)) || !p) return false;
    NVSDK_NGX_Resource_VK color = resource(&e->color, false), out = resource(&e->output, true), depth = resource(&e->depth, false),
                          mv = resource(&e->motion, false), expo = resource(&e->exposure, false);
    NVSDK_NGX_Result r;
    if (f->mode == DLSS_MODE_RR) {
        NVSDK_NGX_Resource_VK diff = resource(&e->diffuse_albedo, false), spec = resource(&e->specular_albedo, false),
                              nrm = resource(&e->normal_roughness, false);
        NVSDK_NGX_VK_DLSSD_Eval_Params ep;
        memset(&ep, 0, sizeof ep);
        ep.pInColor = &color;
        ep.pInOutput = &out;
        ep.pInDepth = &depth;
        ep.pInMotionVectors = &mv;
        ep.pInDiffuseAlbedo = &diff;
        ep.pInSpecularAlbedo = &spec;
        ep.pInNormals = &nrm;
        ep.pInRoughness = &nrm; // packed in the normals' w (InRoughnessMode)
        NVSDK_NGX_Resource_VK hd, hs;
        if (e->diffuse_hit.image) hd = resource(&e->diffuse_hit, false), ep.pInDiffuseHitDistance = &hd;
        if (e->specular_hit.image) hs = resource(&e->specular_hit, false), ep.pInSpecularHitDistance = &hs;
        ep.InJitterOffsetX = e->jitter_x;
        ep.InJitterOffsetY = e->jitter_y;
        ep.InRenderSubrectDimensions.Width = (unsigned)f->in_w;
        ep.InRenderSubrectDimensions.Height = (unsigned)f->in_h;
        ep.InReset = e->reset ? 1 : 0;
        ep.InMVScaleX = e->mv_scale_x != 0.0f ? e->mv_scale_x : 1.0f;
        ep.InMVScaleY = e->mv_scale_y != 0.0f ? e->mv_scale_y : 1.0f;
        ep.InPreExposure = e->pre_exposure;
        ep.InFrameTimeDeltaInMsec = e->frame_ms;
        ep.pInWorldToViewMatrix = (float*)e->world_to_view;
        ep.pInViewToClipMatrix = (float*)e->view_to_clip;
        r = NGX_VULKAN_EVALUATE_DLSSD_EXT(cmd, (NVSDK_NGX_Handle*)f->handle, p, &ep);
    } else {
        NVSDK_NGX_VK_DLSS_Eval_Params ep;
        memset(&ep, 0, sizeof ep);
        ep.Feature.pInColor = &color;
        ep.Feature.pInOutput = &out;
        ep.pInDepth = &depth;
        ep.pInMotionVectors = &mv;
        ep.InJitterOffsetX = e->jitter_x;
        ep.InJitterOffsetY = e->jitter_y;
        ep.InRenderSubrectDimensions.Width = (unsigned)f->in_w;
        ep.InRenderSubrectDimensions.Height = (unsigned)f->in_h;
        ep.InReset = e->reset ? 1 : 0;
        ep.InMVScaleX = e->mv_scale_x != 0.0f ? e->mv_scale_x : 1.0f;
        ep.InMVScaleY = e->mv_scale_y != 0.0f ? e->mv_scale_y : 1.0f;
        ep.pInExposureTexture = e->exposure.image ? &expo : NULL;
        ep.InPreExposure = e->pre_exposure;
        ep.InFrameTimeDeltaInMsec = e->frame_ms;
        r = NGX_VULKAN_EVALUATE_DLSS_EXT(cmd, (NVSDK_NGX_Handle*)f->handle, p, &ep);
    }
    NVSDK_NGX_VULKAN_DestroyParameters(p);
    if (NVSDK_NGX_FAILED(r)) {
        set_status(N_("DLSS: a avaliação falhou"), r);
        return false;
    }
    return true;
}

#endif // TL_HAVE_NGX

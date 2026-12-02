// Real-time engine: volumetrics, depth of field and motion blur (rt_vol.h). The Vulkan side: a descriptor set of its own
// (set 1, beside the engine's set 0: a pipeline layout with both, compatible for set 0, so the engine's set stays
// bound), the images (froxels, the volumes' media and shadows, the depth of field's and the motion blur's), the params
// buffer written into the command buffer every frame (fog, the lamps' volumetric records by lamp slot, the volume
// objects), and the passes.
#include "rt_vol.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "render_fog.h"
#include "scene.h"

#include "kernel/kernel_types.h"

static const uint32_t rt_vol_0_spv[] =
#include "rt_vol_0.comp.inc"
    ;
static const uint32_t rt_vol_1_spv[] =
#include "rt_vol_1.comp.inc"
    ;
static const uint32_t rt_dof_spv[] =
#include "rt_dof.comp.inc"
    ;
static const uint32_t rt_mb_spv[] =
#include "rt_mb.comp.inc"
    ;

// params (shaders/rt_vol.comp)
#define VP_NVOL 0
#define VP_FLAGS 1
#define VP_FROX 2
#define VP_NEAR 5
#define VP_FAR 6
#define VP_STEPS 7
#define VP_AMBIENT 8
#define VP_LAMPS 11
#define VP_LAMP_OFF 12
#define VP_VOL_OFF 13
#define VP_FRAMES 14
#define VP_FROX_PX 15
#define VP_FOG 16
#define VP_ALLOC 38
#define VP_HEADER 40
#define VPF_FOG 1
#define VPF_LVOL 2
#define VPF_VOLUMES 4
#define VPF_SHADOWS 8
#define VPF_GI 16
#define RV_W2B 0
#define RV_B2W 12
#define RV_RES 24
#define RV_OBJ 27
#define RV_MAT 28
#define RV_SHRES 29
#define RV_LAMP 32
#define RV_SIZE 36
#define RT_VP_LAMPS_MAX 1500 // lamp records the params hold (vkCmdUpdateBuffer: 64 KB)
#define VP_FLOATS (VP_HEADER + KLV_SIZE * RT_VP_LAMPS_MAX + RV_SIZE * RTV_MAX)

#define VM_BAKE 0
#define VM_SHADOW 1
#define VM_INJECT 2
#define VM_INTEGRATE 3
#define VM_APPLY 4

enum { VOL1_NONE, VOL1_WANTED, VOL1_BUSY, VOL1_READY, VOL1_FAILED };

typedef struct RtVolDev RtVolDev;
typedef struct RtVol RtVol;
struct RtVolDev {
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline vol0, vol1, dof, mb;
    volatile int32_t vol1_state;
    TlThread* thread;
    bool ok;
};

typedef struct VImg {
    VkImage img;
    VkDeviceMemory mem;
    VkImageView view;
    int w, h, d;
} VImg;

// A volume object of the scene (CPU): its kernel object, material, box in object space and bake resolution
typedef struct VolObj {
    int obj, mat;
    float lo[3], hi[3];
    int res[3], shres[3];
    bool hetero;
} VolObj;

struct RtVol {
    VkDescriptorPool pool;
    VkDescriptorSet set;
    bool set_dirty;
    RtBuf params;
    float* vp; // VP_FLOATS
    VImg frox[2], integ, vmed[RTV_MAX * 3], vsh[RTV_MAX], dsrc, ctile, ctile2, msrc, mtile, mtile2, mvel, dummy3, dummy2;
    int fx, fy, fz, fpx; // froxel images
    int ow, oh;          // output-size images
    VolObj vol[RTV_MAX];
    int nvol, nvol_all;
    int conversions;     // the scene the volume list was made from (RtStats.conversions), -1: none
    bool baked, baked_svm;
    int frox_frame;      // which froxel image is this frame's
    int frox_frames;     // final render: froxel frames averaged so far
    bool frox_valid;     // last frame's froxels exist (else no reprojection)
    bool st_fog, st_dof, st_mb;
    int st_froxels;
    bool mb_ran;
};

// ---------------------------------------------------------------------------
// Device: the set layout, the pipelines
// ---------------------------------------------------------------------------

static VkShaderModule module_of(GpuDevice* d, const uint32_t* code, size_t size) {
    VkShaderModuleCreateInfo smi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    smi.codeSize = size;
    smi.pCode = code;
    VkShaderModule sm = VK_NULL_HANDLE;
    vkCreateShaderModule(d->device, &smi, NULL, &sm);
    return sm;
}

static bool pipeline(RtDev* r, VkPipelineLayout layout, const uint32_t* code, size_t size, VkPipeline* out) {
    VkShaderModule sm = module_of(r->d, code, size);
    if (!sm) return false;
    VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.module = sm;
    cpi.stage.pName = "main";
    cpi.layout = layout;
    VkResult res = vkCreateComputePipelines(r->d->device, r->pcache, 1, &cpi, NULL, out);
    vkDestroyShaderModule(r->d->device, sm, NULL);
    return res == VK_SUCCESS;
}

static int vol1_worker(void* arg) {
    RtDev* r = arg;
    RtVolDev* vd = r->vold;
    bool ok = pipeline(r, vd->layout, rt_vol_1_spv, sizeof rt_vol_1_spv, &vd->vol1);
    tl_atomic_store(&vd->vol1_state, ok ? VOL1_READY : VOL1_FAILED);
    if (ok) rt_dev_save_cache(r);
    return 0;
}

static RtVolDev* vol_dev(RtDev* r) {
    if (r->vold && r->vold->ok) return r->vold;
    if (!r->vold && !(r->vold = calloc(1, sizeof *r->vold))) return NULL;
    RtVolDev* vd = r->vold;
    VkDevice dv = r->d->device;
    if (!vd->dsl) {
        VkDescriptorSetLayoutBinding b[16];
        memset(b, 0, sizeof b);
        VkDescriptorType S = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, T = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        VkDescriptorType types[16] = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, S, T, S, T, S, T, S, T, S, S, S, S, S, S, S };
        uint32_t counts[16] = { 1, 2, 2, 1, 1, RTV_MAX * 3, RTV_MAX * 3, RTV_MAX, RTV_MAX, 1, 1, 1, 1, 1, 1, 1 };
        for (uint32_t i = 0; i < 16; i++) {
            b[i].binding = i;
            b[i].descriptorType = types[i];
            b[i].descriptorCount = counts[i];
            b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        li.bindingCount = 16;
        li.pBindings = b;
        if (vkCreateDescriptorSetLayout(dv, &li, NULL, &vd->dsl) != VK_SUCCESS) return NULL;
        VkDescriptorSetLayout sets[2] = { r->dsl, vd->dsl };
        VkPushConstantRange range = { VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                                      sizeof(RtPush) };
        VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        pli.setLayoutCount = 2;
        pli.pSetLayouts = sets;
        pli.pushConstantRangeCount = 1;
        pli.pPushConstantRanges = &range;
        if (vkCreatePipelineLayout(dv, &pli, NULL, &vd->layout) != VK_SUCCESS) return NULL;
    }
    vd->ok = pipeline(r, vd->layout, rt_vol_0_spv, sizeof rt_vol_0_spv, &vd->vol0) &&
             pipeline(r, vd->layout, rt_dof_spv, sizeof rt_dof_spv, &vd->dof) &&
             pipeline(r, vd->layout, rt_mb_spv, sizeof rt_mb_spv, &vd->mb);
    return vd->ok ? vd : NULL;
}

// The module with node programs (volume materials made of nodes), compiled on a thread of its own
static VkPipeline vol1_pipeline(RtDev* r) {
    RtVolDev* vd = r->vold;
    if (tl_atomic_cas(&vd->vol1_state, VOL1_NONE, VOL1_WANTED)) {
        tl_atomic_store(&vd->vol1_state, VOL1_BUSY);
        vd->thread = tl_thread_start(vol1_worker, r);
        if (!vd->thread) vol1_worker(r);
    }
    return tl_atomic_load(&vd->vol1_state) == VOL1_READY ? vd->vol1 : VK_NULL_HANDLE;
}

bool rt_vol_device_busy(const RtDev* r) {
    const RtVolDev* vd = r->vold;
    return vd && tl_atomic_load((volatile int32_t*)&vd->vol1_state) == VOL1_BUSY;
}

void rt_vol_device_release(RtDev* r) {
    RtVolDev* vd = r->vold;
    if (!vd) return;
    if (vd->thread) tl_thread_join(vd->thread);
    VkDevice dv = r->d->device;
    VkPipeline p[] = { vd->vol0, vd->vol1, vd->dof, vd->mb };
    for (int i = 0; i < 4; i++)
        if (p[i]) vkDestroyPipeline(dv, p[i], NULL);
    if (vd->layout) vkDestroyPipelineLayout(dv, vd->layout, NULL);
    if (vd->dsl) vkDestroyDescriptorSetLayout(dv, vd->dsl, NULL);
    free(vd);
    r->vold = NULL;
}

// ---------------------------------------------------------------------------
// Images
// ---------------------------------------------------------------------------

static int mem_type(GpuDevice* d, uint32_t bits) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(d->gpu, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) return (int)i;
    return -1;
}

static void vimg_destroy(GpuDevice* d, VImg* im) {
    if (im->view) vkDestroyImageView(d->device, im->view, NULL);
    if (im->img) vkDestroyImage(d->device, im->img, NULL);
    if (im->mem) vkFreeMemory(d->device, im->mem, NULL);
    memset(im, 0, sizeof *im);
}

static bool vimg_create(GpuDevice* d, VImg* im, int w, int h, int depth, bool three_d) {
    vimg_destroy(d, im);
    VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ii.imageType = three_d ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    ii.extent = (VkExtent3D){ (uint32_t)(w > 0 ? w : 1), (uint32_t)(h > 0 ? h : 1), (uint32_t)(three_d && depth > 0 ? depth : 1) };
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
               VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(d->device, &ii, NULL, &im->img) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(d->device, im->img, &req);
    int type = mem_type(d, req.memoryTypeBits);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = (uint32_t)(type < 0 ? 0 : type);
    if (type < 0 || vkAllocateMemory(d->device, &ai, NULL, &im->mem) != VK_SUCCESS) {
        vimg_destroy(d, im);
        return false;
    }
    vkBindImageMemory(d->device, im->img, im->mem, 0);
    VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    vi.image = im->img;
    vi.viewType = three_d ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
    vi.format = ii.format;
    vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vi.subresourceRange.levelCount = 1;
    vi.subresourceRange.layerCount = 1;
    if (vkCreateImageView(d->device, &vi, NULL, &im->view) != VK_SUCCESS) {
        vimg_destroy(d, im);
        return false;
    }
    im->w = (int)ii.extent.width;
    im->h = (int)ii.extent.height;
    im->d = (int)ii.extent.depth;
    // to GENERAL, cleared
    VkCommandBuffer cmd = rt_begin_once(d);
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = im->img;
    b.subresourceRange = vi.subresourceRange;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    VkClearColorValue zero = { { 0.0f, 0.0f, 0.0f, 0.0f } };
    vkCmdClearColorImage(cmd, im->img, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &vi.subresourceRange);
    return rt_end_once(d, cmd);
}

static RtVol* vol_of(RtView* v) {
    if (v->vol) return v->vol;
    RtVol* g = calloc(1, sizeof *g);
    if (!g) return NULL;
    GpuDevice* d = v->d;
    g->conversions = -1;
    g->vp = calloc(VP_FLOATS, sizeof(float));
    VkDescriptorPoolSize sizes[3] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 },
                                      { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 + 1 + RTV_MAX * 3 + RTV_MAX + 7 },
                                      { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 + 1 + RTV_MAX * 3 + RTV_MAX } };
    VkDescriptorPoolCreateInfo pi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pi.maxSets = 1;
    pi.poolSizeCount = 3;
    pi.pPoolSizes = sizes;
    bool ok = g->vp && vkCreateDescriptorPool(d->device, &pi, NULL, &g->pool) == VK_SUCCESS;
    VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    dai.descriptorPool = g->pool;
    dai.descriptorSetCount = 1;
    dai.pSetLayouts = &v->dev->vold->dsl;
    ok = ok && vkAllocateDescriptorSets(d->device, &dai, &g->set) == VK_SUCCESS;
    ok = ok && rt_buf_create(d, &g->params, sizeof(float) * VP_FLOATS,
                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok = ok && vimg_create(d, &g->dummy3, 1, 1, 1, true) && vimg_create(d, &g->dummy2, 1, 1, 1, false);
    v->vol = g;
    if (!ok) {
        rt_vol_free(v);
        return NULL;
    }
    g->set_dirty = true;
    return g;
}

void rt_vol_free(RtView* v) {
    RtVol* g = v->vol;
    if (!g) return;
    GpuDevice* d = v->d;
    VImg* list[] = { &g->frox[0], &g->frox[1], &g->integ, &g->dsrc, &g->ctile, &g->ctile2, &g->msrc, &g->mtile, &g->mtile2,
                     &g->mvel, &g->dummy3, &g->dummy2 };
    for (size_t i = 0; i < sizeof list / sizeof *list; i++) vimg_destroy(d, list[i]);
    for (int i = 0; i < RTV_MAX * 3; i++) vimg_destroy(d, &g->vmed[i]);
    for (int i = 0; i < RTV_MAX; i++) vimg_destroy(d, &g->vsh[i]);
    rt_buf_destroy(d, &g->params);
    if (g->pool) vkDestroyDescriptorPool(d->device, g->pool, NULL);
    free(g->vp);
    free(g);
    v->vol = NULL;
}

static void write_set(RtView* v, RtVol* g) {
    VkSampler lin = v->dev->linear;
    VkDescriptorImageInfo ii[80];
    VkWriteDescriptorSet w[16];
    int ni = 0, nw = 0;
    memset(w, 0, sizeof w);
    VkDescriptorBufferInfo bi = { g->params.buf, 0, VK_WHOLE_SIZE };
    w[nw++] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, g->set, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                      NULL, &bi, NULL };
#define IMGS(binding, n, sampled, pick)                                                                                  \
    do {                                                                                                                 \
        int first_ = ni;                                                                                                 \
        for (int k_ = 0; k_ < (n); k_++) {                                                                               \
            const VImg* im_ = (pick);                                                                                    \
            ii[ni++] = (VkDescriptorImageInfo){ (sampled) ? lin : VK_NULL_HANDLE, im_->view, VK_IMAGE_LAYOUT_GENERAL };   \
        }                                                                                                                \
        w[nw++] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, g->set, binding, 0, (uint32_t)(n),  \
                                          (sampled) ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, \
                                          &ii[first_], NULL, NULL };                                                     \
    } while (0)
#define OR3(im) ((im).view ? &(im) : &g->dummy3)
#define OR2(im) ((im).view ? &(im) : &g->dummy2)
    IMGS(1, 2, false, OR3(g->frox[k_]));
    IMGS(2, 2, true, OR3(g->frox[k_]));
    IMGS(3, 1, false, OR3(g->integ));
    IMGS(4, 1, true, OR3(g->integ));
    IMGS(5, RTV_MAX * 3, false, OR3(g->vmed[k_]));
    IMGS(6, RTV_MAX * 3, true, OR3(g->vmed[k_]));
    IMGS(7, RTV_MAX, false, OR3(g->vsh[k_]));
    IMGS(8, RTV_MAX, true, OR3(g->vsh[k_]));
    IMGS(9, 1, false, OR2(g->dsrc));
    IMGS(10, 1, false, OR2(g->ctile));
    IMGS(11, 1, false, OR2(g->ctile2));
    IMGS(12, 1, false, OR2(g->msrc));
    IMGS(13, 1, false, OR2(g->mtile));
    IMGS(14, 1, false, OR2(g->mtile2));
    IMGS(15, 1, false, OR2(g->mvel));
#undef IMGS
#undef OR3
#undef OR2
    vkUpdateDescriptorSets(v->d->device, (uint32_t)nw, w, 0, NULL);
    g->set_dirty = false;
}

// ---------------------------------------------------------------------------
// The scene's volume objects
// ---------------------------------------------------------------------------

static int kget_i(const float* f, int at) {
    int x;
    memcpy(&x, &f[at], sizeof x);
    return x;
}
static void kput_i(float* f, int at, int x) { memcpy(&f[at], &x, sizeof x); }

static bool inv3x4(const float* m, float* o) { // rows of a 3x4 affine map
    float a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], i = m[10];
    float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (fabsf(det) < 1e-20f) return false;
    float id = 1.0f / det;
    o[0] = (e * i - f * h) * id, o[1] = (c * h - b * i) * id, o[2] = (b * f - c * e) * id;
    o[4] = (f * g - d * i) * id, o[5] = (a * i - c * g) * id, o[6] = (c * d - a * f) * id;
    o[8] = (d * h - e * g) * id, o[9] = (b * g - a * h) * id, o[10] = (a * e - b * d) * id;
    for (int r = 0; r < 3; r++) o[r * 4 + 3] = -(o[r * 4] * m[3] + o[r * 4 + 1] * m[7] + o[r * 4 + 2] * m[11]);
    return true;
}

// The volume-only objects of the converted scene (their triangles carry a material with a volume and no surface): box
// in object space, material, the resolution of their media.
static void build_volume_list(RtView* v, RtVol* g, const RtSettings* set) {
    const RtCpuScene* c = &v->c;
    const float* kf = c->kf;
    int kd = KD_OFFSET;
    int mat_off = kget_i(kf, kd + KD_MAT_OFFSET), obj_off = kget_i(kf, kd + KD_OBJ_OFFSET);
    int nmat = kget_i(kf, kd + KD_NUM_MATERIALS);
    g->nvol = g->nvol_all = 0;
    int cap = c->obj_cap > 0 ? c->obj_cap : 1;
    int* slot = malloc(sizeof(int) * (size_t)cap);
    VolObj* all = calloc((size_t)cap, sizeof *all);
    if (!slot || !all) {
        free(slot);
        free(all);
        return;
    }
    for (int i = 0; i < cap; i++) slot[i] = -1;
    int n = 0;
    for (uint32_t t = 0; t < c->ntris; t++) {
        const float* a = c->attr + (size_t)t * RENDER_TRI_ATTR;
        int m = kget_i(a, 15), o = kget_i(a, 16);
        if (m < 0 || m >= nmat || o < 0 || o >= cap) continue;
        int mf = kget_i(kf, mat_off + m * KMAT_SIZE + KMAT_FLAGS);
        if (!(mf & KMAT_FLAG_VOLUME) || (mf & KMAT_FLAG_SURFACE)) continue;
        if (slot[o] < 0) {
            slot[o] = n;
            VolObj* vo = &all[n++];
            vo->obj = o;
            vo->mat = m;
            vo->hetero = (mf & KMAT_FLAG_VOLUME_HETERO) != 0 || kget_i(kf, obj_off + o * KOBJ_SIZE + KOBJ_NGRIDS) > 0;
            for (int k = 0; k < 3; k++) vo->lo[k] = 1e30f, vo->hi[k] = -1e30f;
        }
        VolObj* vo = &all[slot[o]];
        const float* itf = kf + obj_off + o * KOBJ_SIZE + KOBJ_ITFM;
        const float* p = c->verts + (size_t)t * 9;
        for (int q = 0; q < 3; q++) {
            float x = p[q * 3], y = p[q * 3 + 1], z = p[q * 3 + 2];
            for (int k = 0; k < 3; k++) {
                float l = itf[k * 4] * x + itf[k * 4 + 1] * y + itf[k * 4 + 2] * z + itf[k * 4 + 3];
                vo->lo[k] = fminf(vo->lo[k], l);
                vo->hi[k] = fmaxf(vo->hi[k], l);
            }
        }
    }
    free(slot);
    g->nvol_all = n;
    // the RTV_MAX nearest to the camera
    int order[RTV_MAX];
    int nk = 0;
    float best_d[RTV_MAX];
    for (int i = 0; i < n; i++) {
        const float* tf = kf + obj_off + all[i].obj * KOBJ_SIZE + KOBJ_TFM;
        float cx = 0.5f * (all[i].lo[0] + all[i].hi[0]), cy = 0.5f * (all[i].lo[1] + all[i].hi[1]), cz = 0.5f * (all[i].lo[2] + all[i].hi[2]);
        float wx = tf[0] * cx + tf[1] * cy + tf[2] * cz + tf[3] - kf[kd + KD_CAM_POS];
        float wy = tf[4] * cx + tf[5] * cy + tf[6] * cz + tf[7] - kf[kd + KD_CAM_POS + 1];
        float wz = tf[8] * cx + tf[9] * cy + tf[10] * cz + tf[11] - kf[kd + KD_CAM_POS + 2];
        float dd = wx * wx + wy * wy + wz * wz;
        int at = nk < RTV_MAX ? nk++ : RTV_MAX;
        if (at == RTV_MAX) {
            if (dd >= best_d[RTV_MAX - 1]) continue;
            at = RTV_MAX - 1;
        }
        while (at > 0 && best_d[at - 1] > dd) {
            best_d[at] = best_d[at - 1];
            order[at] = order[at - 1];
            at--;
        }
        best_d[at] = dd;
        order[at] = i;
    }
    int maxr = set->vol_resolution >= 8 ? set->vol_resolution : 8;
    for (int k = 0; k < nk; k++) {
        VolObj vo = all[order[k]];
        float ext[3], em = 1e-9f;
        for (int a = 0; a < 3; a++) {
            if (vo.hi[a] <= vo.lo[a]) vo.hi[a] = vo.lo[a] + 1e-3f;
            ext[a] = vo.hi[a] - vo.lo[a];
            em = fmaxf(em, ext[a]);
        }
        // grids: their own resolution (the density's bricks) up to the setting; a homogeneous mesh medium: a few voxels
        int gres[3] = { maxr, maxr, maxr };
        int ng = kget_i(kf, obj_off + vo.obj * KOBJ_SIZE + KOBJ_NGRIDS), g0 = kget_i(kf, obj_off + vo.obj * KOBJ_SIZE + KOBJ_GRIDS);
        int grid_off = kget_i(kf, kd + KD_GRID_OFFSET);
        if (ng > 0) { // (the largest of its grids: a velocity grid may reach past the density's, S35)
            for (int a = 0; a < 3; a++) gres[a] = 0;
            for (int q = 0; q < ng; q++) {
                int gb = grid_off + (g0 + q) * 24; // KGRID_SIZE
                for (int a = 0; a < 3; a++) {
                    int r = kget_i(kf, gb + 15 + a) * 8; // KGRID_DIM: bricks of 8
                    if (r > gres[a]) gres[a] = r;
                }
            }
        }
        for (int a = 0; a < 3; a++) {
            int r = vo.hetero ? (ng > 0 ? gres[a] : (int)ceilf((float)maxr * ext[a] / em)) : 4;
            vo.res[a] = r < 4 ? 4 : r > maxr ? maxr : r;
            int sr = (vo.res[a] + 1) / 2;
            vo.shres[a] = sr < 4 ? 4 : sr > 64 ? 64 : sr;
        }
        g->vol[k] = vo;
    }
    g->nvol = nk;
    free(all);
}

// The 3 lamps that light volume k the most (sun first): their slots, -1
static void pick_lamps(const RtView* v, const float* center, int out[3]) {
    const float* kf = v->c.kf;
    int lo = kget_i(kf, KD_OFFSET + KD_LIGHT_OFFSET);
    float score[3] = { -1.0f, -1.0f, -1.0f };
    out[0] = out[1] = out[2] = -1;
    for (int li = 0; li < v->c.lamp_end; li++) {
        const float* l = kf + lo + li * KL_SIZE;
        int type = kget_i(l, KL_TYPE);
        float lum = 0.2126f * l[KL_STRENGTH] + 0.7152f * l[KL_STRENGTH + 1] + 0.0722f * l[KL_STRENGTH + 2];
        if (lum <= 0.0f || type == KLIGHT_TRIANGLE || type == KLIGHT_BACKGROUND) continue;
        float s;
        if (type == KLIGHT_SUN) s = 1e30f * lum;
        else {
            float dx = l[KL_POS] - center[0], dy = l[KL_POS + 1] - center[1], dz = l[KL_POS + 2] - center[2];
            float d2 = dx * dx + dy * dy + dz * dz + 1e-4f;
            s = lum * (type == KLIGHT_AREA ? l[KL_AREA] : 1.0f) / d2;
        }
        for (int k = 0; k < 3; k++)
            if (s > score[k]) {
                for (int j = 2; j > k; j--) score[j] = score[j - 1], out[j] = out[j - 1];
                score[k] = s;
                out[k] = li;
                break;
            }
    }
}

// ---------------------------------------------------------------------------
// Frames
// ---------------------------------------------------------------------------

bool rt_vol_dof_active(const RtFrameParams* fp) {
    return fp->set.dof && fp->cam.aperture > 0.0f && fp->cam.focus > 0.0f && !fp->cam.pano;
}

bool rt_vol_mb_active(const RtFrameParams* fp) { return fp->set.motion_blur && fp->mb_scale > 0.0f && !fp->final; }

static void dispatch(VkCommandBuffer cmd, VkPipelineLayout layout, VkPipeline p, RtPush pc, uint32_t gx, uint32_t gy, uint32_t gz) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof pc, &pc);
    vkCmdDispatch(cmd, gx ? gx : 1, gy ? gy : 1, gz ? gz : 1);
}

static RtPush push(int a0, int a1, int a2, int a3) {
    RtPush p;
    memset(&p, 0, sizeof p);
    p.a[0] = a0, p.a[1] = a1, p.a[2] = a2, p.a[3] = a3;
    return p;
}

// The World's mean radiance (its constant, or the mean of its importance map)
static void world_mean(const float* kf, float out[3]) {
    int kd = KD_OFFSET;
    out[0] = kf[kd + KD_WORLD], out[1] = kf[kd + KD_WORLD + 1], out[2] = kf[kd + KD_WORLD + 2];
    int map = kget_i(kf, kd + KD_WORLD_MAP), W = kget_i(kf, kd + KD_WORLD_MAP_W), H = kget_i(kf, kd + KD_WORLD_MAP_H);
    if (map < 0 || W <= 0 || H <= 0) return;
    double s[3] = { 0, 0, 0 }, ws = 0.0;
    for (int y = 0; y < H; y++) {
        double w = sin(3.14159265358979 * ((double)y + 0.5) / (double)H);
        for (int x = 0; x < W; x++)
            for (int k = 0; k < 3; k++) s[k] += w * kf[map + (y * W + x) * 3 + k];
        ws += w * W;
    }
    if (ws > 0.0)
        for (int k = 0; k < 3; k++) out[k] = (float)(s[k] / ws);
}

void rt_vol_record_pre(VkCommandBuffer cmd, RtView* v, const RtFrameParams* fp, int p, int iw, int ih, int ow, int oh) {
    RtDev* r = v->dev;
    const RtSettings* set = &fp->set;
    const Scene* s = fp->scene;
    FogSettings fog_set; // the scene's fog, or the World's volume as one (render_fog.h)
    bool fog = s && rt_fog_settings(s, &fog_set);
    bool lvol = false;
    float rec[KLV_SIZE];
    if (s) // the lamps' volumetric records, by lamp slot
        for (int i = 0; i < v->c.nobj && !lvol; i++) {
            const RtObj* o = &v->c.obj[i];
            if (o->kind == RTO_LIGHT && o->lamp >= 0 && o->scene >= 0 && o->scene < s->object_count && !o->hidden)
                lvol = render_lvol_record(&s->objects[o->scene], rec) && rec[KLV_DENSITY] > 0.0f;
        }
    bool dof = rt_vol_dof_active(fp); // a final render sampling the lens has its aperture at 0 (rt_engine.c)
    if (v->vol) {
        v->vol->st_fog = false;
        v->vol->st_dof = false;
        v->vol->st_froxels = 0;
    }
    bool want_vol = set->volumes != 0;
    // the volume list is made once per conversion of the scene
    bool any_volume = false;
    if (want_vol) {
        const float* kf = v->c.kf;
        int mat_off = kget_i(kf, KD_OFFSET + KD_MAT_OFFSET), nmat = kget_i(kf, KD_OFFSET + KD_NUM_MATERIALS);
        for (int m = 0; m < nmat && !any_volume; m++) {
            int mf = kget_i(kf, mat_off + m * KMAT_SIZE + KMAT_FLAGS);
            any_volume = (mf & KMAT_FLAG_VOLUME) && !(mf & KMAT_FLAG_SURFACE);
        }
    }
    bool mb = rt_vol_mb_active(fp);
    if (!fog && !lvol && !any_volume && !dof && !mb && !v->vol) return;
    RtVolDev* vd = vol_dev(r);
    if (!vd) return;
    RtVol* g = vol_of(v);
    if (!g) return;
    GpuDevice* d = v->d;

    // images: the froxels, the output-size ones, the volumes'
    int fpx = set->fog_px >= 2 ? set->fog_px : 2, fz = set->fog_slices >= 8 ? set->fog_slices : 8;
    int fx = (ow + fpx - 1) / fpx + 1, fy = (oh + fpx - 1) / fpx + 1;
    bool need_frox = fog || lvol;
    if (need_frox && (g->fx != fx || g->fy != fy || g->fz != fz || g->fpx != fpx || !g->integ.view)) {
        rt_view_wait(v);
        bool ok = vimg_create(d, &g->frox[0], fx, fy, fz, true) && vimg_create(d, &g->frox[1], fx, fy, fz, true) &&
                  vimg_create(d, &g->integ, fx, fy, fz, true);
        if (!ok) return;
        g->fx = fx, g->fy = fy, g->fz = fz, g->fpx = fpx;
        g->frox_valid = false;
        g->set_dirty = true;
    }
    if ((dof || fp->set.motion_blur) && (g->ow != ow || g->oh != oh || !g->dsrc.view)) {
        rt_view_wait(v);
        int tw = (ow + 15) / 16 + 1, th = (oh + 15) / 16 + 1;
        bool ok = vimg_create(d, &g->dsrc, ow, oh, 1, false) && vimg_create(d, &g->ctile, tw, th, 1, false) &&
                  vimg_create(d, &g->ctile2, tw, th, 1, false) && vimg_create(d, &g->msrc, ow, oh, 1, false) &&
                  vimg_create(d, &g->mtile, tw, th, 1, false) && vimg_create(d, &g->mtile2, tw, th, 1, false) &&
                  vimg_create(d, &g->mvel, ow, oh, 1, false);
        if (!ok) return;
        g->ow = ow, g->oh = oh;
        g->set_dirty = true;
    }
    bool rebuilt = false;
    if (any_volume && g->conversions != v->st.conversions) {
        build_volume_list(v, g, set);
        g->conversions = v->st.conversions;
        rt_view_wait(v);
        for (int k = 0; k < g->nvol; k++) {
            const VolObj* vo = &g->vol[k];
            for (int c = 0; c < 3; c++) {
                VImg* im = &g->vmed[k * 3 + c];
                if (im->w != vo->res[0] || im->h != vo->res[1] || im->d != vo->res[2])
                    if (!vimg_create(d, im, vo->res[0], vo->res[1], vo->res[2], true)) return;
            }
            VImg* sh = &g->vsh[k];
            if (sh->w != vo->shres[0] || sh->h != vo->shres[1] || sh->d != vo->shres[2])
                if (!vimg_create(d, sh, vo->shres[0], vo->shres[1], vo->shres[2], true)) return;
        }
        g->set_dirty = true;
        g->baked = false;
        rebuilt = true;
    }
    if (!any_volume) g->nvol = 0;
    if (g->set_dirty) {
        rt_view_wait(v);
        write_set(v, g);
    }

    // the params
    float* vp = g->vp;
    int nlamps = v->c.lamp_cap < RT_VP_LAMPS_MAX ? v->c.lamp_cap : RT_VP_LAMPS_MAX;
    int lamp_off = VP_HEADER, vol_off = lamp_off + KLV_SIZE * (nlamps > 0 ? nlamps : 0);
    memset(vp, 0, sizeof(float) * (size_t)vol_off);
    int flags = (fog ? VPF_FOG : 0) | (lvol ? VPF_LVOL : 0) | (g->nvol > 0 ? VPF_VOLUMES : 0) | (set->shadows ? VPF_SHADOWS : 0) |
                (set->gi && s && s->render.volume_bounces > 0 ? VPF_GI : 0); // the surfaces' light in the fog: a volume bounce, as in the path tracers
    kput_i(vp, VP_NVOL, g->nvol);
    kput_i(vp, VP_FLAGS, flags);
    int dx = (iw + fpx - 1) / fpx, dy = (ih + fpx - 1) / fpx;
    kput_i(vp, VP_FROX, dx);
    kput_i(vp, VP_FROX + 1, dy);
    kput_i(vp, VP_FROX + 2, fz);
    vp[VP_NEAR] = fp->cam.clip_start > 0.05f ? fp->cam.clip_start : 0.05f;
    vp[VP_FAR] = fmaxf(set->fog_range, vp[VP_NEAR] * 2.0f);
    kput_i(vp, VP_STEPS, set->vol_steps > 4 ? set->vol_steps : 4);
    world_mean(v->c.kf, vp + VP_AMBIENT);
    kput_i(vp, VP_LAMPS, nlamps);
    kput_i(vp, VP_LAMP_OFF, lamp_off);
    kput_i(vp, VP_VOL_OFF, vol_off);
    vp[VP_FROX_PX] = (float)fpx;
    vp[VP_ALLOC] = (float)g->fx;
    vp[VP_ALLOC + 1] = (float)g->fy;
    if (fog) {
        float fps = s->fps > 0.0f ? s->fps : 24.0f;
        render_fog_record_settings(&fog_set, fp->cam.pos, (float)s->frame_current / fps, vp + VP_FOG);
    }
    for (int i = 0; i < nlamps; i++) { // the defaults: sends its light into the fog, no light volume
        float* l = vp + lamp_off + i * KLV_SIZE;
        l[KLV_SCATTER] = 1.0f;
        l[KLV_RANGE] = 1.0f;
        l[KLV_NOISE_SCALE] = 1.0f;
    }
    if (s)
        for (int i = 0; i < v->c.nobj; i++) {
            const RtObj* o = &v->c.obj[i];
            if (o->kind != RTO_LIGHT || o->lamp < 0 || o->lamp >= nlamps || o->scene < 0 || o->scene >= s->object_count) continue;
            render_lvol_record(&s->objects[o->scene], vp + lamp_off + o->lamp * KLV_SIZE);
        }
    const float* kf = v->c.kf;
    int obj_off = kget_i(kf, KD_OFFSET + KD_OBJ_OFFSET);
    for (int k = 0; k < g->nvol; k++) {
        const VolObj* vo = &g->vol[k];
        float* rv = vp + vol_off + k * RV_SIZE;
        const float* tf = kf + obj_off + vo->obj * KOBJ_SIZE + KOBJ_TFM; // the object's transform now
        float b2w[12];
        for (int rr = 0; rr < 3; rr++) {
            for (int c = 0; c < 3; c++) b2w[rr * 4 + c] = tf[rr * 4 + c] * (vo->hi[c] - vo->lo[c]);
            b2w[rr * 4 + 3] = tf[rr * 4] * vo->lo[0] + tf[rr * 4 + 1] * vo->lo[1] + tf[rr * 4 + 2] * vo->lo[2] + tf[rr * 4 + 3];
        }
        memcpy(rv + RV_B2W, b2w, sizeof b2w);
        if (!inv3x4(b2w, rv + RV_W2B)) memset(rv + RV_W2B, 0, sizeof(float) * 12);
        for (int a = 0; a < 3; a++) {
            kput_i(rv, RV_RES + a, vo->res[a]);
            kput_i(rv, RV_SHRES + a, vo->shres[a]);
        }
        kput_i(rv, RV_OBJ, vo->obj);
        kput_i(rv, RV_MAT, vo->mat);
        float center[3] = { b2w[0] * 0.5f + b2w[1] * 0.5f + b2w[2] * 0.5f + b2w[3], b2w[4] * 0.5f + b2w[5] * 0.5f + b2w[6] * 0.5f + b2w[7],
                            b2w[8] * 0.5f + b2w[9] * 0.5f + b2w[10] * 0.5f + b2w[11] };
        int lamps[3];
        pick_lamps(v, center, lamps);
        for (int c = 0; c < 3; c++) kput_i(rv, RV_LAMP + c, lamps[c]);
    }
    if (fp->final) g->frox_frames = (fp->warmup > 0 && v->scene_frames < fp->warmup) || v->scene_frames == 0 ? 0 : g->frox_frames + 1;
    else g->frox_frames = 0;
    vp[VP_FRAMES] = fp->final ? (float)g->frox_frames : 0.0f;
    size_t bytes = sizeof(float) * (size_t)(vol_off + RV_SIZE * g->nvol);
    for (size_t off = 0; off < bytes; off += 65536) {
        size_t n = bytes - off < 65536 ? bytes - off : 65536;
        vkCmdUpdateBuffer(cmd, g->params.buf, off, (n + 3) & ~(size_t)3, (const char*)vp + off);
    }
    rt_barrier_all(cmd);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vd->layout, 1, 1, &g->set, 0, NULL);
    uint32_t gx = (uint32_t)(iw + 7) / 8, gy = (uint32_t)(ih + 7) / 8;

    // the volume objects' media (once per conversion; again when the module with node programs is ready), shadows
    if (g->nvol > 0) {
        bool any_svm = false;
        int mat_off = kget_i(kf, KD_OFFSET + KD_MAT_OFFSET);
        for (int k = 0; k < g->nvol; k++) any_svm = any_svm || kget_i(kf, mat_off + g->vol[k].mat * KMAT_SIZE + KMAT_SVM_VOLUME) >= 0;
        VkPipeline bake = vd->vol0;
        bool svm_ready = false;
        if (any_svm) {
            VkPipeline p1 = vol1_pipeline(r);
            if (p1) {
                bake = p1;
                svm_ready = true;
            }
        }
        if (!g->baked || rebuilt || (any_svm && svm_ready && !g->baked_svm) || (fp->scene && fp->final && v->scene_frames == 0)) {
            for (int k = 0; k < g->nvol; k++) {
                const VolObj* vo = &g->vol[k];
                dispatch(cmd, vd->layout, bake, push(VM_BAKE, k, 0, 0), (uint32_t)(vo->res[0] + 7) / 8, (uint32_t)(vo->res[1] + 7) / 8,
                         (uint32_t)vo->res[2]);
            }
            rt_barrier_all(cmd);
            g->baked = true;
            g->baked_svm = !any_svm || svm_ready;
        }
        for (int k = 0; k < g->nvol; k++) {
            const VolObj* vo = &g->vol[k];
            dispatch(cmd, vd->layout, vd->vol0, push(VM_SHADOW, k, 0, 0), (uint32_t)(vo->shres[0] + 7) / 8,
                     (uint32_t)(vo->shres[1] + 7) / 8, (uint32_t)vo->shres[2]);
        }
        rt_barrier_all(cmd);
    }
    // the fog's froxels
    if (need_frox) {
        bool reset_hist = !g->frox_valid;
        int cur = g->frox_frame = 1 - g->frox_frame;
        RtPush ip = push(VM_INJECT, cur, 0, CACHE_ENTRIES);
        if (reset_hist) ip.a[2] = 1;
        dispatch(cmd, vd->layout, vd->vol0, ip, (uint32_t)(dx + 7) / 8, (uint32_t)(dy + 7) / 8, (uint32_t)fz);
        rt_barrier_all(cmd);
        dispatch(cmd, vd->layout, vd->vol0, push(VM_INTEGRATE, cur, 0, 0), (uint32_t)(dx + 7) / 8, (uint32_t)(dy + 7) / 8, 1);
        rt_barrier_all(cmd);
        g->frox_valid = true;
        g->st_fog = true;
        g->st_froxels = dx * dy * fz;
    } else {
        g->frox_valid = false;
    }
    if (g->nvol > 0 || need_frox) {
        dispatch(cmd, vd->layout, vd->vol0, push(VM_APPLY, 0, 0, CACHE_ENTRIES), gx, gy, 1);
        rt_barrier_all(cmd);
    }
    // the depth of field
    if (dof) {
        RtPush dp = push(0, set->dof_samples > 4 ? set->dof_samples : 4, fp->cam.blades, 64);
        dp.b[0] = fp->cam.aperture;
        dp.b[1] = fp->cam.focus;
        dp.b[2] = fp->cam.blade_rot;
        dp.b[3] = fp->cam.aperture_ratio > 1e-6f ? 1.0f / fp->cam.aperture_ratio : 1.0f;
        dispatch(cmd, vd->layout, vd->dof, dp, gx, gy, 1);
        rt_barrier_all(cmd);
        uint32_t tx = (uint32_t)(iw + 15) / 16, ty = (uint32_t)(ih + 15) / 16;
        dp.a[0] = 1;
        dispatch(cmd, vd->layout, vd->dof, dp, (tx + 7) / 8, (ty + 7) / 8, 1);
        rt_barrier_all(cmd);
        dp.a[0] = 2;
        dispatch(cmd, vd->layout, vd->dof, dp, (tx + 7) / 8, (ty + 7) / 8, 1);
        rt_barrier_all(cmd);
        dp.a[0] = 3;
        dispatch(cmd, vd->layout, vd->dof, dp, gx, gy, 1);
        rt_barrier_all(cmd);
        g->st_dof = true;
    }
    (void)p;
}

static void copy_image(VkCommandBuffer cmd, VkImage src, VkImage dst, int w, int h) {
    VkImageCopy c;
    memset(&c, 0, sizeof c);
    c.srcSubresource.aspectMask = c.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    c.srcSubresource.layerCount = c.dstSubresource.layerCount = 1;
    c.extent = (VkExtent3D){ (uint32_t)w, (uint32_t)h, 1 };
    vkCmdCopyImage(cmd, src, VK_IMAGE_LAYOUT_GENERAL, dst, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
}

bool rt_vol_record_mb(VkCommandBuffer cmd, RtView* v, const RtFrameParams* fp, int p, int iw, int ih, int ow, int oh) {
    RtVol* g = v->vol;
    if (g) {
        g->mb_ran = false;
        g->st_mb = false;
    }
    if (!rt_vol_mb_active(fp) || !g || !g->msrc.view || g->ow != ow || g->oh != oh) return false;
    RtVolDev* vd = v->dev->vold;
    if (!vd || !vd->ok) return false;
    if (g->set_dirty) return false;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, vd->layout, 1, 1, &g->set, 0, NULL);
    RtPush mp = push(0, fp->mb_update, fp->set.mb_samples > 2 ? fp->set.mb_samples : 2, fp->mb_camera ? 1 : 0);
    mp.b[0] = fp->mb_scale;
    mp.b[1] = 0.06f * (float)(ow > oh ? ow : oh); // the longest blur: 6% of the image
    dispatch(cmd, vd->layout, vd->mb, mp, (uint32_t)(iw + 7) / 8, (uint32_t)(ih + 7) / 8, 1);
    rt_barrier_all(cmd);
    copy_image(cmd, v->tsr[p].img, g->msrc.img, ow, oh);
    uint32_t tx = (uint32_t)(ow + 15) / 16, ty = (uint32_t)(oh + 15) / 16;
    mp.a[0] = 1;
    dispatch(cmd, vd->layout, vd->mb, mp, (tx + 7) / 8, (ty + 7) / 8, 1);
    rt_barrier_all(cmd);
    mp.a[0] = 2;
    dispatch(cmd, vd->layout, vd->mb, mp, (tx + 7) / 8, (ty + 7) / 8, 1);
    rt_barrier_all(cmd);
    mp.a[0] = 3;
    dispatch(cmd, vd->layout, vd->mb, mp, (uint32_t)(ow + 7) / 8, (uint32_t)(oh + 7) / 8, 1);
    rt_barrier_all(cmd);
    g->mb_ran = true;
    g->st_mb = true;
    return true;
}

void rt_vol_record_post(VkCommandBuffer cmd, RtView* v, int p) {
    RtVol* g = v->vol;
    if (!g || !g->mb_ran) return;
    rt_barrier_all(cmd);
    copy_image(cmd, g->msrc.img, v->tsr[p].img, g->ow, g->oh);
    rt_barrier_all(cmd);
    g->mb_ran = false;
}

bool rt_vol_compiling(const RtView* v) {
    const RtVolDev* vd = v->dev->vold;
    if (!vd || !v->vol || v->vol->nvol == 0 || v->vol->baked_svm) return false;
    int s = tl_atomic_load((volatile int32_t*)&vd->vol1_state);
    return s == VOL1_BUSY || s == VOL1_WANTED;
}

void rt_view_vol_stats(const RtView* v, int* volumes, int* froxels, bool* fog, bool* dof, bool* mb) {
    const RtVol* g = v ? v->vol : NULL;
    if (volumes) *volumes = g ? g->nvol : 0;
    if (froxels) *froxels = g ? g->st_froxels : 0;
    if (fog) *fog = g && g->st_fog;
    if (dof) *dof = g && g->st_dof;
    if (mb) *mb = g && g->st_mb;
}

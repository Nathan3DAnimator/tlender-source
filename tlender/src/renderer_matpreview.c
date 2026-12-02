// Material Preview's materials on the GPU (renderer_internal.h): the result of each material's output, as the render
// makes it. The scene's materials are one kernel block (matpreview.h: the node programs, images and object records), in
// device memory; matpreview.frag runs a material's program at every fragment and lights its closure with the view's
// world HDRI (matpreview_kernel.h). Its pipelines are specialized by the node groups the materials use (as the path
// tracer's) and compiled on threads of their own with a pipeline cache on disk; until the scene's is ready, a ready one
// with more groups draws, or the plain Principled colors of before (renderer.c).
#include "renderer_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "collection.h"
#include "image.h"
#include "matchannel.h"
#include "matpreview.h"
#include "platform.h"
#include "spirv_spec.h"

#include "kernel/kernel_types.h"

static const uint32_t mp_vert_spv[] =
#include "matpreview.vert.inc"
    ;
static const uint32_t mp_frag0_spv[] = // without hair closures and simulation textures
#include "matpreview_0.frag.inc"
    ;
static const uint32_t mp_frag1_spv[] = // the extended module (KMAT_FLAG_HAIR)
#include "matpreview_1.frag.inc"
    ;

enum { MP_FREE = 0, MP_BUSY, MP_READY, MP_FAILED };
#define MP_PIPES 32
#define MP_MAX_BUSY 2 // compile threads at once

typedef struct MpPipe {
    unsigned mask;          // node groups
    int ext, xray, cull;    // the extended module, X-ray (constant alpha), back faces culled
    volatile int32_t state; // MP_*
    VkPipeline pipe;
    TlThread* thread;
    double seconds;         // how long it took
    struct MatPreviewGpu* owner;
} MpPipe;

// One kernel block on the GPU: the floats and texels (device memory) and the frame sets reading them.
typedef struct MpUnit {
    GpuBuffer kf, tex;
    MatPreviewBlock block;
    bool have;          // the block is on the GPU
    uint64_t tex_key;   // what the texel buffer holds
    VkDescriptorSet sets[TL_FRAMES_IN_FLIGHT];
    double build_ms;
} MpUnit;

typedef struct MatPreviewGpu {
    VkCtx* ctx;
    VkDescriptorSetLayout set_layout;
    VkPipelineLayout layout;
    VkDescriptorPool pool;
    VkPipelineCache cache;
    char cache_path[1024 + 32];
    char spv_dir[1100]; // the fragment modules specialized by their node groups (spirv_spec.h)
    bool cache_dirty;
    MpUnit unit[2];     // 0: the materials (Material Preview), 1: their channels (Solid > Texture's channel views)
    MpPipe pipes[MP_PIPES];
    VkPipeline bound;   // rnd_mp_begin's pipeline this frame
    int warm_next;      // the start-up warm-up (warm_pipes): the next one to ask for
    int gpu_copies;     // images made on the GPU copied in (buffer to buffer), and their MB
    double gpu_copy_mb;
} MatPreviewGpu;

typedef struct MpPush {
    float mvp[16];
    float m0[4], m1[4], m2[4];
    int32_t info[4];
} MpPush;

// --- Pipelines ---

static int compile_main(void* arg) {
    MpPipe* p = arg;
    tl_thread_set_low_priority(true); // its own thread: the UI and a render's kernel keep the CPU
    double t0 = tl_time_seconds(); // the specialization counts
    MatPreviewGpu* mp = p->owner;
    VkSpecializationMapEntry entry = { 0, 0, sizeof(uint32_t) };
    uint32_t mask = p->mask;
    VkSpecializationInfo spec = { 1, &entry, sizeof mask, &mask };
    PipelineDesc d = { 0 };
    d.vs = mp_vert_spv;
    d.vs_size = sizeof mp_vert_spv;
    d.fs = p->ext ? mp_frag1_spv : mp_frag0_spv;
    d.fs_size = p->ext ? sizeof mp_frag1_spv : sizeof mp_frag0_spv;
    d.fs_spec = &spec;
    // the node groups folded in first: the driver compiles only their interpreter cases (spirv_spec.h)
    SpirvConst sc = { 0, mask };
    size_t ssize = 0;
    uint32_t* special = getenv("TLENDER_SPIRV_SPEC_OFF") ? NULL : spirv_specialize_cached(mp->spv_dir, d.fs, d.fs_size, &sc, 1, &ssize);
    if (special) {
        d.fs = special;
        d.fs_size = ssize;
        d.fs_spec = NULL;
    }
    d.cache = mp->cache;
    d.may_fail = true;
    d.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    d.stride = sizeof(MeshVertex);                  // binding 0: the mesh's (or the skinning's) vertices
    d.stride2 = RND_MP_CORNER_BYTES;                // binding 1: the UV map and two attributes (rnd_uv_buffer)
    d.attrs[0] = (VkVertexInputAttributeDescription){ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 };
    d.attrs[1] = (VkVertexInputAttributeDescription){ 1, 0, VK_FORMAT_R32G32B32_SFLOAT, sizeof(float) * 3 };
    d.attrs[2] = (VkVertexInputAttributeDescription){ 2, 1, VK_FORMAT_R32G32_SFLOAT, 0 };
    d.attrs[3] = (VkVertexInputAttributeDescription){ 3, 1, VK_FORMAT_R16G16B16A16_SFLOAT, 8 };
    d.attrs[4] = (VkVertexInputAttributeDescription){ 4, 1, VK_FORMAT_R16G16B16A16_SFLOAT, 16 };
    d.attr_count = 5;
    d.depth_write = !p->xray;
    d.dynamic_blend = p->xray != 0; // the view's X-ray alpha
    d.cull_back = p->cull != 0;
    p->pipe = rnd_make_pipeline(mp->ctx, mp->layout, &d);
    p->seconds = tl_time_seconds() - t0;
    free(special);
    tl_atomic_store(&p->state, p->pipe ? MP_READY : MP_FAILED);
    return 0;
}

static MpPipe* find_pipe(MatPreviewGpu* mp, unsigned mask, int ext, int xray, int cull) {
    for (int i = 0; i < MP_PIPES; i++) {
        MpPipe* p = &mp->pipes[i];
        if (tl_atomic_load(&p->state) != MP_FREE && p->mask == mask && p->ext == ext && p->xray == xray && p->cull == cull) return p;
    }
    return NULL;
}

static int busy_count(MatPreviewGpu* mp) {
    int n = 0;
    for (int i = 0; i < MP_PIPES; i++) n += tl_atomic_load(&mp->pipes[i].state) == MP_BUSY;
    return n;
}

static void request(MatPreviewGpu* mp, unsigned mask, int ext, int xray, int cull) {
    if (find_pipe(mp, mask, ext, xray, cull) || busy_count(mp) >= MP_MAX_BUSY) return;
    for (int i = 0; i < MP_PIPES; i++) {
        MpPipe* p = &mp->pipes[i];
        if (tl_atomic_load(&p->state) != MP_FREE) continue;
        p->mask = mask;
        p->ext = ext;
        p->xray = xray;
        p->cull = cull;
        p->owner = mp;
        p->pipe = VK_NULL_HANDLE;
        tl_atomic_store(&p->state, MP_BUSY);
        p->thread = tl_thread_start(compile_main, p);
        if (!p->thread) tl_atomic_store(&p->state, MP_FAILED);
        return;
    }
}

// The pipelines with every node group asked for at start-up, one after the other (MP_MAX_BUSY at once): the extended
// module (hair, simulation textures) covers the plain one, and X-ray and back-face culling are pipelines of their own.
// Before, only the plain one warmed up and the extended one, X-ray or culling compiled when a view first asked.
static const int warm_pipes[][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 0, 1 }, { 1, 1, 0 }, { 1, 1, 1 } };
static void request(MatPreviewGpu* mp, unsigned mask, int ext, int xray, int cull);

// Joins the threads that finished (their pipelines stay) and saves the cache when a compile added to it.
static void collect(MatPreviewGpu* mp) {
    while (mp->warm_next > 0 && mp->warm_next < (int)(sizeof warm_pipes / sizeof warm_pipes[0]) && busy_count(mp) < MP_MAX_BUSY) {
        const int* w = warm_pipes[mp->warm_next++];
        request(mp, SVMG_OPS, w[0], w[1], w[2]);
    }
    for (int i = 0; i < MP_PIPES; i++) {
        MpPipe* p = &mp->pipes[i];
        if (p->thread && tl_atomic_load(&p->state) != MP_BUSY) {
            tl_thread_join(p->thread);
            p->thread = NULL;
            mp->cache_dirty = true;
            fprintf(stderr, "[Tlender] Prévia do material: pipeline (grupos de nodes 0x%04x%s%s) %s em %.2f s\n", p->mask,
                    p->ext ? ", estendido" : "", p->xray ? ", raio X" : "", p->pipe ? "pronto" : "falhou", p->seconds);
        }
    }
    if (mp->cache_dirty && mp->cache && mp->cache_path[0] && busy_count(mp) == 0) {
        size_t n = 0;
        if (vkGetPipelineCacheData(mp->ctx->device, mp->cache, &n, NULL) == VK_SUCCESS && n) {
            void* data = malloc(n);
            if (data && vkGetPipelineCacheData(mp->ctx->device, mp->cache, &n, data) == VK_SUCCESS) {
                FILE* f = tl_fopen(mp->cache_path, "wb");
                if (f) {
                    fwrite(data, 1, n, f);
                    fclose(f);
                }
            }
            free(data);
        }
        mp->cache_dirty = false;
    }
}

void rnd_mp_set_cache(Renderer* r, const char* path) {
    MatPreviewGpu* mp = r->mp;
    if (!mp || mp->cache) return;
    snprintf(mp->cache_path, sizeof mp->cache_path, "%s", path ? path : "");
    spirv_spec_dir(mp->cache_path, mp->spv_dir, sizeof mp->spv_dir);
    VkPipelineCacheCreateInfo ci = { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
    void* data = NULL;
    FILE* f = mp->cache_path[0] ? tl_fopen(mp->cache_path, "rb") : NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        VkPhysicalDeviceProperties pr;
        vkGetPhysicalDeviceProperties(mp->ctx->gpu, &pr);
        if (n > (long)(16 + VK_UUID_SIZE) && (data = malloc((size_t)n)) && fread(data, 1, (size_t)n, f) == (size_t)n) {
            uint32_t h[4];
            memcpy(h, data, sizeof h);
            if (h[1] == VK_PIPELINE_CACHE_HEADER_VERSION_ONE && h[2] == pr.vendorID && h[3] == pr.deviceID &&
                memcmp((uint8_t*)data + 16, pr.pipelineCacheUUID, VK_UUID_SIZE) == 0) {
                ci.initialDataSize = (size_t)n;
                ci.pInitialData = data;
            }
        }
        fclose(f);
    }
    if (vkCreatePipelineCache(mp->ctx->device, &ci, NULL, &mp->cache) != VK_SUCCESS) mp->cache = VK_NULL_HANDLE;
    free(data);
    // Warm up the pipeline with every node group (the fallback while a scene's own compiles), before anyone asks
    request(mp, SVMG_OPS, 0, 0, 0);
    mp->warm_next = 1; // the others as threads free up (collect)
}

bool rnd_mp_compiling(Renderer* r) { return r->mp && busy_count(r->mp) > 0; }
// Every frame: the start-up warm-up goes on even while no view shows the Material Preview
void rnd_mp_warm(Renderer* r) {
    if (r->mp && r->mp->warm_next > 0) collect(r->mp);
}

// --- Setup ---

bool rnd_mp_init(Renderer* r, VkCtx* ctx) {
    if (getenv("TLENDER_MATPREVIEW_OFF")) return true; // A/B measurements: the plain colors of before
    MatPreviewGpu* mp = calloc(1, sizeof *mp);
    if (!mp) return false;
    mp->ctx = ctx;
    VkDescriptorSetLayout view = renderer_view_set_layout(r, ctx);
    VkDescriptorSetLayoutBinding b[2];
    memset(b, 0, sizeof b);
    for (int i = 0; i < 2; i++) {
        b[i].binding = (uint32_t)i;
        b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo sci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    sci.bindingCount = 2;
    sci.pBindings = b;
    if (!view || vkCreateDescriptorSetLayout(ctx->device, &sci, NULL, &mp->set_layout) != VK_SUCCESS) {
        free(mp);
        return false;
    }
    // The push range of every renderer layout: set 0 (the view block) stays bound across the shade pipelines
    VkPushConstantRange range = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 128 };
    VkDescriptorSetLayout sets[2] = { view, mp->set_layout };
    VkPipelineLayoutCreateInfo li = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    li.setLayoutCount = 2;
    li.pSetLayouts = sets;
    li.pushConstantRangeCount = 1;
    li.pPushConstantRanges = &range;
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * 2 * TL_FRAMES_IN_FLIGHT };
    VkDescriptorPoolCreateInfo pci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pci.maxSets = 2 * TL_FRAMES_IN_FLIGHT;
    pci.poolSizeCount = 1;
    pci.pPoolSizes = &ps;
    VkDescriptorSetLayout sl[TL_FRAMES_IN_FLIGHT];
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) sl[i] = mp->set_layout;
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorSetCount = TL_FRAMES_IN_FLIGHT;
    ai.pSetLayouts = sl;
    bool ok = vkCreatePipelineLayout(ctx->device, &li, NULL, &mp->layout) == VK_SUCCESS &&
              vkCreateDescriptorPool(ctx->device, &pci, NULL, &mp->pool) == VK_SUCCESS;
    for (int u = 0; ok && u < 2; u++) {
        ai.descriptorPool = mp->pool;
        ok = vkAllocateDescriptorSets(ctx->device, &ai, mp->unit[u].sets) == VK_SUCCESS;
    }
    r->mp = mp;
    if (!ok) {
        rnd_mp_shutdown(r, ctx);
        return false;
    }
    return true;
}

void rnd_mp_shutdown(Renderer* r, VkCtx* ctx) {
    MatPreviewGpu* mp = r->mp;
    if (!mp) return;
    mp->warm_next = 0; // no more warm-up
    for (int i = 0; i < MP_PIPES; i++)
        if (mp->pipes[i].thread) tl_thread_join(mp->pipes[i].thread), mp->pipes[i].thread = NULL;
    mp->cache_dirty = true;
    collect(mp);
    for (int i = 0; i < MP_PIPES; i++)
        if (mp->pipes[i].pipe) vkDestroyPipeline(ctx->device, mp->pipes[i].pipe, NULL);
    if (mp->cache) vkDestroyPipelineCache(ctx->device, mp->cache, NULL);
    for (int u = 0; u < 2; u++) {
        gpu_buffer_destroy(ctx, &mp->unit[u].kf);
        gpu_buffer_destroy(ctx, &mp->unit[u].tex);
        matpreview_free(&mp->unit[u].block);
    }
    if (mp->pool) vkDestroyDescriptorPool(ctx->device, mp->pool, NULL);
    if (mp->layout) vkDestroyPipelineLayout(ctx->device, mp->layout, NULL);
    if (mp->set_layout) vkDestroyDescriptorSetLayout(ctx->device, mp->set_layout, NULL);
    free(mp);
    r->mp = NULL;
}

// --- The blocks ---

static bool build_unit(const Scene* s, MatPreviewBlock* b, bool texels, int unit) {
    return unit ? matpreview_build_channels(s, b, texels) : matpreview_build_ex(s, b, texels);
}

static void prepare_unit(Renderer* r, VkCtx* ctx, Scene* s, int unit) {
    MatPreviewGpu* mp = r->mp;
    MpUnit* u = &mp->unit[unit];
    uint64_t key = matpreview_materials_key(s);
    if (unit) { // matpreview_build_channels's key
        int per = MCH_COUNT;
        const uint8_t* p = (const uint8_t*)&per;
        for (size_t i = 0; i < sizeof per; i++) key = (key ^ p[i]) * 1099511628211ull;
    }
    bool rebuilt = false, tex_fresh = false;
    uint64_t okey = 0; // matpreview_objects_key, once a frame
    if (!u->have || key != u->block.key) {
        double t0 = tl_time_seconds();
        MatPreviewBlock nb;
        if (!build_unit(s, &nb, false, unit)) return; // out of memory: the last block stays
        if (nb.tex_key != u->tex_key || !u->tex.buffer) { // other images (or reloaded ones): their texels too
            matpreview_free(&nb);
            if (!build_unit(s, &nb, true, unit)) return;
        }
        matpreview_free(&u->block);
        u->block = nb;
        u->build_ms = (tl_time_seconds() - t0) * 1000.0;
        rebuilt = true;
    }
    MatPreviewBlock* b = &u->block;
    VkBufferUsageFlags use = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (rebuilt) {
        if (!rnd_device_buffer_min(r, ctx, &u->kf, sizeof(float) * (VkDeviceSize)b->nf, use) ||
            !rnd_upload_data(r, ctx, u->kf.buffer, 0, b->f, sizeof(float) * (VkDeviceSize)b->nf)) {
            u->have = false;
            return;
        }
        if (b->tex) { // built with its texels: they changed
            tex_fresh = true;
            if (!rnd_device_buffer_min(r, ctx, &u->tex, sizeof(uint32_t) * (VkDeviceSize)b->ntex, use) ||
                !rnd_upload_data(r, ctx, u->tex.buffer, 0, b->tex, sizeof(uint32_t) * (VkDeviceSize)b->ntex)) {
                u->have = false;
                return;
            }
            u->tex_key = b->tex_key;
            free(b->tex); // on the GPU now
            b->tex = NULL;
        }
        u->have = true;
    } else if (b->nobj == s->object_count && (okey = matpreview_objects_key(s)) != b->obj_key) { // moved objects: their records
        matpreview_write_objects(s, b->f + b->obj_off);
        b->obj_key = okey;
        rnd_upload_data(r, ctx, u->kf.buffer, sizeof(float) * (VkDeviceSize)b->obj_off, b->f + b->obj_off,
                        sizeof(float) * (VkDeviceSize)b->nobj * KOBJ_SIZE);
    }
    // The images made on the GPU (the Texture Graph's live outputs): copied into the texels buffer when they changed,
    // or when the buffer was made again (rebuilt with texels: zeros there)
    for (int k = 0; u->have && k < b->ngpu; k++) {
        ImageGpuSource gs;
        if (!image_gpu_source((const TlImage*)b->gpu_img[k], &gs) || gs.bytes != (uint64_t)b->gpu_words[k] * 4) continue;
        if (!tex_fresh && gs.rev == b->gpu_rev[k]) continue;
        if (rnd_queue_copy(r, (VkBuffer)gs.buffer, 0, u->tex.buffer, sizeof(uint32_t) * (VkDeviceSize)b->gpu_at[k], gs.bytes)) {
            b->gpu_rev[k] = gs.rev;
            mp->gpu_copies++;
            mp->gpu_copy_mb += (double)gs.bytes / (1024.0 * 1024.0);
        }
    }
    // This frame's set 1 (the slot's last frame is done: vkctx_begin_frame waited for it)
    VkDescriptorBufferInfo bi[2] = { { u->kf.buffer, 0, VK_WHOLE_SIZE }, { u->tex.buffer, 0, VK_WHOLE_SIZE } };
    VkWriteDescriptorSet w[2];
    memset(w, 0, sizeof w);
    for (int i = 0; i < 2; i++) {
        w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[i].dstSet = u->sets[ctx->frame];
        w[i].dstBinding = (uint32_t)i;
        w[i].descriptorCount = 1;
        w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[i].pBufferInfo = &bi[i];
    }
    vkUpdateDescriptorSets(ctx->device, 2, w, 0, NULL);
}

void rnd_mp_prepare(Renderer* r, VkCtx* ctx, Scene* s, bool materials, bool channels) {
    MatPreviewGpu* mp = r->mp;
    if (!mp || (!materials && !channels)) return;
    collect(mp);
    if (materials) prepare_unit(r, ctx, s, 0);
    if (channels) prepare_unit(r, ctx, s, 1);
    // The UV maps of the meshes drawn (device memory, uploaded here: drawing is inside the render pass)
    int ninst = 0;
    CollInstance* inst = scene_coll_instances(s, false, &ninst);
    for (int i = 0; i < s->object_count + ninst; i++) {
        const Object* o = &s->objects[i < s->object_count ? i : inst[i - s->object_count].object];
        if ((i < s->object_count && !o->visible) || !object_has_mesh(o)) continue;
        const Mesh* dm = renderer_skinned(r, s, o) ? &s->meshes[o->mesh] : object_eval_mesh(s, o);
        VkBuffer vb;
        rnd_uv_buffer(r, ctx, dm, &s->meshes[o->mesh], true, &vb);
    }
    free(inst);
}

void rnd_mp_attr_names(const Renderer* r, int* n, const char (**names)[64], const bool** color) {
    const MatPreviewGpu* mp = r->mp;
    bool have = mp && mp->unit[0].have;
    *n = have ? mp->unit[0].block.nattr : 0;
    *names = have ? (const char(*)[64])mp->unit[0].block.attr_name : NULL;
    *color = have ? mp->unit[0].block.attr_color : NULL;
}

// --- Drawing ---

VkPipeline rnd_mp_pipeline(Renderer* r, const View3D* v, bool xray, int unit) {
    MatPreviewGpu* mp = r->mp;
    if (!mp || !mp->unit[unit].have) return VK_NULL_HANDLE;
    const MatPreviewBlock* b = &mp->unit[unit].block;
    unsigned need = b->node_groups;
    int ext = b->extended ? 1 : 0, cull = v->shade.backface_culling ? 1 : 0, xr = xray ? 1 : 0;
    MpPipe* p = find_pipe(mp, need, ext, xr, cull);
    if (p && tl_atomic_load(&p->state) == MP_READY) return p->pipe;
    if (!p) request(mp, need, ext, xr, cull);
    // A ready pipeline that carries every group (and module) this scene needs draws until its own is ready
    for (int i = 0; i < MP_PIPES; i++) {
        MpPipe* q = &mp->pipes[i];
        if (tl_atomic_load(&q->state) == MP_READY && q->xray == xr && q->cull == cull && q->ext >= ext && (q->mask & need) == need)
            return q->pipe;
    }
    return VK_NULL_HANDLE;
}

bool rnd_mp_begin(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, VkPipeline pipe, int unit) {
    MatPreviewGpu* mp = r->mp;
    if (!mp || !pipe) return false;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mp->layout, 1, 1, &mp->unit[unit].sets[ctx->frame], 0, NULL);
    return true;
}

bool rnd_mp_material(Renderer* r, int mat) {
    MatPreviewGpu* mp = r->mp;
    return mp && mp->unit[0].have && mat >= 0 && mat < mp->unit[0].block.nmat &&
           (mp->unit[0].block.mat_flags[mat] & MATPREVIEW_SURFACE);
}

bool rnd_mp_channels_ready(Renderer* r, const Scene* s) {
    MatPreviewGpu* mp = r->mp;
    return mp && mp->unit[1].have && mp->unit[1].block.nmat == s->material_count * MCH_COUNT;
}

static void push_info(Renderer* r, VkCommandBuffer cmd, const View3D* v, mat4 model, const int32_t info[4]) {
    MpPush p;
    mat4 mvp = mat4_mul(v->viewproj, model);
    memcpy(p.mvp, mvp.m, sizeof p.mvp);
    float* rows[3] = { p.m0, p.m1, p.m2 };
    for (int rr = 0; rr < 3; rr++)
        for (int c = 0; c < 4; c++) rows[rr][c] = model.m[c * 4 + rr];
    memcpy(p.info, info, sizeof p.info);
    vkCmdPushConstants(cmd, r->mp->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
}

void rnd_mp_push(Renderer* r, VkCommandBuffer cmd, const View3D* v, mat4 model, int mat, int object) {
    int32_t info[4] = { mat, object, mat4_det3(model) < 0.0f ? 1 : 0, 0 };
    push_info(r, cmd, v, model, info);
}

// matpreview.frag's channel mode (info.z bit 1): the record's emission is the value, shown as its display (bits 2-3)
// times the scale (info.w: the float's bits), lit like Solid.
void rnd_mp_push_channel(Renderer* r, VkCommandBuffer cmd, const View3D* v, mat4 model, int mat, int channel, int object) {
    const MatPreviewBlock* b = &r->mp->unit[1].block;
    int rec = mat * MCH_COUNT + channel;
    bool in = rec >= 0 && rec < b->nmat && b->ch_scale && b->ch_display;
    float scale = in ? b->ch_scale[rec] : 1.0f;
    int display = in ? b->ch_display[rec] : MCH_SHOW_DATA;
    int32_t sbits;
    memcpy(&sbits, &scale, sizeof sbits);
    int32_t info[4] = { rec, object, (mat4_det3(model) < 0.0f ? 1 : 0) | 2 | display << 2, sbits };
    push_info(r, cmd, v, model, info);
}

double rnd_mp_build_ms(const Renderer* r) { return r->mp ? r->mp->unit[0].build_ms : 0.0; }

void renderer_matpreview_cache(Renderer* r, const char* path) { rnd_mp_set_cache(r, path); }

bool renderer_matpreview_waiting(Renderer* r, const View3D* v) {
    return r->mp && r->mp->unit[0].have && busy_count(r->mp) > 0 && rnd_mp_pipeline(r, v, false, 0) == VK_NULL_HANDLE;
}

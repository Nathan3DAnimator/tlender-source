// Colliders as signed distance grids made on the GPU (sdf_gpu.h, shaders/sdf_build.comp).
#include "sdf_gpu.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const uint32_t sdf_build_spv[] =
#include "sdf_build.comp.inc"
    ;
static const uint32_t sdf_stamp_spv[] =
#include "sdf_stamp.comp.inc"
    ;

typedef struct SdfBuf {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceSize size;
    void* map;
} SdfBuf;

struct SdfDevice {
    VkPhysicalDevice gpu;
    VkDevice device;
    VkQueue queue;
    uint32_t family;
    VkCommandPool pool;
    VkFence fence;
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    VkDescriptorPool dpool;
    // the stamp into a solver's solid grids (sdf_stamp.comp)
    VkDescriptorSetLayout stamp_dsl;
    VkPipelineLayout stamp_layout;
    VkPipeline stamp_pipeline;
    VkQueryPool qpool;
    VkPhysicalDeviceMemoryProperties mem;
    float ts_period;
    uint64_t serial;
};

struct SdfMesh {
    SdfBuf tris, prev;
    uint32_t ntris, nverts;
    bool has_prev;
    float world_prev[12];
    // a static mesh's last record (sdf_mesh_set_static)
    uint64_t static_key, built_key;
    const struct SdfSet* built_set;
    uint64_t built_serial;
    int built_offset;
    SdfGridDesc built_grid;
    float built_world[12];
};

struct SdfSet {
    SdfBuf buf;                           // header + cells (device)
    SdfBuf key[SDF_MAX_COLLIDERS];        // uint per cell
    SdfBuf wind[SDF_MAX_COLLIDERS];       // int per cell
    VkDescriptorSet ds[SDF_MAX_COLLIDERS];
    SdfGridDesc grid[SDF_MAX_COLLIDERS];
    int offset[SDF_MAX_COLLIDERS];        // first float of the cells
    float header[SDF_HEADER_FLOATS];
    int count;
    uint64_t serial;
};

typedef struct SdfPush {
    float lo_cell[4];
    int32_t dim_off[4];
    float par[4];
    int32_t cnt[4];
} SdfPush;

static void buf_destroy(SdfDevice* d, SdfBuf* b) {
    if (b->buf) vkDestroyBuffer(d->device, b->buf, NULL);
    if (b->mem) vkFreeMemory(d->device, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

static bool buf_create(SdfDevice* d, SdfBuf* b, VkDeviceSize size, bool host) {
    memset(b, 0, sizeof *b);
    if (size < 16) size = 16;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(d->device, &bi, NULL, &b->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(d->device, b->buf, &req);
    VkMemoryPropertyFlags want = host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                      : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < d->mem.memoryTypeCount && type == UINT32_MAX; i++)
        if ((req.memoryTypeBits & (1u << i)) && (d->mem.memoryTypes[i].propertyFlags & want) == want) type = i;
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    if (type == UINT32_MAX || vkAllocateMemory(d->device, &ai, NULL, &b->mem) != VK_SUCCESS) {
        vkDestroyBuffer(d->device, b->buf, NULL);
        memset(b, 0, sizeof *b);
        return false;
    }
    vkBindBufferMemory(d->device, b->buf, b->mem, 0);
    b->size = size;
    if (host && vkMapMemory(d->device, b->mem, 0, size, 0, &b->map) != VK_SUCCESS) {
        buf_destroy(d, b);
        return false;
    }
    return true;
}

// A buffer of at least `size` (grown by half more; the old one is destroyed with the device idle).
static bool buf_fit(SdfDevice* d, SdfBuf* b, VkDeviceSize size, bool* changed) {
    if (b->buf && b->size >= size) return true;
    vkDeviceWaitIdle(d->device);
    buf_destroy(d, b);
    if (changed) *changed = true;
    return buf_create(d, b, size + size / 2, false);
}

static VkCommandBuffer once_begin(SdfDevice* d) {
    VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    ai.commandPool = d->pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd;
    if (vkAllocateCommandBuffers(d->device, &ai, &cmd) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    return cmd;
}

static bool once_end(SdfDevice* d, VkCommandBuffer cmd) {
    vkEndCommandBuffer(cmd);
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    vkResetFences(d->device, 1, &d->fence);
    bool ok = vkQueueSubmit(d->queue, 1, &si, d->fence) == VK_SUCCESS &&
              vkWaitForFences(d->device, 1, &d->fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
    vkFreeCommandBuffers(d->device, d->pool, 1, &cmd);
    return ok;
}

void sdf_grid_fit(vec3 lo, vec3 hi, float cell, int max_axis, int band_cells, SdfGridDesc* g) {
    if (!(cell > 1e-5f)) cell = 1e-5f;
    if (max_axis < 4) max_axis = 4;
    if (band_cells < 1) band_cells = 1;
    float ext[3] = { hi.x - lo.x, hi.y - lo.y, hi.z - lo.z };
    for (int a = 0; a < 3; a++)
        if (!(ext[a] > 0.0f)) ext[a] = 0.0f;
    int dim[3];
    for (int tries = 0; tries < 64; tries++) {
        double cells = 1.0;
        bool fits = true;
        for (int a = 0; a < 3; a++) {
            dim[a] = (int)ceilf(ext[a] / cell) + 1 + 2 * (band_cells + 1);
            fits = fits && dim[a] <= max_axis;
            cells *= dim[a];
        }
        if (fits && cells <= (double)SDF_MAX_CELLS) break;
        cell *= 1.15f;
    }
    g->cell = cell;
    for (int a = 0; a < 3; a++) g->dim[a] = dim[a];
    float m = (float)(band_cells + 1) * cell;
    g->lo = v3(lo.x - m, lo.y - m, lo.z - m);
    g->band = (float)band_cells * cell;
}

SdfDevice* sdf_device_create(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family) {
    SdfDevice* d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->gpu = gpu, d->device = device, d->queue = queue, d->family = family;
    vkGetPhysicalDeviceMemoryProperties(gpu, &d->mem);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    d->ts_period = props.limits.timestampPeriod;
    bool ok = true;
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pi.queueFamilyIndex = family;
    ok = ok && vkCreateCommandPool(device, &pi, NULL, &d->pool) == VK_SUCCESS;
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    ok = ok && vkCreateFence(device, &fi, NULL, &d->fence) == VK_SUCCESS;
    VkDescriptorSetLayoutBinding b[6];
    for (int i = 0; i < 6; i++)
        b[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = 6;
    li.pBindings = b;
    ok = ok && vkCreateDescriptorSetLayout(device, &li, NULL, &d->dsl) == VK_SUCCESS;
    VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SdfPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &d->dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pr;
    ok = ok && vkCreatePipelineLayout(device, &pli, NULL, &d->layout) == VK_SUCCESS;
    VkShaderModuleCreateInfo si = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    si.codeSize = sizeof sdf_build_spv;
    si.pCode = sdf_build_spv;
    VkShaderModule mod = VK_NULL_HANDLE;
    ok = ok && vkCreateShaderModule(device, &si, NULL, &mod) == VK_SUCCESS;
    VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = mod;
    ci.stage.pName = "main";
    ci.layout = d->layout;
    ok = ok && vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &ci, NULL, &d->pipeline) == VK_SUCCESS;
    if (mod) vkDestroyShaderModule(device, mod, NULL);
    { // the stamp
        VkDescriptorSetLayoutBinding sb[4];
        for (int i = 0; i < 4; i++)
            sb[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
        li.bindingCount = 4;
        li.pBindings = sb;
        ok = ok && vkCreateDescriptorSetLayout(device, &li, NULL, &d->stamp_dsl) == VK_SUCCESS;
        VkPushConstantRange spr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 48 };
        pli.pSetLayouts = &d->stamp_dsl;
        pli.pPushConstantRanges = &spr;
        ok = ok && vkCreatePipelineLayout(device, &pli, NULL, &d->stamp_layout) == VK_SUCCESS;
        si.codeSize = sizeof sdf_stamp_spv;
        si.pCode = sdf_stamp_spv;
        VkShaderModule smod = VK_NULL_HANDLE;
        ok = ok && vkCreateShaderModule(device, &si, NULL, &smod) == VK_SUCCESS;
        ci.stage.module = smod;
        ci.layout = d->stamp_layout;
        ok = ok && vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &ci, NULL, &d->stamp_pipeline) == VK_SUCCESS;
        if (smod) vkDestroyShaderModule(device, smod, NULL);
    }
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 6 * 64 };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dpi.maxSets = 64;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    ok = ok && vkCreateDescriptorPool(device, &dpi, NULL, &d->dpool) == VK_SUCCESS;
    VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qi.queryCount = 2;
    if (ok && vkCreateQueryPool(device, &qi, NULL, &d->qpool) != VK_SUCCESS) d->qpool = VK_NULL_HANDLE; // no timings
    if (!ok) {
        sdf_device_destroy(d);
        return NULL;
    }
    return d;
}

void sdf_device_destroy(SdfDevice* d) {
    if (!d) return;
    vkDeviceWaitIdle(d->device);
    if (d->qpool) vkDestroyQueryPool(d->device, d->qpool, NULL);
    if (d->dpool) vkDestroyDescriptorPool(d->device, d->dpool, NULL);
    if (d->stamp_pipeline) vkDestroyPipeline(d->device, d->stamp_pipeline, NULL);
    if (d->stamp_layout) vkDestroyPipelineLayout(d->device, d->stamp_layout, NULL);
    if (d->stamp_dsl) vkDestroyDescriptorSetLayout(d->device, d->stamp_dsl, NULL);
    if (d->pipeline) vkDestroyPipeline(d->device, d->pipeline, NULL);
    if (d->layout) vkDestroyPipelineLayout(d->device, d->layout, NULL);
    if (d->dsl) vkDestroyDescriptorSetLayout(d->device, d->dsl, NULL);
    if (d->fence) vkDestroyFence(d->device, d->fence, NULL);
    if (d->pool) vkDestroyCommandPool(d->device, d->pool, NULL);
    free(d);
}

SdfMesh* sdf_mesh_create(SdfDevice* d, const uint32_t* tris, uint32_t ntris, uint32_t nverts) {
    if (!d || !tris || !ntris || !nverts || ntris > SDF_MAX_TRIS) return NULL;
    SdfMesh* m = calloc(1, sizeof *m);
    if (!m) return NULL;
    SdfBuf stage = { 0 };
    VkDeviceSize bytes = (VkDeviceSize)ntris * 12;
    bool ok = buf_create(d, &m->tris, bytes, false) && buf_create(d, &m->prev, (VkDeviceSize)nverts * 12, false) &&
              buf_create(d, &stage, bytes, true);
    if (ok) {
        memcpy(stage.map, tris, (size_t)bytes);
        VkCommandBuffer cmd = once_begin(d);
        ok = cmd != VK_NULL_HANDLE;
        if (ok) {
            VkBufferCopy c = { 0, 0, bytes };
            vkCmdCopyBuffer(cmd, stage.buf, m->tris.buf, 1, &c);
            ok = once_end(d, cmd);
        }
    }
    buf_destroy(d, &stage);
    if (!ok) {
        buf_destroy(d, &m->tris);
        buf_destroy(d, &m->prev);
        free(m);
        return NULL;
    }
    m->ntris = ntris;
    m->nverts = nverts;
    return m;
}

void sdf_mesh_free(SdfDevice* d, SdfMesh* m) {
    if (!d || !m) return;
    vkDeviceWaitIdle(d->device);
    buf_destroy(d, &m->tris);
    buf_destroy(d, &m->prev);
    free(m);
}

void sdf_mesh_reset(SdfMesh* m) {
    if (m) m->has_prev = false;
}

void sdf_mesh_set_static(SdfMesh* m, uint64_t key) {
    if (m) m->static_key = key;
}

struct SdfPoints {
    SdfBuf buf;
    uint32_t n;
};

SdfPoints* sdf_points_create(SdfDevice* d, const vec3* p, uint32_t n) {
    if (!d || !p || !n) return NULL;
    SdfPoints* pts = calloc(1, sizeof *pts);
    if (!pts || !buf_create(d, &pts->buf, (VkDeviceSize)n * 12, true)) {
        free(pts);
        return NULL;
    }
    pts->n = n;
    memcpy(pts->buf.map, p, (size_t)n * 12);
    return pts;
}

void sdf_points_update(SdfPoints* pts, const vec3* p) {
    if (pts && p) memcpy(pts->buf.map, p, (size_t)pts->n * 12);
}

VkBuffer sdf_points_buffer(const SdfPoints* pts) { return pts ? pts->buf.buf : VK_NULL_HANDLE; }

void sdf_points_free(SdfDevice* d, SdfPoints* pts) {
    if (!d || !pts) return;
    vkDeviceWaitIdle(d->device);
    buf_destroy(d, &pts->buf);
    free(pts);
}

SdfSet* sdf_set_create(SdfDevice* d) {
    if (!d) return NULL;
    SdfSet* s = calloc(1, sizeof *s);
    if (!s) return NULL;
    VkDescriptorSetLayout l[SDF_MAX_COLLIDERS];
    for (int i = 0; i < SDF_MAX_COLLIDERS; i++) l[i] = d->dsl;
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = d->dpool;
    ai.descriptorSetCount = SDF_MAX_COLLIDERS;
    ai.pSetLayouts = l;
    if (vkAllocateDescriptorSets(d->device, &ai, s->ds) != VK_SUCCESS || !sdf_set_clear(d, s)) {
        sdf_set_free(d, s);
        return NULL;
    }
    return s;
}

void sdf_set_free(SdfDevice* d, SdfSet* s) {
    if (!d || !s) return;
    vkDeviceWaitIdle(d->device);
    if (s->ds[0]) vkFreeDescriptorSets(d->device, d->dpool, SDF_MAX_COLLIDERS, s->ds);
    buf_destroy(d, &s->buf);
    for (int i = 0; i < SDF_MAX_COLLIDERS; i++) buf_destroy(d, &s->key[i]), buf_destroy(d, &s->wind[i]);
    free(s);
}

static void header_put_int(float* f, int v) { memcpy(f, &v, 4); }

bool sdf_set_layout(SdfDevice* d, SdfSet* s, const SdfGridDesc* g, int n) {
    if (!d || !s || n < 0 || n > SDF_MAX_COLLIDERS) return false;
    size_t floats = SDF_HEADER_FLOATS;
    for (int i = 0; i < n; i++) {
        size_t cells = (size_t)g[i].dim[0] * g[i].dim[1] * g[i].dim[2];
        if (g[i].dim[0] < 1 || g[i].dim[1] < 1 || g[i].dim[2] < 1 || cells > SDF_MAX_CELLS) return false;
        s->offset[i] = (int)floats;
        floats += cells * 4;
    }
    bool changed = false;
    if (!buf_fit(d, &s->buf, (VkDeviceSize)floats * 4, &changed)) return false;
    if (changed) s->serial = ++d->serial;
    for (int i = 0; i < n; i++) {
        VkDeviceSize b = (VkDeviceSize)g[i].dim[0] * g[i].dim[1] * g[i].dim[2] * 4;
        if (!buf_fit(d, &s->key[i], b, NULL) || !buf_fit(d, &s->wind[i], b, NULL)) return false;
        s->grid[i] = g[i];
    }
    s->count = n;
    memset(s->header, 0, sizeof s->header);
    header_put_int(&s->header[0], n);
    header_put_int(&s->header[1], (int)s->serial);
    for (int i = 0; i < n; i++) {
        float* h = &s->header[SDF_HDR + i * SDF_COL_STRIDE];
        h[0] = g[i].lo.x, h[1] = g[i].lo.y, h[2] = g[i].lo.z, h[3] = g[i].cell;
        for (int a = 0; a < 3; a++) header_put_int(&h[4 + a], g[i].dim[a]);
        header_put_int(&h[7], s->offset[i]);
        h[8] = g[i].band, h[9] = g[i].friction;
        header_put_int(&h[10], g[i].object);
        h[11] = g[i].thickness;
        header_put_int(&h[12], g[i].kind);
    }
    return true;
}

bool sdf_set_clear(SdfDevice* d, SdfSet* s) {
    if (!sdf_set_layout(d, s, NULL, 0)) return false;
    VkCommandBuffer cmd = once_begin(d);
    if (!cmd) return false;
    sdf_set_finish(d, s, cmd);
    return once_end(d, cmd);
}

static void barrier(VkCommandBuffer cmd, VkPipelineStageFlags from, VkAccessFlags src, VkPipelineStageFlags to, VkAccessFlags dst) {
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = src;
    mb.dstAccessMask = dst;
    vkCmdPipelineBarrier(cmd, from, to, 0, 1, &mb, 0, NULL, 0, NULL);
}

void sdf_set_record(SdfDevice* d, SdfSet* s, VkCommandBuffer cmd, int i, SdfMesh* m, VkBuffer positions,
                    const float to_world[12], float dt) {
    if (!d || !s || !m || i < 0 || i >= s->count || !positions) return;
    const SdfGridDesc* g = &s->grid[i];
    uint32_t cells = (uint32_t)(g->dim[0] * g->dim[1] * g->dim[2]);
    // the matrices of this collider (the rest of the header goes at the finish)
    float* h = &s->header[SDF_HDR + i * SDF_COL_STRIDE];
    // a static mesh already in this place of the buffer: nothing to make (no velocity: it did not move)
    bool same = m->static_key && m->built_key == m->static_key && m->built_set == s && m->built_serial == s->serial &&
                m->built_offset == s->offset[i] && !memcmp(m->built_world, to_world, sizeof m->built_world) &&
                !memcmp(m->built_grid.dim, g->dim, sizeof g->dim) && m->built_grid.cell == g->cell && m->built_grid.band == g->band &&
                m->built_grid.thickness == g->thickness && m->built_grid.spread == g->spread && m->built_grid.lo.x == g->lo.x &&
                m->built_grid.lo.y == g->lo.y && m->built_grid.lo.z == g->lo.z;
    if (same) {
        memcpy(&h[16], to_world, sizeof(float) * 12);
        memcpy(&h[28], to_world, sizeof(float) * 12);
        return;
    }
    m->built_key = m->static_key, m->built_set = s, m->built_serial = s->serial, m->built_offset = s->offset[i], m->built_grid = *g;
    memcpy(m->built_world, to_world, sizeof m->built_world);
    memcpy(&h[16], to_world, sizeof(float) * 12);
    memcpy(&h[28], m->has_prev ? m->world_prev : to_world, sizeof(float) * 12);
    vkCmdUpdateBuffer(cmd, s->buf.buf, (VkDeviceSize)(SDF_HDR + i * SDF_COL_STRIDE + 16) * 4, sizeof(float) * 24, &h[16]);
    vkCmdFillBuffer(cmd, s->key[i].buf, 0, (VkDeviceSize)cells * 4, 0xffffffffu);
    vkCmdFillBuffer(cmd, s->wind[i].buf, 0, (VkDeviceSize)cells * 4, 0);
    VkDescriptorBufferInfo bi[6] = {
        { s->buf.buf, 0, VK_WHOLE_SIZE },  { positions, 0, VK_WHOLE_SIZE },   { m->has_prev ? m->prev.buf : positions, 0, VK_WHOLE_SIZE },
        { m->tris.buf, 0, VK_WHOLE_SIZE }, { s->key[i].buf, 0, VK_WHOLE_SIZE }, { s->wind[i].buf, 0, VK_WHOLE_SIZE },
    };
    VkWriteDescriptorSet w[6];
    for (int k = 0; k < 6; k++) {
        w[k] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        w[k].dstSet = s->ds[i];
        w[k].dstBinding = (uint32_t)k;
        w[k].descriptorCount = 1;
        w[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[k].pBufferInfo = &bi[k];
    }
    vkUpdateDescriptorSets(d->device, 6, w, 0, NULL);
    barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->layout, 0, 1, &s->ds[i], 0, NULL);
    SdfPush pc = { { g->lo.x, g->lo.y, g->lo.z, g->cell },
                   { g->dim[0], g->dim[1], g->dim[2], s->offset[i] },
                   { g->band, m->has_prev && dt > 0.0f ? 1.0f / dt : 0.0f, g->thickness, g->spread ? 1.0f : 0.0f },
                   { 0, (int32_t)m->ntris, SDF_HDR + i * SDF_COL_STRIDE, 0 } };
    uint32_t counts[3] = { m->ntris, (uint32_t)(g->dim[1] * g->dim[2]), cells };
    for (int mode = 0; mode < 3; mode++) {
        pc.cnt[0] = mode;
        vkCmdPushConstants(cmd, d->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cmd, (counts[mode] + 63) / 64, 1, 1);
        barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
    }
    if (g->spread) { // the distances beyond the band: strides from half the grid down to one cell, the last one twice
        int big = g->dim[0] > g->dim[1] ? g->dim[0] : g->dim[1];
        if (g->dim[2] > big) big = g->dim[2];
        int stride = 1;
        while (stride * 2 < big) stride *= 2;
        pc.cnt[0] = 3;
        for (int last = 0; last < 2;) {
            pc.cnt[3] = stride;
            vkCmdPushConstants(cmd, d->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
            vkCmdDispatch(cmd, (cells + 63) / 64, 1, 1);
            barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
            if (stride > 1) stride /= 2;
            else last++;
        }
    }
    // this frame's vertices are the next one's "last"
    VkBufferCopy c = { 0, 0, (VkDeviceSize)m->nverts * 12 };
    vkCmdCopyBuffer(cmd, positions, m->prev.buf, 1, &c);
    memcpy(m->world_prev, to_world, sizeof m->world_prev);
    m->has_prev = true;
}

void sdf_set_finish(SdfDevice* d, SdfSet* s, VkCommandBuffer cmd) {
    if (!d || !s) return;
    // the header without the matrices already written by the records (kept in s->header anyway: the same bytes)
    vkCmdUpdateBuffer(cmd, s->buf.buf, 0, sizeof s->header, s->header);
    barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT);
}

VkBuffer sdf_set_buffer(const SdfSet* s) { return s ? s->buf.buf : VK_NULL_HANDLE; }
VkDeviceSize sdf_set_bytes(const SdfSet* s) {
    if (!s) return 0;
    size_t floats = SDF_HEADER_FLOATS;
    for (int i = 0; i < s->count; i++) floats += (size_t)s->grid[i].dim[0] * s->grid[i].dim[1] * s->grid[i].dim[2] * 4;
    return (VkDeviceSize)floats * 4;
}
uint64_t sdf_set_serial(const SdfSet* s) { return s ? s->serial : 0; }
int sdf_set_count(const SdfSet* s) { return s ? s->count : 0; }
const SdfGridDesc* sdf_set_grid(const SdfSet* s, int i) { return s && i >= 0 && i < s->count ? &s->grid[i] : NULL; }

struct SdfStamp {
    VkDescriptorSet ds;
};

SdfStamp* sdf_stamp_create(SdfDevice* d) {
    if (!d) return NULL;
    SdfStamp* st = calloc(1, sizeof *st);
    if (!st) return NULL;
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = d->dpool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &d->stamp_dsl;
    if (vkAllocateDescriptorSets(d->device, &ai, &st->ds) != VK_SUCCESS) {
        free(st);
        return NULL;
    }
    return st;
}

void sdf_stamp_free(SdfDevice* d, SdfStamp* st) {
    if (!d || !st) return;
    vkDeviceWaitIdle(d->device);
    vkFreeDescriptorSets(d->device, d->dpool, 1, &st->ds);
    free(st);
}

void sdf_stamp_record(SdfDevice* d, SdfStamp* st, VkCommandBuffer cmd, const SdfSet* set, const SdfStampGrid* g) {
    if (!d || !st || !set || !set->buf.buf || !g || g->nodes <= 0) return;
    VkDescriptorBufferInfo bi[4] = { { set->buf.buf, 0, VK_WHOLE_SIZE }, { g->src, 0, VK_WHOLE_SIZE }, { g->sphi, 0, VK_WHOLE_SIZE },
                                     { g->svel, 0, VK_WHOLE_SIZE } };
    VkWriteDescriptorSet w[4];
    for (int k = 0; k < 4; k++) {
        w[k] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        w[k].dstSet = st->ds;
        w[k].dstBinding = (uint32_t)k;
        w[k].descriptorCount = 1;
        w[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[k].pBufferInfo = &bi[k];
    }
    vkUpdateDescriptorSets(d->device, 4, w, 0, NULL);
    struct {
        int32_t dims[4], str[4];
        float oh[4];
    } pc = { { g->nx, g->ny, g->nz, g->nodes }, { g->sx, g->sy, 0, 0 }, { g->origin.x, g->origin.y, g->origin.z, g->h } };
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->stamp_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->stamp_layout, 0, 1, &st->ds, 0, NULL);
    vkCmdPushConstants(cmd, d->stamp_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cmd, ((uint32_t)g->nodes + 63) / 64, 1, 1);
    barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
}

bool sdf_device_run(SdfDevice* d, void (*fn)(VkCommandBuffer cmd, void* user), void* user, double* gpu_ms) {
    if (!d) return false;
    VkCommandBuffer cmd = once_begin(d);
    if (!cmd) return false;
    bool timed = gpu_ms && d->qpool;
    if (timed) {
        vkCmdResetQueryPool(cmd, d->qpool, 0, 2);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, d->qpool, 0);
    }
    fn(cmd, user);
    if (timed) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, d->qpool, 1);
    bool ok = once_end(d, cmd);
    if (gpu_ms) *gpu_ms = 0.0;
    if (ok && timed) {
        uint64_t ts[2] = { 0, 0 };
        if (vkGetQueryPoolResults(d->device, d->qpool, 0, 2, sizeof ts, ts, sizeof ts[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
            *gpu_ms = (double)(ts[1] - ts[0]) * d->ts_period * 1e-6;
    }
    return ok;
}

float* sdf_set_read(SdfDevice* d, SdfSet* s) {
    if (!d || !s || !s->buf.buf) return NULL;
    VkDeviceSize bytes = sdf_set_bytes(s);
    SdfBuf rb = { 0 };
    float* out = malloc((size_t)bytes);
    if (!out || !buf_create(d, &rb, bytes, true)) {
        free(out);
        return NULL;
    }
    VkCommandBuffer cmd = once_begin(d);
    bool ok = cmd != VK_NULL_HANDLE;
    if (ok) {
        VkBufferCopy c = { 0, 0, bytes };
        vkCmdCopyBuffer(cmd, s->buf.buf, rb.buf, 1, &c);
        ok = once_end(d, cmd);
    }
    if (ok) memcpy(out, rb.map, (size_t)bytes);
    buf_destroy(d, &rb);
    if (!ok) {
        free(out);
        return NULL;
    }
    return out;
}

static int header_int(const float* f) {
    int v;
    memcpy(&v, f, 4);
    return v;
}

bool sdf_buffer_sample(const float* set, vec3 p, float* dist, vec3* vel, vec3* normal, int* collider) {
    return sdf_buffer_sample_kind(set, SDF_KIND_COLLIDER, p, dist, vel, normal, collider);
}

bool sdf_buffer_sample_kind(const float* set, int kind, vec3 p, float* dist, vec3* vel, vec3* normal, int* collider) {
    int n = header_int(&set[0]);
    bool any = false;
    float best = 1e30f;
    for (int c = 0; c < n && c < SDF_MAX_COLLIDERS; c++) {
        const float* h = &set[SDF_HDR + c * SDF_COL_STRIDE];
        if (header_int(&h[12]) != kind) continue;
        int nx = header_int(&h[4]), ny = header_int(&h[5]), nz = header_int(&h[6]), off = header_int(&h[7]);
        float inv = 1.0f / h[3];
        float gx = (p.x - h[0]) * inv, gy = (p.y - h[1]) * inv, gz = (p.z - h[2]) * inv;
        if (gx < 0.0f || gy < 0.0f || gz < 0.0f || gx > (float)(nx - 1) || gy > (float)(ny - 1) || gz > (float)(nz - 1)) continue;
        int x = (int)gx, y = (int)gy, z = (int)gz;
        if (x > nx - 2) x = nx - 2;
        if (y > ny - 2) y = ny - 2;
        if (z > nz - 2) z = nz - 2;
        if (x < 0 || y < 0 || z < 0) continue; // a grid one cell thin
        float fx = gx - (float)x, fy = gy - (float)y, fz = gz - (float)z;
        const float* q[8];
        for (int k = 0; k < 8; k++)
            q[k] = &set[off + 4 * ((x + (k & 1)) + nx * ((y + ((k >> 1) & 1)) + ny * (z + (k >> 2))))];
        float w[8];
        for (int k = 0; k < 8; k++)
            w[k] = ((k & 1) ? fx : 1.0f - fx) * ((k & 2) ? fy : 1.0f - fy) * ((k & 4) ? fz : 1.0f - fz);
        float d = 0.0f;
        for (int k = 0; k < 8; k++) d += w[k] * q[k][3];
        if (d >= best) continue;
        best = d;
        any = true;
        if (collider) *collider = c;
        if (vel) {
            vec3 v = v3(0, 0, 0);
            for (int k = 0; k < 8; k++) v = v3_add(v, v3_scale(v3(q[k][0], q[k][1], q[k][2]), w[k]));
            *vel = v;
        }
        if (normal) { // the trilinear's gradient
            float gxx = 0.0f, gyy = 0.0f, gzz = 0.0f;
            for (int k = 0; k < 8; k++) {
                float sx = (k & 1) ? 1.0f : -1.0f, sy = (k & 2) ? 1.0f : -1.0f, sz = (k & 4) ? 1.0f : -1.0f;
                gxx += sx * ((k & 2) ? fy : 1.0f - fy) * ((k & 4) ? fz : 1.0f - fz) * q[k][3];
                gyy += sy * ((k & 1) ? fx : 1.0f - fx) * ((k & 4) ? fz : 1.0f - fz) * q[k][3];
                gzz += sz * ((k & 1) ? fx : 1.0f - fx) * ((k & 2) ? fy : 1.0f - fy) * q[k][3];
            }
            float len = sqrtf(gxx * gxx + gyy * gyy + gzz * gzz);
            *normal = len > 1e-12f ? v3(gxx / len, gyy / len, gzz / len) : v3(0, 0, 1);
        }
    }
    if (dist) *dist = best;
    return any;
}

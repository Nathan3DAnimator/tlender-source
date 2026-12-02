#include "skin.h"
#include "gpu_pipeline_cache.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

static const uint32_t skin_comp_spv[] =
#include "skin.comp.inc"
    ;

// ---------------------------------------------------------------------------
// Tables
// ---------------------------------------------------------------------------

void skin_tables_free(SkinTables* t) {
    free(t->vstart);
    free(t->infl);
    memset(t, 0, sizeof *t);
}

bool skin_tables_build(const Mesh* m, const DeformLayout* l, int limit, SkinTables* t) {
    skin_tables_free(t);
    uint32_t n = m->vert_count, total = l && m->infl_valid ? m->infl_start[n] : 0, widest = 0; // no layout: no bones
    for (uint32_t v = 0; v < n && total; v++) {
        uint32_t c = m->infl_start[v + 1] - m->infl_start[v];
        widest = c > widest ? c : widest;
    }
    t->vstart = malloc(sizeof *t->vstart * ((size_t)n + 1));
    t->infl = malloc(sizeof *t->infl * (total ? total : 1));
    SkinInfl* cand = malloc(sizeof *cand * (widest ? widest : 1));
    float* cw = malloc(sizeof *cw * (widest ? widest : 1));
    uint8_t* keep = malloc(widest ? widest : 1);
    if (!t->vstart || !t->infl || !cand || !cw || !keep) {
        free(cand);
        free(cw);
        free(keep);
        skin_tables_free(t);
        return false;
    }
    uint32_t out = 0;
    for (uint32_t v = 0; v < n; v++) {
        t->vstart[v] = out;
        uint32_t c = 0;
        float sum = 0.0f;
        for (uint32_t k = total ? m->infl_start[v] : 0; total && k < m->infl_start[v + 1]; k++) {
            int g = m->infl_group[k];
            if (g >= l->group_count || !l->gon[g]) continue;
            float w = m->infl_w[k];
            SkinInfl f = { l->gbase[g], w, 0.0f };
            if (l->gon[g] == 2 && m->infl_bseg) { // the two joints around the vertex (armature_deform's B-Bone blend)
                f.mat += m->infl_bseg[k];
                f.wb = w * m->infl_bblend[k];
                f.wa = w - f.wb;
            }
            cand[c] = f;
            cw[c++] = w;
            sum += w;
        }
        if (sum <= 1e-4f) continue; // stays at rest, as armature_deform leaves it
        memset(keep, 1, c);
        if (limit > 0 && c > (uint32_t)limit) {
            // Blender's Limit Total: the largest weights stay (the first of equal ones), in their order
            memset(keep, 0, c);
            for (int i = 0; i < limit; i++) {
                int best = -1;
                for (uint32_t j = 0; j < c; j++)
                    if (!keep[j] && (best < 0 || cw[j] > cw[best])) best = (int)j;
                keep[best] = 1;
            }
            sum = 0.0f;
            for (uint32_t j = 0; j < c; j++) sum += keep[j] ? cw[j] : 0.0f;
            t->over_limit++;
        }
        float inv = 1.0f / sum;
        for (uint32_t j = 0; j < c; j++) {
            if (!keep[j]) continue;
            SkinInfl f = cand[j];
            f.wa *= inv;
            f.wb *= inv;
            t->infl[out++] = f;
        }
    }
    t->vstart[n] = out;
    t->vert_count = n;
    t->infl_count = out;
    free(cand);
    free(cw);
    free(keep);
    return true;
}

bool skin_tables_add_dq_blend(SkinTables* t, const float* blend) {
    uint32_t n = t->vert_count, total = t->vstart ? t->vstart[n] : 0;
    if (!t->vstart || !blend) return false;
    SkinInfl* out = malloc(sizeof *out * ((size_t)total + n + 1));
    if (!out) return false;
    uint32_t w = 0;
    for (uint32_t v = 0; v < n; v++) {
        uint32_t k0 = t->vstart[v], k1 = t->vstart[v + 1];
        t->vstart[v] = w;
        for (uint32_t k = k0; k < k1; k++) out[w++] = t->infl[k];
        if (k1 > k0) out[w++] = (SkinInfl){ SKIN_INFL_DQ_BLEND, blend[v], 0.0f };
    }
    t->vstart[n] = w;
    free(t->infl);
    t->infl = out;
    t->infl_count = w;
    return true;
}

void skin_tables_deform(const SkinTables* t, const vec3* co, const float (*mats)[12], vec3* out) {
    for (uint32_t v = 0; v < t->vert_count; v++) {
        vec3 p = co[v];
        if (t->vstart[v + 1] == t->vstart[v]) {
            out[v] = p;
            continue;
        }
        float o[3] = { 0, 0, 0 };
        for (uint32_t k = t->vstart[v]; k < t->vstart[v + 1]; k++) {
            const SkinInfl* f = &t->infl[k];
            for (int r = 0; r < 3; r++) {
                const float* a = mats[f->mat] + r * 4;
                o[r] += f->wa * (a[0] * p.x + a[1] * p.y + a[2] * p.z + a[3]);
                if (f->wb != 0.0f) {
                    const float* b = mats[f->mat + 1] + r * 4;
                    o[r] += f->wb * (b[0] * p.x + b[1] * p.y + b[2] * p.z + b[3]);
                }
            }
        }
        out[v] = v3(o[0], o[1], o[2]);
    }
}

// ---------------------------------------------------------------------------
// Proxy
// ---------------------------------------------------------------------------

static uint64_t mix64(uint64_t h) {
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdull;
    h ^= h >> 33;
    h *= 0xc4ceb9fe1a85ec53ull;
    return h ^ (h >> 33);
}

uint32_t* skin_proxy_triangles(const Mesh* m, uint32_t target_tris, uint32_t* count) {
    *count = 0;
    if (m->vert_count == 0 || m->tri_count == 0 || target_tris == 0) return NULL;
    // render vertex -> mesh vertex (the corners in face order, as mesh_update_positions writes them)
    uint32_t* corner = malloc(sizeof *corner * (m->rvert_count ? m->rvert_count : 1));
    if (!corner) return NULL;
    for (uint32_t f = 0, c = 0; f < m->face_count; f++)
        for (uint32_t k = 0; k < m->face_size[f] && c < m->rvert_count; k++) corner[c++] = m->loops[m->face_start[f] + k];
    // cell size: the surface spread over about target_tris / 2 cells
    double area = 0.0;
    for (uint32_t t = 0; t < m->tri_count; t++) {
        vec3 a = m->co[corner[m->rindices[3 * t]]], b = m->co[corner[m->rindices[3 * t + 1]]],
             c = m->co[corner[m->rindices[3 * t + 2]]];
        area += 0.5 * v3_len(v3_cross(v3_sub(b, a), v3_sub(c, a)));
    }
    float cell = (float)sqrt(area / (double)(target_tris / 2 + 1));
    if (!(cell > 0.0f)) cell = 1.0f;
    // representative of each cell: its first vertex (open addressing on the cell coordinates)
    uint32_t cap = 1;
    while (cap < m->vert_count * 2) cap <<= 1;
    uint64_t* keys = malloc(sizeof *keys * cap);
    uint32_t* reps = malloc(sizeof *reps * cap);
    uint32_t* rep = malloc(sizeof *rep * m->vert_count);
    uint32_t* out = malloc(sizeof *out * 3 * (size_t)m->tri_count);
    if (!keys || !reps || !rep || !out) {
        free(corner);
        free(keys);
        free(reps);
        free(rep);
        free(out);
        return NULL;
    }
    memset(keys, 0xff, sizeof *keys * cap);
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 p = v3_sub(m->co[v], m->bmin);
        uint64_t key = ((uint64_t)(uint32_t)(p.x / cell) & 0x1fffff) |
                       ((uint64_t)(uint32_t)(p.y / cell) & 0x1fffff) << 21 |
                       ((uint64_t)(uint32_t)(p.z / cell) & 0x1fffff) << 42;
        uint32_t h = (uint32_t)mix64(key) & (cap - 1);
        while (keys[h] != UINT64_MAX && keys[h] != key) h = (h + 1) & (cap - 1);
        if (keys[h] == UINT64_MAX) {
            keys[h] = key;
            reps[h] = v;
        }
        rep[v] = reps[h];
    }
    // triangles between three different cells, once each (the same three cells keep the first)
    memset(keys, 0xff, sizeof *keys * cap);
    uint32_t n = 0;
    for (uint32_t t = 0; t < m->tri_count; t++) {
        uint32_t a = rep[corner[m->rindices[3 * t]]], b = rep[corner[m->rindices[3 * t + 1]]],
                 c = rep[corner[m->rindices[3 * t + 2]]];
        if (a == b || b == c || a == c) continue;
        uint32_t lo = a < b ? (a < c ? a : c) : (b < c ? b : c), hi = a > b ? (a > c ? a : c) : (b > c ? b : c);
        uint64_t key = mix64(((uint64_t)lo << 32 | hi) ^ mix64(a ^ b ^ c));
        uint32_t h = (uint32_t)key & (cap - 1);
        bool seen = false;
        for (uint32_t probes = 0; keys[h] != UINT64_MAX && probes < cap; probes++, h = (h + 1) & (cap - 1))
            if (keys[h] == key) {
                seen = true;
                break;
            }
        if (seen) continue;
        if (n / 3 < cap / 2) keys[h] = key; // the set stays at most half full
        out[n++] = a;
        out[n++] = b;
        out[n++] = c;
    }
    free(corner);
    free(keys);
    free(reps);
    free(rep);
    if (!n) {
        free(out);
        return NULL;
    }
    *count = n;
    return out;
}

// The tissue regions on the CPU, in the shader's order (skin.comp, mode 0).
void skin_tissue_apply(const SkinTissueTables* t, const float* r, vec3* co) {
    if (!t || !t->entry_count || !r) return;
    for (uint32_t v = 0; v < t->vert_count; v++) {
        uint32_t k0 = t->vstart[v], k1 = t->vstart[v + 1];
        if (k0 == k1) continue;
        float dx = 0, dy = 0, dz = 0;
        for (uint32_t k = k0; k < k1; k++) {
            const SkinTissueEnt* e = &t->e[k];
            const float* m = r + 24 * (size_t)e->region;
            dx += m[0] * e->ox + m[1] * e->oy + m[2] * e->oz + m[3] * e->fat;
            dy += m[4] * e->ox + m[5] * e->oy + m[6] * e->oz + m[7] * e->fat;
            dz += m[8] * e->ox + m[9] * e->oy + m[10] * e->oz + m[11] * e->fat;
            dx += m[12] * e->ax + m[13] * e->ay + m[14] * e->az;
            dy += m[16] * e->ax + m[17] * e->ay + m[18] * e->az;
            dz += m[20] * e->ax + m[21] * e->ay + m[22] * e->az;
        }
        co[v].x += dx;
        co[v].y += dy;
        co[v].z += dz;
    }
}

// ---------------------------------------------------------------------------
// Device
// ---------------------------------------------------------------------------

#define SKIN_BINDINGS 22
enum {
    B_REST = 0, B_VSTART, B_INFL, B_MATS, B_POS, B_FACES, B_LOOPS, B_RVERTS, B_EDGES, B_LINES, B_CFACE,
    B_FNRM, B_CFAN, B_FANSTART, B_FANCORNERS, B_FANN, // smooth shading: face normals, corner fans, fan normals
    B_SKSTART, B_SKENT, B_SKW,                      // shape keys: entries per vertex, entries, slot weights (per frame)
    B_TSTART, B_TENT, B_TREG                        // Muscles & Fat: entries per vertex, entries, region matrices (per frame)
};

// The buffers the shader writes (not uploaded).
static bool skin_written(int i) { return i == B_POS || i == B_RVERTS || i == B_LINES || i == B_FNRM || i == B_FANN; }

typedef struct SkinBuf {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceSize size;
    void* map; // host-visible ones stay mapped
} SkinBuf;

struct SkinGpu {
    SkinBuf b[SKIN_BINDINGS];
    SkinBuf mats[SKIN_SLOTS];
    SkinBuf skw[SKIN_SLOTS]; // the shape key slot weights of each frame in flight
    SkinBuf treg[SKIN_SLOTS]; // the Muscles & Fat region matrices of each frame in flight
    VkDescriptorPool dpool;
    VkDescriptorSet set[SKIN_SLOTS];
    uint32_t verts, faces, edges, corners, mat_count;
    uint32_t fans; // fans of smooth corners (Mesh.fan_*; 0: a flat mesh, the corners take the face normal)
    uint32_t shape_slots;  // shape key slots (0: no shape keys)
    uint32_t tissue_regions; // Muscles & Fat regions (0: none)
    uint32_t dq_row; // Preserve Volume: the row of the armature space matrices in the table (0: matrices, no DQ)
    uint32_t lin_row; // ...mixed per vertex: the row of the plain matrices in the table (0: all dual quaternion)
    uint64_t key;
};

typedef struct SkinPush {
    uint32_t mode, count, smooth, shapes, tissue, dq_row, lin_row;
} SkinPush;

static bool fail(SkinDevice* d, const char* what) {
    snprintf(d->error, sizeof d->error, "%s", what);
    return false;
}

bool skin_device_init(SkinDevice* d, VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family) {
    memset(d, 0, sizeof *d);
    d->gpu = gpu;
    d->device = device;
    d->queue = queue;
    d->family = family;
    vkGetPhysicalDeviceMemoryProperties(gpu, &d->mem);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    d->max_storage = props.limits.maxStorageBufferRange;
    VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pi.queueFamilyIndex = family;
    if (vkCreateCommandPool(device, &pi, NULL, &d->pool) != VK_SUCCESS) return fail(d, "command pool");
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    if (vkCreateFence(device, &fi, NULL, &d->fence) != VK_SUCCESS) return fail(d, "fence");
    VkDescriptorSetLayoutBinding b[SKIN_BINDINGS];
    for (int i = 0; i < SKIN_BINDINGS; i++) {
        b[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                               VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    }
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = SKIN_BINDINGS;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(device, &li, NULL, &d->dsl) != VK_SUCCESS) return fail(d, "descriptor set layout");
    VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SkinPush) };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &d->dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(device, &pli, NULL, &d->layout) != VK_SUCCESS) return fail(d, "pipeline layout");
    VkShaderModuleCreateInfo si = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    si.codeSize = sizeof skin_comp_spv;
    si.pCode = skin_comp_spv;
    VkShaderModule mod;
    if (vkCreateShaderModule(device, &si, NULL, &mod) != VK_SUCCESS) return fail(d, "shader module");
    VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = mod;
    ci.stage.pName = "main";
    ci.layout = d->layout;
    VkResult r = vkCreateComputePipelines(device, gpu_pipeline_cache(), 1, &ci, NULL, &d->pipeline);
    vkDestroyShaderModule(device, mod, NULL);
    if (r != VK_SUCCESS) return fail(d, "compute pipeline");
    d->ok = true;
    return true;
}

static void buf_destroy(SkinDevice* d, SkinBuf* b) {
    if (b->map) vkUnmapMemory(d->device, b->mem);
    if (b->buf) vkDestroyBuffer(d->device, b->buf, NULL);
    if (b->mem) vkFreeMemory(d->device, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

static void gpu_destroy_now(SkinDevice* d, SkinGpu* g) {
    if (!g) return;
    for (int i = 0; i < SKIN_BINDINGS; i++) buf_destroy(d, &g->b[i]);
    for (int i = 0; i < SKIN_SLOTS; i++) buf_destroy(d, &g->mats[i]);
    for (int i = 0; i < SKIN_SLOTS; i++) buf_destroy(d, &g->skw[i]);
    for (int i = 0; i < SKIN_SLOTS; i++) buf_destroy(d, &g->treg[i]);
    if (g->dpool) vkDestroyDescriptorPool(d->device, g->dpool, NULL);
    free(g);
}

void skin_device_collect(SkinDevice* d, uint32_t frames) {
    d->frame++;
    int w = 0;
    for (int i = 0; i < d->dead_count; i++) {
        if (d->frame - d->dead_frame[i] > frames) {
            gpu_destroy_now(d, d->dead[i]);
        } else {
            d->dead[w] = d->dead[i];
            d->dead_frame[w++] = d->dead_frame[i];
        }
    }
    d->dead_count = w;
}

void skin_device_destroy(SkinDevice* d) {
    for (int i = 0; i < d->dead_count; i++) gpu_destroy_now(d, d->dead[i]);
    free(d->dead);
    free(d->dead_frame);
    if (d->pipeline) vkDestroyPipeline(d->device, d->pipeline, NULL);
    if (d->layout) vkDestroyPipelineLayout(d->device, d->layout, NULL);
    if (d->dsl) vkDestroyDescriptorSetLayout(d->device, d->dsl, NULL);
    if (d->fence) vkDestroyFence(d->device, d->fence, NULL);
    if (d->pool) vkDestroyCommandPool(d->device, d->pool, NULL);
    memset(d, 0, sizeof *d);
}

void skin_gpu_free(SkinDevice* d, SkinGpu* g) {
    if (!g) return;
    if (d->dead_count == d->dead_cap) {
        int cap = d->dead_cap ? d->dead_cap * 2 : 8;
        SkinGpu** nd = realloc(d->dead, sizeof *nd * (size_t)cap);
        uint64_t* nf = nd ? realloc(d->dead_frame, sizeof *nf * (size_t)cap) : NULL;
        if (nd) d->dead = nd;
        if (nf) d->dead_frame = nf;
        if (!nd || !nf) { // no room to wait: wait for the device instead
            vkDeviceWaitIdle(d->device);
            gpu_destroy_now(d, g);
            return;
        }
        d->dead_cap = cap;
    }
    d->dead[d->dead_count] = g;
    d->dead_frame[d->dead_count++] = d->frame;
}

uint64_t skin_gpu_key(const SkinGpu* g) { return g ? g->key : 0; }
VkBuffer skin_gpu_vertices(const SkinGpu* g) { return g ? g->b[B_RVERTS].buf : VK_NULL_HANDLE; }
VkBuffer skin_gpu_lines(const SkinGpu* g) { return g ? g->b[B_LINES].buf : VK_NULL_HANDLE; }
VkBuffer skin_gpu_positions(const SkinGpu* g) { return g ? g->b[B_POS].buf : VK_NULL_HANDLE; }

static bool buf_create(SkinDevice* d, SkinBuf* b, VkDeviceSize size, VkBufferUsageFlags usage, bool host) {
    memset(b, 0, sizeof *b);
    if (size < 16) size = 16; // no empty buffers
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(d->device, &bi, NULL, &b->buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(d->device, b->buf, &req);
    VkMemoryPropertyFlags want = host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                      : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < d->mem.memoryTypeCount && type == UINT32_MAX; i++)
        if ((req.memoryTypeBits & (1u << i)) && (d->mem.memoryTypes[i].propertyFlags & want) == want) type = i;
    if (type == UINT32_MAX) {
        vkDestroyBuffer(d->device, b->buf, NULL);
        b->buf = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    if (vkAllocateMemory(d->device, &ai, NULL, &b->mem) != VK_SUCCESS) {
        vkDestroyBuffer(d->device, b->buf, NULL);
        b->buf = VK_NULL_HANDLE;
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

// One-shot command buffer on the upload pool, submitted and waited for.
static VkCommandBuffer once_begin(SkinDevice* d) {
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

static bool once_end(SkinDevice* d, VkCommandBuffer cmd) {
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

SkinGpu* skin_gpu_sync(SkinDevice* d, SkinGpu* g, const Mesh* m, const SkinTables* t, uint32_t mat_count,
                      const ShapeGpuTables* shapes, uint64_t key) {
    return skin_gpu_sync_ex(d, g, m, t, mat_count, shapes, NULL, key);
}

SkinGpu* skin_gpu_sync_ex(SkinDevice* d, SkinGpu* g, const Mesh* m, const SkinTables* t, uint32_t mat_count,
                          const ShapeGpuTables* shapes, const SkinTissueTables* tissue, uint64_t key) {
    if (!d->ok) return NULL;
    if (g && g->key == key) return g;
    if (g) skin_gpu_free(d, g);
    g = calloc(1, sizeof *g);
    if (!g) return NULL;
    g->verts = m->vert_count;
    g->faces = m->face_count;
    g->edges = m->edge_count;
    g->corners = m->rvert_count;
    g->mat_count = mat_count;
    g->key = key;
    g->shape_slots = shapes && shapes->entry_count ? shapes->slot_count : 0;
    g->tissue_regions = tissue && tissue->entry_count && tissue->vert_count == m->vert_count ? tissue->region_count : 0;
    // Static data, laid out in one staging buffer
    VkDeviceSize size[SKIN_BINDINGS] = { 0 };
    size[B_REST] = sizeof(float) * 3 * (VkDeviceSize)g->verts;
    size[B_VSTART] = sizeof(uint32_t) * ((VkDeviceSize)g->verts + 1);
    size[B_INFL] = sizeof(SkinInfl) * (VkDeviceSize)t->infl_count;
    size[B_POS] = size[B_REST];
    size[B_FACES] = sizeof(uint32_t) * 3 * (VkDeviceSize)g->faces;
    size[B_LOOPS] = sizeof(uint32_t) * (VkDeviceSize)m->loop_count;
    size[B_RVERTS] = sizeof(MeshVertex) * (VkDeviceSize)g->corners;
    size[B_EDGES] = sizeof(uint32_t) * 2 * (VkDeviceSize)g->edges;
    size[B_LINES] = sizeof(float) * 7 * 2 * (VkDeviceSize)g->edges;
    size[B_CFACE] = sizeof(uint32_t) * (VkDeviceSize)g->corners;
    // Smooth shading: the mesh's fans of smooth corners (mesh.c), by render vertex
    bool fans = m->normals_domain != MESH_NORMALS_FACE && m->fan_start && m->corner_fan && m->rvert_count == m->loop_count;
    g->fans = fans ? m->fan_count : 0;
    uint32_t fan_corner_count = fans ? m->fan_start[m->fan_count] : 0;
    size[B_FNRM] = fans ? sizeof(float) * 3 * (VkDeviceSize)g->faces : 0;
    size[B_CFAN] = fans ? sizeof(uint32_t) * (VkDeviceSize)g->corners : 0;
    size[B_FANSTART] = fans ? sizeof(uint32_t) * ((VkDeviceSize)g->fans + 1) : 0;
    size[B_FANCORNERS] = sizeof(uint32_t) * (VkDeviceSize)fan_corner_count;
    size[B_FANN] = sizeof(float) * 3 * (VkDeviceSize)g->fans;
    size[B_SKSTART] = g->shape_slots ? sizeof(uint32_t) * ((VkDeviceSize)g->verts + 1) : 0;
    size[B_SKENT] = g->shape_slots ? sizeof(ShapeGpuEntry) * (VkDeviceSize)shapes->entry_count : 0;
    size[B_TSTART] = g->tissue_regions ? sizeof(uint32_t) * ((VkDeviceSize)g->verts + 1) : 0;
    size[B_TENT] = g->tissue_regions ? sizeof(SkinTissueEnt) * (VkDeviceSize)tissue->entry_count : 0;
    VkDeviceSize staged = 0, offset[SKIN_BINDINGS] = { 0 };
    for (int i = 0; i < SKIN_BINDINGS; i++) {
        if (size[i] > d->max_storage) {
            free(g);
            return NULL;
        }
        if (skin_written(i) || i == B_MATS || i == B_SKW || i == B_TREG) continue;
        offset[i] = staged;
        staged += (size[i] + 15) & ~(VkDeviceSize)15;
    }
    SkinBuf stage;
    if (!buf_create(d, &stage, staged, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true)) {
        free(g);
        return NULL;
    }
    unsigned char* p = stage.map;
    float* rest = (float*)(p + offset[B_REST]);
    for (uint32_t v = 0; v < g->verts; v++) memcpy(rest + 3 * v, &m->co[v], sizeof(float) * 3);
    memcpy(p + offset[B_VSTART], t->vstart, (size_t)size[B_VSTART]);
    if (t->infl_count) memcpy(p + offset[B_INFL], t->infl, (size_t)size[B_INFL]);
    uint32_t* fc = (uint32_t*)(p + offset[B_FACES]);
    uint32_t* cf = (uint32_t*)(p + offset[B_CFACE]);
    for (uint32_t f = 0, base = 0; f < g->faces; f++) { // render vertices: every face's corners in face order
        fc[3 * f] = m->face_start[f];
        fc[3 * f + 1] = m->face_size[f];
        fc[3 * f + 2] = base;
        for (uint32_t k = 0; k < m->face_size[f] && base + k < g->corners; k++) cf[base + k] = f;
        base += m->face_size[f];
    }
    if (m->loop_count) memcpy(p + offset[B_LOOPS], m->loops, (size_t)size[B_LOOPS]);
    if (g->shape_slots) {
        memcpy(p + offset[B_SKSTART], shapes->vstart, (size_t)size[B_SKSTART]);
        memcpy(p + offset[B_SKENT], shapes->e, (size_t)size[B_SKENT]);
    }
    if (g->tissue_regions) {
        memcpy(p + offset[B_TSTART], tissue->vstart, (size_t)size[B_TSTART]);
        memcpy(p + offset[B_TENT], tissue->e, (size_t)size[B_TENT]);
    }
    if (g->edges) memcpy(p + offset[B_EDGES], m->edges, (size_t)size[B_EDGES]);
    if (fans) { // per render vertex (the corners in face order: a loop's render vertex is its face's base + its place)
        uint32_t* cfan = (uint32_t*)(p + offset[B_CFAN]);
        uint32_t* rv_of = malloc(sizeof *rv_of * ((size_t)m->loop_count + 1));
        if (!rv_of) {
            buf_destroy(d, &stage);
            free(g);
            return NULL;
        }
        for (uint32_t f = 0, base = 0; f < g->faces; f++)
            for (uint32_t k = 0; k < m->face_size[f]; k++, base++) {
                cfan[base] = m->corner_fan[m->face_start[f] + k];
                rv_of[m->face_start[f] + k] = base;
            }
        memcpy(p + offset[B_FANSTART], m->fan_start, (size_t)size[B_FANSTART]);
        uint32_t* fcorn = (uint32_t*)(p + offset[B_FANCORNERS]);
        for (uint32_t k = 0; k < fan_corner_count; k++) fcorn[k] = rv_of[m->fan_corners[k]];
        free(rv_of);
    }
    bool ok = true;
    for (int i = 0; i < SKIN_BINDINGS && ok; i++) {
        if (i == B_MATS || i == B_SKW || i == B_TREG) continue;
        VkBufferUsageFlags use = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (i == B_RVERTS || i == B_LINES) use |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        if (i == B_POS) use |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        ok = buf_create(d, &g->b[i], size[i], use, false);
    }
    for (int s = 0; s < SKIN_SLOTS && ok; s++)
        ok = buf_create(d, &g->mats[s], sizeof(float) * 12 * (VkDeviceSize)(mat_count ? mat_count : 1),
                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    for (int s = 0; s < SKIN_SLOTS && ok; s++)
        ok = buf_create(d, &g->skw[s], sizeof(float) * (VkDeviceSize)(g->shape_slots ? g->shape_slots : 1),
                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    for (int s = 0; s < SKIN_SLOTS && ok; s++)
        ok = buf_create(d, &g->treg[s], sizeof(float) * 24 * (VkDeviceSize)(g->tissue_regions ? g->tissue_regions : 1),
                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    if (ok) {
        VkCommandBuffer cmd = once_begin(d);
        ok = cmd != VK_NULL_HANDLE;
        if (ok) {
            for (int i = 0; i < SKIN_BINDINGS; i++) {
                if (skin_written(i) || i == B_MATS || i == B_SKW || i == B_TREG || size[i] == 0) continue;
                VkBufferCopy c = { offset[i], 0, size[i] };
                vkCmdCopyBuffer(cmd, stage.buf, g->b[i].buf, 1, &c);
            }
            ok = once_end(d, cmd);
        }
    }
    buf_destroy(d, &stage);
    // Descriptor sets: one per matrix slot
    if (ok) {
        VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, SKIN_BINDINGS * SKIN_SLOTS };
        VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        dpi.maxSets = SKIN_SLOTS;
        dpi.poolSizeCount = 1;
        dpi.pPoolSizes = &ps;
        ok = vkCreateDescriptorPool(d->device, &dpi, NULL, &g->dpool) == VK_SUCCESS;
        VkDescriptorSetLayout layouts[SKIN_SLOTS];
        for (int s = 0; s < SKIN_SLOTS; s++) layouts[s] = d->dsl;
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = g->dpool;
        ai.descriptorSetCount = SKIN_SLOTS;
        ai.pSetLayouts = layouts;
        ok = ok && vkAllocateDescriptorSets(d->device, &ai, g->set) == VK_SUCCESS;
        for (int s = 0; s < SKIN_SLOTS && ok; s++) {
            VkDescriptorBufferInfo info[SKIN_BINDINGS];
            VkWriteDescriptorSet w[SKIN_BINDINGS];
            for (int i = 0; i < SKIN_BINDINGS; i++) {
                const SkinBuf* b = i == B_MATS ? &g->mats[s] : i == B_SKW ? &g->skw[s] : i == B_TREG ? &g->treg[s] : &g->b[i];
                info[i] = (VkDescriptorBufferInfo){ b->buf, 0, VK_WHOLE_SIZE };
                w[i] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
                w[i].dstSet = g->set[s];
                w[i].dstBinding = (uint32_t)i;
                w[i].descriptorCount = 1;
                w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                w[i].pBufferInfo = &info[i];
            }
            vkUpdateDescriptorSets(d->device, SKIN_BINDINGS, w, 0, NULL);
        }
    }
    if (!ok) {
        gpu_destroy_now(d, g); // never recorded
        return NULL;
    }
    return g;
}

static void dispatch(SkinDevice* d, const SkinGpu* g, VkCommandBuffer cmd, uint32_t mode, uint32_t count, uint32_t tissue) {
    if (!count) return;
    SkinPush pc = { mode, count, g->fans ? 1u : 0u, g->shape_slots ? 1u : 0u, tissue, g->dq_row, g->dq_row ? g->lin_row : 0u };
    vkCmdPushConstants(cmd, d->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cmd, (count + 63) / 64, 1, 1);
}

void skin_gpu_record(SkinDevice* d, SkinGpu* g, VkCommandBuffer cmd, uint32_t slot, const float (*mats)[12],
                     const float* shape_w, bool faces, bool edges) {
    skin_gpu_record_ex(d, g, cmd, slot, mats, shape_w, NULL, faces, edges);
}

bool skin_gpu_has_tissue(const SkinGpu* g) { return g && g->tissue_regions; }

void skin_gpu_set_dq(SkinGpu* g, uint32_t dq_slot) {
    if (g) g->dq_row = 3u * dq_slot;
}

void skin_gpu_set_dq_blend(SkinGpu* g, uint32_t lin_slot) {
    if (g) g->lin_row = 3u * lin_slot;
}

void skin_gpu_record_ex(SkinDevice* d, SkinGpu* g, VkCommandBuffer cmd, uint32_t slot, const float (*mats)[12],
                        const float* shape_w, const float* tissue, bool faces, bool edges) {
    slot %= SKIN_SLOTS;
    bool verts = mats || shape_w;
    uint32_t tis = tissue && g->tissue_regions ? 1u : 0u;
    if (tis) memcpy(g->treg[slot].map, tissue, sizeof(float) * 24 * g->tissue_regions);
    if (mats && g->mat_count) memcpy(g->mats[slot].map, mats, sizeof(float) * 12 * g->mat_count);
    if (shape_w && g->shape_slots) memcpy(g->skw[slot].map, shape_w, sizeof(float) * g->shape_slots);
    // The previous frame's draw reads the outputs this one writes (write after read).
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 0, NULL);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->layout, 0, 1, &g->set[slot], 0, NULL);
    if (verts) dispatch(d, g, cmd, 0, g->verts, tis);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0,
                         NULL, 0, NULL);
    if (faces && g->fans) { // smooth shading: the face normals, then the fans', before the corners read them
        dispatch(d, g, cmd, 3, g->faces, 0);
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0,
                             NULL, 0, NULL);
        dispatch(d, g, cmd, 4, g->fans, 0);
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0,
                             NULL, 0, NULL);
    }
    if (faces) dispatch(d, g, cmd, 1, g->corners, 0);
    if (edges) dispatch(d, g, cmd, 2, 2 * g->edges, 0);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}

bool skin_gpu_run(SkinDevice* d, SkinGpu* g, const float (*mats)[12], const float* shape_w, vec3* pos, MeshVertex* rverts,
                  double* gpu_ms) {
    return skin_gpu_run_ex(d, g, mats, shape_w, NULL, pos, rverts, gpu_ms);
}

bool skin_gpu_run_ex(SkinDevice* d, SkinGpu* g, const float (*mats)[12], const float* shape_w, const float* tissue, vec3* pos,
                     MeshVertex* rverts, double* gpu_ms) {
    VkQueryPool qp = VK_NULL_HANDLE;
    VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qi.queryCount = 2;
    if (gpu_ms) vkCreateQueryPool(d->device, &qi, NULL, &qp);
    VkCommandBuffer cmd = once_begin(d);
    if (!cmd) return false;
    if (qp) {
        vkCmdResetQueryPool(cmd, qp, 0, 2);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, qp, 0);
    }
    skin_gpu_record_ex(d, g, cmd, 0, mats, shape_w, tissue, true, true);
    if (qp) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qp, 1);
    SkinBuf rb[2] = { 0 };
    VkDeviceSize sz[2] = { g->b[B_POS].size, g->b[B_RVERTS].size };
    bool ok = true;
    if (pos || rverts) {
        for (int i = 0; i < 2 && ok; i++) ok = buf_create(d, &rb[i], sz[i], VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
        if (ok) {
            VkBufferCopy c0 = { 0, 0, sz[0] }, c1 = { 0, 0, sz[1] };
            vkCmdCopyBuffer(cmd, g->b[B_POS].buf, rb[0].buf, 1, &c0);
            vkCmdCopyBuffer(cmd, g->b[B_RVERTS].buf, rb[1].buf, 1, &c1);
        }
    }
    ok = once_end(d, cmd) && ok;
    if (ok && pos) memcpy(pos, rb[0].map, sizeof(float) * 3 * g->verts);
    if (ok && rverts) memcpy(rverts, rb[1].map, sizeof(MeshVertex) * g->corners);
    for (int i = 0; i < 2; i++) buf_destroy(d, &rb[i]);
    if (qp) {
        uint64_t ts[2] = { 0, 0 };
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(d->gpu, &props);
        if (vkGetQueryPoolResults(d->device, qp, 0, 2, sizeof ts, ts, sizeof ts[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
            *gpu_ms = (double)(ts[1] - ts[0]) * props.limits.timestampPeriod * 1e-6;
        vkDestroyQueryPool(d->device, qp, NULL);
    }
    return ok;
}

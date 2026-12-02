// Grass fields in the viewport (grass_gpu.h).
#include "grass_gpu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "grass.h"
#include "modifier.h"
#include "modifier_types.h"
#include "platform.h"
#include "scene.h"
#include "view3d.h"
#include "vkctx.h"

static const uint32_t GRASS_VERT[] =
#include "grass.vert.inc"
    ;
static const uint32_t GRASS_FRAG[] =
#include "grass.frag.inc"
    ;

#define WIND_FLOATS (32 * 32 * 4) // grass.c's wind grid
#define DYN_FLOATS (GRASS_PARAMS + WIND_FLOATS)
#define MAX_FIELDS 64
#define SLOTS TL_FRAMES_IN_FLIGHT

typedef struct GField {
    const Scene* scene;
    uint32_t uid;
    GpuBuffer roots;          // device: 16 bytes per root
    uint32_t roots_rev;
    uint32_t root_count;
    GpuBuffer dyn;            // device: the parameters and the wind grid
    GpuBuffer tram;           // device: the trampled grid (4 bytes per cell; one when none)
    size_t tram_size;
    uint32_t tram_rev;
    VkDescriptorSet set[SLOTS];
    VkBuffer set_buf[SLOTS][3]; // what each slot's set points at
    uint64_t last_frame;
    bool ready;               // its buffers are on the GPU
} GField;

typedef struct Doomed {
    GpuBuffer b;
    uint64_t frame;
} Doomed;

struct GrassGpu {
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe, shadow;
    VkRenderPass shadow_pass;
    VkShaderModule vs, fs;
    VkDescriptorPool pool;
    GField* f[MAX_FIELDS];
    int nf;
    GpuBuffer stage[SLOTS];   // host: this frame's small uploads
    size_t stage_used;
    GpuBuffer cmds[SLOTS];    // host: this frame's indirect draws (every view)
    size_t cmds_used;
    void* stage_map[SLOTS];
    void* cmds_map[SLOTS];
    Doomed* doomed;
    int ndoomed, doomed_cap;
    bool multi;               // multiDrawIndirect + drawIndirectFirstInstance
    GrassDraw* plan;
    int plan_cap;
    double blades, tris, ms;
    int draws;
    uint64_t stats_frame;
};

static void doom(GrassGpu* g, VkCtx* ctx, GpuBuffer* b) {
    if (!b->buffer) return;
    if (g->ndoomed == g->doomed_cap) {
        int cap = g->doomed_cap ? g->doomed_cap * 2 : 16;
        Doomed* d = realloc(g->doomed, sizeof *d * (size_t)cap);
        if (!d) {
            vkDeviceWaitIdle(ctx->device);
            gpu_buffer_destroy(ctx, b);
            return;
        }
        g->doomed = d;
        g->doomed_cap = cap;
    }
    g->doomed[g->ndoomed].b = *b;
    g->doomed[g->ndoomed].frame = ctx->frame_number;
    g->ndoomed++;
    memset(b, 0, sizeof *b);
}

static void collect(GrassGpu* g, VkCtx* ctx) {
    int k = 0;
    for (int i = 0; i < g->ndoomed; i++) {
        if (ctx->frame_number >= g->doomed[i].frame + SLOTS + 1) gpu_buffer_destroy(ctx, &g->doomed[i].b);
        else g->doomed[k++] = g->doomed[i];
    }
    g->ndoomed = k;
}

static VkPipeline make_pipe(VkCtx* ctx, GrassGpu* g, VkRenderPass rp, int shadow) {
    VkSpecializationMapEntry me = { 0, 0, sizeof(int) };
    VkSpecializationInfo spec = { 1, &me, sizeof(int), &shadow };
    VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                              { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = g->vs;
    st[0].pName = "main";
    st[0].pSpecializationInfo = &spec;
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = g->fs;
    st[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE; // two-sided blades
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    if (shadow) {
        rs.depthBiasEnable = VK_TRUE;
        rs.depthBiasConstantFactor = 1.5f;
        rs.depthBiasSlopeFactor = 2.0f;
    }
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = vkctx_samples_for(rp); // the window's MSAA in its pass
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    ds.depthTestEnable = ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineColorBlendAttachmentState blend = { 0 };
    blend.colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cb.attachmentCount = shadow ? 0 : 1;
    cb.pAttachments = &blend;
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dy.dynamicStateCount = 2;
    dy.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo ci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    ci.stageCount = shadow ? 1 : 2; // the shadow map: depth only
    ci.pStages = st;
    ci.pVertexInputState = &vi;
    ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vp;
    ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms;
    ci.pDepthStencilState = &ds;
    ci.pColorBlendState = &cb;
    ci.pDynamicState = &dy;
    ci.layout = g->layout;
    ci.renderPass = rp;
    VkPipeline p = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(ctx->device, VK_NULL_HANDLE, 1, &ci, NULL, &p) != VK_SUCCESS) return VK_NULL_HANDLE;
    return p;
}

static VkShaderModule module(VkDevice dev, const uint32_t* code, size_t size) {
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    ci.codeSize = size;
    ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    vkCreateShaderModule(dev, &ci, NULL, &m);
    return m;
}

GrassGpu* grass_gpu_create(VkCtx* ctx, VkRenderPass main_pass, VkDescriptorSetLayout view_layout) {
    if (!view_layout) return NULL;
    GrassGpu* g = calloc(1, sizeof *g);
    if (!g) return NULL;
    g->multi = ctx->multi_draw; // multiDrawIndirect and drawIndirectFirstInstance enabled
    VkDescriptorSetLayoutBinding b[3];
    for (int i = 0; i < 3; i++)
        b[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = 3;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(ctx->device, &li, NULL, &g->dsl) != VK_SUCCESS) goto fail;
    VkDescriptorSetLayout sets[2] = { view_layout, g->dsl };
    VkPushConstantRange range = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 128 }; // the renderer's
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 2;
    pli.pSetLayouts = sets;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &range;
    if (vkCreatePipelineLayout(ctx->device, &pli, NULL, &g->layout) != VK_SUCCESS) goto fail;
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 * MAX_FIELDS * SLOTS };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dpi.maxSets = MAX_FIELDS * SLOTS;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    if (vkCreateDescriptorPool(ctx->device, &dpi, NULL, &g->pool) != VK_SUCCESS) goto fail;
    g->vs = module(ctx->device, GRASS_VERT, sizeof GRASS_VERT);
    g->fs = module(ctx->device, GRASS_FRAG, sizeof GRASS_FRAG);
    if (!g->vs || !g->fs) goto fail;
    g->pipe = make_pipe(ctx, g, main_pass, 0);
    if (!g->pipe) goto fail;
    return g;
fail:
    fprintf(stderr, "[Tlender] grama na GPU indisponível\n");
    grass_gpu_destroy(g, ctx);
    return NULL;
}

static void field_free(GrassGpu* g, VkCtx* ctx, GField* f) {
    gpu_buffer_destroy(ctx, &f->roots);
    gpu_buffer_destroy(ctx, &f->dyn);
    gpu_buffer_destroy(ctx, &f->tram);
    for (int k = 0; k < SLOTS; k++)
        if (f->set[k]) vkFreeDescriptorSets(ctx->device, g->pool, 1, &f->set[k]);
    free(f);
}

void grass_gpu_destroy(GrassGpu* g, VkCtx* ctx) {
    if (!g) return;
    vkDeviceWaitIdle(ctx->device);
    for (int i = 0; i < g->nf; i++) field_free(g, ctx, g->f[i]);
    for (int i = 0; i < g->ndoomed; i++) gpu_buffer_destroy(ctx, &g->doomed[i].b);
    free(g->doomed);
    for (int k = 0; k < SLOTS; k++) {
        gpu_buffer_destroy(ctx, &g->stage[k]);
        gpu_buffer_destroy(ctx, &g->cmds[k]);
    }
    if (g->pipe) vkDestroyPipeline(ctx->device, g->pipe, NULL);
    if (g->shadow) vkDestroyPipeline(ctx->device, g->shadow, NULL);
    if (g->vs) vkDestroyShaderModule(ctx->device, g->vs, NULL);
    if (g->fs) vkDestroyShaderModule(ctx->device, g->fs, NULL);
    if (g->pool) vkDestroyDescriptorPool(ctx->device, g->pool, NULL);
    if (g->layout) vkDestroyPipelineLayout(ctx->device, g->layout, NULL);
    if (g->dsl) vkDestroyDescriptorSetLayout(ctx->device, g->dsl, NULL);
    free(g->plan);
    free(g);
}

static GField* gfield(GrassGpu* g, const Scene* s, uint32_t uid) {
    for (int i = 0; i < g->nf; i++)
        if (g->f[i]->scene == s && g->f[i]->uid == uid) return g->f[i];
    if (g->nf >= MAX_FIELDS) return NULL;
    GField* f = calloc(1, sizeof *f);
    if (!f) return NULL;
    f->scene = s;
    f->uid = uid;
    f->roots_rev = UINT32_MAX;
    f->tram_rev = UINT32_MAX;
    g->f[g->nf++] = f;
    return f;
}

// A host buffer that holds `size` (grown when it doesn't), mapped
static bool host_fit(VkCtx* ctx, GpuBuffer* b, void** map, size_t size, VkBufferUsageFlags usage) {
    if (b->buffer && b->size >= size) return true;
    if (b->buffer) {
        vkUnmapMemory(ctx->device, b->memory);
        gpu_buffer_destroy(ctx, b); // its slot's frame is done (the fence waited)
    }
    size_t cap = 1 << 16;
    while (cap < size) cap *= 2;
    if (!gpu_buffer_create(ctx, b, NULL, cap, usage)) return false;
    vkMapMemory(ctx->device, b->memory, 0, cap, 0, map);
    return *map != NULL;
}

// Copies `data` into dst at offset 0 through this frame's staging (or a buffer of its own when large)
static void upload(GrassGpu* g, VkCtx* ctx, VkCommandBuffer cmd, GpuBuffer* dst, const void* data, size_t size) {
    if (!size || !dst->buffer) return;
    uint32_t slot = ctx->frame % SLOTS;
    VkBuffer src = VK_NULL_HANDLE;
    VkDeviceSize off = 0;
    size_t at = (g->stage_used + 15) & ~(size_t)15;
    // the frame's staging (grown only while nothing of this frame is in it: earlier copies read it)
    if (size <= (4u << 20) && (g->stage_used == 0 || (g->stage[slot].buffer && at + size <= g->stage[slot].size))) {
        if (host_fit(ctx, &g->stage[slot], &g->stage_map[slot], at + size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) {
            memcpy((char*)g->stage_map[slot] + at, data, size);
            src = g->stage[slot].buffer;
            off = at;
            g->stage_used = at + size;
        }
    }
    GpuBuffer own;
    memset(&own, 0, sizeof own);
    if (!src) { // large (the roots): a staging buffer of its own, freed once the frame is done
        if (!gpu_buffer_create(ctx, &own, data, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) return;
        src = own.buffer;
    }
    VkBufferCopy c = { off, 0, size };
    vkCmdCopyBuffer(cmd, src, dst->buffer, 1, &c);
    if (own.buffer) doom(g, ctx, &own);
}

void grass_gpu_prepare(GrassGpu* g, VkCtx* ctx, VkCommandBuffer cmd, Scene* s) {
    if (!g) return;
    collect(g, ctx);
    g->stage_used = 0;
    g->cmds_used = 0;
    g->blades = g->tris = g->ms = 0.0;
    g->draws = 0;
    int nfields = grass_field_count(s);
    if (!nfields && !g->nf) return;
    // the shaders of the last frame may still read what is copied over: wait for them first (write after read)
    VkMemoryBarrier war = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &war, 0, NULL, 0, NULL);
    bool copied = false;
    for (int i = 0; i < nfields; i++) {
        GrassField* src = grass_field_at(s, i);
        if (!src || !src->seen || !src->root_count) continue;
        GField* f = gfield(g, s, src->uid);
        if (!f) continue;
        f->last_frame = ctx->frame_number;
        if (f->roots_rev != src->roots_rev || !f->roots.buffer) {
            doom(g, ctx, &f->roots);
            if (!gpu_buffer_create_device(ctx, &f->roots, (VkDeviceSize)src->root_count * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) {
                f->ready = false;
                continue;
            }
            upload(g, ctx, cmd, &f->roots, src->roots, (size_t)src->root_count * 16);
            f->roots_rev = src->roots_rev;
            f->root_count = src->root_count;
            copied = true;
        }
        if (!f->dyn.buffer && !gpu_buffer_create_device(ctx, &f->dyn, sizeof(float) * DYN_FLOATS, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT))
            continue;
        float dyn[DYN_FLOATS];
        memcpy(dyn, src->params, sizeof(float) * GRASS_PARAMS);
        if (src->wind) memcpy(dyn + GRASS_PARAMS, src->wind, sizeof(float) * WIND_FLOATS);
        else memset(dyn + GRASS_PARAMS, 0, sizeof(float) * WIND_FLOATS);
        upload(g, ctx, cmd, &f->dyn, dyn, src->wind ? sizeof dyn : sizeof(float) * GRASS_PARAMS);
        copied = true;
        size_t tsize = src->trample && src->trample_active ? (size_t)src->trample_nx * src->trample_ny * 4 : 4;
        if (!f->tram.buffer || f->tram_size < tsize) {
            doom(g, ctx, &f->tram);
            if (!gpu_buffer_create_device(ctx, &f->tram, tsize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) continue;
            f->tram_size = tsize;
            f->tram_rev = UINT32_MAX;
        }
        if (src->trample_active && src->trample && f->tram_rev != src->trample_rev) {
            upload(g, ctx, cmd, &f->tram, src->trample, tsize);
            f->tram_rev = src->trample_rev;
            copied = true;
        }
        f->ready = true;
    }
    if (copied) {
        VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 1, &mb, 0, NULL, 0, NULL);
    }
    // fields gone (not drawn for a while): their memory back
    for (int i = 0; i < g->nf;) {
        GField* f = g->f[i];
        if (ctx->frame_number > f->last_frame + 240) {
            vkDeviceWaitIdle(ctx->device);
            field_free(g, ctx, f);
            g->f[i] = g->f[--g->nf];
            continue;
        }
        i++;
    }
}

static VkDescriptorSet field_set(GrassGpu* g, VkCtx* ctx, GField* f) {
    uint32_t slot = ctx->frame % SLOTS;
    if (!f->set[slot]) {
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = g->pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &g->dsl;
        if (vkAllocateDescriptorSets(ctx->device, &ai, &f->set[slot]) != VK_SUCCESS) return VK_NULL_HANDLE;
        memset(f->set_buf[slot], 0, sizeof f->set_buf[slot]);
    }
    VkBuffer want[3] = { f->roots.buffer, f->dyn.buffer, f->tram.buffer };
    if (memcmp(want, f->set_buf[slot], sizeof want) != 0) { // this slot's last use is done (its fence)
        VkDescriptorBufferInfo bi[3];
        VkWriteDescriptorSet w[3];
        for (int k = 0; k < 3; k++) {
            bi[k] = (VkDescriptorBufferInfo){ want[k], 0, VK_WHOLE_SIZE };
            w[k] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            w[k].dstSet = f->set[slot];
            w[k].dstBinding = (uint32_t)k;
            w[k].descriptorCount = 1;
            w[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[k].pBufferInfo = &bi[k];
        }
        vkUpdateDescriptorSets(ctx->device, 3, w, 0, NULL);
        memcpy(f->set_buf[slot], want, sizeof want);
    }
    return f->set[slot];
}

typedef struct GPush {
    float mvp[16];
    float m0[4], m1[4], m2[4];
    float eye[4];
} GPush;

static void draw_fields(GrassGpu* g, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, mat4 viewproj, bool shadow) {
    double t0 = tl_time_seconds();
    uint32_t slot = ctx->frame % SLOTS;
    GrassView gv;
    grass_view_from_viewproj(&gv, v->viewproj, v->eye);
    VkPipeline pipe = shadow ? g->shadow : g->pipe;
    bool bound = false;
    for (int i = 0; i < grass_field_count(s); i++) {
        GrassField* src = grass_field_at(s, i);
        if (!src || !src->seen || !src->root_count || !src->set.show_viewport) continue;
        if (shadow && !src->set.shadows) continue;
        if (src->object < 0 || src->object >= s->object_count || !s->objects[src->object].visible) continue;
        GField* f = gfield(g, s, src->uid);
        if (!f || !f->ready || f->roots_rev != src->roots_rev) continue;
        const Object* o = &s->objects[src->object];
        mat4 model = object_matrix(o);
        if (g->plan_cap < src->tile_count) {
            GrassDraw* p = realloc(g->plan, sizeof *p * (size_t)src->tile_count);
            if (!p) continue;
            g->plan = p;
            g->plan_cap = src->tile_count;
        }
        float scale;
        double bl, tr;
        int n = grass_plan(src, model, &gv, g->plan, src->tile_count, &scale, &bl, &tr);
        if (!n) continue;
        size_t need = g->cmds_used + sizeof(VkDrawIndirectCommand) * (size_t)n;
        if (!g->cmds[slot].buffer || g->cmds[slot].size < need) {
            if (g->cmds_used) continue; // a second view with more draws than the buffer: next frame (rare)
            if (!host_fit(ctx, &g->cmds[slot], &g->cmds_map[slot], need * 2, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT)) continue;
        }
        VkDrawIndirectCommand* c = (VkDrawIndirectCommand*)((char*)g->cmds_map[slot] + g->cmds_used);
        for (int k = 0; k < n; k++) {
            int segs = grass_segments(src, g->plan[k].tier);
            c[k].vertexCount = (uint32_t)(2 * (segs + 1));
            c[k].instanceCount = g->plan[k].count;
            c[k].firstVertex = 0;
            c[k].firstInstance = g->plan[k].first | ((uint32_t)g->plan[k].tier << 27);
        }
        VkDescriptorSet set = field_set(g, ctx, f);
        if (!set) continue;
        if (!bound) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            bound = true;
        }
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->layout, 1, 1, &set, 0, NULL);
        GPush p;
        mat4 mvp = mat4_mul(viewproj, model);
        memcpy(p.mvp, mvp.m, sizeof p.mvp);
        for (int c2 = 0; c2 < 4; c2++) {
            p.m0[c2] = model.m[c2 * 4 + 0];
            p.m1[c2] = model.m[c2 * 4 + 1];
            p.m2[c2] = model.m[c2 * 4 + 2];
        }
        p.eye[0] = v->eye.x, p.eye[1] = v->eye.y, p.eye[2] = v->eye.z, p.eye[3] = scale;
        vkCmdPushConstants(cmd, g->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
        if (g->multi) {
            vkCmdDrawIndirect(cmd, g->cmds[slot].buffer, g->cmds_used, (uint32_t)n, sizeof(VkDrawIndirectCommand));
        } else {
            for (int k = 0; k < n; k++) vkCmdDraw(cmd, c[k].vertexCount, c[k].instanceCount, 0, c[k].firstInstance);
        }
        g->cmds_used = need;
        if (!shadow) {
            g->blades += bl;
            g->tris += tr;
            g->draws += n;
        }
    }
    if (!shadow) g->ms += (tl_time_seconds() - t0) * 1e3;
}

void grass_gpu_draw(GrassGpu* g, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v) {
    if (!g || !g->pipe || !grass_field_count(s)) return;
    draw_fields(g, ctx, cmd, s, v, v->viewproj, false);
}

void grass_gpu_draw_shadow(GrassGpu* g, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, VkRenderPass shadow_pass,
                           mat4 viewproj) {
    if (!g || !grass_field_count(s)) return;
    if (!g->shadow || g->shadow_pass != shadow_pass) {
        if (g->shadow) {
            vkDeviceWaitIdle(ctx->device);
            vkDestroyPipeline(ctx->device, g->shadow, NULL);
        }
        g->shadow = make_pipe(ctx, g, shadow_pass, 1);
        g->shadow_pass = shadow_pass;
        if (!g->shadow) return;
    }
    draw_fields(g, ctx, cmd, s, v, viewproj, true);
}

void grass_gpu_stats(const GrassGpu* g, double* blades, double* tris, int* draws, double* ms) {
    if (!g) {
        *blades = *tris = *ms = 0.0;
        *draws = 0;
        return;
    }
    *blades = g->blades;
    *tris = g->tris;
    *draws = g->draws;
    *ms = g->ms;
}

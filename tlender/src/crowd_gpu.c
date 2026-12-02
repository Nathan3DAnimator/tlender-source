// Crowds in the viewport (crowd_gpu.h).
#include "crowd_gpu.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crowd_internal.h"
#include "platform.h"
#include "scene.h"
#include "view3d.h"
#include "vkctx.h"

static const uint32_t CROWD_VERT[] =
#include "crowd.vert.inc"
    ;
static const uint32_t CROWD_FRAG[] =
#include "crowd.frag.inc"
    ;
static const uint32_t CROWD_IMP_VERT[] =
#include "crowd_imp.vert.inc"
    ;
static const uint32_t CROWD_IMP_FRAG[] =
#include "crowd_imp.frag.inc"
    ;

#define SLOTS TL_FRAMES_IN_FLIGHT
#define MAX_TYPES 128
#define AGENT_VEC4 9   // the record of an agent (crowd.vert)
#define IK_VEC4 (2 * CROWD_SEGS)
#define IK_MAX 4096    // agents with their legs solved per view (the nearest are drawn first)
#define BINDINGS 5
enum { B_LOD0, B_LOD1, B_LOD2, B_IMP, BUCKETS };

typedef struct GType {
    const Scene* scene;
    int crowd, type;
    uint32_t revision;
    uint64_t key;
    GpuBuffer vat;                       // device: the cache (vec4 per corner per sample)
    GpuBuffer legs;                      // device: per corner its leg segments and weights (foot IK)
    GpuBuffer idx[CROWD_MAX_PARTS][1 + CROWD_LODS]; // device: each part's triangles over its corners, then its LODs'
    uint32_t base[CROWD_MAX_PARTS], corners[CROWD_MAX_PARTS], leg_base[CROWD_MAX_PARTS];
    int slots[CROWD_MAX_PARTS];
    uint32_t slot_first[CROWD_MAX_PARTS][1 + CROWD_LODS][CROWD_MAX_SLOTS];
    uint32_t slot_count[CROWD_MAX_PARTS][1 + CROWD_LODS][CROWD_MAX_SLOTS];
    uint8_t slot_tint[CROWD_MAX_PARTS][CROWD_MAX_SLOTS];
    float color[CROWD_MAX_PARTS][CROWD_MAX_SLOTS][3];
    int parts;
    bool has_lod;
    // impostor: the atlas (uint per texel) and the colors' table, made when an agent is first that far
    GpuBuffer atlas, table;
    bool imp_ready, imp_failed;
    uint32_t imp_tile_w, imp_tile_h, imp_w, imp_cols;
    float imp_card[3];
    int imp_clip_row[CROWD_MAX_CLIPS + 1];
    int clips;
    VkDescriptorSet set[SLOTS];
    VkBuffer set_buf[SLOTS][BINDINGS];
    uint64_t last_frame;
    bool ready;
} GType;

typedef struct Doomed {
    GpuBuffer b;
    uint64_t frame;
} Doomed;

struct CrowdGpu {
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe, imp_pipe, shadow;
    VkRenderPass shadow_pass;
    VkShaderModule vs, fs, ivs, ifs;
    VkDescriptorPool pool;
    GpuBuffer dummy;          // the bindings a type doesn't use
    GType* t[MAX_TYPES];
    int nt;
    GpuBuffer inst[SLOTS];    // host: this frame's agent records (every view)
    void* inst_map[SLOTS];
    size_t inst_used;         // bytes
    Doomed* doomed;
    int ndoomed, doomed_cap;
    int views, views_last;    // views drawn this frame / the last one (the records buffer is sized for them)
    int agents, draws, lod_agents[BUCKETS], ik_agents;
    double tris, ms;
    uint8_t* bucket;          // scratch: per agent its bucket (255: not drawn)
    int bucket_cap;
};

static bool inst_reserve(CrowdGpu* g, VkCtx* ctx, size_t bytes);

static void doom(CrowdGpu* g, VkCtx* ctx, GpuBuffer* b) {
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

static void collect(CrowdGpu* g, VkCtx* ctx) {
    int k = 0;
    for (int i = 0; i < g->ndoomed; i++) {
        if (ctx->frame_number >= g->doomed[i].frame + SLOTS + 1) gpu_buffer_destroy(ctx, &g->doomed[i].b);
        else g->doomed[k++] = g->doomed[i];
    }
    g->ndoomed = k;
}

static VkShaderModule module(VkDevice dev, const uint32_t* code, size_t size) {
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    ci.codeSize = size;
    ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    vkCreateShaderModule(dev, &ci, NULL, &m);
    return m;
}

// kind 0: the agents' meshes, 1: their shadow (depth only, into the Solid view's shadow map), 2: the impostors
static VkPipeline make_pipe(VkCtx* ctx, CrowdGpu* g, VkRenderPass rp, int kind) {
    int shadow = kind == 1;
    VkSpecializationMapEntry me = { 0, 0, sizeof(int) };
    VkSpecializationInfo spec = { 1, &me, sizeof(int), &shadow };
    VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                              { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = kind == 2 ? g->ivs : g->vs;
    st[0].pName = "main";
    st[0].pSpecializationInfo = kind == 2 ? NULL : &spec;
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = kind == 2 ? g->ifs : g->fs;
    st[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE; // two-sided, as the viewport's meshes
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    if (shadow) { // the shadow map: no acne on the lit side (the grass' bias)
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
    ci.stageCount = shadow ? 1 : 2;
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

CrowdGpu* crowd_gpu_create(VkCtx* ctx, VkRenderPass main_pass, VkDescriptorSetLayout view_layout) {
    if (!view_layout) return NULL;
    CrowdGpu* g = calloc(1, sizeof *g);
    if (!g) return NULL;
    VkDescriptorSetLayoutBinding b[BINDINGS];
    for (int i = 0; i < BINDINGS; i++)
        b[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = BINDINGS;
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
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, BINDINGS * MAX_TYPES * SLOTS };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    dpi.maxSets = MAX_TYPES * SLOTS;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    if (vkCreateDescriptorPool(ctx->device, &dpi, NULL, &g->pool) != VK_SUCCESS) goto fail;
    g->vs = module(ctx->device, CROWD_VERT, sizeof CROWD_VERT);
    g->fs = module(ctx->device, CROWD_FRAG, sizeof CROWD_FRAG);
    g->ivs = module(ctx->device, CROWD_IMP_VERT, sizeof CROWD_IMP_VERT);
    g->ifs = module(ctx->device, CROWD_IMP_FRAG, sizeof CROWD_IMP_FRAG);
    if (!g->vs || !g->fs || !g->ivs || !g->ifs) goto fail;
    g->pipe = make_pipe(ctx, g, main_pass, 0);
    g->imp_pipe = make_pipe(ctx, g, main_pass, 2);
    if (!g->pipe || !g->imp_pipe) goto fail;
    static const uint32_t zero[4] = { 0, 0, 0, 0 };
    if (!gpu_buffer_create(ctx, &g->dummy, zero, sizeof zero, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) goto fail;
    return g;
fail:
    fprintf(stderr, "[Tlender] multidões na GPU indisponíveis\n");
    crowd_gpu_destroy(g, ctx);
    return NULL;
}

static void type_free(CrowdGpu* g, VkCtx* ctx, GType* t) {
    gpu_buffer_destroy(ctx, &t->vat);
    gpu_buffer_destroy(ctx, &t->legs);
    gpu_buffer_destroy(ctx, &t->atlas);
    gpu_buffer_destroy(ctx, &t->table);
    for (int k = 0; k < CROWD_MAX_PARTS; k++)
        for (int l = 0; l <= CROWD_LODS; l++) gpu_buffer_destroy(ctx, &t->idx[k][l]);
    for (int k = 0; k < SLOTS; k++)
        if (t->set[k]) vkFreeDescriptorSets(ctx->device, g->pool, 1, &t->set[k]);
    free(t);
}

void crowd_gpu_destroy(CrowdGpu* g, VkCtx* ctx) {
    if (!g) return;
    vkDeviceWaitIdle(ctx->device);
    for (int i = 0; i < g->nt; i++) type_free(g, ctx, g->t[i]);
    for (int i = 0; i < g->ndoomed; i++) gpu_buffer_destroy(ctx, &g->doomed[i].b);
    free(g->doomed);
    free(g->bucket);
    for (int k = 0; k < SLOTS; k++) {
        if (g->inst[k].buffer && g->inst_map[k]) vkUnmapMemory(ctx->device, g->inst[k].memory);
        gpu_buffer_destroy(ctx, &g->inst[k]);
    }
    gpu_buffer_destroy(ctx, &g->dummy);
    if (g->pipe) vkDestroyPipeline(ctx->device, g->pipe, NULL);
    if (g->imp_pipe) vkDestroyPipeline(ctx->device, g->imp_pipe, NULL);
    if (g->shadow) vkDestroyPipeline(ctx->device, g->shadow, NULL);
    if (g->vs) vkDestroyShaderModule(ctx->device, g->vs, NULL);
    if (g->fs) vkDestroyShaderModule(ctx->device, g->fs, NULL);
    if (g->ivs) vkDestroyShaderModule(ctx->device, g->ivs, NULL);
    if (g->ifs) vkDestroyShaderModule(ctx->device, g->ifs, NULL);
    if (g->pool) vkDestroyDescriptorPool(ctx->device, g->pool, NULL);
    if (g->layout) vkDestroyPipelineLayout(ctx->device, g->layout, NULL);
    if (g->dsl) vkDestroyDescriptorSetLayout(ctx->device, g->dsl, NULL);
    free(g);
}

static GType* gtype(CrowdGpu* g, const Scene* s, int crowd, int type) {
    for (int i = 0; i < g->nt; i++)
        if (g->t[i]->scene == s && g->t[i]->crowd == crowd && g->t[i]->type == type) return g->t[i];
    if (g->nt >= MAX_TYPES) return NULL;
    GType* t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->scene = s;
    t->crowd = crowd;
    t->type = type;
    t->revision = UINT32_MAX;
    g->t[g->nt++] = t;
    return t;
}

static uint32_t oct_pack(const float* n) {
    float l = fabsf(n[0]) + fabsf(n[1]) + fabsf(n[2]);
    float x = l > 1e-12f ? n[0] / l : 0.0f, y = l > 1e-12f ? n[1] / l : 0.0f;
    if (n[2] < 0.0f) {
        float ox = (1.0f - fabsf(y)) * (x >= 0.0f ? 1.0f : -1.0f), oy = (1.0f - fabsf(x)) * (y >= 0.0f ? 1.0f : -1.0f);
        x = ox, y = oy;
    }
    int16_t a = (int16_t)lroundf(clampf(x, -1.0f, 1.0f) * 32767.0f), b = (int16_t)lroundf(clampf(y, -1.0f, 1.0f) * 32767.0f);
    return (uint32_t)(uint16_t)a | ((uint32_t)(uint16_t)b << 16);
}

// A buffer with data, through a one-shot staging buffer (freed once the frame is done).
static bool upload(CrowdGpu* g, VkCtx* ctx, VkCommandBuffer cmd, GpuBuffer* dst, const void* data, size_t size, VkBufferUsageFlags usage) {
    if (!gpu_buffer_create_device(ctx, dst, size, usage)) return false;
    GpuBuffer stage;
    if (!gpu_buffer_create(ctx, &stage, data, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) {
        gpu_buffer_destroy(ctx, dst);
        return false;
    }
    VkBufferCopy c = { 0, 0, size };
    vkCmdCopyBuffer(cmd, stage.buffer, dst->buffer, 1, &c);
    doom(g, ctx, &stage);
    return true;
}

static bool type_upload(CrowdGpu* g, VkCtx* ctx, VkCommandBuffer cmd, GType* t, const CrowdTypeCache* c) {
    doom(g, ctx, &t->vat);
    doom(g, ctx, &t->legs);
    doom(g, ctx, &t->atlas);
    doom(g, ctx, &t->table);
    t->imp_ready = t->imp_failed = false;
    for (int k = 0; k < CROWD_MAX_PARTS; k++)
        for (int l = 0; l <= CROWD_LODS; l++) doom(g, ctx, &t->idx[k][l]);
    t->parts = 0;
    size_t total = 0, legs = 0;
    for (int k = 0; k < c->part_count; k++) {
        total += (size_t)c->parts[k].corners * (size_t)c->samples;
        if (c->parts[k].leg_seg) legs += c->parts[k].corners;
    }
    if (!total) return false;
    float* buf = malloc(sizeof(float) * 4 * total);
    uint32_t* lw = legs ? malloc(sizeof(uint32_t) * legs) : NULL;
    if (!buf || (legs && !lw)) {
        free(buf), free(lw);
        return false;
    }
    size_t at = 0, lat = 0;
    t->has_lod = false;
    for (int k = 0; k < c->part_count; k++) {
        const CrowdPart* p = &c->parts[k];
        t->base[k] = (uint32_t)at;
        t->corners[k] = p->corners;
        t->slots[k] = p->slots > 0 ? p->slots : 1;
        for (int l = 0; l <= CROWD_LODS; l++)
            for (int sl = 0; sl < t->slots[k]; sl++) {
                if (l == 0) {
                    t->slot_first[k][0][sl] = p->slots > 0 ? p->slot_first[sl] : 0;
                    t->slot_count[k][0][sl] = p->slots > 0 ? p->slot_count[sl] : p->index_count;
                } else if (p->lod_indices[l - 1]) {
                    t->slot_first[k][l][sl] = p->lod_slot_first[l - 1][sl];
                    t->slot_count[k][l][sl] = p->lod_slot_count[l - 1][sl];
                } else { // no coarser mesh (a small part): the full one
                    t->slot_first[k][l][sl] = t->slot_first[k][0][sl];
                    t->slot_count[k][l][sl] = t->slot_count[k][0][sl];
                }
            }
        for (int sl = 0; sl < t->slots[k]; sl++) {
            memcpy(t->color[k][sl], p->slots > 0 ? p->slot_color[sl] : p->color, sizeof t->color[k][sl]);
            t->slot_tint[k][sl] = p->slots > 0 && p->slot_tint[sl] < c->tint_count ? p->slot_tint[sl] : 255;
        }
        size_t n = (size_t)p->corners * (size_t)c->samples;
        for (size_t v = 0; v < n; v++) {
            const float* src = p->vat + v * 6;
            float* d = buf + (at + v) * 4;
            d[0] = src[0], d[1] = src[1], d[2] = src[2];
            uint32_t pk = oct_pack(src + 3);
            memcpy(&d[3], &pk, sizeof pk);
        }
        at += n;
        t->leg_base[k] = UINT32_MAX;
        if (p->leg_seg) {
            t->leg_base[k] = (uint32_t)lat;
            for (uint32_t v = 0; v < p->corners; v++)
                lw[lat + v] = (uint32_t)p->leg_seg[v * 2] | (uint32_t)p->leg_seg[v * 2 + 1] << 8 | (uint32_t)p->leg_w[v * 2] << 16 |
                              (uint32_t)p->leg_w[v * 2 + 1] << 24;
            lat += p->corners;
        }
    }
    bool ok = upload(g, ctx, cmd, &t->vat, buf, sizeof(float) * 4 * total, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    free(buf);
    if (ok && lw) ok = upload(g, ctx, cmd, &t->legs, lw, sizeof(uint32_t) * legs, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    free(lw);
    for (int k = 0; ok && k < c->part_count; k++) {
        const CrowdPart* p = &c->parts[k];
        ok = upload(g, ctx, cmd, &t->idx[k][0], p->indices, sizeof(uint32_t) * p->index_count, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        for (int l = 0; ok && l < CROWD_LODS; l++)
            if (p->lod_indices[l] && p->lod_count[l]) {
                ok = upload(g, ctx, cmd, &t->idx[k][l + 1], p->lod_indices[l], sizeof(uint32_t) * p->lod_count[l], VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
                t->has_lod = true;
            }
    }
    t->clips = c->clip_count;
    t->parts = ok ? c->part_count : 0;
    return ok;
}

// The impostor atlas of a type, made and uploaded the first time an agent is that far.
static bool type_impostor(CrowdGpu* g, VkCtx* ctx, VkCommandBuffer cmd, GType* t, CrowdTypeCache* c) {
    if (t->imp_ready || t->imp_failed) return t->imp_ready;
    const CrowdImpostor* imp = crowd_impostor(c);
    if (!imp) {
        t->imp_failed = true;
        return false;
    }
    float* table = calloc((size_t)(imp->nslots ? imp->nslots : 1), sizeof(float) * 4);
    if (!table) return false;
    for (int i = 0; i < imp->nslots; i++) {
        memcpy(table + i * 4, imp->slot_color[i], sizeof(float) * 3);
        table[i * 4 + 3] = imp->slot_tint[i] < c->tint_count ? (float)imp->slot_tint[i] : 255.0f;
    }
    bool ok = upload(g, ctx, cmd, &t->atlas, imp->px, sizeof(uint32_t) * (size_t)imp->w * (size_t)imp->h, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) &&
              upload(g, ctx, cmd, &t->table, table, sizeof(float) * 4 * (size_t)(imp->nslots ? imp->nslots : 1), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    free(table);
    if (!ok) {
        t->imp_failed = true;
        return false;
    }
    t->imp_tile_w = (uint32_t)imp->tile_w, t->imp_tile_h = (uint32_t)imp->tile_h, t->imp_w = (uint32_t)imp->w;
    t->imp_cols = (uint32_t)imp->cols;
    t->imp_card[0] = imp->half_w, t->imp_card[1] = imp->height, t->imp_card[2] = imp->base;
    memcpy(t->imp_clip_row, imp->clip_row, sizeof t->imp_clip_row);
    t->imp_ready = true;
    return true;
}

static float dist_to_eye(const View3D* v, vec3 p) {
    if (v->ortho) return v->dist; // an orthographic view: as far as its zoom
    return v3_len(v3_sub(p, v->eye));
}

void crowd_gpu_prepare(CrowdGpu* g, VkCtx* ctx, VkCommandBuffer cmd, Scene* s) {
    if (!g) return;
    collect(g, ctx);
    g->inst_used = 0;
    g->agents = g->draws = g->ik_agents = 0;
    memset(g->lod_agents, 0, sizeof g->lod_agents);
    g->tris = g->ms = 0.0;
    g->views_last = g->views > 0 ? g->views : 1;
    g->views = 0;
    int nc = crowd_count(s);
    if (!nc && !g->nt) return;
    bool copied = false;
    size_t agents = 0;
    for (int i = 0; i < nc; i++) {
        int n;
        const CrowdDesc* d;
        if (!crowd_current(s, i, &n, &d) || !d) continue;
        agents += (size_t)n;
        for (int k = 0; k < d->type_count; k++) {
            CrowdTypeCache* c = (CrowdTypeCache*)crowd_type_cache_peek(s, i, k);
            if (!c) continue;
            GType* t = gtype(g, s, i, k);
            if (!t) continue;
            t->last_frame = ctx->frame_number;
            if (t->revision != c->revision || t->key != c->key || !t->ready) {
                t->ready = type_upload(g, ctx, cmd, t, c);
                t->revision = c->revision;
                t->key = c->key;
                copied = true;
            }
            // the impostors when the crowd uses them (made once: ~ tens of ms for a character)
            if (t->ready && d->imp_dist > 0.0f && d->show_viewport && !t->imp_ready && !t->imp_failed) copied |= type_impostor(g, ctx, cmd, t, c);
        }
    }
    // the records of every agent in each view of the last frame (and one more view), and their legs' blocks
    size_t ik = agents < IK_MAX ? agents : IK_MAX;
    if (agents) inst_reserve(g, ctx, (agents * AGENT_VEC4 + ik * IK_VEC4 + (size_t)MAX_TYPES * AGENT_VEC4) * sizeof(float) * 4 * (size_t)(g->views_last + 1));
    if (copied) {
        VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 1, &mb, 0, NULL, 0, NULL);
    }
    for (int i = 0; i < g->nt;) { // types gone (not drawn for a while): their memory back
        if (ctx->frame_number > g->t[i]->last_frame + 240) {
            vkDeviceWaitIdle(ctx->device);
            type_free(g, ctx, g->t[i]);
            g->t[i] = g->t[--g->nt];
            continue;
        }
        i++;
    }
}

static VkDescriptorSet type_set(CrowdGpu* g, VkCtx* ctx, GType* t, VkBuffer inst) {
    uint32_t slot = ctx->frame % SLOTS;
    if (!t->set[slot]) {
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = g->pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &g->dsl;
        if (vkAllocateDescriptorSets(ctx->device, &ai, &t->set[slot]) != VK_SUCCESS) return VK_NULL_HANDLE;
        memset(t->set_buf[slot], 0, sizeof t->set_buf[slot]);
    }
    VkBuffer want[BINDINGS] = { t->vat.buffer, inst, t->legs.buffer ? t->legs.buffer : g->dummy.buffer,
                                t->atlas.buffer ? t->atlas.buffer : g->dummy.buffer, t->table.buffer ? t->table.buffer : g->dummy.buffer };
    if (memcmp(want, t->set_buf[slot], sizeof want) != 0) {
        VkDescriptorBufferInfo bi[BINDINGS];
        VkWriteDescriptorSet w[BINDINGS];
        for (int k = 0; k < BINDINGS; k++) {
            bi[k] = (VkDescriptorBufferInfo){ want[k], 0, VK_WHOLE_SIZE };
            w[k] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            w[k].dstSet = t->set[slot];
            w[k].dstBinding = (uint32_t)k;
            w[k].descriptorCount = 1;
            w[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[k].pBufferInfo = &bi[k];
        }
        vkUpdateDescriptorSets(ctx->device, BINDINGS, w, 0, NULL);
        memcpy(t->set_buf[slot], want, sizeof want);
    }
    return t->set[slot];
}

// This frame's records buffer holds at least `bytes` (prepare: its slot's last frame is done, the fence waited).
static bool inst_reserve(CrowdGpu* g, VkCtx* ctx, size_t bytes) {
    uint32_t slot = ctx->frame % SLOTS;
    GpuBuffer* b = &g->inst[slot];
    if (b->buffer && b->size >= bytes) return true;
    if (b->buffer) {
        vkUnmapMemory(ctx->device, b->memory);
        gpu_buffer_destroy(ctx, b);
        g->inst_map[slot] = NULL;
    }
    size_t cap = 1 << 18;
    while (cap < bytes) cap *= 2;
    if (!gpu_buffer_create(ctx, b, NULL, cap, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) return false;
    if (vkMapMemory(ctx->device, b->memory, 0, cap, 0, &g->inst_map[slot]) != VK_SUCCESS) {
        gpu_buffer_destroy(ctx, b);
        return false;
    }
    return true;
}

// `vec4s` more of this frame's records (at a whole record: the instance indices count records); NULL when the buffer
// is full (a view more than the last frame had: the next frame's buffer is larger). *at: its first vec4.
static float* inst_alloc(CrowdGpu* g, VkCtx* ctx, size_t vec4s, uint32_t* at, bool records) {
    uint32_t slot = ctx->frame % SLOTS;
    GpuBuffer* b = &g->inst[slot];
    size_t rec = sizeof(float) * 4 * (records ? AGENT_VEC4 : 1);
    size_t start = (g->inst_used + rec - 1) / rec * rec, bytes = vec4s * sizeof(float) * 4;
    if (!b->buffer || !g->inst_map[slot] || start + bytes > b->size) return NULL;
    float* p = (float*)((char*)g->inst_map[slot] + start);
    g->inst_used = start + bytes;
    if (at) *at = (uint32_t)(start / (sizeof(float) * 4));
    return p;
}

typedef struct DPush {
    float viewproj[16];
    float color[4];
    uint32_t info[4];
} DPush;

typedef struct IPush {
    float viewproj[16];
    float eye[4];
    uint32_t atlas[4];
    float card[4];
} IPush;

static void view_planes(mat4 m, float planes[6][4]) {
    float r[4][4];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) r[i][j] = m.m[j * 4 + i];
    for (int p = 0; p < 6; p++) {
        int a = p / 2;
        float sg = (p & 1) ? -1.0f : 1.0f;
        for (int j = 0; j < 4; j++) planes[p][j] = a == 2 && sg > 0.0f ? r[2][j] : r[3][j] + sg * r[a][j];
        float l = sqrtf(planes[p][0] * planes[p][0] + planes[p][1] * planes[p][1] + planes[p][2] * planes[p][2]);
        if (l > 1e-12f)
            for (int j = 0; j < 4; j++) planes[p][j] /= l;
    }
}

// An agent's record (crowd.vert): place, heading, tilt, scale, its tint, the IK block, the impostor's row, its pose's
// samples and its colors.
static void write_record(float* r, const CrowdAgentFrame* ag, const CrowdTypeDesc* ty, const CrowdTypeCache* c,
                         const uint32_t* tints, uint32_t ik_at, uint32_t imp_row) {
    float tint[2];
    crowd_agent_tint(ty, ag->seed, tint);
    r[0] = ag->pos.x, r[1] = ag->pos.y, r[2] = ag->pos.z, r[3] = ag->heading;
    r[4] = ag->tilt[0], r[5] = ag->tilt[1], r[6] = ag->scale, r[7] = tint[0];
    r[8] = tint[1], r[11] = 0.0f;
    memcpy(&r[9], &ik_at, sizeof ik_at);
    memcpy(&r[10], &imp_row, sizeof imp_row);
    uint32_t s0[4] = { 0, 0, 0, 0 }, s1[4] = { 0, 0, 0, 0 };
    float tt[4] = { 0, 0, 0, 0 }, w[4] = { 1, 0, 0, 0 };
    // every sample but the negligible ones (a hard cut by distance popped the pose as agents crossed it)
    int ns = 0;
    float wsum = 0.0f;
    for (int q = 0; q < ag->pose.n; q++)
        if (ag->pose.w[q] >= 0.02f) wsum += ag->pose.w[q];
    for (int q = 0; q < ag->pose.n; q++) {
        if (ag->pose.w[q] < 0.02f) continue;
        int a0, a1;
        float u;
        if (ag->pose.clip[q] >= 0) crowd_clip_sample(c, ag->pose.clip[q], ag->pose.time[q], &a0, &a1, &u);
        else a0 = a1 = 0, u = 0.0f;
        s0[ns] = (uint32_t)a0, s1[ns] = (uint32_t)a1, tt[ns] = u;
        w[ns] = wsum > 1e-6f ? ag->pose.w[q] / wsum : 0.0f;
        ns++;
    }
    if (!ns) w[0] = 1.0f; // the rest pose
    memcpy(r + 12, s0, sizeof s0);
    memcpy(r + 16, s1, sizeof s1);
    memcpy(r + 20, tt, sizeof tt);
    memcpy(r + 24, w, sizeof w);
    if (tints) memcpy(r + 28, tints, sizeof(uint32_t) * CROWD_MAX_TINTS);
    else memset(r + 28, 0, sizeof(uint32_t) * CROWD_MAX_TINTS);
}

// The impostor tile row of an agent's pose: its heaviest sample's clip and the frame nearest its time.
static uint32_t impostor_row(const GType* t, const CrowdTypeCache* c, const CrowdPose* p) {
    int best = -1;
    float bw = -1.0f;
    for (int q = 0; q < p->n; q++)
        if (p->w[q] > bw) bw = p->w[q], best = q;
    if (best < 0 || p->clip[best] < 0 || p->clip[best] >= c->clip_count) return 0;
    const CrowdClip* cl = &c->clips[p->clip[best]];
    float len = cl->end - cl->start, u = len > 1e-6f ? (p->time[best] - cl->start) / len : 0.0f;
    u -= floorf(u);
    int f = (int)lroundf(u * CROWD_IMP_FRAMES) % CROWD_IMP_FRAMES;
    return (uint32_t)(t->imp_clip_row[p->clip[best] + 1] + f);
}

// The crowds in a view (shadow: into the Solid view's shadow map with its matrix, the meshes only).
static void draw_crowds(CrowdGpu* g, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, mat4 viewproj, bool shadow) {
    VkPipeline pipe = shadow ? g->shadow : g->pipe;
    if (!pipe) return;
    int nc = crowd_count(s);
    if (!nc) return;
    double t0 = tl_time_seconds();
    g->views++;
    float planes[6][4];
    view_planes(viewproj, planes);
    uint32_t slot = ctx->frame % SLOTS;
    VkPipeline bound = VK_NULL_HANDLE;
    int ik_left = IK_MAX;
    for (int i = 0; i < nc; i++) {
        int n;
        const CrowdDesc* d;
        const CrowdAgentFrame* f = crowd_current(s, i, &n, &d);
        if (!f || !d || !n || !d->show_viewport) continue;
        if (g->bucket_cap < n) {
            uint8_t* b = realloc(g->bucket, (size_t)n);
            if (!b) continue;
            g->bucket = b;
            g->bucket_cap = n;
        }
        uint32_t keep = d->display >= 1.0f ? UINT32_MAX : (uint32_t)(d->display * 4294967295.0);
        for (int k = 0; k < d->type_count; k++) {
            GType* t = NULL;
            for (int q = 0; q < g->nt && !t; q++)
                if (g->t[q]->scene == s && g->t[q]->crowd == i && g->t[q]->type == k) t = g->t[q];
            const CrowdTypeCache* c = crowd_type_cache_peek(s, i, k);
            if (!t || !t->ready || !t->parts || !c || t->revision != c->revision) continue;
            const CrowdTypeDesc* ty = &d->types[k];
            // 1. the visible agents of this type and their level of detail
            int count[BUCKETS] = { 0 };
            bool imp = !shadow && d->imp_dist > 0.0f && t->imp_ready;
            for (int a = 0; a < n; a++) {
                const CrowdAgentFrame* ag = &f[a];
                g->bucket[a] = 255;
                if (ag->type != k || (keep != UINT32_MAX && crowd_hash(ag->seed ^ 0x51u) > keep)) continue;
                float rad = c->radius * ag->scale + 0.1f;
                bool out = false;
                for (int p = 0; p < 5 && !out; p++) // the far plane: no cut (agents far away stay)
                    out = planes[p][0] * ag->pos.x + planes[p][1] * ag->pos.y + planes[p][2] * ag->pos.z + planes[p][3] < -rad;
                if (out) continue;
                float dist = dist_to_eye(v, ag->pos);
                int b = imp && dist >= d->imp_dist ? B_IMP : !t->has_lod ? B_LOD0 : d->lod2 > 0.0f && dist >= d->lod2 ? B_LOD2
                                                                         : d->lod1 > 0.0f && dist >= d->lod1 ? B_LOD1 : B_LOD0;
                g->bucket[a] = (uint8_t)b;
                count[b]++;
            }
            int total = count[0] + count[1] + count[2] + count[3];
            if (!total) continue;
            // 2. their records, bucket by bucket, then the legs' blocks of the near ones
            uint32_t first;
            float* rec = inst_alloc(g, ctx, (size_t)total * AGENT_VEC4, &first, true);
            if (!rec) continue;
            uint32_t start[BUCKETS], fill[BUCKETS];
            start[0] = 0;
            for (int b = 1; b < BUCKETS; b++) start[b] = start[b - 1] + (uint32_t)count[b - 1];
            memcpy(fill, start, sizeof fill);
            bool legs = !shadow && d->has_ik && c->legs && d->ik_dist > 0.0f;
            for (int a = 0; a < n; a++) {
                int b = g->bucket[a];
                if (b == 255) continue;
                const CrowdAgentFrame* ag = &f[a];
                uint32_t ik_at = 0;
                if (legs && b <= B_LOD1 && ik_left > 0) {
                    float dist = dist_to_eye(v, ag->pos);
                    float wgt = clampf((d->ik_dist - dist) / (0.2f * d->ik_dist), 0.0f, 1.0f); // fades out before its distance
                    CrowdLegIK ik;
                    if (wgt > 0.0f) crowd_leg_ik(c, d, ag, wgt, &ik);
                    float* blk = wgt > 0.0f && ik.on ? inst_alloc(g, ctx, IK_VEC4, &ik_at, false) : NULL;
                    if (blk) {
                        for (int sg = 0; sg < CROWD_SEGS; sg++) {
                            memcpy(blk + sg * 8, ik.q[sg], sizeof(float) * 4);
                            memcpy(blk + sg * 8 + 4, ik.t[sg], sizeof(float) * 3);
                            blk[sg * 8 + 7] = 0.0f;
                        }
                        ik_left--;
                        g->ik_agents++;
                    } else ik_at = 0;
                }
                uint32_t row = b == B_IMP ? impostor_row(t, c, &ag->pose) : 0;
                write_record(rec + (size_t)fill[b] * AGENT_VEC4 * 4, ag, ty, c, crowd_agent_tints(s, i, a), ik_at, row);
                fill[b]++;
            }
            VkDescriptorSet set = type_set(g, ctx, t, g->inst[slot].buffer);
            if (!set) continue;
            // 3. the meshes of each level, one draw per (part, material)
            for (int b = B_LOD0; b <= B_LOD2; b++) {
                if (!count[b]) continue;
                if (bound != pipe) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
                    bound = pipe;
                }
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->layout, 1, 1, &set, 0, NULL);
                for (int p = 0; p < t->parts; p++) {
                    int lv = t->idx[p][b].buffer ? b : 0;
                    vkCmdBindIndexBuffer(cmd, t->idx[p][lv].buffer, 0, VK_INDEX_TYPE_UINT32);
                    for (int sl = 0; sl < t->slots[p]; sl++) {
                        uint32_t cnt = t->slot_count[p][lv][sl];
                        if (!cnt) continue;
                        DPush pc;
                        memcpy(pc.viewproj, viewproj.m, sizeof pc.viewproj);
                        const float* col = t->color[p][sl];
                        pc.color[0] = col[0], pc.color[1] = col[1], pc.color[2] = col[2], pc.color[3] = 1.0f;
                        pc.info[0] = t->base[p];
                        pc.info[1] = t->corners[p];
                        pc.info[2] = t->slot_tint[p][sl];
                        pc.info[3] = t->leg_base[p];
                        vkCmdPushConstants(cmd, g->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
                        vkCmdDrawIndexed(cmd, cnt, (uint32_t)count[b], t->slot_first[p][lv][sl], 0, first / AGENT_VEC4 + start[b]);
                        g->draws++;
                        g->tris += (double)cnt / 3.0 * count[b];
                    }
                }
            }
            // 4. the impostors: one card each
            if (count[B_IMP] && g->imp_pipe) {
                if (bound != g->imp_pipe) {
                    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->imp_pipe);
                    bound = g->imp_pipe;
                }
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->layout, 1, 1, &set, 0, NULL);
                IPush pc;
                memcpy(pc.viewproj, viewproj.m, sizeof pc.viewproj);
                if (v->ortho) pc.eye[0] = -v->forward.x, pc.eye[1] = -v->forward.y, pc.eye[2] = -v->forward.z, pc.eye[3] = 0.0f;
                else pc.eye[0] = v->eye.x, pc.eye[1] = v->eye.y, pc.eye[2] = v->eye.z, pc.eye[3] = 1.0f;
                pc.atlas[0] = t->imp_tile_w, pc.atlas[1] = t->imp_tile_h, pc.atlas[2] = t->imp_w, pc.atlas[3] = t->imp_cols;
                pc.card[0] = t->imp_card[0], pc.card[1] = t->imp_card[1], pc.card[2] = t->imp_card[2], pc.card[3] = 0.0f;
                vkCmdPushConstants(cmd, g->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
                vkCmdDraw(cmd, 6, (uint32_t)count[B_IMP], 0, first / AGENT_VEC4 + start[B_IMP]);
                g->draws++;
                g->tris += 2.0 * count[B_IMP];
            }
            if (!shadow) {
                g->agents += total;
                for (int b = 0; b < BUCKETS; b++) g->lod_agents[b] += count[b];
            }
        }
    }
    g->ms += (tl_time_seconds() - t0) * 1e3;
}

void crowd_gpu_draw(CrowdGpu* g, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v) {
    if (!g) return;
    draw_crowds(g, ctx, cmd, s, v, v->viewproj, false);
}

void crowd_gpu_draw_shadow(CrowdGpu* g, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, VkRenderPass shadow_pass,
                           mat4 viewproj) {
    if (!g || !crowd_count(s)) return;
    if (!g->shadow || g->shadow_pass != shadow_pass) {
        if (g->shadow) {
            vkDeviceWaitIdle(ctx->device);
            vkDestroyPipeline(ctx->device, g->shadow, NULL);
        }
        g->shadow = make_pipe(ctx, g, shadow_pass, 1);
        g->shadow_pass = shadow_pass;
        if (!g->shadow) return;
    }
    draw_crowds(g, ctx, cmd, s, v, viewproj, true);
}

void crowd_gpu_stats(const CrowdGpu* g, int* agents, double* tris, int* draws, double* ms) {
    *agents = g ? g->agents : 0;
    *tris = g ? g->tris : 0.0;
    *draws = g ? g->draws : 0;
    *ms = g ? g->ms : 0.0;
}

void crowd_gpu_lod_stats(const CrowdGpu* g, int out[4], int* ik) {
    for (int b = 0; b < BUCKETS; b++) out[b] = g ? g->lod_agents[b] : 0;
    *ik = g ? g->ik_agents : 0;
}

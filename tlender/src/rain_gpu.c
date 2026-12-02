// The rain in the viewport (rain_gpu.h): the scene's height map and drip points in GPU memory (uploaded when the map
// changes) and every frame two instanced draws made by shaders/rain.vert: the drops around the camera (streaks that
// splash on the surfaces) and the drips. Alpha blended, depth tested, no depth writes: drawn in every shading mode
// (over the rendered image too, against its depth).
#include "rain_gpu.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rain.h"
#include "rain_obj.h"
#include "scene.h"
#include "view3d.h"
#include "vkctx.h"

static const uint32_t RAIN_VERT[] =
#include "rain.vert.inc"
    ;
static const uint32_t RAIN_FRAG[] =
#include "rain.frag.inc"
    ;

#define SLOTS TL_FRAMES_IN_FLIGHT
#define PARAMS 7
#define BINDINGS 5
#define FALLS 1024 // drops falling off the moving objects drawn (rain_obj.h)
#define DRIP_INFLIGHT 3
#define DOOMED 64 // buffers waiting for the frames that use them (an update of the map in place: 3 a frame while dragging)

typedef struct Doomed {
    GpuBuffer b;
    uint64_t frame;
} Doomed;

struct RainGpu {
    VkDescriptorSetLayout dsl;
    VkPipelineLayout layout;
    VkPipeline pipe;
    VkShaderModule vs, fs;
    VkDescriptorPool pool;
    VkDescriptorSet set[SLOTS];
    VkBuffer set_buf[SLOTS][BINDINGS];
    GpuBuffer height, drips;   // device: per cell the rain's first surface and the puddle; the drip points
    GpuBuffer fields;          // device: the force fields (rain_fields_buffer), or a zero
    uint64_t fields_key;
    GpuBuffer params[SLOTS];   // host: the frame's parameters
    void* params_map[SLOTS];
    GpuBuffer falls[SLOTS];    // host: the drops falling off the moving objects this frame
    void* falls_map[SLOTS];
    float* hbuf;               // the cells as uploaded (height, puddle)
    size_t hcap;
    const Scene* scene;
    int map_rev;               // the map uploaded
    int cells, drip_count;
    Doomed doomed[DOOMED];
    int ndoomed;
    int drops_drawn, drips_drawn;
};

static void doom(RainGpu* g, VkCtx* ctx, GpuBuffer* b) {
    if (!b->buffer) return;
    if (g->ndoomed == DOOMED) {
        // Full (the map uploaded again every frame: an object moving under the rain). The submitted frames' buffers go
        // once the GPU is idle; this frame's stay: its command buffer, not submitted yet, copies from its staging
        // buffers (destroying them too was the VK_ERROR_DEVICE_LOST of tlender-reports issue 5).
        vkDeviceWaitIdle(ctx->device);
        int k = 0;
        for (int i = 0; i < g->ndoomed; i++) {
            if (g->doomed[i].frame < ctx->frame_number) gpu_buffer_destroy(ctx, &g->doomed[i].b);
            else g->doomed[k++] = g->doomed[i];
        }
        g->ndoomed = k;
    }
    g->doomed[g->ndoomed].b = *b;
    g->doomed[g->ndoomed].frame = ctx->frame_number;
    g->ndoomed++;
    memset(b, 0, sizeof *b);
}

static void collect(RainGpu* g, VkCtx* ctx) {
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

static VkPipeline make_pipe(VkCtx* ctx, RainGpu* g, VkRenderPass rp) {
    VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                              { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = g->vs;
    st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = g->fs;
    st[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = vkctx_samples_for(rp); // the window's MSAA in its pass
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = VK_FALSE;
    ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineColorBlendAttachmentState blend = { 0 };
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
    blend.colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cb.attachmentCount = 1;
    cb.pAttachments = &blend;
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dy.dynamicStateCount = 2;
    dy.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo ci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    ci.stageCount = 2;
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

RainGpu* rain_gpu_create(VkCtx* ctx, VkRenderPass main_pass) {
    RainGpu* g = calloc(1, sizeof *g);
    if (!g) return NULL;
    g->map_rev = -1;
    VkDescriptorSetLayoutBinding b[BINDINGS];
    for (int i = 0; i < BINDINGS; i++)
        b[i] = (VkDescriptorSetLayoutBinding){ (uint32_t)i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
                                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = BINDINGS;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(ctx->device, &li, NULL, &g->dsl) != VK_SUCCESS) goto fail;
    VkPushConstantRange range = { VK_SHADER_STAGE_VERTEX_BIT, 0, 96 };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &g->dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &range;
    if (vkCreatePipelineLayout(ctx->device, &pli, NULL, &g->layout) != VK_SUCCESS) goto fail;
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, BINDINGS * SLOTS };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dpi.maxSets = SLOTS;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes = &ps;
    if (vkCreateDescriptorPool(ctx->device, &dpi, NULL, &g->pool) != VK_SUCCESS) goto fail;
    for (int k = 0; k < SLOTS; k++) {
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = g->pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &g->dsl;
        if (vkAllocateDescriptorSets(ctx->device, &ai, &g->set[k]) != VK_SUCCESS) goto fail;
        if (!gpu_buffer_create(ctx, &g->params[k], NULL, sizeof(float) * 4 * PARAMS, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) goto fail;
        vkMapMemory(ctx->device, g->params[k].memory, 0, sizeof(float) * 4 * PARAMS, 0, &g->params_map[k]);
        if (!gpu_buffer_create(ctx, &g->falls[k], NULL, sizeof(float) * 8 * FALLS, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) goto fail;
        vkMapMemory(ctx->device, g->falls[k].memory, 0, sizeof(float) * 8 * FALLS, 0, &g->falls_map[k]);
    }
    g->vs = module(ctx->device, RAIN_VERT, sizeof RAIN_VERT);
    g->fs = module(ctx->device, RAIN_FRAG, sizeof RAIN_FRAG);
    if (!g->vs || !g->fs) goto fail;
    g->pipe = make_pipe(ctx, g, main_pass);
    if (!g->pipe) goto fail;
    return g;
fail:
    fprintf(stderr, "[Tlender] chuva na GPU indisponível\n");
    rain_gpu_destroy(g, ctx);
    return NULL;
}

void rain_gpu_destroy(RainGpu* g, VkCtx* ctx) {
    if (!g) return;
    vkDeviceWaitIdle(ctx->device);
    for (int i = 0; i < g->ndoomed; i++) gpu_buffer_destroy(ctx, &g->doomed[i].b);
    gpu_buffer_destroy(ctx, &g->height);
    gpu_buffer_destroy(ctx, &g->drips);
    gpu_buffer_destroy(ctx, &g->fields);
    for (int k = 0; k < SLOTS; k++) {
        if (g->params_map[k]) vkUnmapMemory(ctx->device, g->params[k].memory);
        gpu_buffer_destroy(ctx, &g->params[k]);
        if (g->falls_map[k]) vkUnmapMemory(ctx->device, g->falls[k].memory);
        gpu_buffer_destroy(ctx, &g->falls[k]);
    }
    free(g->hbuf);
    if (g->pipe) vkDestroyPipeline(ctx->device, g->pipe, NULL);
    if (g->vs) vkDestroyShaderModule(ctx->device, g->vs, NULL);
    if (g->fs) vkDestroyShaderModule(ctx->device, g->fs, NULL);
    if (g->pool) vkDestroyDescriptorPool(ctx->device, g->pool, NULL);
    if (g->layout) vkDestroyPipelineLayout(ctx->device, g->layout, NULL);
    if (g->dsl) vkDestroyDescriptorSetLayout(ctx->device, g->dsl, NULL);
    free(g);
}

// A device buffer with data, through a staging buffer freed once the frame is done.
static bool upload_new(RainGpu* g, VkCtx* ctx, VkCommandBuffer cmd, GpuBuffer* dst, const void* data, size_t size) {
    doom(g, ctx, dst);
    if (!gpu_buffer_create_device(ctx, dst, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT)) return false;
    GpuBuffer st;
    memset(&st, 0, sizeof st);
    if (!gpu_buffer_create(ctx, &st, data, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) return false;
    VkBufferCopy c = { 0, 0, size };
    vkCmdCopyBuffer(cmd, st.buffer, dst->buffer, 1, &c);
    doom(g, ctx, &st);
    return true;
}

// Rows of a device buffer written again through a staging buffer (an update of the map in place).
static bool upload_part(RainGpu* g, VkCtx* ctx, VkCommandBuffer cmd, GpuBuffer* dst, size_t offset, const void* data, size_t size) {
    GpuBuffer st;
    memset(&st, 0, sizeof st);
    if (!gpu_buffer_create(ctx, &st, data, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) return false;
    VkBufferCopy c = { 0, offset, size };
    vkCmdCopyBuffer(cmd, st.buffer, dst->buffer, 1, &c);
    doom(g, ctx, &st);
    return true;
}

// Rows y0..y1 of the cells as the shader reads them: the rain's first surface (the static map's or a moving object's,
// the higher) and the puddle there.
static void cells_rows(RainGpu* g, const RainMap* m, float depth, int y0, int y1) {
    for (int y = y0; y <= y1; y++)
        for (int x = 0; x < m->w; x++) {
            size_t i = (size_t)y * m->w + x;
            float h = m->height[i];
            if (m->dyn && m->dyn[i] > h) h = m->dyn[i];
            g->hbuf[i * 2] = h;
            g->hbuf[i * 2 + 1] = fminf(m->puddle[i] / (2.0f * depth), 1.0f);
        }
}

void rain_gpu_prepare(RainGpu* g, VkCtx* ctx, VkCommandBuffer cmd, Scene* s) {
    if (!g) return;
    collect(g, ctx);
    if (!s->rain.enabled) return;
    const RainMap* m = rain_map_get_live(s); // never waits: a big change is made on a worker, the map of before meanwhile
    if (!m) return;
    // the force fields (uploaded again when they move or change)
    int nf = 0;
    uint64_t fk = 0;
    const float* fb = rain_fields_buffer(s, &nf, &fk);
    bool fields_new = !g->fields.buffer || fk != g->fields_key;
    if (g->scene == s && g->map_rev == m->revision && g->height.buffer && !fields_new) return;
    VkMemoryBarrier war = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &war, 0, NULL, 0, NULL);
    bool ok = true;
    if (fields_new) {
        float zero[4] = { 0 };
        if (upload_new(g, ctx, cmd, &g->fields, fb ? fb : zero, fb ? sizeof(float) * (size_t)nf : sizeof zero)) g->fields_key = fk;
        else ok = false;
    }
    size_t ncell = (size_t)m->w * m->h;
    if (g->hcap < ncell) {
        float* nb = realloc(g->hbuf, sizeof(float) * 2 * ncell);
        if (!nb) return;
        g->hbuf = nb;
        g->hcap = ncell;
    }
    float depth = fmaxf(s->rain.puddle_depth, 0.001f);
    int y0, y1;
    if (g->scene == s && g->height.buffer && g->cells == m->w && rain_map_rows_since(s, g->map_rev, &y0, &y1)) {
        if (y0 <= y1) {
            cells_rows(g, m, depth, y0, y1);
            ok = upload_part(g, ctx, cmd, &g->height, sizeof(float) * 2 * (size_t)y0 * m->w, g->hbuf + (size_t)y0 * m->w * 2,
                             sizeof(float) * 2 * (size_t)(y1 - y0 + 1) * m->w) && ok;
        }
    } else {
        cells_rows(g, m, depth, 0, m->h - 1);
        ok = upload_new(g, ctx, cmd, &g->height, g->hbuf, sizeof(float) * 2 * ncell) && ok;
    }
    int nd = m->drip_count;
    float* d = malloc(sizeof(float) * 8 * (size_t)(nd ? nd : 1));
    if (d) {
        memset(d, 0, sizeof(float) * 8 * (size_t)(nd ? nd : 1));
        for (int i = 0; i < nd; i++) {
            const RainDrip* r = &m->drips[i];
            d[i * 8 + 0] = r->x, d[i * 8 + 1] = r->y, d[i * 8 + 2] = r->z, d[i * 8 + 3] = r->ground;
            d[i * 8 + 4] = r->rate;
        }
        ok = upload_new(g, ctx, cmd, &g->drips, d, sizeof(float) * 8 * (size_t)(nd ? nd : 1)) && ok;
        free(d);
    }
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    // every slot's descriptor set writes the new buffers again (a new buffer may reuse a destroyed one's handle, and
    // the handle comparison in rain_gpu_draw would keep the old memory bound)
    memset(g->set_buf, 0, sizeof g->set_buf);
    if (ok) {
        g->scene = s;
        g->map_rev = m->revision;
        g->cells = m->w;
        g->drip_count = nd;
    }
}

void rain_gpu_draw(RainGpu* g, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, float viewport_h) {
    if (!g || !g->pipe || !s->rain.enabled || g->scene != s || !g->height.buffer || !g->drips.buffer || !g->fields.buffer) return;
    const RainSettings* r = &s->rain;
    if ((float)s->frame_current < r->start_frame) return;
    uint32_t slot = ctx->frame % SLOTS;
    VkBuffer want[BINDINGS] = { g->height.buffer, g->drips.buffer, g->params[slot].buffer, g->fields.buffer, g->falls[slot].buffer };
    if (memcmp(want, g->set_buf[slot], sizeof want) != 0) {
        VkDescriptorBufferInfo bi[BINDINGS];
        VkWriteDescriptorSet w[BINDINGS];
        for (int k = 0; k < BINDINGS; k++) {
            bi[k] = (VkDescriptorBufferInfo){ want[k], 0, VK_WHOLE_SIZE };
            w[k] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
            w[k].dstSet = g->set[slot];
            w[k].dstBinding = (uint32_t)k;
            w[k].descriptorCount = 1;
            w[k].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[k].pBufferInfo = &bi[k];
        }
        vkUpdateDescriptorSets(ctx->device, BINDINGS, w, 0, NULL);
        memcpy(g->set_buf[slot], want, sizeof want);
    }
    const RainMap* m = rain_map_peek(s);
    float* p = g->params_map[slot];
    float fps = s->fps > 0.0f ? s->fps : 24.0f;
    float speed = rain_particle_speed(r);
    vec3 dir = rain_direction(r);
    float t = (float)(s->frame_current - 1) / fps;
    p[0] = t, p[1] = speed, p[2] = 0.03f * r->streak_length, p[3] = r->drop_size * 0.001f;
    p[4] = dir.x, p[5] = dir.y, p[6] = dir.z, p[7] = r->brightness;
    p[8] = m ? m->x0 : 0, p[9] = m ? m->y0 : 0, p[10] = m ? m->cell * m->w : 1, p[11] = m ? (float)m->w : 0;
    p[12] = fmaxf(r->radius, 2.0f), p[13] = fmaxf(r->radius, 2.0f) * 1.2f, p[14] = r->splashes, p[15] = r->drips;
    p[16] = 0.72f, p[17] = 0.76f, p[18] = 0.82f, p[19] = 0.4f;
    bool snow = r->kind == RAIN_KIND_SNOW;
    p[20] = snow ? 1.0f : 0.0f, p[21] = r->sway, p[22] = r->use_fields && g->fields_key ? 1.0f : 0.0f, p[23] = r->field_weight;
    p[24] = r->flake_size * 0.001f, p[25] = fmaxf(r->splash_scale, 0.0f), p[26] = 0.0f, p[27] = 0.0f;
    if (snow) p[14] = 0.0f, p[15] = 0.0f; // flakes don't splash, nothing drips
    // the drops falling off the moving objects
    const float* fl = NULL;
    int nfl = snow ? 0 : rain_obj_falling(s, &fl);
    if (nfl > FALLS) nfl = FALLS;
    if (nfl && g->falls_map[slot]) memcpy(g->falls_map[slot], fl, sizeof(float) * 8 * (size_t)nfl);
    else nfl = 0;
    p[26] = (float)nfl;
    struct {
        float viewproj[16];
        float eye[4];
        uint32_t info[4];
    } pc;
    memcpy(pc.viewproj, v->viewproj.m, sizeof pc.viewproj);
    pc.eye[0] = v->eye.x, pc.eye[1] = v->eye.y, pc.eye[2] = v->eye.z, pc.eye[3] = 2.0f / fmaxf(viewport_h, 1.0f);
    int drops = rain_drop_count(r);
    int drip_inst = r->drips > 0.0f ? g->drip_count * DRIP_INFLIGHT : 0;
    if (snow) drip_inst = 0;
    pc.info[0] = (uint32_t)drops, pc.info[1] = (uint32_t)drops, pc.info[2] = DRIP_INFLIGHT, pc.info[3] = (uint32_t)(drops + drip_inst);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g->layout, 0, 1, &g->set[slot], 0, NULL);
    vkCmdPushConstants(cmd, g->layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof pc, &pc);
    if (drops + drip_inst + nfl > 0) vkCmdDraw(cmd, 6, (uint32_t)(drops + drip_inst + nfl), 0, 0);
    g->drops_drawn = drops;
    g->drips_drawn = g->drip_count;
}

void rain_gpu_stats(const RainGpu* g, int* drops, int* drips) {
    *drops = g ? g->drops_drawn : 0;
    *drips = g ? g->drips_drawn : 0;
}

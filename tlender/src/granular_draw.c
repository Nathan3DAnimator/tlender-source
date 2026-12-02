// The deformable terrain in the viewport (granular_draw.h): the solver attached to the renderer's device, and the loose
// grains of every terrain drawn as instanced sphere impostors (shaders/granular_draw.*) from a host buffer per frame in
// flight, filled once per frame (granular_display_grains: the shown frame, live or cached).
#include "granular_draw.h"
#include "gpu_pipeline_cache.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "granular.h"
#include "renderer.h"
#include "scene.h"

static const uint32_t gdraw_vert_spv[] =
#include "granular_draw.vert.inc"
    ;
static const uint32_t gdraw_frag_spv[] =
#include "granular_draw.frag.inc"
    ;

#define MAX_GRAINS 4000000 // drawn per frame (evenly skipped beyond)

typedef struct GrainVertex {
    float grain[4]; // xyz radius
    float color[4];
} GrainVertex;

typedef struct DrawPush {
    float viewproj[16];
    float right[4], up[4], light[4];
} DrawPush;

typedef struct GDraw {
    VkPipelineLayout layout;
    VkPipeline pipe;
    GpuBuffer buf[TL_FRAMES_IN_FLIGHT];
    void* map[TL_FRAMES_IN_FLIGHT];
    uint32_t cap[TL_FRAMES_IN_FLIGHT];
    uint32_t count;
    uint64_t filled_frame; // the frame the buffer was filled for (several views draw it)
    bool ok;
} GDraw;

static GDraw g;

static VkShaderModule module(VkDevice dev, const uint32_t* code, size_t size) {
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    ci.codeSize = size;
    ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    vkCreateShaderModule(dev, &ci, NULL, &m);
    return m;
}

void granular_draw_init(VkCtx* ctx) {
    memset(&g, 0, sizeof g);
    char err[160] = "";
    if (!granular_gpu_attach(ctx->gpu, ctx->device, ctx->queue, ctx->queue_family, err, sizeof err))
        fprintf(stderr, "[Tlender] terreno deformável na CPU (%s)\n", err);
    VkPushConstantRange range = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(DrawPush) };
    VkPipelineLayoutCreateInfo li = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    li.pushConstantRangeCount = 1;
    li.pPushConstantRanges = &range;
    if (vkCreatePipelineLayout(ctx->device, &li, NULL, &g.layout) != VK_SUCCESS) return;
    VkShaderModule v = module(ctx->device, gdraw_vert_spv, sizeof gdraw_vert_spv), f = module(ctx->device, gdraw_frag_spv, sizeof gdraw_frag_spv);
    VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                              { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = v;
    st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = f;
    st[1].pName = "main";
    VkVertexInputBindingDescription bind = { 0, sizeof(GrainVertex), VK_VERTEX_INPUT_RATE_INSTANCE };
    VkVertexInputAttributeDescription at[2] = { { 0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0 },
                                                { 1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(float) * 4 } };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &bind;
    vi.vertexAttributeDescriptionCount = 2;
    vi.pVertexAttributeDescriptions = at;
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = vkctx_samples_for(ctx->render_pass); // the window's MSAA
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineColorBlendAttachmentState blend = { 0 };
    blend.colorWriteMask = 0xF;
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
    ci.layout = g.layout;
    ci.renderPass = ctx->render_pass;
    g.ok = vkCreateGraphicsPipelines(ctx->device, gpu_pipeline_cache(), 1, &ci, NULL, &g.pipe) == VK_SUCCESS;
    vkDestroyShaderModule(ctx->device, v, NULL);
    vkDestroyShaderModule(ctx->device, f, NULL);
    g.filled_frame = UINT64_MAX;
}

void granular_draw_destroy(VkCtx* ctx) {
    granular_gpu_detach(); // the device is idle; the terrains' particles come back to the CPU
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) {
        if (g.map[i]) vkUnmapMemory(ctx->device, g.buf[i].memory);
        gpu_buffer_destroy(ctx, &g.buf[i]);
    }
    if (g.pipe) vkDestroyPipeline(ctx->device, g.pipe, NULL);
    if (g.layout) vkDestroyPipelineLayout(ctx->device, g.layout, NULL);
    memset(&g, 0, sizeof g);
}

// The grains of the frame into the slot's buffer (once per frame, whatever the number of views)
static bool fill(VkCtx* ctx, Scene* s) {
    if (g.filled_frame == ctx->frame_number) return g.count > 0;
    g.filled_frame = ctx->frame_number;
    g.count = 0;
    float *pos = NULL, *col = NULL;
    int n = granular_display_grains(s, &pos, &col, MAX_GRAINS);
    uint32_t slot = ctx->frame % TL_FRAMES_IN_FLIGHT;
    if (n > 0 && (uint32_t)n > g.cap[slot]) {
        uint32_t cap = g.cap[slot] ? g.cap[slot] : 65536;
        while (cap < (uint32_t)n) cap *= 2;
        if (g.map[slot]) vkUnmapMemory(ctx->device, g.buf[slot].memory);
        g.map[slot] = NULL;
        if (g.buf[slot].buffer) {
            vkDeviceWaitIdle(ctx->device); // growing is rare
            gpu_buffer_destroy(ctx, &g.buf[slot]);
        }
        g.cap[slot] = 0;
        if (gpu_buffer_create(ctx, &g.buf[slot], NULL, sizeof(GrainVertex) * cap, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) &&
            vkMapMemory(ctx->device, g.buf[slot].memory, 0, VK_WHOLE_SIZE, 0, &g.map[slot]) == VK_SUCCESS)
            g.cap[slot] = cap;
    }
    if (n > 0 && g.map[slot] && (uint32_t)n <= g.cap[slot]) {
        GrainVertex* dst = g.map[slot];
        for (int i = 0; i < n; i++) {
            memcpy(dst[i].grain, pos + (size_t)i * 4, sizeof dst[i].grain);
            memcpy(dst[i].color, col + (size_t)i * 4, sizeof dst[i].color);
        }
        g.count = (uint32_t)n;
    }
    free(pos);
    free(col);
    return g.count > 0;
}

void granular_draw(VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v) {
    if (!g.ok || !fill(ctx, s)) return;
    uint32_t slot = ctx->frame % TL_FRAMES_IN_FLIGHT;
    DrawPush pc;
    memcpy(pc.viewproj, v->viewproj.m, sizeof pc.viewproj);
    pc.right[0] = v->right.x, pc.right[1] = v->right.y, pc.right[2] = v->right.z, pc.right[3] = 0.0f;
    pc.up[0] = v->up.x, pc.up[1] = v->up.y, pc.up[2] = v->up.z, pc.up[3] = 0.0f;
    pc.light[0] = -0.35f, pc.light[1] = 0.55f, pc.light[2] = 0.75f, pc.light[3] = 0.0f;
    VkDeviceSize zero = 0;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g.pipe);
    vkCmdPushConstants(cmd, g.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
    vkCmdBindVertexBuffers(cmd, 0, 1, &g.buf[slot].buffer, &zero);
    vkCmdDraw(cmd, 6, g.count, 0, 0);
}

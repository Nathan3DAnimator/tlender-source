// Particles and force fields in the 3D viewport: the simulation's buffers drawn as they are (particles_gpu.c, shaders/
// particles_draw.*), and the gizmos of the force fields (Blender's: a circle for Force, an arrow for Wind, a spiral for
// Vortex...) as lines.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "particles_gpu.h"
#include "renderer.h"
#include "scene.h"

static const uint32_t pdraw_vert_spv[] =
#include "particles_draw.vert.inc"
    ;
static const uint32_t pinst_vert_spv[] =
#include "particles_inst.vert.inc"
    ;
static const uint32_t pdraw_frag_spv[] =
#include "particles_draw.frag.inc"
    ;
static const uint32_t pline_vert_spv[] =
#include "line.vert.inc"
    ;
static const uint32_t pline_frag_spv[] =
#include "line.frag.inc"
    ;

typedef struct DrawPush {
    float viewproj[16];
    float right[4], up[4], fwd[4], light[4];
} DrawPush;

typedef struct GizmoVertex {
    float pos[3];
    float col[4];
} GizmoVertex;

typedef struct GizmoPush {
    float mvp[16];
    float color[4];
    float cam_fade[4];
    float params[4];
} GizmoPush;

enum { PMODE_DOT, PMODE_SPHERE, PMODE_CIRCLE, PMODE_CROSS, PMODE_AXIS, PMODE_INST, PMODE_COUNT };

struct PartView {
    PartGpuDevice sim;
    VkPipelineLayout draw_layout;
    VkPipeline pipe[PMODE_COUNT];
    VkPipelineLayout gizmo_layout;
    VkPipeline gizmo_pipeline;
    GpuBuffer gizmo[TL_FRAMES_IN_FLIGHT];
    void* gizmo_map[TL_FRAMES_IN_FLIGHT];
    uint32_t gizmo_used;
    uint32_t slot_cap[TL_FRAMES_IN_FLIGHT];
    bool ok;
};

static VkShaderModule module(VkDevice dev, const uint32_t* code, size_t size) {
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    ci.codeSize = size;
    ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    vkCreateShaderModule(dev, &ci, NULL, &m);
    return m;
}

// A graphics pipeline for the particles (mode as a specialization constant) or the gizmo lines
static VkPipeline make(VkCtx* ctx, VkPipelineLayout layout, const uint32_t* vs, size_t vs_size, const uint32_t* fs, size_t fs_size,
                       VkPrimitiveTopology topo, int mode, uint32_t stride, int attrs, bool depth_write) {
    VkShaderModule v = module(ctx->device, vs, vs_size), f = module(ctx->device, fs, fs_size);
    VkSpecializationMapEntry me = { 0, 0, sizeof(int) };
    VkSpecializationInfo spec = { 1, &me, sizeof(int), &mode };
    VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                              { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = v;
    st[0].pName = "main";
    st[0].pSpecializationInfo = mode >= 0 ? &spec : NULL;
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = f;
    st[1].pName = "main";
    st[1].pSpecializationInfo = mode >= 0 ? &spec : NULL;
    VkVertexInputBindingDescription bind = { 0, stride, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription at[2] = { { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 },
                                                { 1, 0, attrs == 2 && stride == sizeof(GizmoVertex) ? VK_FORMAT_R32G32B32A32_SFLOAT
                                                                                                   : VK_FORMAT_R32G32B32_SFLOAT,
                                                  sizeof(float) * 3 } };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    if (attrs) {
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &bind;
        vi.vertexAttributeDescriptionCount = (uint32_t)attrs;
        vi.pVertexAttributeDescriptions = at;
    }
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = topo;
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
    ds.depthWriteEnable = depth_write ? VK_TRUE : VK_FALSE;
    ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineColorBlendAttachmentState blend = { 0 };
    blend.colorWriteMask = 0xF;
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cb.attachmentCount = 1;
    cb.pAttachments = &blend;
    VkDynamicState dyn[3] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_LINE_WIDTH };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dy.dynamicStateCount = ctx->wide_lines ? 3 : 2;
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
    ci.layout = layout;
    ci.renderPass = ctx->render_pass;
    VkPipeline p = VK_NULL_HANDLE;
    vkCreateGraphicsPipelines(ctx->device, VK_NULL_HANDLE, 1, &ci, NULL, &p);
    vkDestroyShaderModule(ctx->device, v, NULL);
    vkDestroyShaderModule(ctx->device, f, NULL);
    return p;
}

PartView* part_render_create(VkCtx* ctx) {
    PartView* pr = calloc(1, sizeof *pr);
    if (!pr) return NULL;
    if (!part_gpu_init(&pr->sim, ctx->gpu, ctx->device, ctx->queue, ctx->queue_family)) {
        fprintf(stderr, "[Tlender] %s: partículas na CPU\n", pr->sim.error);
        part_gpu_destroy(&pr->sim);
    }
    if (pr->sim.ok) {
        VkPushConstantRange range = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(DrawPush) };
        VkPipelineLayoutCreateInfo li = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        li.setLayoutCount = 1;
        li.pSetLayouts = &pr->sim.dsl;
        li.pushConstantRangeCount = 1;
        li.pPushConstantRanges = &range;
        vkCreatePipelineLayout(ctx->device, &li, NULL, &pr->draw_layout);
        static const VkPrimitiveTopology topo[PMODE_COUNT] = { VK_PRIMITIVE_TOPOLOGY_POINT_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
                                                               VK_PRIMITIVE_TOPOLOGY_LINE_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
                                                               VK_PRIMITIVE_TOPOLOGY_LINE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
        for (int m = 0; m < PMODE_COUNT; m++) {
            bool inst = m == PMODE_INST;
            pr->pipe[m] = make(ctx, pr->draw_layout, inst ? pinst_vert_spv : pdraw_vert_spv, inst ? sizeof pinst_vert_spv : sizeof pdraw_vert_spv,
                               pdraw_frag_spv, sizeof pdraw_frag_spv, topo[m], m, inst ? (uint32_t)sizeof(MeshVertex) : 0, inst ? 2 : 0,
                               m == PMODE_SPHERE || m == PMODE_INST || m == PMODE_DOT);
        }
    }
    VkPushConstantRange range = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(GizmoPush) };
    VkPipelineLayoutCreateInfo li = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    li.pushConstantRangeCount = 1;
    li.pPushConstantRanges = &range;
    vkCreatePipelineLayout(ctx->device, &li, NULL, &pr->gizmo_layout);
    pr->gizmo_pipeline = make(ctx, pr->gizmo_layout, pline_vert_spv, sizeof pline_vert_spv, pline_frag_spv, sizeof pline_frag_spv,
                              VK_PRIMITIVE_TOPOLOGY_LINE_LIST, -1, sizeof(GizmoVertex), 2, false);
    pr->ok = true;
    return pr;
}

void part_render_destroy(PartView* pr, VkCtx* ctx) {
    if (!pr) return;
    if (pr->sim.ok) part_gpu_destroy(&pr->sim);
    for (int m = 0; m < PMODE_COUNT; m++)
        if (pr->pipe[m]) vkDestroyPipeline(ctx->device, pr->pipe[m], NULL);
    if (pr->draw_layout) vkDestroyPipelineLayout(ctx->device, pr->draw_layout, NULL);
    if (pr->gizmo_pipeline) vkDestroyPipeline(ctx->device, pr->gizmo_pipeline, NULL);
    if (pr->gizmo_layout) vkDestroyPipelineLayout(ctx->device, pr->gizmo_layout, NULL);
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) {
        if (pr->gizmo_map[i]) vkUnmapMemory(ctx->device, pr->gizmo[i].memory);
        gpu_buffer_destroy(ctx, &pr->gizmo[i]);
    }
    free(pr);
}

static bool g_sync_busy;
static bool gpu_sync_hook(void* user, Scene* s, int system, float frame) {
    PartView* pr = user;
    if (!pr || !pr->sim.ok || g_sync_busy) return false;
    g_sync_busy = true;
    bool ok = part_gpu_sync(&pr->sim, s, system, frame, NULL);
    g_sync_busy = false;
    return ok;
}

void part_render_prepare(PartView* pr, VkCtx* ctx, VkCommandBuffer cmd, Scene* s) {
    if (!pr) return;
    if (pr->sim.ok) {
        part_gpu_collect(&pr->sim, TL_FRAMES_IN_FLIGHT + 1);
        ParticlesRuntime* r = s->particles.count ? particles_runtime_get(s) : s->particles_rt;
        if (r) {
            r->gpu_sync = gpu_sync_hook;
            r->gpu_user = pr;
        }
        part_gpu_frame(&pr->sim, cmd, s, ctx->frame);
    }
    pr->gizmo_used = 0;
}

PartGpuDevice* part_render_sim(PartView* pr) { return pr && pr->sim.ok ? &pr->sim : NULL; }

// --- Particles -------------------------------------------------------------------------------------------------------
static void draw_systems(PartView* pr, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v) {
    if (!pr->sim.ok) return;
    vec3 light = v3_norm(v3_add(v3_add(v3_scale(v->right, -0.35f), v3_scale(v->up, 0.55f)), v3_scale(v->forward, -0.75f)));
    float px = ctx->large_points ? 3.0f * (v->fb_scale_x > 0.0f ? v->fb_scale_x : 1.0f) : 1.0f;
    DrawPush pc;
    memcpy(pc.viewproj, v->viewproj.m, sizeof pc.viewproj);
    pc.right[0] = v->right.x, pc.right[1] = v->right.y, pc.right[2] = v->right.z, pc.right[3] = px;
    pc.up[0] = v->up.x, pc.up[1] = v->up.y, pc.up[2] = v->up.z, pc.up[3] = 0.0f;
    pc.fwd[0] = v->forward.x, pc.fwd[1] = v->forward.y, pc.fwd[2] = v->forward.z, pc.fwd[3] = 0.0f;
    pc.light[0] = light.x, pc.light[1] = light.y, pc.light[2] = light.z, pc.light[3] = 0.0f;
    uint32_t slot = ctx->frame % PART_GPU_SLOTS;
    for (int i = 0; i < s->particles.count; i++) {
        const ParticleSystem* sys = &s->particles.systems[i];
        const ParticleSettings* ps = &s->particles.settings[sys->settings];
        if (!sys->show_viewport || sys->object < 0 || sys->object >= s->object_count || !s->objects[sys->object].visible) continue;
        const ParticleRuntime* rt = particles_runtime_peek(s, i);
        PartGpuSys* g = rt ? part_gpu_find(&pr->sim, rt->uid) : NULL;
        if (!g || !part_gpu_ready(g)) continue;
        int mode = -1;
        bool instances = ps->render_type == PART_RENDER_OBJECT || ps->render_type == PART_RENDER_COLLECTION;
        switch (ps->display_method) {
        case PART_DISPLAY_DOT: mode = PMODE_DOT; break;
        case PART_DISPLAY_CIRCLE: mode = PMODE_CIRCLE; break;
        case PART_DISPLAY_CROSS: mode = PMODE_CROSS; break;
        case PART_DISPLAY_AXIS: mode = PMODE_AXIS; break;
        case PART_DISPLAY_SPHERE: mode = PMODE_SPHERE; break;
        case PART_DISPLAY_OBJECT: mode = PMODE_INST; break; // the render's object / collection, whatever it renders as
        case PART_DISPLAY_RENDER: mode = instances ? PMODE_INST : ps->render_type == PART_RENDER_HALO ? PMODE_SPHERE : PMODE_DOT; break;
        default: break;
        }
        if (mode < 0) continue;
        int pct = ps->display_percentage > 0 ? (ps->display_percentage < 100 ? ps->display_percentage : 100) : 1;
        int n = part_gpu_count(g);
        int objs[TL_PART_MAX_PICK];
        int no = 0;
        const Mesh* meshes[TL_PART_MAX_PICK];
        if (mode == PMODE_INST) {
            // the objects as the render instances them (Object, or the Collection's), each with its mesh's buffers
            ParticleSettings rs = particles_display_settings(ps);
            no = particles_instance_objects(s, &rs, objs, NULL, TL_PART_MAX_PICK);
            int usable = 0;
            for (int k = 0; k < no; k++) {
                meshes[k] = object_eval_mesh(s, &s->objects[objs[k]]);
                if (objs[k] == sys->object || !meshes[k] || !meshes[k]->vbo.buffer || !meshes[k]->ibo.buffer || !meshes[k]->rindex_count)
                    meshes[k] = NULL;
                else
                    usable++;
            }
            if (!usable) mode = PMODE_SPHERE;
        }
        if (!pr->pipe[mode]) continue;
        VkDescriptorSet set = part_gpu_set(g, slot);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pr->pipe[mode]);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pr->draw_layout, 0, 1, &set, 0, NULL);
        if (ctx->wide_lines) vkCmdSetLineWidth(cmd, 1.0f);
        if (mode != PMODE_INST) {
            uint32_t shown = (uint32_t)((int64_t)n * pct / 100);
            if (shown == 0) continue;
            vkCmdPushConstants(cmd, pr->draw_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
            static const uint32_t per[PMODE_COUNT] = { 1, 6, 24, 6, 6, 0 };
            vkCmdDraw(cmd, shown * per[mode], 1, 0, 0);
            continue;
        }
        // Instances: one draw per object (every particle for one object or a whole collection; the object's group of
        // the pick list when each particle picks one), the shown share lowered to the triangle budget (the LOD)
        ParticleSettings ds = particles_display_settings(ps);
        bool whole = ds.render_type == PART_RENDER_COLLECTION && ds.use_whole_collection;
        uint32_t start[TL_PART_MAX_PICK + 1];
        int groups = whole ? 0 : part_gpu_pick_groups(g, start);
        if (groups != no) groups = 0;
        double tris = 0.0;
        for (int k = 0; k < no; k++) {
            if (!meshes[k]) continue;
            double members = groups ? (double)(start[k + 1] - start[k]) : (whole || no == 1 ? (double)n : (double)n / no);
            tris += members * pct / 100.0 * (double)meshes[k]->tri_count;
        }
        double budget = (double)(ps->display_tri_budget > 0.0f ? ps->display_tri_budget : 20.0f) * 1e6;
        double fit = tris > budget ? budget / tris : 1.0;
        VkDeviceSize zero = 0;
        for (int k = 0; k < no; k++) {
            if (!meshes[k]) continue;
            if (no > 1 && !whole && !groups) continue; // the pick list isn't there yet (next frame)
            uint32_t members = groups ? start[k + 1] - start[k] : (uint32_t)n;
            uint32_t shown = (uint32_t)((double)members * pct / 100.0 * fit);
            if (shown == 0) continue;
            pc.up[3] = (float)members / (float)shown;  // stride over the group
            pc.fwd[3] = groups ? (float)start[k] : -1.0f;
            pc.light[3] = (float)k;                    // its part in the display buffer
            vkCmdPushConstants(cmd, pr->draw_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
            vkCmdBindVertexBuffers(cmd, 0, 1, &meshes[k]->vbo.buffer, &zero);
            vkCmdBindIndexBuffer(cmd, meshes[k]->ibo.buffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(cmd, meshes[k]->rindex_count, shown, 0, 0, 0);
        }
        pc.up[3] = pc.fwd[3] = pc.light[3] = 0.0f;
    }
}

// --- Force field gizmos ----------------------------------------------------------------------------------------------
static GizmoVertex* gizmo_alloc(PartView* pr, VkCtx* ctx, uint32_t n, uint32_t* first) {
    uint32_t slot = ctx->frame % TL_FRAMES_IN_FLIGHT;
    if (pr->gizmo_used + n > pr->slot_cap[slot]) {
        if (pr->gizmo_used > 0) return NULL; // a second view this frame with more fields: skip (rare)
        uint32_t cap = pr->slot_cap[slot] ? pr->slot_cap[slot] : 8192;
        while (cap < n) cap *= 2;
        if (pr->gizmo[slot].buffer) {
            vkDeviceWaitIdle(ctx->device); // growing is rare (more force fields than ever before)
            vkUnmapMemory(ctx->device, pr->gizmo[slot].memory);
            gpu_buffer_destroy(ctx, &pr->gizmo[slot]);
        }
        pr->gizmo_map[slot] = NULL;
        pr->slot_cap[slot] = 0;
        if (!gpu_buffer_create(ctx, &pr->gizmo[slot], NULL, sizeof(GizmoVertex) * cap, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) return NULL;
        vkMapMemory(ctx->device, pr->gizmo[slot].memory, 0, VK_WHOLE_SIZE, 0, &pr->gizmo_map[slot]);
        pr->slot_cap[slot] = cap;
    }
    *first = pr->gizmo_used;
    pr->gizmo_used += n;
    return (GizmoVertex*)pr->gizmo_map[slot] + *first;
}

static void gv(GizmoVertex* v, vec3 p, const float c[4]) {
    v->pos[0] = p.x;
    v->pos[1] = p.y;
    v->pos[2] = p.z;
    memcpy(v->col, c, sizeof v->col);
}

static void draw_fields(PartView* pr, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v) {
    int nfield = 0;
    for (int i = 0; i < s->object_count; i++) nfield += s->objects[i].field.type != FIELD_NONE && s->objects[i].visible;
    if (!nfield || !pr->gizmo_pipeline) return;
    // per field: up to 3 circles of 32 segments + 8 lines
    GizmoVertex* buf = NULL;
    uint32_t first = 0, n = 0, cap = (uint32_t)nfield * (3 * 64 + 64 + 128);
    buf = gizmo_alloc(pr, ctx, cap, &first);
    if (!buf) return;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->field.type == FIELD_NONE || !o->visible) continue;
        mat4 m = object_matrix(o);
        vec3 c = v3(m.m[12], m.m[13], m.m[14]);
        vec3 ax = v3_norm(v3(m.m[0], m.m[1], m.m[2])), ay = v3_norm(v3(m.m[4], m.m[5], m.m[6])), az = v3_norm(v3(m.m[8], m.m[9], m.m[10]));
        float sz = o->empty_size > 0.0f ? o->empty_size : 1.0f;
        const float* col = o->selected ? (const float[4]){ 1.0f, 0.6f, 0.15f, 1.0f } : (const float[4]){ 0.0f, 0.0f, 0.0f, 0.8f };
        int type = o->field.type;
        // Blender's field shapes: rings in the object's XY plane (Force, Charge...), facing the view for points
        bool planar = o->field.shape != FIELD_SHAPE_POINT || type == FIELD_WIND || type == FIELD_VORTEX;
        vec3 u = planar ? ax : v->right, w = planar ? ay : v->up;
        int rings = type == FIELD_FORCE || type == FIELD_CHARGE || type == FIELD_HARMONIC || type == FIELD_LENNARDJ ? 3 : 1;
        for (int r = 0; r < rings && n + 64 <= cap; r++) {
            float rad = sz * (type == FIELD_WIND ? 1.0f : 0.25f + 0.25f * (float)r);
            for (int k = 0; k < 32; k++) {
                float a0 = (float)k / 32.0f * 6.2831853f, a1 = (float)(k + 1) / 32.0f * 6.2831853f;
                gv(&buf[n++], v3_add(c, v3_add(v3_scale(u, cosf(a0) * rad), v3_scale(w, sinf(a0) * rad))), col);
                gv(&buf[n++], v3_add(c, v3_add(v3_scale(u, cosf(a1) * rad), v3_scale(w, sinf(a1) * rad))), col);
            }
        }
        if (type == FIELD_WIND || type == FIELD_VORTEX || type == FIELD_MAGNET) { // the Z axis (the direction)
            vec3 tip = v3_add(c, v3_scale(az, sz * (type == FIELD_WIND ? 1.5f : 1.0f)));
            gv(&buf[n++], c, col);
            gv(&buf[n++], tip, col);
            for (int k = 0; k < 4; k++) { // arrow head
                vec3 side = k == 0 ? ax : k == 1 ? v3_scale(ax, -1.0f) : k == 2 ? ay : v3_scale(ay, -1.0f);
                gv(&buf[n++], tip, col);
                gv(&buf[n++], v3_add(tip, v3_add(v3_scale(az, -0.2f * sz), v3_scale(side, 0.1f * sz))), col);
            }
        }
        if (type == FIELD_VORTEX && n + 128 <= cap) { // a spiral
            for (int k = 0; k < 48; k++) {
                float a0 = (float)k / 48.0f * 12.566f, a1 = (float)(k + 1) / 48.0f * 12.566f;
                float r0 = sz * (0.1f + 0.9f * (float)k / 48.0f), r1 = sz * (0.1f + 0.9f * (float)(k + 1) / 48.0f);
                gv(&buf[n++], v3_add(c, v3_add(v3_scale(ax, cosf(a0) * r0), v3_scale(ay, sinf(a0) * r0))), col);
                gv(&buf[n++], v3_add(c, v3_add(v3_scale(ax, cosf(a1) * r1), v3_scale(ay, sinf(a1) * r1))), col);
            }
        }
        if (type == FIELD_TURBULENCE || type == FIELD_DRAG) { // a cross through the center
            for (int k = 0; k < 3 && n + 2 <= cap; k++) {
                vec3 a = k == 0 ? ax : k == 1 ? ay : az;
                gv(&buf[n++], v3_sub(c, v3_scale(a, sz * 0.5f)), col);
                gv(&buf[n++], v3_add(c, v3_scale(a, sz * 0.5f)), col);
            }
        }
    }
    pr->gizmo_used = first + n;
    GizmoPush pc;
    memset(&pc, 0, sizeof pc);
    memcpy(pc.mvp, v->viewproj.m, sizeof pc.mvp);
    pc.color[0] = pc.color[1] = pc.color[2] = pc.color[3] = 1.0f;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pr->gizmo_pipeline);
    vkCmdPushConstants(cmd, pr->gizmo_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
    if (ctx->wide_lines) vkCmdSetLineWidth(cmd, 1.0f);
    VkDeviceSize off = 0;
    uint32_t slot = ctx->frame % TL_FRAMES_IN_FLIGHT;
    vkCmdBindVertexBuffers(cmd, 0, 1, &pr->gizmo[slot].buffer, &off);
    vkCmdDraw(cmd, n, 1, first, 0);
}

void part_render_draw(PartView* pr, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, bool systems, bool fields) {
    if (!pr) return;
    if (systems) draw_systems(pr, ctx, cmd, s, v);
    if (fields) draw_fields(pr, ctx, cmd, s, v);
}

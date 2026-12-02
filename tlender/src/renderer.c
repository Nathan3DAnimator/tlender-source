#include "renderer_internal.h"
#include "gpencil_gpu.h"
#include "gpu_pipeline_cache.h"
#include "world_preview.h"
#include "render_fog.h"
#include "scene_embed.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bone_shape.h"
#include "curve_edit.h"
#include "granular_draw.h"
#include "mesh_attr.h"
#include "mesh_hide.h"
#include "modifier_eval.h"
#include "meshpick.h"
#include "platform.h"
#include "prefs.h"
#include "tasks.h"
#include "sculpt.h"
#include "shapekey.h"
#include "wpaint.h"
#include "texgpu.h"
#include "grass_gpu.h"
#include "crowd.h"
#include "crowd_gpu.h"
#include "rain_gpu.h"
#include "liquid.h"
#include "liquid_gpu.h"
#include "sim_sdf.h"
#include "theme.h"
#include "renderer_liquid.h"
#include "renderer_refimage.h"
#include "renderer_splat.h"
#include "rigphys.h"

static const uint32_t mesh_vert_spv[] =
#include "mesh.vert.inc"
    ;
static const uint32_t mesh_frag_spv[] =
#include "mesh.frag.inc"
    ;
static const uint32_t line_vert_spv[] =
#include "line.vert.inc"
    ;
static const uint32_t proxy_vert_spv[] =
#include "proxy.vert.inc"
    ;
static const uint32_t proxy_frag_spv[] =
#include "proxy.frag.inc"
    ;
static const uint32_t wpaint_vert_spv[] =
#include "wpaint.vert.inc"
    ;
static const uint32_t wpaint_frag_spv[] =
#include "wpaint.frag.inc"
    ;
static const uint32_t line_frag_spv[] =
#include "line.frag.inc"
    ;
static const uint32_t edit_vert_spv[] =
#include "edit.vert.inc"
    ;
static const uint32_t edit_frag_spv[] =
#include "edit.frag.inc"
    ;
static const uint32_t tex_vert_spv[] =
#include "tex.vert.inc"
    ;
static const uint32_t tex_frag_spv[] =
#include "tex.frag.inc"
    ;
static const uint32_t tex_udim_frag_spv[] =
#include "tex_udim.frag.inc"
    ;
static const uint32_t sculpt_vert_spv[] =
#include "sculpt.vert.inc"
    ;
static const uint32_t sculpt_frag_spv[] =
#include "sculpt.frag.inc"
    ;
static const uint32_t sculpt_shade_frag_spv[] =
#include "sculpt_shade.frag.inc"
    ;

// Blender-like overlay colors
// The selection colors come from the theme (theme.h, Preferences > Theme > 3D Viewport); Blender Dark: the old values
#define COLOR_SELECTED g_theme_vp.obj_selected
#define COLOR_ACTIVE g_theme_vp.obj_active
static const float COLOR_GIZMO[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
static const float COLOR_WHITE[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
#define EDIT_SELECTED g_theme_vp.edit_selected
#define EDIT_UNSELECTED g_theme_vp.edit_wire
#define EDIT_FACE_TINT g_theme_vp.edit_face
static const float EDIT_SEAM[4] = { 0.86f, 0.15f, 0.07f, 1.0f };
static const float EDIT_SEAM_SELECTED[4] = { 1.0f, 0.45f, 0.30f, 1.0f };

VkShaderModule rnd_make_module(VkDevice device, const uint32_t* code, size_t size) {
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    ci.codeSize = size;
    ci.pCode = code;
    VkShaderModule m = VK_NULL_HANDLE;
    vk_check(vkCreateShaderModule(device, &ci, NULL, &m), "vkCreateShaderModule");
    return m;
}

// --- The viewport's pipeline cache on disk ---------------------------------------------------------------------------

static VkPipelineCache g_rnd_cache;
static char g_rnd_cache_path[1100];
static bool g_rnd_cache_loaded; // the file had this GPU and driver's pipelines

VkPipelineCache rnd_pipeline_cache(void) { return g_rnd_cache; }
static size_t rnd_cache_size(VkDevice device) {
    size_t n = 0;
    if (!g_rnd_cache || vkGetPipelineCacheData(device, g_rnd_cache, &n, NULL) != VK_SUCCESS) return 0;
    return n;
}
static size_t g_rnd_cache_saved; // its size when it was read or last written

// The cache from viewport_pipelines.bin when it was written by this GPU and driver (the header says so), else empty.
static void rnd_cache_open(VkCtx* ctx) {
    char dir[1024];
    g_rnd_cache_path[0] = 0;
    if (prefs_dir(dir, sizeof dir)) snprintf(g_rnd_cache_path, sizeof g_rnd_cache_path, "%s/viewport_pipelines.bin", dir);
    VkPipelineCacheCreateInfo ci = { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
    void* data = NULL;
    FILE* f = g_rnd_cache_path[0] ? tl_fopen(g_rnd_cache_path, "rb") : NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        VkPhysicalDeviceProperties pr;
        vkGetPhysicalDeviceProperties(ctx->gpu, &pr);
        if (n > (long)(16 + VK_UUID_SIZE) && (data = malloc((size_t)n)) && fread(data, 1, (size_t)n, f) == (size_t)n) {
            uint32_t h[4];
            memcpy(h, data, sizeof h);
            if (h[1] == VK_PIPELINE_CACHE_HEADER_VERSION_ONE && h[2] == pr.vendorID && h[3] == pr.deviceID &&
                memcmp((uint8_t*)data + 16, pr.pipelineCacheUUID, VK_UUID_SIZE) == 0) {
                ci.initialDataSize = (size_t)n;
                ci.pInitialData = data;
                g_rnd_cache_loaded = true;
            }
        }
        fclose(f);
    }
    if (vkCreatePipelineCache(ctx->device, &ci, NULL, &g_rnd_cache) != VK_SUCCESS) g_rnd_cache = VK_NULL_HANDLE;
    free(data);
    g_rnd_cache_saved = rnd_cache_size(ctx->device);
}

// Written atomically (a file cut short by a crash would only be rejected, but the next start would compile again).
static void rnd_cache_save(VkCtx* ctx) {
    size_t n = 0;
    if (!g_rnd_cache || !g_rnd_cache_path[0]) return;
    if (vkGetPipelineCacheData(ctx->device, g_rnd_cache, &n, NULL) != VK_SUCCESS || !n) return;
    void* data = malloc(n);
    if (data && vkGetPipelineCacheData(ctx->device, g_rnd_cache, &n, data) == VK_SUCCESS) {
        char tmp[sizeof g_rnd_cache_path + 8];
        snprintf(tmp, sizeof tmp, "%s.tmp", g_rnd_cache_path);
        FILE* f = tl_fopen(tmp, "wb");
        if (f) {
            bool ok = fwrite(data, 1, n, f) == n;
            ok = fclose(f) == 0 && ok;
            if (ok) tl_replace_file(tmp, g_rnd_cache_path);
            if (ok) g_rnd_cache_saved = n;
        }
    }
    free(data);
}

VkPipeline rnd_make_pipeline(VkCtx* ctx, VkPipelineLayout layout, const PipelineDesc* d) {
    startup_pump(); // Mobile: ~40 of these at start-up, each up to a second cold
    VkShaderModule vs = rnd_make_module(ctx->device, d->vs, d->vs_size);
    VkShaderModule fs = rnd_make_module(ctx->device, d->fs, d->fs_size);
    VkPipelineShaderStageCreateInfo stages[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                                  { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";
    stages[1].pSpecializationInfo = d->fs_spec;

    VkVertexInputBindingDescription bindings[2] = {
        { 0, d->stride, d->instanced ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX },
        { 1, d->stride2 == 0xffffffffu ? 0 : d->stride2, VK_VERTEX_INPUT_RATE_VERTEX }
    };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    if (!d->no_vertex_input) {
        vi.vertexBindingDescriptionCount = d->stride2 ? 2 : 1;
        vi.pVertexBindingDescriptions = bindings;
        vi.vertexAttributeDescriptionCount = d->attr_count ? d->attr_count : 2;
        vi.pVertexAttributeDescriptions = d->attrs;
    }

    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = d->topology;

    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = 1;
    vp.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = d->cull_back ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE; // Blender shows back faces in solid mode
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    if (d->depth_bias) { // the shadow map: no acne on lit surfaces
        rs.depthBiasEnable = VK_TRUE;
        rs.depthBiasConstantFactor = 1.5f;
        rs.depthBiasSlopeFactor = 2.0f;
    }

    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = vkctx_samples_for(d->render_pass ? d->render_pass : ctx->render_pass); // the window's MSAA

    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    ds.depthTestEnable = d->no_depth_test ? VK_FALSE : VK_TRUE;
    ds.depthWriteEnable = d->depth_write ? VK_TRUE : VK_FALSE;
    ds.depthCompareOp = d->depth_compare == DEPTH_GREATER  ? VK_COMPARE_OP_GREATER
                        : d->depth_compare == DEPTH_ALWAYS ? VK_COMPARE_OP_ALWAYS
                                                           : VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineColorBlendAttachmentState blend = { 0 };
    blend.colorWriteMask = d->no_color_write ? 0
                                             : VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                                   VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    int mode = d->blend_mode ? d->blend_mode : d->blend ? BLEND_ALPHA : BLEND_NONE;
    if (mode == BLEND_ALPHA) {
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.colorBlendOp = VK_BLEND_OP_ADD;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.alphaBlendOp = VK_BLEND_OP_ADD;
    } else if (mode == BLEND_MUL2) {
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
        blend.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
        blend.colorBlendOp = VK_BLEND_OP_ADD;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    if (d->xray || d->dynamic_blend) {
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = VK_BLEND_FACTOR_CONSTANT_ALPHA;
        blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
        blend.colorBlendOp = VK_BLEND_OP_ADD;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.alphaBlendOp = VK_BLEND_OP_ADD;
        cb.blendConstants[3] = 0.5f; // Blender's default X-ray alpha
    }
    VkPipelineColorBlendAttachmentState blends[4] = { blend, blend, blend, blend };
    cb.attachmentCount = d->no_color ? 0 : d->color_count ? d->color_count : 1;
    cb.pAttachments = blends;

    VkDynamicState dyn[4] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    uint32_t ndyn = 2;
    if (d->dynamic_line_width) dyn[ndyn++] = VK_DYNAMIC_STATE_LINE_WIDTH;
    if (d->dynamic_blend) dyn[ndyn++] = VK_DYNAMIC_STATE_BLEND_CONSTANTS;
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dy.dynamicStateCount = ndyn;
    dy.pDynamicStates = dyn;

    VkGraphicsPipelineCreateInfo ci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    ci.stageCount = 2;
    ci.pStages = stages;
    ci.pVertexInputState = &vi;
    ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vp;
    ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms;
    ci.pDepthStencilState = &ds;
    ci.pColorBlendState = &cb;
    ci.pDynamicState = &dy;
    ci.layout = layout;
    ci.renderPass = d->render_pass ? d->render_pass : ctx->render_pass;
    ci.subpass = 0;

    VkPipeline pipeline = VK_NULL_HANDLE;
    if (d->may_fail) {
        if (vkCreateGraphicsPipelines(ctx->device, d->cache ? d->cache : g_rnd_cache, 1, &ci, NULL, &pipeline) != VK_SUCCESS) pipeline = VK_NULL_HANDLE;
    } else {
        vk_check(vkCreateGraphicsPipelines(ctx->device, d->cache ? d->cache : g_rnd_cache, 1, &ci, NULL, &pipeline), "vkCreateGraphicsPipelines");
    }
    vkDestroyShaderModule(ctx->device, vs, NULL);
    vkDestroyShaderModule(ctx->device, fs, NULL);
    return pipeline;
}

static void push_line(LineVertex* out, uint32_t* n, vec3 a, vec3 b, const float col[4]) {
    LineVertex va = { { a.x, a.y, a.z }, { col[0], col[1], col[2], col[3] } };
    LineVertex vb = { { b.x, b.y, b.z }, { col[0], col[1], col[2], col[3] } };
    out[(*n)++] = va;
    out[(*n)++] = vb;
}
static void build_static_geometry(Renderer* r, VkCtx* ctx) {
    // Floor grid on the XY plane, with the red X axis, green Y axis and blue Z axis like Blender: the floor lines, the
    // two center lines (drawn where an axis is off), then the X, Y and Z axes (grid_lines and up, 2 vertices each).
    const int extent = 200;
    uint32_t cap = (uint32_t)(extent * 2 + 1) * 4 + 16, n = 0;
    LineVertex* g = malloc(sizeof *g * cap);
    const float grid_col[4] = { 0.55f, 0.55f, 0.55f, 0.32f };
    const float x_col[4] = { 0.86f, 0.24f, 0.31f, 0.95f };
    const float y_col[4] = { 0.55f, 0.80f, 0.10f, 0.95f };
    const float z_col[4] = { 0.16f, 0.48f, 0.90f, 0.95f };
    float e = (float)extent;
    for (int i = -extent; i <= extent; i++) {
        if (i == 0) continue;
        float f = (float)i;
        push_line(g, &n, v3(f, -e, 0), v3(f, e, 0), grid_col);
        push_line(g, &n, v3(-e, f, 0), v3(e, f, 0), grid_col);
    }
    r->grid_lines = n;
    push_line(g, &n, v3(-e, 0, 0), v3(e, 0, 0), grid_col);
    push_line(g, &n, v3(0, -e, 0), v3(0, e, 0), grid_col);
    push_line(g, &n, v3(-e, 0, 0), v3(e, 0, 0), x_col);
    push_line(g, &n, v3(0, -e, 0), v3(0, e, 0), y_col);
    push_line(g, &n, v3(0, 0, -e), v3(0, 0, e), z_col);
    gpu_buffer_create(ctx, &r->grid, g, sizeof *g * n, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    r->grid_count = n;
    free(g);

    // Camera and light gizmos: the same segments view3d_pick tests against.
    vec3 pts[2 * 96];
    LineVertex gz[2 * 96];
    for (int k = 0; k < 2; k++) {
        int segs = view3d_gizmo_segments(k == 0 ? OBJ_CAMERA : OBJ_LIGHT, pts, 96);
        n = 0;
        for (int i = 0; i < segs; i++) push_line(gz, &n, pts[i * 2], pts[i * 2 + 1], COLOR_WHITE);
        gpu_buffer_create(ctx, k == 0 ? &r->camera_gizmo : &r->light_gizmo, gz, sizeof gz[0] * n,
                          VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        if (k == 0) r->camera_count = n;
        else r->light_count = n;
    }

    // Light shapes, in local space and scaled per light when drawn: a unit line down -Z, the unit square
    // and the disk of diameter 1 (area lights), and a cone of height 1 and base diameter 1 (spots).
    enum { SEG = 24 };
    LineVertex sh[2 + 8 + SEG * 2 * 2 + 8];
    n = 0;
    r->light_shape_first[0] = n;
    push_line(sh, &n, v3(0, 0, 0), v3(0, 0, -1), COLOR_WHITE);
    r->light_shape_first[1] = n;
    vec3 sq[4] = { v3(-0.5f, -0.5f, 0), v3(0.5f, -0.5f, 0), v3(0.5f, 0.5f, 0), v3(-0.5f, 0.5f, 0) };
    for (int i = 0; i < 4; i++) push_line(sh, &n, sq[i], sq[(i + 1) % 4], COLOR_WHITE);
    for (int ring = 0; ring < 2; ring++) { // disk at z = 0, then the cone's base at z = -1
        r->light_shape_first[2 + ring] = n;
        for (int i = 0; i < SEG; i++) {
            float a0 = 2.0f * TL_PI * (float)i / SEG, a1 = 2.0f * TL_PI * (float)(i + 1) / SEG;
            push_line(sh, &n, v3(0.5f * cosf(a0), 0.5f * sinf(a0), -(float)ring),
                      v3(0.5f * cosf(a1), 0.5f * sinf(a1), -(float)ring), COLOR_WHITE);
        }
    }
    vec3 rim[4] = { v3(0.5f, 0, -1), v3(-0.5f, 0, -1), v3(0, 0.5f, -1), v3(0, -0.5f, -1) };
    for (int i = 0; i < 4; i++) push_line(sh, &n, v3(0, 0, 0), rim[i], COLOR_WHITE);
    for (int i = 0; i < 4; i++) r->light_shape_count[i] = (i < 3 ? r->light_shape_first[i + 1] : n) - r->light_shape_first[i];
    gpu_buffer_create(ctx, &r->light_shapes, sh, sizeof sh[0] * n, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);

    // Blender's octahedral bone, length 1 along +Y: head at the origin, a square of half width 0.1 at y = 0.1.
    vec3 oct[6] = { v3(0, 0, 0), v3(0.1f, 0.1f, 0.1f), v3(0.1f, 0.1f, -0.1f), v3(-0.1f, 0.1f, -0.1f),
                    v3(-0.1f, 0.1f, 0.1f), v3(0, 1, 0) };
    static const int oct_faces[8][3] = { { 0, 2, 1 }, { 0, 3, 2 }, { 0, 4, 3 }, { 0, 1, 4 },
                                         { 5, 1, 2 }, { 5, 2, 3 }, { 5, 3, 4 }, { 5, 4, 1 } };
    MeshVertex ov[24];
    for (int f = 0; f < 8; f++) {
        vec3 a = oct[oct_faces[f][0]], b = oct[oct_faces[f][1]], c = oct[oct_faces[f][2]];
        vec3 nrm = v3_norm(v3_cross(v3_sub(b, a), v3_sub(c, a)));
        for (int k = 0; k < 3; k++) {
            vec3 p = oct[oct_faces[f][k]];
            ov[f * 3 + k] = (MeshVertex){ { p.x, p.y, p.z }, { nrm.x, nrm.y, nrm.z } };
        }
    }
    gpu_buffer_create(ctx, &r->bone_solid, ov, sizeof ov, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    r->bone_solid_count = 24;
    LineVertex ow[24];
    n = 0;
    for (int i = 0; i < 4; i++) {
        push_line(ow, &n, oct[0], oct[1 + i], COLOR_WHITE);
        push_line(ow, &n, oct[5], oct[1 + i], COLOR_WHITE);
        push_line(ow, &n, oct[1 + i], oct[1 + (i + 1) % 4], COLOR_WHITE);
    }
    gpu_buffer_create(ctx, &r->bone_wire, ow, sizeof ow[0] * n, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    r->bone_wire_count = n;

    // Joint sphere (radius 1, scaled per bone) and the unit segment.
    enum { JSEG = 12, JRING = 8 };
    MeshVertex* js = malloc(sizeof *js * JSEG * JRING * 6);
    n = 0;
    for (int i = 0; i < JRING; i++)
        for (int j = 0; j < JSEG; j++) {
            float t0 = TL_PI * (float)i / JRING, t1 = TL_PI * (float)(i + 1) / JRING;
            float p0 = 2.0f * TL_PI * (float)j / JSEG, p1 = 2.0f * TL_PI * (float)(j + 1) / JSEG;
            vec3 q[4] = { v3(sinf(t0) * cosf(p0), sinf(t0) * sinf(p0), cosf(t0)), v3(sinf(t1) * cosf(p0), sinf(t1) * sinf(p0), cosf(t1)),
                          v3(sinf(t1) * cosf(p1), sinf(t1) * sinf(p1), cosf(t1)), v3(sinf(t0) * cosf(p1), sinf(t0) * sinf(p1), cosf(t0)) };
            static const int tri_idx[6] = { 0, 1, 2, 0, 2, 3 };
            for (int k = 0; k < 6; k++) {
                vec3 p = q[tri_idx[k]];
                js[n++] = (MeshVertex){ { p.x, p.y, p.z }, { p.x, p.y, p.z } };
            }
        }
    gpu_buffer_create(ctx, &r->joint_solid, js, sizeof *js * n, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    r->joint_solid_count = n;
    free(js);
    LineVertex ax[6];
    n = 0;
    push_line(ax, &n, v3(-1, 0, 0), v3(1, 0, 0), COLOR_WHITE); // Plain Axes
    push_line(ax, &n, v3(0, -1, 0), v3(0, 1, 0), COLOR_WHITE);
    push_line(ax, &n, v3(0, 0, -1), v3(0, 0, 1), COLOR_WHITE);
    gpu_buffer_create(ctx, &r->empty_axes, ax, sizeof ax, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    r->empty_axes_count = n;
    LineVertex ul[2];
    n = 0;
    push_line(ul, &n, v3(0, 0, 0), v3(0, 1, 0), COLOR_WHITE);
    gpu_buffer_create(ctx, &r->unit_line, ul, sizeof ul, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    // A quad over the whole viewport in clip space, at the near plane (Fade Geometry).
    LineVertex quad[6];
    n = 0;
    push_line(quad, &n, v3(-1, -1, 0), v3(1, -1, 0), COLOR_WHITE);
    push_line(quad, &n, v3(1, 1, 0), v3(-1, -1, 0), COLOR_WHITE);
    push_line(quad, &n, v3(1, 1, 0), v3(-1, 1, 0), COLOR_WHITE);
    gpu_buffer_create(ctx, &r->screen_quad, quad, sizeof quad, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);

    // B-Bone display box: x, z -1..1, y 0..1 (each segment's matrix and the B-Bone size scale it).
    vec3 bx[8];
    for (int k = 0; k < 8; k++) bx[k] = v3((k & 1) ? 1.0f : -1.0f, (k & 2) ? 1.0f : 0.0f, (k & 4) ? 1.0f : -1.0f);
    MeshVertex bv[36];
    n = 0;
    for (int axis = 0; axis < 3; axis++)
        for (int side = 0; side < 2; side++) {
            int u = (axis + 1) % 3, w = (axis + 2) % 3, q[4];
            static const int uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
            for (int c = 0; c < 4; c++) q[c] = (side << axis) | (uv[c][0] << u) | (uv[c][1] << w);
            vec3 nrm = v3(0, 0, 0);
            v3_set(&nrm, axis, side ? 1.0f : -1.0f);
            if (v3_dot(v3_cross(v3_sub(bx[q[1]], bx[q[0]]), v3_sub(bx[q[2]], bx[q[0]])), nrm) < 0.0f) {
                int t = q[1];
                q[1] = q[3];
                q[3] = t;
            }
            static const int tri[6] = { 0, 1, 2, 0, 2, 3 };
            for (int k = 0; k < 6; k++) bv[n++] = (MeshVertex){ { bx[q[tri[k]]].x, bx[q[tri[k]]].y, bx[q[tri[k]]].z }, { nrm.x, nrm.y, nrm.z } };
        }
    gpu_buffer_create(ctx, &r->bbone_box_solid, bv, sizeof bv, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    LineVertex bw[24];
    n = 0;
    for (int k = 0; k < 8; k++)
        for (int bit = 0; bit < 3; bit++)
            if (!(k & (1 << bit))) push_line(bw, &n, bx[k], bx[k | (1 << bit)], COLOR_WHITE);
    gpu_buffer_create(ctx, &r->bbone_box_wire, bw, sizeof bw, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);

    // Bone control shapes, the same segments bone picking tests.
    LineVertex* bs = malloc(sizeof *bs * TL_BONE_SHAPE_MAX_POINTS * BSHAPE_COUNT);
    vec3 spts[TL_BONE_SHAPE_MAX_POINTS];
    n = 0;
    for (int sh_i = 0; sh_i < BSHAPE_COUNT && bs; sh_i++) {
        r->bone_shape_first[sh_i] = n;
        int segs = bone_shape_lines(sh_i, spts, TL_BONE_SHAPE_MAX_POINTS);
        for (int i = 0; i < segs; i++) push_line(bs, &n, spts[i * 2], spts[i * 2 + 1], COLOR_WHITE);
        r->bone_shape_count[sh_i] = n - r->bone_shape_first[sh_i];
    }
    if (bs && n) gpu_buffer_create(ctx, &r->bone_shapes, bs, sizeof bs[0] * n, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    free(bs);
}


// Draws one of the light shapes (index into light_shape_first) with the given matrix.
static void draw_light_shape(Renderer* r, VkCommandBuffer cmd, const View3D* v, mat4 mvp, const float* col, int shape) {
    VkDeviceSize zero = 0;
    rnd_line_push(cmd, r->layout, mvp, col, NULL, false, v->ortho, 0.0f);
    vkCmdBindVertexBuffers(cmd, 0, 1, &r->light_shapes.buffer, &zero);
    vkCmdDraw(cmd, r->light_shape_count[shape], 1, r->light_shape_first[shape], 0);
}

// Gizmo of a light, as Blender draws them: the sphere at the light, plus a direction line (sun),
// the cone (spot) or the emitting shape with its normal (area).
static void draw_light_gizmo(Renderer* r, VkCommandBuffer cmd, const View3D* v, const Object* o, const float* col) {
    VkDeviceSize zero = 0;
    mat4 m = mat4_mul(v->viewproj, object_matrix(o));
    if (o->light_type != LIGHT_AREA) {
        rnd_line_push(cmd, r->layout, m, col, NULL, false, v->ortho, 0.0f);
        vkCmdBindVertexBuffers(cmd, 0, 1, &r->light_gizmo.buffer, &zero);
        vkCmdDraw(cmd, r->light_count, 1, 0, 0);
    }
    if (o->light_type == LIGHT_SUN) {
        draw_light_shape(r, cmd, v, mat4_mul(m, mat4_scale(v3(1, 1, 3))), col, 0);
    } else if (o->light_type == LIGHT_SPOT) {
        float half = 0.5f * fminf(fmaxf(o->light_spot_size, TL_DEG2RAD(1.0f)), TL_DEG2RAD(179.0f));
        float len = 2.0f, base = 2.0f * len * tanf(half);
        if (base > 8.0f) { // wide cones: keep the base, shorten the height
            len *= 8.0f / base;
            base = 8.0f;
        }
        draw_light_shape(r, cmd, v, mat4_mul(m, mat4_scale(v3(base, base, len))), col, 3);
    } else if (o->light_type == LIGHT_AREA) {
        bool two = o->light_shape == AREA_RECTANGLE || o->light_shape == AREA_ELLIPSE;
        bool disk = o->light_shape == AREA_DISK || o->light_shape == AREA_ELLIPSE;
        float sx = fmaxf(o->light_size, 1e-3f), sy = fmaxf(two ? o->light_size_y : o->light_size, 1e-3f);
        draw_light_shape(r, cmd, v, mat4_mul(m, mat4_scale(v3(sx, sy, 1))), col, disk ? 2 : 1);
        draw_light_shape(r, cmd, v, m, col, 0);
    }
}

// The liquid solver's GPU device, made on a thread at start-up: its ~70 compute pipelines took most of a cold start on
// a phone (bug #138), and until it is ready the simulation uses the CPU solver.
static TlThread* g_lq_thread;
static LiquidGpu* g_lq_made;
static volatile int32_t g_lq_done;
static int rnd_liquid_main(void* arg) {
    VkCtx* ctx = arg;
    g_lq_made = liquid_gpu_create(ctx->gpu, ctx->device, ctx->queue, ctx->queue_family);
    tl_atomic_store(&g_lq_done, 1);
    return 0;
}
static void rnd_liquid_start(VkCtx* ctx) {
    tl_atomic_store(&g_lq_done, 0);
    g_lq_made = NULL;
    g_lq_thread = tl_thread_start(rnd_liquid_main, ctx);
    if (!g_lq_thread) liquid_set_gpu(liquid_gpu_create(ctx->gpu, ctx->device, ctx->queue, ctx->queue_family));
}
static void rnd_liquid_join(void) {
    if (!g_lq_thread) return;
    tl_thread_join(g_lq_thread);
    g_lq_thread = NULL;
    liquid_set_gpu(g_lq_made);
    g_lq_made = NULL;
}
static void rnd_liquid_poll(VkCtx* ctx) {
    if (!g_lq_thread || !tl_atomic_load(&g_lq_done)) return;
    rnd_liquid_join();
    if (rnd_cache_size(ctx->device) > g_rnd_cache_saved) rnd_cache_save(ctx); // the liquid's pipelines, for next time
}

bool renderer_init(Renderer* r, VkCtx* ctx) {
    memset(r, 0, sizeof *r);
    rnd_cache_open(ctx); // the pipelines below from disk when the driver and GPU are the same
    gpu_pipeline_cache_set(g_rnd_cache); // the GPU modules' too (skinning, particles, liquids, hair...)
    VkPushConstantRange range = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 128 };
    VkPipelineLayoutCreateInfo li = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    li.pushConstantRangeCount = 1;
    li.pPushConstantRanges = &range;
    vk_check(vkCreatePipelineLayout(ctx->device, &li, NULL, &r->layout), "vkCreatePipelineLayout");

    PipelineDesc mesh = { 0 };
    mesh.vs = mesh_vert_spv;
    mesh.vs_size = sizeof mesh_vert_spv;
    mesh.fs = mesh_frag_spv;
    mesh.fs_size = sizeof mesh_frag_spv;
    mesh.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    mesh.stride = sizeof(MeshVertex);
    mesh.attrs[0] = (VkVertexInputAttributeDescription){ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 };
    mesh.attrs[1] = (VkVertexInputAttributeDescription){ 1, 0, VK_FORMAT_R32G32B32_SFLOAT, sizeof(float) * 3 };
    mesh.depth_write = true;
    r->mesh_pipeline = rnd_make_pipeline(ctx, r->layout, &mesh);
    PipelineDesc xray = mesh;
    xray.depth_write = false;
    xray.xray = true;
    r->mesh_xray_pipeline = rnd_make_pipeline(ctx, r->layout, &xray);
    PipelineDesc wp = mesh;
    wp.vs = wpaint_vert_spv;
    wp.vs_size = sizeof wpaint_vert_spv;
    wp.fs = wpaint_frag_spv;
    wp.fs_size = sizeof wpaint_frag_spv;
    wp.stride = sizeof(float) * 9;
    wp.attrs[2] = (VkVertexInputAttributeDescription){ 2, 0, VK_FORMAT_R32G32B32_SFLOAT, sizeof(float) * 6 };
    wp.attr_count = 3;
    r->wpaint_pipeline = rnd_make_pipeline(ctx, r->layout, &wp);
    PipelineDesc proxy = mesh; // animating proxies: skinned positions only, flat shaded in the fragment shader
    proxy.vs = proxy_vert_spv;
    proxy.vs_size = sizeof proxy_vert_spv;
    proxy.fs = proxy_frag_spv;
    proxy.fs_size = sizeof proxy_frag_spv;
    proxy.stride = sizeof(float) * 3;
    proxy.attr_count = 1;
    r->proxy_pipeline = rnd_make_pipeline(ctx, r->layout, &proxy);
    PipelineDesc sc = mesh; // Sculpt Mode: position, normal, face set tint + mask, flat flag (SculptVertex)
    sc.vs = sculpt_vert_spv;
    sc.vs_size = sizeof sculpt_vert_spv;
    sc.fs = sculpt_frag_spv;
    sc.fs_size = sizeof sculpt_frag_spv;
    sc.stride = 32;
    sc.attrs[2] = (VkVertexInputAttributeDescription){ 2, 0, VK_FORMAT_R8G8B8A8_UNORM, 24 };
    sc.attrs[3] = (VkVertexInputAttributeDescription){ 3, 0, VK_FORMAT_R8G8B8A8_UNORM, 28 };
    sc.attr_count = 4;
    r->sculpt_pipeline = rnd_make_pipeline(ctx, r->layout, &sc);
    sc.depth_write = false;
    sc.xray = true;
    r->sculpt_xray_pipeline = rnd_make_pipeline(ctx, r->layout, &sc);

    startup_mark("    rnd: pipelines da malha");
    if (!viewtex_init(&r->viewtex, ctx)) fprintf(stderr, "[Tlender] viewtex: texturas da viewport indisponíveis\n");
    startup_mark("    rnd: viewtex");
    // Textured pipelines: set 0 = the view block (the view's lighting, renderer_overlay.c), set 1 = the texture.
    VkDescriptorSetLayout tex_sets[2] = { renderer_view_set_layout(r, ctx), r->viewtex.set_layout };
    VkPipelineLayoutCreateInfo tli = li;
    tli.setLayoutCount = 2;
    tli.pSetLayouts = tex_sets;
    vk_check(vkCreatePipelineLayout(ctx->device, &tli, NULL, &r->tex_layout), "vkCreatePipelineLayout(tex)");
    PipelineDesc tex = mesh;
    tex.vs = tex_vert_spv;
    tex.vs_size = sizeof tex_vert_spv;
    tex.fs = tex_frag_spv;
    tex.fs_size = sizeof tex_frag_spv;
    // binding 0: the drawn vertices as the plain mesh pipeline reads them (MeshVertex: the skinned ones too); binding 1:
    // the UV of each render vertex, the first two floats of Material Preview's corner data (rnd_uv_buffer)
    tex.stride = sizeof(MeshVertex);
    tex.stride2 = RND_MP_CORNER_BYTES;
    tex.attrs[2] = (VkVertexInputAttributeDescription){ 2, 1, VK_FORMAT_R32G32_SFLOAT, 0 };
    tex.attr_count = 3;
    r->tex_pipeline = rnd_make_pipeline(ctx, r->tex_layout, &tex);
    tex.depth_write = false;
    tex.dynamic_blend = true; // the view's X-ray alpha
    r->tex_xray_pipeline = rnd_make_pipeline(ctx, r->tex_layout, &tex);
    tex_sets[1] = r->viewtex.udim_layout; // UDIM: the same vertices, the tile array and its map
    vk_check(vkCreatePipelineLayout(ctx->device, &tli, NULL, &r->tex_udim_layout), "vkCreatePipelineLayout(tex udim)");
    tex.fs = tex_udim_frag_spv;
    tex.fs_size = sizeof tex_udim_frag_spv;
    r->tex_udim_xray_pipeline = rnd_make_pipeline(ctx, r->tex_udim_layout, &tex);
    tex.depth_write = true;
    tex.dynamic_blend = false;
    r->tex_udim_pipeline = rnd_make_pipeline(ctx, r->tex_udim_layout, &tex);

    PipelineDesc line = { 0 };
    line.vs = line_vert_spv;
    line.vs_size = sizeof line_vert_spv;
    line.fs = line_frag_spv;
    line.fs_size = sizeof line_frag_spv;
    line.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    line.stride = sizeof(LineVertex);
    line.attrs[0] = (VkVertexInputAttributeDescription){ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 };
    line.attrs[1] = (VkVertexInputAttributeDescription){ 1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(float) * 3 };
    line.depth_write = false;
    line.blend = true;
    line.dynamic_line_width = true;
    r->line_pipeline = rnd_make_pipeline(ctx, r->layout, &line);

    PipelineDesc ghost = line;
    ghost.no_depth_test = true;
    r->line_ghost_pipeline = rnd_make_pipeline(ctx, r->layout, &ghost);
    PipelineDesc wtri = line; // translucent world triangles with depth test (the camera's focus plane)
    wtri.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    wtri.dynamic_line_width = false;
    r->world_tri_pipeline = rnd_make_pipeline(ctx, r->layout, &wtri);

    // Bone overlays: bones through the meshes (no depth test) and the hovered mesh picking region (on the drawn
    // surface), both at an alpha set per draw.
    PipelineDesc through = mesh;
    through.depth_write = false;
    through.no_depth_test = true;
    through.dynamic_blend = true;
    r->mesh_through_pipeline = rnd_make_pipeline(ctx, r->layout, &through);
    PipelineDesc tint = mesh;
    tint.depth_write = false;
    tint.dynamic_blend = true;
    r->mesh_tint_pipeline = rnd_make_pipeline(ctx, r->layout, &tint);
    PipelineDesc through_lines = ghost;
    through_lines.dynamic_blend = true;
    r->line_through_pipeline = rnd_make_pipeline(ctx, r->layout, &through_lines);

    PipelineDesc points = line;
    points.topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    points.dynamic_line_width = false;
    r->point_pipeline = rnd_make_pipeline(ctx, r->layout, &points);

    PipelineDesc tris = line;
    tris.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    tris.dynamic_line_width = false;
    r->overlay_tri_pipeline = rnd_make_pipeline(ctx, r->layout, &tris);

    // Edit Mode overlay: positions (binding 0) and a selection byte per vertex (binding 1)
    PipelineDesc eline = line;
    eline.vs = edit_vert_spv;
    eline.vs_size = sizeof edit_vert_spv;
    eline.fs = edit_frag_spv;
    eline.fs_size = sizeof edit_frag_spv;
    eline.stride = sizeof(float) * 3;
    eline.stride2 = 1;
    eline.attrs[0] = (VkVertexInputAttributeDescription){ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 };
    eline.attrs[1] = (VkVertexInputAttributeDescription){ 1, 1, VK_FORMAT_R8_UINT, 0 };
    eline.blend = false;
    r->edit_line_pipeline = rnd_make_pipeline(ctx, r->layout, &eline);
    PipelineDesc epoint = eline;
    epoint.topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    epoint.dynamic_line_width = false;
    r->edit_point_pipeline = rnd_make_pipeline(ctx, r->layout, &epoint);
    PipelineDesc ewire = eline; // outlines: every vertex reads the one flag of `white` (0: the unselected color)
    ewire.stride2 = 0xffffffffu;
    ewire.blend = true;
    r->edit_wire_pipeline = rnd_make_pipeline(ctx, r->layout, &ewire);
    PipelineDesc etri = tris; // the mesh's vertices and one white color for all
    etri.stride = sizeof(MeshVertex);
    etri.stride2 = 0xffffffffu;
    etri.attrs[0] = (VkVertexInputAttributeDescription){ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 };
    etri.attrs[1] = (VkVertexInputAttributeDescription){ 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0 };
    r->edit_tri_pipeline = rnd_make_pipeline(ctx, r->layout, &etri);
    PipelineDesc etri_cage = etri; // the same tint over the cage positions (ov_pos: one vec3 per vertex)
    etri_cage.stride = sizeof(vec3);
    r->edit_tri_cage_pipeline = rnd_make_pipeline(ctx, r->layout, &etri_cage);
    static const float white[4] = { 1, 1, 1, 1 };
    gpu_buffer_create(ctx, &r->white, white, sizeof white, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);

    build_static_geometry(r, ctx);
    startup_mark("    rnd: linhas e pontos");
    if (!renderer_overlay_init(r, ctx)) fprintf(stderr, "[Tlender] sombreamento da viewport indisponível\n");
    else if (!rnd_mp_init(r, ctx)) fprintf(stderr, "[Tlender] materiais da Prévia do material indisponíveis\n");
    startup_mark("    rnd: overlays e previa");
    if (r->ov) { // Sculpt Mode in the view's shading (Studio, MatCap, Flat...): set 0 = the view block
        PipelineDesc ss = sc;
        ss.fs = sculpt_shade_frag_spv;
        ss.fs_size = sizeof sculpt_shade_frag_spv;
        ss.xray = false;
        for (int cull = 0; cull < 2; cull++)
            for (int xr = 0; xr < 2; xr++) {
                PipelineDesc e = ss;
                e.cull_back = cull != 0;
                e.depth_write = !xr;
                e.dynamic_blend = xr != 0; // the X-ray alpha of the view
                r->sculpt_shade[cull][xr] = rnd_make_pipeline(ctx, r->shade_layout, &e);
            }
    }
    // GPU skinning; without it the Armature modifier stays on the CPU.
    r->skin_ok = skin_device_init(&r->skin, ctx->gpu, ctx->device, ctx->queue, ctx->queue_family);
    startup_mark("    rnd: skinning");
    simcol_attach(ctx->gpu, ctx->device, ctx->queue, ctx->queue_family); // S2: colliders as GPU signed distance grids
    r->particles = part_render_create(ctx);
    startup_mark("    rnd: particulas");
    // Liquids: the viewport display and the GPU solver (liquid_gpu.h; without it the CPU solver)
    r->liquid = liquid_view_create(ctx, r->layout);
    startup_mark("    rnd: vista do liquido");
    if (r->viewtex.set_layout) r->refimg = refimage_view_create(ctx, r->viewtex.set_layout); // after the viewtex cache
    r->splats = splat_renderer_create(ctx); // Gaussian splats
    r->gpencil = gp_view_create(r, ctx, ctx->render_pass); // Grease Pencil strokes
    rnd_liquid_start(ctx); // its ~70 compute pipelines on a thread (rnd_liquid_poll hands it to the simulation)
    startup_mark("    rnd: solver do liquido");
    granular_draw_init(ctx); // deformable terrain: the GPU solver and the grains
    startup_mark("    rnd: terreno");
    r->volumes = vol_render_create(ctx);
    startup_mark("    rnd: particulas, liquido, volumes");
    if (!r->skin_ok) fprintf(stderr, "[Tlender] skinning na GPU indisponível (%s): deformação na CPU\n", r->skin.error);
    r->skin_on = true;
    r->skin_limit = SKIN_DEFAULT_LIMIT;
    // Hair strands and scattered objects (hair_gpu.h); without it hair objects are not drawn
    if (!hair_device_init(&r->hair, ctx->gpu, ctx->device, ctx->queue, ctx->queue_family) || !hair_device_init_draw(&r->hair, ctx->render_pass))
        fprintf(stderr, "[Tlender] hair na GPU indisponível (%s)\n", r->hair.error);
    // Texture Paint mode (texgpu.h): without it the painted object shows its material images (the CPU composite)
    startup_mark("    rnd: hair");
    r->grass = grass_gpu_create(ctx, ctx->render_pass, renderer_view_set_layout(r, ctx)); // grass fields (grass_gpu.h)
    r->crowd = crowd_gpu_create(ctx, ctx->render_pass, renderer_view_set_layout(r, ctx)); // crowds (crowd_gpu.h)
    r->rain = rain_gpu_create(ctx, ctx->render_pass); // the rain (rain_gpu.h)
    startup_mark("    rnd: grama e chuva");
    r->texgpu = texgpu_create(ctx->gpu, ctx->device, ctx->queue, ctx->queue_family);
    if (r->texgpu && (!texgpu_ok(r->texgpu) || !texgpu_init_draw(r->texgpu, ctx->render_pass, renderer_view_set_layout(r, ctx))))
        fprintf(stderr, "[Tlender] texturização na GPU indisponível (%s)\n", texgpu_error(r->texgpu));
    startup_mark("    rnd: texturizacao");
    // First start, a new driver or new pipelines (an update): written now, since a phone's app is usually killed, never
    // closed, and the cold compile would come back at every start (bug #138: ~19 s, Android's "not responding").
    if (!g_rnd_cache_loaded || rnd_cache_size(ctx->device) > g_rnd_cache_saved) rnd_cache_save(ctx);
    return true;
}

void rnd_defer_destroy(Renderer* r, VkCtx* ctx, GpuBuffer* b) {
    if (!b->buffer && !b->memory) return;
    if (r->garbage_count + 1 > r->garbage_cap) {
        r->garbage_cap = r->garbage_cap ? r->garbage_cap * 2 : 64;
        r->garbage = realloc(r->garbage, sizeof *r->garbage * r->garbage_cap);
    }
    r->garbage[r->garbage_count].buffer = *b;
    r->garbage[r->garbage_count].frame = ctx->frame_number;
    r->garbage_count++;
    memset(b, 0, sizeof *b);
}

static void shape_geo_collect(Renderer* r, VkCtx* ctx, bool all);
static void sculpt_gpu_destroy(Renderer* r, VkCtx* ctx);

void renderer_collect_garbage(Renderer* r, VkCtx* ctx) {
    rnd_liquid_poll(ctx);
    shape_geo_collect(r, ctx, false);
    uint32_t keep = 0;
    for (uint32_t i = 0; i < r->garbage_count; i++) {
        if (ctx->frame_number >= r->garbage[i].frame + TL_FRAMES_IN_FLIGHT) gpu_buffer_destroy(ctx, &r->garbage[i].buffer);
        else r->garbage[keep++] = r->garbage[i];
    }
    r->garbage_count = keep;
    viewtex_collect_garbage(&r->viewtex, ctx);
    renderer_overlay_collect(r, ctx);
    if (r->skin_ok) skin_device_collect(&r->skin, TL_FRAMES_IN_FLIGHT);
    if (r->hair.ok) hair_device_collect(&r->hair, TL_FRAMES_IN_FLIGHT);
    liquid_view_collect(r->liquid, ctx);
    if (r->texgpu) texgpu_collect(r->texgpu, (int)ctx->frame);
    rnd_dof_collect(r, ctx);
}

static GpuBuffer s_texdrop_ibo; // the Texture Paint drop highlight's indices (draw_texdrop_highlight)
static uint64_t s_texdrop_key;

void renderer_shutdown(Renderer* r, VkCtx* ctx) {
    vkDeviceWaitIdle(ctx->device);
    rnd_cache_save(ctx); // with every pipeline made this session (lazy ones too)
    if (g_rnd_cache) vkDestroyPipelineCache(ctx->device, g_rnd_cache, NULL);
    g_rnd_cache = VK_NULL_HANDLE;
    gpu_pipeline_cache_set(VK_NULL_HANDLE);
    granular_draw_destroy(ctx);
    gpu_buffer_destroy(ctx, &s_texdrop_ibo);
    part_render_destroy(r->particles, ctx);
    liquid_view_destroy(r->liquid, ctx);
    refimage_view_destroy(r->refimg, ctx);
    splat_renderer_destroy(r->splats, ctx);
    r->splats = NULL;
    gp_view_destroy(r->gpencil, ctx);
    r->gpencil = NULL;
    r->liquid = NULL;
    {
        rnd_liquid_join();
        LiquidGpu* lg = liquid_get_gpu();
        liquid_set_gpu(NULL);
        liquid_gpu_destroy(lg);
    }
    vol_render_destroy(r->volumes, ctx);
    r->volumes = NULL;
    grass_gpu_destroy(r->grass, ctx);
    rain_gpu_destroy(r->rain, ctx);
    r->grass = NULL;
    crowd_gpu_destroy(r->crowd, ctx);
    r->crowd = NULL;
    texgpu_destroy(r->texgpu); // the device is idle
    r->texgpu = NULL;
    r->particles = NULL;
    shape_geo_collect(r, ctx, true);
    rnd_mp_shutdown(r, ctx); // joins its compile threads, saves its pipeline cache
    rnd_dof_shutdown(r, ctx);
    renderer_overlay_shutdown(r, ctx); // its caches go to the garbage freed below
    free(r->shape_geo);
    free(r->shape_obj);
    for (uint32_t i = 0; i < r->garbage_count; i++) gpu_buffer_destroy(ctx, &r->garbage[i].buffer);
    free(r->garbage);
    gpu_buffer_destroy(ctx, &r->grid);
    gpu_buffer_destroy(ctx, &r->camera_gizmo);
    gpu_buffer_destroy(ctx, &r->light_gizmo);
    gpu_buffer_destroy(ctx, &r->light_shapes);
    gpu_buffer_destroy(ctx, &r->bone_solid);
    gpu_buffer_destroy(ctx, &r->bone_wire);
    gpu_buffer_destroy(ctx, &r->joint_solid);
    gpu_buffer_destroy(ctx, &r->empty_axes);
    gpu_buffer_destroy(ctx, &r->unit_line);
    gpu_buffer_destroy(ctx, &r->bone_shapes);
    gpu_buffer_destroy(ctx, &r->screen_quad);
    gpu_buffer_destroy(ctx, &r->bbone_box_solid);
    gpu_buffer_destroy(ctx, &r->bbone_box_wire);
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) gpu_buffer_destroy(ctx, &r->bbone_lines[i]);
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) gpu_buffer_destroy(ctx, &r->merge_lines[i]);
    vkDestroyPipeline(ctx->device, r->mesh_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->mesh_xray_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->wpaint_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->proxy_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->sculpt_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->sculpt_xray_pipeline, NULL);
    for (int c = 0; c < 4; c++)
        if (r->sculpt_shade[c / 2][c % 2]) vkDestroyPipeline(ctx->device, r->sculpt_shade[c / 2][c % 2], NULL);
    vkDestroyPipeline(ctx->device, r->line_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->world_tri_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->line_ghost_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->mesh_through_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->mesh_tint_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->line_through_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->point_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->overlay_tri_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->edit_line_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->edit_point_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->edit_wire_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->edit_tri_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->edit_tri_cage_pipeline, NULL);
    gpu_buffer_destroy(ctx, &r->white);
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) gpu_buffer_destroy(ctx, &r->stage[i]);
    free(r->copies);
    vkDestroyPipeline(ctx->device, r->tex_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->tex_xray_pipeline, NULL);
    vkDestroyPipelineLayout(ctx->device, r->tex_layout, NULL);
    vkDestroyPipeline(ctx->device, r->tex_udim_pipeline, NULL);
    vkDestroyPipeline(ctx->device, r->tex_udim_xray_pipeline, NULL);
    vkDestroyPipelineLayout(ctx->device, r->tex_udim_layout, NULL);
    sculpt_gpu_destroy(r, ctx);
    viewtex_shutdown(&r->viewtex, ctx);
    vkDestroyPipelineLayout(ctx->device, r->layout, NULL);
    simcol_detach(); // S2: the simulations' GPU colliders (their clients were freed with the scene)
    if (r->skin_ok) skin_device_destroy(&r->skin); // the meshes' skinning was released before
    if (r->hair.ok) hair_device_destroy(&r->hair);
    free(r->skin_mats);
    free(r->skin_shape_w);
    memset(r, 0, sizeof *r);
}

static void release_overlay(Renderer* r, VkCtx* ctx, Mesh* m) {
    rnd_defer_destroy(r, ctx, &m->ov_pos);
    rnd_defer_destroy(r, ctx, &m->ov_sel);
    rnd_defer_destroy(r, ctx, &m->ov_eidx);
    rnd_defer_destroy(r, ctx, &m->ov_tri);
    rnd_defer_destroy(r, ctx, &m->ov_seam);
    rnd_defer_destroy(r, ctx, &m->ov_dot_pos);
    rnd_defer_destroy(r, ctx, &m->ov_dot_sel);
    rnd_defer_destroy(r, ctx, &m->ov_sharp);
    rnd_defer_destroy(r, ctx, &m->ov_crease);
    rnd_defer_destroy(r, ctx, &m->ov_bevel);
    rnd_defer_destroy(r, ctx, &m->ov_vis_eidx);
    rnd_defer_destroy(r, ctx, &m->ov_vis_tri);
    m->ov_vis_ecount = m->ov_vis_tri_count = 0;
    rnd_defer_destroy(r, ctx, &m->ov_cw_pos);
    rnd_defer_destroy(r, ctx, &m->ov_cw_sel);
    rnd_defer_destroy(r, ctx, &m->ov_cw_tri);
    m->ov_cw_count = m->ov_cw_tri_count = 0;
    m->ov_cw_serial = 0;
    m->ov_hidden = false;
    m->ov_cage_serial = 0;
    m->ov_sharp_count = m->ov_crease_count = m->ov_bevel_count = 0;
    m->ov_tri_count = m->ov_seam_count = m->ov_dot_count = 0;
    m->ov_topo = m->ov_tri_topo = 0;
    free(m->ov_sel_last);
    free(m->ov_dot_last);
    m->ov_sel_last = m->ov_dot_last = NULL;
    m->overlay_dirty = true;
}

void renderer_release_mesh(Renderer* r, VkCtx* ctx, Mesh* m) {
    rnd_defer_destroy(r, ctx, &m->vbo);
    rnd_defer_destroy(r, ctx, &m->ibo);
    rnd_defer_destroy(r, ctx, &m->ebo);
    rnd_defer_destroy(r, ctx, &m->wp_vbo);
    m->wp_key = 0;
    rnd_defer_destroy(r, ctx, &m->tex_vbo);
    rnd_defer_destroy(r, ctx, &m->tex_ibo);
    m->tex_key = 0;
    rnd_defer_destroy(r, ctx, &m->pick_ibo);
    m->pick_ibo_key = 0;
    rnd_defer_destroy(r, ctx, &m->proxy_ibo);
    m->proxy_count = m->proxy_rev = 0;
    release_overlay(r, ctx, m);
    m->gpu_dirty = true;
    m->gpu_moved_only = false;
    if (m->skin) skin_gpu_free(&r->skin, m->skin);
    m->skin = NULL;
    m->skin_serial = m->skin_lines_serial = 0;
    renderer_overlay_forget_mesh(r, ctx, m);
    if (m->deformed) renderer_release_mesh(r, ctx, m->deformed);
    Mesh* own_small[16]; // the linked duplicates' own stack results (modifier_eval.h)
    int n = mods_slot_meshes(m, own_small, 16);
    Mesh** own = n > 16 ? malloc(sizeof *own * (size_t)n) : own_small;
    if (n > 16 && own) mods_slot_meshes(m, own, n);
    for (int k = 0; own && k < n; k++) renderer_release_mesh(r, ctx, own[k]);
    if (own != own_small) free(own);
}

// --- GPU skinning ---

static bool skin_ready(const Mesh* m) {
    return m->skin && m->deform_on && m->deformed && m->skin_serial == m->deform_serial;
}

bool renderer_skinned(const Renderer* r, const Scene* s, const Object* o) {
    return r->skin_ok && s->gpu_skinning && o->type == OBJ_MESH && o->mesh >= 0 && skin_ready(&s->meshes[o->mesh]);
}

// The edge lines are written only for meshes that show them (selected, X-ray), from the skinned positions.
static bool renderer_skinned_lines(const Renderer* r, const Scene* s, const Object* o) {
    return renderer_skinned(r, s, o) && s->meshes[o->mesh].skin_lines_serial == s->meshes[o->mesh].deform_serial;
}

// Preserve Volume mixed per vertex (I20): the group's weights, NULL when it is all dual quaternion (or none).
static const float* skin_dq_blend(const Mesh* m) {
    return m->deform_dq && m->deform_dq_group >= 0 && m->deform_dq_group < m->vgroup_count ? m->vgroups[m->deform_dq_group].w : NULL;
}

// How many 3 x 4 slots the mesh's matrix table takes: the matrices; with Preserve Volume two per matrix and the two
// of the armature's space; with the mix per vertex the plain matrices after those.
static uint32_t skin_mat_count(const Mesh* m, const DeformLayout* l) {
    if (!m->deform_dq) return l->mat_count;
    return (skin_dq_blend(m) ? 3 : 2) * l->mat_count + 2;
}

static uint64_t skin_key(const Mesh* m, const DeformLayout* l, int limit) {
    uint64_t parts[9] = { m->revision, m->weight_revision, m->infl_bkey, l ? l->key : 0, (uint64_t)limit | (uint64_t)m->deform_dq << 40 | (uint64_t)(uint32_t)(m->deform_dq_group + 1) << 44,
                          m->vert_count, m->loop_count, m->edge_count, m->deform_sk ? shapekeys_gpu_layout_key(m) : 0 };
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < 9; i++) h = (h ^ parts[i]) * 1099511628211ull;
    return h;
}

void renderer_skin(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, int paint_object, bool textured_view,
                   int line_mode) {
    double t0 = tl_time_seconds();
    int meshes = 0; // the stats keep the last frame that skinned something (Rig Profiler)
    uint32_t verts = 0;
    s->gpu_skinning = r->skin_ok && r->skin_on;
    // Texture / UV Grid views draw the skinned vertices too, with the UVs from their own buffer (draw_textured);
    // until 0.20 they sent every deformed mesh to the CPU, a copy uploaded each frame (relatório #107: a character in
    // Solid > Texture played at 19 FPS, 19 ms of the frame in the uploads).
    r->textured_views = textured_view;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (o->type != OBJ_MESH || o->mesh < 0) continue;
        Mesh* m = &s->meshes[o->mesh];
        if (!s->gpu_skinning || !m->deform_on || !m->deformed) {
            if (m->skin) skin_gpu_free(&r->skin, m->skin); // object_eval_mesh fills the CPU copy when drawn
            m->skin = NULL;
            continue;
        }
        // Drawn from the CPU copy (Weight Paint colors, Weighted Normal)
        if (i == paint_object || m->wn.on || mesh_has_custom_normals(m)) continue; // (and Blender's custom normals)
        bool lines = (o->selected && (line_mode & RENDERER_LINES_SELECTED)) || (line_mode & RENDERER_LINES_ALL);
        if (skin_ready(m)) { // up to date; the lines only if they are shown now and were not written
            if (lines && m->skin_lines_serial != m->deform_serial) {
                skin_gpu_record(&r->skin, m->skin, cmd, ctx->frame, NULL, NULL, false, true);
                m->skin_lines_serial = m->deform_serial;
            }
            continue;
        }
        int ai = m->deform_arm;
        const Armature* a = ai >= 0 && ai < s->object_count ? object_armature_c(s, &s->objects[ai]) : NULL;
        const DeformLayout* l = a ? armature_deform_layout(a, m->deform_rel, m) : NULL;
        VkDeviceSize biggest = sizeof(float) * 14 * (VkDeviceSize)m->edge_count; // the edge lines
        if (sizeof(MeshVertex) * (VkDeviceSize)m->rvert_count > biggest)
            biggest = sizeof(MeshVertex) * (VkDeviceSize)m->rvert_count;
        if ((!l && !m->deform_sk) || biggest > r->skin.max_storage) continue; // too large for a storage buffer: the CPU copy
        // Muscles & Fat (rigphys.h): its tables go with the weights, its region matrices with each frame
        SkinTissueTables tis = { 0 };
        uint64_t tis_key = 0;
        bool tissue = m->deform_tissue && rigphys_tissue_gpu_tables(s, m->deform_tissue - 1, m, &tis, &tis_key);
        uint64_t key = skin_key(m, l, r->skin_limit) ^ (tissue ? tis_key * 1099511628211ull : 0);
        if (!m->skin || skin_gpu_key(m->skin) != key) {
            // Tables of the weights, uploaded once per change of them (the old buffers are released by the sync)
            SkinTables t = { 0 };
            ShapeGpuTables st = { 0 };
            SkinGpu* g = NULL;
            bool shapes_ok = !m->deform_sk || shapekeys_gpu_tables(m, &st);
            // Preserve Volume mixed per vertex: each vertex's mix goes with its influences
            bool tables = shapes_ok && skin_tables_build(m, l, r->skin_limit, &t);
            if (tables && l && skin_dq_blend(m)) tables = skin_tables_add_dq_blend(&t, skin_dq_blend(m));
            if (tables)
                g = skin_gpu_sync_ex(&r->skin, m->skin, m, &t, l ? skin_mat_count(m, l) : 0,
                                     m->deform_sk ? &st : NULL,
                                     tissue ? &tis : NULL, key);
            else if (m->skin)
                skin_gpu_free(&r->skin, m->skin);
            skin_tables_free(&t);
            shapekeys_gpu_tables_free(&st);
            m->skin = g;
            if (!g) continue; // too large for the device or no memory: the CPU copy is drawn
        }
        uint32_t nm = l ? skin_mat_count(m, l) : 0; // Preserve Volume: dual quaternions (and the plain matrices of the mix)
        if (nm > r->skin_mats_cap || !r->skin_mats) {
            float(*mats)[12] = realloc(r->skin_mats, sizeof *mats * (nm ? nm : 1));
            if (!mats) continue;
            r->skin_mats = mats;
            r->skin_mats_cap = nm ? nm : 1;
        }
        if (l && skin_dq_blend(m)) armature_deform_dq_table_blend(a, m->deform_rel, l, r->skin_mats);
        else if (l && m->deform_dq) armature_deform_dq_table(a, m->deform_rel, l, r->skin_mats);
        else if (l) armature_deform_matrices(a, m->deform_rel, l, r->skin_mats);
        skin_gpu_set_dq(m->skin, l && m->deform_dq ? 2 * l->mat_count : 0);
        skin_gpu_set_dq_blend(m->skin, l && skin_dq_blend(m) ? 2 * l->mat_count + 2 : 0);
        const float* shape_w = NULL;
        if (m->deform_sk && m->sk) { // this frame's shape key weights
            if (m->sk->count > r->skin_shape_cap) {
                float* w = realloc(r->skin_shape_w, sizeof *w * (size_t)m->sk->count);
                if (!w) continue;
                r->skin_shape_w = w;
                r->skin_shape_cap = m->sk->count;
            }
            shapekeys_slot_weights(m, r->skin_shape_w);
            shape_w = r->skin_shape_w;
        }
        const float* tissue_mats = NULL;
        if (tissue && skin_gpu_has_tissue(m->skin) && rigphys_tissue_region_mats(s, m->deform_tissue - 1, &tissue_mats) != (int)tis.region_count)
            tissue_mats = NULL;
        skin_gpu_record_ex(&r->skin, m->skin, cmd, ctx->frame, (const float(*)[12])r->skin_mats, shape_w, tissue_mats, true, lines);
        m->skin_serial = m->deform_serial;
        m->skin_lines_serial = lines ? m->deform_serial : m->deform_serial - 1;
        meshes++;
        verts += m->vert_count;
    }
    if (!meshes) return;
    r->skin_meshes = meshes;
    r->skin_verts = verts;
    r->skin_ms = (tl_time_seconds() - t0) * 1000.0;
}

// The edge lines of a mesh (selection outline, X-ray wires), rebuilt only when drawn after a change.
static void sync_edges(Renderer* r, VkCtx* ctx, Mesh* m) {
    if (!m->ebo_stale && m->ebo.buffer) return;
    rnd_defer_destroy(r, ctx, &m->ebo);
    uint32_t n = m->edge_count * 2;
    LineVertex* lines = malloc(sizeof *lines * (n ? n : 1));
    for (uint32_t e = 0; lines && e < m->edge_count; e++)
        for (int k = 0; k < 2; k++) {
            vec3 p = m->co[m->edges[e][k]];
            LineVertex lv = { { p.x, p.y, p.z }, { 1, 1, 1, 1 } };
            lines[e * 2 + k] = lv;
        }
    if (lines) gpu_buffer_create(ctx, &m->ebo, lines, sizeof *lines * n, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    free(lines);
    m->ebo_stale = false;
}

// What renderer_prepare missed, inside the render pass: new host-visible buffers with the whole mesh.
static void sync_mesh(Renderer* r, VkCtx* ctx, Mesh* m) {
    if (!m->gpu_dirty && !m->gpu_partial_dirty) return;
    // Only moved vertices (a deformation on the CPU, a partial update): the index buffer stays, the edge lines wait
    // until drawn.
    bool moved = (m->gpu_moved_only || !m->gpu_dirty) && m->ibo.buffer && m->ibo.size == sizeof(uint32_t) * m->rindex_count;
    VkBufferUsageFlags dst = VK_BUFFER_USAGE_TRANSFER_DST_BIT; // renderer_prepare copies into them later
    rnd_defer_destroy(r, ctx, &m->vbo);
    gpu_buffer_create(ctx, &m->vbo, m->rverts, sizeof(MeshVertex) * m->rvert_count, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | dst);
    if (!moved) {
        rnd_defer_destroy(r, ctx, &m->ibo);
        gpu_buffer_create(ctx, &m->ibo, m->rindices, sizeof(uint32_t) * m->rindex_count, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | dst);
    }
    m->ebo_stale = true;
    m->gpu_dirty = false;
    m->gpu_moved_only = false;
    m->ov_pos_stale = true;
    m->ov_pos_serial++;
    m->tex_key = 0; // the textured buffers follow
    mesh_dirty_clear(m);
}

// Texture / UV Grid buffers of a drawn mesh: positions, normals and UVs of its render vertices, and its triangles
// grouped by material slot. Rebuilt when the shape, the topology or the UVs change.
static void sync_tex_mesh(Renderer* r, VkCtx* ctx, Mesh* m) {
    uint64_t key = 1469598103934665603ull;
    uint64_t parts[4] = { (uint64_t)(uintptr_t)m, m->revision, m->uv_revision, m->rvert_count };
    for (int i = 0; i < 4; i++) key = (key ^ parts[i]) * 1099511628211ull;
    if (m->tex_vbo.buffer && m->tex_ibo.buffer && m->tex_key == key) return;
    rnd_defer_destroy(r, ctx, &m->tex_vbo);
    rnd_defer_destroy(r, ctx, &m->tex_ibo);
    m->tex_key = 0;
    if (m->rvert_count == 0 || m->rindex_count == 0) return;
    float* verts = malloc(sizeof(float) * VIEWTEX_VERTEX_FLOATS * m->rvert_count);
    uint32_t* idx = malloc(sizeof(uint32_t) * m->rindex_count);
    if (verts && idx) {
        viewtex_vertices(m, verts);
        viewtex_group_triangles(m, idx, m->tex_slot_first, m->tex_slot_count);
        gpu_buffer_create(ctx, &m->tex_vbo, verts, sizeof(float) * VIEWTEX_VERTEX_FLOATS * m->rvert_count,
                          VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        gpu_buffer_create(ctx, &m->tex_ibo, idx, sizeof(uint32_t) * m->rindex_count, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        m->tex_key = key;
    }
    free(verts);
    free(idx);
}

static LineVertex lv(vec3 p, const float c[4]) {
    LineVertex v = { { p.x, p.y, p.z }, { c[0], c[1], c[2], c[3] } };
    return v;
}

// ---------------------------------------------------------------------------
// Uploads (renderer_prepare): device memory filled by copies from staging memory, recorded before the render pass.
// ---------------------------------------------------------------------------

typedef struct UploadCopy {
    VkBuffer src, dst;
    VkDeviceSize src_off, dst_off, size;
} UploadCopy;

#define STAGE_MAX ((VkDeviceSize)64 << 20) // ring per frame; larger frames get buffers of their own

static void upload_begin(Renderer* r, VkCtx* ctx) {
    r->stage_slot = ctx->frame;
    r->stage_used = 0;
    r->copy_count = 0;
    r->upload_mb = 0.0;
    GpuBuffer* ring = &r->stage[r->stage_slot];
    if (r->stage_want == 0 || (ring->buffer && r->stage_want <= ring->size)) return;
    gpu_buffer_destroy(ctx, ring); // this slot's last frame is done (vkctx_begin_frame waited for it)
    r->stage_map[r->stage_slot] = NULL;
    VkDeviceSize size = (VkDeviceSize)1 << 20;
    while (size < r->stage_want) size *= 2;
    if (gpu_buffer_create(ctx, ring, NULL, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT) &&
        vkMapMemory(ctx->device, ring->memory, 0, size, 0, &r->stage_map[r->stage_slot]) != VK_SUCCESS) {
        gpu_buffer_destroy(ctx, ring);
        r->stage_map[r->stage_slot] = NULL;
    }
}

// Staging memory for `size` bytes that end up at dst_off in dst; NULL without memory.
static void* upload_alloc(Renderer* r, VkCtx* ctx, VkBuffer dst, VkDeviceSize dst_off, VkDeviceSize size) {
    if (!dst || !size) return NULL;
    VkDeviceSize at = (r->stage_used + 15) & ~(VkDeviceSize)15;
    GpuBuffer* ring = &r->stage[r->stage_slot];
    void* map = r->stage_map[r->stage_slot];
    VkBuffer src;
    VkDeviceSize src_off = 0;
    uint8_t* p;
    if (map && at + size <= ring->size) {
        src = ring->buffer;
        src_off = at;
        p = (uint8_t*)map + at;
        r->stage_used = at + size;
    } else {
        VkDeviceSize want = at + size;
        if (want > STAGE_MAX) want = STAGE_MAX;
        if (want > r->stage_want) r->stage_want = want; // the ring grows for the next frames
        GpuBuffer tmp;
        void* tm = NULL;
        if (!gpu_buffer_create(ctx, &tmp, NULL, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) return NULL;
        if (vkMapMemory(ctx->device, tmp.memory, 0, size, 0, &tm) != VK_SUCCESS) {
            gpu_buffer_destroy(ctx, &tmp);
            return NULL;
        }
        src = tmp.buffer;
        p = tm;
        rnd_defer_destroy(r, ctx, &tmp); // after the frames in flight (freeing the memory unmaps it)
    }
    if (r->copy_count + 1 > r->copy_cap) {
        uint32_t cap = r->copy_cap ? r->copy_cap * 2 : 256;
        UploadCopy* c = realloc(r->copies, sizeof *c * cap);
        if (!c) return NULL;
        r->copies = c;
        r->copy_cap = cap;
    }
    r->copies[r->copy_count++] = (UploadCopy){ src, dst, src_off, dst_off, size };
    r->upload_mb += (double)size / (1024.0 * 1024.0);
    return p;
}

typedef struct CopyJob {
    uint8_t* dst;
    const uint8_t* src;
    size_t size;
} CopyJob;

#define COPY_CHUNK ((size_t)4 << 20)

static void copy_chunk(void* arg, int c) {
    CopyJob* j = arg;
    size_t off = (size_t)c * COPY_CHUNK, n = j->size - off < COPY_CHUNK ? j->size - off : COPY_CHUNK;
    memcpy(j->dst + off, j->src + off, n);
}

// memcpy over the pool when large (staging memory is written once, sequentially)
static void copy_big(void* dst, const void* src, size_t size) {
    if (size <= COPY_CHUNK * 2) {
        memcpy(dst, src, size);
        return;
    }
    CopyJob j = { dst, src, size };
    tl_parallel_for((int)((size + COPY_CHUNK - 1) / COPY_CHUNK), copy_chunk, &j);
}

static uint64_t g_up_bytes; // TLENDER_PREPARE_LOG
static bool upload_data(Renderer* r, VkCtx* ctx, VkBuffer dst, VkDeviceSize dst_off, const void* data, VkDeviceSize size) {
    g_up_bytes += size;
    void* p = upload_alloc(r, ctx, dst, dst_off, size);
    if (p) copy_big(p, data, (size_t)size);
    return p != NULL;
}

bool rnd_upload_data(Renderer* r, VkCtx* ctx, VkBuffer dst, VkDeviceSize dst_off, const void* data, VkDeviceSize size) {
    return upload_data(r, ctx, dst, dst_off, data, size);
}

bool rnd_queue_copy(Renderer* r, VkBuffer src, VkDeviceSize src_off, VkBuffer dst, VkDeviceSize dst_off, VkDeviceSize size) {
    if (!src || !dst || !size) return false;
    if (r->copy_count + 1 > r->copy_cap) {
        uint32_t cap = r->copy_cap ? r->copy_cap * 2 : 256;
        UploadCopy* c = realloc(r->copies, sizeof *c * cap);
        if (!c) return false;
        r->copies = c;
        r->copy_cap = cap;
    }
    r->copies[r->copy_count++] = (UploadCopy){ src, dst, src_off, dst_off, size };
    return true;
}

static void upload_flush(Renderer* r, VkCommandBuffer cmd) {
    if (!r->copy_count) return;
    // After every earlier read of these buffers (and earlier copies into them), before the reads of this frame
    // (and after the compute shaders that made the GPU's sources: the Texture Graph's packed outputs, rnd_queue_copy)
    VkMemoryBarrier pre = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT };
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &pre, 0, NULL, 0, NULL);
    VkBufferCopy regions[256];
    for (uint32_t i = 0; i < r->copy_count;) {
        uint32_t n = 0, j = i;
        while (j < r->copy_count && n < 256 && r->copies[j].src == r->copies[i].src && r->copies[j].dst == r->copies[i].dst) {
            regions[n++] = (VkBufferCopy){ r->copies[j].src_off, r->copies[j].dst_off, r->copies[j].size };
            j++;
        }
        vkCmdCopyBuffer(cmd, r->copies[i].src, r->copies[i].dst, n, regions);
        i = j;
    }
    VkMemoryBarrier post = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT,
                             VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_SHADER_READ_BIT };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 1, &post, 0, NULL, 0, NULL);
    r->copy_count = 0;
}

// A device buffer of exactly `size` bytes (the old one kept when it has that size).
static bool device_buffer(Renderer* r, VkCtx* ctx, GpuBuffer* b, VkDeviceSize size, VkBufferUsageFlags usage) {
    if (b->buffer && b->size == size) return true;
    rnd_defer_destroy(r, ctx, b);
    return size == 0 || gpu_buffer_create_device(ctx, b, size, usage);
}

// A device buffer of at least `size` bytes (grown with a margin; kept while it is large enough).
static bool device_buffer_min(Renderer* r, VkCtx* ctx, GpuBuffer* b, VkDeviceSize size, VkBufferUsageFlags usage) {
    if (b->buffer && b->size >= size) return true;
    rnd_defer_destroy(r, ctx, b);
    return size == 0 || gpu_buffer_create_device(ctx, b, size + size / 4, usage);
}

bool rnd_device_buffer_min(Renderer* r, VkCtx* ctx, GpuBuffer* b, VkDeviceSize size, VkBufferUsageFlags usage) {
    return device_buffer_min(r, ctx, b, size, usage);
}

// Ranges of a dirty bitmap: up to RANGES_CAP of them (more: the caller uploads everything).
#define RANGES_CAP 4096
static uint32_t g_ranges[RANGES_CAP][2];

// Face centers [f0, f1) into out (the face dots)
typedef struct CenterJob {
    const Mesh* m;
    vec3* out;
    uint32_t f0, f1;
} CenterJob;

static void centers_chunk(void* arg, int c) {
    CenterJob* j = arg;
    uint32_t a = j->f0 + (uint32_t)c * 65536, b = a + 65536 < j->f1 ? a + 65536 : j->f1;
    const Mesh* m = j->m;
    const vec3* co = mesh_edit_co(m); // on the cage with On Cage
    for (uint32_t f = a; f < b; f++) {
        if (m->cage_epoly && m->cage_face_point + f < m->cage_wco_count) { // the Subdivision's face point
            j->out[f - j->f0] = m->cage_wco[m->cage_face_point + f];
            continue;
        }
        vec3 c0 = v3(0, 0, 0);
        for (uint32_t k = 0; k < m->face_size[f]; k++) c0 = v3_add(c0, co[m->loops[m->face_start[f] + k]]);
        j->out[f - j->f0] = v3_scale(c0, m->face_size[f] ? 1.0f / (float)m->face_size[f] : 0.0f);
    }
}

static void run_chunks(int chunks, void (*fn)(void*, int), void* arg) {
    if (chunks > 1) tl_parallel_for(chunks, fn, arg);
    else if (chunks) fn(arg, 0);
}

static void upload_centers(Renderer* r, VkCtx* ctx, const Mesh* m, uint32_t f0, uint32_t f1) {
    vec3* p = upload_alloc(r, ctx, m->ov_dot_pos.buffer, sizeof(vec3) * (VkDeviceSize)f0, sizeof(vec3) * (VkDeviceSize)(f1 - f0));
    if (!p) return;
    CenterJob j = { m, p, f0, f1 };
    run_chunks((int)((f1 - f0 + 65535) / 65536), centers_chunk, &j);
}

static bool lines_ready(const Mesh* m) {
    return m->ov_pos.buffer && m->ov_eidx.buffer && m->ov_topo == m->topo_stamp && !m->ov_pos_stale;
}

// The mesh's vertex and index buffers: everything after a rebuild (the buffers reused when the size is the same),
// only the marked ranges after a partial update, with the overlay's positions and face dots.
static void prepare_mesh(Renderer* r, VkCtx* ctx, Mesh* m) {
    VkDeviceSize vb = sizeof(MeshVertex) * (VkDeviceSize)m->rvert_count, ib = sizeof(uint32_t) * (VkDeviceSize)m->rindex_count;
    MeshDirty* d = m->dirty;
    if (!m->gpu_dirty && m->gpu_partial_dirty && (!d || !m->vbo.buffer || m->vbo.size != vb || d->nloops != m->rvert_count)) {
        m->gpu_dirty = true; // the marks don't fit the buffers: everything (keeping the index buffer)
        m->gpu_moved_only = true;
    }
    if (m->gpu_dirty) {
        bool keep_ib = m->gpu_moved_only && m->ibo.buffer && m->ibo.size == ib;
        if (!device_buffer(r, ctx, &m->vbo, vb, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) return;
        if (vb && !upload_data(r, ctx, m->vbo.buffer, 0, m->rverts, vb)) return;
        if (!keep_ib) {
            if (!device_buffer(r, ctx, &m->ibo, ib, VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) return;
            if (ib && !upload_data(r, ctx, m->ibo.buffer, 0, m->rindices, ib)) return;
        }
        m->ebo_stale = true;
        m->gpu_dirty = false;
        m->gpu_moved_only = false;
        m->ov_pos_stale = true;
        m->ov_pos_serial++;
        m->tex_key = 0;
        mesh_dirty_clear(m);
        return;
    }
    if (!m->gpu_partial_dirty) return;
    uint32_t n = mesh_dirty_ranges(d->loops, d->nloops, 64, g_ranges, RANGES_CAP);
    if (n > RANGES_CAP) {
        upload_data(r, ctx, m->vbo.buffer, 0, m->rverts, vb);
    } else {
        for (uint32_t i = 0; i < n; i++)
            upload_data(r, ctx, m->vbo.buffer, sizeof(MeshVertex) * (VkDeviceSize)g_ranges[i][0], m->rverts + g_ranges[i][0],
                        sizeof(MeshVertex) * (VkDeviceSize)(g_ranges[i][1] - g_ranges[i][0]));
    }
    if (lines_ready(m) && d->nverts == m->vert_count) {
        n = mesh_dirty_ranges(d->verts, d->nverts, 256, g_ranges, RANGES_CAP);
        if (n > RANGES_CAP) {
            upload_data(r, ctx, m->ov_pos.buffer, 0, m->co, sizeof(vec3) * (VkDeviceSize)m->vert_count);
        } else {
            for (uint32_t i = 0; i < n; i++)
                upload_data(r, ctx, m->ov_pos.buffer, sizeof(vec3) * (VkDeviceSize)g_ranges[i][0], m->co + g_ranges[i][0],
                            sizeof(vec3) * (VkDeviceSize)(g_ranges[i][1] - g_ranges[i][0]));
        }
        if (m->ov_dot_pos.buffer && m->ov_dot_count == m->face_count && d->nfaces == m->face_count) {
            n = mesh_dirty_ranges(d->faces, d->nfaces, 256, g_ranges, RANGES_CAP);
            if (n > RANGES_CAP) upload_centers(r, ctx, m, 0, m->face_count);
            else for (uint32_t i = 0; i < n; i++) upload_centers(r, ctx, m, g_ranges[i][0], g_ranges[i][1]);
        }
    } else if (m->ov_pos.buffer) {
        m->ov_pos_stale = true;
    }
    m->ebo_stale = true;
    m->ov_pos_serial++;
    mesh_dirty_clear(m);
}

// Vertex positions and the edges as an index buffer (the edit overlay's edges, the outline of selected meshes).
static bool prepare_lines(Renderer* r, VkCtx* ctx, Mesh* m) {
    bool cage = m->cage_co && m->cage_count == m->vert_count;
    if (!cage && m->ov_cage_serial) { // the cage went: the mesh's own positions again
        m->ov_cage_serial = 0;
        m->ov_pos_stale = true;
    }
    if (m->ov_topo != m->topo_stamp || m->ov_loose != m->loose_count || !m->ov_pos.buffer || !m->ov_eidx.buffer) {
        // the face edges, then the loose ones (edited, selected and drawn like the others in Edit Mode)
        VkDeviceSize pb = sizeof(vec3) * (VkDeviceSize)m->vert_count, eb = sizeof(uint32_t) * 2 * (VkDeviceSize)m->edge_count;
        VkDeviceSize lb = sizeof(uint32_t) * 2 * (VkDeviceSize)m->loose_count;
        if (!pb) return false;
        // a mesh of loose vertices only (the dots of retopology) still shows its points: a token edge buffer
        static const uint32_t no_edge[2] = { 0, 0 };
        if (!device_buffer(r, ctx, &m->ov_pos, pb, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
            !device_buffer(r, ctx, &m->ov_eidx, eb + lb ? eb + lb : sizeof no_edge, VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
            return false;
        if (eb && !upload_data(r, ctx, m->ov_eidx.buffer, 0, m->edges, eb)) return false;
        if (lb && !upload_data(r, ctx, m->ov_eidx.buffer, eb, m->loose, lb)) return false;
        if (!eb && !lb && !upload_data(r, ctx, m->ov_eidx.buffer, 0, no_edge, sizeof no_edge)) return false;
        m->ov_loose = m->loose_count;
        m->ov_topo = m->topo_stamp;
        m->ov_pos_stale = true;
        m->overlay_dirty = true; // the selection buffers follow the new topology
    }
    if (m->ov_pos_stale) {
        if (!upload_data(r, ctx, m->ov_pos.buffer, 0, m->co, sizeof(vec3) * (VkDeviceSize)m->vert_count)) return false;
        if (m->ov_dot_pos.buffer && m->ov_dot_count == m->face_count) upload_centers(r, ctx, m, 0, m->face_count);
        m->ov_pos_stale = false;
    }
    // On Cage: the positions on the cage (again after any upload of the mesh's own: prepare_mesh's partial ones)
    uint32_t want = m->cage_serial * 2654435761u + m->ov_pos_serial * 7919u + 1u;
    if (cage && m->ov_cage_serial != want) {
        if (!upload_data(r, ctx, m->ov_pos.buffer, 0, m->cage_co, sizeof(vec3) * (VkDeviceSize)m->vert_count)) return false;
        if (m->ov_dot_pos.buffer && m->ov_dot_count == m->face_count) upload_centers(r, ctx, m, 0, m->face_count);
        m->ov_pos_serial++;
        m->ov_cage_serial = m->cage_serial * 2654435761u + m->ov_pos_serial * 7919u + 1u;
    }
    return true;
}

typedef struct SelJob {
    const Mesh* m;
    uint8_t* fsel;   // per face: selected
    uint32_t* count; // per triangle chunk, then its first output triangle
    uint32_t* out;   // the selected triangles' render vertex indices
    bool cage;       // vertex indices instead (the On Cage positions of ov_pos; a render vertex is a corner)
} SelJob;

#define SEL_CHUNK 65536

static void sel_faces(void* arg, int c) {
    SelJob* j = arg;
    uint32_t a = (uint32_t)c * SEL_CHUNK, b = a + SEL_CHUNK < j->m->face_count ? a + SEL_CHUNK : j->m->face_count;
    for (uint32_t f = a; f < b; f++) j->fsel[f] = mesh_face_selected(j->m, f);
}

static void sel_count(void* arg, int c) {
    SelJob* j = arg;
    const Mesh* m = j->m;
    uint32_t a = (uint32_t)c * SEL_CHUNK, b = a + SEL_CHUNK < m->tri_count ? a + SEL_CHUNK : m->tri_count, n = 0;
    for (uint32_t t = a; t < b; t++) n += j->fsel[m->tri_face[t]];
    j->count[c] = n;
}

static void sel_write(void* arg, int c) {
    SelJob* j = arg;
    const Mesh* m = j->m;
    uint32_t a = (uint32_t)c * SEL_CHUNK, b = a + SEL_CHUNK < m->tri_count ? a + SEL_CHUNK : m->tri_count;
    uint32_t* o = j->out + (size_t)j->count[c] * 3;
    for (uint32_t t = a; t < b; t++)
        if (j->fsel[m->tri_face[t]]) {
            if (j->cage)
                for (int k = 0; k < 3; k++) o[k] = m->loops[m->rindices[(size_t)t * 3 + k]];
            else
                memcpy(o, m->rindices + (size_t)t * 3, sizeof(uint32_t) * 3);
            o += 3;
        }
}

// Uploads the bytes of `now` that differ from `last` (then last = now); everything when first. True if any did.
static bool upload_changed_bytes(Renderer* r, VkCtx* ctx, VkBuffer dst, uint8_t* last, const uint8_t* now, uint32_t n,
                                 bool first) {
    if (first) {
        upload_data(r, ctx, dst, 0, now, n);
        memcpy(last, now, n);
        return true;
    }
    bool changed = false;
    uint32_t i = 0;
    while (i < n) {
        // skip equal 8-byte words, then the run of different bytes (joined over short equal gaps)
        while (i + 8 <= n && memcmp(last + i, now + i, 8) == 0) i += 8;
        while (i < n && last[i] == now[i]) i++;
        if (i >= n) break;
        uint32_t s = i, gap = 0;
        while (i < n && gap < 256) {
            gap = last[i] == now[i] ? gap + 1 : 0;
            i++;
        }
        uint32_t e = i - gap;
        upload_data(r, ctx, dst, s, now + s, e - s);
        memcpy(last + s, now + s, e - s);
        changed = true;
    }
    return changed;
}

// The Edit Mode overlay's selection: the flags that changed, the selected triangles, the seams and the face dots.
// On Cage over a Subdivision (Mesh.cage_epoly): the visible edges as polylines on the subdivided surface, a point
// inside an edge selected when the edge is, and the selected faces' tint on their subdivided quads (non-indexed).
static void prepare_cage_wire(Renderer* r, VkCtx* ctx, Mesh* m, const uint8_t* ehid, const uint8_t* fhid) {
    m->ov_cw_count = m->ov_cw_tri_count = 0;
    m->ov_cw_serial = m->cage_serial;
    if (!m->cage_epoly || !m->cage_wco) return;
    uint32_t seg = m->cage_eseg, ne = 0, nq = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) ne += !(ehid && ehid[e]);
    for (uint32_t f = 0; f < m->face_count; f++)
        if (!(fhid && fhid[f]) && mesh_face_selected(m, f)) nq += m->face_size[f] * m->cage_fsub;
    uint64_t nv = (uint64_t)ne * seg * 2;
    if (nv && nv < UINT32_MAX &&
        device_buffer_min(r, ctx, &m->ov_cw_pos, sizeof(vec3) * nv, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) &&
        device_buffer_min(r, ctx, &m->ov_cw_sel, (nv + 3) / 4 * 4, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) {
        vec3* p = upload_alloc(r, ctx, m->ov_cw_pos.buffer, 0, sizeof(vec3) * nv);
        uint8_t* sel = upload_alloc(r, ctx, m->ov_cw_sel.buffer, 0, nv);
        if (p && sel) {
            size_t k = 0;
            for (uint32_t e = 0; e < m->edge_count; e++) {
                if (ehid && ehid[e]) continue;
                const uint32_t* pl = m->cage_epoly + (size_t)e * (seg + 1);
                uint8_t es = m->vsel[m->edges[e][0]] && m->vsel[m->edges[e][1]];
                for (uint32_t i = 0; i < seg; i++)
                    for (int h = 0; h < 2; h++) {
                        uint32_t v = pl[i + h];
                        p[k] = m->cage_wco[v < m->cage_wco_count ? v : 0];
                        sel[k++] = v < m->vert_count ? (uint8_t)m->vsel[v] : es;
                    }
            }
            m->ov_cw_count = (uint32_t)nv;
        }
    }
    uint64_t nt = (uint64_t)nq * 6;
    if (nt && nt < UINT32_MAX && device_buffer_min(r, ctx, &m->ov_cw_tri, sizeof(vec3) * nt, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) {
        vec3* p = upload_alloc(r, ctx, m->ov_cw_tri.buffer, 0, sizeof(vec3) * nt);
        if (p) {
            static const int corner[6] = { 0, 1, 2, 0, 2, 3 };
            size_t k = 0;
            for (uint32_t f = 0; f < m->face_count; f++) {
                if ((fhid && fhid[f]) || !mesh_face_selected(m, f)) continue;
                uint32_t q0 = m->face_start[f] * m->cage_fsub, q1 = (m->face_start[f] + m->face_size[f]) * m->cage_fsub;
                for (uint32_t q = q0; q < q1; q++)
                    for (int c = 0; c < 6; c++) {
                        uint32_t v = m->cage_quad[q][corner[c]];
                        p[k++] = m->cage_wco[v < m->cage_wco_count ? v : 0];
                    }
            }
            m->ov_cw_tri_count = (uint32_t)nt;
        }
    }
}

static void prepare_overlay(Renderer* r, VkCtx* ctx, Mesh* m, int select_mode) {
    if (!prepare_lines(r, ctx, m)) return;
    VkDeviceSize sel_size = ((VkDeviceSize)m->vert_count + 3) / 4 * 4;
    bool first = !m->ov_sel.buffer || !m->ov_sel_last || m->ov_sel.size != sel_size;
    bool dots = select_mode == SELECT_FACE;
    bool dots_missing = dots && (!m->ov_dot_pos.buffer || m->ov_dot_count != m->face_count || !m->ov_dot_last);
    if (!m->overlay_dirty && m->overlay_mode == select_mode && !first && !dots_missing &&
        !(m->cage_epoly && m->ov_cw_serial != m->cage_serial) && !(!m->cage_epoly && m->ov_cw_count))
        return;
    if (first) {
        // As large as the buffer (sel_size, not vert_count): the vertex count may change while sel_size stays (9 to
        // 11 vertices), and the copy of the new flags then wrote past a block of the old count (the heap corruption
        // of the retopology tools after undo). Bytes past the count hold 0xFF, never a flag: they upload when used.
        free(m->ov_sel_last);
        m->ov_sel_last = malloc((size_t)sel_size ? (size_t)sel_size : 4);
        if (!m->ov_sel_last || !device_buffer(r, ctx, &m->ov_sel, sel_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) {
            free(m->ov_sel_last);
            m->ov_sel_last = NULL;
            return;
        }
        memset(m->ov_sel_last, 0xFF, (size_t)sel_size ? (size_t)sel_size : 4);
    }
    // The selection in bit 0, hidden (Edit Mode's H) in bit 1: edit.vert clips the hidden points away
    const float* vhide = mesh_hidden_verts(m);
    const uint8_t* fhide = mesh_hidden_faces(m);
    uint8_t* selb = vhide ? malloc(m->vert_count ? m->vert_count : 1) : NULL;
    if (selb)
        for (uint32_t v = 0; v < m->vert_count; v++) selb[v] = (uint8_t)((m->vsel[v] ? 1 : 0) | (vhide[v] != 0.0f ? 2 : 0));
    bool changed = upload_changed_bytes(r, ctx, m->ov_sel.buffer, m->ov_sel_last, selb ? selb : (const uint8_t*)m->vsel,
                                        m->vert_count, first);
    free(selb);
    uint8_t* fhid = vhide || fhide ? calloc(m->face_count + 1, 1) : NULL; // per face: hidden
    for (uint32_t f = 0; fhid && f < m->face_count; f++) {
        bool h = fhide && fhide[f];
        for (uint32_t k = 0; k < m->face_size[f] && !h && vhide; k++) h = vhide[m->loops[m->face_start[f] + k]] != 0.0f;
        fhid[f] = h;
    }
    // Face dots: their centers and selection
    bool dots_first = false;
    if (dots_missing) {
        free(m->ov_dot_last);
        m->ov_dot_last = malloc(m->face_count ? m->face_count : 1);
        VkDeviceSize ds = ((VkDeviceSize)m->face_count + 3) / 4 * 4;
        if (!m->ov_dot_last || !device_buffer(r, ctx, &m->ov_dot_pos, sizeof(vec3) * (VkDeviceSize)m->face_count, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
            !device_buffer(r, ctx, &m->ov_dot_sel, ds, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) {
            free(m->ov_dot_last);
            m->ov_dot_last = NULL;
            m->ov_dot_count = 0;
            dots = false;
        } else {
            m->ov_dot_count = m->face_count;
            upload_centers(r, ctx, m, 0, m->face_count);
            dots_first = true;
        }
    }
    bool cage = mesh_edit_co(m) != m->co && m->rvert_count == m->loop_count;
    if (changed || dots_first || m->ov_topo != m->ov_tri_topo || fhid || m->ov_hidden || cage != m->ov_tri_cage) {
        SelJob j = { m, malloc(m->face_count ? m->face_count : 1), NULL, NULL, cage };
        m->ov_tri_cage = cage;
        int tchunks = (int)((m->tri_count + SEL_CHUNK - 1) / SEL_CHUNK);
        j.count = malloc(sizeof *j.count * (size_t)(tchunks ? tchunks : 1));
        if (j.fsel && j.count) {
            run_chunks((int)((m->face_count + SEL_CHUNK - 1) / SEL_CHUNK), sel_faces, &j);
            run_chunks(tchunks, sel_count, &j);
            uint32_t total = 0;
            for (int c = 0; c < tchunks; c++) {
                uint32_t k = j.count[c];
                j.count[c] = total;
                total += k;
            }
            m->ov_tri_count = 0;
            VkDeviceSize need = sizeof(uint32_t) * 3 * (VkDeviceSize)total;
            if (total && device_buffer_min(r, ctx, &m->ov_tri, need, VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) {
                j.out = upload_alloc(r, ctx, m->ov_tri.buffer, 0, need);
                if (j.out) {
                    run_chunks(tchunks, sel_write, &j);
                    m->ov_tri_count = total * 3;
                }
            }
            m->ov_tri_topo = m->ov_topo;
            if (dots && m->ov_dot_last) { // hidden faces in bit 1 (edit.vert clips them)
                if (fhid)
                    for (uint32_t f = 0; f < m->face_count; f++) j.fsel[f] = (uint8_t)(j.fsel[f] | (fhid[f] ? 2 : 0));
                upload_changed_bytes(r, ctx, m->ov_dot_sel.buffer, m->ov_dot_last, j.fsel, m->face_count, dots_first);
            }
        }
        free(j.fsel);
        free(j.count);
    }
    // Hidden elements (mesh_hide.h): the visible edges and triangles as their own index buffers (the edit overlay and
    // the surface of Edit Mode draw them instead)
    uint8_t* ehid = fhid ? mesh_hidden_edges(m) : NULL;
    m->ov_hidden = fhid != NULL;
    m->ov_vis_ecount = m->ov_vis_tri_count = 0;
    if (m->ov_hidden) {
        uint32_t ne = 0, nt = 0;
        const float* vhid = mesh_hidden_verts(m); // loose edges: shown when both ends are
#define LOOSE_SHOWN(e) (!vhid || (vhid[m->loose[e][0]] == 0.0f && vhid[m->loose[e][1]] == 0.0f))
        for (uint32_t e = 0; e < m->edge_count; e++) ne += !(ehid && ehid[e]);
        for (uint32_t e = 0; e < m->loose_count; e++) ne += LOOSE_SHOWN(e);
        for (uint32_t t = 0; t < m->tri_count; t++) nt += !fhid[m->tri_face[t]];
        if (ne && device_buffer_min(r, ctx, &m->ov_vis_eidx, sizeof(uint32_t) * 2 * (VkDeviceSize)ne, VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) {
            uint32_t(*o)[2] = upload_alloc(r, ctx, m->ov_vis_eidx.buffer, 0, sizeof(uint32_t) * 2 * (VkDeviceSize)ne);
            uint32_t k = 0;
            for (uint32_t e = 0; o && e < m->edge_count; e++)
                if (!(ehid && ehid[e])) memcpy(o[k++], m->edges[e], sizeof o[0]);
            for (uint32_t e = 0; o && e < m->loose_count; e++)
                if (LOOSE_SHOWN(e)) memcpy(o[k++], m->loose[e], sizeof o[0]);
#undef LOOSE_SHOWN
            if (o) m->ov_vis_ecount = ne * 2;
        }
        if (nt && device_buffer_min(r, ctx, &m->ov_vis_tri, sizeof(uint32_t) * 3 * (VkDeviceSize)nt, VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) {
            uint32_t* o = upload_alloc(r, ctx, m->ov_vis_tri.buffer, 0, sizeof(uint32_t) * 3 * (VkDeviceSize)nt);
            for (uint32_t t = 0, k = 0; o && t < m->tri_count; t++)
                if (!fhid[m->tri_face[t]]) memcpy(o + 3 * (size_t)k++, m->rindices + (size_t)t * 3, sizeof(uint32_t) * 3);
            if (o) m->ov_vis_tri_count = nt * 3;
        }
    }
    // Seams, sharp, creased and bevel-weighted edges: the marked edges as indices (drawn over the edges in their colors)
    uint32_t seams = mesh_seam_count(m);
    m->ov_seam_count = 0;
    if (seams && device_buffer_min(r, ctx, &m->ov_seam, sizeof(uint32_t) * 2 * (VkDeviceSize)seams, VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) {
        uint32_t (*o)[2] = upload_alloc(r, ctx, m->ov_seam.buffer, 0, sizeof(uint32_t) * 2 * (VkDeviceSize)seams);
        uint32_t k = 0;
        for (uint32_t e = 0; o && e < m->edge_count && k < seams; e++)
            if (mesh_edge_seam(m, e) && !(ehid && ehid[e])) memcpy(o[k++], m->edges[e], sizeof o[0]);
        if (o) m->ov_seam_count = k * 2;
    }
    GpuBuffer* bufs[3] = { &m->ov_sharp, &m->ov_crease, &m->ov_bevel };
    uint32_t* counts[3] = { &m->ov_sharp_count, &m->ov_crease_count, &m->ov_bevel_count };
    for (int kind = 0; kind < 3; kind++) {
        *counts[kind] = 0;
        if ((kind == 0 && !m->eflag) || (kind == 1 && !m->ecrease) || (kind == 2 && !m->ebweight)) continue;
        uint32_t n = 0;
        for (uint32_t e = 0; e < m->edge_count; e++)
            n += kind == 0 ? (m->eflag[e] & MESH_EDGE_SHARP) != 0 : (kind == 1 ? m->ecrease[e] : m->ebweight[e]) > 0.0f;
        if (!n || !device_buffer_min(r, ctx, bufs[kind], sizeof(uint32_t) * 2 * (VkDeviceSize)n, VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
            continue;
        uint32_t (*o)[2] = upload_alloc(r, ctx, bufs[kind]->buffer, 0, sizeof(uint32_t) * 2 * (VkDeviceSize)n);
        uint32_t k = 0;
        for (uint32_t e = 0; o && e < m->edge_count && k < n; e++) {
            bool on = kind == 0 ? (m->eflag[e] & MESH_EDGE_SHARP) != 0 : (kind == 1 ? m->ecrease[e] : m->ebweight[e]) > 0.0f;
            if (on && !(ehid && ehid[e])) memcpy(o[k++], m->edges[e], sizeof o[0]);
        }
        if (o) *counts[kind] = k * 2;
    }
    prepare_cage_wire(r, ctx, m, ehid, fhid);
    free(ehid);
    free(fhid);
    m->overlay_mode = select_mode;
    m->overlay_dirty = false;
}

static void prepare_sculpt(Renderer* r, VkCtx* ctx, SculptSession* ss, const SculptSettings* set);

void renderer_prepare(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const EditOverlay* edit, int lines) {
    double t0 = tl_time_seconds();
    upload_begin(r, ctx);
    if (edit && edit->scene_world) { // before the frame's view set is written: it reads a new map this frame
        uint64_t key = 0;
        const StudioHdri* h = world_preview_hdri(s);
        const float* map = world_preview_sky_map(s, &key);
        rnd_set_scene_world(r, ctx, h, map, key, s->render.exposure);
    } else {
        rnd_set_scene_world(r, ctx, NULL, NULL, 0, 0.0f);
    }
    FogSettings fog; // Material Preview's height fog: the scene's, or the World's volume as one
    rnd_set_view_fog(r, edit && edit->material_preview && rt_fog_settings(s, &fog) ? &fog : NULL);
    renderer_overlay_frame(r, ctx);
    r->prepass_ms = 0.0;
    int mode = edit ? edit->mode : MODE_OBJECT;
    int edited = edit && mode == MODE_EDIT && edit->object >= 0 && edit->object < s->object_count ? edit->object : -1;
    SculptSession* sculpt = edit && mode == MODE_SCULPT && edit->object >= 0 && edit->object < s->object_count ? edit->sculpt : NULL;
    static int plog = -1, pframes;
    static double pms[4096]; static uint64_t pbytes[4096];
    if (plog < 0) plog = getenv("TLENDER_PREPARE_LOG") != NULL;
    static double pph[10]; // TLENDER_PREPARE_LOG: the parts of this function
    static int pdirty[4];
    double ppt = tl_time_seconds();
    if (plog) pph[8] += (ppt - t0) * 1000.0;
    for (int i = 0; i < s->object_count; i++) {
        double po_t = plog ? tl_time_seconds() : 0.0; uint64_t po_b = g_up_bytes;
        Object* o = &s->objects[i];
        if (!object_has_mesh(o)) continue;
        Mesh* m = &s->meshes[o->mesh];
        if (plog) { // what arrives to upload: the mesh, its deformed copy (whole or ranges)
            pdirty[0] += m->gpu_dirty, pdirty[1] += m->gpu_partial_dirty;
            if (m->deform_on && m->deformed) pdirty[2] += m->deformed->gpu_dirty, pdirty[3] += m->deformed->gpu_partial_dirty;
        }
        prepare_mesh(r, ctx, m);
        bool skinned = renderer_skinned(r, s, o);
        Mesh* dm = m;
        if (m->deform_on && m->deformed && o->visible && !skinned) {
            dm = (Mesh*)object_eval_mesh(s, o);
            prepare_mesh(r, ctx, dm);
        }
        // The edited mesh's overlay; the edges of selected meshes (of all of them in X-ray and wireframes)
        if (edited >= 0 && rnd_in_mode(s, edit, i) && o->type == OBJ_MESH) prepare_overlay(r, ctx, m, edit->select_mode);
        else if (o->visible && (((lines & RENDERER_LINES_SELECTED) && o->selected) || (lines & RENDERER_LINES_ALL)) && !skinned)
            prepare_lines(r, ctx, dm);
        if (plog && i < 4096) { pms[i] += (tl_time_seconds() - po_t) * 1000.0; pbytes[i] += g_up_bytes - po_b; }
    }
#define PPH(i) do { if (plog) { double n_ = tl_time_seconds(); pph[i] += (n_ - ppt) * 1000.0; ppt = n_; } } while (0)
    PPH(0);
    // Sculpt Mode: the session's leaves (the pools go when no session is drawn)
    if (sculpt) prepare_sculpt(r, ctx, sculpt, edit->sculpt_set);
    else if (r->sculpt_gpu) renderer_release_sculpt(r, ctx);
    if (r->textured_views) { // Texture / UV Grid: the UVs of the meshes drawn (draw_textured), uploaded with the frame's
        int ninst = 0;
        CollInstance* inst = scene_coll_instances(s, false, &ninst);
        for (int i = 0; i < s->object_count + ninst; i++) {
            const Object* o = &s->objects[i < s->object_count ? i : inst[i - s->object_count].object];
            if ((i < s->object_count && !o->visible) || !object_has_mesh(o)) continue;
            const Mesh* dm = renderer_skinned(r, s, o) ? &s->meshes[o->mesh] : object_eval_mesh(s, o);
            VkBuffer uvb;
            rnd_uv_buffer(r, ctx, dm, &s->meshes[o->mesh], true, &uvb);
        }
        free(inst);
    }
    PPH(1);
    rnd_mp_warm(r);
    PPH(2);
    if (edit) rnd_mp_prepare(r, ctx, s, edit->material_preview, edit->material_channels); // the materials' node programs (renderer_matpreview.c)
    PPH(3);
    splat_renderer_prepare(r->splats, r, ctx, s); // Gaussian splats: uploaded when they change
    gp_view_prepare(r->gpencil, r, ctx, cmd, s, edit ? edit->gp_live : NULL, edit && edit->gp_onion); // Grease Pencil
    PPH(4);
    upload_flush(r, cmd);
    PPH(5);
    hair_gpu_prepare(r, ctx, cmd, s); // after the skinning (it reads the skinned positions) and the uploads
    PPH(6);
    vol_render_prepare(r->volumes, ctx, cmd, s, edit && edit->material_preview);
    grass_gpu_prepare(r->grass, ctx, cmd, s); // the grass fields' roots, parameters and grids
    crowd_gpu_prepare(r->crowd, ctx, cmd, s); // the crowds' pose caches that changed
    rain_gpu_prepare(r->rain, ctx, cmd, s); // the rain's height map and drips
    PPH(7);
    if (r->texgpu && edit && edit->texpaint && mode == MODE_TEXTURE_PAINT) texgpu_prepare(r->texgpu, cmd, (int)ctx->frame, s, edit->texpaint);
    r->prepare_ms = (tl_time_seconds() - t0) * 1000.0;
    if (plog) pph[9] += r->prepare_ms;
    if (plog && ++pframes >= 60) { // the 8 slowest objects over 60 frames
        printf("[prepare] partes (ms/quadro): laço %.2f, sculpt/uv %.2f, mp_warm %.2f, mp_prepare %.2f, splat %.2f, flush %.2f, "
               "hair %.2f, vol/grama/multidão/chuva %.2f, antes %.2f, total %.2f\n", pph[0] / 60, pph[1] / 60, pph[2] / 60, pph[3] / 60, pph[4] / 60,
               pph[5] / 60, pph[6] / 60, pph[7] / 60, pph[8] / 60, pph[9] / 60);
        pph[9] = 0.0;
        printf("[prepare] sujas por quadro: malha %.1f cheia + %.1f parcial, deformada %.1f cheia + %.1f parcial; %.0f MB enviados desde o início\n",
               pdirty[0] / 60.0, pdirty[1] / 60.0, pdirty[2] / 60.0, pdirty[3] / 60.0, (double)g_up_bytes / (1024.0 * 1024.0));
        memset(pdirty, 0, sizeof pdirty);
        memset(pph, 0, sizeof pph);
        printf("[prepare] 60 quadros:\n");
        for (int k = 0; k < 8; k++) {
            int best = -1;
            for (int i = 0; i < s->object_count && i < 4096; i++) if (pms[i] > 0.0 && (best < 0 || pms[i] > pms[best])) best = i;
            if (best < 0) break;
            const Object* o = &s->objects[best];
            const Mesh* m = object_has_mesh(o) ? &s->meshes[o->mesh] : NULL;
            printf("  %-32s %.2f ms/quadro, %.0f KB/quadro, skin=%d deform_on=%d deformed=%d verts=%d\n", o->name, pms[best] / 60.0, pbytes[best] / 60.0 / 1024.0,
                   renderer_skinned(r, s, o), m ? m->deform_on : -1, m ? m->deformed != NULL : -1, m ? m->vert_count : 0);
            pms[best] = 0.0;
        }
        memset(pms, 0, sizeof pms); memset(pbytes, 0, sizeof pbytes); pframes = 0; fflush(stdout);
    }
}

void rnd_line_push(VkCommandBuffer cmd, VkPipelineLayout layout, mat4 mvp, const float color[4], const float cam_fade[4],
                      bool pull_forward, bool ortho, float point_size) {
    LinePush p;
    memset(&p, 0, sizeof p);
    memcpy(p.mvp, mvp.m, sizeof p.mvp);
    memcpy(p.color, color, sizeof p.color);
    if (cam_fade) memcpy(p.cam_fade, cam_fade, sizeof p.cam_fade);
    if (pull_forward) {
        p.params[0] = ortho ? 0.0f : 0.002f;  // 0.2% of the distance to the camera
        p.params[1] = ortho ? 0.00001f : 0.0f; // ~4 cm with the +-2000 m orthographic depth range
    }
    p.params[2] = point_size;
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
}

// The Retopology overlay's model matrix: the object scaled about the eye (perspective) or moved toward it (orthographic)
// by `offset` at its origin: the same pixels on screen, nearer in depth.
static mat4 retopo_pull(const View3D* v, mat4 model, float offset) {
    if (offset <= 0.0f) return model;
    if (v->ortho) return mat4_mul(mat4_translate(v3_scale(v->forward, -offset)), model);
    vec3 o = v3(model.m[12], model.m[13], model.m[14]);
    float d = v3_len(v3_sub(o, v->eye));
    float k = d > 1e-6f ? clampf(1.0f - offset / d, 0.5f, 1.0f) : 1.0f;
    mat4 t = mat4_mul(mat4_translate(v->eye), mat4_mul(mat4_scale(v3(k, k, k)), mat4_translate(v3_scale(v->eye, -1.0f))));
    return mat4_mul(t, model);
}

// Mesh-pipeline push constants for a model matrix: MVP, normal matrix, key light and color.
void rnd_mesh_push(VkCommandBuffer cmd, VkPipelineLayout layout, const View3D* v, mat4 model, vec3 light, const float* color) {
    mat4 mvp = mat4_mul(v->viewproj, model), inv;
    if (!mat4_inverse(model, &inv)) inv = mat4_identity();
    MeshPush p;
    memcpy(p.mvp, mvp.m, sizeof p.mvp);
    // Normal matrix = transpose(inverse(model)): its columns are the rows of the inverse.
    float* cols[3] = { p.n0, p.n1, p.n2 };
    for (int c = 0; c < 3; c++) {
        cols[c][0] = inv.m[0 * 4 + c];
        cols[c][1] = inv.m[1 * 4 + c];
        cols[c][2] = inv.m[2 * 4 + c];
    }
    p.n0[3] = light.x;
    p.n1[3] = light.y;
    p.n2[3] = light.z;
    p.color[0] = color[0];
    p.color[1] = color[1];
    p.color[2] = color[2];
    p.color[3] = mat4_det3(model) < 0.0f ? -1.0f : 1.0f;
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
}

// --- Sculpt Mode: the session's leaves ---
// Every leaf's vertices and indices live in one vertex pool and one index pool (ranges from a first-fit allocator):
// thousands of leaves would otherwise be thousands of device allocations. A leaf is uploaded when its draw serial
// changed (a dab moved it), its lists when their serial changed (dyntopo, face sets, hiding); the overlays (mask, face
// sets) are written into the vertices, so changing them uploads everything once.
typedef struct SculptVertex {
    float pos[3];
    float nrm[3];
    uint8_t col[4];   // face set tint, mask * opacity
    uint8_t extra[4]; // flat
} SculptVertex;

typedef struct SgRange {
    uint32_t off, len;
} SgRange;

typedef struct SgPool {
    GpuBuffer buf;
    uint32_t cap, top; // in elements; [top, cap) is free
    SgRange* free;     // sorted by offset, coalesced
    uint32_t nfree, free_cap;
} SgPool;

typedef struct SculptGpu {
    SgPool v, i;
    const SculptSession* ss;
    uint32_t tree_id;
    uint64_t overlay_key;
    uint32_t* work; // leaves to upload this frame
    uint32_t work_cap;
} SculptGpu;

static bool sg_alloc(SgPool* p, uint32_t len, uint32_t* off) {
    for (uint32_t k = 0; k < p->nfree; k++) {
        if (p->free[k].len < len) continue;
        *off = p->free[k].off;
        p->free[k].off += len;
        p->free[k].len -= len;
        if (!p->free[k].len) {
            p->nfree--;
            memmove(&p->free[k], &p->free[k + 1], sizeof *p->free * (p->nfree - k));
        }
        return true;
    }
    if (p->top + len > p->cap) return false;
    *off = p->top;
    p->top += len;
    return true;
}

static void sg_free(SgPool* p, uint32_t off, uint32_t len) {
    if (!len) return;
    if (off + len == p->top) { // back to the free end, and the free range just before it too
        p->top = off;
        if (p->nfree && p->free[p->nfree - 1].off + p->free[p->nfree - 1].len == p->top) p->top = p->free[--p->nfree].off;
        return;
    }
    uint32_t k = 0;
    while (k < p->nfree && p->free[k].off < off) k++;
    if (k > 0 && p->free[k - 1].off + p->free[k - 1].len == off) { // joins the previous one (and maybe the next)
        p->free[k - 1].len += len;
        if (k < p->nfree && p->free[k - 1].off + p->free[k - 1].len == p->free[k].off) {
            p->free[k - 1].len += p->free[k].len;
            p->nfree--;
            memmove(&p->free[k], &p->free[k + 1], sizeof *p->free * (p->nfree - k));
        }
        return;
    }
    if (k < p->nfree && off + len == p->free[k].off) {
        p->free[k].off = off;
        p->free[k].len += len;
        return;
    }
    if (p->nfree + 1 > p->free_cap) {
        uint32_t cap = p->free_cap ? p->free_cap * 2 : 64;
        SgRange* f = realloc(p->free, sizeof *f * cap);
        if (!f) return; // the range is lost until the pool starts over
        p->free = f;
        p->free_cap = cap;
    }
    memmove(&p->free[k + 1], &p->free[k], sizeof *p->free * (p->nfree - k));
    p->free[k] = (SgRange){ off, len };
    p->nfree++;
}

static void sg_reset(SgPool* p) {
    p->top = 0;
    p->nfree = 0;
}

static void sculpt_gpu_destroy(Renderer* r, VkCtx* ctx) { // at shutdown (no frame in flight)
    SculptGpu* g = r->sculpt_gpu;
    if (!g) return;
    gpu_buffer_destroy(ctx, &g->v.buf);
    gpu_buffer_destroy(ctx, &g->i.buf);
    free(g->v.free);
    free(g->i.free);
    free(g->work);
    free(g);
    r->sculpt_gpu = NULL;
}

void renderer_release_sculpt(Renderer* r, VkCtx* ctx) {
    SculptGpu* g = r->sculpt_gpu;
    if (!g) return;
    rnd_defer_destroy(r, ctx, &g->v.buf);
    rnd_defer_destroy(r, ctx, &g->i.buf);
    free(g->v.free);
    free(g->i.free);
    free(g->work);
    free(g);
    r->sculpt_gpu = NULL;
}

static uint32_t sg_slack(uint32_t n) {
    return n + n / 4 + 64; // dyntopo grows leaves a little at a time
}

// Pools large enough for every leaf (their ranges assigned again by the caller: everything uploads this frame)
static bool sg_grow(Renderer* r, VkCtx* ctx, SculptGpu* g, SculptSession* ss) {
    uint64_t nv = 0, ni = 0;
    for (int k = 0; k < ss->node_count; k++) {
        SculptNode* n = &ss->nodes[k];
        n->gpu_vcap = n->gpu_icap = n->gpu_icount = 0;
        n->gpu_draw = n->gpu_list = 0;
        if (n->child >= 0) continue;
        nv += sg_slack(n->dvert_count);
        ni += sg_slack(n->didx_count);
    }
    nv += nv / 2 + 4096;
    ni += ni / 2 + 4096;
    if (g->v.cap && nv < (uint64_t)g->v.cap * 2) nv = (uint64_t)g->v.cap * 2;
    if (g->i.cap && ni < (uint64_t)g->i.cap * 2) ni = (uint64_t)g->i.cap * 2;
    if (nv * sizeof(SculptVertex) > ((uint64_t)3 << 30) || ni * 4 > ((uint64_t)3 << 30)) return false;
    rnd_defer_destroy(r, ctx, &g->v.buf);
    rnd_defer_destroy(r, ctx, &g->i.buf);
    g->v.cap = g->i.cap = 0;
    sg_reset(&g->v);
    sg_reset(&g->i);
    if (!gpu_buffer_create_device(ctx, &g->v.buf, nv * sizeof(SculptVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
        !gpu_buffer_create_device(ctx, &g->i.buf, ni * 4, VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
        return false;
    g->v.cap = (uint32_t)nv;
    g->i.cap = (uint32_t)ni;
    return true;
}

typedef struct SculptFillJob {
    SculptSession* ss;
    const uint32_t* work;
    void** vdst;
    void** idst;
    bool show_mask, show_fsets, show_color;
    float mask_opacity, fset_opacity;
} SculptFillJob;

static void sculpt_fill_leaf(void* arg, int c) {
    SculptFillJob* j = arg;
    const SculptSession* ss = j->ss;
    const SculptNode* n = &ss->nodes[j->work[c]];
    const Mesh* m = ss->m;
    const float* mask = j->show_mask ? sculpt_mask(m) : NULL;
    const float* pp = j->show_color ? sculpt_polypaint_colors(m) : NULL; // I31 Polypaint
    SculptVertex* out = j->vdst[c];
    if (out) {
        uint32_t last_w = UINT32_MAX;
        uint8_t tint[3] = { 255, 255, 255 };
        for (uint32_t k = 0; k < n->dvert_count; k++) {
            uint32_t v = n->dverts[k], w = n->dcolor[k];
            SculptVertex* o = &out[k];
            o->pos[0] = m->co[v].x, o->pos[1] = m->co[v].y, o->pos[2] = m->co[v].z;
            o->nrm[0] = ss->vnor[v].x, o->nrm[1] = ss->vnor[v].y, o->nrm[2] = ss->vnor[v].z;
            if ((w & 0xffffffu) != last_w) {
                last_w = w & 0xffffffu;
                for (int ch = 0; ch < 3; ch++) {
                    float t = j->show_fsets ? (float)((w >> (8 * ch)) & 255u) / 255.0f : 1.0f;
                    t = 1.0f + (t - 1.0f) * j->fset_opacity;
                    tint[ch] = (uint8_t)(t * 255.0f + 0.5f);
                }
            }
            o->col[0] = tint[0], o->col[1] = tint[1], o->col[2] = tint[2];
            if (pp) // the painted color (linear) times the face set's tint, shown in display space
                for (int ch = 0; ch < 3; ch++) {
                    float x = pp[(size_t)v * 4 + ch];
                    x = x <= 0.0f ? 0.0f : x >= 1.0f ? 1.0f : (x <= 0.0031308f ? 12.92f * x : 1.055f * powf(x, 1.0f / 2.4f) - 0.055f);
                    o->col[ch] = (uint8_t)(tint[ch] * x + 0.5f);
                }
            float a = mask ? mask[v] * j->mask_opacity : 0.0f;
            o->col[3] = (uint8_t)((a < 0.0f ? 0.0f : a > 1.0f ? 1.0f : a) * 255.0f + 0.5f);
            o->extra[0] = (w >> 24) & 1u ? 255 : 0;
            o->extra[1] = o->extra[2] = o->extra[3] = 0;
        }
    }
    if (j->idst[c]) memcpy(j->idst[c], n->didx, sizeof(uint32_t) * n->didx_count);
}

static void sculpt_lists_job(void* arg, int c) {
    SculptFillJob* j = arg;
    sculpt_node_draw_lists(j->ss, (int)j->work[c]);
}

static void prepare_sculpt(Renderer* r, VkCtx* ctx, SculptSession* ss, const SculptSettings* set) {
    SculptGpu* g = r->sculpt_gpu;
    if (!g) g = r->sculpt_gpu = calloc(1, sizeof *g);
    if (!g) return;
    bool show_mask = set ? set->show_mask : true, show_fsets = set ? set->show_fsets : true;
    float mo = set ? set->mask_opacity : 0.75f, fo = set ? set->fset_opacity : 1.0f;
    uint64_t okey = (uint64_t)show_mask | (uint64_t)show_fsets << 1 | (uint64_t)(uint32_t)(mo * 1000.0f) << 2 |
                    (uint64_t)(uint32_t)(fo * 1000.0f) << 22 | (uint64_t)(set && set->show_color) << 42;
    bool all = false;
    if (g->ss != ss || g->tree_id != ss->tree_id) { // a new tree: the pools start over
        g->ss = ss;
        g->tree_id = ss->tree_id;
        sg_reset(&g->v);
        sg_reset(&g->i);
        for (int k = 0; k < ss->node_count; k++) {
            SculptNode* n = &ss->nodes[k];
            n->gpu_vcap = n->gpu_icap = n->gpu_icount = 0;
            n->gpu_draw = n->gpu_list = 0;
        }
    }
    if (okey != g->overlay_key) {
        g->overlay_key = okey;
        all = true;
    }
    if ((uint32_t)ss->node_count > g->work_cap) {
        uint32_t cap = (uint32_t)ss->node_count * 2;
        uint32_t* w = realloc(g->work, sizeof *w * cap);
        if (!w) return;
        g->work = w;
        g->work_cap = cap;
    }
    // 1. the draw lists that changed (in parallel); inner nodes give their ranges back (dyntopo split them)
    uint32_t nw = 0;
    for (int k = 0; k < ss->node_count; k++) {
        SculptNode* n = &ss->nodes[k];
        if (n->child >= 0) {
            if (n->gpu_vcap) sg_free(&g->v, n->gpu_voff, n->gpu_vcap);
            if (n->gpu_icap) sg_free(&g->i, n->gpu_ioff, n->gpu_icap);
            n->gpu_vcap = n->gpu_icap = n->gpu_icount = 0;
            continue;
        }
        if (n->dlists != n->list_serial) g->work[nw++] = (uint32_t)k;
    }
    SculptFillJob job = { ss, g->work, NULL, NULL, show_mask, show_fsets, set && set->show_color, mo, fo };
    if (nw > 1) tl_parallel_for((int)nw, sculpt_lists_job, &job);
    else if (nw) sculpt_lists_job(&job, 0);
    // 2. ranges for the leaves to upload
    nw = 0;
    bool grow = false;
    for (int k = 0; k < ss->node_count && !grow; k++) {
        SculptNode* n = &ss->nodes[k];
        if (n->child >= 0) continue;
        bool lists = n->gpu_list != n->dlists;
        if (!lists && !all && n->gpu_draw == n->draw_serial) continue;
        if (n->gpu_vcap < n->dvert_count || n->gpu_icap < n->didx_count || !n->gpu_vcap) {
            if (n->gpu_vcap) sg_free(&g->v, n->gpu_voff, n->gpu_vcap);
            if (n->gpu_icap) sg_free(&g->i, n->gpu_ioff, n->gpu_icap);
            n->gpu_vcap = n->gpu_icap = n->gpu_icount = 0;
            n->gpu_list = 0;
            uint32_t vc = sg_slack(n->dvert_count), ic = sg_slack(n->didx_count);
            if (!sg_alloc(&g->v, vc, &n->gpu_voff)) {
                grow = true;
                break;
            }
            if (!sg_alloc(&g->i, ic, &n->gpu_ioff)) {
                sg_free(&g->v, n->gpu_voff, vc);
                grow = true;
                break;
            }
            n->gpu_vcap = vc;
            n->gpu_icap = ic;
        }
        g->work[nw++] = (uint32_t)k;
    }
    if (grow) {
        if (!sg_grow(r, ctx, g, ss)) return;
        nw = 0;
        for (int k = 0; k < ss->node_count; k++) {
            SculptNode* n = &ss->nodes[k];
            if (n->child >= 0) continue;
            uint32_t vc = sg_slack(n->dvert_count), ic = sg_slack(n->didx_count);
            if (!sg_alloc(&g->v, vc, &n->gpu_voff) || !sg_alloc(&g->i, ic, &n->gpu_ioff)) return;
            n->gpu_vcap = vc;
            n->gpu_icap = ic;
            g->work[nw++] = (uint32_t)k;
        }
    }
    if (!nw) return;
    // 3. staging memory for each (serially: the ring), then filled in parallel
    void** dst = malloc(sizeof *dst * nw * 2);
    if (!dst) return;
    job.work = g->work;
    job.vdst = dst;
    job.idst = dst + nw;
    for (uint32_t w = 0; w < nw; w++) {
        SculptNode* n = &ss->nodes[g->work[w]];
        bool lists = n->gpu_list != n->dlists;
        dst[w] = n->dvert_count ? upload_alloc(r, ctx, g->v.buf.buffer, sizeof(SculptVertex) * (VkDeviceSize)n->gpu_voff,
                                               sizeof(SculptVertex) * (VkDeviceSize)n->dvert_count)
                                : NULL;
        dst[nw + w] = lists && n->didx_count ? upload_alloc(r, ctx, g->i.buf.buffer, 4 * (VkDeviceSize)n->gpu_ioff,
                                                            4 * (VkDeviceSize)n->didx_count)
                                             : NULL;
        if ((n->dvert_count && !dst[w]) || (lists && n->didx_count && !dst[nw + w])) {
            dst[w] = dst[nw + w] = NULL; // no memory: tried again next frame
            n->gpu_draw = 0;
            continue;
        }
        n->gpu_draw = n->draw_serial;
        if (lists) {
            n->gpu_list = n->dlists;
            n->gpu_icount = n->didx_count;
        }
    }
    if (nw > 1) tl_parallel_for((int)nw, sculpt_fill_leaf, &job);
    else sculpt_fill_leaf(&job, 0);
    free(dst);
}

// The sculpted object: its leaves from the pools (one bind, a draw per leaf with what it uploaded), in the view's
// shading (sculpt_shade.frag, set 0 bound) or, without it, mesh.frag's light. The caller binds its pipeline again.
const SculptSession* rnd_sculpt_of(const Scene* s, const EditOverlay* edit, int index) {
    if (!edit || edit->mode != MODE_SCULPT || !edit->sculpt || index != edit->object || index < 0 || index >= s->object_count)
        return NULL;
    return edit->sculpt;
}

bool rnd_sculpt_leaves(Renderer* r, VkCommandBuffer cmd, const SculptSession* ss) {
    SculptGpu* g = r->sculpt_gpu;
    if (!ss || !g || g->ss != ss || !g->v.buf.buffer || !g->i.buf.buffer) return false;
    VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &g->v.buf.buffer, &zero);
    vkCmdBindIndexBuffer(cmd, g->i.buf.buffer, 0, VK_INDEX_TYPE_UINT32);
    for (int k = 0; k < ss->node_count; k++) {
        const SculptNode* n = &ss->nodes[k];
        if (n->child >= 0 || !n->gpu_icount || !n->gpu_vcap) continue;
        vkCmdDrawIndexed(cmd, n->gpu_icount, 1, n->gpu_ioff, (int32_t)n->gpu_voff, 0);
    }
    return true;
}

static void draw_sculpt(Renderer* r, VkCommandBuffer cmd, const View3D* v, const Object* o, const SculptSession* ss,
                        bool xray, const float* rgb, float metallic, float roughness, vec3 light) {
    SculptGpu* g = r->sculpt_gpu;
    if (!g || g->ss != ss || !g->v.buf.buffer || !g->i.buf.buffer) return;
    if (r->ov) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->sculpt_shade[v->shade.backface_culling ? 1 : 0][xray ? 1 : 0]);
        rnd_shade_push(cmd, r->shade_layout, v, object_matrix(o), rgb, metallic, roughness, 0);
    } else {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, xray ? r->sculpt_xray_pipeline : r->sculpt_pipeline);
        rnd_mesh_push(cmd, r->layout, v, object_matrix(o), light, rgb);
    }
    rnd_sculpt_leaves(r, cmd, ss);
}

// Weight Paint colors of the drawn mesh: its render vertices (one per face corner, in loop order) with the color of
// the corner's vertex weight in the active group. Rebuilt when the shape, the weights or the active group change.
static void sync_weight_colors(Renderer* r, VkCtx* ctx, Mesh* m, const Mesh* drawn) {
    uint64_t key = 1469598103934665603ull;
    uint64_t parts[5] = { (uint64_t)(uintptr_t)drawn, drawn->revision, m->weight_revision, (uint64_t)m->vgroup_active,
                          (uint64_t)m->vgroup_count };
    for (int i = 0; i < 5; i++) key = (key ^ parts[i]) * 1099511628211ull;
    if (m->wp_vbo.buffer && m->wp_key == key) return;
    rnd_defer_destroy(r, ctx, &m->wp_vbo);
    uint32_t n = drawn->rvert_count;
    float* buf = malloc(sizeof(float) * 9 * (n ? n : 1));
    if (!buf) return;
    const float* w = m->vgroup_active >= 0 && m->vgroup_active < m->vgroup_count ? m->vgroups[m->vgroup_active].w : NULL;
    for (uint32_t i = 0; i < n; i++) {
        const MeshVertex* rv = &drawn->rverts[i];
        uint32_t vert = i < drawn->loop_count ? drawn->loops[i] : 0;
        float rgb[3];
        wpaint_weight_color(w && vert < m->vert_count ? w[vert] : 0.0f, rgb);
        float* o = buf + (size_t)i * 9;
        memcpy(o, rv->pos, sizeof rv->pos);
        memcpy(o + 3, rv->nrm, sizeof rv->nrm);
        memcpy(o + 6, rgb, sizeof rgb);
    }
    gpu_buffer_create(ctx, &m->wp_vbo, buf, sizeof(float) * 9 * n, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    free(buf);
    m->wp_key = key;
}

// Solid > Color > Attribute: the drawn mesh's render vertices with the corner values of the mesh's first color
// attribute (mesh_attr.h; of the drawn mesh or its base mesh, the one written last), in the Weight Paint buffer (one
// mesh rarely shows both at once; the key tells them apart). False without a color attribute (drawn white).
static bool sync_attribute_colors(Renderer* r, VkCtx* ctx, Mesh* m, const Mesh* drawn) {
    const Mesh* owner = drawn;
    const MeshAttr* a = mesh_attr_first_color(drawn);
    const MeshAttr* b = m != drawn && m->vert_count == drawn->vert_count && m->loop_count == drawn->loop_count
                            ? mesh_attr_first_color(m) : NULL;
    if (b && (!a || b->revision > a->revision)) a = b, owner = m;
    if (!a || drawn->loop_count == 0) return false;
    uint64_t key = 7809847782465536322ull; // not a Weight Paint key: the buffer is remade when the view switches
    uint64_t parts[5] = { (uint64_t)(uintptr_t)drawn, drawn->revision, (uint64_t)(uintptr_t)a, a->revision,
                          (uint64_t)drawn->rvert_count };
    for (int i = 0; i < 5; i++) key = (key ^ parts[i]) * 1099511628211ull;
    if (m->wp_vbo.buffer && m->wp_key == key) return true;
    rnd_defer_destroy(r, ctx, &m->wp_vbo);
    uint32_t n = drawn->rvert_count;
    float* buf = malloc(sizeof(float) * 9 * (n ? n : 1));
    if (!buf) return false;
    for (uint32_t i = 0; i < n; i++) { // render vertex i = loop i (white past the loops)
        const MeshVertex* rv = &drawn->rverts[i];
        float* o = buf + (size_t)i * 9;
        memcpy(o, rv->pos, sizeof rv->pos);
        memcpy(o + 3, rv->nrm, sizeof rv->nrm);
        o[6] = o[7] = o[8] = 1.0f;
    }
    for (uint32_t f = 0; f < drawn->face_count; f++)
        for (uint32_t l = drawn->face_start[f]; l < drawn->face_start[f] + drawn->face_size[f] && l < n; l++) {
            float c[4];
            mesh_attr_corner_value(owner, a, f, l, c);
            memcpy(buf + (size_t)l * 9 + 6, c, sizeof(float) * 3);
        }
    gpu_buffer_create(ctx, &m->wp_vbo, buf, sizeof(float) * 9 * n, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    free(buf);
    m->wp_key = key;
    return m->wp_vbo.buffer != VK_NULL_HANDLE;
}

// Texture / UV Grid shading of one mesh object (and Material Preview with images): each material slot's triangles with
// its texture (the image, the UV grid, or white tinted by the slot's color), lit by the view (set 0 bound). pbr: the
// slots' metallic and roughness too. False when the buffers could not be made (drawn plain instead).
static bool draw_textured(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const Scene* s, const View3D* v, const Object* o,
                          VkBuffer vb, const Mesh* dm, mat4 model, bool xray, bool pbr) {
    // Binding 0: the drawn vertices (the GPU skinning's, or the mesh's own buffer: positions and normals); binding 1:
    // the UVs of the render vertices (renderer_prepare makes them while a textured view is shown; Material Preview
    // shares them), so a deformed mesh moves without rebuilding anything. The triangles grouped by material slot.
    if (!r->viewtex.white || !vb) return false;
    VkBuffer uvb, sib;
    const uint32_t *slot_first, *slot_count;
    if (!rnd_uv_buffer(r, ctx, dm, &s->meshes[o->mesh], false, &uvb) || !rnd_slot_ranges(r, ctx, dm, &sib, &slot_first, &slot_count))
        return false;
    VkBuffer bufs[2] = { vb, uvb };
    VkDeviceSize offs[2] = { 0, 0 };
    vkCmdBindVertexBuffers(cmd, 0, 2, bufs, offs);
    vkCmdBindIndexBuffer(cmd, sib, 0, VK_INDEX_TYPE_UINT32);
    int bound = -1; // 0: the plain pipeline, 1: UDIM
    int color_mode = pbr ? SOLID_COLOR_TEXTURE : v->solid_color;
    for (int k = 0; k < TL_MAX_SLOTS; k++) {
        if (!slot_count[k]) continue;
        ViewTexSlot ts = viewtex_slot(s, o, k, color_mode);
        ViewTex* t = ts.grid ? viewtex_grid(&r->viewtex, ctx) : (ts.image ? viewtex_image(&r->viewtex, ctx, ts.image) : NULL);
        float color[3] = { ts.color[0], ts.color[1], ts.color[2] };
        if (!t) {
            t = r->viewtex.white;
            if (ts.grid || ts.image) { // no texture made (too large, out of memory): magenta, like a missing image
                color[0] = color[2] = 1.0f;
                color[1] = 0.0f;
            }
        }
        float metallic = 0.0f, roughness = 0.5f;
        if (pbr || v->shade.specular) {
            float unused[3];
            overlay_object_color(s, o, k, SOLID_COLOR_MATERIAL, &v->shade, unused, &metallic, &roughness);
        }
        int udim = t->layers ? 1 : 0;
        VkPipelineLayout layout = udim ? r->tex_udim_layout : r->tex_layout;
        if (bound != udim) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                              udim ? (xray ? r->tex_udim_xray_pipeline : r->tex_udim_pipeline)
                                   : (xray ? r->tex_xray_pipeline : r->tex_pipeline));
            bound = udim;
        }
        int flags = 0; // the image's alpha (Solid > Texture's TexAlpha; Material Preview's fallback dithers it)
        if (ts.alpha && t != r->viewtex.white) {
            int mode = pbr ? TEX_ALPHA_DITHER : v->shade.tex_alpha;
            int cut = (int)(v->shade.tex_alpha_cutoff * 255.0f + 0.5f);
            if (mode == TEX_ALPHA_CLIP) flags = DF_ALPHA_CLIP | (cut < 0 ? 0 : cut > 255 ? 255 : cut) << 8;
            else if (mode == TEX_ALPHA_DITHER) flags = DF_ALPHA_DITHER;
        }
        rnd_shade_push(cmd, layout, v, model, color, metallic, roughness, flags);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1, &t->set, 0, NULL);
        vkCmdDrawIndexed(cmd, slot_count[k], 1, slot_first[k], 0, 0);
    }
    return true;
}

// --- Custom bone shapes and loose edges ---

// The GPU geometry of a mesh drawn as a custom bone shape (or a visible mesh with loose edges): its triangles with flat
// normals and its edges, loose ones first, then those on one face (or more than two), then those between two faces.
// For the outline of a solid shape the face planes and the two faces of each inner edge stay on the CPU.
typedef struct ShapeGeo {
    const Mesh* mesh;
    uint64_t key, used;   // what it was built from; the last frame it was drawn
    GpuBuffer solid, wire;
    uint32_t solid_count;
    uint32_t loose_count, border_count, inner_count; // edges in wire, in that order
    uint32_t (*inner)[2]; // faces of each inner edge
    LineVertex* inner_line; // and its two ends
    float (*plane)[4];    // face planes: normal, distance
} ShapeGeo;

static uint64_t shape_geo_key(const Mesh* m) {
    uint64_t h = 1469598103934665603ull;
    uint64_t parts[5] = { m->revision, m->vert_count, m->face_count, m->loose_count, m->edge_count };
    for (int i = 0; i < 5; i++) h = (h ^ parts[i]) * 1099511628211ull;
    // Small meshes (shapes are): their positions too, which Edit Mode moves without a rebuild
    if (m->vert_count <= 65536) {
        const uint8_t* p = (const uint8_t*)m->co;
        for (size_t i = 0; i < sizeof *m->co * m->vert_count; i++) h = (h ^ p[i]) * 1099511628211ull;
        for (uint32_t e = 0; e < m->loose_count; e++) h = (h ^ ((uint64_t)m->loose[e][0] << 32 | m->loose[e][1])) * 1099511628211ull;
    }
    return h;
}

static void shape_geo_free(Renderer* r, VkCtx* ctx, ShapeGeo* g) {
    rnd_defer_destroy(r, ctx, &g->solid);
    rnd_defer_destroy(r, ctx, &g->wire);
    free(g->inner);
    free(g->inner_line);
    free(g->plane);
    memset(g, 0, sizeof *g);
}

static bool shape_geo_build(Renderer* r, VkCtx* ctx, ShapeGeo* g, const Mesh* m) {
    shape_geo_free(r, ctx, g);
    g->mesh = m;
    g->key = shape_geo_key(m);
    uint32_t tris = 0;
    for (uint32_t f = 0; f < m->face_count; f++) tris += m->face_size[f] > 2 ? m->face_size[f] - 2 : 0;
    // Faces of each edge (from the loops; the edges come from the same faces)
    uint32_t* loop_edge = m->loop_count ? mesh_loop_edges(m) : NULL;
    uint32_t(*ef)[3] = calloc(m->edge_count ? m->edge_count : 1, sizeof *ef); // count, face 0, face 1
    MeshVertex* sv = malloc(sizeof *sv * 3 * (tris ? tris : 1));
    LineVertex* lv = malloc(sizeof *lv * 2 * ((size_t)m->edge_count + m->loose_count + 1));
    g->plane = malloc(sizeof *g->plane * (m->face_count ? m->face_count : 1));
    g->inner = malloc(sizeof *g->inner * (m->edge_count ? m->edge_count : 1));
    bool ok = ef && sv && lv && g->plane && g->inner && (loop_edge || !m->loop_count);
    uint32_t nt = 0, nl = 0;
    for (uint32_t f = 0; ok && f < m->face_count; f++) {
        uint32_t st = m->face_start[f], n = m->face_size[f];
        vec3 nrm = mesh_face_normal(m, f), p0 = m->co[m->loops[st]];
        g->plane[f][0] = nrm.x;
        g->plane[f][1] = nrm.y;
        g->plane[f][2] = nrm.z;
        g->plane[f][3] = v3_dot(nrm, p0);
        for (uint32_t i = 1; i + 1 < n; i++) {
            uint32_t c[3] = { m->loops[st], m->loops[st + i], m->loops[st + i + 1] };
            for (int k = 0; k < 3; k++) {
                vec3 p = m->co[c[k]];
                sv[nt++] = (MeshVertex){ { p.x, p.y, p.z }, { nrm.x, nrm.y, nrm.z } };
            }
        }
        for (uint32_t l = st; l < st + n; l++) {
            uint32_t e = loop_edge[l];
            if (e >= m->edge_count) continue;
            if (ef[e][0] < 2) ef[e][1 + ef[e][0]] = f;
            ef[e][0]++;
        }
    }
    for (int pass = 0; ok && pass < 3; pass++) {
        uint32_t count = pass == 0 ? m->loose_count : m->edge_count, start = nl;
        for (uint32_t e = 0; e < count; e++) {
            const uint32_t* v = pass == 0 ? m->loose[e] : m->edges[e];
            if (pass > 0 && (ef[e][0] == 2) != (pass == 2)) continue;
            if (v[0] >= m->vert_count || v[1] >= m->vert_count) continue;
            for (int k = 0; k < 2; k++) {
                vec3 p = m->co[v[k]];
                lv[nl++] = (LineVertex){ { p.x, p.y, p.z }, { 1, 1, 1, 1 } };
            }
            if (pass == 2) {
                g->inner[g->inner_count][0] = ef[e][1];
                g->inner[g->inner_count++][1] = ef[e][2];
            }
        }
        if (pass == 0) g->loose_count = (nl - start) / 2;
        if (pass == 1) g->border_count = (nl - start) / 2;
    }
    if (ok && nt) ok = gpu_buffer_create(ctx, &g->solid, sv, sizeof *sv * nt, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    if (ok && nl) ok = gpu_buffer_create(ctx, &g->wire, lv, sizeof *lv * nl, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    if (ok && g->inner_count) {
        g->inner_line = malloc(sizeof *g->inner_line * 2 * g->inner_count);
        if (g->inner_line) memcpy(g->inner_line, lv + 2 * (g->loose_count + g->border_count), sizeof *lv * 2 * g->inner_count);
    }
    g->solid_count = ok ? nt : 0;
    free(loop_edge);
    free(ef);
    free(sv);
    free(lv);
    if (!ok) {
        shape_geo_free(r, ctx, g);
        g->mesh = m;
        g->key = shape_geo_key(m); // not retried every frame
    }
    return ok;
}

// The geometry of mesh m, built or rebuilt when it changed. NULL without memory.
static ShapeGeo* shape_geo_get(Renderer* r, VkCtx* ctx, const Mesh* m) {
    ShapeGeo* g = NULL;
    for (int i = 0; i < r->shape_geo_count && !g; i++)
        if (r->shape_geo[i].mesh == m) g = &r->shape_geo[i];
    if (!g) {
        if (r->shape_geo_count == r->shape_geo_cap) {
            int cap = r->shape_geo_cap ? r->shape_geo_cap * 2 : 16;
            ShapeGeo* p = realloc(r->shape_geo, sizeof *p * (size_t)cap);
            if (!p) return NULL;
            r->shape_geo = p;
            r->shape_geo_cap = cap;
        }
        g = &r->shape_geo[r->shape_geo_count++];
        memset(g, 0, sizeof *g);
        g->key = ~shape_geo_key(m);
    }
    if (g->key != shape_geo_key(m)) shape_geo_build(r, ctx, g, m);
    g->used = ctx->frame_number;
    return g;
}

// Drops the geometry of meshes no longer drawn (the mesh may be gone: only its pointer is kept).
static void shape_geo_collect(Renderer* r, VkCtx* ctx, bool all) {
    int keep = 0;
    for (int i = 0; i < r->shape_geo_count; i++) {
        if (all || ctx->frame_number > r->shape_geo[i].used + 120) shape_geo_free(r, ctx, &r->shape_geo[i]);
        else r->shape_geo[keep++] = r->shape_geo[i];
    }
    r->shape_geo_count = keep;
}

// Lines written into this frame's host-visible line buffer (B-Bone shapes, outlines): a mapped range for need
// vertices, then frame_lines_end with how many were written gives the first one. NULL when it can't.
static LineVertex* frame_lines_begin(Renderer* r, VkCtx* ctx, uint32_t need) {
    if (r->bbone_lines_frame != ctx->frame_number) {
        r->bbone_lines_frame = ctx->frame_number;
        r->bbone_lines_used = 0;
    }
    GpuBuffer* buf = &r->bbone_lines[ctx->frame];
    VkDeviceSize vs = sizeof(LineVertex);
    if (buf->size < (r->bbone_lines_used + need) * vs) {
        rnd_defer_destroy(r, ctx, buf); // earlier draws of this frame keep the old one until it is collected
        uint32_t cap = (r->bbone_lines_used + need) * 2 > 8192 ? (r->bbone_lines_used + need) * 2 : 8192;
        r->bbone_lines_used = 0;
        if (!gpu_buffer_create(ctx, buf, NULL, cap * vs, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) return NULL;
    }
    LineVertex* out = NULL;
    if (vkMapMemory(ctx->device, buf->memory, r->bbone_lines_used * vs, (need ? need : 1) * vs, 0, (void**)&out) != VK_SUCCESS)
        return NULL;
    return out;
}

static uint32_t frame_lines_end(Renderer* r, VkCtx* ctx, uint32_t written) {
    vkUnmapMemory(ctx->device, r->bbone_lines[ctx->frame].memory);
    uint32_t first = r->bbone_lines_used;
    r->bbone_lines_used += written;
    return first;
}


// World-space lines or triangles with a color per vertex, through this frame's line buffer (renderer_camera.c).
void rnd_draw_world_verts(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const View3D* v, const LineVertex* verts,
                          uint32_t n, bool triangles, float line_width) {
    if (!n) return;
    LineVertex* out = frame_lines_begin(r, ctx, n);
    if (!out) return;
    memcpy(out, verts, sizeof *verts * n);
    uint32_t first = frame_lines_end(r, ctx, n);
    VkDeviceSize zero = 0;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, triangles ? r->world_tri_pipeline : r->line_pipeline);
    static const float white[4] = { 1, 1, 1, 1 };
    rnd_line_push(cmd, r->layout, v->viewproj, white, NULL, false, v->ortho, 0.0f);
    if (!triangles) vkCmdSetLineWidth(cmd, line_width);
    vkCmdBindVertexBuffers(cmd, 0, 1, &r->bbone_lines[ctx->frame].buffer, &zero);
    vkCmdDraw(cmd, n, 1, first, 0);
    if (!triangles) vkCmdSetLineWidth(cmd, 1.0f);
}

// The outline of a solid shape from the eye: the inner edges between a face turned to it and one turned away, into
// this frame's line buffer. world: shape space to world. Returns the vertex count (first in *first).
static uint32_t shape_silhouette(Renderer* r, VkCtx* ctx, const View3D* v, const ShapeGeo* g, mat4 world, uint32_t* first) {
    if (!g->inner_count || !g->inner_line) return 0;
    mat4 inv;
    if (!mat4_inverse(world, &inv)) return 0;
    // Plane sides don't change under the affine map: test the eye (or the view direction) in shape space
    vec3 eye = v->ortho ? mat4_mul_dir(inv, v3_scale(v->forward, -1.0f)) : mat4_mul_point(inv, v->eye);
    float w = v->ortho ? 0.0f : 1.0f;
    LineVertex* out = frame_lines_begin(r, ctx, g->inner_count * 2);
    if (!out) return 0;
    uint32_t n = 0;
    for (uint32_t e = 0; e < g->inner_count; e++) {
        const float* p0 = g->plane[g->inner[e][0]];
        const float* p1 = g->plane[g->inner[e][1]];
        float s0 = p0[0] * eye.x + p0[1] * eye.y + p0[2] * eye.z - w * p0[3];
        float s1 = p1[0] * eye.x + p1[1] * eye.y + p1[2] * eye.z - w * p1[3];
        if ((s0 > 0.0f) == (s1 > 0.0f)) continue;
        out[n++] = g->inner_line[e * 2];
        out[n++] = g->inner_line[e * 2 + 1];
    }
    *first = frame_lines_end(r, ctx, n);
    return n;
}

// Bone colors (Blender's default theme): solid gray in Object Mode, the Pose Mode blues, the Edit Mode oranges.
static const float BONE_SOLID[4] = { 0.70f, 0.70f, 0.70f, 1.0f };
#define BONE_POSE g_theme_vp.bone_pose
#define BONE_POSE_ACTIVE g_theme_vp.bone_active
static const float BONE_EDIT[4] = { 1.0f, 0.63f, 0.0f, 1.0f };
static const float BONE_EDIT_ACTIVE[4] = { 1.0f, 0.85f, 0.45f, 1.0f };
static const float RELATION_LINE[4] = { 0.0f, 0.0f, 0.0f, 0.55f };

typedef enum BoneDrawMode { BONES_OBJECT = 0, BONES_POSE, BONES_EDIT } BoneDrawMode;

static void mix3(const float* a, const float* b, float t, float* out) {
    for (int i = 0; i < 3; i++) out[i] = a[i] + (b[i] - a[i]) * t;
    out[3] = 1.0f;
}

// B-Bone display: the box matrix of every segment of a bone (one box for a plain bone), from its base matrix (the
// object's times the bone's rest or pose). Returns how many.
static int bbone_boxes(const Armature* a, int b, bool rest, mat4 base, mat4* out) {
    const Bone* bone = &a->bones[b];
    const mat4* d = armature_bbone_display(a, b, rest);
    float len = bone->length > 1e-6f ? bone->length : 1e-6f;
    if (!d) {
        out[0] = mat4_mul(base, mat4_scale(v3(bone->bbone_x, len, bone->bbone_z)));
        return 1;
    }
    mat4 size = mat4_scale(v3(bone->bbone_x, 1.0f, bone->bbone_z));
    for (int s = 0; s < bone->bbone_segments; s++) out[s] = mat4_mul(base, mat4_mul(d[s], size));
    return bone->bbone_segments;
}

// The control shape of a B-Bone bent along its pose curve (bone space, after its offsets: local), written into this
// frame's line buffer. Returns the first vertex (count in *count), -1 when it can't.
static int bent_shape(Renderer* r, VkCtx* ctx, const Armature* a, int b, mat4 local, uint32_t* count) {
    const Bone* bone = &a->bones[b];
    vec3 pts[TL_BONE_SHAPE_MAX_POINTS];
    int lines = bone_shape_lines(bone->shape, pts, TL_BONE_SHAPE_MAX_POINTS);
    for (int i = 0; i < lines * 2; i++) pts[i] = mat4_mul_point(local, pts[i]);
    float len = bone->length > 1e-6f ? bone->length : 1e-6f;
    // Each line split into pieces of at most half a segment along the bone, so it follows the curve.
    uint32_t need = 0;
    for (int i = 0; i < lines; i++)
        need += 2u * (1u + (uint32_t)(fabsf(pts[i * 2 + 1].y - pts[i * 2].y) / len * (float)bone->bbone_segments * 2.0f));
    LineVertex* out = frame_lines_begin(r, ctx, need);
    if (!out) return -1;
    uint32_t n = 0;
    for (int i = 0; i < lines; i++) {
        vec3 p0 = pts[i * 2], p1 = pts[i * 2 + 1];
        int k = 1 + (int)(fabsf(p1.y - p0.y) / len * (float)bone->bbone_segments * 2.0f);
        vec3 prev = armature_bbone_bend_point(a, b, p0, false);
        for (int j = 1; j <= k; j++) {
            vec3 q = armature_bbone_bend_point(a, b, v3_add(p0, v3_scale(v3_sub(p1, p0), (float)j / (float)k)), false);
            push_line(out, &n, prev, q, COLOR_WHITE);
            prev = q;
        }
    }
    *count = n;
    return (int)frame_lines_end(r, ctx, n);
}

// The custom shape object of each bone of a (r->shape_obj), NULL when no bone has one or shapes are not shown.
static const int* armature_shape_objects(Renderer* r, const Scene* s, const Armature* a, bool edit) {
    if (!bone_shapes_shown(a, edit) || !s) return NULL;
    if (a->bone_count > r->shape_obj_cap) {
        int* p = realloc(r->shape_obj, sizeof *p * (size_t)a->bone_count);
        if (!p) return NULL;
        r->shape_obj = p;
        r->shape_obj_cap = a->bone_count;
    }
    return bone_shape_resolve(s, a, r->shape_obj) ? r->shape_obj : NULL;
}

// Line width of a bone's shape: its Wire Width (Blender 4.2+), within what every device draws.
static float shape_line_width(const VkCtx* ctx, const Bone* bone, float base) {
    if (!ctx->wide_lines) return 1.0f;
    float w = base * (bone->shape_wire_width > 0.0f ? bone->shape_wire_width : 1.0f);
    return w < 1.0f ? 1.0f : (w > 7.5f ? 7.5f : w);
}

// A custom shape object in place of bone b: an empty's axes, or a mesh's faces (pass 0, unless Wireframe) and its lines
// (pass 1: every edge with Wireframe, else the loose and border edges plus the outline seen from the eye).
static void draw_shape_object(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const Scene* s, const View3D* v, mat4 obj,
                              const Armature* a, int b, const Object* shape, int pass, const float* wire,
                              const float* solid, vec3 light, float base_width) {
    VkDeviceSize zero = 0;
    const Bone* bone = &a->bones[b];
    mat4 sw = mat4_mul(obj, bone_shape_matrix(a, b));
    float lw = shape_line_width(ctx, bone, base_width);
    if (shape->type == OBJ_EMPTY) {
        if (pass == 0) return;
        float sz = shape->empty_size > 0.0f ? shape->empty_size : 1.0f;
        vkCmdSetLineWidth(cmd, lw);
        rnd_line_push(cmd, r->layout, mat4_mul(v->viewproj, mat4_mul(sw, mat4_scale(v3(sz, sz, sz)))), wire, NULL, true, v->ortho, 0.0f);
        vkCmdBindVertexBuffers(cmd, 0, 1, &r->empty_axes.buffer, &zero);
        vkCmdDraw(cmd, r->empty_axes_count, 1, 0, 0);
        return;
    }
    ShapeGeo* g = shape_geo_get(r, ctx, &s->meshes[shape->mesh]);
    if (!g) return;
    bool faces = !bone->shape_wireframe && g->solid_count;
    if (pass == 0) {
        if (!faces) return;
        rnd_mesh_push(cmd, r->layout, v, sw, light, solid);
        vkCmdBindVertexBuffers(cmd, 0, 1, &g->solid.buffer, &zero);
        vkCmdDraw(cmd, g->solid_count, 1, 0, 0);
        return;
    }
    vkCmdSetLineWidth(cmd, lw);
    rnd_line_push(cmd, r->layout, mat4_mul(v->viewproj, sw), wire, NULL, true, v->ortho, 0.0f);
    uint32_t n = g->loose_count + g->border_count + (faces ? 0 : g->inner_count);
    if (n && g->wire.buffer) {
        vkCmdBindVertexBuffers(cmd, 0, 1, &g->wire.buffer, &zero);
        vkCmdDraw(cmd, n * 2, 1, 0, 0);
    }
    uint32_t first = 0, count = faces ? shape_silhouette(r, ctx, v, g, sw, &first) : 0;
    if (count) {
        vkCmdBindVertexBuffers(cmd, 0, 1, &r->bbone_lines[ctx->frame].buffer, &zero);
        vkCmdDraw(cmd, count, 1, first, 0);
    }
}

// One armature: an octahedron (or stick) per visible bone with spheres at the joints, colored by the mode; a bone
// with a custom shape draws that instead (Pose and Object Mode).
static void draw_armature(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const Scene* s, const View3D* v, const Object* o,
                          const Armature* a, BoneDrawMode mode, const float* object_col, vec3 light) {
    VkDeviceSize zero = 0;
    mat4 obj = object_matrix(o);
    bool edit = mode == BONES_EDIT, stick = a->display == ARM_STICK, boxes = a->display == ARM_BBONE;
    float wide = ctx->wide_lines ? 2.0f : 1.0f;
    mat4 box[TL_BBONE_MAX_SEGMENTS];
    const int* shape_obj = armature_shape_objects(r, s, a, edit);
    for (int pass = 0; pass < 2; pass++) { // solids first (one pipeline), then the wires
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass == 0 ? r->mesh_pipeline : r->line_pipeline);
        for (int b = 0; b < a->bone_count; b++) {
            const Bone* bone = &a->bones[b];
            if (!armature_bone_visible(a, b)) continue;
            float len = bone->length > 1e-6f ? bone->length : 1e-6f;
            mat4 bm = mat4_mul(obj, edit ? bone->rest : bone->pose);
            mat4 model = mat4_mul(bm, mat4_scale(v3(len, len, len)));
            bool active = b == a->active, sel = bone->select;
            // Bone colors (Blender 4's): a set or custom normal / selected / active wires; the pose bone's outside Edit
            // Mode, the bone's in it (where the selection keeps the Edit Mode oranges).
            float cn[4] = { 0, 0, 0, 1 }, cs[4] = { 0, 0, 0, 1 }, ca[4] = { 0, 0, 0, 1 };
            bool themed = bone_display_colors(bone, !edit, cn, cs, ca) && (mode != BONES_OBJECT || v->bone_colors_object);
            // The selection stands out (22/11/2026, the user's: a selected control was hard to tell from the others): a
            // set's selected / active wire lightened toward white (a set's own selected color is close to its normal
            // one), and the selected wires drawn thicker (sel_w) in Pose and Edit Mode
            bool picked = sel && mode != BONES_OBJECT;
            static const float k_white[3] = { 1.0f, 1.0f, 1.0f };
            if (themed && mode == BONES_POSE) {
                mix3(cs, k_white, 0.35f, cs);
                mix3(ca, k_white, 0.5f, ca);
            }
            float sel_w = picked && ctx->wide_lines ? 2.0f : 1.0f;
            const float* wire = COLOR_GIZMO;
            if (mode == BONES_OBJECT) wire = themed && !o->selected ? cn : object_col;
            else if (mode == BONES_POSE && themed) wire = sel ? (active ? ca : cs) : cn;
            else if (mode == BONES_POSE && sel) wire = active ? BONE_POSE_ACTIVE : BONE_POSE;
            else if (mode == BONES_EDIT && sel) wire = active ? BONE_EDIT_ACTIVE : BONE_EDIT;
            else if (mode == BONES_EDIT && themed) wire = cn;
            float solid[4];
            memcpy(solid, BONE_SOLID, sizeof solid);
            if (themed && !edit) mix3(BONE_SOLID, sel ? cs : cn, picked ? 0.75f : 0.55f, solid);
            else if (mode == BONES_POSE && sel) mix3(BONE_SOLID, active ? BONE_POSE_ACTIVE : BONE_POSE, 0.6f, solid);
            // A custom shape object stands in for the bone
            int so = shape_obj ? shape_obj[b] : -1;
            if (so >= 0) {
                draw_shape_object(r, ctx, cmd, s, v, obj, a, b, &s->objects[so], pass, wire, solid, light, 2.0f * sel_w);
                continue;
            }
            // A built-in control shape replaces the bone when "Shape Only" is on.
            bool shaped = !edit && a->show_shapes && bone->shape > BSHAPE_BONE && bone->shape < BSHAPE_COUNT;
            if (pass == 1 && shaped && r->bone_shapes.buffer) {
                mat4 sm = mat4_mul(obj, bone_shape_matrix(a, b));
                vkCmdSetLineWidth(cmd, shape_line_width(ctx, bone, picked ? 2.5f * wide : wide));
                const float* scol = themed || mode != BONES_OBJECT ? wire : object_col;
                uint32_t bent_count = 0;
                int bent = bone->bbone_offset >= 0 && !bone->shape_xform[0]
                               ? bent_shape(r, ctx, a, b, bone_shape_local(bone), &bent_count) : -1;
                if (bent >= 0) { // a B-Bone: the shape follows its curve
                    rnd_line_push(cmd, r->layout, mat4_mul(v->viewproj, bm), scol, NULL, true, v->ortho, 0.0f);
                    vkCmdBindVertexBuffers(cmd, 0, 1, &r->bbone_lines[ctx->frame].buffer, &zero);
                    vkCmdDraw(cmd, bent_count, 1, (uint32_t)bent, 0);
                } else {
                    rnd_line_push(cmd, r->layout, mat4_mul(v->viewproj, sm), scol, NULL, true, v->ortho, 0.0f);
                    vkCmdBindVertexBuffers(cmd, 0, 1, &r->bone_shapes.buffer, &zero);
                    vkCmdDraw(cmd, r->bone_shape_count[bone->shape], 1, r->bone_shape_first[bone->shape], 0);
                }
            }
            if (shaped && bone->shape_wire) continue;
            if (boxes) { // B-Bone display: a box per segment, bent with the bone (Edit Mode: the rest shape)
                int nbox = bbone_boxes(a, b, edit, bm, box);
                if (pass == 0) {
                    vkCmdBindVertexBuffers(cmd, 0, 1, &r->bbone_box_solid.buffer, &zero);
                    for (int k = 0; k < nbox; k++) {
                        rnd_mesh_push(cmd, r->layout, v, box[k], light, solid);
                        vkCmdDraw(cmd, 36, 1, 0, 0);
                    }
                    if (edit) // the joints, to pick and move
                        for (int k = 0; k < 2; k++) {
                            if (k == 0 && bone->connected && bone->parent >= 0) continue;
                            bool jsel = k == 0 ? bone->select_head : bone->select_tail;
                            float jr = len * 0.03f;
                            vec3 at = mat4_mul_point(bm, v3(0, k == 0 ? 0.0f : len, 0));
                            rnd_mesh_push(cmd, r->layout, v, mat4_mul(mat4_translate(at), mat4_scale(v3(jr, jr, jr))), light,
                                      jsel ? BONE_EDIT : BONE_SOLID);
                            vkCmdBindVertexBuffers(cmd, 0, 1, &r->joint_solid.buffer, &zero);
                            vkCmdDraw(cmd, r->joint_solid_count, 1, 0, 0);
                            vkCmdBindVertexBuffers(cmd, 0, 1, &r->bbone_box_solid.buffer, &zero);
                        }
                } else {
                    vkCmdSetLineWidth(cmd, picked ? 1.5f * wide : sel || mode == BONES_OBJECT ? wide : 1.0f);
                    vkCmdBindVertexBuffers(cmd, 0, 1, &r->bbone_box_wire.buffer, &zero);
                    for (int k = 0; k < nbox; k++) {
                        rnd_line_push(cmd, r->layout, mat4_mul(v->viewproj, box[k]), wire, NULL, true, v->ortho, 0.0f);
                        vkCmdDraw(cmd, 24, 1, 0, 0);
                    }
                }
                continue;
            }
            if (pass == 0) {
                if (!stick) {
                    rnd_mesh_push(cmd, r->layout, v, model, light, solid);
                    vkCmdBindVertexBuffers(cmd, 0, 1, &r->bone_solid.buffer, &zero);
                    vkCmdDraw(cmd, r->bone_solid_count, 1, 0, 0);
                }
                // Joints: spheres a twentieth of the bone long; in Edit Mode the selected ones are orange.
                float jr = len * (stick ? 0.04f : 0.05f);
                for (int k = 0; k < 2; k++) {
                    if (k == 0 && bone->connected && bone->parent >= 0) continue; // the parent's tail is drawn
                    bool jsel = edit && (k == 0 ? bone->select_head : bone->select_tail);
                    const float* jc = jsel ? BONE_EDIT : (mode == BONES_POSE && sel ? solid : BONE_SOLID);
                    vec3 at = mat4_mul_point(bm, v3(0, k == 0 ? 0.0f : len, 0));
                    mat4 jm = mat4_mul(mat4_translate(at), mat4_scale(v3(jr, jr, jr)));
                    rnd_mesh_push(cmd, r->layout, v, jm, light, jc);
                    vkCmdBindVertexBuffers(cmd, 0, 1, &r->joint_solid.buffer, &zero);
                    vkCmdDraw(cmd, r->joint_solid_count, 1, 0, 0);
                }
            } else {
                vkCmdSetLineWidth(cmd, stick ? (ctx->wide_lines ? (picked ? 5.0f : 3.0f) : 1.0f)
                                             : (picked ? 1.5f * wide : mode == BONES_OBJECT ? wide : 1.0f));
                rnd_line_push(cmd, r->layout, mat4_mul(v->viewproj, model), stick && !sel && mode != BONES_OBJECT ? BONE_SOLID : wire,
                          NULL, true, v->ortho, 0.0f);
                vkCmdBindVertexBuffers(cmd, 0, 1, stick ? &r->unit_line.buffer : &r->bone_wire.buffer, &zero);
                vkCmdDraw(cmd, stick ? 2 : r->bone_wire_count, 1, 0, 0);
            }
        }
    }
    vkCmdSetLineWidth(cmd, 1.0f);
}

// The wires of the armature being posed or edited, faint and through everything: bones inside a mesh stay visible
// (and so easy to click) without In Front. Bones drawn as their shape are left out.
static void draw_armature_ghost(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const Scene* s, const View3D* v,
                                const Object* o, const Armature* a, BoneDrawMode mode) {
    VkDeviceSize zero = 0;
    mat4 obj = object_matrix(o);
    bool edit = mode == BONES_EDIT, stick = a->display == ARM_STICK;
    const int* shape_obj = armature_shape_objects(r, s, a, edit);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->line_ghost_pipeline);
    vkCmdSetLineWidth(cmd, 1.0f);
    vkCmdBindVertexBuffers(cmd, 0, 1, stick ? &r->unit_line.buffer : &r->bone_wire.buffer, &zero);
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bone = &a->bones[b];
        if (!armature_bone_visible(a, b)) continue;
        if (!edit && a->show_shapes && bone->shape > BSHAPE_BONE && bone->shape_wire) continue; // its shape stands in
        if (shape_obj && shape_obj[b] >= 0) continue;
        float len = bone->length > 1e-6f ? bone->length : 1e-6f;
        mat4 model = mat4_mul(mat4_mul(obj, edit ? bone->rest : bone->pose), mat4_scale(v3(len, len, len)));
        float col[4] = { 0.85f, 0.85f, 0.85f, 0.28f };
        const float* sel = edit ? BONE_EDIT : BONE_POSE;
        if (bone->select) {
            memcpy(col, sel, sizeof(float) * 3);
            col[3] = 0.6f;
        }
        vkCmdSetLineWidth(cmd, bone->select && ctx->wide_lines ? 2.0f : 1.0f);
        if (a->display == ARM_BBONE) { // the segment boxes
            mat4 box[TL_BBONE_MAX_SEGMENTS];
            int nbox = bbone_boxes(a, b, edit, mat4_mul(obj, edit ? bone->rest : bone->pose), box);
            vkCmdBindVertexBuffers(cmd, 0, 1, &r->bbone_box_wire.buffer, &zero);
            for (int k = 0; k < nbox; k++) {
                rnd_line_push(cmd, r->layout, mat4_mul(v->viewproj, box[k]), col, NULL, false, v->ortho, 0.0f);
                vkCmdDraw(cmd, 24, 1, 0, 0);
            }
            vkCmdBindVertexBuffers(cmd, 0, 1, stick ? &r->unit_line.buffer : &r->bone_wire.buffer, &zero);
            continue;
        }
        rnd_line_push(cmd, r->layout, mat4_mul(v->viewproj, model), col, NULL, false, v->ortho, 0.0f);
        vkCmdDraw(cmd, stick ? 2 : r->bone_wire_count, 1, 0, 0);
    }
    vkCmdSetLineWidth(cmd, 1.0f);
}

// Bones over the meshes (View3D.bones_over): the armature drawn first without depth test at a low alpha, then
// normally, so the parts hidden by meshes show faded. draw_armature binds r->mesh_pipeline / r->line_pipeline, so
// they stand in for the see-through ones during this call.
static void draw_armature_through(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const Scene* s, const View3D* v,
                                  const Object* o, const Armature* a, BoneDrawMode mode, const float* object_col,
                                  vec3 light) {
    float alpha = v->bones_over_alpha < 0.0f ? 0.0f : (v->bones_over_alpha > 1.0f ? 1.0f : v->bones_over_alpha);
    if (alpha <= 0.0f) return;
    VkPipeline keep_mesh = r->mesh_pipeline, keep_line = r->line_pipeline;
    r->mesh_pipeline = r->mesh_through_pipeline;
    r->line_pipeline = r->line_through_pipeline;
    float blend[4] = { 0.0f, 0.0f, 0.0f, alpha };
    vkCmdSetBlendConstants(cmd, blend);
    draw_armature(r, ctx, cmd, s, v, o, a, mode, object_col, light);
    r->mesh_pipeline = keep_mesh;
    r->line_pipeline = keep_line;
}

// A quad of the background color over what is drawn (Fade Geometry in Pose Mode, Fade Inactive in Edit Mode): the
// meshes blend toward the background, which leaves the plain background unchanged.
static void draw_fade_geometry(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, float alpha) {
    if (!r->screen_quad.buffer) return;
    float col[4] = { ctx->clear_color[0], ctx->clear_color[1], ctx->clear_color[2], alpha };
    VkDeviceSize zero = 0;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->overlay_tri_pipeline);
    rnd_line_push(cmd, r->layout, mat4_identity(), col, NULL, false, false, 0.0f);
    vkCmdBindVertexBuffers(cmd, 0, 1, &r->screen_quad.buffer, &zero);
    vkCmdDraw(cmd, 6, 1, 0, 0);
}

// The view draws the object with textures (Texture / UV Grid, Material Preview with images): from its CPU copy.
static bool view_textured(const Renderer* r, const Scene* s, const View3D* v, const Object* o) {
    if (v->shading == VP_SOLID) return solid_color_textured(v->solid_color);
    // Material Preview: the materials' node programs read their images (renderer_matpreview.c); without them, the images
    return v->shading == VP_MATERIAL && !r->mp && overlay_object_has_image(s, o);
}

// The object is drawn from the GPU skinning in this view (not the painted mesh). Texture / UV Grid views too: they
// read the skinned vertices with the UVs of their own buffer (draw_textured).
static bool view_skinned(const Renderer* r, const Scene* s, const View3D* v, const Object* o, bool painted) {
    (void)v;
    return !painted && renderer_skinned(r, s, o);
}

// What the view shows of a mesh now (ViewProxy): its proxy while animating, when it is deformed.
static int view_proxy(const View3D* v, const EditOverlay* e, const Mesh* m, bool painted) {
    return e && e->animating && m->deform_on && !painted ? v->anim_proxy : PROXY_OFF;
}

bool rnd_object_solid(Renderer* r, const Scene* s, const View3D* v, const EditOverlay* edit, int index) {
    (void)r;
    const Object* o = &s->objects[index];
    if (!o->visible || !object_has_mesh(o) || o->display_type != DISPLAY_SOLID) return false;
    if (v && v->shading == VP_MATERIAL && object_volume_only(s, o)) return false; // ray marched (renderer_volume.c)
    int mode = edit ? edit->mode : MODE_OBJECT;
    bool painted = (mode == MODE_WEIGHT_PAINT || mode == MODE_VERTEX_PAINT) && edit && index == edit->object;
    return view_proxy(v, edit, &s->meshes[o->mesh], painted) == PROXY_OFF;
}

bool rnd_mesh_buffers(Renderer* r, const Scene* s, const View3D* v, const Object* o, bool painted, VkBuffer* vb,
                      VkBuffer* ib, uint32_t* count, const Mesh** drawn) {
    if (!object_has_mesh(o)) return false;
    bool skinned = view_skinned(r, s, v, o, painted);
    const Mesh* dm = skinned ? &s->meshes[o->mesh] : object_eval_mesh(s, o);
    VkBuffer b = skinned ? skin_gpu_vertices(dm->skin) : dm->vbo.buffer;
    if (!b || !dm->ibo.buffer || dm->rindex_count == 0) return false;
    *vb = b;
    *ib = dm->ibo.buffer;
    *count = dm->rindex_count;
    if (o->in_edit && dm == &s->meshes[o->mesh] && dm->ov_hidden) { // Edit Mode: the hidden faces stay out
        if (!dm->ov_vis_tri_count || !dm->ov_vis_tri.buffer) return false;
        *ib = dm->ov_vis_tri.buffer;
        *count = dm->ov_vis_tri_count;
    }
    if (drawn) *drawn = dm;
    return true;
}

// Frustum culling (scenes of many separate meshes): the object's mesh as drawn is out of the view (its bounds,
// mat4_box_outside_clip). A mesh skinned on the GPU is never culled: its bounds are the rest pose's. TLENDER_NO_CULL=1
// turns it off (to compare).
bool rnd_object_culled(Renderer* r, const Scene* s, const View3D* v, const Object* o, const Mesh* dm, mat4 mvp, bool painted) {
    static int off = -1;
    if (off < 0) off = getenv("TLENDER_NO_CULL") != NULL;
    if (off || !dm || !dm->vert_count || view_skinned(r, s, v, o, painted)) return false;
    bool culled = mat4_box_outside_clip(mvp, dm->bmin, dm->bmax); // math3d.h
    r->culled += culled;
    return culled;
}

void rnd_shade_push(VkCommandBuffer cmd, VkPipelineLayout layout, const View3D* v, mat4 model, const float* color,
                    float metallic, float roughness, int flags) {
    mat4 mvp = mat4_mul(v->viewproj, model), inv;
    if (!mat4_inverse(model, &inv)) inv = mat4_identity();
    MeshPush p;
    memcpy(p.mvp, mvp.m, sizeof p.mvp);
    float* cols[3] = { p.n0, p.n1, p.n2 };
    for (int c = 0; c < 3; c++) {
        cols[c][0] = inv.m[0 * 4 + c];
        cols[c][1] = inv.m[1 * 4 + c];
        cols[c][2] = inv.m[2 * 4 + c];
    }
    p.n0[3] = metallic;
    p.n1[3] = roughness;
    p.n2[3] = (float)flags;
    p.color[0] = color[0];
    p.color[1] = color[1];
    p.color[2] = color[2];
    p.color[3] = mat4_det3(model) < 0.0f ? -1.0f : 1.0f;
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
}

// The reduced proxy of a skinned mesh: its triangles (built once per revision of the mesh) over the skinned positions,
// flat shaded. False when it has none (the full mesh is drawn).
static bool draw_proxy(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const View3D* v, const Object* o, Mesh* m,
                       vec3 light) {
    if (m->proxy_rev != m->revision) {
        rnd_defer_destroy(r, ctx, &m->proxy_ibo);
        uint32_t n = 0, target = m->tri_count / 8 > 2000 ? m->tri_count / 8 : 2000;
        uint32_t* idx = skin_proxy_triangles(m, target, &n);
        m->proxy_count = 0;
        m->proxy_rev = m->revision;
        if (idx && gpu_buffer_create(ctx, &m->proxy_ibo, idx, sizeof(uint32_t) * n, VK_BUFFER_USAGE_INDEX_BUFFER_BIT))
            m->proxy_count = n;
        free(idx);
    }
    VkBuffer vb = skin_gpu_positions(m->skin);
    if (!m->proxy_count || !m->proxy_ibo.buffer || !vb) return false;
    VkDeviceSize zero = 0;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->proxy_pipeline);
    rnd_mesh_push(cmd, r->layout, v, object_matrix(o), light, o->color);
    vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &zero);
    vkCmdBindIndexBuffer(cmd, m->proxy_ibo.buffer, 0, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(cmd, m->proxy_count, 1, 0, 0, 0);
    return true;
}

// Mesh picking: the region of the control bone under the mouse, tinted on every picked mesh. Each mesh keeps one
// index buffer with its triangles grouped by control bone, so a bone's region is a range of it.
static void draw_pick_highlight(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v,
                                const EditOverlay* e, vec3 light) {
    static const float HIGHLIGHT[3] = { 0.31f, 0.78f, 1.0f }; // the Pose Mode selection blue
    VkDeviceSize zero = 0;
    bool bound = false;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->visible || o->type != OBJ_MESH || o->mesh < 0) continue;
        const uint32_t* idx = NULL;
        uint32_t n = 0, first = 0, count = 0;
        uint64_t key = 0;
        if (!meshpick_highlight(e->pick, i, e->pick_bone, &idx, &n, &key, &first, &count) || !count) continue;
        Mesh* m = &s->meshes[o->mesh];
        if (view_proxy(v, e, m, false) != PROXY_OFF) continue; // the proxy has other triangles
        bool skinned = view_skinned(r, s, v, o, false);
        const Mesh* dm = skinned ? m : object_eval_mesh(s, o);
        VkBuffer vb = skinned ? skin_gpu_vertices(m->skin) : dm->vbo.buffer;
        if (!vb || dm->rindex_count != n) continue;
        if (!m->pick_ibo.buffer || m->pick_ibo_key != key) {
            rnd_defer_destroy(r, ctx, &m->pick_ibo);
            gpu_buffer_create(ctx, &m->pick_ibo, idx, sizeof(uint32_t) * n, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
            m->pick_ibo_key = key;
        }
        if (!m->pick_ibo.buffer) continue;
        if (!bound) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->mesh_tint_pipeline);
            float blend[4] = { 0.0f, 0.0f, 0.0f, 0.45f };
            vkCmdSetBlendConstants(cmd, blend);
            bound = true;
        }
        rnd_mesh_push(cmd, r->layout, v, object_matrix(o), light, HIGHLIGHT);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &zero);
        vkCmdBindIndexBuffer(cmd, m->pick_ibo.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, count, 1, first, 0, 0);
    }
}

// Texture Paint: the region a dragged asset would go onto (texdrop.h), tinted on the painted surface. One index buffer
// kept for the region (rebuilt when its key changes; a region is a few thousand to millions of indices).
static void draw_texdrop_highlight(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const View3D* v, Object* o, const Mesh* m,
                                   const TexGpuView* tv, vec3 light) {
    static const float TINT[3] = { 1.0f, 0.62f, 0.18f }; // Substance's orange of a drop target
    if (!s_texdrop_ibo.buffer || s_texdrop_key != tv->hl_key) {
        rnd_defer_destroy(r, ctx, &s_texdrop_ibo);
        gpu_buffer_create(ctx, &s_texdrop_ibo, tv->hl_idx, sizeof(uint32_t) * tv->hl_count, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        s_texdrop_key = tv->hl_key;
    }
    if (!s_texdrop_ibo.buffer) return;
    VkDeviceSize zero = 0;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->mesh_tint_pipeline);
    float blend[4] = { 0.0f, 0.0f, 0.0f, 0.42f };
    vkCmdSetBlendConstants(cmd, blend);
    rnd_mesh_push(cmd, r->layout, v, object_matrix(o), light, TINT);
    vkCmdBindVertexBuffers(cmd, 0, 1, &m->vbo.buffer, &zero);
    vkCmdBindIndexBuffer(cmd, s_texdrop_ibo.buffer, 0, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(cmd, tv->hl_count, 1, 0, 0, 0);
}

// --- Edit Mode of a curve (Blender's overlay: the evaluated wire, handles colored by type, the NURBS / Poly control
// polygon, the points, optional normals) ---

static const float CURVE_WIRE[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
static const float CURVE_NORMAL[4] = { 0.133f, 0.867f, 0.867f, 1.0f };
static const float CURVE_ULINE[2][4] = { { 0.565f, 0.565f, 0.0f, 1.0f }, { 0.941f, 1.0f, 0.251f, 1.0f } };
// handle colors by CurveHandleType, unselected and selected (Blender's default theme)
static const float CURVE_HANDLE_COL[CV_HANDLE_COUNT][2][4] = {
    { { 0.0f, 0.0f, 0.0f, 1.0f }, { 0.35f, 0.35f, 0.35f, 1.0f } },        // free
    { { 0.565f, 0.565f, 0.0f, 1.0f }, { 0.941f, 1.0f, 0.251f, 1.0f } },   // auto
    { { 0.251f, 0.565f, 0.188f, 1.0f }, { 0.251f, 0.753f, 0.188f, 1.0f } }, // vector
    { { 0.502f, 0.188f, 0.376f, 1.0f }, { 0.941f, 0.565f, 0.627f, 1.0f } }, // aligned
    { { 0.6f, 0.251f, 0.188f, 1.0f }, { 0.941f, 0.686f, 0.565f, 1.0f } },  // auto clamped
};
static const float CURVE_POINT[3][4] = { { 0.0f, 0.0f, 0.0f, 1.0f }, { 1.0f, 0.52f, 0.0f, 1.0f }, { 1.0f, 1.0f, 1.0f, 1.0f } };

static void draw_curve_edit(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const Scene* s, const View3D* v,
                            const EditOverlay* edit, const Object* o) {
    const Curve* cu = object_curve_c(s, o);
    if (!cu) return;
    int display = edit->curve_handles;
    // counts first: wire segments, handle lines, control polygon lines, normals; points
    uint32_t lines = 0, points = 0;
    int maxw = 0;
    for (int si = 0; si < cu->spline_count; si++) {
        const CurveSpline* sp = &cu->splines[si];
        bool cyc = false;
        int n = spline_eval_points(sp, sp->resolu, NULL, 0, &cyc);
        if (n > maxw) maxw = n;
        lines += 2 * (uint32_t)(n > 1 ? (cyc ? n : n - 1) : 0);
        if (edit->curve_normals) lines += 2 * (uint32_t)curve_spline_frames(cu, si, NULL, 0);
        for (int i = 0; i < sp->count; i++) {
            if (sp->pts[i].hide) continue;
            points++;
            if (sp->type == CURVE_BEZIER && curve_handles_shown(&sp->pts[i], display)) {
                lines += 4;
                points += 2;
            }
        }
        if (sp->type != CURVE_BEZIER && sp->count > 1) lines += 2 * (uint32_t)(sp->cyclic ? sp->count : sp->count - 1);
    }
    if (!lines && !points) return;
    vec3* wire = malloc(sizeof *wire * (size_t)(maxw > 0 ? maxw : 1));
    LineVertex* out = wire && lines ? frame_lines_begin(r, ctx, lines) : NULL;
    uint32_t k = 0, first = 0;
    if (out) {
        for (int si = 0; si < cu->spline_count; si++) {
            const CurveSpline* sp = &cu->splines[si];
            bool cyc = false;
            int n = spline_eval_points(sp, sp->resolu, wire, maxw, &cyc);
            for (int i = 0; i + 1 < n || (cyc && n > 1 && i < n); i++) {
                out[k++] = lv(wire[i], CURVE_WIRE);
                out[k++] = lv(wire[(i + 1) % n], CURVE_WIRE);
            }
            if (sp->type == CURVE_BEZIER) {
                for (int i = 0; i < sp->count; i++) {
                    const CurvePoint* p = &sp->pts[i];
                    if (p->hide || !curve_handles_shown(p, display)) continue;
                    int t1 = p->ht1 < CV_HANDLE_COUNT ? p->ht1 : 0, t2 = p->ht2 < CV_HANDLE_COUNT ? p->ht2 : 0;
                    const float* c1 = CURVE_HANDLE_COL[t1][(p->sel & (CURVE_SEL_H1 | CURVE_SEL_KNOT)) ? 1 : 0];
                    const float* c2 = CURVE_HANDLE_COL[t2][(p->sel & (CURVE_SEL_H2 | CURVE_SEL_KNOT)) ? 1 : 0];
                    out[k++] = lv(p->h1, c1), out[k++] = lv(p->co, c1);
                    out[k++] = lv(p->co, c2), out[k++] = lv(p->h2, c2);
                }
            } else if (sp->count > 1) { // the control polygon
                int segs = sp->cyclic ? sp->count : sp->count - 1;
                for (int i = 0; i < segs; i++) {
                    const CurvePoint *a = &sp->pts[i], *b = &sp->pts[(i + 1) % sp->count];
                    const float* c = CURVE_ULINE[(a->sel & CURVE_SEL_KNOT) && (b->sel & CURVE_SEL_KNOT) ? 1 : 0];
                    out[k++] = lv(a->co, c), out[k++] = lv(b->co, c);
                }
            }
            if (edit->curve_normals) {
                int nf = curve_spline_frames(cu, si, NULL, 0);
                CurveFrame* fr = nf > 0 ? malloc(sizeof *fr * (size_t)nf) : NULL;
                if (fr) {
                    curve_spline_frames(cu, si, fr, nf);
                    for (int i = 0; i < nf; i++) {
                        out[k++] = lv(fr[i].pos, CURVE_NORMAL);
                        out[k++] = lv(v3_add(fr[i].pos, v3_scale(fr[i].bin, edit->curve_normal_size * fr[i].radius)), CURVE_NORMAL);
                    }
                    free(fr);
                }
            }
        }
        first = frame_lines_end(r, ctx, k);
    }
    free(wire);
    mat4 mvp = mat4_mul(v->viewproj, object_matrix(o));
    VkDeviceSize zero = 0;
    if (k) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->line_pipeline);
        vkCmdSetLineWidth(cmd, ctx->wide_lines ? 1.5f : 1.0f);
        rnd_line_push(cmd, r->layout, mvp, COLOR_WHITE, NULL, true, v->ortho, 0.0f);
        vkCmdBindVertexBuffers(cmd, 0, 1, &r->bbone_lines[ctx->frame].buffer, &zero);
        vkCmdDraw(cmd, k, 1, first, 0);
        vkCmdSetLineWidth(cmd, 1.0f);
    }
    LineVertex* pts = points ? frame_lines_begin(r, ctx, points) : NULL;
    if (!pts) return;
    uint32_t np = 0;
    for (int si = 0; si < cu->spline_count; si++) {
        const CurveSpline* sp = &cu->splines[si];
        for (int i = 0; i < sp->count; i++) {
            const CurvePoint* p = &sp->pts[i];
            if (p->hide) continue;
            bool active = si == cu->active_spline && i == cu->active_point && (p->sel & CURVE_SEL_KNOT);
            pts[np++] = lv(p->co, CURVE_POINT[active ? 2 : ((p->sel & CURVE_SEL_KNOT) ? 1 : 0)]);
            if (sp->type == CURVE_BEZIER && curve_handles_shown(p, display)) {
                pts[np++] = lv(p->h1, CURVE_POINT[(p->sel & CURVE_SEL_H1) ? 1 : 0]);
                pts[np++] = lv(p->h2, CURVE_POINT[(p->sel & CURVE_SEL_H2) ? 1 : 0]);
            }
        }
    }
    first = frame_lines_end(r, ctx, np);
    float scale = edit->ui_scale > 0.0f ? edit->ui_scale : 1.0f;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->point_pipeline);
    rnd_line_push(cmd, r->layout, mvp, COLOR_WHITE, NULL, true, v->ortho, ctx->large_points ? 6.0f * scale : 1.0f);
    vkCmdBindVertexBuffers(cmd, 0, 1, &r->bbone_lines[ctx->frame].buffer, &zero);
    vkCmdDraw(cmd, np, 1, first, 0);
}

// Depth cleared inside the viewport: what follows draws over the scene (bones In Front).
static void clear_depth(VkCommandBuffer cmd, VkRect2D scissor) {
    VkClearAttachment att = { 0 };
    att.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    att.clearValue.depthStencil.depth = 1.0f;
    VkClearRect rect = { scissor, 0, 1 };
    vkCmdClearAttachments(cmd, 1, &att, 1, &rect);
}

// The merge preview: per merging vertex a line from it (orange) to where its group ends (white), both ends drawn as
// points too, through everything. The vertices are written in parallel into this frame-in-flight's buffer only when
// the plan changed (serial), so a still plan costs two draws.
typedef struct MergeFill {
    const MergePreview* p;
    LineVertex* out;
    uint32_t* base; // first line of each chunk
} MergeFill;

#define MERGE_FILL_CHUNK 65536

static void merge_fill_count(void* arg, int c) {
    MergeFill* f = arg;
    uint32_t b = (uint32_t)c * MERGE_FILL_CHUNK, e = b + MERGE_FILL_CHUNK < f->p->count ? b + MERGE_FILL_CHUNK : f->p->count, n = 0;
    for (uint32_t v = b; v < e; v++) n += f->p->target[v] != v;
    f->base[c] = n;
}

static void merge_fill_write(void* arg, int c) {
    MergeFill* f = arg;
    static const float from[4] = { 1.0f, 0.55f, 0.1f, 1.0f }, to[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    uint32_t b = (uint32_t)c * MERGE_FILL_CHUNK, e = b + MERGE_FILL_CHUNK < f->p->count ? b + MERGE_FILL_CHUNK : f->p->count;
    LineVertex* o = f->out + (size_t)f->base[c] * 2;
    for (uint32_t v = b; v < e; v++) {
        uint32_t t = f->p->target[v];
        if (t == v) continue;
        vec3 a = f->p->co[v], z = f->p->fin[t];
        LineVertex la = { { a.x, a.y, a.z }, { from[0], from[1], from[2], from[3] } };
        LineVertex lz = { { z.x, z.y, z.z }, { to[0], to[1], to[2], to[3] } };
        *o++ = la;
        *o++ = lz;
    }
}

static void draw_merge_preview(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const View3D* v, const MergePreview* p,
                               float scale) {
    int slot = ctx->frame;
    GpuBuffer* buf = &r->merge_lines[slot];
    if (r->merge_serial[slot] != p->serial) {
        r->merge_serial[slot] = p->serial;
        r->merge_vcount[slot] = 0;
        uint32_t need = p->merged * 2;
        VkDeviceSize vs = sizeof(LineVertex);
        if (buf->size < need * vs) {
            rnd_defer_destroy(r, ctx, buf);
            memset(buf, 0, sizeof *buf);
            if (!gpu_buffer_create(ctx, buf, NULL, (VkDeviceSize)need * 2 * vs, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) return;
        }
        int chunks = (int)((p->count + MERGE_FILL_CHUNK - 1) / MERGE_FILL_CHUNK);
        uint32_t* base = malloc(sizeof *base * (size_t)(chunks ? chunks : 1));
        LineVertex* out = NULL;
        if (!base) return;
        MergeFill f = { p, NULL, base };
        tl_parallel_for(chunks, merge_fill_count, &f);
        uint32_t total = 0;
        for (int c = 0; c < chunks; c++) {
            uint32_t n = base[c];
            base[c] = total;
            total += n;
        }
        if (total && total * 2 <= buf->size / vs &&
            vkMapMemory(ctx->device, buf->memory, 0, (VkDeviceSize)total * 2 * vs, 0, (void**)&out) == VK_SUCCESS) {
            f.out = out;
            tl_parallel_for(chunks, merge_fill_write, &f);
            vkUnmapMemory(ctx->device, buf->memory);
            r->merge_vcount[slot] = total * 2;
        }
        free(base);
    }
    uint32_t n = r->merge_vcount[slot];
    if (!n || !buf->buffer) return;
    VkDeviceSize zero = 0;
    mat4 mvp = mat4_mul(v->viewproj, p->world);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->line_ghost_pipeline);
    vkCmdSetLineWidth(cmd, ctx->wide_lines ? 1.5f : 1.0f);
    rnd_line_push(cmd, r->layout, mvp, COLOR_WHITE, NULL, true, v->ortho, 0.0f);
    vkCmdBindVertexBuffers(cmd, 0, 1, &buf->buffer, &zero);
    vkCmdDraw(cmd, n, 1, 0, 0);
    vkCmdSetLineWidth(cmd, 1.0f);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->point_pipeline);
    rnd_line_push(cmd, r->layout, mvp, COLOR_WHITE, NULL, true, v->ortho, ctx->large_points ? 6.0f * scale : 1.0f);
    vkCmdDraw(cmd, n, 1, 0, 0);
}

// Material Preview of one mesh (renderer_matpreview.c): each slot with a material draws its node program's result
// (pipe), the others (no material, volume only) the plain color. vb: the vertices it is drawn from (the skinning's or
// the evaluated mesh's), dm: their mesh (its UV map and slots). False when its buffers are not ready (drawn as before).
static bool draw_matpreview(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const Scene* s, const View3D* v, const Object* o,
                            int object, VkBuffer vb, const Mesh* dm, mat4 model, VkPipeline pipe, VkPipeline shade, bool xray,
                            const float blend[4], int channel) {
    VkBuffer uvb, sib;
    const uint32_t *first, *cnt;
    if (!rnd_uv_buffer(r, ctx, dm, &s->meshes[o->mesh], false, &uvb) || !rnd_slot_ranges(r, ctx, dm, &sib, &first, &cnt)) return false;
    bool any = false, plain = false;
    for (int k = 0; k < TL_MAX_SLOTS; k++)
        if (cnt[k]) {
            int mi = object_material(o, k);
            if (channel > 0 ? mi >= 0 && mi < s->material_count : rnd_mp_material(r, mi)) any = true;
            else plain = true;
        }
    if (!any) return false;
    rnd_mp_begin(r, ctx, cmd, pipe, channel > 0 ? 1 : 0);
    if (xray) vkCmdSetBlendConstants(cmd, blend);
    VkBuffer bufs[2] = { vb, uvb };
    VkDeviceSize offs[2] = { 0, 0 };
    vkCmdBindVertexBuffers(cmd, 0, 2, bufs, offs);
    vkCmdBindIndexBuffer(cmd, sib, 0, VK_INDEX_TYPE_UINT32);
    for (int k = 0; k < TL_MAX_SLOTS; k++) {
        int mi = object_material(o, k);
        if (!cnt[k] || !(channel > 0 ? mi >= 0 && mi < s->material_count : rnd_mp_material(r, mi))) continue;
        if (channel > 0) rnd_mp_push_channel(r, cmd, v, model, mi, channel, object);
        else rnd_mp_push(r, cmd, v, model, mi, object);
        vkCmdDrawIndexed(cmd, cnt[k], 1, first[k], 0, 0);
    }
    if (plain) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shade);
        for (int k = 0; k < TL_MAX_SLOTS; k++) {
            int mi = object_material(o, k);
            if (!cnt[k] || (channel > 0 ? mi >= 0 && mi < s->material_count : rnd_mp_material(r, mi))) continue;
            float rgb[3], metallic, roughness;
            overlay_object_color(s, o, k, channel > 0 ? SOLID_COLOR_OBJECT : SOLID_COLOR_MATERIAL, &v->shade, rgb, &metallic, &roughness);
            rnd_shade_push(cmd, r->shade_layout, v, model, rgb, metallic, roughness, 0);
            vkCmdDrawIndexed(cmd, cnt[k], 1, first[k], 0, 0);
        }
    }
    return true;
}

// The meshes of Solid and Material Preview: lit by the view (set 0 bound), colored by the view's Color (per material
// slot when it needs to), the painted one with its weight colors, the proxies while animating. With Fade Inactive the
// edited object comes last, over the faded others.
static void draw_surfaces(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit,
                          const OverlayVis* vis, bool xray, vec3 light) {
    int mode = edit ? edit->mode : MODE_OBJECT;
    int mode_object = edit && edit->object >= 0 && edit->object < s->object_count ? edit->object : -1;
    bool fade = vis->fade_inactive && mode == MODE_EDIT && mode_object >= 0;
    VkPipeline shade = rnd_shade_pipeline(r, v, xray);
    float blend[4] = { 0.0f, 0.0f, 0.0f, v->shading == VP_WIREFRAME ? v->shade.xray_alpha_wire : v->shade.xray_alpha };
    int color = v->shading == VP_MATERIAL ? SOLID_COLOR_MATERIAL : v->solid_color;
    VkDeviceSize zero = 0;
    // Material Preview: the materials' node programs (VK_NULL_HANDLE while their pipeline compiles: the plain colors)
    VkPipeline mp = v->shading == VP_MATERIAL ? rnd_mp_pipeline(r, v, xray, 0) : VK_NULL_HANDLE;
    // Solid > Texture showing a material channel (matchannel.h): the channels' programs (the image while they compile)
    int channel = v->shading == VP_SOLID && v->solid_color == SOLID_COLOR_TEXTURE ? v->shade.tex_channel : 0;
    VkPipeline chp = channel > 0 && rnd_mp_channels_ready(r, s) ? rnd_mp_pipeline(r, v, xray, 1) : VK_NULL_HANDLE;
    for (int pass = 0; pass < (fade ? 2 : 1); pass++) {
        if (pass == 1) draw_fade_geometry(r, ctx, cmd, v->ov.fade_inactive_alpha);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shade);
        if (xray) vkCmdSetBlendConstants(cmd, blend);
        for (int i = 0; i < s->object_count; i++) {
            if (fade && rnd_in_mode(s, edit, i) != (pass == 1)) continue;
            Object* o = &s->objects[i];
            if (!o->visible || !object_has_mesh(o)) continue;
            if (o->display_type != DISPLAY_SOLID) continue; // wire (boolean cutters): only their edges, below
            if (v->shading == VP_MATERIAL && object_volume_only(s, o)) continue; // a volume: ray marched (renderer_volume.c)
            if (edit && edit->retopo && mode == MODE_EDIT && i == mode_object) continue; // see-through, in renderer_draw
            if (mode == MODE_SCULPT && i == mode_object && edit->sculpt) { // the session's leaves in place of the mesh
                float rgb[3], metallic, roughness;
                overlay_object_color(s, o, 0, color, &v->shade, rgb, &metallic, &roughness);
                draw_sculpt(r, cmd, v, o, edit->sculpt, xray, rgb, metallic, roughness, light);
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shade);
                continue;
            }
            if (mode == MODE_TEXTURE_PAINT && i == mode_object && edit->texpaint && r->texgpu) { // the texture sets' textures
                Mesh* tm = (Mesh*)object_eval_mesh(s, o);
                sync_tex_mesh(r, ctx, tm);
                bool drawn = tm->tex_vbo.buffer && tm->tex_ibo.buffer &&
                             texgpu_draw(r->texgpu, cmd, v, object_matrix(o), tm->tex_vbo.buffer, tm->tex_ibo.buffer,
                                         tm->tex_slot_first, tm->tex_slot_count, xray, edit->texpaint, rnd_shade_push);
                if (drawn && edit->texpaint->hl_count && tm->vbo.buffer) draw_texdrop_highlight(r, ctx, cmd, v, o, tm, edit->texpaint, light);
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shade);
                if (xray) vkCmdSetBlendConstants(cmd, blend);
                if (drawn) continue;
            }
            bool paint = mode == MODE_WEIGHT_PAINT && i == mode_object;
            // Vertex Paint in Solid: the painted color attribute, lit like Weight Paint (Blender's Solid shows it there)
            bool vpaint = mode == MODE_VERTEX_PAINT && i == mode_object && v->shading == VP_SOLID && !xray;
            // While animating this view may show a deformed mesh as its reduced proxy, or only the bones
            int proxy = view_proxy(v, edit, &s->meshes[o->mesh], paint || vpaint);
            if (proxy == PROXY_BONES_ONLY) continue;
            if (proxy == PROXY_REDUCED && view_skinned(r, s, v, o, false) &&
                draw_proxy(r, ctx, cmd, v, o, &s->meshes[o->mesh], light)) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shade);
                continue;
            }
            VkBuffer vb, ib;
            uint32_t count;
            const Mesh* drawn;
            if (!rnd_mesh_buffers(r, s, v, o, paint || vpaint, &vb, &ib, &count, &drawn)) continue;
            Mesh* dm = (Mesh*)drawn;
            mat4 model = object_matrix(o);
            if (rnd_object_culled(r, s, v, o, dm, mat4_mul(v->viewproj, model), paint || vpaint)) continue; // out of the view
            if (paint) {
                Mesh* m = &s->meshes[o->mesh];
                sync_weight_colors(r, ctx, m, dm);
                if (!m->wp_vbo.buffer) continue;
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->wpaint_pipeline);
                rnd_mesh_push(cmd, r->layout, v, model, light, o->color);
                vkCmdBindVertexBuffers(cmd, 0, 1, &m->wp_vbo.buffer, &zero);
                vkCmdBindIndexBuffer(cmd, dm->ibo.buffer, 0, VK_INDEX_TYPE_UINT32);
                vkCmdDrawIndexed(cmd, dm->rindex_count, 1, 0, 0, 0);
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shade);
                continue;
            }
            if (!xray && v->shading == VP_SOLID && (color == SOLID_COLOR_ATTRIBUTE || vpaint) &&
                sync_attribute_colors(r, ctx, &s->meshes[o->mesh], dm)) { // the color attribute, lit like Weight Paint
                Mesh* m = &s->meshes[o->mesh];
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->wpaint_pipeline);
                rnd_mesh_push(cmd, r->layout, v, model, light, o->color);
                vkCmdBindVertexBuffers(cmd, 0, 1, &m->wp_vbo.buffer, &zero);
                vkCmdBindIndexBuffer(cmd, dm->ibo.buffer, 0, VK_INDEX_TYPE_UINT32);
                vkCmdDrawIndexed(cmd, dm->rindex_count, 1, 0, 0, 0);
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shade);
                continue;
            }
            bool hid = o->in_edit && dm->ov_hidden; // Edit Mode with hidden faces: the visible triangles below
            if (!hid && chp && draw_matpreview(r, ctx, cmd, s, v, o, i, vb, dm, model, chp, shade, xray, blend, channel)) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shade);
                continue;
            }
            if (!hid && mp && draw_matpreview(r, ctx, cmd, s, v, o, i, vb, dm, model, mp, shade, xray, blend, -1)) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shade);
                continue;
            }
            if (!hid && view_textured(r, s, v, o) && draw_textured(r, ctx, cmd, s, v, o, vb, dm, model, xray, v->shading == VP_MATERIAL)) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shade);
                continue;
            }
            vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &zero);
            VkBuffer sib;
            const uint32_t *first, *cnt;
            float rgb[3], metallic, roughness;
            if (!hid && overlay_object_per_slot(o, color, v->shading) && rnd_slot_ranges(r, ctx, dm, &sib, &first, &cnt)) {
                vkCmdBindIndexBuffer(cmd, sib, 0, VK_INDEX_TYPE_UINT32);
                for (int k = 0; k < TL_MAX_SLOTS; k++) {
                    if (!cnt[k]) continue;
                    overlay_object_color(s, o, k, color, &v->shade, rgb, &metallic, &roughness);
                    rnd_shade_push(cmd, r->shade_layout, v, model, rgb, metallic, roughness, 0);
                    vkCmdDrawIndexed(cmd, cnt[k], 1, first[k], 0, 0);
                }
                continue;
            }
            overlay_object_color(s, o, 0, color, &v->shade, rgb, &metallic, &roughness);
            rnd_shade_push(cmd, r->shade_layout, v, model, rgb, metallic, roughness, 0);
            vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(cmd, count, 1, 0, 0, 0);
        }
    }
    // Empties instancing a collection (collection.h): its objects' meshes at the empty (slot colors as their object)
    int ninst = 0;
    CollInstance* inst = scene_coll_instances(s, false, &ninst);
    for (int k = 0; k < ninst; k++) {
        const Object* o = &s->objects[inst[k].object];
        VkBuffer vb, ib;
        uint32_t count;
        const Mesh* drawn;
        if (!rnd_mesh_buffers(r, s, v, o, false, &vb, &ib, &count, &drawn)) continue;
        if (mp && draw_matpreview(r, ctx, cmd, s, v, o, inst[k].object, vb, drawn, inst[k].m, mp, shade, xray, blend, -1)) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shade);
            continue;
        }
        float rgb[3], metallic, roughness;
        overlay_object_color(s, o, 0, color, &v->shade, rgb, &metallic, &roughness);
        rnd_shade_push(cmd, r->shade_layout, v, inst[k].m, rgb, metallic, roughness, 0);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &zero);
        vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, count, 1, 0, 0, 0);
    }
    free(inst);
}

// The meshes' depth alone (Rendered: the overlays hide behind the rendered surfaces; Wireframe without X-ray: the
// faces hide the edges behind them).
// skip_catchers: the shadow catchers and holdouts left out (the footage shows where only they are)
static void draw_depth_only(Renderer* r, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit,
                            bool skip_catchers) {
    VkPipeline p = rnd_depth_pipeline(r);
    if (!p) return;
    int mode = edit ? edit->mode : MODE_OBJECT;
    int mode_object = edit ? edit->object : -1;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    VkDeviceSize zero = 0;
    static const float none[3] = { 0, 0, 0 };
    for (int i = 0; i < s->object_count; i++) {
        if (!rnd_object_solid(r, s, v, edit, i)) continue;
        if (skip_catchers && (s->objects[i].is_shadow_catcher || s->objects[i].is_holdout)) continue;
        const SculptSession* ss = rnd_sculpt_of(s, edit, i);
        VkPipeline sp = ss ? rnd_depth_sculpt_pipeline(r) : VK_NULL_HANDLE;
        if (sp) { // Sculpt Mode: the surface as the stroke leaves it (the mesh gets it at the end)
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sp);
            rnd_mesh_push(cmd, r->layout, v, object_matrix(&s->objects[i]), v3(0, 0, 1), none);
            bool drawn = rnd_sculpt_leaves(r, cmd, ss);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
            if (drawn) continue;
        }
        VkBuffer vb, ib;
        uint32_t count;
        bool painted = (mode == MODE_WEIGHT_PAINT || mode == MODE_VERTEX_PAINT) && i == mode_object;
        if (!rnd_mesh_buffers(r, s, v, &s->objects[i], painted, &vb, &ib, &count, NULL)) continue;
        rnd_mesh_push(cmd, r->layout, v, object_matrix(&s->objects[i]), v3(0, 0, 1), none);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &zero);
        vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, count, 1, 0, 0, 0);
    }
}

// Every mesh's edges: Wireframe shading (colored by its Wireframe Color, the selected ones in the selection colors)
// or the Wireframe overlay (the theme's wire color at its opacity). The threshold keeps only the sharper edges.
static void draw_wireframes(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit,
                            const OverlayVis* vis) {
    int mode = edit ? edit->mode : MODE_OBJECT;
    int mode_object = edit && edit->object >= 0 && edit->object < s->object_count ? edit->object : -1;
    bool shading = v->shading == VP_WIREFRAME;
    float wide = ctx->wide_lines ? 1.5f : 1.0f;
    VkDeviceSize offs[2] = { 0, 0 };
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->visible || !object_has_mesh(o) || (mode == MODE_EDIT && rnd_in_mode(s, edit, i))) continue;
        if ((mode == MODE_WEIGHT_PAINT || mode == MODE_VERTEX_PAINT) && i == mode_object) continue;
        // Sculpt Mode: the mesh only gets a stroke at its end; its old edges would float over the brushed surface
        const SculptSession* ss = rnd_sculpt_of(s, edit, i);
        if (ss && (edit->sculpt_busy || ss->topo_dirty)) continue;
        if (view_proxy(v, edit, &s->meshes[o->mesh], false) == PROXY_BONES_ONLY) continue;
        float col[4] = { 0.0f, 0.0f, 0.0f, vis->wire_opacity };
        // the sculpted object keeps the plain wire color (no selection colors in Sculpt Mode, as Blender)
        if (o->selected && !ss) memcpy(col, i == s->active ? COLOR_ACTIVE : COLOR_SELECTED, sizeof(float) * 3);
        else if (shading && v->shade.wire_color == WIRE_COLOR_OBJECT) memcpy(col, o->color, sizeof(float) * 3);
        else if (shading && v->shade.wire_color == WIRE_COLOR_RANDOM) overlay_random_color(o->name, col);
        mat4 mvp = mat4_mul(v->viewproj, object_matrix(o));
        bool skinned = renderer_skinned_lines(r, s, o) && !view_textured(r, s, v, o);
        const Mesh* dm = skinned ? &s->meshes[o->mesh] : object_eval_mesh(s, o);
        vkCmdSetLineWidth(cmd, o->selected && !ss ? wide : 1.0f);
        if (!skinned && lines_ready(dm)) { // the positions and edges renderer_prepare keeps in device memory
            VkBuffer ibo = dm->ov_eidx.buffer;
            uint32_t n = dm->edge_count * 2;
            if (vis->wire_threshold < 1.0f && !rnd_wire_edges(r, ctx, dm, vis->wire_threshold, &ibo, &n)) continue;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->edit_wire_pipeline);
            rnd_line_push(cmd, r->layout, mvp, col, col, true, v->ortho, 0.0f);
            VkBuffer vbs[2] = { dm->ov_pos.buffer, r->white.buffer };
            vkCmdBindVertexBuffers(cmd, 0, 2, vbs, offs);
            vkCmdBindIndexBuffer(cmd, ibo, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(cmd, n, 1, 0, 0, 0);
            continue;
        }
        if (!skinned) sync_edges(r, ctx, (Mesh*)dm);
        VkBuffer eb = skinned ? skin_gpu_lines(dm->skin) : dm->ebo.buffer;
        if (!eb) continue;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->line_pipeline);
        rnd_line_push(cmd, r->layout, mvp, col, NULL, true, v->ortho, 0.0f);
        vkCmdBindVertexBuffers(cmd, 0, 1, &eb, offs);
        vkCmdDraw(cmd, dm->edge_count * 2, 1, 0, 0);
    }
    vkCmdSetLineWidth(cmd, 1.0f);
}

// Blender's edge overlay colors of the Mesh Edit Mode: sharp, crease, bevel weight.
static const float EDIT_SHARP[4] = { 0.0f, 1.0f, 1.0f, 1.0f };
static const float EDIT_CREASE[4] = { 0.8f, 0.0f, 0.6f, 1.0f };
static const float EDIT_BEVEL[4] = { 0.0f, 0.65f, 1.0f, 1.0f };

// The Edit Mode overlay of the edited mesh (the buffers renderer_prepare keeps), with the view's Mesh Edit Mode options.
static void draw_edit_mesh(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit,
                           const OverlayVis* vis, Object* o) {
    if (o->mesh < 0 || !lines_ready(&s->meshes[o->mesh])) return;
    Mesh* m = &s->meshes[o->mesh];
    mat4 model = edit->retopo ? retopo_pull(v, object_matrix(o), edit->retopo_offset * 2.0f) : object_matrix(o);
    mat4 mvp = mat4_mul(v->viewproj, model);
    VkDeviceSize zero = 0, offs[2] = { 0, 0 };
    bool wire = m->cage_epoly && m->ov_cw_serial == m->cage_serial; // On Cage over a Subdivision: on its surface
    if (wire && vis->edit_faces && m->ov_cw_tri_count && m->ov_cw_tri.buffer) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->edit_tri_cage_pipeline);
        rnd_line_push(cmd, r->layout, mvp, EDIT_FACE_TINT, NULL, true, v->ortho, 0.0f);
        VkBuffer vbs[2] = { m->ov_cw_tri.buffer, r->white.buffer };
        vkCmdBindVertexBuffers(cmd, 0, 2, vbs, offs);
        vkCmdDraw(cmd, m->ov_cw_tri_count, 1, 0, 0);
    }
    VkBuffer tint_vb = m->ov_tri_cage ? m->ov_pos.buffer : m->vbo.buffer;
    if (!wire && vis->edit_faces && m->ov_tri_count && m->ov_tri.buffer && tint_vb) { // the selected faces' tint
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          m->ov_tri_cage ? r->edit_tri_cage_pipeline : r->edit_tri_pipeline);
        rnd_line_push(cmd, r->layout, mvp, EDIT_FACE_TINT, NULL, true, v->ortho, 0.0f);
        VkBuffer vbs[2] = { tint_vb, r->white.buffer };
        vkCmdBindVertexBuffers(cmd, 0, 2, vbs, offs);
        vkCmdBindIndexBuffer(cmd, m->ov_tri.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, m->ov_tri_count, 1, 0, 0, 0);
    }
    VkBuffer vsel[2] = { m->ov_pos.buffer, m->ov_sel.buffer };
    if (m->ov_sel.buffer) { // edges, selected when both vertices are
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->edit_line_pipeline);
        vkCmdSetLineWidth(cmd, ctx->wide_lines ? 1.5f : 1.0f);
        rnd_line_push(cmd, r->layout, mvp, EDIT_SELECTED, EDIT_UNSELECTED, true, v->ortho, 0.0f);
        vkCmdBindVertexBuffers(cmd, 0, 2, vsel, offs);
        if (wire) {
            if (m->ov_cw_count && m->ov_cw_pos.buffer && m->ov_cw_sel.buffer) {
                VkBuffer cw[2] = { m->ov_cw_pos.buffer, m->ov_cw_sel.buffer };
                vkCmdBindVertexBuffers(cmd, 0, 2, cw, offs);
                vkCmdDraw(cmd, m->ov_cw_count, 1, 0, 0);
                vkCmdBindVertexBuffers(cmd, 0, 2, vsel, offs);
            }
            if (m->ov_loose) { // the loose edges (no face to put on the cage's surface): straight, after the face edges
                vkCmdBindIndexBuffer(cmd, m->ov_eidx.buffer, 0, VK_INDEX_TYPE_UINT32);
                vkCmdDrawIndexed(cmd, m->ov_loose * 2, 1, m->edge_count * 2, 0, 0);
            }
        } else if (m->ov_hidden) { // only the visible edges (Edit Mode's H)
            if (m->ov_vis_ecount && m->ov_vis_eidx.buffer) {
                vkCmdBindIndexBuffer(cmd, m->ov_vis_eidx.buffer, 0, VK_INDEX_TYPE_UINT32);
                vkCmdDrawIndexed(cmd, m->ov_vis_ecount, 1, 0, 0, 0);
            }
        } else {
            vkCmdBindIndexBuffer(cmd, m->ov_eidx.buffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(cmd, (m->edge_count + m->ov_loose) * 2, 1, 0, 0, 0); // the loose edges after the face ones
        }
        // Marked edges over them: sharp, crease and bevel weight (Blender's colors), then the UV seams (red, the
        // selected ones lighter)
        GpuBuffer* bufs[3] = { &m->ov_sharp, &m->ov_crease, &m->ov_bevel };
        uint32_t counts[3] = { m->ov_sharp_count, m->ov_crease_count, m->ov_bevel_count };
        bool shown[3] = { vis->edit_sharp, vis->edit_crease, vis->edit_bevel };
        const float* cols[3] = { EDIT_SHARP, EDIT_CREASE, EDIT_BEVEL };
        vkCmdSetLineWidth(cmd, ctx->wide_lines ? 2.0f : 1.0f);
        for (int k = 0; k < 3; k++) {
            if (!shown[k] || !counts[k] || !bufs[k]->buffer) continue;
            rnd_line_push(cmd, r->layout, mvp, EDIT_SELECTED, cols[k], true, v->ortho, 0.0f);
            vkCmdBindIndexBuffer(cmd, bufs[k]->buffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(cmd, counts[k], 1, 0, 0, 0);
        }
        if (vis->edit_seams && m->ov_seam_count && m->ov_seam.buffer) {
            vkCmdSetLineWidth(cmd, ctx->wide_lines ? 2.5f : 1.0f);
            rnd_line_push(cmd, r->layout, mvp, EDIT_SEAM_SELECTED, EDIT_SEAM, true, v->ortho, 0.0f);
            vkCmdBindIndexBuffer(cmd, m->ov_seam.buffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(cmd, m->ov_seam_count, 1, 0, 0, 0);
        }
        vkCmdSetLineWidth(cmd, 1.0f);
    }
    // loose edges the overlay doesn't have (no selection buffer yet): plain wires
    ShapeGeo* lg = m->loose_count && (!m->ov_sel.buffer || m->ov_loose != m->loose_count) ? shape_geo_get(r, ctx, m) : NULL;
    if (lg && lg->wire.buffer && lg->loose_count) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->line_pipeline);
        rnd_line_push(cmd, r->layout, mvp, COLOR_GIZMO, NULL, true, v->ortho, 0.0f);
        vkCmdBindVertexBuffers(cmd, 0, 1, &lg->wire.buffer, &zero);
        vkCmdDraw(cmd, lg->loose_count * 2, 1, 0, 0);
    }
    // Normals: vertex, corner (split) and face, as lines from the overlay's own buffers
    bool normals[3] = { vis->edit_vnormals, vis->edit_fnormals, vis->edit_lnormals };
    for (int k = 0; k < 3; k++) {
        VkBuffer nb;
        uint32_t nv;
        if (!normals[k] || !rnd_normal_lines(r, ctx, m, k, v->ov.normal_size, m->ov_pos_serial ^ ((uint64_t)m->revision << 32),
                                             &nb, &nv))
            continue;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->line_pipeline);
        rnd_line_push(cmd, r->layout, mvp, COLOR_WHITE, NULL, true, v->ortho, 0.0f);
        vkCmdBindVertexBuffers(cmd, 0, 1, &nb, &zero);
        vkCmdDraw(cmd, nv, 1, 0, 0);
    }
    float scale = edit->ui_scale > 0.0f ? edit->ui_scale : 1.0f;
    float size = ctx->large_points ? 5.0f * scale : 1.0f;
    bool dots = vis->edit_centers && edit->select_mode == SELECT_FACE && m->ov_dot_count == m->face_count &&
                m->ov_dot_pos.buffer;
    if ((edit->select_mode == SELECT_VERTEX && m->ov_sel.buffer) || dots) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->edit_point_pipeline);
        rnd_line_push(cmd, r->layout, mvp, EDIT_SELECTED, EDIT_UNSELECTED, true, v->ortho, size);
        if (dots) {
            VkBuffer d[2] = { m->ov_dot_pos.buffer, m->ov_dot_sel.buffer };
            vkCmdBindVertexBuffers(cmd, 0, 2, d, offs);
            vkCmdDraw(cmd, m->face_count, 1, 0, 0);
        } else {
            vkCmdBindVertexBuffers(cmd, 0, 2, vsel, offs);
            vkCmdDraw(cmd, m->vert_count, 1, 0, 0);
        }
    }
}

static void draw_view(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit,
                      int slot, const ViewImage* image);
static void draw_scene_part(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit,
                            int slot, const ViewImage* image, const OverlayVis* visp, bool see_through, vec3 light, int part);

// Local View: the objects a view leaves out are hidden while it draws (every pass reads Object.visible).
static uint8_t* g_local_saved;
static int g_local_cap, g_local_depth;

bool rnd_local_begin(Scene* s, const View3D* v) {
    if (!v->local_bit || g_local_depth) return false;
    if (s->object_count > g_local_cap) {
        uint8_t* p = realloc(g_local_saved, (size_t)s->object_count);
        if (!p) return false;
        g_local_saved = p;
        g_local_cap = s->object_count;
    }
    for (int i = 0; i < s->object_count; i++) {
        g_local_saved[i] = s->objects[i].visible;
        if (!view3d_shows(v, &s->objects[i])) s->objects[i].visible = false;
    }
    g_local_depth = 1;
    return true;
}

void rnd_local_end(Scene* s, bool begun) {
    if (!begun) return;
    for (int i = 0; i < s->object_count && i < g_local_cap; i++) s->objects[i].visible = g_local_saved[i];
    g_local_depth = 0;
}

void renderer_draw(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit,
                   int slot, const ViewImage* image) {
    bool local = rnd_local_begin(s, v);
    draw_view(r, ctx, cmd, s, v, edit, slot, image);
    rnd_local_end(s, local);
}

void rnd_draw_view_scene(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit,
                         int slot) {
    int px, py, pw, ph;
    renderer_view_pixels(v, &px, &py, &pw, &ph);
    VkViewport viewport = { (float)px, (float)py, (float)pw, (float)ph, 0.0f, 1.0f };
    VkRect2D scissor;
    scissor.offset.x = px < 0 ? 0 : px;
    scissor.offset.y = py < 0 ? 0 : py;
    int sw = px + pw - scissor.offset.x, sh = py + ph - scissor.offset.y;
    if (scissor.offset.x + sw > (int)ctx->extent.width) sw = (int)ctx->extent.width - scissor.offset.x;
    if (scissor.offset.y + sh > (int)ctx->extent.height) sh = (int)ctx->extent.height - scissor.offset.y;
    if (pw <= 0 || ph <= 0 || sw <= 0 || sh <= 0) return;
    scissor.extent.width = (uint32_t)sw;
    scissor.extent.height = (uint32_t)sh;
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    int mode = edit ? edit->mode : MODE_OBJECT;
    int mode_object = edit && edit->object >= 0 && edit->object < s->object_count ? edit->object : -1;
    bool editing = mode == MODE_EDIT && mode_object >= 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!object_has_mesh(o)) continue;
        Mesh* m = &s->meshes[o->mesh];
        sync_mesh(r, ctx, m);
        bool painted = (mode == MODE_WEIGHT_PAINT || mode == MODE_VERTEX_PAINT) && i == mode_object;
        if (m->deform_on && m->deformed && o->visible && !view_skinned(r, s, v, o, painted))
            sync_mesh(r, ctx, (Mesh*)object_eval_mesh(s, o));
    }
    OverlayVis vis = overlay_visibility(&v->ov, &v->shade, v->show_grid, v->show_bones, v->shading, v->xray, editing);
    bool see_through = shading_xray(&v->shade, v->shading, v->xray);
    vec3 light = v3_norm(v3_add(v3_add(v3_scale(v->right, -0.35f), v3_scale(v->up, 0.55f)), v3_scale(v->forward, -0.75f)));
    rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis);
    draw_scene_part(r, ctx, cmd, s, v, edit, slot, NULL, &vis, see_through, light, 0);
    hair_gpu_draw(r, ctx, cmd, s, v, edit, light, true);
    draw_scene_part(r, ctx, cmd, s, v, edit, slot, NULL, &vis, see_through, light, 1);
}

// The scene of a view (what its shading shows, not the overlays): part 0 the background, the meshes and their effects,
// the grass; part 1 the particles, liquids, loose grains and volume objects (the overlays draw between them). Also the
// depth of field's pass (renderer_dof.c: both parts and the hair between them; image NULL there: no overlays, the force
// fields and the liquid's box stay sharp in the main pass).
static void draw_scene_part(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit,
                            int slot, const ViewImage* image, const OverlayVis* visp, bool see_through, vec3 light, int part) {
    OverlayVis vis = *visp;
    if (part == 1) {
        // Particles (not in Rendered: the render has them) and force fields (an extra), over the solid meshes
        part_render_draw(r->particles, ctx, cmd, s, v, v->shading != VP_RENDERED, vis.extras && image != NULL);
        liquid_view_draw(r->liquid, r, ctx, cmd, s, v, vis.extras && image != NULL);
        if (v->shading != VP_RENDERED) granular_draw(ctx, cmd, s, v); // the deformable terrain's loose grains
        // Volume objects (not in Rendered), ray marched over the meshes, ending at the ones inside them
        vol_render_draw(r->volumes, ctx, cmd, r, s, v, slot, light);
        return;
    }
    bool solid_like = v->shading == VP_SOLID || v->shading == VP_WIREFRAME;
    if (v->shading == VP_RENDERED || (solid_like && v->shade.background != SHADING_BG_THEME)) {
        static const float render_bg[3] = { 40.0f / 255.0f, 40.0f / 255.0f, 40.0f / 255.0f };
        const float* bg = v->shading == VP_RENDERED                     ? render_bg
                          : v->shade.background == SHADING_BG_WORLD     ? s->render.world_color
                                                                        : v->shade.background_color;
        rnd_view_background(r, cmd, v, v->shading == VP_RENDERED ? image : NULL, bg);
        rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis); // the image's set took set 0
    }
    // Reference images behind the scene (a camera's Back backgrounds, Back image empties); not over the rendered image
    if (vis.extras && v->shading != VP_RENDERED && v->shading != VP_MATERIAL) {
        refimage_view_draw(r->refimg, r, ctx, cmd, s, v, REFIMG_PASS_BACK);
        rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis);
    }
    if (v->shading == VP_RENDERED) {
        // a tracked shot through its camera: the footage (REF_RENDERED backgrounds) over the render where only shadow
        // catchers or nothing are, in the view's pixels (after the upscaler and the denoiser: sharp, 1:1)
        if (vis.extras && v->camera_view) {
            draw_depth_only(r, cmd, s, v, edit, true);
            refimage_view_draw(r->refimg, r, ctx, cmd, s, v, REFIMG_PASS_RENDERED);
            rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis);
        }
        draw_depth_only(r, cmd, s, v, edit, false);
        rain_gpu_draw(r->rain, ctx, cmd, s, v, v->h * v->fb_scale_y); // over the rendered image, behind its surfaces
        if (s->rain.enabled) rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis); // the rain bound its own set 0
    } else if (v->shading == VP_WIREFRAME) {
        if (vis.depth_only_meshes) draw_depth_only(r, cmd, s, v, edit, false);
        else if (v->shade.xray_alpha_wire > 0.0f) draw_surfaces(r, ctx, cmd, s, v, edit, &vis, true, light);
    } else {
        if (v->shading == VP_MATERIAL) {
            rnd_world_background(r, cmd);
            if (vis.extras) {
                refimage_view_draw(r->refimg, r, ctx, cmd, s, v, REFIMG_PASS_BACK);
                rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis);
            }
        }
        draw_surfaces(r, ctx, cmd, s, v, edit, &vis, see_through, light);
        if (v->shading == VP_SOLID && !see_through) rnd_effects(r, ctx, cmd, slot, &vis); // cavity, shadow, outline
        if (r->grass) { // grass fields (after the effects: the blades shade and take the shadow themselves)
            rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis);
            grass_gpu_draw(r->grass, ctx, cmd, s, v);
        }
        if (r->crowd) { // crowds (not in Rendered: the render has them)
            rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis);
            crowd_gpu_draw(r->crowd, ctx, cmd, s, v);
            const CrowdDebugVert *nt, *nl; // the navmesh and its flow, when a Navmesh node shows them
            int ntc, nlc;
            crowd_nav_debug(s, &nt, &ntc, &nl, &nlc);
            if (ntc) rnd_draw_world_verts(r, ctx, cmd, v, (const LineVertex*)nt, (uint32_t)ntc, true, 1.0f);
            if (nlc) rnd_draw_world_verts(r, ctx, cmd, v, (const LineVertex*)nl, (uint32_t)nlc, false, 1.5f);
            if (ntc || nlc) rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis);
        }
        rain_gpu_draw(r->rain, ctx, cmd, s, v, v->h * v->fb_scale_y);
        if (s->rain.enabled) rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis); // the rain bound its own set 0
    }
}

// The scenes embedded in this one (scene_embed.h): their objects where the embeds put them, lit as Solid shows them
// (Material Preview too: their materials' programs belong to the other scene). Rendered: the render has them.
static void draw_embeds(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit,
                        int slot, const OverlayVis* vis, bool see_through, vec3 light) {
    if (v->shading != VP_SOLID && v->shading != VP_MATERIAL) return;
    Scene* xs[TL_MAX_EMBEDS];
    int n = scene_embed_view_scenes(s, xs, TL_MAX_EMBEDS);
    if (!n) return;
    View3D vv = *v;
    if (vv.shading == VP_MATERIAL) {
        vv.shading = VP_SOLID;
        vv.solid_color = SOLID_COLOR_MATERIAL;
    }
    if (solid_color_textured(vv.solid_color) || vv.solid_color == SOLID_COLOR_ATTRIBUTE) vv.solid_color = SOLID_COLOR_MATERIAL;
    rnd_view_bind(r, ctx, cmd, v, slot, edit, vis);
    for (int k = 0; k < n; k++) {
        Scene* x = xs[k];
        for (int i = 0; i < x->object_count; i++) {
            Object* o = &x->objects[i];
            if (object_has_mesh(o) && o->mesh < x->mesh_cap) sync_mesh(r, ctx, &x->meshes[o->mesh]);
        }
        draw_surfaces(r, ctx, cmd, x, &vv, NULL, vis, see_through, light);
    }
}

static void draw_view(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit,
                      int slot, const ViewImage* image) {
    int px, py, pw, ph;
    renderer_view_pixels(v, &px, &py, &pw, &ph);
    VkViewport viewport = { (float)px, (float)py, (float)pw, (float)ph, 0.0f, 1.0f };
    VkRect2D scissor;
    scissor.offset.x = px < 0 ? 0 : px;
    scissor.offset.y = py < 0 ? 0 : py;
    int sw = px + pw - scissor.offset.x, sh = py + ph - scissor.offset.y;
    if (scissor.offset.x + sw > (int)ctx->extent.width) sw = (int)ctx->extent.width - scissor.offset.x;
    if (scissor.offset.y + sh > (int)ctx->extent.height) sh = (int)ctx->extent.height - scissor.offset.y;
    if (pw <= 0 || ph <= 0 || sw <= 0 || sh <= 0) return;
    scissor.extent.width = (uint32_t)sw;
    scissor.extent.height = (uint32_t)sh;
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    VkDeviceSize zero = 0;
    int mode = edit ? edit->mode : MODE_OBJECT;
    int mode_object = edit && edit->object >= 0 && edit->object < s->object_count ? edit->object : -1;
    bool editing = mode == MODE_EDIT && mode_object >= 0;
    int paint_arm = edit && mode == MODE_WEIGHT_PAINT ? edit->paint_armature : -1;

    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!object_has_mesh(o)) continue;
        Mesh* m = &s->meshes[o->mesh];
        sync_mesh(r, ctx, m);
        // The deformed copy's buffers, unless the GPU skinning draws it (computed now if it was left for later)
        bool painted = (mode == MODE_WEIGHT_PAINT || mode == MODE_VERTEX_PAINT) && i == mode_object;
        if (m->deform_on && m->deformed && o->visible && !view_skinned(r, s, v, o, painted))
            sync_mesh(r, ctx, (Mesh*)object_eval_mesh(s, o));
    }

    OverlayVis vis = overlay_visibility(&v->ov, &v->shade, v->show_grid, v->show_bones, v->shading, v->xray, editing);
    bool see_through = shading_xray(&v->shade, v->shading, v->xray);
    // Camera-relative key light (upper left, toward the viewer), like Blender's studio lighting: the overlays' meshes.
    vec3 light = v3_norm(v3_add(v3_add(v3_scale(v->right, -0.35f), v3_scale(v->up, 0.55f)), v3_scale(v->forward, -0.75f)));
    rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis);

    // 1. The shading: the rendered image, Material Preview's world, the lit meshes, or the wireframe's hidden faces.
    // With the camera's depth of field (renderer_dof.c) the scene was drawn before the pass and blurred: its image here,
    // the meshes' depth for the overlays.
    ViewImage dof_img;
    bool dof = rnd_dof_image(r, ctx, slot, &dof_img);
    if (dof) {
        rnd_view_background(r, cmd, v, &dof_img, s->render.world_color);
        rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis);
        draw_depth_only(r, cmd, s, v, edit, false);
        rain_gpu_draw(r->rain, ctx, cmd, s, v, v->h * v->fb_scale_y); // over the rendered image, behind its surfaces
        if (s->rain.enabled) rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis); // the rain bound its own set 0
    } else {
        draw_scene_part(r, ctx, cmd, s, v, edit, slot, image, &vis, see_through, light, 0);
        draw_embeds(r, ctx, cmd, s, v, edit, slot, &vis, see_through, light);
    }
    if (vis.bones && v->fade_geometry && mode == MODE_POSE && v->fade_alpha > 0.0f)
        draw_fade_geometry(r, ctx, cmd, v->fade_alpha);
    // The Retopology overlay: the edited mesh's faces see-through over the target, pulled toward the eye
    if (edit && edit->retopo && editing && s->objects[mode_object].type == OBJ_MESH && s->objects[mode_object].visible) {
        Object* o = &s->objects[mode_object];
        const Mesh* dm = object_eval_mesh(s, o);
        if (dm && dm->vbo.buffer && dm->ibo.buffer && dm->rindex_count) {
            static const float RETOPO_FACE[3] = { 0.35f, 0.6f, 1.0f };
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->mesh_tint_pipeline);
            float blend[4] = { 0.0f, 0.0f, 0.0f, edit->retopo_alpha };
            vkCmdSetBlendConstants(cmd, blend);
            rnd_mesh_push(cmd, r->layout, v, retopo_pull(v, object_matrix(o), edit->retopo_offset), light, RETOPO_FACE);
            vkCmdBindVertexBuffers(cmd, 0, 1, &dm->vbo.buffer, &zero);
            vkCmdBindIndexBuffer(cmd, dm->ibo.buffer, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(cmd, dm->rindex_count, 1, 0, 0, 0);
        }
    }
    // Hair strands and scattered objects (not in Rendered: the render has them); the guides in Sculpt Mode always
    if (!dof) hair_gpu_draw(r, ctx, cmd, s, v, edit, light, v->shading != VP_RENDERED);
    if (edit && edit->pick && edit->pick_bone >= 0 && mode == MODE_POSE) draw_pick_highlight(r, ctx, cmd, s, v, edit, light);
    if (vis.wireframe) draw_wireframes(r, ctx, cmd, s, v, edit, &vis);
    if (dof) part_render_draw(r->particles, ctx, cmd, s, v, false, vis.extras); // the force fields (the particles were blurred)
    else draw_scene_part(r, ctx, cmd, s, v, edit, slot, image, &vis, see_through, light, 1);
    // Gaussian splats: after the meshes, blended back to front by depth (renderer_splat.c), then set 0 back
    if (!dof && r->splats) {
        splat_renderer_draw(r->splats, ctx, cmd, v, slot);
        rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis);
    }
    // Grease Pencil: over the meshes and volumes, depth tested, before the overlays; the onion skins as the view says
    if (r->gpencil) {
        gp_view_draw_slot(r->gpencil, r, ctx, cmd, s, v, slot, edit && edit->gp_onion && v->show_gp_onion);
        if (mode == MODE_EDIT_GPENCIL) { // Edit Mode: the selected strokes, Blender's orange (linear)
            static const float selected[4] = { 1.0f, 0.332f, 0.0f, 1.0f };
            gp_view_draw_selection(r->gpencil, r, ctx, cmd, s, v, edit->object, selected);
        }
        rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis);
    }
    // Reference images in the scene (Default image empties: depth tested and written), then in front of it
    if (vis.extras) {
        refimage_view_draw(r->refimg, r, ctx, cmd, s, v, REFIMG_PASS_SCENE);
        refimage_view_draw(r->refimg, r, ctx, cmd, s, v, REFIMG_PASS_FRONT);
        rnd_view_bind(r, ctx, cmd, v, slot, edit, &vis); // set 0 back for the passes after
    }

    // 2. Lines: grid, camera and light gizmos, empties, the selected meshes' edges, relationship lines
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->line_pipeline);
    vkCmdSetLineWidth(cmd, 1.0f);
    if (r->grid.buffer && (vis.floor || vis.axis[0] || vis.axis[1] || vis.axis[2])) {
        float fade[4] = { v->eye.x, v->eye.y, v->eye.z, v->grid_fade };
        rnd_line_push(cmd, r->layout, v->viewproj, COLOR_WHITE, fade, false, v->ortho, 0.0f);
        vkCmdBindVertexBuffers(cmd, 0, 1, &r->grid.buffer, &zero);
        if (vis.floor) {
            vkCmdDraw(cmd, r->grid_lines, 1, 0, 0);
            for (int k = 0; k < 2; k++) // the center lines where an axis is off
                if (!vis.axis[k]) vkCmdDraw(cmd, 2, 1, r->grid_lines + 2 * (uint32_t)k, 0);
        }
        for (int k = 0; k < 3; k++)
            if (vis.axis[k]) vkCmdDraw(cmd, 2, 1, r->grid_lines + 4 + 2 * (uint32_t)k, 0);
    }

    float wide = ctx->wide_lines ? 2.0f : 1.0f;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->visible || (editing && rnd_in_mode(s, edit, i)) || o->type == OBJ_ARMATURE || (mode == MODE_SCULPT && i == mode_object)) continue;
        mat4 mvp = mat4_mul(v->viewproj, object_matrix(o));
        const float* col = o->selected ? (i == s->active ? COLOR_ACTIVE : COLOR_SELECTED) : COLOR_GIZMO;
        vkCmdSetLineWidth(cmd, o->selected ? wide : 1.0f);
        if (object_has_mesh(o) && s->meshes[o->mesh].loose_count &&
            !((mode == MODE_WEIGHT_PAINT || mode == MODE_VERTEX_PAINT) && i == mode_object)) { // loose edges always show, in the wire color
            ShapeGeo* g = shape_geo_get(r, ctx, object_eval_mesh(s, o));
            if (g && g->wire.buffer && g->loose_count) {
                rnd_line_push(cmd, r->layout, mvp, col, NULL, true, v->ortho, 0.0f);
                vkCmdBindVertexBuffers(cmd, 0, 1, &g->wire.buffer, &zero);
                vkCmdDraw(cmd, g->loose_count * 2, 1, 0, 0);
            }
        }
        if (o->type == OBJ_MESH || o->type == OBJ_CURVE) {
            static const float XRAY_WIRE[4] = { 0.0f, 0.0f, 0.0f, 0.45f };
            bool wire_obj = o->display_type != DISPLAY_SOLID;
            // The selected meshes' edges (their style asks for them), the wire objects', the unselected ones in X-ray;
            // the wireframes already drew every mesh
            bool sel_edges = o->selected && vis.sel_wire;
            bool xray_edges = see_through && v->shading != VP_WIREFRAME && !vis.wireframe;
            if ((!sel_edges && !wire_obj && !xray_edges) || o->mesh < 0 || ((mode == MODE_WEIGHT_PAINT || mode == MODE_VERTEX_PAINT) && i == mode_object))
                continue;
            if (vis.wireframe && !wire_obj && !sel_edges) continue;
            if (view_proxy(v, edit, &s->meshes[o->mesh], false) != PROXY_OFF) continue; // no wires on proxies
            bool skinned = !view_textured(r, s, v, o) && renderer_skinned_lines(r, s, o);
            const Mesh* dm = skinned ? &s->meshes[o->mesh] : object_eval_mesh(s, o);
            const float* wc = sel_edges || wire_obj ? col : XRAY_WIRE;
            if (!skinned && lines_ready(dm)) { // the positions and edges renderer_prepare keeps in device memory
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->edit_wire_pipeline);
                vkCmdSetLineWidth(cmd, o->selected ? wide : 1.0f);
                rnd_line_push(cmd, r->layout, mvp, wc, wc, true, v->ortho, 0.0f);
                VkBuffer vbs[2] = { dm->ov_pos.buffer, r->white.buffer };
                VkDeviceSize offs[2] = { 0, 0 };
                vkCmdBindVertexBuffers(cmd, 0, 2, vbs, offs);
                vkCmdBindIndexBuffer(cmd, dm->ov_eidx.buffer, 0, VK_INDEX_TYPE_UINT32);
                vkCmdDrawIndexed(cmd, dm->edge_count * 2, 1, 0, 0, 0);
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->line_pipeline);
                continue;
            }
            if (!skinned) sync_edges(r, ctx, (Mesh*)dm);
            VkBuffer eb = skinned ? skin_gpu_lines(dm->skin) : dm->ebo.buffer;
            if (!eb) continue;
            rnd_line_push(cmd, r->layout, mvp, wc, NULL, true, v->ortho, 0.0f);
            vkCmdBindVertexBuffers(cmd, 0, 1, &eb, &zero);
            vkCmdDraw(cmd, dm->edge_count * 2, 1, 0, 0);
        } else if (!vis.extras || o->type == OBJ_GPENCIL) {
            continue; // cameras, lights and empties are the Extras overlay (Grease Pencil: renderer_gpencil.c)
        } else if (o->type == OBJ_LIGHT) {
            draw_light_gizmo(r, cmd, v, o, col);
        } else if (o->type == OBJ_VOLUME) {
            vol_render_box_lines(r->volumes, ctx, cmd, r, s, i, mvp, col, v->ortho);
        } else if (object_is_image_empty(o)) { // the image's frame (Blender draws it in the object's color)
            vec3 c[4];
            scene_image_empty_corners(s, o, c);
            vkCmdBindVertexBuffers(cmd, 0, 1, &r->unit_line.buffer, &zero);
            for (int e = 0; e < 4; e++) {
                vec3 a = c[e], b = c[(e + 1) & 3];
                mat4 seg = mat4_identity(); // the unit +Y segment onto a -> b
                seg.m[4] = b.x - a.x, seg.m[5] = b.y - a.y, seg.m[6] = b.z - a.z;
                seg.m[12] = a.x, seg.m[13] = a.y, seg.m[14] = a.z;
                rnd_line_push(cmd, r->layout, mat4_mul(v->viewproj, seg), col, NULL, false, v->ortho, 0.0f);
                vkCmdDraw(cmd, 2, 1, 0, 0);
            }
        } else if (o->type == OBJ_EMPTY) {
            float sz = o->empty_size > 0.0f ? o->empty_size : 1.0f;
            rnd_line_push(cmd, r->layout, mat4_mul(mvp, mat4_scale(v3(sz, sz, sz))), col, NULL, false, v->ortho, 0.0f);
            vkCmdBindVertexBuffers(cmd, 0, 1, &r->empty_axes.buffer, &zero);
            vkCmdDraw(cmd, r->empty_axes_count, 1, 0, 0);
        } else if (o->type == OBJ_CAMERA) {
            // its frame for the lens, sensor, shift and display size (renderer_camera.c)
            rnd_camera_shape(r, ctx, cmd, v, s, i, col, o->selected ? wide : 1.0f);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->line_pipeline);
        }
    }
    // The focus planes and depth of field limits of the cameras with depth of field (renderer_camera.c)
    rnd_camera_focus(r, ctx, cmd, v, s, vis.camera_focus, vis.camera_dof_limits);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->line_pipeline);
    // Relationship lines: dashed, from each child to its parent (or the parent bone's tail).
    vkCmdSetLineWidth(cmd, 1.0f);
    vkCmdBindVertexBuffers(cmd, 0, 1, &r->unit_line.buffer, &zero);
    for (int i = 0; vis.relations && i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->visible || o->parent < 0 || o->parent >= s->object_count || !s->objects[o->parent].visible) continue;
        mat4 pw = scene_parent_world(s, o);
        vec3 a = object_world_pos(o), b = v3(pw.m[12], pw.m[13], pw.m[14]);
        mat4 seg = mat4_identity(); // maps the unit +Y segment onto a -> b
        seg.m[4] = b.x - a.x;
        seg.m[5] = b.y - a.y;
        seg.m[6] = b.z - a.z;
        seg.m[12] = a.x;
        seg.m[13] = a.y;
        seg.m[14] = a.z;
        float ax, ay, bx, by, dashes = 8.0f;
        if (view3d_project(v, a, &ax, &ay) && view3d_project(v, b, &bx, &by)) // a dash every ~8 px
            dashes = fmaxf(1.0f, sqrtf((bx - ax) * (bx - ax) + (by - ay) * (by - ay)) / (8.0f * (edit ? edit->ui_scale : 1.0f)));
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->line_pipeline);
        rnd_line_push(cmd, r->layout, mat4_mul(v->viewproj, seg), RELATION_LINE, NULL, false, v->ortho, 0.0f);
        float params_w[1] = { dashes };
        vkCmdPushConstants(cmd, r->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           (uint32_t)offsetof(LinePush, params) + 3 * sizeof(float), sizeof params_w, params_w);
        vkCmdDraw(cmd, 2, 1, 0, 0);
    }

    // 3. The selection outline (visible, then the hidden parts faded), from the view's prepass
    if (vis.outline) rnd_selection_outline(r, ctx, cmd, slot);

    // 4. Edit-mode overlay of the edited objects (multi-object Edit Mode: each of them)
    if (editing && vis.edit_mesh) {
        for (int i = 0; i < s->object_count; i++) {
            if (!rnd_in_mode(s, edit, i)) continue;
            Object* o = &s->objects[i];
            if (!o->visible) continue;
            if (o->type == OBJ_CURVE) draw_curve_edit(r, ctx, cmd, s, v, edit, o);
            else if (o->type == OBJ_MESH) draw_edit_mesh(r, ctx, cmd, s, v, edit, &vis, o);
        }
    }

    if (edit && edit->merge && edit->merge->merged)
        draw_merge_preview(r, ctx, cmd, v, edit->merge, edit->ui_scale > 0.0f ? edit->ui_scale : 1.0f);

    // 5. Armatures, those In Front last over a cleared depth (also the one being painted with, so its bones can
    // be picked through the mesh).
    for (int front = 0; front < 2; front++) {
        bool cleared = false;
        for (int i = 0; i < s->object_count; i++) {
            Object* o = &s->objects[i];
            const Armature* a = object_armature_c(s, o);
            if (!o->visible || !a || a->bone_count == 0) continue;
            if ((a->in_front || i == paint_arm) != (front == 1)) continue;
            if (front && !cleared) {
                clear_depth(cmd, scissor);
                cleared = true;
            }
            BoneDrawMode bm = BONES_OBJECT;
            if (i == mode_object && mode == MODE_POSE) bm = BONES_POSE;
            else if (mode == MODE_EDIT && rnd_in_mode(s, edit, i)) bm = BONES_EDIT;
            else if (i == paint_arm) bm = BONES_POSE;
            // The Bones overlay is off (the armature being edited still shows, unless every overlay is off)
            if (!vis.bones && !(bm == BONES_EDIT && v->ov.show)) continue;
            const float* col = o->selected ? (i == s->active ? COLOR_ACTIVE : COLOR_SELECTED) : COLOR_GIZMO;
            bool through = v->bones_over && !front && !see_through;
            if (through) draw_armature_through(r, ctx, cmd, s, v, o, a, bm, col, light);
            else if (!front && bm != BONES_OBJECT && !see_through) draw_armature_ghost(r, ctx, cmd, s, v, o, a, bm);
            draw_armature(r, ctx, cmd, s, v, o, a, bm, col, light);
        }
    }
}

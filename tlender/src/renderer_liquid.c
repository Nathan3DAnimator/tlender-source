// The liquids in the viewport (liquid.h's display data): the particles as round points sized in metres and coloured by
// velocity / viscosity / age, the whitewater (spray, foam, bubbles) and the domain's box. The surface itself is the
// domain's evaluated mesh, which the renderer draws like any mesh (with its material in Material Preview).
// Each domain keeps one vertex buffer per frame in flight, refilled only when its display serial changes.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "liquid.h"
#include "renderer_internal.h"
#include "renderer_liquid.h"
#include "scene.h"

static const uint32_t lpoint_vert_spv[] =
#include "liquid_point.vert.inc"
    ;
static const uint32_t lpoint_frag_spv[] =
#include "liquid_point.frag.inc"
    ;

#define LV_DOMAINS 16

typedef struct LvSlot {
    GpuBuffer buf;
    void* map;
    uint32_t cap, count, ww_first, ww_count; // vertices; the whitewater after the particles
    uint32_t serial;
    bool valid;
} LvSlot;

typedef struct LvDomain {
    uint32_t key; // the display serial's owner (0 free)
    int object;
    LvSlot slot[TL_FRAMES_IN_FLIGHT];
    int unused; // frames not drawn
} LvDomain;

struct LiquidView {
    VkPipeline points;
    LvDomain dom[LV_DOMAINS];
    GpuBuffer box[TL_FRAMES_IN_FLIGHT]; // the domains' boxes (12 lines each)
    void* box_map[TL_FRAMES_IN_FLIGHT];
};

LiquidView* liquid_view_create(VkCtx* ctx, VkPipelineLayout line_layout) {
    LiquidView* lv = (LiquidView*)calloc(1, sizeof *lv);
    if (!lv) return NULL;
    PipelineDesc d = { 0 };
    d.vs = lpoint_vert_spv;
    d.vs_size = sizeof lpoint_vert_spv;
    d.fs = lpoint_frag_spv;
    d.fs_size = sizeof lpoint_frag_spv;
    d.topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    d.stride = sizeof(LineVertex);
    d.attrs[0] = (VkVertexInputAttributeDescription){ 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 };
    d.attrs[1] = (VkVertexInputAttributeDescription){ 1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(float) * 3 };
    d.depth_write = true;
    lv->points = rnd_make_pipeline(ctx, line_layout, &d);
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++) {
        if (gpu_buffer_create(ctx, &lv->box[i], NULL, sizeof(LineVertex) * 24 * LV_DOMAINS, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
            vkMapMemory(ctx->device, lv->box[i].memory, 0, VK_WHOLE_SIZE, 0, &lv->box_map[i]);
    }
    return lv;
}

static void slot_free(VkCtx* ctx, LvSlot* sl) {
    if (sl->buf.buffer) {
        if (sl->map) vkUnmapMemory(ctx->device, sl->buf.memory);
        gpu_buffer_destroy(ctx, &sl->buf);
    }
    memset(sl, 0, sizeof *sl);
}

void liquid_view_destroy(LiquidView* lv, VkCtx* ctx) {
    if (!lv) return;
    for (int d = 0; d < LV_DOMAINS; d++)
        for (int k = 0; k < TL_FRAMES_IN_FLIGHT; k++) slot_free(ctx, &lv->dom[d].slot[k]);
    for (int i = 0; i < TL_FRAMES_IN_FLIGHT; i++)
        if (lv->box[i].buffer) {
            if (lv->box_map[i]) vkUnmapMemory(ctx->device, lv->box[i].memory);
            gpu_buffer_destroy(ctx, &lv->box[i]);
        }
    if (lv->points) vkDestroyPipeline(ctx->device, lv->points, NULL);
    free(lv);
}

// A 0..1 value as a colour: velocity deep blue -> cyan -> white (LiquiGen's and Mantaflow's), viscosity yellow -> red,
// age green -> dark, plain one blue.
static void ramp(int color_by, float t, float c[4]) {
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    static const float VEL[3][3] = { { 0.03f, 0.16f, 0.55f }, { 0.10f, 0.65f, 0.95f }, { 0.95f, 0.98f, 1.0f } };
    static const float VIS[3][3] = { { 0.95f, 0.85f, 0.25f }, { 0.90f, 0.45f, 0.10f }, { 0.65f, 0.08f, 0.05f } };
    static const float AGE[3][3] = { { 0.40f, 0.95f, 0.45f }, { 0.15f, 0.55f, 0.35f }, { 0.05f, 0.18f, 0.20f } };
    const float(*g)[3] = color_by == LIQ_COLOR_VISCOSITY ? VIS : color_by == LIQ_COLOR_AGE ? AGE : VEL;
    if (color_by == LIQ_COLOR_PLAIN) {
        c[0] = 0.18f, c[1] = 0.45f, c[2] = 0.90f, c[3] = 1.0f;
        return;
    }
    float x = t * 2.0f;
    int i = x >= 1.0f ? 1 : 0;
    float f = x - (float)i;
    for (int k = 0; k < 3; k++) c[k] = g[i][k] + (g[i + 1][k] - g[i][k]) * f;
    c[3] = 1.0f;
}

static LvDomain* domain_slot(LiquidView* lv, uint32_t key, int object) {
    LvDomain* free_one = NULL;
    for (int i = 0; i < LV_DOMAINS; i++) {
        if (lv->dom[i].key == key && lv->dom[i].object == object) return &lv->dom[i];
        if (!lv->dom[i].key && !free_one) free_one = &lv->dom[i];
    }
    if (free_one) {
        free_one->key = key;
        free_one->object = object;
    }
    return free_one;
}

static bool fill_slot(VkCtx* ctx, LvSlot* sl, const LiquidDisplayData* dd) {
    uint32_t n = (uint32_t)dd->count + (uint32_t)dd->ww_count;
    if (n > sl->cap) {
        // grown only when no frame in flight still reads it: this slot is the current frame's, already waited for
        slot_free(ctx, sl);
        uint32_t cap = 65536;
        while (cap < n) cap *= 2;
        if (!gpu_buffer_create(ctx, &sl->buf, NULL, (VkDeviceSize)cap * sizeof(LineVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
            return false;
        vkMapMemory(ctx->device, sl->buf.memory, 0, VK_WHOLE_SIZE, 0, &sl->map);
        sl->cap = cap;
    }
    LineVertex* out = (LineVertex*)sl->map;
    if (!out && n) return false;
    for (int i = 0; i < dd->count; i++) {
        memcpy(out[i].pos, dd->pos + 3 * i, sizeof out[i].pos);
        ramp(dd->color_by, dd->value ? dd->value[i] : 0.0f, out[i].col);
    }
    static const float WW[3][4] = { { 1.0f, 1.0f, 1.0f, 1.0f }, { 0.86f, 0.90f, 0.93f, 1.0f }, { 0.62f, 0.82f, 0.98f, 1.0f } };
    for (int i = 0; i < dd->ww_count; i++) {
        LineVertex* v = &out[dd->count + i];
        memcpy(v->pos, dd->ww_pos + 3 * i, sizeof v->pos);
        int t = dd->ww_type ? dd->ww_type[i] : 0;
        memcpy(v->col, WW[t < 3 ? t : 0], sizeof v->col);
    }
    sl->count = (uint32_t)dd->count;
    sl->ww_first = (uint32_t)dd->count;
    sl->ww_count = (uint32_t)dd->ww_count;
    sl->serial = dd->serial;
    sl->valid = true;
    return true;
}

static float px_per_metre(const View3D* v) { return 0.5f * v->proj.m[5] * v->h * v->fb_scale_y; }

void liquid_view_draw(LiquidView* lv, Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, bool boxes) {
    if (!lv || !lv->points) return;
    int n = liquid_domain_count(s);
    uint32_t frame = ctx->frame % TL_FRAMES_IN_FLIGHT;
    for (int i = 0; i < LV_DOMAINS; i++) lv->dom[i].unused++;
    LineVertex* box = (LineVertex*)lv->box_map[frame];
    uint32_t nbox = 0;
    VkDeviceSize zero = 0;
    float scale = px_per_metre(v);
    for (int k = 0; k < n; k++) {
        int o = liquid_domain_object(s, k);
        if (o < 0 || o >= s->object_count || !s->objects[o].visible) continue;
        LiquidDisplayData dd;
        if (!liquid_display(s, o, &dd)) continue;
        if (boxes && box && nbox + 24 <= 24 * LV_DOMAINS) { // the domain's bounds, as Blender draws a fluid domain
            static const float BOX_COL[4] = { 0.05f, 0.05f, 0.05f, 0.85f };
            static const float SEL_COL[4] = { 1.0f, 0.55f, 0.1f, 1.0f };
            const float* col = s->objects[o].selected ? SEL_COL : BOX_COL;
            for (int e = 0; e < 12; e++) {
                static const int E[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 },
                                              { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
                for (int q = 0; q < 2; q++) {
                    int c = E[e][q];
                    LineVertex* lvx = &box[nbox++];
                    lvx->pos[0] = (c & 1) ? dd.hi.x : dd.lo.x;
                    lvx->pos[1] = (c & 2) ? dd.hi.y : dd.lo.y;
                    lvx->pos[2] = (c & 4) ? dd.hi.z : dd.lo.z;
                    memcpy(lvx->col, col, sizeof lvx->col);
                }
            }
        }
        if (v->shading == VP_RENDERED) continue; // the render has them
        if (dd.count + dd.ww_count <= 0) continue;
        LvDomain* dm = domain_slot(lv, (uint32_t)(k + 1) * 2654435761u ^ (uint32_t)o, o);
        if (!dm) continue;
        dm->unused = 0;
        LvSlot* sl = &dm->slot[frame];
        if (!sl->valid || sl->serial != dd.serial || sl->count != (uint32_t)dd.count || sl->ww_count != (uint32_t)dd.ww_count)
            if (!fill_slot(ctx, sl, &dd)) continue;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, lv->points);
        vkCmdBindVertexBuffers(cmd, 0, 1, &sl->buf.buffer, &zero);
        float max_px = ctx->large_points ? 64.0f : 1.0f;
        if (sl->count) {
            LinePush p;
            memset(&p, 0, sizeof p);
            { mat4 mvp = mat4_mul(v->viewproj, dd.xf); memcpy(p.mvp, mvp.m, sizeof p.mvp); }
            p.color[0] = p.color[1] = p.color[2] = p.color[3] = 1.0f;
            p.params[0] = dd.point_size * scale * 2.0f, p.params[1] = v->ortho ? 1.0f : 0.0f;
            p.params[2] = 1.0f, p.params[3] = max_px;
            vkCmdPushConstants(cmd, r->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
            vkCmdDraw(cmd, sl->count, 1, 0, 0);
        }
        if (sl->ww_count) {
            LinePush p;
            memset(&p, 0, sizeof p);
            { mat4 mvp = mat4_mul(v->viewproj, dd.xf); memcpy(p.mvp, mvp.m, sizeof p.mvp); }
            p.color[0] = p.color[1] = p.color[2] = p.color[3] = 1.0f;
            p.params[0] = dd.ww_size[0] * scale * 2.0f, p.params[1] = v->ortho ? 1.0f : 0.0f;
            p.params[2] = 1.0f, p.params[3] = max_px;
            vkCmdPushConstants(cmd, r->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
            vkCmdDraw(cmd, sl->ww_count, 1, sl->ww_first, 0);
        }
    }
    if (nbox) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->line_pipeline);
        rnd_line_push(cmd, r->layout, v->viewproj, (const float[4]){ 1, 1, 1, 1 }, NULL, true, v->ortho, 1.0f);
        if (ctx->wide_lines) vkCmdSetLineWidth(cmd, 1.0f);
        vkCmdBindVertexBuffers(cmd, 0, 1, &lv->box[frame].buffer, &zero);
        vkCmdDraw(cmd, nbox, 1, 0, 0);
    }
}

void liquid_view_collect(LiquidView* lv, VkCtx* ctx) {
    if (!lv) return;
    // a domain not drawn for a while gives its buffers back (after the frames in flight)
    for (int i = 0; i < LV_DOMAINS; i++) {
        LvDomain* dm = &lv->dom[i];
        if (dm->key && dm->unused > 600) {
            for (int k = 0; k < TL_FRAMES_IN_FLIGHT; k++) slot_free(ctx, &dm->slot[k]);
            dm->key = 0;
            dm->unused = 0;
        }
    }
}

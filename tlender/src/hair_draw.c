// Hair in the viewport, the renderer's side (hair_gpu.h): each frame's update of the visible hairs and their draws.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "hair_gpu_internal.h"
#include "hair_shade.h"
#include "overlay.h"
#include "platform.h"
#include "renderer.h"
#include "scene.h"
#include "view3d.h"

void hair_gpu_prepare(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s) {
    HairDevice* d = &r->hair;
    d->made = 0;
    if (!d->ok) return;
    d->lines_used = 0; // this frame's guide lines start over
    double t0 = tl_time_seconds();
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        Hair* h = object_hair(s, o);
        if (!h || !o->visible) continue;
        int si = hair_surface_object(s, h);
        if (si < 0) continue;
        const Object* so = &s->objects[si];
        Mesh* rest = &s->meshes[so->mesh];
        if (!hair_runtime(h, rest)) continue;
        HairGpu* g = hg_gpu_get(d, h);
        if (!g) continue;
        g->last_frame = d->frame;
        HairIn in;
        memset(&in, 0, sizeof in);
        in.h = h;
        in.rest = rest;
        if (h->kind == HAIR_STRANDS && hair_cpu_strands(h)) { // only the guides (or a .blend particle system): the CPU makes them, on the posed surface
            uint64_t dk = 0;
            in.def = hair_surface_def(s, h, so, &dk); // also a stack that changes the topology (Subdivision, then Armature)
            in.def_key = hg_fnv(hg_fnv(13, &dk, sizeof dk), &in.def, sizeof in.def);
        } else if (renderer_skinned(r, s, so) && rest->skin) { // the skinned positions, already on the GPU
            in.def_buf = skin_gpu_positions(rest->skin);
            in.def_key = hg_fnv(hg_fnv(7, &rest->deform_serial, sizeof rest->deform_serial), &in.def_buf, sizeof in.def_buf);
        } else if (rest->deform_on && rest->deformed && rest->deformed->vert_count == rest->vert_count) {
            const Mesh* e = object_eval_mesh(s, so); // computed now when it waited for the GPU
            in.def = e && e->vert_count == rest->vert_count ? e->co : NULL;
            in.def_key = hg_fnv(hg_fnv(9, &rest->deform_serial, sizeof rest->deform_serial), &in.def, sizeof in.def);
        } else {
            uint64_t dk = 0; // a modifier stack: its vertices with the same topology, else the Armature's here
            in.def = hair_surface_def(s, h, so, &dk);
            if (in.def) in.def_key = hg_fnv(11, &dk, sizeof dk);
        }
        hg_gpu_update(d, g, cmd, ctx->frame, &in);
        // the material modes' per-strand colors (the surface's; mode own: its material at the roots' UVs while some view
        // is textured: Material Preview, Solid > Texture), a dummy without them
        int own = r->textured_views && h->mat_mode == HAIR_MAT_OWN && o->slot_count > 0 ? object_material(o, 0) : -1;
        const HairShade* sh = h->kind == HAIR_STRANDS ? hair_shade_viewport(s, h, own) : NULL;
        hg_colors_sync(d, g, sh ? sh->color : NULL, sh ? sh->count : 0, sh ? sh->key : 0);
    }
    d->update_ms = (tl_time_seconds() - t0) * 1e3;
}

static void draw_push(VkCommandBuffer cmd, VkPipelineLayout layout, const View3D* v, mat4 model, vec3 light,
                      const float* color, float extra) {
    mat4 mvp = mat4_mul(v->viewproj, model), inv;
    if (!mat4_inverse(model, &inv)) inv = mat4_identity();
    DrawPush p;
    memcpy(p.mvp, mvp.m, sizeof p.mvp);
    float* cols[3] = { p.n0, p.n1, p.n2 };
    for (int c = 0; c < 3; c++) {
        cols[c][0] = inv.m[0 * 4 + c];
        cols[c][1] = inv.m[1 * 4 + c];
        cols[c][2] = inv.m[2 * 4 + c];
    }
    p.n0[3] = light.x, p.n1[3] = light.y, p.n2[3] = light.z;
    p.color[0] = color[0], p.color[1] = color[1], p.color[2] = color[2];
    p.color[3] = extra;
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
}

static void bind_draw_set(HairDevice* d, HairGpu* g, VkCommandBuffer cmd, uint32_t slot, VkBuffer buf) {
    uint32_t s2 = slot % HG_SLOTS;
    if (g->dset_buf[s2] != buf) {
        hg_write_set(d, g->dset[s2], 0, buf);
        g->dset_buf[s2] = buf;
    }
    if (g->colors.buf && g->dset_colors[s2] != g->colors.buf) {
        hg_write_set(d, g->dset[s2], 1, g->colors.buf);
        g->dset_colors[s2] = g->colors.buf;
    }
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, d->draw_layout, 0, 1, &g->dset[s2], 0, NULL);
}

// The renderer's line pipeline push constants (renderer.c's LinePush)
typedef struct GuidePush {
    float mvp[16];
    float color[4];
    float cam_fade[4];
    float params[4];
} GuidePush;

// The guides over the strands (Sculpt Mode, or Show Guides): their points on the posed surface, written by the CPU
// into this frame's line buffer, drawn with the renderer's line pipeline a little toward the camera.
static void draw_guides(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, const Object* o, Hair* h,
                        bool sculpt) {
    HairGuides* g = &h->guides;
    if (!g->count || g->pt_count < 2) return;
    const vec3* def = NULL;
    const Mesh* rest = hair_rest_mesh(s, h, &def, NULL);
    if (!rest) return;
    vec3* pts = malloc(sizeof *pts * g->pt_count);
    if (!pts) return;
    if (def) hair_guides_map(h, rest, def, g->pts, pts, false);
    else memcpy(pts, g->pts, sizeof *pts * g->pt_count);
    uint32_t segs = g->pt_count - g->count;
    VkBuffer buf;
    VkDeviceSize off;
    float* w = hg_lines_alloc(&r->hair, ctx->frame, sizeof(float) * 7 * 2 * (VkDeviceSize)segs, &buf, &off);
    if (!w) {
        free(pts);
        return;
    }
    for (uint32_t c = 0; c < g->count; c++) {
        float sel = g->sel[c];
        for (uint32_t i = g->start[c] + 1; i < g->start[c + 1]; i++) {
            float t0 = (float)(i - 1 - g->start[c]) / (float)(g->start[c + 1] - g->start[c] - 1);
            vec3 ends[2] = { pts[i - 1], pts[i] };
            for (int e = 0; e < 2; e++) {
                float t = e ? t0 + 1.0f / (float)(g->start[c + 1] - g->start[c] - 1) : t0;
                w[0] = ends[e].x, w[1] = ends[e].y, w[2] = ends[e].z;
                // sculpt: the selection mask from dark to orange, tips lighter; else a faint white
                w[3] = sculpt ? 0.3f + 0.7f * sel : 1.0f;
                w[4] = sculpt ? 0.25f + 0.4f * sel + 0.3f * t : 1.0f;
                w[5] = sculpt ? 0.15f + 0.3f * t : 1.0f;
                w[6] = sculpt ? 1.0f : 0.55f;
                w += 7;
            }
        }
    }
    free(pts);
    mat4 mvp = mat4_mul(v->viewproj, object_matrix(o));
    GuidePush p;
    memcpy(p.mvp, mvp.m, sizeof p.mvp);
    p.color[0] = p.color[1] = p.color[2] = p.color[3] = 1.0f;
    memset(p.cam_fade, 0, sizeof p.cam_fade);
    p.params[0] = v->ortho ? 0.0f : 0.002f;
    p.params[1] = v->ortho ? 0.00001f : 0.0f;
    p.params[2] = 1.0f;
    p.params[3] = 0.0f;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->line_pipeline);
    vkCmdSetLineWidth(cmd, ctx->wide_lines && sculpt ? 1.5f : 1.0f);
    vkCmdPushConstants(cmd, r->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
    vkCmdBindVertexBuffers(cmd, 0, 1, &buf, &off);
    vkCmdDraw(cmd, segs * 2, 1, 0, 0);
}

void hair_gpu_draw(Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, const EditOverlay* edit,
                   vec3 light, bool strands) {
    // The guides first (Sculpt Mode on this hair, or Show Guides)
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        Hair* h = object_hair(s, o);
        if (!h || !o->visible) continue;
        bool sculpt = edit && edit->mode == MODE_SCULPT_CURVES && edit->object == i;
        if (sculpt || h->show_guides || (h->kind == HAIR_STRANDS && !h->children && o->selected))
            draw_guides(r, ctx, cmd, s, v, o, h, sculpt);
    }
    HairDevice* d = &r->hair;
    if (!strands || !d->ok || !d->draw_ok) return;
    d->drawn_strands = d->drawn_inst = 0;
    static const float SEL_TINT[3] = { 0.95f, 0.46f, 0.06f };
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        const Hair* h = object_hair_c(s, o);
        if (!h || !o->visible) continue;
        HairGpu* g = hg_gpu_find(d, h);
        if (!g || !g->drawn) continue;
        mat4 model = object_matrix(o);
        // The color by the view's shading: the material's (Material color, Material Preview: the hair's own material,
        // or per strand in the surface material modes), Single / Random, else the hair's color
        bool matcolor = v->shading == VP_MATERIAL ||
                        (v->shading == VP_SOLID && (v->solid_color == SOLID_COLOR_MATERIAL || solid_color_textured(v->solid_color)));
        float col[3] = { h->color[0], h->color[1], h->color[2] }, met, rough;
        if (matcolor && o->slot_count > 0) overlay_object_color(s, o, 0, SOLID_COLOR_MATERIAL, &v->shade, col, &met, &rough);
        else if (v->shading == VP_SOLID && (v->solid_color == SOLID_COLOR_SINGLE || v->solid_color == SOLID_COLOR_RANDOM))
            overlay_object_color(s, o, 0, v->solid_color, &v->shade, col, &met, &rough);
        // Per strand: the surface modes in every material view; mode own in the textured ones (like the meshes: Solid >
        // Material shows the material's flat color, Texture and Material Preview its textures)
        bool textured = v->shading == VP_MATERIAL || (v->shading == VP_SOLID && v->solid_color == SOLID_COLOR_TEXTURE);
        bool per_strand = (h->mat_mode != HAIR_MAT_OWN ? matcolor : textured) && g->colors_count > 0;
        if (o->selected) // a touch of the selection color (Blender outlines it; strands are too thin to outline)
            for (int k = 0; k < 3; k++) col[k] = col[k] * 0.7f + SEL_TINT[k] * 0.3f;
        if (g->instances) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, d->inst);
            bind_draw_set(d, g, cmd, ctx->frame, g->out.buf);
            VkDeviceSize zero = 0;
            for (int k = 0; k < h->inst_count; k++) {
                uint32_t first = g->obj_start[k], n = g->obj_start[k + 1] - first;
                if (h->display_fraction < 1.0f) n = (uint32_t)((double)n * (h->display_fraction > 0.0f ? h->display_fraction : 0.0f));
                if (!n) continue;
                const Object* src = NULL;
                for (int j = 0; j < s->object_count && !src; j++)
                    if (s->objects[j].type == OBJ_MESH && s->objects[j].mesh >= 0 && strcmp(s->objects[j].name, h->inst_objects[k]) == 0)
                        src = &s->objects[j];
                if (!src) continue;
                const Mesh* m = &s->meshes[src->mesh];
                if (!m->vbo.buffer || !m->ibo.buffer || !m->rindex_count) continue;
                float c[3] = { src->color[0], src->color[1], src->color[2] };
                if (o->selected)
                    for (int q = 0; q < 3; q++) c[q] = c[q] * 0.7f + SEL_TINT[q] * 0.3f;
                draw_push(cmd, d->draw_layout, v, model, light, c, 1.0f);
                vkCmdBindVertexBuffers(cmd, 0, 1, &m->vbo.buffer, &zero);
                vkCmdBindIndexBuffer(cmd, m->ibo.buffer, 0, VK_INDEX_TYPE_UINT32);
                vkCmdDrawIndexed(cmd, m->rindex_count, n, 0, 0, first);
                d->drawn_inst += n;
            }
            continue;
        }
        // Strands: lines over the points, with fewer segments (and strands) when the hair is small on the screen
        uint32_t step = 1, count = g->drawn;
        if (h->lod) {
            vec3 lo, hi;
            object_world_bounds(s, o, &lo, &hi);
            vec3 c = v3_scale(v3_add(lo, hi), 0.5f);
            float px = view3d_pixel_size(v, c);
            float radius_px = px > 0.0f ? 0.5f * v3_len(v3_sub(hi, lo)) / px : 1e9f;
            if (radius_px < 60.0f) step = 4, count = count / 2;
            else if (radius_px < 200.0f) step = 2;
            if (step > g->segs) step = g->segs;
        }
        uint32_t drawn_segs = g->segs / step;
        if (!drawn_segs || !count) continue;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, d->strands);
        vkCmdSetLineWidth(cmd, 1.0f);
        bind_draw_set(d, g, cmd, ctx->frame, g->out_cpu ? g->cpu_out[g->out_slot].buf : g->out.buf);
        if (per_strand && g->colors_count < count) count = g->colors_count;
        draw_push(cmd, d->draw_layout, v, model, light, col, (float)(g->segs + 256u * step + (per_strand ? 65536u : 0u)));
        vkCmdDraw(cmd, count * drawn_segs * 2, 1, 0, 0);
        d->drawn_strands += count;
    }
}


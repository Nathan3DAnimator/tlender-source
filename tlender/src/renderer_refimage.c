// Reference images in the viewport (refimage.h): the scene camera's background images when looking through it, and
// the image empties. Each one is a quad with the image's texture (the viewport's texture cache: a movie's frame is a
// new revision of its image), alpha blended; the passes put them behind the scene, inside it (depth tested and
// written) or in front of it.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "refimage.h"
#include "render.h"
#include "renderer_internal.h"
#include "renderer_refimage.h"
#include "scene.h"

static const uint32_t refimage_vert_spv[] =
#include "refimage.vert.inc"
    ;
static const uint32_t refimage_frag_spv[] =
#include "refimage.frag.inc"
    ;

typedef struct RefPush {
    float corner[4][4];
    float color[4];
} RefPush;

struct RefImageView {
    VkPipelineLayout layout;
    VkPipeline flat;  // no depth test (back and front)
    VkPipeline depth; // depth tested and written (image empties with Default depth)
    VkPipeline behind; // depth tested, not written: the Rendered view's backgrounds where nothing was drawn
};

RefImageView* refimage_view_create(VkCtx* ctx, VkDescriptorSetLayout tex_layout) {
    RefImageView* rv = calloc(1, sizeof *rv);
    if (!rv) return NULL;
    VkPushConstantRange pc = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(RefPush) };
    VkPipelineLayoutCreateInfo li = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    li.setLayoutCount = 1;
    li.pSetLayouts = &tex_layout;
    li.pushConstantRangeCount = 1;
    li.pPushConstantRanges = &pc;
    if (vkCreatePipelineLayout(ctx->device, &li, NULL, &rv->layout) != VK_SUCCESS) {
        free(rv);
        return NULL;
    }
    PipelineDesc d;
    memset(&d, 0, sizeof d);
    d.vs = refimage_vert_spv;
    d.vs_size = sizeof refimage_vert_spv;
    d.fs = refimage_frag_spv;
    d.fs_size = sizeof refimage_frag_spv;
    d.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    d.no_vertex_input = true;
    d.blend = true;
    d.no_depth_test = true;
    rv->flat = rnd_make_pipeline(ctx, rv->layout, &d);
    d.no_depth_test = false;
    d.depth_write = true;
    rv->depth = rnd_make_pipeline(ctx, rv->layout, &d);
    d.depth_write = false;
    rv->behind = rnd_make_pipeline(ctx, rv->layout, &d);
    return rv;
}

void refimage_view_destroy(RefImageView* rv, VkCtx* ctx) {
    if (!rv) return;
    vkDestroyPipeline(ctx->device, rv->flat, NULL);
    vkDestroyPipeline(ctx->device, rv->depth, NULL);
    vkDestroyPipeline(ctx->device, rv->behind, NULL);
    vkDestroyPipelineLayout(ctx->device, rv->layout, NULL);
    free(rv);
}

static void draw_quad(RefImageView* rv, VkCommandBuffer cmd, VkPipeline pipe, const ViewTex* t, const float clip[4][4],
                      float alpha) {
    RefPush p;
    memcpy(p.corner, clip, sizeof p.corner);
    p.color[0] = p.color[1] = p.color[2] = 1.0f;
    p.color[3] = alpha;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, rv->layout, 0, 1, &t->set, 0, NULL);
    vkCmdPushConstants(cmd, rv->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
    vkCmdDraw(cmd, 4, 1, 0, 0);
}

// The scene camera's backgrounds of one depth (0 back, 1 front), in the camera frame the view shows; depth 2: the
// Rendered view's (REF_RENDERED), at the far plane, depth tested: only where no surface was drawn. They come after
// the render was upscaled and denoised, in the view's own pixels.
static void draw_camera(RefImageView* rv, Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const Scene* s, const View3D* v,
                        int depth) {
    if (!v->camera_view || v->frame_w <= 1.0f || v->frame_h <= 1.0f || v->w <= 0.0f || v->h <= 0.0f) return;
    int ci = render_find_camera(s);
    if (ci < 0) return;
    const Object* cam = &s->objects[ci];
    if (!cam->show_ref_images) return;
    refimage_note_camera_shown(); // the movies of this camera follow the timeline while shown (app_video.c)
    float half_w = v->frame_w >= v->frame_h ? 1.0f : v->frame_w / v->frame_h; // the longer side's half is 1
    float half_h = v->frame_w >= v->frame_h ? v->frame_h / v->frame_w : 1.0f;
    float px_per = 0.5f * (v->frame_w >= v->frame_h ? v->frame_w : v->frame_h); // UI pixels per frame unit
    for (int k = 0; k < TL_REF_IMAGES; k++) {
        const RefImage* ref = &cam->ref[k];
        if (!scene_ref_active(cam, k) || ref->alpha <= 0.0f) continue;
        if (depth == 2 ? !(ref->flags & REF_RENDERED) : (ref->depth == 1) != (depth == 1)) continue;
        const TlImage* im = scene_ref_texture(s, cam, k);
        ViewTex* t = im ? viewtex_image(&r->viewtex, ctx, im) : NULL;
        if (!t || t->layers) continue;
        float q[4][2], clip[4][4];
        refimage_camera_quad(ref, refimage_aspect(im), half_w, half_h, q);
        for (int i = 0; i < 4; i++) { // frame units -> view NDC (y down)
            float sx = v->frame_cx - v->x + q[i][0] * px_per, sy = v->frame_cy - v->y - q[i][1] * px_per;
            clip[i][0] = sx / v->w * 2.0f - 1.0f;
            clip[i][1] = sy / v->h * 2.0f - 1.0f;
            clip[i][2] = depth == 2 ? 0.9999999f : 0.5f;
            clip[i][3] = 1.0f;
        }
        draw_quad(rv, cmd, depth == 2 ? rv->behind : rv->flat, t, clip, ref->alpha);
    }
}

// The image empties of one depth (REF_DEPTH_*), the ones that show in this view.
static void draw_empties(RefImageView* rv, Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const Scene* s, const View3D* v,
                         int depth) {
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!o->visible || !object_is_image_empty(o) || !scene_ref_active(o, 0)) continue;
        const RefImage* ref = &o->ref[0];
        if (ref->depth != depth) continue;
        mat4 m = object_matrix(o);
        vec3 normal = v3(m.m[8], m.m[9], m.m[10]), center = v3(m.m[12], m.m[13], m.m[14]);
        vec3 dir = v->ortho ? v->forward : v3_sub(center, v->eye);
        if (!refimage_empty_visible(ref, normal, dir, v->ortho)) continue;
        float alpha = (ref->flags & REF_USE_ALPHA) ? ref->alpha : 1.0f;
        if (alpha <= 0.0f) continue;
        const TlImage* im = scene_ref_texture(s, o, 0);
        ViewTex* t = im ? viewtex_image(&r->viewtex, ctx, im) : NULL;
        if (!t || t->layers) continue;
        vec3 w[4];
        scene_image_empty_corners(s, o, w);
        float clip[4][4];
        for (int c = 0; c < 4; c++) {
            const float* vp = v->viewproj.m;
            vec3 p = w[c];
            for (int row = 0; row < 4; row++)
                clip[c][row] = vp[row] * p.x + vp[4 + row] * p.y + vp[8 + row] * p.z + vp[12 + row];
        }
        draw_quad(rv, cmd, depth == REF_DEPTH_DEFAULT ? rv->depth : rv->flat, t, clip, alpha);
    }
}

void refimage_view_draw(RefImageView* rv, Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const Scene* s, const View3D* v,
                        int pass) {
    if (!rv) return;
    if (pass == REFIMG_PASS_BACK) {
        draw_camera(rv, r, ctx, cmd, s, v, 0);
        draw_empties(rv, r, ctx, cmd, s, v, REF_DEPTH_BACK);
    } else if (pass == REFIMG_PASS_RENDERED) {
        draw_camera(rv, r, ctx, cmd, s, v, 2);
    } else if (pass == REFIMG_PASS_SCENE) {
        draw_empties(rv, r, ctx, cmd, s, v, REF_DEPTH_DEFAULT);
    } else {
        draw_empties(rv, r, ctx, cmd, s, v, REF_DEPTH_FRONT);
        draw_camera(rv, r, ctx, cmd, s, v, 1);
    }
}

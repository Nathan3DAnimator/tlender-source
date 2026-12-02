// Reference images in the viewport (renderer_refimage.c): camera backgrounds and image empties.
#pragma once
#include "renderer.h"

typedef struct RefImageView RefImageView;
typedef enum RefImagePass {
    REFIMG_PASS_BACK = 0,  // after the background, before the scene (camera Back, empties Back)
    REFIMG_PASS_SCENE = 1, // after the meshes, depth tested and written (empties Default)
    REFIMG_PASS_FRONT = 2, // over the scene (empties Front, camera Front)
    REFIMG_PASS_RENDERED = 3, // Rendered view: the camera's REF_RENDERED backgrounds where the depth is still clear
} RefImagePass;

// tex_layout: the viewport texture cache's set layout (ViewTexCache.set_layout).
RefImageView* refimage_view_create(VkCtx* ctx, VkDescriptorSetLayout tex_layout);
void refimage_view_destroy(RefImageView* rv, VkCtx* ctx);
void refimage_view_draw(RefImageView* rv, Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, const Scene* s, const View3D* v,
                        int pass);

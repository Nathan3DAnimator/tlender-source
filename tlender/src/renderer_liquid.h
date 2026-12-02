// The liquids' viewport display (renderer_liquid.c): particles, whitewater and the domains' boxes.
#pragma once
#include <stdbool.h>

#include "renderer.h"

typedef struct LiquidView LiquidView;
LiquidView* liquid_view_create(VkCtx* ctx, VkPipelineLayout line_layout); // NULL without memory
void liquid_view_destroy(LiquidView* lv, VkCtx* ctx);
// After the solid meshes, in the main pass (boxes: the domains' bounds, with the overlays' extras).
void liquid_view_draw(LiquidView* lv, Renderer* r, VkCtx* ctx, VkCommandBuffer cmd, Scene* s, const View3D* v, bool boxes);
void liquid_view_collect(LiquidView* lv, VkCtx* ctx); // once a frame (renderer_collect_garbage)

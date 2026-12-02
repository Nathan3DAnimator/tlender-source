// The window's anti-aliasing for the pipelines (vkctx.h: vkctx_request_samples, vkctx_samples_for). Apart from vkctx.c
// because the tests build the hair, texturing and grass pipelines without the window's context.
#include "vkctx.h"

static int g_req_samples = 1;
static VkRenderPass g_main_pass;
static VkSampleCountFlagBits g_main_samples = VK_SAMPLE_COUNT_1_BIT;

void vkctx_request_samples(int samples) { g_req_samples = samples; }

int vkctx_requested_samples(void) { return g_req_samples; }

void vkctx_set_main_pass(VkRenderPass rp, VkSampleCountFlagBits samples) {
    g_main_pass = rp;
    g_main_samples = samples > VK_SAMPLE_COUNT_1_BIT ? samples : VK_SAMPLE_COUNT_1_BIT;
}

VkSampleCountFlagBits vkctx_samples_for(VkRenderPass rp) {
    return rp != VK_NULL_HANDLE && rp == g_main_pass ? g_main_samples : VK_SAMPLE_COUNT_1_BIT;
}

// DLSS in the Real-Time engine (the upscaler hook of rt_engine.h: rt_view_set_upscaler): one DlssRt per RtView,
// recorded into the engine's frame command buffer in place of the TSR (SR) or of its denoiser and the TSR (RR).
// Independent of rt_engine.h: the app's adapter copies RtUpscaleInputs into a DlssRtFrame (the fields are the same).
#pragma once
#include <stdbool.h>
#include <vulkan/vulkan.h>

#include "dlss.h"

typedef struct DlssRtFrame {
    VkCommandBuffer cmd;
    // R16G16B16A16_SFLOAT scene-linear light (the top-left iw x ih); with RR the engine's raw noisy light
    DlssImage color;
    DlssImage depth;     // RR: R32_SFLOAT view depth along the camera (m; 1e30 the sky)
    DlssImage hw_depth;  // SR: D32_SFLOAT reverse Z, readable (DEPTH_STENCIL_READ_ONLY_OPTIMAL)
    DlssImage motion;    // xy = UV now - UV in the previous frame (unjittered), as the Real-Time engine writes it
    DlssImage diffuse, specular, normal; // RR guides: albedos, world normal with roughness in w
    DlssImage hit_diffuse, hit_specular; // RR guides (optional, .image NULL: none): the indirect rays' hit distance in x
    DlssImage output;    // R16G16B16A16_SFLOAT ow x oh
    int iw, ih, ow, oh;
    float jitter_x, jitter_y; // pixels of the render size (-0.5..0.5)
    // column-major, as rt_engine.h gives them: view looks down -Z with Y up; clip with Vulkan's Y down, reverse Z
    float world_to_view[16], view_to_clip[16];
    float frame_ms;
    bool reset;
} DlssRtFrame;

typedef struct DlssRt DlssRt;
DlssRt* dlss_rt_create(DlssMode mode, DlssQuality q);
// Records DLSS into f->cmd. False: nothing recorded for the image (the engine runs its TSR this frame), when DLSS is not
// available, failed, or its feature was (re)created in this command buffer for a new size (the next frame evaluates).
bool dlss_rt_upscale(DlssRt* d, const DlssRtFrame* f);
DlssMode dlss_rt_mode(const DlssRt* d);
const char* dlss_rt_error(const DlssRt* d); // "" or why the last frame did not use DLSS
// device idle (no frame in flight): the NGX feature is released
void dlss_rt_free(DlssRt* d, VkDevice device);
// The Real-Time engine's upscaler hook (rt_view_set_upscaler, user = the DlssRt): its RtUpscaleInputs copied into a
// DlssRtFrame, then dlss_rt_upscale. The app and the tests use the same one.
struct RtUpscaleInputs;
bool dlss_rt_engine_hook(void* user, const struct RtUpscaleInputs* in);
int dlss_rt_evaluations(const DlssRt* d); // frames DLSS wrote the image of (tests, the status line)

// The matrices in dlss_view.c's convention (the one the path tracers' DLSS-RR is fed): view x right, y up, z forward,
// clip with y up and depth 0 near; from the Real-Time engine's (OpenGL view, Vulkan clip with reverse infinite Z).
void dlss_rt_matrices(const float gl_world_to_view[16], const float vk_view_to_clip[16], float wv[16], float vc[16]);

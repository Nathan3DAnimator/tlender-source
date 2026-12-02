// DLSS for the path tracers (Ray Tracing and Render X; dlss.h): a view takes a GPU job's buffers (gpu_render_buffers),
// builds DLSS's inputs on the GPU (the mean color, the first surface's guides, depth and motion vectors from the
// previous frame's camera; shaders/dlss_prep.comp), runs Ray Reconstruction (or Super Resolution) and shows the result
// through Blender's view transform (shaders/dlss_post.comp) in an RGBA8 image the viewport samples. Nothing goes
// back to the CPU, except dlss_view_read_hdr (the final render).
// Without DLSS (no SDK, no NVIDIA GPU, no DLL) the same view stretches the path tracer's mean to the output size:
// the inputs and the display are tested on any GPU (`passthrough`).
#pragma once
#include <stdbool.h>

#include "colormgmt.h"
#include "dlss.h"
#include "gpu_render.h"
#include "render.h"

typedef struct DlssView DlssView;

typedef struct DlssViewFrame {
    GpuRenderJob* job;  // a GPU path tracer job with its guides on (gpu_render_set_guides)
    RenderCamera cam;   // the job's camera (its width x height is the render size)
    int out_w, out_h;   // the output (the viewport's size)
    ColorView view;     // display transform of the shown image
    DlssQuality quality;
    bool dlss;          // false: passthrough (no DLSS), the plumbing alone
    bool reset;         // drop the history (a new scene)
    float frame_ms;
} DlssViewFrame;

DlssView* dlss_view_create(GpuDevice* d, char* err, size_t err_cap);
// Records and submits one frame on the device's queue, after the job's last batch (collect it first) and before its
// next one. False when nothing was submitted (no sample yet, a batch in flight, no memory); dlss_view_error says why.
bool dlss_view_frame(DlssView* v, const DlssViewFrame* f);
// The display image (RGBA8, sRGB-encoded), in SHADER_READ_ONLY_OPTIMAL once the frame's commands ran; `serial`
// changes when it is recreated.
VkImageView dlss_view_output(const DlssView* v, int* w, int* h, uint32_t* serial);
// The last frame ran DLSS (false: passthrough, or DLSS refused it)
bool dlss_view_used_dlss(const DlssView* v);
const char* dlss_view_error(const DlssView* v);
// Scene-linear RGB of the last frame at the output size (out_w x out_h x 3 floats). Waits for the GPU.
bool dlss_view_read_hdr(DlssView* v, float* rgb);
double dlss_view_gpu_ms(const DlssView* v); // GPU time of the last finished frame (timestamps), 0 unknown
void dlss_view_wait(DlssView* v);
void dlss_view_free(DlssView* v); // waits for its frames (and for the queue: the UI may still sample its image)

// Tests: one of DLSS's inputs of the last frame at the render size, 4 floats per pixel (depth: x; motion: xy).
enum { DLSS_INPUT_COLOR, DLSS_INPUT_DIFFUSE, DLSS_INPUT_SPECULAR, DLSS_INPUT_NORMAL, DLSS_INPUT_DEPTH, DLSS_INPUT_MOTION };
bool dlss_view_read_input(DlssView* v, int which, float* rgba, int* w, int* h);

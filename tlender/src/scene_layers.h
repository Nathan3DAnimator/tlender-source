// The layers of the embedded scenes in a final render (Background under the scene, Overlay over it; scene_embed.h),
// rendered by the live scene's engine and device (d NULL: the CPU; the Real-Time engine needs d).
#pragma once
#include <stdbool.h>
#include <stddef.h>

struct Scene;
struct GpuDevice;
struct RenderCamera;

// A Background layer is shown in renders: the live scene's own render needs a transparent film (A over B).
bool scene_layers_wanted_alpha(const struct Scene* a);
// Renders a scene through a camera (its size) with the scene's engine: linear rgba, premultiplied (cam->width x
// cam->height x 4 floats). samples 0: the scene's.
bool scene_render_rgba(struct Scene* s, const struct RenderCamera* cam, struct GpuDevice* d, int samples, float* rgba,
                       char* err, size_t err_cap);
// One layer: the embed's scene rendered as the live one renders, through its camera moved into the embed's space.
bool scene_layer_render(struct Scene* a, int embed, struct GpuDevice* d, int w, int h, int samples, float* rgba,
                        char* err, size_t err_cap);
// Every layer rendered and composited in place with the live scene's image (rgb, premultiplied; alpha may be NULL).
// Returns how many were composited (-1 without memory).
int scene_layers_apply(struct Scene* a, struct GpuDevice* d, int w, int h, int samples, float* rgb, float* alpha,
                       char* err, size_t err_cap);

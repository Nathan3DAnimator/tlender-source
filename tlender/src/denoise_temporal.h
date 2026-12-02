// Temporal denoise of the path tracers' animations (Ctrl+F12 with Render > Denoise temporal na animação): each frame's
// noisy image is averaged with the last frames' ones carried by the motion (the Vector pass: render_read_vectors /
// gpu_render_read_vectors, objects, deformations and the camera) before the denoiser, so the denoiser sees a cleaner input
// that changes little from frame to frame: what it leaves no longer blinks.
//
// A pixel takes the history only from the same surface (the albedo and normal guides of the last frame agree with this
// one's) and clipped into what its neighborhood shows now (a box of the current noisy colors, in a compressed space: a
// shadow that moved, a light that changed, a disocclusion leave no trail). The history weighs at most TDEN_FRAMES frames.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define TDEN_FRAMES 4
#define TDEN_MARGIN 0.005f     // tden_stabilize's margin around the denoised 3x3 range (compressed space)
#define TDEN_MARGIN_REL 0.03f
#define TDEN_SPEED 8.0f       // pixels a frame from which a moving surface takes no history (the light on it lags)
#define TDEN_REJECT 0.01f     // tden_stabilize: a change of the denoised image itself larger than this (compressed) is real: no history

typedef struct TemporalDenoise {
    int w, h;
    bool valid;      // a history to carry (the last frame of the same size)
    float* hist;     // the last accumulated color (rgb)
    float* albedo;   // its guides (rgb)
    float* normal;
    float* count;    // frames in the history per pixel
    float* input;    // the last frame's input (tden_stabilize: its denoised image alone), for the change test
} TemporalDenoise;

void tden_reset(TemporalDenoise* t); // the next frame starts over (a cut, a skipped frame, a new animation)
void tden_free(TemporalDenoise* t);
// This frame (color, albedo, normal: rgb per pixel; vec4: the Vector pass, Blender's convention: x, y towards the
// previous frame in pixels, y up; NULL: no motion, a still scene) accumulated with the history into out (rgb, the
// denoiser's input; may not alias color). The history becomes this frame's. Returns the pixels that took history
// (-1: no memory, out is the color).
long tden_accumulate(TemporalDenoise* t, const float* color, const float* albedo, const float* normal, const float* vec4,
                     int w, int h, float* out);
// The other way: after the denoiser. denoised (this frame's denoiser output) blended with the history (the last outputs
// carried by the motion), the history clipped into the denoised 3x3 range plus a margin (TDEN_MARGIN): the small
// differences from frame to frame (the blinking) are averaged, a real change (a shadow that moved) is not held back.
long tden_stabilize(TemporalDenoise* t, const float* denoised, const float* albedo, const float* normal, const float* vec4,
                    int w, int h, float* out);

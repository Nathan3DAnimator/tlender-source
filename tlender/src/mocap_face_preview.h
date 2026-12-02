// The Mocap tab's face preview: the bench's sculpted head (mocap_synth_face.c, the "formas" rig: the 52 ARKit shape
// keys, eyes that turn by keys) moved by the tracked values and drawn by a small software rasterizer, so what the face
// tracking gives is seen on a face, not as numbers. The head can turn as the camera saw it (the tracker's R).
// Pure of UI and of the GPU (an RGBA image out): the PC and Android.
#ifndef TLENDER_MOCAP_FACE_PREVIEW_H
#define TLENDER_MOCAP_FACE_PREVIEW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct MfPreview MfPreview;

// Builds the head (about a second: the keys are baked); NULL with err.
MfPreview* mf_preview_new(char* err, size_t cap);
void mf_preview_free(MfPreview* p);

// Draws the head with the 52 values (face_arkit_name order; NULL: neutral). R: the head in the camera (OpenCV axes:
// x right, y down, z forward; p = R h, row major) as the tracker gives it, NULL: straight at the camera. rgba: w * h * 4,
// top row first; the background transparent (alpha 0) where there is no head.
void mf_preview_render(MfPreview* p, const float* arkit, const float* R, int w, int h, uint8_t* rgba);

#endif

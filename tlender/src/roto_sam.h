// SAM 2.1 (Meta, Apache 2.0) for the automatic rotoscoping, through the ONNX Runtime (Microsoft, MIT) with DirectML
// (any DX12 GPU), else on the CPU, through nn_runtime.c (nothing linked). The models exported by tools/sam2_export.py
// are in the folder `sam2` next to the executable (or TLENDER_SAM2_DIR); without them every call says why and
// roto_auto.c keeps its own path. The files come from tools/fetch_sam2.ps1 (not kept in git).
//
// The video tracking is the official video predictor's (sam2_video_predictor.py / sam2_base.py), step by step:
// conditioning frames (a box and/or clicks, or an existing matte) are decoded from the frame's features plus the
// no-memory embedding; the other frames go through the memory attention with the conditioning frames' memories and
// the 6 previous frames' (temporal encodings), and the object pointers of the conditioning frames and of the 15
// previous frames; every frame's mask is encoded back into the memory bank. An object judged absent (occlusion) gives
// an empty mask for that frame and comes back when it reappears.
// No UI here (also in the tests). One model at a time, not thread safe (one job at a time).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "roto_auto.h"

// The models' side and the low-resolution mask side (logits over the frame squeezed to a square).
#define ROTO_SAM_SIZE 1024
#define ROTO_SAM_LOW 256

// The folder of the files (`sam2` next to the executable, or TLENDER_SAM2_DIR), UTF-8.
void roto_sam_dir(char* out, size_t cap);
// True when the files are there (does not load anything); else why not, translated.
bool roto_sam_available(char* why, size_t cap);

typedef struct RotoSam RotoSam;
// Loads the runtime and the models once (seconds the first time) and keeps them; NULL with err. TLENDER_SAM2_CPU=1:
// CPU even with a GPU.
RotoSam* roto_sam_get(char* err, size_t cap);
void roto_sam_release_all(void); // at exit
// What runs it: "DirectML (GPU)" or "CPU", and the model (from the files).
const char* roto_sam_device(const RotoSam* s);
const char* roto_sam_model(const RotoSam* s);
const RotoSam* roto_sam_loaded(void); // the loaded one, NULL before the first use

// A tracking run over a clip of `num_frames` frames (index 0..num_frames-1), frames w x h, in one direction.
typedef struct RotoSamVideo RotoSamVideo;
RotoSamVideo* roto_sam_video_begin(RotoSam* s, int w, int h, int num_frames, bool reverse);
void roto_sam_video_end(RotoSamVideo* v);
// A conditioning frame from a seed (box and clicks, pixels of img, row 0 at the bottom): logits (ROTO_SAM_LOW^2, row
// 0 at the top) and the object score (> 0: present). False with err.
bool roto_sam_video_prompt(RotoSamVideo* v, int frame, const RotoRGB* img, const RotoSeedPx* seed, float* logits,
                           float* score, char* err, size_t cap);
// A conditioning frame from an existing matte (alpha w * h, row 0 at the bottom, >= 128 inside).
bool roto_sam_video_mask(RotoSamVideo* v, int frame, const RotoRGB* img, const uint8_t* alpha, char* err, size_t cap);
// The next frame, from the memory.
bool roto_sam_video_track(RotoSamVideo* v, int frame, const RotoRGB* img, float* logits, float* score, char* err,
                          size_t cap);
// The time spent so far in each model (seconds): encoder, memory attention, decoder, memory encoder, preprocessing.
void roto_sam_video_times(const RotoSamVideo* v, double t[5]);
// The embedding cache of the conditioning frames (a new pin on a frame already prompted runs only the decoder): how
// many encodes it saved and how many it ran since the last reset (the tests, the bench).
void roto_sam_embed_stats(int* hits, int* misses, bool reset);
void roto_sam_embed_clear(void); // forgets the cached frames (the bench's "before")

// The low-resolution logits to a w x h binary mask (bilinear like the official, > 0), row 0 at the bottom: 255 / 0.
void roto_sam_logits_to_mask(const float* logits, int w, int h, uint8_t* out);
// The same as a probability per pixel (the sigmoid of the bilinear logits; the key's trimap reads where SAM is unsure).
void roto_sam_logits_to_prob(const float* logits, int w, int h, float* out);
// The official post-processing: background holes of up to `area` low-resolution pixels (8-connected) are filled.
void roto_sam_fill_holes(float* logits, int area);
// The frame squeezed to 1024 x 1024, normalized like SAM2Transforms (ImageNet mean / std), channels first, row 0 at
// the top (bicubic with antialias like PIL's resize). out: 3 * 1024 * 1024 floats.
void roto_sam_preprocess(const RotoRGB* img, float* out);

// The video editor's picture (Blender's sequencer render, render.cc): the frame the sequencer's strips make, on the CPU.
//
// As Blender: the strips shown at a frame, by channel, the lowest first; a strip under one that blends Replace is not
// rendered, nor an effect's input under its effect (must_render_strip). Each strip's picture: the movie's or image's
// frame (video_in.h, image.h), the color, the text, an effect of its inputs or (adjustment layers) what the channels
// below make; cropped, moved / scaled (Scale to Fit when it was added) / rotated around its origin,
// mirrored, saturation and multiply; then blended over what is below with its blend mode and opacity (the curve times
// the fades). Pictures are premultiplied RGBA floats in the sequencer's color space (sRGB, Blender's default for it: the
// edit is not view-transformed), top row first.
#pragma once
#include <stdbool.h>
#include <stddef.h>

struct Scene;
struct Sequencer;

typedef struct SeqRenderOptions {
    int width, height;   // the frame (the scene's resolution for a render, smaller for the preview)
    float scale;         // pixels of the frame per pixel of the scene's resolution (the preview's proxy: < 1)
    bool wait;           // movie frames decoded now (renders); else the preview shows the frame it has
} SeqRenderOptions;

// The scene's resolution with its percentage (the frame a render makes).
void seq_render_size(const struct Scene* s, int* w, int* h);
// The sequencer has a picture strip (movies, images, colors, text, effects): F12 renders the edit when Post
// Processing > Sequencer is on (seq_render_active).
bool seq_has_picture(const struct Sequencer* q);
bool seq_render_active(const struct Scene* s);
// The frame `frame` (fractional allowed: motion between frames) into out (width * height * 4 floats). True when
// every movie frame it needed was there (with wait: always). Main thread (the media caches).
bool seq_render_frame(const struct Scene* s, double frame, const SeqRenderOptions* o, float* out);
// The picture over black as 8-bit RGBA and as display floats (a movie's frame, an image to save); rgba and rgb may be
// NULL.
void seq_frame_flatten(const float* px, int w, int h, unsigned char* rgba, float* rgb);
// Blender's text strip drawing for the tests: the coverage of a text at a size (pixels), its box (w, h); malloc'd.
float* seq_text_mask(const char* text, float size, float wrap_px, int* w, int* h);

// --- Adding media (Blender's Add > Movie / Image / Image Sequence) ---------------------------------------------------
// A movie strip at `start` on a free channel from `channel` up, its length the movie's frames at the scene's frame
// rate (the movie's own rate: Blender's media playback rate), scaled by `fit` (SeqFit), and (sound) the movie's
// sound as a strip on the next free channel, as Blender's "Sound" option. Returns the movie strip's index, -1 with
// the reason in err (msgid).
int seq_add_movie(struct Scene* s, const char* path, int channel, double start, bool sound, int fit, char* err,
                  size_t err_cap);
// An image strip: a still (25 frames, Blender's default length) or, sequence and a numbered file, the whole sequence
// (one frame per file).
int seq_add_image(struct Scene* s, const char* path, int channel, double start, bool sequence, int fit, char* err,
                  size_t err_cap);
// The transform scale that fits a w x h picture into the scene's frame by a SeqFit (Blender's fit_method on adding).
void seq_fit_scale(const struct Scene* s, int fit, int w, int h, float scale[2]);

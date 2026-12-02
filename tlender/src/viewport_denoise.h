// Progressive denoising of the Rendered viewport with Open Image Denoise (denoise.h), when DLSS is not running: every
// pass from the start sample on is denoised WHILE the samples accumulate (Cycles' viewport denoiser), on a thread, so
// the viewport never waits: it keeps the last denoised image until the next one is ready. Plain C, no UI (app.c and
// the tests use it).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "denoise.h"

typedef struct ViewportDenoise {
    DenoiseJob* job;
    int job_w, job_h, job_samples;
    unsigned job_gen;
    unsigned gen;          // bumped by viewport_denoise_reset: a job of an older generation is discarded
    float* out;            // the last denoised image (w x h x 3)
    size_t cap;            // floats allocated in out
    int w, h, samples;     // its size and sample count (samples 0: none yet)
    double last_seconds;   // how long the last job took
    double job_t0;
    char error[192];
} ViewportDenoise;

bool viewport_denoise_busy(const ViewportDenoise* d);
// Starts a job on this image (copied; albedo/normal may be NULL) unless one is running. False when busy or out of memory.
bool viewport_denoise_submit(ViewportDenoise* d, const float* color, const float* albedo, const float* normal, int w, int h,
                             int samples);
// A job finished: true once per new result, now in d->out (d->w x d->h, d->samples). A job of an older generation is
// dropped (false).
bool viewport_denoise_poll(ViewportDenoise* d);
// A new view or scene: results from now on must come from new submissions (the running job is dropped when it ends).
void viewport_denoise_reset(ViewportDenoise* d);
void viewport_denoise_free(ViewportDenoise* d); // waits for a running job

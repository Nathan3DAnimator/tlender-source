// Denoiser: Intel Open Image Denoise ("RT" filter) with albedo/normal guides, like Cycles.
#pragma once
#include <stdbool.h>
#include <stddef.h>

// The prefilter of the albedo and normal guides (Cycles' denoising_prefilter): None trusts them, Fast lets the filter
// treat them as noisy, Accurate denoises them first (Cycles' default).
typedef enum DenoisePrefilter { DENOISE_PREFILTER_NONE = 0, DENOISE_PREFILTER_FAST = 1, DENOISE_PREFILTER_ACCURATE = 2 } DenoisePrefilter;

// Denoises an HDR float3 image. albedo/normal may be NULL. Runs on the GPU (CUDA) when available.
bool denoise_image(const float* color, const float* albedo, const float* normal, float* out, int w, int h, char* err,
                   size_t err_cap); // the Accurate prefilter
bool denoise_image_ex(const float* color, const float* albedo, const float* normal, float* out, int w, int h,
                      int prefilter, char* err, size_t err_cap);
// Name of the device OIDN uses ("CUDA", "CPU", ...), after the first call.
const char* denoise_device_name(void);
void denoise_shutdown(void);

// --- On a thread (the app): OIDN starts up on first use (a CUDA device takes seconds), then the filter runs ---
typedef struct DenoiseJob DenoiseJob;
// Copies the inputs (albedo/normal may be NULL). color NULL: only starts the device (a render with the denoiser on
// warms it up while it renders). NULL when out of memory or no thread.
DenoiseJob* denoise_job_start(const float* color, const float* albedo, const float* normal, int w, int h);
DenoiseJob* denoise_job_start_ex(const float* color, const float* albedo, const float* normal, int w, int h, int prefilter);
bool denoise_job_done(DenoiseJob* j);
bool denoise_job_starting(DenoiseJob* j); // still creating the device
float denoise_job_progress(DenoiseJob* j); // the filter's progress 0..1, < 0 while the device starts
// Waits for it, writes the image (w * h * 3 floats; nothing for a start-up job) and frees it. False with the error.
bool denoise_job_finish(DenoiseJob* j, float* out, char* err, size_t err_cap);

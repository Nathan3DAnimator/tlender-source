// Progressive OIDN denoising of the Rendered viewport (viewport_denoise.h).
#include "viewport_denoise.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

bool viewport_denoise_busy(const ViewportDenoise* d) { return d->job != NULL; }

bool viewport_denoise_submit(ViewportDenoise* d, const float* color, const float* albedo, const float* normal, int w, int h,
                             int samples) {
    if (d->job || w < 1 || h < 1) return false;
    d->job = denoise_job_start(color, albedo, normal, w, h);
    if (!d->job) return false;
    d->job_w = w;
    d->job_h = h;
    d->job_samples = samples;
    d->job_gen = d->gen;
    d->job_t0 = tl_time_seconds();
    return true;
}

bool viewport_denoise_poll(ViewportDenoise* d) {
    if (!d->job || !denoise_job_done(d->job)) return false;
    size_t n = (size_t)d->job_w * d->job_h * 3;
    if (n > d->cap) {
        float* p = realloc(d->out, n * sizeof(float));
        if (!p) {
            denoise_job_finish(d->job, NULL, NULL, 0);
            d->job = NULL;
            return false;
        }
        d->out = p;
        d->cap = n;
    }
    bool stale = d->job_gen != d->gen;
    // A stale job writes nothing over the image shown
    bool ok = denoise_job_finish(d->job, stale ? NULL : d->out, d->error, sizeof d->error);
    d->job = NULL;
    if (stale || !ok) return false;
    d->w = d->job_w;
    d->h = d->job_h;
    d->samples = d->job_samples;
    d->last_seconds = tl_time_seconds() - d->job_t0;
    d->error[0] = 0;
    return true;
}

void viewport_denoise_reset(ViewportDenoise* d) {
    d->gen++;
    d->samples = 0;
}

void viewport_denoise_free(ViewportDenoise* d) {
    if (d->job) denoise_job_finish(d->job, NULL, NULL, 0);
    free(d->out);
    memset(d, 0, sizeof *d);
}

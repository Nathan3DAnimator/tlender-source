#include "denoise.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

#ifdef TL_NO_OIDN
// Tlender Mobile: no OIDN build for ARM Android yet. The denoiser reports itself unavailable and the renders stay as
// they are (the render settings show the error once).
static void no_oidn(char* err, size_t cap) {
    if (err && cap) snprintf(err, cap, "%s", TR("O removedor de ruído (OIDN) ainda não existe nesta versão"));
}
bool denoise_image(const float* color, const float* albedo, const float* normal, float* out, int w, int h, char* err,
                   size_t err_cap) {
    (void)color; (void)albedo; (void)normal; (void)out; (void)w; (void)h;
    no_oidn(err, err_cap);
    return false;
}
bool denoise_image_ex(const float* color, const float* albedo, const float* normal, float* out, int w, int h,
                      int prefilter, char* err, size_t err_cap) {
    (void)prefilter;
    return denoise_image(color, albedo, normal, out, w, h, err, err_cap);
}
const char* denoise_device_name(void) { return "-"; }
void denoise_shutdown(void) {}
DenoiseJob* denoise_job_start(const float* color, const float* albedo, const float* normal, int w, int h) {
    (void)color; (void)albedo; (void)normal; (void)w; (void)h;
    return NULL;
}
DenoiseJob* denoise_job_start_ex(const float* color, const float* albedo, const float* normal, int w, int h, int prefilter) {
    (void)prefilter;
    return denoise_job_start(color, albedo, normal, w, h);
}
bool denoise_job_done(DenoiseJob* j) { (void)j; return true; }
bool denoise_job_starting(DenoiseJob* j) { (void)j; return false; }
float denoise_job_progress(DenoiseJob* j) { (void)j; return 1.0f; }
bool denoise_job_finish(DenoiseJob* j, float* out, char* err, size_t err_cap) {
    (void)j; (void)out;
    no_oidn(err, err_cap);
    return false;
}
#else
#include <OpenImageDenoise/oidn.h>

static OIDNDevice g_device;
static const char* g_device_name = "-";
static volatile int32_t g_lock; // the device is used by one call at a time (a warm-up job and the final one may overlap)

static void lock(void) {
    while (!tl_atomic_cas(&g_lock, 0, 1)) tl_sleep_seconds(0.001);
}
static void unlock(void) { tl_atomic_store(&g_lock, 0); }

static const char* type_name(int type) {
    switch (type) {
    case OIDN_DEVICE_TYPE_CPU: return "CPU";
    case OIDN_DEVICE_TYPE_SYCL: return "SYCL";
    case OIDN_DEVICE_TYPE_CUDA: return "CUDA";
    case OIDN_DEVICE_TYPE_HIP: return "HIP";
    case OIDN_DEVICE_TYPE_METAL: return "Metal";
    default: return "?";
    }
}

static bool ensure_device(char* err, size_t err_cap) {
    if (g_device) return true;
    g_device = oidnNewDevice(OIDN_DEVICE_TYPE_DEFAULT); // GPU first (CUDA on NVIDIA), CPU otherwise
    if (!g_device) {
        snprintf(err, err_cap, "%s", TR("OIDN: nenhum dispositivo disponível"));
        return false;
    }
    oidnCommitDevice(g_device);
    const char* msg = NULL;
    if (oidnGetDeviceError(g_device, &msg) != OIDN_ERROR_NONE) {
        snprintf(err, err_cap, "OIDN: %s", msg ? msg : TR("erro ao iniciar"));
        oidnReleaseDevice(g_device);
        g_device = NULL;
        return false;
    }
    g_device_name = type_name(oidnGetDeviceInt(g_device, "type"));
    return true;
}

const char* denoise_device_name(void) { return g_device_name; }

static OIDNBuffer upload(const float* data, size_t bytes) {
    OIDNBuffer b = oidnNewBuffer(g_device, bytes);
    if (b && data) oidnWriteBuffer(b, 0, bytes, data);
    return b;
}

// The filter on the device (locked by the caller). progress may be NULL.
static bool run_filter(const float* color, const float* albedo, const float* normal, float* out, int w, int h, int prefilter, char* err,
                       size_t err_cap, OIDNProgressMonitorFunction progress, void* user) {
    if (!ensure_device(err, err_cap)) return false;
    size_t bytes = (size_t)w * h * 3 * sizeof(float);
    OIDNBuffer bc = upload(color, bytes);
    OIDNBuffer ba = albedo ? upload(albedo, bytes) : NULL;
    OIDNBuffer bn = (albedo && normal) ? upload(normal, bytes) : NULL; // normal requires albedo
    OIDNBuffer bo = oidnNewBuffer(g_device, bytes);

    // Cycles' prefilter of the guides: Accurate denoises the albedo and the normal first (separate filters, in place)
    // and tells the main filter they are clean; None trusts them as they are; Fast lets the filter treat them as noisy
    // (it then keeps less of the textures' detail).
    if (prefilter == DENOISE_PREFILTER_ACCURATE && ba) {
        for (int k = 0; k < (bn ? 2 : 1); k++) {
            OIDNFilter pf = oidnNewFilter(g_device, "RT");
            OIDNBuffer b = k == 0 ? ba : bn;
            oidnSetFilterImage(pf, k == 0 ? "albedo" : "normal", b, OIDN_FORMAT_FLOAT3, (size_t)w, (size_t)h, 0, 0, 0);
            oidnSetFilterImage(pf, "output", b, OIDN_FORMAT_FLOAT3, (size_t)w, (size_t)h, 0, 0, 0);
            oidnSetFilterInt(pf, "quality", OIDN_QUALITY_HIGH);
            oidnCommitFilter(pf);
            oidnExecuteFilter(pf);
            oidnReleaseFilter(pf);
        }
    }

    OIDNFilter f = oidnNewFilter(g_device, "RT");
    oidnSetFilterImage(f, "color", bc, OIDN_FORMAT_FLOAT3, (size_t)w, (size_t)h, 0, 0, 0);
    if (ba) oidnSetFilterImage(f, "albedo", ba, OIDN_FORMAT_FLOAT3, (size_t)w, (size_t)h, 0, 0, 0);
    if (bn) oidnSetFilterImage(f, "normal", bn, OIDN_FORMAT_FLOAT3, (size_t)w, (size_t)h, 0, 0, 0);
    oidnSetFilterImage(f, "output", bo, OIDN_FORMAT_FLOAT3, (size_t)w, (size_t)h, 0, 0, 0);
    oidnSetFilterBool(f, "hdr", true);
    if (ba) oidnSetFilterBool(f, "cleanAux", prefilter != DENOISE_PREFILTER_FAST);
    oidnSetFilterInt(f, "quality", OIDN_QUALITY_HIGH);
    if (progress) oidnSetFilterProgressMonitorFunction(f, progress, user);
    oidnCommitFilter(f);
    oidnExecuteFilter(f);

    const char* msg = NULL;
    bool ok = oidnGetDeviceError(g_device, &msg) == OIDN_ERROR_NONE;
    if (ok) oidnReadBuffer(bo, 0, bytes, out);
    else snprintf(err, err_cap, "OIDN: %s", msg ? msg : TR("falha no filtro"));

    oidnReleaseFilter(f);
    oidnReleaseBuffer(bo);
    if (bn) oidnReleaseBuffer(bn);
    if (ba) oidnReleaseBuffer(ba);
    oidnReleaseBuffer(bc);
    return ok;
}

bool denoise_image_ex(const float* color, const float* albedo, const float* normal, float* out, int w, int h, int prefilter, char* err,
                   size_t err_cap) {
    lock();
    bool ok = run_filter(color, albedo, normal, out, w, h, prefilter, err, err_cap, NULL, NULL);
    unlock();
    return ok;
}

void denoise_shutdown(void) {
    lock();
    if (g_device) oidnReleaseDevice(g_device);
    g_device = NULL;
    unlock();
}

// --- Jobs on a thread ---

struct DenoiseJob {
    TlThread* thread;
    float *color, *albedo, *normal, *out;
    int w, h, prefilter;
    volatile int32_t done, starting, progress; // progress in 1/10000
    bool ok;
    char err[192];
};

static bool job_progress(void* user, double n) {
    DenoiseJob* j = user;
    tl_atomic_store(&j->progress, (int32_t)(n * 10000.0));
    return true; // go on
}

static int job_main(void* arg) {
    DenoiseJob* j = arg;
    lock();
    j->ok = ensure_device(j->err, sizeof j->err);
    tl_atomic_store(&j->starting, 0);
    if (j->ok && j->color) j->ok = run_filter(j->color, j->albedo, j->normal, j->out, j->w, j->h, j->prefilter, j->err, sizeof j->err,
                                              job_progress, j);
    unlock();
    tl_atomic_store(&j->done, 1);
    return 0;
}

static float* copy_image(const float* src, size_t n) {
    if (!src) return NULL;
    float* d = malloc(n * sizeof(float));
    if (d) memcpy(d, src, n * sizeof(float));
    return d;
}

DenoiseJob* denoise_job_start_ex(const float* color, const float* albedo, const float* normal, int w, int h, int prefilter) {
    DenoiseJob* j = calloc(1, sizeof *j);
    if (!j) return NULL;
    size_t n = color ? (size_t)w * h * 3 : 0;
    j->w = w;
    j->h = h;
    j->starting = 1;
    j->prefilter = prefilter;
    if (color) {
        j->color = copy_image(color, n);
        j->albedo = copy_image(albedo, n);
        j->normal = copy_image(normal, n);
        j->out = malloc(n * sizeof(float));
        if (!j->color || !j->out || (albedo && !j->albedo) || (normal && !j->normal)) {
            denoise_job_finish(j, NULL, NULL, 0);
            return NULL;
        }
    }
    j->thread = tl_thread_start(job_main, j);
    if (!j->thread) {
        denoise_job_finish(j, NULL, NULL, 0);
        return NULL;
    }
    return j;
}

bool denoise_job_done(DenoiseJob* j) { return j && tl_atomic_load(&j->done) != 0; }
bool denoise_job_starting(DenoiseJob* j) { return j && tl_atomic_load(&j->starting) != 0; }

float denoise_job_progress(DenoiseJob* j) {
    if (!j || denoise_job_starting(j)) return -1.0f;
    return (float)tl_atomic_load(&j->progress) / 10000.0f;
}

bool denoise_job_finish(DenoiseJob* j, float* out, char* err, size_t err_cap) {
    if (!j) return false;
    if (j->thread) tl_thread_join(j->thread);
    bool ok = j->ok && j->thread;
    if (ok && out && j->out) memcpy(out, j->out, (size_t)j->w * j->h * 3 * sizeof(float));
    if (!ok && err && err_cap) snprintf(err, err_cap, "%s", j->err[0] ? j->err : TR("falha no filtro"));
    free(j->color);
    free(j->albedo);
    free(j->normal);
    free(j->out);
    free(j);
    return ok;
}

bool denoise_image(const float* color, const float* albedo, const float* normal, float* out, int w, int h, char* err,
                   size_t err_cap) {
    return denoise_image_ex(color, albedo, normal, out, w, h, DENOISE_PREFILTER_ACCURATE, err, err_cap);
}

DenoiseJob* denoise_job_start(const float* color, const float* albedo, const float* normal, int w, int h) {
    return denoise_job_start_ex(color, albedo, normal, w, h, DENOISE_PREFILTER_ACCURATE);
}
#endif // TL_NO_OIDN

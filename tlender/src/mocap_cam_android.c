// Mocap by video, MC1: the device's cameras in Tlender Mobile (mocap_cam.h) through Camera2 of the NDK. Two streams
// from the sensor: a small YUV one (AImageReader) for the live preview, and while recording the input surface of
// the phone's hardware H.264 encoder (AMediaCodec), muxed to an MP4 (AMediaMuxer) in high quality. The sensor stamps
// each frame (CLOCK_BOOTTIME on most phones, ACAMERA_SENSOR_INFO_TIMESTAMP_SOURCE); the encoder keeps that stamp as
// the frame's presentation time, so the recorded times are the sensor's, put on the tl_time_seconds() clock
// (CLOCK_MONOTONIC: the two differ by the time the phone slept, constant while the app runs).
#ifdef __ANDROID__
#include "mocap_os.h"

#include "mocap_cam.h"

#include <android/native_window.h>
#include <camera/NdkCameraCaptureSession.h>
#include <camera/NdkCameraDevice.h>
#include <camera/NdkCameraManager.h>
#include <camera/NdkCameraMetadata.h>
#include <camera/NdkCaptureRequest.h>
#include <fcntl.h>
#include <math.h>
#include <media/NdkImageReader.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <media/NdkMediaMuxer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../android/tl_android.h"
#include "i18n.h"
#include "platform.h"

#define FMT_YUV 0x23   // AIMAGE_FORMAT_YUV_420_888
#define FMT_PRIV 0x22  // AIMAGE_FORMAT_PRIVATE (the encoder's surface)
#define COLOR_FORMAT_SURFACE 0x7F000789

bool mocap_cam_available(void) { return true; }

static double clock_s(clockid_t id) {
    struct timespec t;
    clock_gettime(id, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

static int cmp_mode(const void* a, const void* b) {
    const MocapCamMode *x = a, *y = b;
    long long px = (long long)x->width * x->height, py = (long long)y->width * y->height;
    if (px != py) return px > py ? -1 : 1;
    if (x->fps != y->fps) return x->fps > y->fps ? -1 : 1;
    return 0;
}

// The modes of a camera: the encoder surface's sizes (PRIVATE; YUV when the list has none) with the fastest rate
// the sensor gives at each size and the AE's fps ranges allow
static void read_modes(const ACameraMetadata* m, MocapCamDevice* d) {
    ACameraMetadata_const_entry cfg = { 0 }, dur = { 0 }, ranges = { 0 };
    if (ACameraMetadata_getConstEntry(m, ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, &cfg) != ACAMERA_OK) return;
    ACameraMetadata_getConstEntry(m, ACAMERA_SCALER_AVAILABLE_MIN_FRAME_DURATIONS, &dur);
    ACameraMetadata_getConstEntry(m, ACAMERA_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES, &ranges);
    int max_ae = 30;
    for (uint32_t i = 0; i + 1 < ranges.count; i += 2)
        if (ranges.data.i32[i + 1] > max_ae) max_ae = ranges.data.i32[i + 1];
    int want_fmt = FMT_PRIV;
    bool any_priv = false;
    for (uint32_t i = 0; i + 3 < cfg.count; i += 4)
        if (cfg.data.i32[i] == FMT_PRIV && !cfg.data.i32[i + 3]) any_priv = true;
    if (!any_priv) want_fmt = FMT_YUV;
    d->mode_count = 0;
    for (uint32_t i = 0; i + 3 < cfg.count && d->mode_count < MOCAP_CAM_MAX_MODES; i += 4) {
        if (cfg.data.i32[i] != want_fmt || cfg.data.i32[i + 3]) continue; // outputs only
        int w = cfg.data.i32[i + 1], h = cfg.data.i32[i + 2];
        if (w < 320 || h < 240) continue;
        double fps = 30.0;
        for (uint32_t k = 0; k + 3 < dur.count; k += 4)
            if (dur.data.i64[k] == want_fmt && dur.data.i64[k + 1] == w && dur.data.i64[k + 2] == h && dur.data.i64[k + 3] > 0)
                fps = 1e9 / (double)dur.data.i64[k + 3];
        if (fps > max_ae) fps = max_ae;
        MocapCamMode* md = &d->modes[d->mode_count++];
        md->width = w;
        md->height = h;
        md->fps = floor(fps + 0.5);
        snprintf(md->format, sizeof md->format, "H264");
    }
    qsort(d->modes, (size_t)d->mode_count, sizeof d->modes[0], cmp_mode);
}

int mocap_cam_list_platform(MocapCamDevice* out, int cap) {
    ACameraManager* mgr = ACameraManager_create();
    if (!mgr) return 0;
    ACameraIdList* ids = NULL;
    int n = 0;
    if (ACameraManager_getCameraIdList(mgr, &ids) == ACAMERA_OK && ids) {
        int back = 0, front = 0, other = 0;
        for (int i = 0; i < ids->numCameras && n < cap; i++) {
            ACameraMetadata* m = NULL;
            if (ACameraManager_getCameraCharacteristics(mgr, ids->cameraIds[i], &m) != ACAMERA_OK || !m) continue;
            MocapCamDevice* d = &out[n];
            memset(d, 0, sizeof *d);
            snprintf(d->id, sizeof d->id, "%s", ids->cameraIds[i]);
            ACameraMetadata_const_entry e = { 0 };
            int facing = -1;
            if (ACameraMetadata_getConstEntry(m, ACAMERA_LENS_FACING, &e) == ACAMERA_OK && e.count) facing = e.data.u8[0];
            d->facing = facing == ACAMERA_LENS_FACING_FRONT ? 1 : facing == ACAMERA_LENS_FACING_BACK ? 2 : 0;
            if (ACameraMetadata_getConstEntry(m, ACAMERA_SENSOR_ORIENTATION, &e) == ACAMERA_OK && e.count) d->rotation = e.data.i32[0];
            if (d->facing == 2) snprintf(d->name, sizeof d->name, "%s %d", TR("Câmera traseira"), ++back);
            else if (d->facing == 1) snprintf(d->name, sizeof d->name, "%s %d", TR("Câmera frontal"), ++front);
            else snprintf(d->name, sizeof d->name, "%s %d", TR("Câmera externa"), ++other);
            read_modes(m, d);
            ACameraMetadata_free(m);
            if (d->mode_count) n++;
        }
        ACameraManager_deleteCameraIdList(ids);
    }
    ACameraManager_delete(mgr);
    return n;
}

// --- An open camera ------------------------------------------------------------------------------------------------

typedef struct PhoneCam {
    MocapCam* cam;
    ACameraManager* mgr;
    ACameraDevice* dev;
    ACameraCaptureSession* session;
    ACaptureSessionOutputContainer* outputs;
    ACaptureSessionOutput* out_preview;
    ACaptureSessionOutput* out_encoder;
    ACameraOutputTarget* tgt_preview;
    ACameraOutputTarget* tgt_encoder;
    ACaptureRequest* request;
    AImageReader* reader;
    ANativeWindow* preview_win;
    int w, h, pw, ph, rotation;
    double fps;
    bool boottime;       // the sensor stamps on CLOCK_BOOTTIME
    double to_monotonic; // + to a sensor time in seconds: tl_time_seconds()
    uint8_t* rgba;
    // recording
    AMediaCodec* codec;
    ANativeWindow* enc_win;
    AMediaMuxer* muxer;
    int fd;
    ssize_t track;
    bool muxing;
    TlThread* drain;
    volatile double drain_deadline; // set when stopping
    ACameraDevice_StateCallbacks dcb;
    AImageReader_ImageListener lis;
    ACameraCaptureSession_stateCallbacks scb;
    MocapLock lock;
    double* times;
    int time_count, time_cap;
    char path[1024];
    volatile int failed;
} PhoneCam;

static void on_disconnected(void* ctx, ACameraDevice* d) {
    (void)d;
    ((PhoneCam*)ctx)->failed = 1;
}
static void on_error(void* ctx, ACameraDevice* d, int e) {
    (void)d;
    (void)e;
    ((PhoneCam*)ctx)->failed = 1;
}
static void on_session(void* ctx, ACameraCaptureSession* s) {
    (void)ctx;
    (void)s;
}

static double sensor_to_clock(const PhoneCam* p, int64_t ns) { return (double)ns * 1e-9 + p->to_monotonic; }

// The preview: the latest YUV image scaled to RGBA (nearest texel; a preview)
static void on_image(void* ctx, AImageReader* r) {
    PhoneCam* p = ctx;
    AImage* img = NULL;
    if (AImageReader_acquireLatestImage(r, &img) != AMEDIA_OK || !img) return;
    int32_t w = 0, h = 0, ys = 0, us = 0, vs = 0, up = 1, vp = 1;
    int64_t ts = 0;
    uint8_t *y = NULL, *u = NULL, *v = NULL;
    int ylen = 0, ulen = 0, vlen = 0;
    AImage_getWidth(img, &w);
    AImage_getHeight(img, &h);
    AImage_getTimestamp(img, &ts);
    AImage_getPlaneData(img, 0, &y, &ylen);
    AImage_getPlaneData(img, 1, &u, &ulen);
    AImage_getPlaneData(img, 2, &v, &vlen);
    AImage_getPlaneRowStride(img, 0, &ys);
    AImage_getPlaneRowStride(img, 1, &us);
    AImage_getPlaneRowStride(img, 2, &vs);
    AImage_getPlanePixelStride(img, 1, &up);
    AImage_getPlanePixelStride(img, 2, &vp);
    if (y && u && v && w > 0 && h > 0 && w <= p->pw && h <= p->ph && p->rgba) {
        for (int j = 0; j < h; j++) {
            uint8_t* d = p->rgba + (size_t)j * w * 4;
            for (int i = 0; i < w; i++) {
                size_t yi = (size_t)j * ys + i, ci_u = (size_t)(j / 2) * us + (size_t)(i / 2) * up,
                       ci_v = (size_t)(j / 2) * vs + (size_t)(i / 2) * vp;
                if ((int)yi >= ylen || (int)ci_u >= ulen || (int)ci_v >= vlen) continue;
                float Y = (float)y[yi] - 16.0f, U = (float)u[ci_u] - 128.0f, V = (float)v[ci_v] - 128.0f;
                float R = 1.164f * Y + 1.596f * V, G = 1.164f * Y - 0.392f * U - 0.813f * V, B = 1.164f * Y + 2.017f * U;
                d[i * 4 + 0] = (uint8_t)(R < 0 ? 0 : R > 255 ? 255 : R);
                d[i * 4 + 1] = (uint8_t)(G < 0 ? 0 : G > 255 ? 255 : G);
                d[i * 4 + 2] = (uint8_t)(B < 0 ? 0 : B > 255 ? 255 : B);
                d[i * 4 + 3] = 255;
            }
        }
        mocap_cam_deliver_preview(p->cam, p->rgba, w, h, w * 4, sensor_to_clock(p, ts));
    }
    AImage_delete(img);
}

static void free_session(PhoneCam* p) {
    if (p->session) {
        ACameraCaptureSession_stopRepeating(p->session);
        ACameraCaptureSession_close(p->session);
        p->session = NULL;
    }
    if (p->request) {
        ACaptureRequest_free(p->request);
        p->request = NULL;
    }
    if (p->tgt_preview) ACameraOutputTarget_free(p->tgt_preview);
    if (p->tgt_encoder) ACameraOutputTarget_free(p->tgt_encoder);
    p->tgt_preview = p->tgt_encoder = NULL;
    if (p->outputs) {
        if (p->out_preview) ACaptureSessionOutputContainer_remove(p->outputs, p->out_preview);
        if (p->out_encoder) ACaptureSessionOutputContainer_remove(p->outputs, p->out_encoder);
        ACaptureSessionOutputContainer_free(p->outputs);
        p->outputs = NULL;
    }
    if (p->out_preview) ACaptureSessionOutput_free(p->out_preview);
    if (p->out_encoder) ACaptureSessionOutput_free(p->out_encoder);
    p->out_preview = p->out_encoder = NULL;
}

// The session: the preview always, the encoder while recording; a repeating request at the camera's rate
static bool start_session(PhoneCam* p) {
    free_session(p);
    p->scb.context = p;
    p->scb.onClosed = on_session;
    p->scb.onReady = on_session;
    p->scb.onActive = on_session;
    if (ACaptureSessionOutputContainer_create(&p->outputs) != ACAMERA_OK) return false;
    if (ACaptureSessionOutput_create(p->preview_win, &p->out_preview) != ACAMERA_OK) return false;
    ACaptureSessionOutputContainer_add(p->outputs, p->out_preview);
    if (p->enc_win) {
        if (ACaptureSessionOutput_create(p->enc_win, &p->out_encoder) != ACAMERA_OK) return false;
        ACaptureSessionOutputContainer_add(p->outputs, p->out_encoder);
    }
    if (ACameraDevice_createCaptureSession(p->dev, p->outputs, &p->scb, &p->session) != ACAMERA_OK) return false;
    if (ACameraDevice_createCaptureRequest(p->dev, p->enc_win ? TEMPLATE_RECORD : TEMPLATE_PREVIEW, &p->request) != ACAMERA_OK)
        return false;
    ACameraOutputTarget_create(p->preview_win, &p->tgt_preview);
    ACaptureRequest_addTarget(p->request, p->tgt_preview);
    if (p->enc_win) {
        ACameraOutputTarget_create(p->enc_win, &p->tgt_encoder);
        ACaptureRequest_addTarget(p->request, p->tgt_encoder);
    }
    int32_t range[2] = { (int32_t)(p->fps + 0.5), (int32_t)(p->fps + 0.5) };
    ACaptureRequest_setEntry_i32(p->request, ACAMERA_CONTROL_AE_TARGET_FPS_RANGE, 2, range);
    int32_t stab = ACAMERA_CONTROL_VIDEO_STABILIZATION_MODE_OFF; // stabilization moves the image: bad for tracking
    ACaptureRequest_setEntry_i32(p->request, ACAMERA_CONTROL_VIDEO_STABILIZATION_MODE, 1, (const int32_t*)&stab);
    ACaptureRequest* reqs[1] = { p->request };
    return ACameraCaptureSession_setRepeatingRequest(p->session, NULL, 1, reqs, NULL) == ACAMERA_OK;
}

static void close_device(PhoneCam* p) {
    free_session(p);
    if (p->dev) ACameraDevice_close(p->dev);
    p->dev = NULL;
    if (p->reader) AImageReader_delete(p->reader); // its window goes with it
    p->reader = NULL;
    p->preview_win = NULL;
    if (p->mgr) ACameraManager_delete(p->mgr);
    p->mgr = NULL;
}

// --- Recording: the hardware encoder fed by the camera, drained to the muxer on a thread ---------------------------

static void finish_muxer(PhoneCam* p) {
    if (p->muxer) {
        if (p->muxing) AMediaMuxer_stop(p->muxer);
        AMediaMuxer_delete(p->muxer);
        p->muxer = NULL;
    }
    p->muxing = false;
    if (p->fd >= 0) close(p->fd);
    p->fd = -1;
}

static int drain_main(void* arg) {
    PhoneCam* p = arg;
    for (;;) {
        AMediaCodecBufferInfo info;
        ssize_t i = AMediaCodec_dequeueOutputBuffer(p->codec, &info, 10000);
        if (i == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat* f = AMediaCodec_getOutputFormat(p->codec);
            if (f && p->muxer && !p->muxing) {
                p->track = AMediaMuxer_addTrack(p->muxer, f);
                p->muxing = p->track >= 0 && AMediaMuxer_start(p->muxer) == AMEDIA_OK;
                if (!p->muxing) p->failed = 1;
            }
            if (f) AMediaFormat_delete(f);
            continue;
        }
        if (i < 0) {
            if (p->drain_deadline > 0.0 && tl_time_seconds() > p->drain_deadline) break; // the end never came
            continue;
        }
        size_t cap = 0;
        uint8_t* data = AMediaCodec_getOutputBuffer(p->codec, (size_t)i, &cap);
        bool eos = (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
        if (data && info.size > 0 && !(info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG) && p->muxing) {
            AMediaMuxer_writeSampleData(p->muxer, (size_t)p->track, data + info.offset, &info);
            MOCAP_LOCK(&p->lock);
            if (p->time_count == p->time_cap) {
                int c = p->time_cap ? p->time_cap * 2 : 1024;
                double* g = realloc(p->times, (size_t)c * sizeof *g);
                if (g) {
                    p->times = g;
                    p->time_cap = c;
                }
            }
            if (p->time_count < p->time_cap) p->times[p->time_count++] = sensor_to_clock(p, info.presentationTimeUs * 1000);
            MOCAP_UNLOCK(&p->lock);
        }
        AMediaCodec_releaseOutputBuffer(p->codec, (size_t)i, false);
        if (eos) break;
    }
    return 0;
}

static bool phone_record_start(MocapCam* c, const char* path, char* err, size_t err_cap) {
    PhoneCam* p = mocap_cam_impl(c);
    snprintf(p->path, sizeof p->path, "%s", path);
    p->codec = AMediaCodec_createEncoderByType("video/avc");
    if (!p->codec) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("O celular não tem codificador H.264."));
        return false;
    }
    AMediaFormat* f = AMediaFormat_new();
    AMediaFormat_setString(f, AMEDIAFORMAT_KEY_MIME, "video/avc");
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_WIDTH, p->w);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_HEIGHT, p->h);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_COLOR_FORMAT, COLOR_FORMAT_SURFACE);
    double bps = 0.25 * p->w * p->h * p->fps; // high: ~16 Mbit/s at 1080p30, ~60 at 4K
    if (bps > 80e6) bps = 80e6;
    if (bps < 4e6) bps = 4e6;
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_BIT_RATE, (int32_t)bps);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_FRAME_RATE, (int32_t)(p->fps + 0.5));
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_I_FRAME_INTERVAL, 1);
    media_status_t st = AMediaCodec_configure(p->codec, f, NULL, NULL, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
    AMediaFormat_delete(f);
    if (st != AMEDIA_OK || AMediaCodec_createInputSurface(p->codec, &p->enc_win) != AMEDIA_OK || !p->enc_win) {
        AMediaCodec_delete(p->codec);
        p->codec = NULL;
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("O codificador de vídeo do celular não aceitou este tamanho."));
        return false;
    }
    p->fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0644);
    p->muxer = p->fd >= 0 ? AMediaMuxer_new(p->fd, AMEDIAMUXER_OUTPUT_FORMAT_MPEG_4) : NULL;
    if (!p->muxer) {
        finish_muxer(p);
        ANativeWindow_release(p->enc_win);
        p->enc_win = NULL;
        AMediaCodec_delete(p->codec);
        p->codec = NULL;
        if (err && err_cap) snprintf(err, err_cap, TR("Não foi possível gravar %s"), path);
        return false;
    }
    AMediaMuxer_setOrientationHint(p->muxer, p->rotation);
    p->track = -1;
    p->time_count = 0;
    AMediaCodec_start(p->codec);
    p->drain_deadline = 0.0;
    p->drain = tl_thread_start(drain_main, p);
    if (!start_session(p)) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("A câmera não aceitou gravar neste modo."));
        p->drain_deadline = tl_time_seconds() + 1.0;
        AMediaCodec_signalEndOfInputStream(p->codec);
        tl_thread_join(p->drain);
        p->drain = NULL;
        AMediaCodec_stop(p->codec);
        AMediaCodec_delete(p->codec);
        p->codec = NULL;
        ANativeWindow_release(p->enc_win);
        p->enc_win = NULL;
        finish_muxer(p);
        start_session(p);
        return false;
    }
    return true;
}

static bool phone_record_stop(MocapCam* c, double** times, int* count, char* path, size_t path_cap, char* err,
                              size_t err_cap) {
    PhoneCam* p = mocap_cam_impl(c);
    // the camera stops feeding the encoder first (back to the preview alone), then the encoder ends its stream
    ANativeWindow* enc = p->enc_win;
    p->enc_win = NULL;
    start_session(p);
    if (p->codec) {
        p->drain_deadline = tl_time_seconds() + 4.0; // drain_main ends at the end of stream, or gives up then
        AMediaCodec_signalEndOfInputStream(p->codec);
        tl_thread_join(p->drain);
        p->drain = NULL;
        AMediaCodec_stop(p->codec);
        AMediaCodec_delete(p->codec);
        p->codec = NULL;
    }
    if (enc) ANativeWindow_release(enc);
    finish_muxer(p);
    MOCAP_LOCK(&p->lock);
    *times = p->times;
    *count = p->time_count;
    p->times = NULL;
    p->time_count = p->time_cap = 0;
    MOCAP_UNLOCK(&p->lock);
    snprintf(path, path_cap, "%s", p->path);
    if (*count == 0) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Nenhum quadro chegou da câmera."));
        return false;
    }
    return true;
}

static void phone_close(MocapCam* c) {
    PhoneCam* p = mocap_cam_impl(c);
    if (!p) return;
    close_device(p);
    free(p->rgba);
    free(p->times);
    MOCAP_LOCK_FREE(&p->lock);
    free(p);
}

static const MocapCamOps PHONE_OPS = { phone_close, phone_record_start, phone_record_stop };

// Whether the app may use the camera (TlenderActivity.cameraPermission; asks the user when ask)
bool tl_android_camera_permission(bool ask);

MocapCam* mocap_cam_open_platform(const char* id, int width, int height, double fps, char* err, size_t err_cap) {
    if (!tl_android_camera_permission(true)) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Permita o uso da câmera ao Tlender e tente de novo."));
        return NULL;
    }
    MocapCamDevice* devs = calloc(8, sizeof *devs);
    if (!devs) return NULL;
    int n = mocap_cam_list_platform(devs, 8), at = -1;
    for (int i = 0; i < n; i++)
        if (strcmp(devs[i].id, id) == 0) at = i;
    if (at < 0) {
        free(devs);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Câmera não encontrada."));
        return NULL;
    }
    int k = mocap_cam_pick_mode(&devs[at], width, height, fps);
    PhoneCam* p = calloc(1, sizeof *p);
    if (!p || k < 0) {
        free(p);
        free(devs);
        return NULL;
    }
    p->fd = -1;
    MOCAP_LOCK_INIT(&p->lock);
    p->w = devs[at].modes[k].width;
    p->h = devs[at].modes[k].height;
    p->fps = fps > 0.0 && fps < devs[at].modes[k].fps ? fps : devs[at].modes[k].fps;
    p->rotation = devs[at].rotation;
    char name[128];
    snprintf(name, sizeof name, "%s", devs[at].name);
    free(devs);
    p->mgr = ACameraManager_create();
    ACameraMetadata* m = NULL;
    if (p->mgr && ACameraManager_getCameraCharacteristics(p->mgr, id, &m) == ACAMERA_OK && m) {
        ACameraMetadata_const_entry e = { 0 };
        p->boottime = ACameraMetadata_getConstEntry(m, ACAMERA_SENSOR_INFO_TIMESTAMP_SOURCE, &e) == ACAMERA_OK && e.count &&
                      e.data.u8[0] == ACAMERA_SENSOR_INFO_TIMESTAMP_SOURCE_REALTIME;
        // the preview: the smallest YUV size of the same shape at least 320 wide (up to 640)
        ACameraMetadata_const_entry cfg = { 0 };
        p->pw = 640;
        p->ph = 480;
        if (ACameraMetadata_getConstEntry(m, ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, &cfg) == ACAMERA_OK) {
            int bw = 0, bh = 0;
            for (uint32_t i = 0; i + 3 < cfg.count; i += 4) {
                int f = cfg.data.i32[i], w = cfg.data.i32[i + 1], h = cfg.data.i32[i + 2];
                if (f != FMT_YUV || cfg.data.i32[i + 3] || w < 320 || w > 640) continue;
                if ((long long)w * p->h != (long long)h * p->w) continue;
                if (!bw || w < bw) {
                    bw = w;
                    bh = h;
                }
            }
            if (bw) {
                p->pw = bw;
                p->ph = bh;
            }
        }
        ACameraMetadata_free(m);
    }
    // sensor seconds + to_monotonic = tl_time_seconds
    p->to_monotonic = p->boottime ? clock_s(CLOCK_MONOTONIC) - clock_s(CLOCK_BOOTTIME) : 0.0;
    p->rgba = malloc((size_t)p->pw * p->ph * 4);
    p->cam = mocap_cam_new(&PHONE_OPS, p, name, p->w, p->h, p->fps, p->rotation);
    if (!p->cam || !p->rgba) {
        if (p->cam) {
            mocap_cam_close(p->cam); // frees p (phone_close)
        } else {
            close_device(p);
            free(p->rgba);
            free(p);
        }
        return NULL;
    }
    p->dcb.context = p;
    p->dcb.onDisconnected = on_disconnected;
    p->dcb.onError = on_error;
    p->lis.context = p;
    p->lis.onImageAvailable = on_image;
    bool ok = p->mgr && ACameraManager_openCamera(p->mgr, id, &p->dcb, &p->dev) == ACAMERA_OK &&
              AImageReader_new(p->pw, p->ph, FMT_YUV, 3, &p->reader) == AMEDIA_OK &&
              AImageReader_setImageListener(p->reader, &p->lis) == AMEDIA_OK &&
              AImageReader_getWindow(p->reader, &p->preview_win) == AMEDIA_OK && start_session(p);
    if (!ok) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("A câmera não abriu (em uso por outro programa ou desconectada)."));
        mocap_cam_close(p->cam);
        return NULL;
    }
    return p->cam;
}

#endif

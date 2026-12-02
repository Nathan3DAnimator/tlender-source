// B4: recording a camera tracking take with ARCore (artake_rec.h).
#include "artake_rec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "artake.h"
#include "i18n.h"
#include "vcam_arcore.h"

#ifdef __ANDROID__
#include <android/log.h>
#include <android/looper.h>
#include <android/sensor.h>
#include <fcntl.h>
#include <math.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaMuxer.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

#include "platform_files.h"

#ifndef TLENDER_VERSION
#define TLENDER_VERSION "?"
#endif

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "Tlender", __VA_ARGS__)
#define COLOR_FormatYUV420SemiPlanar 21
#define REC_SLOTS 4

typedef struct Slot {
    uint8_t* nv12;
    ArTakeFrame meta;
} Slot;

struct ArTakeRec {
    char takes_dir[1024], device[96];
    VcamAr* ar;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    // live state (the session's thread writes it)
    ArTakeRecStatus st;
    double rate_t0;
    int rate_n;
    float prev_view[16];
    int64_t prev_ts;
    bool had_prev;
    int luma_tick;
    // the take being recorded
    bool rec;
    int rot, sw, sh, vw, vh, fps;
    char dir[1024];
    AMediaCodec* codec;
    AMediaMuxer* mux;
    int fd, track;
    bool mux_started;
    int stride, slice;
    char codec_name[64];
    pthread_t enc_th;
    volatile int enc_stop;
    Slot slot[REC_SLOTS];
    int head, tail, count;
    FILE *fq, *fdep, *flight;
    uint32_t frames, dropped, depth_maps, tracked, lights;
    int64_t ts0;
    double t_start;
    // the IMU
    pthread_t imu_th;
    volatile int imu_quit, imu_running;
    bool imu_started;
    ArTakeImu* imu;
    int imu_n, imu_cap;
    bool imu_on;
    float gyro_hz, accel_hz;
};

static double now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

// --- The encoder (the RealScan's recorder.c) ------------------------------------------------------------------------

static void enc_drain(ArTakeRec* r, bool eos) {
    for (int guard = 0; guard < 1000; guard++) {
        AMediaCodecBufferInfo info;
        ssize_t idx = AMediaCodec_dequeueOutputBuffer(r->codec, &info, eos ? 10000 : 0);
        if (idx == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat* f = AMediaCodec_getOutputFormat(r->codec);
            r->track = (int)AMediaMuxer_addTrack(r->mux, f);
            AMediaFormat_delete(f);
            AMediaMuxer_start(r->mux);
            r->mux_started = true;
            continue;
        }
        if (idx == AMEDIACODEC_INFO_TRY_AGAIN_LATER) {
            if (!eos) return;
            continue;
        }
        if (idx < 0) continue;
        size_t sz = 0;
        uint8_t* buf = AMediaCodec_getOutputBuffer(r->codec, (size_t)idx, &sz);
        bool config = (info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG) != 0;
        if (buf && info.size > 0 && r->mux_started && !config)
            AMediaMuxer_writeSampleData(r->mux, (size_t)r->track, buf + info.offset, &info);
        AMediaCodec_releaseOutputBuffer(r->codec, (size_t)idx, false);
        if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) return;
    }
}

// Compact NV12 of the sensor (sw x sh) -> the encoder's buffer turned (vw x vh, its stride and slice)
static void rotate_nv12(const uint8_t* src, int sw, int sh, int rot, uint8_t* dst, int stride, int slice) {
    const uint8_t *sy = src, *suv = src + (size_t)sw * sh;
    uint8_t *dy = dst, *duv = dst + (size_t)stride * slice;
    if (rot == 0) {
        for (int y = 0; y < sh; y++) memcpy(dy + (size_t)y * stride, sy + (size_t)y * sw, (size_t)sw);
        for (int y = 0; y < sh / 2; y++) memcpy(duv + (size_t)y * stride, suv + (size_t)y * sw, (size_t)sw);
        return;
    }
    int vw = rot == 180 ? sw : sh, vh = rot == 180 ? sh : sw;
    for (int by = 0; by < vh; by += 16) // luma in 16x16 blocks (closer memory)
        for (int bx = 0; bx < vw; bx += 16)
            for (int y = by; y < by + 16 && y < vh; y++) {
                uint8_t* o = dy + (size_t)y * stride;
                for (int x = bx; x < bx + 16 && x < vw; x++) {
                    int xs, ys;
                    if (rot == 90) xs = y, ys = sh - 1 - x;
                    else if (rot == 180) xs = sw - 1 - x, ys = sh - 1 - y;
                    else xs = sw - 1 - y, ys = x;
                    o[x] = sy[(size_t)ys * sw + xs];
                }
            }
    int cw = vw / 2, chh = vh / 2, scw = sw / 2, sch = sh / 2;
    for (int y = 0; y < chh; y++) {
        uint8_t* o = duv + (size_t)y * stride;
        for (int x = 0; x < cw; x++) {
            int xs, ys;
            if (rot == 90) xs = y, ys = sch - 1 - x;
            else if (rot == 180) xs = scw - 1 - x, ys = sch - 1 - y;
            else xs = scw - 1 - y, ys = x;
            const uint8_t* q = suv + (size_t)ys * sw + 2 * xs;
            o[2 * x] = q[0], o[2 * x + 1] = q[1];
        }
    }
}

static void* enc_main(void* arg) {
    ArTakeRec* r = arg;
    for (;;) {
        pthread_mutex_lock(&r->mu);
        while (!r->count && !r->enc_stop) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 5000000;
            if (ts.tv_nsec >= 1000000000) ts.tv_sec++, ts.tv_nsec -= 1000000000;
            pthread_cond_timedwait(&r->cv, &r->mu, &ts);
            if (!r->count) {
                pthread_mutex_unlock(&r->mu);
                enc_drain(r, false);
                pthread_mutex_lock(&r->mu);
            }
        }
        if (!r->count && r->enc_stop) {
            pthread_mutex_unlock(&r->mu);
            break;
        }
        int si = r->tail;
        pthread_mutex_unlock(&r->mu);
        ssize_t in = -1;
        for (int tries = 0; tries < 200 && in < 0; tries++) {
            in = AMediaCodec_dequeueInputBuffer(r->codec, 5000);
            if (in < 0) enc_drain(r, false);
        }
        if (in >= 0) {
            size_t cap = 0;
            uint8_t* dst = AMediaCodec_getInputBuffer(r->codec, (size_t)in, &cap);
            size_t need = (size_t)r->stride * r->slice * 3 / 2;
            ArTakeFrame meta = r->slot[si].meta;
            if (!r->frames) r->ts0 = meta.timestamp_ns;
            int64_t pts = (meta.timestamp_ns - r->ts0) / 1000;
            if (dst && cap >= need) {
                rotate_nv12(r->slot[si].nv12, r->sw, r->sh, r->rot, dst, r->stride, r->slice);
                AMediaCodec_queueInputBuffer(r->codec, (size_t)in, 0, need, (uint64_t)pts, 0);
                meta.index = r->frames++;
                meta.pts_us = pts;
                fwrite(&meta, sizeof meta, 1, r->fq); // the record goes in with its frame
                if (meta.flags & ARTAKE_TRACKING) r->tracked++;
            } else {
                AMediaCodec_queueInputBuffer(r->codec, (size_t)in, 0, 0, (uint64_t)pts, 0);
                r->dropped++;
            }
        } else {
            r->dropped++;
        }
        enc_drain(r, false);
        pthread_mutex_lock(&r->mu);
        r->tail = (r->tail + 1) % REC_SLOTS;
        r->count--;
        pthread_mutex_unlock(&r->mu);
    }
    ssize_t in = -1;
    for (int tries = 0; tries < 100 && in < 0; tries++) {
        in = AMediaCodec_dequeueInputBuffer(r->codec, 10000);
        if (in < 0) enc_drain(r, false);
    }
    if (in >= 0) AMediaCodec_queueInputBuffer(r->codec, (size_t)in, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
    enc_drain(r, true);
    return NULL;
}

static bool enc_open(ArTakeRec* r, char* err, size_t cap) {
    const char* mime = "video/avc";
    r->codec = AMediaCodec_createEncoderByType(mime);
    if (!r->codec) {
        snprintf(err, cap, "%s", TR("Este celular não tem codificador H.264."));
        return false;
    }
    char* nm = NULL;
    if (AMediaCodec_getName(r->codec, &nm) == AMEDIA_OK && nm) {
        snprintf(r->codec_name, sizeof r->codec_name, "%s", nm);
        AMediaCodec_releaseName(r->codec, nm);
    }
    int bitrate = r->vw * r->vh >= 1920 * 1080 ? 40000000 : 20000000;
    AMediaFormat* f = AMediaFormat_new();
    AMediaFormat_setString(f, AMEDIAFORMAT_KEY_MIME, mime);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_WIDTH, r->vw);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_HEIGHT, r->vh);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_COLOR_FORMAT, COLOR_FormatYUV420SemiPlanar);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_BIT_RATE, bitrate);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_FRAME_RATE, r->fps > 0 ? r->fps : 30);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_I_FRAME_INTERVAL, 1);
    AMediaFormat_setInt32(f, "max-bframes", 0);
    AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_COLOR_RANGE, 1); // full range (the camera gives JFIF)
    media_status_t st = AMediaCodec_configure(r->codec, f, NULL, NULL, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
    AMediaFormat_delete(f);
    if (st != AMEDIA_OK) {
        snprintf(err, cap, TR("O codificador recusou %dx%d (%d)."), r->vw, r->vh, (int)st);
        AMediaCodec_delete(r->codec);
        r->codec = NULL;
        return false;
    }
    AMediaFormat* inf = AMediaCodec_getInputFormat(r->codec);
    int32_t stride = r->vw, slice = r->vh;
    if (inf) {
        AMediaFormat_getInt32(inf, AMEDIAFORMAT_KEY_STRIDE, &stride);
        AMediaFormat_getInt32(inf, AMEDIAFORMAT_KEY_SLICE_HEIGHT, &slice);
        AMediaFormat_delete(inf);
    }
    r->stride = stride >= r->vw ? stride : r->vw;
    r->slice = slice >= r->vh ? slice : r->vh;
    if (AMediaCodec_start(r->codec) != AMEDIA_OK) {
        snprintf(err, cap, "%s", TR("O codificador não começou."));
        AMediaCodec_delete(r->codec);
        r->codec = NULL;
        return false;
    }
    char p[1200];
    snprintf(p, sizeof p, "%s/video.mp4", r->dir);
    r->fd = open(p, O_CREAT | O_RDWR | O_TRUNC, 0644);
    r->mux = r->fd >= 0 ? AMediaMuxer_new(r->fd, AMEDIAMUXER_OUTPUT_FORMAT_MPEG_4) : NULL;
    if (!r->mux) {
        snprintf(err, cap, TR("Não foi possível criar %s"), p);
        AMediaCodec_stop(r->codec);
        AMediaCodec_delete(r->codec);
        r->codec = NULL;
        if (r->fd >= 0) close(r->fd);
        return false;
    }
    LOGI("tomada: %s %dx%d (rotação %d), %d fps, %.0f Mbit/s, stride %d slice %d", r->codec_name, r->vw, r->vh, r->rot,
         r->fps, bitrate / 1e6, r->stride, r->slice);
    return true;
}

// --- The IMU (the RealScan's imu.c) ---------------------------------------------------------------------------------

static void imu_push(ArTakeRec* r, int64_t t, uint32_t type, const float* v) {
    pthread_mutex_lock(&r->mu);
    if (r->imu_on) {
        if (r->imu_n == r->imu_cap) {
            int nc = r->imu_cap ? r->imu_cap * 2 : 65536;
            ArTakeImu* nb = realloc(r->imu, sizeof *nb * (size_t)nc);
            if (nb) r->imu = nb, r->imu_cap = nc;
        }
        if (r->imu_n < r->imu_cap) {
            ArTakeImu* e = &r->imu[r->imu_n++];
            e->t_ns = t, e->type = type, e->v[0] = v[0], e->v[1] = v[1], e->v[2] = v[2];
        }
    }
    pthread_mutex_unlock(&r->mu);
}

static void* imu_main(void* arg) {
    ArTakeRec* r = arg;
    ALooper* lp = ALooper_prepare(ALOOPER_PREPARE_ALLOW_NON_CALLBACKS);
    ASensorManager* sm = ASensorManager_getInstanceForPackage("com.tlender.mobile");
    if (!sm) {
        r->imu_running = 0;
        return NULL;
    }
    const ASensor* acc = ASensorManager_getDefaultSensor(sm, ASENSOR_TYPE_ACCELEROMETER);
    const ASensor* gyr = ASensorManager_getDefaultSensor(sm, ASENSOR_TYPE_GYROSCOPE);
    ASensorEventQueue* q = ASensorManager_createEventQueue(sm, lp, 1, NULL, NULL);
    if (!q) {
        r->imu_running = 0;
        return NULL;
    }
    int da = acc ? ASensor_getMinDelay(acc) : 0, dg = gyr ? ASensor_getMinDelay(gyr) : 0;
    if (acc) ASensorEventQueue_registerSensor(q, acc, da > 0 ? da : 2500, 0);
    if (gyr) ASensorEventQueue_registerSensor(q, gyr, dg > 0 ? dg : 2500, 0);
    int64_t tg0 = 0, ta0 = 0;
    int ng = 0, na = 0;
    while (!r->imu_quit) {
        ALooper_pollOnce(100, NULL, NULL, NULL);
        ASensorEvent ev[64];
        ssize_t k;
        while ((k = ASensorEventQueue_getEvents(q, ev, 64)) > 0) {
            for (ssize_t i = 0; i < k; i++) {
                const ASensorEvent* e = &ev[i];
                if (e->type == ASENSOR_TYPE_GYROSCOPE) {
                    imu_push(r, e->timestamp, ARTAKE_IMU_GYRO, e->vector.v);
                    if (!tg0) tg0 = e->timestamp;
                    if (++ng == 400) r->gyro_hz = (float)(ng / ((e->timestamp - tg0) * 1e-9)), ng = 0, tg0 = e->timestamp;
                } else if (e->type == ASENSOR_TYPE_ACCELEROMETER) {
                    imu_push(r, e->timestamp, ARTAKE_IMU_ACCEL, e->acceleration.v);
                    if (!ta0) ta0 = e->timestamp;
                    if (++na == 400) r->accel_hz = (float)(na / ((e->timestamp - ta0) * 1e-9)), na = 0, ta0 = e->timestamp;
                }
            }
        }
    }
    if (acc) ASensorEventQueue_disableSensor(q, acc);
    if (gyr) ASensorEventQueue_disableSensor(q, gyr);
    ASensorManager_destroyEventQueue(sm, q);
    r->imu_running = 0;
    return NULL;
}

// --- Every frame of the session (its thread) -------------------------------------------------------------------------

static float luma_mean(const VcamArFrame* f) {
    double s = 0;
    int n = 0;
    for (int y = 0; y < f->h; y += 16)
        for (int x = 0; x < f->w; x += 16) s += f->y[(size_t)y * f->row_y + x], n++;
    return n ? (float)(s / n) : 0;
}

static void on_frame(void* user, const VcamArFrame* f) {
    ArTakeRec* r = user;
    double now = now_s();
    // speeds, blur (rotation during the exposure at the focal), brightness
    float ang = 0, lin = 0;
    if (f->tracking && r->had_prev) {
        double dt = (f->ts_ns - r->prev_ts) * 1e-9;
        if (dt > 0 && dt < 0.25) {
            // the centers: C = -R^T t
            float c0[3], c1[3], tr = 0;
            for (int k = 0; k < 3; k++) {
                c0[k] = -(r->prev_view[k * 4] * r->prev_view[12] + r->prev_view[k * 4 + 1] * r->prev_view[13] +
                          r->prev_view[k * 4 + 2] * r->prev_view[14]);
                c1[k] = -(f->view[k * 4] * f->view[12] + f->view[k * 4 + 1] * f->view[13] + f->view[k * 4 + 2] * f->view[14]);
            }
            // the relative rotation's angle: trace(R1 R0^T)
            for (int i = 0; i < 3; i++)
                for (int k = 0; k < 3; k++) tr += f->view[k * 4 + i] * r->prev_view[k * 4 + i];
            float cs = (tr - 1) * 0.5f;
            cs = cs < -1 ? -1 : cs > 1 ? 1 : cs;
            ang = acosf(cs) * 57.29578f / (float)dt;
            float d = sqrtf((c1[0] - c0[0]) * (c1[0] - c0[0]) + (c1[1] - c0[1]) * (c1[1] - c0[1]) + (c1[2] - c0[2]) * (c1[2] - c0[2]));
            lin = d / (float)dt;
        }
    }
    if (f->tracking) memcpy(r->prev_view, f->view, sizeof r->prev_view), r->prev_ts = f->ts_ns;
    r->had_prev = f->tracking;
    pthread_mutex_lock(&r->mu);
    ArTakeRecStatus* st = &r->st;
    st->ang_speed = 0.7f * st->ang_speed + 0.3f * ang;
    st->lin_speed = 0.7f * st->lin_speed + 0.3f * lin;
    double exp_s = f->exposure_ns > 0 ? f->exposure_ns * 1e-9 : 1.0 / 60;
    st->blur_px = (float)(st->ang_speed * 3.14159265 / 180.0 * exp_s * f->intr[0] + st->lin_speed * exp_s * f->intr[0] / 2.0);
    if ((r->luma_tick++ & 3) == 0) st->luma = luma_mean(f);
    st->tracking = f->tracking;
    st->features = f->features;
    r->rate_n++;
    if (now - r->rate_t0 >= 1.0) {
        st->fps = (float)(r->rate_n / (now - r->rate_t0));
        r->rate_n = 0, r->rate_t0 = now;
    }
    bool rec = r->rec && f->w == r->sw && f->h == r->sh;
    int si = r->head;
    bool full = r->count == REC_SLOTS;
    if (rec && full) r->dropped++;
    float blur = st->blur_px, lum = st->luma, angs = st->ang_speed, lins = st->lin_speed;
    pthread_mutex_unlock(&r->mu);
    if (!rec) return;
    // the depth map with the frame that enters now
    if (f->depth && r->fdep) {
        ArTakeDepth h;
        memset(&h, 0, sizeof h);
        h.t_ns = f->dts;
        pthread_mutex_lock(&r->mu);
        h.frame = r->frames + (uint32_t)r->count;
        pthread_mutex_unlock(&r->mu);
        h.w = (uint16_t)f->dw, h.h = (uint16_t)f->dh;
        memcpy(&h.fx, f->dintr, sizeof f->dintr);
        memcpy(h.view, f->dview, sizeof h.view);
        h.has_conf = f->depth_conf != NULL;
        fwrite(&h, sizeof h, 1, r->fdep);
        fwrite(f->depth, 2, (size_t)f->dw * f->dh, r->fdep);
        if (f->depth_conf) fwrite(f->depth_conf, 1, (size_t)f->dw * f->dh, r->fdep);
        r->depth_maps++;
    }
    // (B5) the light estimate (luz.bin, the RealScan's rs_take_light + its cubemap), opened with the first one
    if (f->light_new) {
        if (!r->flight) {
            char lp[1200];
            snprintf(lp, sizeof lp, "%s/luz.bin", r->dir);
            r->flight = fopen(lp, "wb");
        }
        if (r->flight) {
            ArTakeLight L;
            memset(&L, 0, sizeof L);
            L.t_ns = f->light_ts;
            pthread_mutex_lock(&r->mu);
            L.frame = r->frames + (uint32_t)r->count;
            pthread_mutex_unlock(&r->mu);
            L.valid = 1;
            memcpy(L.main_dir, f->light_dir, sizeof L.main_dir);
            memcpy(L.main_rgb, f->light_rgb, sizeof L.main_rgb);
            memcpy(L.sh, f->light_sh, sizeof L.sh);
            L.pixel_intensity = f->light_pixel;
            memcpy(L.color_correction, f->light_cc, sizeof L.color_correction);
            L.cube_size = f->cube && f->cube_size > 0 ? (uint32_t)f->cube_size : 0;
            fwrite(&L, sizeof L, 1, r->flight);
            if (L.cube_size) fwrite(f->cube, 8, (size_t)L.cube_size * L.cube_size * 6, r->flight);
            r->lights++;
        }
    }
    if (full) return;
    // the image (planes of the YUV) into the slot, compact NV12
    uint8_t* d = r->slot[si].nv12;
    int w = f->w, h = f->h;
    for (int y = 0; y < h; y++) memcpy(d + (size_t)y * w, f->y + (size_t)y * f->row_y, (size_t)w);
    uint8_t* uv = d + (size_t)w * h;
    bool nv12 = f->pix_uv == 2 && f->v == f->u + 1, nv21 = f->pix_uv == 2 && f->u == f->v + 1;
    for (int y = 0; y < h / 2; y++) {
        uint8_t* o = uv + (size_t)y * w;
        if (nv12) {
            memcpy(o, f->u + (size_t)y * f->row_uv, (size_t)w);
        } else if (nv21) {
            const uint8_t* q = f->v + (size_t)y * f->row_uv;
            for (int x = 0; x < w / 2; x++) o[2 * x] = q[2 * x + 1], o[2 * x + 1] = q[2 * x];
        } else {
            const uint8_t *su = f->u + (size_t)y * f->row_uv, *sv = f->v + (size_t)y * f->row_uv;
            for (int x = 0; x < w / 2; x++) o[2 * x] = su[x * f->pix_uv], o[2 * x + 1] = sv[x * f->pix_uv];
        }
    }
    ArTakeFrame* m = &r->slot[si].meta;
    memset(m, 0, sizeof *m);
    m->flags = (f->tracking ? ARTAKE_TRACKING : 0) | (f->exposure_ns > 0 ? ARTAKE_EXPOSURE : 0) | (f->depth ? ARTAKE_DEPTH : 0);
    m->timestamp_ns = f->ts_ns;
    memcpy(m->view, f->view, sizeof m->view);
    m->fx = f->intr[0], m->fy = f->intr[1], m->cx = f->intr[2], m->cy = f->intr[3];
    m->exposure_ns = f->exposure_ns, m->frame_duration_ns = f->frame_ns, m->rs_skew_ns = f->skew_ns;
    m->iso = f->iso;
    m->focus_diopters = f->focus_d;
    m->ois = (uint8_t)(f->ois < 0 ? 255 : f->ois);
    m->eis = (uint8_t)(f->eis < 0 ? 255 : f->eis);
    m->af_state = (uint8_t)(f->af_state < 0 ? 255 : f->af_state);
    m->ae_state = (uint8_t)(f->ae_state < 0 ? 255 : f->ae_state);
    m->features = (uint16_t)(f->features > 65535 ? 65535 : f->features);
    m->tracking_fail = (uint16_t)f->fail;
    m->ang_speed = angs, m->lin_speed = lins, m->blur_px = blur, m->luma = lum;
    pthread_mutex_lock(&r->mu);
    r->head = (r->head + 1) % REC_SLOTS;
    r->count++;
    pthread_cond_signal(&r->cv);
    pthread_mutex_unlock(&r->mu);
}

// --- The API ---------------------------------------------------------------------------------------------------------

ArTakeRec* artake_rec_open(const char* takes_dir, const char* device_name, char* err, size_t err_cap) {
    ArTakeRec* r = calloc(1, sizeof *r);
    if (!r) return NULL;
    snprintf(r->takes_dir, sizeof r->takes_dir, "%s", takes_dir);
    snprintf(r->device, sizeof r->device, "%s", device_name && device_name[0] ? device_name : "Tlender Mobile");
    pthread_mutex_init(&r->mu, NULL);
    pthread_cond_init(&r->cv, NULL);
    r->fd = -1;
    r->rate_t0 = now_s();
    VcamArCaptureOpts o = { .fps60 = false, .depth = true, .light = true, .max_h = 1080 };
    char e2[200] = "";
    r->ar = vcam_ar_open_capture(&o, on_frame, r, e2, sizeof e2);
    if (!r->ar) {
        if (err) snprintf(err, err_cap, "%s", e2);
        pthread_mutex_destroy(&r->mu);
        pthread_cond_destroy(&r->cv);
        free(r);
        return NULL;
    }
    r->imu_running = 1;
    r->imu_started = pthread_create(&r->imu_th, NULL, imu_main, r) == 0;
    if (!r->imu_started) r->imu_running = 0;
    return r;
}

bool artake_rec_start(ArTakeRec* r, int rotation, char* err, size_t err_cap) {
    if (!r || r->rec) return false;
    int w = 0, h = 0, fps = 30;
    bool depth = false;
    if (!vcam_ar_capture_info(r->ar, &w, &h, &fps, &depth) || w <= 0) {
        snprintf(err, err_cap, "%s", TR("O ARCore ainda não começou: espere a câmera abrir."));
        return false;
    }
    time_t tt = time(NULL);
    struct tm lt;
    localtime_r(&tt, &lt);
    char name[64];
    strftime(name, sizeof name, "tomada_%Y%m%d_%H%M%S", &lt);
    snprintf(r->dir, sizeof r->dir, "%s/%s", r->takes_dir, name);
    if (!tl_make_dirs(r->dir)) {
        snprintf(err, err_cap, TR("Não foi possível criar %s"), r->dir);
        return false;
    }
    r->rot = rotation == 90 || rotation == 180 || rotation == 270 ? rotation : 0;
    r->sw = w, r->sh = h, r->fps = fps;
    artake_rot_size(r->rot, w, h, &r->vw, &r->vh);
    r->mux_started = false;
    r->frames = r->dropped = r->depth_maps = r->tracked = r->lights = 0;
    r->flight = NULL;
    r->head = r->tail = r->count = 0;
    if (!enc_open(r, err, err_cap)) return false;
    char p[1200];
    snprintf(p, sizeof p, "%s/quadros.bin", r->dir);
    r->fq = fopen(p, "wb");
    snprintf(p, sizeof p, "%s/profundidade.bin", r->dir);
    r->fdep = depth ? fopen(p, "wb") : NULL;
    size_t sb = (size_t)w * h * 3 / 2;
    bool ok = r->fq != NULL;
    for (int i = 0; i < REC_SLOTS; i++) ok = ok && (r->slot[i].nv12 = malloc(sb)) != NULL;
    r->enc_stop = 0;
    if (!ok || pthread_create(&r->enc_th, NULL, enc_main, r) != 0) {
        snprintf(err, err_cap, "%s", TR("Sem memória para gravar."));
        AMediaCodec_stop(r->codec);
        AMediaCodec_delete(r->codec);
        r->codec = NULL;
        AMediaMuxer_delete(r->mux);
        close(r->fd);
        if (r->fq) fclose(r->fq);
        if (r->fdep) fclose(r->fdep);
        r->fq = r->fdep = NULL;
        for (int i = 0; i < REC_SLOTS; i++) free(r->slot[i].nv12), r->slot[i].nv12 = NULL;
        return false;
    }
    pthread_mutex_lock(&r->mu);
    r->imu_n = 0;
    r->imu_on = true;
    r->t_start = now_s();
    r->rec = true;
    snprintf(r->st.take_dir, sizeof r->st.take_dir, "%s", r->dir);
    r->st.msg[0] = 0;
    pthread_mutex_unlock(&r->mu);
    return true;
}

bool artake_rec_stop(ArTakeRec* r, char* dir, size_t dir_cap) {
    if (!r || !r->rec) return false;
    pthread_mutex_lock(&r->mu);
    r->rec = false; // no more frames into the queue
    r->imu_on = false;
    double secs = now_s() - r->t_start;
    r->enc_stop = 1;
    pthread_cond_signal(&r->cv);
    pthread_mutex_unlock(&r->mu);
    pthread_join(r->enc_th, NULL);
    AMediaCodec_stop(r->codec);
    AMediaCodec_delete(r->codec);
    r->codec = NULL;
    bool ok = r->mux_started && r->frames > 0;
    if (r->mux_started) AMediaMuxer_stop(r->mux);
    AMediaMuxer_delete(r->mux);
    r->mux = NULL;
    close(r->fd);
    r->fd = -1;
    fclose(r->fq);
    if (r->fdep) fclose(r->fdep);
    if (r->flight) fclose(r->flight);
    r->fq = r->fdep = r->flight = NULL;
    for (int i = 0; i < REC_SLOTS; i++) free(r->slot[i].nv12), r->slot[i].nv12 = NULL;
    char p[1200];
    if (!r->depth_maps) { // no map came: no file
        snprintf(p, sizeof p, "%s/profundidade.bin", r->dir);
        remove(p);
    }
    // the IMU
    snprintf(p, sizeof p, "%s/imu.bin", r->dir);
    FILE* f = fopen(p, "wb");
    pthread_mutex_lock(&r->mu);
    int nimu = r->imu_n;
    if (f && nimu) fwrite(r->imu, sizeof(ArTakeImu), (size_t)nimu, f);
    pthread_mutex_unlock(&r->mu);
    if (f) fclose(f);
    // the planes
    snprintf(p, sizeof p, "%s/planos.json", r->dir);
    int planes = vcam_ar_write_planes(r->ar, p);
    // tomada.json
    ArTakeInfo in;
    artake_info_default(&in);
    const char* base = strrchr(r->dir, '/');
    snprintf(in.name, sizeof in.name, "%s", base ? base + 1 : r->dir);
    time_t tt = time(NULL);
    struct tm lt;
    localtime_r(&tt, &lt);
    strftime(in.created, sizeof in.created, "%Y-%m-%d %H:%M:%S", &lt);
    snprintf(in.device, sizeof in.device, "%s", r->device);
    snprintf(in.app, sizeof in.app, "Tlender Mobile %s", TLENDER_VERSION);
    snprintf(in.encoder, sizeof in.encoder, "%s", r->codec_name);
    in.width = r->vw, in.height = r->vh, in.sensor_w = r->sw, in.sensor_h = r->sh, in.rotation = r->rot;
    snprintf(in.orientation, sizeof in.orientation, "%s", r->rot == 90 || r->rot == 270 ? "retrato" : "paisagem");
    in.sensor_orientation = 90;
    in.fps = r->fps > 0 ? r->fps : 30;
    in.bitrate = r->vw * r->vh >= 1920 * 1080 ? 40000000 : 20000000;
    in.frames = (int)r->frames, in.dropped = (int)r->dropped;
    in.duration = r->frames > 0 ? secs : 0;
    in.focus_locked = 1;
    in.depth = r->depth_maps > 0, in.depth_maps = (int)r->depth_maps;
    in.imu_samples = nimu, in.gyro_hz = r->gyro_hz, in.accel_hz = r->accel_hz;
    in.planes = planes > 0 ? planes : 0;
    snprintf(in.warnings[in.warning_count++], sizeof in.warnings[0], "%s",
             "exposição e balanço de branco automáticos (o ARCore não deixa travar)");
    if (r->tracked < r->frames)
        snprintf(in.warnings[in.warning_count++], sizeof in.warnings[0], "%u de %u quadros sem a pose do ARCore",
                 r->frames - r->tracked, r->frames);
    bool wrote = artake_write_info(r->dir, &in);
    if (dir) snprintf(dir, dir_cap, "%s", r->dir);
    pthread_mutex_lock(&r->mu);
    if (!ok) snprintf(r->st.msg, sizeof r->st.msg, "%s", TR("O vídeo da tomada não foi gravado (nenhum quadro chegou ao codificador)."));
    pthread_mutex_unlock(&r->mu);
    LOGI("tomada: %u quadros (%u com pose), %u descartados, %u mapas de profundidade, %d do IMU, %d planos, %u estimativas de luz",
         r->frames, r->tracked, r->dropped, r->depth_maps, nimu, planes, r->lights);
    return ok && wrote;
}

void artake_rec_status(ArTakeRec* r, ArTakeRecStatus* out) {
    memset(out, 0, sizeof *out);
    if (!r) return;
    char msg[200] = "";
    int st = vcam_ar_state(r->ar, msg, sizeof msg);
    int w = 0, h = 0, fps = 0;
    bool depth = false;
    bool ready = vcam_ar_capture_info(r->ar, &w, &h, &fps, &depth);
    pthread_mutex_lock(&r->mu);
    *out = r->st;
    out->recording = r->rec;
    out->seconds = r->rec ? now_s() - r->t_start : 0;
    out->frames = (int)r->frames, out->dropped = (int)r->dropped, out->depth_maps = (int)r->depth_maps;
    out->imu_samples = r->imu_n;
    out->tracked_frames = (int)r->tracked;
    pthread_mutex_unlock(&r->mu);
    out->ar_state = st;
    snprintf(out->ar_msg, sizeof out->ar_msg, "%s", msg);
    out->ready = ready, out->img_w = w, out->img_h = h, out->img_fps = fps, out->depth = depth;
}

void artake_rec_close(ArTakeRec* r) {
    if (!r) return;
    if (r->rec) artake_rec_stop(r, NULL, 0);
    vcam_ar_close(r->ar);
    r->imu_quit = 1;
    if (r->imu_started) pthread_join(r->imu_th, NULL);
    free(r->imu);
    pthread_mutex_destroy(&r->mu);
    pthread_cond_destroy(&r->cv);
    free(r);
}

#else // the PC: no ARCore

struct ArTakeRec {
    int unused;
};
ArTakeRec* artake_rec_open(const char* takes_dir, const char* device_name, char* err, size_t err_cap) {
    (void)takes_dir;
    (void)device_name;
    if (err && err_cap) snprintf(err, err_cap, "%s", TR("A gravação com o ARCore é só no celular."));
    return NULL;
}
void artake_rec_close(ArTakeRec* r) { free(r); }
bool artake_rec_start(ArTakeRec* r, int rotation, char* err, size_t err_cap) {
    (void)r;
    (void)rotation;
    if (err && err_cap) snprintf(err, err_cap, "%s", TR("A gravação com o ARCore é só no celular."));
    return false;
}
bool artake_rec_stop(ArTakeRec* r, char* dir, size_t dir_cap) {
    (void)r;
    if (dir && dir_cap) dir[0] = 0;
    return false;
}
void artake_rec_status(ArTakeRec* r, ArTakeRecStatus* out) {
    (void)r;
    memset(out, 0, sizeof *out);
}

#endif

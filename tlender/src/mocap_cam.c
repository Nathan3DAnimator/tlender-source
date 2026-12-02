// Mocap by video, MC1: the cameras' common part (mocap_cam.h): the preview frame, the recorder (a queue and a writer
// thread: the file and the frame times one to one) and the synthetic camera of the tests.
#include "mocap_os.h"

#include "mocap_cam.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "imageout.h"
#include "platform.h"
#include "platform_files.h"
#include "videoout.h"

#define REC_QUEUE 48                   // frames waiting for the encoder
#define REC_QUEUE_BYTES (512u << 20)   // and at most this much memory (a 1080p frame is 8 MB: 48 of them)

typedef struct RecFrame {
    uint8_t* rgba;
    double time;
} RecFrame;

struct MocapCam {
    const MocapCamOps* ops;
    void* impl;
    char name[128];
    int w, h, rotation;
    double fps;
    MocapLock lock;
    // the preview: the latest frame
    uint8_t* last;
    int last_w, last_h, last_serial;
    double last_time;
    int seen;
    double rate_t0;
    int rate_n0;
    double rate;
    double last_queued; // the last recorded frame's time (0: none yet in this recording)
    // the common recorder
    volatile int recording;  // frames are queued
    bool own_record;         // the backend records (ops->record_start)
    char rec_path[1024];
    VideoWriter* writer;
    TlThread* writer_thread;
    volatile int writer_quit;
    RecFrame queue[REC_QUEUE];
    int q_head, q_count;
    int rec_w, rec_h;
    double* times;
    int time_count, time_cap;
    int dropped;
    volatile int writer_ready; // 0 opening, 1 open, -1 failed
    char rec_err[256];
};

static void synth_close(MocapCam* c); // the synthetic camera's (below)

MocapCam* mocap_cam_new(const MocapCamOps* ops, void* impl, const char* name, int w, int h, double fps, int rotation) {
    MocapCam* c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->ops = ops;
    c->impl = impl;
    snprintf(c->name, sizeof c->name, "%s", name ? name : "");
    c->w = w;
    c->h = h;
    c->fps = fps;
    c->rotation = rotation;
    MOCAP_LOCK_INIT(&c->lock);
    return c;
}

void* mocap_cam_impl(MocapCam* c) { return c ? c->impl : NULL; }

void mocap_cam_set_mode(MocapCam* c, int w, int h, double fps) {
    MOCAP_LOCK(&c->lock);
    c->w = w;
    c->h = h;
    c->fps = fps;
    MOCAP_UNLOCK(&c->lock);
}

void mocap_cam_mode(const MocapCam* c, int* width, int* height, double* fps) {
    if (width) *width = c->w;
    if (height) *height = c->h;
    if (fps) *fps = c->fps;
}
const char* mocap_cam_name(const MocapCam* c) { return c->name; }
int mocap_cam_rotation(const MocapCam* c) { return c->rotation; }
int mocap_cam_frames_seen(const MocapCam* c) { return c->seen; }
double mocap_cam_rate(const MocapCam* c) { return c->rate; }
bool mocap_cam_recording(const MocapCam* c) { return c->recording != 0; }
int mocap_cam_frames_dropped(const MocapCam* c) { return c->dropped; }

int mocap_cam_frames_recorded(const MocapCam* c) {
    MocapCam* m = (MocapCam*)c;
    MOCAP_LOCK(&m->lock);
    int n = m->time_count + m->q_count;
    MOCAP_UNLOCK(&m->lock);
    return n;
}

static void keep_preview(MocapCam* c, const uint8_t* rgba, int w, int h, int stride, double time) {
    size_t need = (size_t)w * h * 4;
    if (c->last_w != w || c->last_h != h || !c->last) {
        uint8_t* g = realloc(c->last, need);
        if (!g) return;
        c->last = g;
        c->last_w = w;
        c->last_h = h;
    }
    for (int y = 0; y < h; y++) memcpy(c->last + (size_t)y * w * 4, rgba + (size_t)y * stride, (size_t)w * 4);
    c->last_serial++;
    c->last_time = time;
    c->seen++;
    if (c->rate_t0 == 0.0 || time - c->rate_t0 > 1.0) {
        if (c->rate_t0 != 0.0 && time > c->rate_t0) c->rate = (c->seen - c->rate_n0) / (time - c->rate_t0);
        c->rate_t0 = time;
        c->rate_n0 = c->seen;
    }
}

void mocap_cam_deliver_preview(MocapCam* c, const uint8_t* rgba, int w, int h, int stride, double time) {
    MOCAP_LOCK(&c->lock);
    keep_preview(c, rgba, w, h, stride, time);
    MOCAP_UNLOCK(&c->lock);
}

void mocap_cam_deliver(MocapCam* c, const uint8_t* rgba, int w, int h, int stride, double time) {
    MOCAP_LOCK(&c->lock);
    keep_preview(c, rgba, w, h, stride, time);
    if (c->recording && !c->own_record) {
        if (w != c->rec_w || h != c->rec_h || c->q_count >= REC_QUEUE ||
            (size_t)(c->q_count + 1) * (size_t)w * (size_t)h * 4u > REC_QUEUE_BYTES) {
            c->dropped++;
        } else {
            uint8_t* copy = malloc((size_t)w * h * 4);
            if (copy) {
                for (int y = 0; y < h; y++) memcpy(copy + (size_t)y * w * 4, rgba + (size_t)y * stride, (size_t)w * 4);
                RecFrame* f = &c->queue[(c->q_head + c->q_count) % REC_QUEUE];
                f->rgba = copy;
                // a stamp that goes back (a late frame of a driver, a jittery clock under load) is kept just after
                // the one before: the times of a source never go back
                if (c->last_queued > 0.0 && time <= c->last_queued) time = c->last_queued + 1e-6;
                f->time = c->last_queued = time;
                c->q_count++;
            } else {
                c->dropped++;
            }
        }
    }
    MOCAP_UNLOCK(&c->lock);
}

bool mocap_cam_preview(MocapCam* c, int max_w, uint8_t** rgba, int* w, int* h, int* serial, double* time) {
    MOCAP_LOCK(&c->lock);
    if (!c->last || c->last_serial == *serial) {
        MOCAP_UNLOCK(&c->lock);
        return false;
    }
    int sw = c->last_w, sh = c->last_h, dw = sw, dh = sh;
    if (max_w > 0 && sw > max_w) {
        dw = max_w;
        dh = (int)((double)sh * max_w / sw + 0.5);
        if (dh < 1) dh = 1;
    }
    uint8_t* out = realloc(*rgba, (size_t)dw * dh * 4);
    if (!out) {
        MOCAP_UNLOCK(&c->lock);
        return false;
    }
    if (dw == sw) {
        memcpy(out, c->last, (size_t)sw * sh * 4);
    } else { // box-ish: the nearest source texel of each one (a preview)
        for (int y = 0; y < dh; y++) {
            const uint8_t* row = c->last + (size_t)((long long)y * sh / dh) * sw * 4;
            uint32_t* d = (uint32_t*)(out + (size_t)y * dw * 4);
            for (int x = 0; x < dw; x++) memcpy(&d[x], row + (size_t)((long long)x * sw / dw) * 4, 4);
        }
    }
    *rgba = out;
    *w = dw;
    *h = dh;
    *serial = c->last_serial;
    if (time) *time = c->last_time;
    MOCAP_UNLOCK(&c->lock);
    return true;
}

// --- The common recorder -------------------------------------------------------------------------------------------

static bool has_ext(const char* p, const char* ext) {
    size_t n = strlen(p), e = strlen(ext);
    if (n < e) return false;
    for (size_t i = 0; i < e; i++) {
        char a = p[n - e + i], b = ext[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

static bool mp4_available(void) {
    const char* why = NULL;
    return video_backend(VID_MPEG4, VCODEC_H264, &why) == VBACK_MF;
}

// The writer: opens the file at the camera's size first (record_start waits for it: the first open can take a
// while), then writes what the queue has, timing each frame written
static int writer_main(void* arg) {
    MocapCam* c = arg;
    OutputSettings o;
    output_settings_default(&o);
    bool mp4 = has_ext(c->rec_path, ".mp4");
    o.file_format = IMF_FFMPEG;
    o.video_container = mp4 ? VID_MPEG4 : VID_AVI;
    o.video_codec = mp4 ? VCODEC_H264 : VCODEC_MJPEG;
    o.video_quality = mp4 ? VQ_PERC_LOSSLESS : VQ_NONE; // ~0.4 bit per pixel (25 Mbit/s at 1080p30); JPEG 90
    o.video_gop = 30;
    double fps = c->fps > 0.0 ? c->fps : 30.0;
    c->writer = video_open(c->rec_path, &o, c->rec_w, c->rec_h, fps, c->rec_err, sizeof c->rec_err);
    if (!c->writer && !c->rec_err[0]) snprintf(c->rec_err, sizeof c->rec_err, "%s", TR("Não foi possível gravar o vídeo."));
    c->writer_ready = c->writer ? 1 : -1;
    if (!c->writer) return 0;
    for (;;) {
        RecFrame f = { 0 };
        bool have = false, quit;
        MOCAP_LOCK(&c->lock);
        if (c->q_count) {
            f = c->queue[c->q_head];
            c->q_head = (c->q_head + 1) % REC_QUEUE;
            c->q_count--;
            have = true;
        }
        quit = c->writer_quit != 0;
        MOCAP_UNLOCK(&c->lock);
        if (!have) {
            if (quit) break;
            tl_sleep_seconds(0.002);
            continue;
        }
        bool ok = video_write_frame(c->writer, f.rgba, c->rec_err, sizeof c->rec_err);
        free(f.rgba);
        if (ok) {
            MOCAP_LOCK(&c->lock);
            if (c->time_count == c->time_cap) {
                int cap = c->time_cap ? c->time_cap * 2 : 1024;
                double* g = realloc(c->times, (size_t)cap * sizeof *g);
                if (g) {
                    c->times = g;
                    c->time_cap = cap;
                }
            }
            if (c->time_count < c->time_cap) c->times[c->time_count++] = f.time;
            MOCAP_UNLOCK(&c->lock);
        }
    }
    return 0;
}

bool mocap_cam_record_start(MocapCam* c, const char* path, char* err, size_t err_cap) {
    if (c->recording) return true;
    char full[1024];
    snprintf(full, sizeof full, "%s", path);
    if (!has_ext(full, ".mp4") && !has_ext(full, ".avi") && !has_ext(full, ".mov"))
        snprintf(full, sizeof full, "%s%s", path,
                 c->ops && c->ops->record_start ? ".mp4" : (c->ops && c->ops->close == synth_close) || !mp4_available() ? ".avi" : ".mp4");
    char dir[1024];
    mocap_path_dir(full, dir, sizeof dir);
    if (dir[0]) tl_make_dirs(dir);
    if (c->ops && c->ops->record_start) {
        if (!c->ops->record_start(c, full, err, err_cap)) return false;
        c->own_record = true;
        snprintf(c->rec_path, sizeof c->rec_path, "%s", full);
        c->recording = 1;
        return true;
    }
    if (has_ext(full, ".mp4") && !mp4_available()) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Este sistema não grava MP4: use .avi."));
        return false;
    }
    if (c->w <= 0 || c->h <= 0) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("A câmera não disse o tamanho das imagens."));
        return false;
    }
    MOCAP_LOCK(&c->lock);
    snprintf(c->rec_path, sizeof c->rec_path, "%s", full);
    c->own_record = false;
    c->rec_w = c->w; // the file takes the camera's mode; a frame of another size is dropped
    c->rec_h = c->h;
    c->time_count = 0;
    c->dropped = 0;
    c->last_queued = 0.0;
    c->rec_err[0] = 0;
    c->writer_quit = 0;
    c->writer_ready = 0;
    c->recording = 0;
    MOCAP_UNLOCK(&c->lock);
    c->writer_thread = tl_thread_start(writer_main, c);
    if (!c->writer_thread) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Não foi possível iniciar a gravação."));
        return false;
    }
    while (c->writer_ready == 0) tl_sleep_seconds(0.002);
    if (c->writer_ready < 0) {
        tl_thread_join(c->writer_thread);
        c->writer_thread = NULL;
        if (err && err_cap) snprintf(err, err_cap, "%s", c->rec_err);
        return false;
    }
    c->recording = 1; // the frames are queued from now on
    return true;
}

bool mocap_cam_record_stop(MocapCam* c, MocapSource* out, double* first_time, char* err, size_t err_cap) {
    if (!c->recording) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Nada gravado."));
        return false;
    }
    double* times = NULL;
    int n = 0;
    char path[1024];
    snprintf(path, sizeof path, "%s", c->rec_path);
    bool ok = true;
    if (c->own_record) {
        c->recording = 0;
        ok = c->ops->record_stop(c, &times, &n, path, sizeof path, err, err_cap);
        c->own_record = false;
    } else {
        MOCAP_LOCK(&c->lock);
        c->recording = 0; // nothing more is queued; the writer empties the queue and ends
        c->writer_quit = 1;
        MOCAP_UNLOCK(&c->lock);
        tl_thread_join(c->writer_thread);
        c->writer_thread = NULL;
        char werr[256] = "";
        if (c->writer && !video_close(c->writer, werr, sizeof werr)) {
            ok = false;
            if (err && err_cap) snprintf(err, err_cap, "%s", werr);
        }
        c->writer = NULL;
        if (ok && c->rec_err[0]) {
            ok = false;
            if (err && err_cap) snprintf(err, err_cap, "%s", c->rec_err);
        }
        times = c->times;
        n = c->time_count;
        c->times = NULL;
        c->time_count = c->time_cap = 0;
        if (ok && n == 0) {
            ok = false;
            if (err && err_cap) snprintf(err, err_cap, "%s", TR("Nenhum quadro chegou da câmera."));
        }
    }
    if (ok) {
        double t0 = n ? times[0] : 0.0;
        for (int i = 0; i < n; i++) times[i] -= t0;
        MocapSource s;
        mocap_source_init(&s);
        snprintf(s.path, sizeof s.path, "%s", path);
        snprintf(s.name, sizeof s.name, "%s", c->name);
        s.width = c->rec_w ? c->rec_w : c->w;
        s.height = c->rec_h ? c->rec_h : c->h;
        s.fps_nominal = c->fps;
        s.rotation = c->rotation;
        ok = mocap_source_set_times(&s, times, n);
        if (ok) {
            mocap_source_free(out);
            *out = s;
            if (first_time) *first_time = t0;
        } else if (err && err_cap) {
            snprintf(err, err_cap, "%s", TR("Os tempos dos quadros voltaram atrás."));
        }
    }
    free(times);
    return ok;
}

void mocap_cam_close(MocapCam* c) {
    if (!c) return;
    if (c->recording) {
        MocapSource s;
        mocap_source_init(&s);
        mocap_cam_record_stop(c, &s, NULL, NULL, 0);
        mocap_source_free(&s);
    }
    if (c->ops && c->ops->close) c->ops->close(c);
    for (int i = 0; i < c->q_count; i++) free(c->queue[(c->q_head + i) % REC_QUEUE].rgba);
    free(c->times);
    free(c->last);
    MOCAP_LOCK_FREE(&c->lock);
    free(c);
}

// --- The synthetic camera ------------------------------------------------------------------------------------------

typedef struct Synth {
    MocapCam* cam;
    TlThread* thread;
    volatile int quit;
    int w, h;
    double fps;
    bool jitter, drop;
} Synth;

// The frame: a gradient, a bright square that moves, and the frame's number as 16 black or white blocks along the
// top (bit 0 on the left), big enough to survive JPEG: the tests read it back from the file.
static void synth_draw(uint8_t* p, int w, int h, int number) {
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t* d = p + ((size_t)y * w + x) * 4;
            d[0] = (uint8_t)(40 + 100 * x / (w > 1 ? w - 1 : 1));
            d[1] = (uint8_t)(40 + 100 * y / (h > 1 ? h - 1 : 1));
            d[2] = 90;
            d[3] = 255;
        }
    int bh = h / 8 > 2 ? h / 8 : 2, bw = w / 16 > 1 ? w / 16 : 1;
    for (int b = 0; b < 16; b++) {
        uint8_t v = (number >> b & 1) ? 255 : 0;
        for (int y = 0; y < bh && y < h; y++)
            for (int x = b * bw; x < (b + 1) * bw && x < w; x++) {
                uint8_t* d = p + ((size_t)y * w + x) * 4;
                d[0] = d[1] = d[2] = v;
            }
    }
    int sq = h / 6 > 4 ? h / 6 : 4, span = w - sq > 1 ? w - sq : 1;
    int sx = (number * 3) % span, sy = h / 2 - sq / 2;
    for (int y = sy; y < sy + sq && y < h; y++)
        for (int x = sx; x < sx + sq && x < w; x++) {
            uint8_t* d = p + ((size_t)y * w + x) * 4;
            d[0] = d[1] = d[2] = 235;
        }
}

int mocap_synth_read_number(const uint8_t* rgba, int w, int h); // the tests (declared there too)
int mocap_synth_read_number(const uint8_t* rgba, int w, int h) {
    int bh = h / 8 > 2 ? h / 8 : 2, bw = w / 16 > 1 ? w / 16 : 1, n = 0;
    for (int b = 0; b < 16; b++) {
        int x = b * bw + bw / 2, y = bh / 2;
        const uint8_t* d = rgba + ((size_t)y * w + x) * 4;
        if (d[0] + d[1] + d[2] > 3 * 128) n |= 1 << b;
    }
    return n;
}

static int synth_main(void* arg) {
    Synth* s = arg;
    uint8_t* p = malloc((size_t)s->w * s->h * 4);
    if (!p) return 0;
    double start = tl_time_seconds();
    uint32_t rng = 12345;
    for (int i = 0; !s->quit; i++) {
        double due = start + i / s->fps;
        double now = tl_time_seconds();
        if (due > now) tl_sleep_seconds(due - now);
        if (s->quit) break;
        rng = rng * 1664525u + 1013904223u;
        if (s->drop && i > 2 && (rng >> 24) % 9 == 0) continue; // a frame the "phone" dropped
        // stamped when it was "exposed", like a sensor (a late delivery under load does not move the stamp)
        double t = due;
        if (s->jitter) t += ((double)((rng >> 8) % 1000) / 1000.0 - 0.5) * 0.004;
        synth_draw(p, s->w, s->h, i);
        mocap_cam_deliver(s->cam, p, s->w, s->h, s->w * 4, t);
    }
    free(p);
    return 0;
}

static void synth_close(MocapCam* c) {
    Synth* s = mocap_cam_impl(c);
    if (!s) return;
    s->quit = 1;
    tl_thread_join(s->thread);
    free(s);
}

static const MocapCamOps SYNTH_OPS = { synth_close, NULL, NULL };

static bool synth_parse(const char* id, int* w, int* h, double* fps, bool* jitter, bool* drop) {
    if (strncmp(id, "synth:", 6) != 0) return false;
    *w = 160;
    *h = 120;
    *fps = 30.0;
    sscanf(id + 6, "%dx%d@%lf", w, h, fps);
    *jitter = strstr(id, ":jitter") != NULL;
    *drop = strstr(id, ":drop") != NULL;
    if (*w < 16) *w = 16;
    if (*h < 16) *h = 16;
    if (*w > 4096) *w = 4096;
    if (*h > 4096) *h = 4096;
    if (!(*fps > 0.0) || *fps > 240.0) *fps = 30.0;
    return true;
}

// --- Listing and opening -------------------------------------------------------------------------------------------

int mocap_cam_list(MocapCamDevice* out, int cap, bool synthetic) {
    int n = mocap_cam_list_platform(out, cap);
    if (n < 0) n = 0;
    if (synthetic && n < cap) {
        MocapCamDevice* d = &out[n++];
        memset(d, 0, sizeof *d);
        snprintf(d->id, sizeof d->id, "synth:160x120@30");
        snprintf(d->name, sizeof d->name, "%s", TR("Câmera sintética (testes)"));
        static const int SIZES[3][2] = { { 1280, 720 }, { 640, 480 }, { 160, 120 } };
        for (int i = 0; i < 3; i++) {
            d->modes[d->mode_count].width = SIZES[i][0];
            d->modes[d->mode_count].height = SIZES[i][1];
            d->modes[d->mode_count].fps = 30.0;
            snprintf(d->modes[d->mode_count].format, sizeof d->modes[0].format, "RGBA");
            d->mode_count++;
        }
    }
    return n;
}

int mocap_cam_pick_mode(const MocapCamDevice* d, int width, int height, double fps) {
    int best = -1;
    double best_cost = 0.0;
    for (int i = 0; i < d->mode_count; i++) {
        const MocapCamMode* m = &d->modes[i];
        double cost = 0.0;
        if (width > 0 && height > 0) cost += fabs((double)m->width * m->height - (double)width * height) / ((double)width * height) * 10.0;
        else cost -= (double)m->width * m->height / 1e6; // the biggest
        if (fps > 0.0) cost += fabs(m->fps - fps) / fps * 3.0;
        else cost += (m->fps < 23.9 ? 100.0 : 0.0) - m->fps / 1000.0; // "its best": smooth motion before size
                                                                        // (a webcam's 2304x1536 comes at 2 fps)
        if (strcmp(m->format, "MJPG") == 0 || strcmp(m->format, "H264") == 0) cost += 0.01; // raw first at a tie
        if (best < 0 || cost < best_cost) {
            best = i;
            best_cost = cost;
        }
    }
    return best;
}

MocapCam* mocap_cam_open(const char* id, int width, int height, double fps, char* err, size_t err_cap) {
    int w, h;
    double f;
    bool jitter, drop;
    if (synth_parse(id, &w, &h, &f, &jitter, &drop)) {
        if (width > 0 && height > 0 && !strchr(id + 6, 'x')) {
            w = width;
            h = height;
        }
        if (fps > 0.0 && !strchr(id + 6, '@')) f = fps;
        Synth* s = calloc(1, sizeof *s);
        if (!s) return NULL;
        s->w = w;
        s->h = h;
        s->fps = f;
        s->jitter = jitter;
        s->drop = drop;
        s->cam = mocap_cam_new(&SYNTH_OPS, s, TR("Câmera sintética"), w, h, f, 0);
        if (!s->cam) {
            free(s);
            return NULL;
        }
        s->thread = tl_thread_start(synth_main, s);
        if (!s->thread) {
            MocapCam* c = s->cam;
            s->cam->impl = NULL;
            free(s);
            mocap_cam_close(c);
            if (err && err_cap) snprintf(err, err_cap, "%s", TR("Não foi possível iniciar a câmera."));
            return NULL;
        }
        return s->cam;
    }
    return mocap_cam_open_platform(id, width, height, fps, err, err_cap);
}

#if !defined(_WIN32) && !defined(__ANDROID__)
int mocap_cam_list_platform(MocapCamDevice* out, int cap) {
    (void)out;
    (void)cap;
    return 0;
}
MocapCam* mocap_cam_open_platform(const char* id, int width, int height, double fps, char* err, size_t err_cap) {
    (void)id;
    (void)width;
    (void)height;
    (void)fps;
    if (err && err_cap) snprintf(err, err_cap, "%s", TR("Câmeras indisponíveis nesta plataforma."));
    return NULL;
}
bool mocap_cam_available(void) { return false; }
#endif

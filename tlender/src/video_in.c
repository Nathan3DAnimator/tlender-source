// Video input (video_in.h): Media Foundation's Source Reader, our AVI reader and image sequences, decoded on a thread
// per source into a frame cache with a memory budget.
#include "packfile.h"
#include "video_in.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

#ifdef _WIN32
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mfreadwrite.h>
#elif defined(__ANDROID__)
// Tlender Mobile: the movies through Android's MediaExtractor + MediaCodec (the NDK's libmediandk)
#include <fcntl.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <unistd.h>
#endif
#ifndef _WIN32
#include <pthread.h>
#include <time.h>
#endif

#define VI_WANT_MAX 64
#define VI_SEEK_AHEAD 48 // decode forward instead of seeking when the frame asked for is this close after the next one

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", TR(msg));
}

// --- Paths --------------------------------------------------------------------------------------------------------

static const char* file_name_of(const char* path) {
    const char* name = path;
    for (const char* c = path; *c; c++)
        if (*c == '/' || *c == '\\') name = c + 1;
    return name;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

bool video_path_is_movie(const char* path) {
    static const char* const EXT[] = { ".mp4", ".mov", ".avi", ".mkv", ".webm", ".m4v", ".wmv", ".mpg", ".mpeg",
                                       ".mts", ".m2ts", ".ogv", ".flv", ".3gp" };
    if (!path) return false;
    const char* dot = strrchr(file_name_of(path), '.');
    if (!dot) return false;
    for (size_t i = 0; i < sizeof EXT / sizeof *EXT; i++) {
        size_t n = strlen(EXT[i]);
        if (strlen(dot) != n) continue;
        size_t k = 0;
        while (k < n && lower((unsigned char)dot[k]) == EXT[i][k]) k++;
        if (k == n) return true;
    }
    return false;
}

bool video_sequence_split(const char* path, char* head, size_t head_cap, char* tail, size_t tail_cap, int* number,
                          int* digits) {
    if (!path || !path[0]) return false;
    const char* name = file_name_of(path);
    const char* dot = strrchr(name, '.');
    const char* end = dot ? dot : name + strlen(name);
    // the last run of digits (or of '#') of the name without its extension
    const char* e = end;
    while (e > name && !(e[-1] >= '0' && e[-1] <= '9') && e[-1] != '#') e--;
    if (e == name) return false;
    const char* b = e;
    bool hashes = e[-1] == '#';
    while (b > name && (hashes ? b[-1] == '#' : (b[-1] >= '0' && b[-1] <= '9'))) b--;
    int nd = (int)(e - b);
    if (nd > 9) b = e - (nd = 9); // ints
    if (head) snprintf(head, head_cap, "%.*s", (int)(b - path), path);
    if (tail) snprintf(tail, tail_cap, "%s", e);
    if (number) *number = hashes ? 0 : atoi(b);
    if (digits) *digits = nd;
    return true;
}

void video_sequence_file(const char* path, int n, char* out, size_t cap) {
    char head[TL_IMAGE_PATH_LEN], tail[TL_IMAGE_PATH_LEN];
    int num, digits;
    if (!video_sequence_split(path, head, sizeof head, tail, sizeof tail, &num, &digits)) {
        snprintf(out, cap, "%s", path ? path : "");
        return;
    }
    snprintf(out, cap, "%s%0*d%s", head, digits, n, tail);
}

typedef struct ScanCtx {
    char stem[TL_IMAGE_PATH_LEN]; // the file name's head (no folder) and tail, lowered
    char tail[TL_IMAGE_PATH_LEN];
    int first, last, count, digits;
    uint8_t* bits; // one bit per number found (from bits_from)
    int bits_from, bits_cap;
} ScanCtx;

static bool name_eq(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (lower((unsigned char)a[i]) != lower((unsigned char)b[i])) return false;
    return true;
}

static void scan_one(void* user, const char* name) {
    ScanCtx* c = user;
    size_t hs = strlen(c->stem), ts = strlen(c->tail), n = strlen(name);
    if (n <= hs + ts || !name_eq(name, c->stem, hs) || !name_eq(name + n - ts, c->tail, ts)) return;
    const char* d = name + hs;
    size_t nd = n - hs - ts;
    if (nd > 9) return;
    for (size_t i = 0; i < nd; i++)
        if (d[i] < '0' || d[i] > '9') return;
    int v = atoi(d);
    if (c->count == 0 || v < c->first) c->first = v;
    if (c->count == 0 || v > c->last) c->last = v;
    if (c->count == 0 || (int)nd < c->digits) c->digits = (int)nd;
    c->count++;
    if (c->bits && v >= c->bits_from && v - c->bits_from < c->bits_cap) c->bits[(v - c->bits_from) >> 3] |= (uint8_t)(1 << ((v - c->bits_from) & 7));
}

static bool scan_dir(const char* path, ScanCtx* c) {
    char head[TL_IMAGE_PATH_LEN], tail[TL_IMAGE_PATH_LEN], dir[TL_IMAGE_PATH_LEN];
    int num, digits;
    if (!video_sequence_split(path, head, sizeof head, tail, sizeof tail, &num, &digits)) return false;
    const char* stem = file_name_of(head);
    snprintf(dir, sizeof dir, "%.*s", (int)(stem - head), head);
    if (!dir[0]) snprintf(dir, sizeof dir, ".");
    snprintf(c->stem, sizeof c->stem, "%s", stem);
    snprintf(c->tail, sizeof c->tail, "%s", tail);
    c->count = 0;
    return tl_list_dir(dir, scan_one, c) && c->count > 0;
}

bool video_sequence_scan(const char* path, int* first, int* last, int* count, int* digits) {
    ScanCtx c;
    memset(&c, 0, sizeof c);
    if (!scan_dir(path, &c)) return false;
    if (first) *first = c.first;
    if (last) *last = c.last;
    if (count) *count = c.count;
    if (digits) *digits = c.digits;
    return true;
}

// --- Sources and the frame cache ----------------------------------------------------------------------------------

typedef struct VFrame {
    int number;
    bool failed;   // could not be read: the waits end, video_in_show keeps what it shows
    TlImage img;
    size_t bytes;
    uint64_t stamp; // last use
} VFrame;

typedef struct Decoder Decoder;

typedef struct VSrc {
    char path[TL_IMAGE_PATH_LEN];
    int kind;
    VideoInfo info;
    bool opened;         // info is set (the thread opened the file)
    VFrame* frames;
    int nframes, frames_cap;
    int want[VI_WANT_MAX]; // what to decode, the first first (resolved numbers)
    int nwant;
    // the frames blocking calls wait for now (video_in_show with wait, video_in_read_rgba): a prefetch keeps them first
    // in the wish list and the cache keeps them (smoke test of 26/11/2026: the interface's prefetch every frame replaced
    // the list, the frame a thread waited for left it and the thread waited for good: the roto's fine pass stuck)
    int waiting[VI_WANT_MAX], waiters[VI_WANT_MAX];
    int nwaiting;
    bool quit;
    int users;           // calls inside it now (show_frame, prefetch): it is not freed under them (relatório #157)
    TlThread* thread;
    uint8_t* exists;     // sequences: a bit per number from info.first to info.last
    Decoder* dec;        // the thread's
} VSrc;

static VSrc** g_src;
static int g_src_count, g_src_cap;
static size_t g_budget = (size_t)1024 * 1024 * 1024;
static size_t g_bytes;
static uint64_t g_stamp;
static double g_decode_seconds; // time the threads spent decoding, and how many frames
static int g_decoded;
#ifdef _WIN32
static SRWLOCK g_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE g_cv = CONDITION_VARIABLE_INIT;
#define LOCK() AcquireSRWLockExclusive(&g_lock)
#define UNLOCK() ReleaseSRWLockExclusive(&g_lock)
#define WAIT() SleepConditionVariableSRW(&g_cv, &g_lock, 50, 0)
#define WAIT_MS(ms) SleepConditionVariableSRW(&g_cv, &g_lock, (DWORD)(ms), 0)
#define WAKE() WakeAllConditionVariable(&g_cv)
#else // the same lock and wake-up with pthreads (Android: the sources' threads share the cache too)
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static void vi_wait_ms(long ms) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    t.tv_nsec += ms * 1000000L;
    t.tv_sec += t.tv_nsec / 1000000000L;
    t.tv_nsec %= 1000000000L;
    pthread_cond_timedwait(&g_cv, &g_lock, &t);
}
#define LOCK() pthread_mutex_lock(&g_lock)
#define UNLOCK() pthread_mutex_unlock(&g_lock)
#define WAIT() vi_wait_ms(50)
#define WAIT_MS(ms) vi_wait_ms((long)(ms))
#define WAKE() pthread_cond_broadcast(&g_cv)
#endif

void video_in_set_budget(size_t bytes) { g_budget = bytes < ((size_t)16 << 20) ? ((size_t)16 << 20) : bytes; }
size_t video_in_budget(void) { return g_budget; }
size_t video_in_memory(void) { return g_bytes; }

int video_in_cached_frames(void) {
    int n = 0;
    LOCK();
    for (int i = 0; i < g_src_count; i++)
        for (int k = 0; k < g_src[i]->nframes; k++) n += !g_src[i]->frames[k].failed;
    UNLOCK();
    return n;
}

static size_t image_bytes(const TlImage* im) {
    size_t n = (size_t)im->width * im->height;
    return n * 4 * (1 + (im->raw != NULL) + (im->rgbe != NULL)) + (im->hdr ? n * 16 : 0) + 256;
}

static VFrame* find_frame(VSrc* s, int number) {
    for (int i = 0; i < s->nframes; i++)
        if (s->frames[i].number == number) return &s->frames[i];
    return NULL;
}

static bool wanted(const VSrc* s, int number) {
    for (int i = 0; i < s->nwant; i++)
        if (s->want[i] == number) return true;
    for (int i = 0; i < s->nwaiting; i++) // a frame waited for stays until its caller took it
        if (s->waiting[i] == number) return true;
    return false;
}

// A blocking call waits for frame n (locked). False when too many wait at once (the call then asks again each wake).
static bool waiter_add(VSrc* s, int n) {
    for (int i = 0; i < s->nwaiting; i++)
        if (s->waiting[i] == n) {
            s->waiters[i]++;
            return true;
        }
    if (s->nwaiting == VI_WANT_MAX) return false;
    s->waiting[s->nwaiting] = n, s->waiters[s->nwaiting] = 1, s->nwaiting++;
    return true;
}

static void waiter_remove(VSrc* s, int n) {
    for (int i = 0; i < s->nwaiting; i++)
        if (s->waiting[i] == n) {
            if (--s->waiters[i] == 0) {
                s->waiting[i] = s->waiting[s->nwaiting - 1], s->waiters[i] = s->waiters[s->nwaiting - 1];
                s->nwaiting--;
            }
            return;
        }
}

// The least recently used frames go until the cache fits (not the ones a source wants, nor `keep`).
static void evict(const VFrame* keep_frame) {
    while (g_bytes > g_budget) {
        VSrc* bs = NULL;
        int bi = -1;
        uint64_t best = UINT64_MAX;
        for (int i = 0; i < g_src_count; i++) {
            VSrc* s = g_src[i];
            for (int k = 0; k < s->nframes; k++) {
                VFrame* f = &s->frames[k];
                if (f == keep_frame || f->failed || wanted(s, f->number) || f->stamp >= best) continue;
                best = f->stamp;
                bs = s;
                bi = k;
            }
        }
        if (!bs) return; // everything left is wanted
        VFrame* f = &bs->frames[bi];
        g_bytes -= f->bytes;
        image_data_free(&f->img);
        bs->frames[bi] = bs->frames[--bs->nframes];
    }
}

// Takes the decoded image (its buffers move into the cache). Locked.
static void insert_frame(VSrc* s, int number, TlImage* img, bool failed) {
    VFrame* f = find_frame(s, number);
    if (f) { // decoded twice (a reload, a race): the new one
        g_bytes -= f->bytes;
        image_data_free(&f->img);
    } else {
        if (s->nframes == s->frames_cap) {
            int nc = s->frames_cap ? s->frames_cap * 2 : 32;
            VFrame* q = realloc(s->frames, sizeof *q * (size_t)nc);
            if (!q) {
                image_data_free(img);
                return;
            }
            s->frames = q;
            s->frames_cap = nc;
        }
        f = &s->frames[s->nframes++];
    }
    memset(f, 0, sizeof *f);
    f->number = number;
    f->failed = failed || !img->texels;
    f->img = *img;
    memset(img, 0, sizeof *img);
    f->bytes = f->failed ? 0 : image_bytes(&f->img);
    f->stamp = ++g_stamp;
    g_bytes += f->bytes;
    // a frame decoded leaves the wish list
    for (int i = 0; i < s->nwant; i++)
        if (s->want[i] == number) {
            memmove(&s->want[i], &s->want[i + 1], sizeof *s->want * (size_t)(s->nwant - i - 1));
            s->nwant--;
            break;
        }
    evict(f);
}

// --- Decoders (the source's thread) ---------------------------------------------------------------------------------

typedef struct AviIndex {
    int64_t* off;     // absolute file offsets of the frames' data
    uint32_t* len;
    int count;
} AviIndex;

struct Decoder {
    int type; // 0 none, 1 AVI (ours), 2 Media Foundation, 3 sequence
    // AVI
    FILE* f;
    AviIndex idx;
    char fourcc[5];
    int bpp;
    // Media Foundation
#ifdef _WIN32
    IMFSourceReader* reader;
    bool com, mf;
#elif defined(__ANDROID__)
    AMediaExtractor* ex;
    AMediaCodec* codec;
    int fd;
    bool input_done, output_done;
    int color_format;     // the decoder's output: 19 / 20 planar (I420), anything else semi-planar (NV12)
    int stride, slice_h;  // bytes per Y row, rows of the Y plane in the buffer
#endif
    int64_t t0;        // the first frame's timestamp (100 ns)
    int next;          // the frame number the reader gives next (0: unknown, seek first)
    int crop_x, crop_y; // the display aperture inside the decoded frame
    int frame_w, frame_h; // the decoded frame
    int out_w, out_h;     // what shows of it (the aperture)
    int rot_cw;           // the container's display rotation: the decoded frame turned clockwise by it (a phone's
                          // portrait video is stored on its side: 0, 90, 180 or 270)
    bool nv12;            // MF gives NV12 (else RGB32), BT.601 or BT.709, limited or full range
    bool bt601, full_range;
    TlImage last;      // MF: the last frame decoded (what a frame past the end shows)
    int last_number;
    int64_t* times;    // MP4/MOV: every frame's presentation time (100 ns after the first), in order (mp4_frame_times)
    int ntimes;        // 0: none (another container, a fragmented MP4): the frames numbered by timestamp x fps
};

// The frame turned clockwise by the container's rotation (texels bottom row first; w and h swap at 90 and 270), in
// tiles of 64 x 64 on every core (a phone's 4K portrait frame took tens of milliseconds on one)
typedef struct RotJob {
    const uint32_t* s;
    uint32_t* t;
    int W, H, ow, oh, rot, tx;
} RotJob;

static void rot_tiles(void* arg, int tile) {
    const RotJob* j = arg;
    int y0 = (tile / j->tx) * 64, x0 = (tile % j->tx) * 64;
    int y1 = y0 + 64 < j->oh ? y0 + 64 : j->oh, x1 = x0 + 64 < j->ow ? x0 + 64 : j->ow;
    for (int y = y0; y < y1; y++) { // y, x: the output's row from the top and column
        uint32_t* row = j->t + (size_t)(j->oh - 1 - y) * j->ow;
        for (int x = x0; x < x1; x++) {
            int sx, sy; // the source pixel, from the top
            if (j->rot == 90) sx = y, sy = j->H - 1 - x;
            else if (j->rot == 180) sx = j->W - 1 - x, sy = j->H - 1 - y;
            else sx = j->W - 1 - y, sy = x;
            row[x] = j->s[(size_t)(j->H - 1 - sy) * j->W + sx];
        }
    }
}

static void rotate_frame(int rot_cw, TlImage* im) {
    if (!rot_cw || !im->texels) return;
    int W = im->width, H = im->height;
    int ow = rot_cw == 180 ? W : H, oh = rot_cw == 180 ? H : W;
    uint32_t* t = malloc(sizeof(uint32_t) * (size_t)W * H);
    if (!t) return;
    RotJob j = { im->texels, t, W, H, ow, oh, rot_cw, (ow + 63) / 64 };
    tl_parallel_for(j.tx * ((oh + 63) / 64), rot_tiles, &j);
    free(im->texels);
    im->texels = t;
    im->width = ow, im->height = oh;
}

static void dec_free(Decoder* d) {
    if (!d) return;
    if (d->f) fclose(d->f);
    free(d->idx.off);
    free(d->idx.len);
#ifdef _WIN32
    if (d->reader) IMFSourceReader_Release(d->reader);
    if (d->mf) MFShutdown();
    if (d->com) CoUninitialize();
#elif defined(__ANDROID__)
    if (d->codec) {
        AMediaCodec_stop(d->codec);
        AMediaCodec_delete(d->codec);
    }
    if (d->ex) AMediaExtractor_delete(d->ex);
    if (d->fd > 0) close(d->fd);
#endif
    image_data_free(&d->last);
    free(d->times);
    free(d);
}

// --- MP4 / MOV sample table: each frame's own time ------------------------------------------------------------------
// A phone records at a variable rate (a frame dropped now and then, a rate that wanders: the RealScan's shots have a
// frame missing near the start). Numbering the decoded frames by timestamp x nominal fps then skips a number at every
// drop, and from there on the frame N shown is the camera's N-1 (or two numbers land on one frame): the footage behind
// the tracked camera runs a frame off. The file's sample table (stts: decode deltas, ctts: composition offsets) gives
// every frame's presentation time, so a movie's frame N is the Nth frame in presentation order, as the trackers (the
// RealScan's "q", Blender's movie clip) count them, and a seek goes to that frame's own time.

static uint32_t mp4_be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t mp4_be64(const uint8_t* p) { return (uint64_t)mp4_be32(p) << 32 | mp4_be32(p + 4); }

// The next child box of type `type` in [p, p + n) from *off on (*off moves past it): its payload.
static bool mp4_next(const uint8_t* p, uint64_t n, uint64_t* off, const char* type, const uint8_t** cp, uint64_t* cn) {
    while (*off + 8 <= n) {
        const uint8_t* b = p + *off;
        uint64_t size = mp4_be32(b), hdr = 8;
        if (size == 1) {
            if (*off + 16 > n) return false;
            size = mp4_be64(b + 8), hdr = 16;
        } else if (size == 0) {
            size = n - *off;
        }
        if (size < hdr || size > n - *off) return false;
        *off += size;
        if (memcmp(b + 4, type, 4) == 0) {
            *cp = b + hdr;
            *cn = size - hdr;
            return true;
        }
    }
    return false;
}

static bool mp4_child(const uint8_t* p, uint64_t n, const char* type, const uint8_t** cp, uint64_t* cn) {
    uint64_t off = 0;
    return mp4_next(p, n, &off, type, cp, cn);
}

static int cmp_i64(const void* a, const void* b) {
    int64_t x = *(const int64_t*)a, y = *(const int64_t*)b;
    return x < y ? -1 : x > y;
}

// The first video track's frame times from the moov box. NULL when there is none (or the file is fragmented: moof).
static int64_t* mp4_track_times(const uint8_t* moov, uint64_t mn, int* count) {
    const uint8_t *trak, *mvex;
    uint64_t tn, xn, off = 0;
    if (mp4_child(moov, mn, "mvex", &mvex, &xn)) return NULL; // fragmented: the samples are in the moof boxes
    while (mp4_next(moov, mn, &off, "trak", &trak, &tn)) {
        const uint8_t *mdia, *hdlr, *mdhd, *minf, *stbl, *stts, *ctts = NULL, *edts, *elst;
        uint64_t an, hn, dn, fn, bn, sn, cn = 0, en, ln;
        if (!mp4_child(trak, tn, "mdia", &mdia, &an) || !mp4_child(mdia, an, "hdlr", &hdlr, &hn) || hn < 12 ||
            memcmp(hdlr + 8, "vide", 4) != 0)
            continue;
        if (!mp4_child(mdia, an, "mdhd", &mdhd, &dn) || dn < 24 || !mp4_child(mdia, an, "minf", &minf, &fn) ||
            !mp4_child(minf, fn, "stbl", &stbl, &bn) || !mp4_child(stbl, bn, "stts", &stts, &sn) || sn < 8)
            return NULL;
        uint32_t scale = mdhd[0] == 1 ? (dn >= 24 ? mp4_be32(mdhd + 20) : 0) : mp4_be32(mdhd + 12);
        if (!scale) return NULL;
        mp4_child(stbl, bn, "ctts", &ctts, &cn);
        // the samples (stts entries: count, delta)
        uint32_t ne = mp4_be32(stts + 4);
        if (8 + (uint64_t)ne * 8 > sn) return NULL;
        uint64_t total = 0;
        for (uint32_t i = 0; i < ne; i++) total += mp4_be32(stts + 8 + i * 8);
        if (total < 1 || total > 20000000) return NULL;
        int64_t* t = malloc(sizeof *t * (size_t)total);
        if (!t) return NULL;
        int64_t dts = 0;
        size_t k = 0;
        for (uint32_t i = 0; i < ne; i++) {
            uint32_t c = mp4_be32(stts + 8 + i * 8), delta = mp4_be32(stts + 12 + i * 8);
            for (uint32_t j = 0; j < c; j++) t[k++] = dts, dts += delta;
        }
        // presentation = decode + composition offset (B-frames); the offsets as signed (version 1, and what encoders
        // write in version 0 too)
        if (ctts && cn >= 8) {
            uint32_t nc = mp4_be32(ctts + 4);
            size_t s = 0;
            for (uint32_t i = 0; i < nc && 8 + (uint64_t)i * 8 + 8 <= cn && s < k; i++) {
                uint32_t c = mp4_be32(ctts + 8 + i * 8);
                int32_t o = (int32_t)mp4_be32(ctts + 12 + i * 8);
                for (uint32_t j = 0; j < c && s < k; j++) t[s++] += o;
            }
        }
        qsort(t, k, sizeof *t, cmp_i64);
        // an edit list that starts the track later (a trimmed file): the frames before it do not show
        int64_t start = INT64_MIN;
        if (mp4_child(trak, tn, "edts", &edts, &en) && mp4_child(edts, en, "elst", &elst, &ln) && ln >= 8) {
            uint32_t nl = mp4_be32(elst + 4);
            int v1 = elst[0] == 1;
            size_t es = v1 ? 20 : 12;
            for (uint32_t i = 0; i < nl && 8 + (uint64_t)(i + 1) * es <= ln; i++) {
                const uint8_t* e = elst + 8 + i * es;
                int64_t mt = v1 ? (int64_t)mp4_be64(e + 8) : (int64_t)(int32_t)mp4_be32(e + 4);
                if (mt >= 0) { start = mt; break; } // the first edit that shows media (-1: an empty edit)
            }
        }
        size_t first = 0;
        while (start != INT64_MIN && first + 1 < k && t[first] < start && t[first + 1] <= start) first++;
        int64_t t0 = t[first];
        size_t m = 0;
        for (size_t i = first; i < k; i++) t[m++] = (int64_t)((double)(t[i] - t0) * 1e7 / (double)scale + 0.5);
        *count = (int)m;
        return t;
    }
    return NULL;
}

// The frame times of an MP4 / MOV / 3GP file (100 ns after the first, ascending), read from its moov box. NULL when it
// is another container or has none.
static int64_t* mp4_frame_times(const char* path, int* count) {
    *count = 0;
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    int64_t* times = NULL;
    int64_t at = 0;
    for (int boxes = 0; boxes < 4096; boxes++) {
        uint8_t h[16];
        if (_fseeki64(f, at, SEEK_SET) != 0 || fread(h, 1, 8, f) != 8) break;
        uint64_t size = mp4_be32(h), hdr = 8;
        if (size == 1) {
            if (fread(h + 8, 1, 8, f) != 8) break;
            size = mp4_be64(h + 8), hdr = 16;
        }
        if (boxes == 0 && memcmp(h + 4, "ftyp", 4) != 0 && memcmp(h + 4, "moov", 4) != 0 && memcmp(h + 4, "wide", 4) != 0 &&
            memcmp(h + 4, "mdat", 4) != 0 && memcmp(h + 4, "free", 4) != 0 && memcmp(h + 4, "skip", 4) != 0)
            break; // not an ISO media file
        if (memcmp(h + 4, "moov", 4) == 0) {
            if (size == 0 || size < hdr || size - hdr > (uint64_t)512 * 1024 * 1024) break;
            uint64_t n = size - hdr;
            uint8_t* moov = malloc((size_t)n);
            if (moov && fread(moov, 1, (size_t)n, f) == n) times = mp4_track_times(moov, n, count);
            free(moov);
            break;
        }
        if (size == 0 || size < hdr) break; // the last box (to the end of the file) and no moov
        at += (int64_t)size;
    }
    fclose(f);
    if (times && *count < 1) free(times), times = NULL, *count = 0;
    return times;
}

// The number (1..) of the frame at a decoded timestamp (100 ns after the first frame's): the nearest frame of the
// sample table, or timestamp x fps without one.
static int frame_number_at(const Decoder* d, int64_t rel, double fps) {
    if (d->ntimes > 0) {
        int lo = 0, hi = d->ntimes - 1;
        while (lo < hi) { // the first time >= rel
            int mid = (lo + hi) / 2;
            if (d->times[mid] < rel) lo = mid + 1;
            else hi = mid;
        }
        if (lo > 0 && rel - d->times[lo - 1] <= d->times[lo] - rel) lo--;
        return lo + 1;
    }
    double f = (double)rel * 1e-7 * fps;
    int number = (int)(f + (f >= 0 ? 0.5 : -0.5)) + 1;
    return number < 1 ? 1 : number;
}

// Where to seek for frame n (100 ns after the first frame): halfway from the frame before it to it.
static int64_t frame_seek_time(const Decoder* d, int n, double fps) {
    if (d->ntimes > 0) {
        if (n < 1) n = 1;
        if (n > d->ntimes) n = d->ntimes;
        return n == 1 ? 0 : d->times[n - 2] + (d->times[n - 1] - d->times[n - 2]) / 2;
    }
    return (int64_t)(((double)(n - 1) - 0.5) / fps * 1e7);
}

typedef struct RgbaJob {
    const uint8_t* rgba;
    uint32_t* t;
    int w, h;
    volatile int32_t alpha;
} RgbaJob;

static void rgba_rows(void* arg, int block) {
    RgbaJob* j = arg;
    int y0 = block * 32, y1 = y0 + 32 < j->h ? y0 + 32 : j->h;
    bool alpha = false;
    for (int y = y0; y < y1; y++) {
        const uint8_t* src = j->rgba + (size_t)(j->h - 1 - y) * j->w * 4;
        uint32_t* dst = j->t + (size_t)y * j->w;
        for (int x = 0; x < j->w; x++, src += 4) {
            uint32_t r = src[0], g = src[1], b = src[2], a = src[3];
            if (a < 255) {
                alpha = true;
                r = (r * a + 127) / 255, g = (g * a + 127) / 255, b = (b * a + 127) / 255;
            }
            dst[x] = r | g << 8 | b << 16 | a << 24;
        }
    }
    if (alpha) tl_atomic_store(&j->alpha, 1);
}

// RGBA8 top row first (straight) -> a TlImage (bottom row first, associated alpha), like image_load; rows in parallel.
static bool rgba_to_image(const uint8_t* rgba, int w, int h, TlImage* out) {
    uint32_t* t = malloc(sizeof(uint32_t) * (size_t)w * h);
    if (!t) return false;
    RgbaJob j = { rgba, t, w, h, 0 };
    tl_parallel_for((h + 31) / 32, rgba_rows, &j);
    out->texels = t;
    out->width = w;
    out->height = h;
    out->has_alpha = tl_atomic_load(&j.alpha) != 0;
    return true;
}

static uint32_t rd32(const uint8_t* p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// Our AVI files (and any AVI 1.0 with an idx1 of MJPG / PNG / uncompressed 24-bit frames). False: not one of those.
static bool avi_open(Decoder* d, const char* path, VideoInfo* info) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    uint8_t h[12];
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "AVI ", 4)) {
        fclose(f);
        return false;
    }
    _fseeki64(f, 0, SEEK_END);
    int64_t size = _ftelli64(f);
    int64_t movi = -1, idx1 = -1;
    uint32_t idx1_len = 0, scale = 0, rate = 0, length = 0, comp = 0;
    int w = 0, hh = 0, bpp = 0;
    char fcc[5] = { 0 };
    // walk the chunks: LIST hdrl (avih, strl: strh + strf), LIST movi, idx1
    int64_t stack_end[8];
    int depth = 0;
    int64_t at = 12;
    stack_end[0] = size;
    bool video_strl = false;
    while (at + 8 <= stack_end[depth]) {
        uint8_t c[12];
        _fseeki64(f, at, SEEK_SET);
        if (fread(c, 1, 8, f) != 8) break;
        uint32_t len = rd32(c + 4);
        int64_t body = at + 8, next = body + len + (len & 1);
        if (!memcmp(c, "LIST", 4)) {
            if (fread(c + 8, 1, 4, f) != 4) break;
            if (!memcmp(c + 8, "movi", 4)) {
                movi = body; // offsets in idx1 count from the 'movi' fourcc
                at = next;
                continue;
            }
            if (depth < 7) {
                // (not stack_end[++depth] = ... stack_end[depth - 1]: the order of the two is not defined, and the
                // ASan build read stack_end[-1])
                int64_t outer = stack_end[depth];
                stack_end[++depth] = next < outer ? next : outer;
                at = body + 4;
                continue;
            }
        } else if (!memcmp(c, "strh", 4) && len >= 36) {
            uint8_t b[64] = { 0 };
            if (fread(b, 1, len < 64 ? len : 64, f) < 36) break;
            video_strl = !memcmp(b, "vids", 4);
            if (video_strl && !rate) {
                memcpy(fcc, b + 4, 4);
                scale = rd32(b + 20);
                rate = rd32(b + 24);
                length = rd32(b + 32);
            }
        } else if (!memcmp(c, "strf", 4) && video_strl && len >= 40 && !w) {
            uint8_t b[40];
            if (fread(b, 1, 40, f) != 40) break;
            w = (int)rd32(b + 4);
            hh = (int)rd32(b + 8);
            bpp = b[14] | b[15] << 8;
            comp = rd32(b + 16);
        } else if (!memcmp(c, "idx1", 4)) {
            idx1 = body;
            idx1_len = len;
        }
        at = next;
        while (depth > 0 && at >= stack_end[depth]) depth--;
    }
    bool mjpg = !memcmp(fcc, "MJPG", 4) || !memcmp(fcc, "mjpg", 4) || comp == 0x47504A4D;
    bool png = !memcmp(fcc, "MPNG", 4) || !memcmp(fcc, "png ", 4) || comp == 0x474E504D;
    bool raw = comp == 0 && (bpp == 24 || bpp == 32);
    if (movi < 0 || idx1 < 0 || !rate || !scale || w <= 0 || hh == 0 || !(mjpg || png || raw)) {
        fclose(f);
        return false;
    }
    int n = (int)(idx1_len / 16);
    d->idx.off = malloc(sizeof(int64_t) * (size_t)(n ? n : 1));
    d->idx.len = malloc(sizeof(uint32_t) * (size_t)(n ? n : 1));
    uint8_t* e = malloc((size_t)idx1_len + 1);
    if (!d->idx.off || !d->idx.len || !e) {
        free(e);
        fclose(f);
        return false;
    }
    _fseeki64(f, idx1, SEEK_SET);
    if (fread(e, 1, idx1_len, f) != idx1_len) n = 0;
    bool absolute = n > 0 && (int64_t)rd32(e + 8) >= movi; // some writers put file offsets
    for (int i = 0; i < n; i++) {
        const uint8_t* r = e + (size_t)i * 16;
        if (r[0] != '0' || r[1] != '0' || (r[2] != 'd' && r[2] != 'D') || (r[3] != 'c' && r[3] != 'b')) continue;
        uint32_t off = rd32(r + 8), ln = rd32(r + 12);
        int64_t data = (absolute ? (int64_t)off : movi + off) + 8;
        if (data + ln > size) continue;
        d->idx.off[d->idx.count] = data;
        d->idx.len[d->idx.count] = ln;
        d->idx.count++;
    }
    free(e);
    if (!d->idx.count) {
        fclose(f);
        return false;
    }
    d->f = f;
    d->type = 1;
    snprintf(d->fourcc, sizeof d->fourcc, "%s", mjpg ? "MJPG" : png ? "PNG" : "RAW");
    d->bpp = bpp;
    d->frame_w = w;
    d->frame_h = hh;
    info->kind = VIDEO_MOVIE;
    info->width = w;
    info->height = hh < 0 ? -hh : hh;
    info->fps = (double)rate / (double)scale;
    info->frame_count = d->idx.count;
    (void)length;
    info->first = 1;
    info->last = d->idx.count;
    snprintf(info->codec, sizeof info->codec, "%s", d->fourcc);
    snprintf(info->backend, sizeof info->backend, "AVI");
    return true;
}

static bool avi_decode(Decoder* d, int number, TlImage* out) {
    if (number < 1 || number > d->idx.count) return false;
    uint32_t len = d->idx.len[number - 1];
    uint8_t* buf = malloc((size_t)len + 1);
    if (!buf) return false;
    _fseeki64(d->f, d->idx.off[number - 1], SEEK_SET);
    bool ok = fread(buf, 1, len, d->f) == len;
    if (ok && d->fourcc[0] == 'R') { // uncompressed: BGR(X) rows padded to 4 bytes, bottom row first (height > 0)
        int w = d->frame_w, h = d->frame_h < 0 ? -d->frame_h : d->frame_h, px = d->bpp / 8;
        size_t row = ((size_t)w * px + 3) & ~(size_t)3;
        uint32_t* t = len >= row * h ? malloc(sizeof(uint32_t) * (size_t)w * h) : NULL;
        if (t) {
            for (int y = 0; y < h; y++) {
                int sy = d->frame_h < 0 ? h - 1 - y : y; // our texels are bottom row first too
                const uint8_t* s = buf + row * sy;
                for (int x = 0; x < w; x++, s += px) t[(size_t)y * w + x] = s[2] | (uint32_t)s[1] << 8 | (uint32_t)s[0] << 16 | 0xff000000u;
            }
            out->texels = t;
            out->width = w;
            out->height = h;
        }
        ok = t != NULL;
    } else if (ok) {
        int w = 0, h = 0;
        char err[160];
        uint8_t* rgba = d->fourcc[0] == 'M' ? jpeg_decode_rgba(buf, len, &w, &h, err, sizeof err)
                                            : png_decode_rgba(buf, len, &w, &h, err, sizeof err);
        ok = rgba && rgba_to_image(rgba, w, h, out);
        free(rgba);
    }
    free(buf);
    return ok;
}

#ifdef _WIN32
// IID_IMF2DBuffer (mfobjects.h only declares it: its value is in mfuuid.lib)
static const GUID VI_IID_IMF2DBuffer = { 0x7dc9d5f9, 0x9ed9, 0x44ec, { 0x9b, 0xbf, 0x06, 0x00, 0xbb, 0x58, 0x9f, 0xbb } };

static void fourcc_name(const GUID* g, char* out, size_t cap) {
    char c[5] = { (char)(g->Data1 & 0xff), (char)(g->Data1 >> 8 & 0xff), (char)(g->Data1 >> 16 & 0xff), (char)(g->Data1 >> 24 & 0xff), 0 };
    for (int i = 0; i < 4; i++)
        if (c[i] < 32 || c[i] > 126) c[i] = '?';
    snprintf(out, cap, "%s", c);
}

// A source reader (Windows' video processing on: RGB32 when the decoder gives no NV12). The GPU's decoder through a
// D3D11 device manager was measured on a phone's 4K HEVC: no faster than the CPU's once the frame's conversion and
// turn ran on every core (55 ms a frame either way), so the readers stay on the CPU (no driver's readback to trust).
static IMFSourceReader* mf_reader(const wchar_t* wpath) {
    IMFAttributes* attr = NULL;
    MFCreateAttributes(&attr, 1);
    if (attr) IMFAttributes_SetUINT32(attr, &MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    IMFSourceReader* r = NULL;
    HRESULT hr = MFCreateSourceReaderFromURL(wpath, attr, &r);
    if (attr) IMFAttributes_Release(attr);
    return SUCCEEDED(hr) ? r : NULL;
}

static bool mf_open(Decoder* d, const char* path, VideoInfo* info) {
    char packed[PACKFILE_PATH_LEN]; // a packed video (#159): its copy in the cache
    if (packfile_redirect(path, packed, sizeof packed)) path = packed;
    wchar_t wpath[TL_IMAGE_PATH_LEN * 2];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, (int)(sizeof wpath / sizeof *wpath))) return false;
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    d->com = SUCCEEDED(hr);
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        set_err(info->error, sizeof info->error, N_("O Media Foundation não está disponível."));
        return false;
    }
    d->mf = true;
    d->reader = mf_reader(wpath);
    if (!d->reader) {
        set_err(info->error, sizeof info->error, N_("O Windows não abriu este vídeo (formato ou codec sem suporte)."));
        return false;
    }
    IMFSourceReader_SetStreamSelection(d->reader, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    IMFSourceReader_SetStreamSelection(d->reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);
    IMFMediaType* native = NULL;
    if (SUCCEEDED(IMFSourceReader_GetNativeMediaType(d->reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &native))) {
        GUID sub;
        if (SUCCEEDED(IMFMediaType_GetGUID(native, &MF_MT_SUBTYPE, &sub))) fourcc_name(&sub, info->codec, sizeof info->codec);
        // MF_MT_VIDEO_ROTATION: counterclockwise degrees the stored frame is turned from upright (a phone held upright
        // writes its landscape sensor with 90 or 270), so turning it clockwise by as much shows it upright. Checked against
        // FFmpeg's display matrix (20/11/2026): a phone portrait video ("rotation 90": shown turned 90°
        // counterclockwise) comes as 270 here; 360 - rot showed it upside down
        UINT32 rot = 0;
        if (SUCCEEDED(IMFMediaType_GetUINT32(native, &MF_MT_VIDEO_ROTATION, &rot)) && (rot == 90 || rot == 180 || rot == 270))
            d->rot_cw = (int)rot;
        info->rotation = d->rot_cw;
        IMFMediaType_Release(native);
    }
    // NV12 straight from the decoder (converted here, in parallel, by the file's matrix and range); RGB32 through
    // Windows' video processor when the decoder gives something else
    d->nv12 = false;
    static const GUID* const SUBTYPES[2] = { &MFVideoFormat_NV12, &MFVideoFormat_RGB32 };
    for (int k = 0; k < 2 && !d->nv12; k++) {
        IMFMediaType* type = NULL;
        MFCreateMediaType(&type);
        if (!type) return false;
        IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
        IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, SUBTYPES[k]);
        hr = IMFSourceReader_SetCurrentMediaType(d->reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, type);
        IMFMediaType_Release(type);
        if (SUCCEEDED(hr)) {
            d->nv12 = k == 0;
            break;
        }
    }
    if (FAILED(hr)) {
        set_err(info->error, sizeof info->error, N_("O Windows não decodifica o codec deste vídeo."));
        return false;
    }
    IMFMediaType* cur = NULL;
    if (FAILED(IMFSourceReader_GetCurrentMediaType(d->reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur))) return false;
    UINT64 sz = 0, fr = 0;
    IMFMediaType_GetUINT64(cur, &MF_MT_FRAME_SIZE, &sz);
    IMFMediaType_GetUINT64(cur, &MF_MT_FRAME_RATE, &fr);
    d->frame_w = (int)(sz >> 32);
    d->frame_h = (int)(sz & 0xffffffffu);
    UINT32 matrix = 0, range = 0;
    IMFMediaType_GetUINT32(cur, &MF_MT_YUV_MATRIX, &matrix);
    IMFMediaType_GetUINT32(cur, &MF_MT_VIDEO_NOMINAL_RANGE, &range);
    d->bt601 = matrix == MFVideoTransferMatrix_BT601 || (matrix != MFVideoTransferMatrix_BT709 && d->frame_h <= 576);
    d->full_range = range == MFNominalRange_0_255;
    MFVideoArea area;
    UINT32 got = 0;
    int w = d->frame_w, h = d->frame_h;
    if (SUCCEEDED(IMFMediaType_GetBlob(cur, &MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8*)&area, sizeof area, &got)) &&
        got == sizeof area && area.Area.cx > 0 && area.Area.cy > 0 && area.Area.cx <= w && area.Area.cy <= h) {
        d->crop_x = area.OffsetX.value;
        d->crop_y = area.OffsetY.value;
        w = area.Area.cx;
        h = area.Area.cy;
    }
    IMFMediaType_Release(cur);
    uint32_t fn = (uint32_t)(fr >> 32), fd = (uint32_t)(fr & 0xffffffffu);
    info->fps = fn && fd ? (double)fn / (double)fd : 24.0;
    PROPVARIANT pv;
    PropVariantInit(&pv);
    double seconds = 0.0;
    if (SUCCEEDED(IMFSourceReader_GetPresentationAttribute(d->reader, (DWORD)MF_SOURCE_READER_MEDIASOURCE, &MF_PD_DURATION, &pv)))
        seconds = (double)pv.uhVal.QuadPart * 1e-7;
    PropVariantClear(&pv);
    info->kind = VIDEO_MOVIE;
    info->width = d->out_w = w;
    info->height = d->out_h = h;
    if (d->rot_cw == 90 || d->rot_cw == 270) info->width = h, info->height = w; // what shows upright
    info->frame_count = (int)(seconds * info->fps + 0.5);
    if (info->frame_count < 1) info->frame_count = 1;
    info->first = 1;
    info->last = info->frame_count;
    snprintf(info->backend, sizeof info->backend, "Media Foundation");
    d->type = 2;
    d->next = 0;
    return w > 0 && h > 0;
}

// A decoded frame into texels (bottom row first), rows in parallel: NV12 by the file's matrix and range in 16.16 fixed
// point (chroma of the 2x2 block), or RGB32 (B, G, R, X in memory). The aperture cropped.
#define CONV_ROWS 32
typedef struct ConvJob {
    const Decoder* d;
    const BYTE* p;
    LONG pitch;
    uint32_t* t;
    int w, h;
    int plane_h; // rows of the Y plane in the buffer (the decoder pads them: 360 -> 368)
    int c[6]; // Y scale, Y offset (in Y units), R from V, G from U, G from V, B from U
} ConvJob;

static void frame_coefs(const Decoder* d, int* c) {
    double kr = d->bt601 ? 0.299 : 0.2126, kb = d->bt601 ? 0.114 : 0.0722, kg = 1.0 - kr - kb;
    double ys = d->full_range ? 1.0 : 255.0 / 219.0, cs = d->full_range ? 1.0 : 255.0 / 224.0;
    c[0] = (int)(ys * 65536.0 + 0.5);
    c[1] = d->full_range ? 0 : 16;
    c[2] = (int)(2.0 * (1.0 - kr) * cs * 65536.0 + 0.5);
    c[3] = (int)(2.0 * kb * (1.0 - kb) / kg * cs * 65536.0 + 0.5);
    c[4] = (int)(2.0 * kr * (1.0 - kr) / kg * cs * 65536.0 + 0.5);
    c[5] = (int)(2.0 * (1.0 - kb) * cs * 65536.0 + 0.5);
}

static inline uint32_t clamp8(int v) { return v < 0 ? 0u : v > 255 ? 255u : (uint32_t)v; }

static void conv_rows(void* arg, int block) {
    const ConvJob* j = arg;
    const Decoder* d = j->d;
    int y0 = block * CONV_ROWS, y1 = y0 + CONV_ROWS < j->h ? y0 + CONV_ROWS : j->h;
    for (int y = y0; y < y1; y++) { // texels row y is the frame's row h - 1 - y
        int fy = d->crop_y + j->h - 1 - y;
        uint32_t* dst = j->t + (size_t)y * j->w;
        if (!d->nv12) {
            const BYTE* src = j->p + (LONG)fy * j->pitch + (size_t)d->crop_x * 4;
            for (int x = 0; x < j->w; x++, src += 4) dst[x] = src[2] | (uint32_t)src[1] << 8 | (uint32_t)src[0] << 16 | 0xff000000u;
            continue;
        }
        const BYTE* yp = j->p + (LONG)fy * j->pitch + d->crop_x;
        const BYTE* uv = j->p + (LONG)j->plane_h * j->pitch + (LONG)(fy / 2) * j->pitch + (d->crop_x & ~1);
        const int* c = j->c;
        for (int x = 0; x < j->w; x++) {
            int Y = ((int)yp[x] - c[1]) * c[0];
            const BYTE* q = uv + ((x + (d->crop_x & 1)) & ~1);
            int U = (int)q[0] - 128, V = (int)q[1] - 128;
            int r = (Y + c[2] * V + 32768) >> 16, g = (Y - c[3] * U - c[4] * V + 32768) >> 16, b = (Y + c[5] * U + 32768) >> 16;
            dst[x] = clamp8(r) | clamp8(g) << 8 | clamp8(b) << 16 | 0xff000000u;
        }
    }
}

// The sample as a TlImage.
static bool mf_sample_image(Decoder* d, IMFSample* sample, TlImage* out) {
    IMFMediaBuffer* buf = NULL;
    if (FAILED(IMFSample_ConvertToContiguousBuffer(sample, &buf)) || !buf) return false;
    BYTE* p = NULL;
    LONG pitch = 0;
    IMF2DBuffer* b2 = NULL;
    bool locked2d = false;
    DWORD max = 0, curlen = 0;
    if (SUCCEEDED(IMFMediaBuffer_QueryInterface(buf, &VI_IID_IMF2DBuffer, (void**)&b2)) && b2 &&
        SUCCEEDED(IMF2DBuffer_Lock2D(b2, &p, &pitch))) {
        locked2d = true;
    } else {
        if (b2) IMF2DBuffer_Release(b2), b2 = NULL;
        if (FAILED(IMFMediaBuffer_Lock(buf, &p, &max, &curlen))) {
            IMFMediaBuffer_Release(buf);
            return false;
        }
        pitch = d->nv12 ? d->frame_w : d->frame_w * 4; // top-down
    }
    int w = d->out_w, h = d->out_h;
    uint32_t* t = malloc(sizeof(uint32_t) * (size_t)w * h);
    if (t) {
        // the Y plane's rows from the buffer's length (NV12: 1.5 bytes a pixel), at least the frame's
        DWORD len = 0;
        IMFMediaBuffer_GetCurrentLength(buf, &len);
        LONG ap = pitch < 0 ? -pitch : pitch;
        int plane_h = ap > 0 && len ? (int)((uint64_t)len * 2 / (3 * (uint64_t)ap)) : d->frame_h;
        if (plane_h < d->frame_h) plane_h = d->frame_h;
        ConvJob j = { d, p, pitch, t, w, h, plane_h };
        frame_coefs(d, j.c);
        tl_parallel_for((h + CONV_ROWS - 1) / CONV_ROWS, conv_rows, &j);
    }
    if (locked2d) IMF2DBuffer_Unlock2D(b2), IMF2DBuffer_Release(b2);
    else IMFMediaBuffer_Unlock(buf);
    IMFMediaBuffer_Release(buf);
    if (!t) return false;
    out->texels = t;
    out->width = w;
    out->height = h;
    out->has_alpha = false;
    return true;
}

static bool mf_seek(Decoder* d, int64_t t) {
    PROPVARIANT pv;
    PropVariantInit(&pv);
    pv.vt = VT_I8;
    pv.hVal.QuadPart = t < 0 ? 0 : t;
    GUID none;
    memset(&none, 0, sizeof none);
    HRESULT hr = IMFSourceReader_SetCurrentPosition(d->reader, &none, &pv);
    PropVariantClear(&pv);
    d->next = 0;
    return SUCCEEDED(hr);
}

// Reads the next frame: its number from the timestamp (0 at the end of the stream, -1 on errors).
static int mf_read(Decoder* d, double fps, TlImage* out) {
    for (int tries = 0; tries < 64; tries++) {
        DWORD stream = 0, flags = 0;
        LONGLONG ts = 0;
        IMFSample* sample = NULL;
        HRESULT hr = IMFSourceReader_ReadSample(d->reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &stream, &flags, &ts, &sample);
        if (FAILED(hr)) return -1;
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            if (sample) IMFSample_Release(sample);
            return 0;
        }
        if (!sample) continue; // a gap / a stream tick
        bool ok = mf_sample_image(d, sample, out);
        IMFSample_Release(sample);
        if (ok) rotate_frame(d->rot_cw, out);
        if (!ok) return -1;
        return frame_number_at(d, (int64_t)(ts - d->t0), fps);
    }
    return -1;
}
#endif

#ifdef __ANDROID__
// --- Tlender Mobile: MediaExtractor + MediaCodec (synchronous, ByteBuffer output, converted here like the NV12 of MF) ---

static void and_coefs(const Decoder* d, int* c) {
    double kr = d->bt601 ? 0.299 : 0.2126, kb = d->bt601 ? 0.114 : 0.0722, kg = 1.0 - kr - kb;
    double ys = d->full_range ? 1.0 : 255.0 / 219.0, cs = d->full_range ? 1.0 : 255.0 / 224.0;
    c[0] = (int)(ys * 65536.0 + 0.5);
    c[1] = d->full_range ? 0 : 16;
    c[2] = (int)(2.0 * (1.0 - kr) * cs * 65536.0 + 0.5);
    c[3] = (int)(2.0 * kb * (1.0 - kb) / kg * cs * 65536.0 + 0.5);
    c[4] = (int)(2.0 * kr * (1.0 - kr) / kg * cs * 65536.0 + 0.5);
    c[5] = (int)(2.0 * (1.0 - kb) * cs * 65536.0 + 0.5);
}

static inline uint32_t and_clamp8(int v) { return v < 0 ? 0u : v > 255 ? 255u : (uint32_t)v; }

typedef struct AndConv {
    const Decoder* d;
    const uint8_t* p;
    uint32_t* t;
    int w, h, slice_h;
    bool planar;
    int c[6];
} AndConv;

static void and_conv_rows(void* arg, int block) {
    const AndConv* j = arg;
    const Decoder* d = j->d;
    int y0 = block * 32, y1 = y0 + 32 < j->h ? y0 + 32 : j->h;
    size_t stride = (size_t)d->stride, ysize = stride * (size_t)j->slice_h;
    for (int y = y0; y < y1; y++) { // texels row y is the frame's row h - 1 - y
        int fy = d->crop_y + j->h - 1 - y;
        const uint8_t* yp = j->p + (size_t)fy * stride + d->crop_x;
        uint32_t* dst = j->t + (size_t)y * j->w;
        const uint8_t *u, *v;
        size_t cs = j->planar ? stride / 2 : stride;
        const uint8_t* crow = j->p + ysize + (size_t)(fy / 2) * cs;
        if (j->planar) {
            u = crow;
            v = j->p + ysize + cs * (size_t)(j->slice_h / 2) + (size_t)(fy / 2) * cs;
        } else {
            u = crow;
            v = crow + 1;
        }
        const int* c = j->c;
        for (int x = 0; x < j->w; x++) {
            int cx = (d->crop_x + x) / 2;
            int ci = j->planar ? cx : cx * 2;
            int Y = ((int)yp[x] - c[1]) * c[0];
            int U = (int)u[ci] - 128, V = (int)v[ci] - 128;
            int r = (Y + c[2] * V + 32768) >> 16, g = (Y - c[3] * U - c[4] * V + 32768) >> 16, b = (Y + c[5] * U + 32768) >> 16;
            dst[x] = and_clamp8(r) | and_clamp8(g) << 8 | and_clamp8(b) << 16 | 0xff000000u;
        }
    }
}

// The output buffer's frame as a TlImage (bottom row first, the crop rectangle).
static bool and_frame_image(Decoder* d, const uint8_t* p, size_t size, TlImage* out) {
    int w = d->out_w, h = d->out_h;
    if (w <= 0 || h <= 0 || d->stride < d->crop_x + w) return false;
    int slice_h = d->slice_h >= d->crop_y + h ? d->slice_h : d->crop_y + h;
    if ((size_t)d->stride * slice_h * 3 / 2 > size) // some decoders pad less than they say: from the buffer's length
        slice_h = (int)(size * 2 / (3 * (size_t)d->stride));
    if (slice_h < d->crop_y + h) return false;
    uint32_t* t = malloc(sizeof(uint32_t) * (size_t)w * h);
    if (!t) return false;
    AndConv j = { d, p, t, w, h, slice_h, d->color_format == 19 || d->color_format == 20 };
    and_coefs(d, j.c);
    tl_parallel_for((h + 31) / 32, and_conv_rows, &j);
    out->texels = t;
    out->width = w;
    out->height = h;
    out->has_alpha = false;
    return true;
}

// The decoder's output layout (on INFO_OUTPUT_FORMAT_CHANGED, and at the start from the track).
static void and_read_format(Decoder* d, AMediaFormat* f) {
    int32_t v = 0, l = 0, t = 0, r = -1, b = -1;
    if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_WIDTH, &v) && v > 0) d->frame_w = v;
    if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_HEIGHT, &v) && v > 0) d->frame_h = v;
    d->stride = AMediaFormat_getInt32(f, "stride", &v) && v >= d->frame_w ? v : d->frame_w;
    d->slice_h = AMediaFormat_getInt32(f, "slice-height", &v) && v >= d->frame_h ? v : d->frame_h;
    if (AMediaFormat_getInt32(f, AMEDIAFORMAT_KEY_COLOR_FORMAT, &v)) d->color_format = v;
    if (AMediaFormat_getInt32(f, "crop-left", &l) && AMediaFormat_getInt32(f, "crop-top", &t) &&
        AMediaFormat_getInt32(f, "crop-right", &r) && AMediaFormat_getInt32(f, "crop-bottom", &b) && r >= l && b >= t &&
        r < d->frame_w && b < d->frame_h) {
        d->crop_x = l, d->crop_y = t;
        d->out_w = r - l + 1, d->out_h = b - t + 1;
    } else {
        d->crop_x = d->crop_y = 0;
        d->out_w = d->frame_w, d->out_h = d->frame_h;
    }
    if (AMediaFormat_getInt32(f, "color-standard", &v)) d->bt601 = v == 2 || v == 4; // BT601_PAL / _NTSC (1: BT709)
    else d->bt601 = d->frame_h <= 576;
    if (AMediaFormat_getInt32(f, "color-range", &v)) d->full_range = v == 1;
}

static bool mf_open(Decoder* d, const char* path, VideoInfo* info) {
    d->fd = open(path, O_RDONLY);
    if (d->fd <= 0) {
        d->fd = 0;
        set_err(info->error, sizeof info->error, N_("Não foi possível abrir o arquivo."));
        return false;
    }
    off_t size = lseek(d->fd, 0, SEEK_END);
    d->ex = AMediaExtractor_new();
    if (!d->ex || AMediaExtractor_setDataSourceFd(d->ex, d->fd, 0, size) != AMEDIA_OK) {
        set_err(info->error, sizeof info->error, N_("O Android não abriu este vídeo (formato sem suporte)."));
        return false;
    }
    AMediaFormat* fmt = NULL;
    const char* mime = NULL;
    size_t tracks = AMediaExtractor_getTrackCount(d->ex);
    for (size_t i = 0; i < tracks && !mime; i++) {
        AMediaFormat* f = AMediaExtractor_getTrackFormat(d->ex, i);
        const char* m = NULL;
        if (f && AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &m) && m && strncmp(m, "video/", 6) == 0) {
            AMediaExtractor_selectTrack(d->ex, i);
            fmt = f;
            mime = m;
        } else if (f) {
            AMediaFormat_delete(f);
        }
    }
    if (!fmt) {
        set_err(info->error, sizeof info->error, N_("O arquivo não tem vídeo."));
        return false;
    }
    snprintf(info->codec, sizeof info->codec, "%s", mime + 6);
    and_read_format(d, fmt);
    int32_t rdeg = 0; // "rotation-degrees": clockwise to show it upright
    if (AMediaFormat_getInt32(fmt, "rotation-degrees", &rdeg) && (rdeg == 90 || rdeg == 180 || rdeg == 270)) d->rot_cw = rdeg;
    info->rotation = d->rot_cw;
    int32_t fr = 0;
    float frf = 0.0f;
    int64_t dur = 0;
    if (AMediaFormat_getInt32(fmt, AMEDIAFORMAT_KEY_FRAME_RATE, &fr) && fr > 0) info->fps = fr;
    else if (AMediaFormat_getFloat(fmt, AMEDIAFORMAT_KEY_FRAME_RATE, &frf) && frf > 0.0f) info->fps = frf;
    else info->fps = 24.0;
    AMediaFormat_getInt64(fmt, AMEDIAFORMAT_KEY_DURATION, &dur);
    d->codec = AMediaCodec_createDecoderByType(mime);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_COLOR_FORMAT, 0x7F420888); // COLOR_FormatYUV420Flexible
    bool ok = d->codec && AMediaCodec_configure(d->codec, fmt, NULL, NULL, 0) == AMEDIA_OK && AMediaCodec_start(d->codec) == AMEDIA_OK;
    AMediaFormat_delete(fmt);
    if (!ok) {
        if (d->codec) AMediaCodec_delete(d->codec);
        d->codec = NULL;
        set_err(info->error, sizeof info->error, N_("O Android não decodifica o codec deste vídeo."));
        return false;
    }
    info->kind = VIDEO_MOVIE;
    info->width = d->out_w;
    info->height = d->out_h;
    if (d->rot_cw == 90 || d->rot_cw == 270) info->width = d->out_h, info->height = d->out_w; // what shows upright
    info->frame_count = (int)((double)dur * 1e-6 * info->fps + 0.5);
    if (info->frame_count < 1) info->frame_count = 1;
    info->first = 1;
    info->last = info->frame_count;
    snprintf(info->backend, sizeof info->backend, "MediaCodec");
    d->type = 2;
    d->next = 0;
    return d->out_w > 0 && d->out_h > 0;
}

static bool mf_seek(Decoder* d, int64_t t) { // t in 100 ns, as Media Foundation's
    if (t < 0) t = 0;
    bool ok = AMediaExtractor_seekTo(d->ex, t / 10, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC) == AMEDIA_OK;
    AMediaCodec_flush(d->codec);
    d->input_done = d->output_done = false;
    d->next = 0;
    return ok;
}

// The next decoded frame (its timestamp in us; out NULL: only the timestamp). 1, 0 at the end, -1 on errors.
static int and_next(Decoder* d, int64_t* pts, TlImage* out) {
    if (d->output_done) return 0;
    for (int guard = 0; guard < 4000; guard++) {
        if (!d->input_done) { // feed the decoder what it takes
            ssize_t ii = AMediaCodec_dequeueInputBuffer(d->codec, 2000);
            if (ii >= 0) {
                size_t cap = 0;
                uint8_t* buf = AMediaCodec_getInputBuffer(d->codec, (size_t)ii, &cap);
                ssize_t n = buf ? AMediaExtractor_readSampleData(d->ex, buf, cap) : -1;
                if (n < 0) {
                    AMediaCodec_queueInputBuffer(d->codec, (size_t)ii, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                    d->input_done = true;
                } else {
                    int64_t st = AMediaExtractor_getSampleTime(d->ex);
                    AMediaCodec_queueInputBuffer(d->codec, (size_t)ii, 0, (size_t)n, (uint64_t)(st > 0 ? st : 0), 0);
                    AMediaExtractor_advance(d->ex);
                }
            }
        }
        AMediaCodecBufferInfo bi;
        ssize_t oi = AMediaCodec_dequeueOutputBuffer(d->codec, &bi, 3000);
        if (oi == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat* f = AMediaCodec_getOutputFormat(d->codec);
            if (f) {
                and_read_format(d, f);
                AMediaFormat_delete(f);
            }
            continue;
        }
        if (oi < 0) continue; // nothing yet / buffers changed
        bool eos = (bi.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) != 0;
        if (eos) d->output_done = true;
        if (bi.size <= 0) {
            AMediaCodec_releaseOutputBuffer(d->codec, (size_t)oi, false);
            if (eos) return 0;
            continue;
        }
        bool ok = true;
        if (out) {
            size_t sz = 0;
            uint8_t* p = AMediaCodec_getOutputBuffer(d->codec, (size_t)oi, &sz);
            ok = p && (size_t)bi.offset + (size_t)bi.size <= sz && and_frame_image(d, p + bi.offset, (size_t)bi.size, out);
            if (ok) rotate_frame(d->rot_cw, out);
        }
        *pts = bi.presentationTimeUs;
        AMediaCodec_releaseOutputBuffer(d->codec, (size_t)oi, false);
        return ok ? 1 : -1;
    }
    return -1;
}

// Reads the next frame: its number from the timestamp (0 at the end of the stream, -1 on errors), as mf_read on Windows.
static int mf_read(Decoder* d, double fps, TlImage* out) {
    int64_t pts = 0;
    int r = and_next(d, &pts, out);
    if (r <= 0) return r;
    return frame_number_at(d, pts * 10 - d->t0, fps);
}
#endif

#if defined(_WIN32) || defined(__ANDROID__)
static void keep_last(Decoder* d, const TlImage* im, int number) {
    image_data_free(&d->last);
    size_t n = (size_t)im->width * im->height;
    d->last.texels = malloc(sizeof(uint32_t) * n);
    if (!d->last.texels) return;
    memcpy(d->last.texels, im->texels, sizeof(uint32_t) * n);
    d->last.width = im->width;
    d->last.height = im->height;
    d->last_number = number;
}

static bool copy_image(TlImage* dst, const TlImage* src);
#endif

// Decodes `target`; frames passed on the way that the source wants go to the cache too (put through `side`).
typedef void (*SideFrame)(VSrc* s, int number, TlImage* img);

static bool dec_frame(VSrc* s, int target, TlImage* out, SideFrame side) {
    Decoder* d = s->dec;
    if (!d) return false;
    if (d->type == 1) return avi_decode(d, target, out);
    if (d->type == 3) {
        char file[TL_IMAGE_PATH_LEN];
        video_sequence_file(s->path, target, file, sizeof file);
        TlImage im;
        memset(&im, 0, sizeof im);
        bool ok = image_load_file(&im, file);
        *out = im;
        return ok;
    }
#if defined(_WIN32) || defined(__ANDROID__)
    if (d->type != 2) return false;
    double fps = s->info.fps > 0 ? s->info.fps : 24.0;
    if (!d->next || target < d->next || target > d->next + VI_SEEK_AHEAD) {
        // seek a little before the frame (to the key frame before it), then decode forward
        mf_seek(d, d->t0 + frame_seek_time(d, target, fps));
    }
    for (int attempt = 0; attempt < 3; attempt++) {
        bool first = true, retry = false;
        for (int guard = 0; guard < 100000 && !retry; guard++) {
            TlImage im;
            memset(&im, 0, sizeof im);
            int n = mf_read(d, fps, &im);
            if (n <= 0) { // the end: a frame past the last one shows the last
                image_data_free(&im);
                d->next = 0;
                if (n == 0 && d->last.texels && copy_image(out, &d->last)) return true;
                return false;
            }
            d->next = n + 1;
            if (n > target && first && attempt < 2) { // the seek landed after it: seek earlier
                image_data_free(&im);
                retry = true;
                break;
            }
            if (n >= target) { // the frame (or, when the file does not have it, the next one)
                keep_last(d, &im, n);
                *out = im;
                return true;
            }
            if (side && n >= target - VI_SEEK_AHEAD) side(s, n, &im);
            image_data_free(&im);
            first = false;
        }
        int64_t t = d->ntimes > 0 ? frame_seek_time(d, target - (int)(fps * (attempt + 1) + 0.5), fps)
                                  : (int64_t)(((double)(target - 1) - fps * (attempt + 1)) / fps * 1e7);
        mf_seek(d, d->t0 + t);
    }
    return false;
#else
    (void)side;
    return false;
#endif
}

#if defined(_WIN32) || defined(__ANDROID__)
static bool copy_image(TlImage* dst, const TlImage* src) {
    size_t n = (size_t)src->width * src->height;
    memset(dst, 0, sizeof *dst);
    dst->texels = malloc(sizeof(uint32_t) * n);
    if (!dst->texels) return false;
    memcpy(dst->texels, src->texels, sizeof(uint32_t) * n);
    dst->width = src->width;
    dst->height = src->height;
    return true;
}
#endif

// The first frame's timestamp (B-frame delays), then back to the start.
static void dec_probe_start(Decoder* d) {
#ifdef _WIN32
    if (d->type != 2) return;
    DWORD stream = 0, flags = 0;
    LONGLONG ts = 0;
    for (int i = 0; i < 16; i++) {
        IMFSample* sample = NULL;
        if (FAILED(IMFSourceReader_ReadSample(d->reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &stream, &flags, &ts, &sample))) break;
        if (sample) {
            d->t0 = ts;
            IMFSample_Release(sample);
            break;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
    }
    mf_seek(d, 0);
#elif defined(__ANDROID__)
    if (d->type != 2) return;
    int64_t pts = 0;
    if (and_next(d, &pts, NULL) > 0) d->t0 = pts * 10;
    mf_seek(d, 0);
#else
    (void)d;
#endif
}

// The movie's sample table (MP4 / MOV): its frames numbered by their own times, its frame count the table's.
static void dec_load_times(Decoder* d, const char* path, VideoInfo* info) {
    free(d->times);
    d->times = mp4_frame_times(path, &d->ntimes);
    if (!d->times || d->ntimes < 1) {
        d->ntimes = 0;
        return;
    }
    info->timed = true;
    info->frame_count = d->ntimes;
    info->last = d->ntimes;
    // even spacing within a quarter of the average frame (a dropped frame is a whole frame more)
    if (d->ntimes > 2) {
        double avg = (double)d->times[d->ntimes - 1] / (d->ntimes - 1);
        for (int i = 1; i < d->ntimes && !info->variable_rate; i++)
            info->variable_rate = fabs((double)(d->times[i] - d->times[i - 1]) - avg) > 0.25 * avg;
        // a nominal rate the file does not have (MF reports the average of a variable one): the average spacing,
        // rounded to the usual rates when it is near one
        if (info->fps <= 0 && avg > 0) info->fps = 1e7 / avg;
    }
}

static void open_source(VSrc* s, VideoInfo* info) {
    memset(info, 0, sizeof *info);
    Decoder* d = calloc(1, sizeof *d);
    if (!d) {
        set_err(info->error, sizeof info->error, N_("Memória insuficiente."));
        return;
    }
    s->dec = d;
    if (s->kind == VIDEO_SEQUENCE) {
        ScanCtx c;
        memset(&c, 0, sizeof c);
        if (!scan_dir(s->path, &c)) {
            set_err(info->error, sizeof info->error, N_("Nenhum arquivo da sequência foi encontrado."));
            return;
        }
        c.bits_from = c.first;
        c.bits_cap = c.last - c.first + 1;
        c.bits = calloc((size_t)c.bits_cap / 8 + 1, 1);
        if (c.bits) {
            scan_dir(s->path, &c);
            s->exists = c.bits;
        }
        d->type = 3;
        info->kind = VIDEO_SEQUENCE;
        info->first = c.first;
        info->last = c.last;
        info->file_count = c.count;
        info->digits = c.digits;
        info->frame_count = c.last - c.first + 1;
        snprintf(info->backend, sizeof info->backend, "%s", TR("sequência"));
        // the size: the first file's
        char file[TL_IMAGE_PATH_LEN];
        video_sequence_file(s->path, c.first, file, sizeof file);
        TlImage im;
        memset(&im, 0, sizeof im);
        if (image_load_file(&im, file)) {
            info->width = im.width;
            info->height = im.height;
            LOCK();
            insert_frame(s, c.first, &im, false);
            UNLOCK();
        } else {
            snprintf(info->error, sizeof info->error, "%s", im.error);
            image_data_free(&im);
        }
        return;
    }
    bool mjpg_avi = false;
    if (avi_open(d, s->path, info)) {
        // Motion JPEG: Windows' decoder is ~5x faster than ours (ours stays when MF cannot open the file)
        if (d->fourcc[0] != 'M' || getenv("TLENDER_VIDEO_OWN_MJPEG")) return;
        fclose(d->f);
        free(d->idx.off);
        free(d->idx.len);
        memset(d, 0, sizeof *d);
        memset(info, 0, sizeof *info);
        mjpg_avi = true;
    }
#ifdef _WIN32
    if (mf_open(d, s->path, info)) {
        dec_probe_start(d);
        dec_load_times(d, s->path, info);
        return;
    }
    if (mjpg_avi) { // MF did not take it: our reader after all
        if (d->reader) IMFSourceReader_Release(d->reader), d->reader = NULL;
        d->type = 0;
        memset(info, 0, sizeof *info);
        if (avi_open(d, s->path, info)) return;
    }
    if (!info->error[0]) set_err(info->error, sizeof info->error, N_("O Windows não abriu este vídeo."));
    info->kind = VIDEO_NONE;
#elif defined(__ANDROID__)
    if (mf_open(d, s->path, info)) {
        dec_probe_start(d);
        dec_load_times(d, s->path, info);
        return;
    }
    if (mjpg_avi) { // MediaCodec did not take it: our reader after all
        if (d->codec) AMediaCodec_stop(d->codec), AMediaCodec_delete(d->codec), d->codec = NULL;
        if (d->ex) AMediaExtractor_delete(d->ex), d->ex = NULL;
        if (d->fd > 0) close(d->fd);
        d->fd = 0;
        d->type = 0;
        memset(info, 0, sizeof *info);
        if (avi_open(d, s->path, info)) return;
    }
    if (!info->error[0]) set_err(info->error, sizeof info->error, N_("O Android não abriu este vídeo."));
    info->kind = VIDEO_NONE;
#else
    set_err(info->error, sizeof info->error, N_("Vídeos só são lidos no Windows."));
#endif
}

static void side_frame(VSrc* s, int number, TlImage* img) {
    LOCK();
    bool want = wanted(s, number) && !find_frame(s, number);
    if (want) {
        TlImage copy;
        memset(&copy, 0, sizeof copy);
        size_t n = (size_t)img->width * img->height;
        copy.texels = malloc(sizeof(uint32_t) * n);
        if (copy.texels) {
            memcpy(copy.texels, img->texels, sizeof(uint32_t) * n);
            copy.width = img->width;
            copy.height = img->height;
            insert_frame(s, number, &copy, false);
            WAKE();
        }
    }
    UNLOCK();
}

static int source_thread(void* arg) {
    VSrc* s = arg;
    VideoInfo info;
    open_source(s, &info);
    LOCK();
    s->info = info;
    s->opened = true;
    WAKE();
    while (!s->quit) {
        int target = INT_MIN;
        for (int i = 0; i < s->nwant && target == INT_MIN; i++)
            if (!find_frame(s, s->want[i])) target = s->want[i];
        if (target == INT_MIN || s->info.kind == VIDEO_NONE) {
            WAIT();
            continue;
        }
        UNLOCK();
        TlImage im;
        memset(&im, 0, sizeof im);
        double t0 = tl_time_seconds();
        bool ok = dec_frame(s, target, &im, side_frame);
        double dt = tl_time_seconds() - t0;
        LOCK();
        g_decode_seconds += dt;
        g_decoded++;
        insert_frame(s, target, &im, !ok);
        WAKE();
    }
    UNLOCK();
    dec_free(s->dec);
    s->dec = NULL;
    return 0;
}

// The source of a file, opened on first use. The list is read and grown under the lock: the interface and the threads
// that read a video on their own (mocap_rotate's look at the turn, the mocap's fits) asked for sources at the same
// time, one growing the list while the other walked it (relatório #157, a crash in show_frame). pin: the caller is
// inside it until source_release (video_in_reload and video_in_shutdown wait for that before freeing it).
static VSrc* source_get_ex(const char* path, int kind, bool pin) {
    if (!path || !path[0] || (kind != VIDEO_MOVIE && kind != VIDEO_SEQUENCE)) return NULL;
    LOCK();
    for (int i = 0; i < g_src_count; i++)
        if (g_src[i]->kind == kind && strcmp(g_src[i]->path, path) == 0) {
            VSrc* f = g_src[i];
            if (pin) f->users++;
            while (!f->opened) WAIT(); // another thread is opening it
            UNLOCK();
            return f;
        }
    if (g_src_count == g_src_cap) {
        int nc = g_src_cap ? g_src_cap * 2 : 8;
        VSrc** q = realloc(g_src, sizeof *q * (size_t)nc);
        if (!q) {
            UNLOCK();
            return NULL;
        }
        g_src = q;
        g_src_cap = nc;
    }
    VSrc* s = calloc(1, sizeof *s);
    if (!s) {
        UNLOCK();
        return NULL;
    }
    snprintf(s->path, sizeof s->path, "%s", path);
    s->kind = kind;
    s->users = pin ? 1 : 0;
    g_src[g_src_count++] = s;
    UNLOCK();
    s->thread = tl_thread_start(source_thread, s);
    if (!s->thread) { // no thread: open here, decode on demand here too (video_in_show)
        VideoInfo info;
        open_source(s, &info);
        LOCK();
        s->info = info;
        s->opened = true;
        WAKE();
        UNLOCK();
    }
    LOCK();
    while (!s->opened) WAIT();
    UNLOCK();
    return s;
}

static VSrc* source_get(const char* path, int kind) { return source_get_ex(path, kind, false); }

static void source_release(VSrc* s) {
    if (!s) return;
    LOCK();
    s->users--;
    WAKE();
    UNLOCK();
}

const VideoInfo* video_info(const char* path, int kind) {
    VSrc* s = source_get(path, kind);
    return s ? &s->info : NULL;
}

// The number stored for a frame: movies clamped to their frames; sequences to their files, a gap going to the file
// before it.
static int resolve(const VSrc* s, int frame) {
    const VideoInfo* in = &s->info;
    if (in->kind == VIDEO_NONE) return -1;
    if (in->kind == VIDEO_MOVIE) return frame < 1 ? 1 : frame > in->frame_count ? in->frame_count : frame;
    int n = frame < in->first ? in->first : frame > in->last ? in->last : frame;
    if (!s->exists) return n;
    while (n > in->first && !(s->exists[(n - in->first) >> 3] & (1 << ((n - in->first) & 7)))) n--;
    return n;
}

int video_in_resolve(const char* path, int kind, int frame) {
    VSrc* s = source_get(path, kind);
    return s ? resolve(s, frame) : -1;
}

double video_in_frame_seconds(const char* path, int kind, int frame) {
    VSrc* s = source_get(path, kind);
    if (!s || s->info.kind != VIDEO_MOVIE) return -1.0;
    int n = resolve(s, frame);
    const Decoder* d = s->dec;
    if (d && d->ntimes > 0 && n >= 1 && n <= d->ntimes) return (double)d->times[n - 1] * 1e-7;
    return s->info.fps > 0 ? (double)(n - 1) / s->info.fps : -1.0;
}

static void want_front(VSrc* s, int n) {
    for (int i = 0; i < s->nwant; i++)
        if (s->want[i] == n) {
            memmove(&s->want[1], &s->want[0], sizeof *s->want * (size_t)i);
            s->want[0] = n;
            return;
        }
    int keep = s->nwant < VI_WANT_MAX ? s->nwant : VI_WANT_MAX - 1;
    memmove(&s->want[1], &s->want[0], sizeof *s->want * (size_t)keep);
    s->want[0] = n;
    s->nwant = keep + 1;
}

// Copies a cached frame into an image (its buffers replaced). Locked.
static bool frame_to_image(const VFrame* f, TlImage* dst) {
    const TlImage* src = &f->img;
    size_t n = (size_t)src->width * src->height;
    uint32_t* t = malloc(sizeof(uint32_t) * n);
    uint32_t* raw = src->raw ? malloc(sizeof(uint32_t) * n) : NULL;
    uint32_t* rgbe = src->rgbe ? malloc(sizeof(uint32_t) * n) : NULL;
    float* hdr = src->hdr ? malloc(sizeof(float) * 4 * n) : NULL;
    if (!t || (src->raw && !raw) || (src->rgbe && !rgbe) || (src->hdr && !hdr)) {
        free(t), free(raw), free(rgbe), free(hdr);
        return false;
    }
    memcpy(t, src->texels, sizeof(uint32_t) * n);
    if (raw) memcpy(raw, src->raw, sizeof(uint32_t) * n);
    if (rgbe) memcpy(rgbe, src->rgbe, sizeof(uint32_t) * n);
    if (hdr) memcpy(hdr, src->hdr, sizeof(float) * 4 * n);
    image_data_free(dst);
    dst->texels = t;
    dst->raw = raw;
    dst->rgbe = rgbe;
    dst->hdr = hdr;
    dst->width = src->width;
    dst->height = src->height;
    dst->has_alpha = src->has_alpha;
    return true;
}

// max_wait < 0: waits until the frame is decoded; else at most that long (a source with a thread: the thread goes on
// decoding the frame, a later call finds it).
static bool show_frame_in(VSrc* s, int frame, bool wait, double max_wait, TlImage* dst);

static bool show_frame(const char* path, int kind, int frame, bool wait, double max_wait, TlImage* dst) {
    if (!dst) return false;
    VSrc* s = source_get_ex(path, kind, true);
    bool ok = show_frame_in(s, frame, wait, max_wait, dst);
    source_release(s);
    return ok;
}

static bool show_frame_in(VSrc* s, int frame, bool wait, double max_wait, TlImage* dst) {
    if (!s || s->info.kind == VIDEO_NONE) {
        if (s && !dst->error[0]) snprintf(dst->error, sizeof dst->error, "%s", s->info.error);
        return false;
    }
    int n = resolve(s, frame);
    if (n == INT_MIN || n < (s->info.kind == VIDEO_MOVIE ? 1 : INT_MIN + 1)) return false;
    if (dst->anim_frame == n && dst->texels) return true;
    LOCK();
    VFrame* f = find_frame(s, n);
    if (!f) {
        want_front(s, n);
        WAKE();
        if (wait) {
            if (!s->thread) { // decode here
                UNLOCK();
                TlImage im;
                memset(&im, 0, sizeof im);
                bool ok = dec_frame(s, n, &im, NULL);
                LOCK();
                insert_frame(s, n, &im, !ok);
            }
            bool reg = s->thread && waiter_add(s, n);
            if (max_wait < 0) {
                while (!(f = find_frame(s, n))) {
                    if (!reg && !wanted(s, n)) want_front(s, n), WAKE(); // not registered: asked again
                    WAIT();
                }
            } else {
                double until = tl_time_seconds() + max_wait;
                while (!(f = find_frame(s, n))) {
                    double left = (until - tl_time_seconds()) * 1000.0;
                    if (left <= 0) break;
                    if (!reg && !wanted(s, n)) want_front(s, n), WAKE();
                    WAIT_MS(left < 1.0 ? 1.0 : left > 50.0 ? 50.0 : left);
                }
            }
            if (reg) waiter_remove(s, n);
        }
    }
    bool ok = false;
    if (f && !f->failed) {
        f->stamp = ++g_stamp;
        ok = frame_to_image(f, dst);
    }
    bool failed = f && f->failed;
    UNLOCK();
    if (ok) {
        dst->anim_frame = n;
        dst->revision++;
        dst->error[0] = '\0';
    } else if (failed) {
        snprintf(dst->error, sizeof dst->error, TR("Não foi possível ler o quadro %d."), n);
    }
    return ok;
}

bool video_in_show(const char* path, int kind, int frame, bool wait, TlImage* dst) {
    return show_frame(path, kind, frame, wait, -1.0, dst);
}

bool video_in_show_within(const char* path, int kind, int frame, double max_wait, TlImage* dst) {
    return show_frame(path, kind, frame, true, max_wait > 0 ? max_wait : 0.0, dst);
}

void video_in_prefetch(const char* path, int kind, const int* frames, int count) {
    VSrc* s = source_get_ex(path, kind, true);
    if (!s || s->info.kind == VIDEO_NONE || !s->thread) {
        source_release(s);
        return;
    }
    int list[VI_WANT_MAX], n = 0;
    LOCK();
    for (int i = 0; i < s->nwaiting && n < VI_WANT_MAX; i++) // the frames blocking calls wait for: first, never dropped
        if (!find_frame(s, s->waiting[i])) list[n++] = s->waiting[i];
    for (int i = 0; i < count && n < VI_WANT_MAX; i++) {
        int r = resolve(s, frames[i]);
        bool dup = false;
        for (int k = 0; k < n && !dup; k++) dup = list[k] == r;
        if (!dup) list[n++] = r;
    }
    memcpy(s->want, list, sizeof *list * (size_t)n);
    s->nwant = n;
    for (int i = 0; i < n; i++) {
        VFrame* f = find_frame(s, list[i]);
        if (f) f->stamp = ++g_stamp;
    }
    WAKE();
    UNLOCK();
    source_release(s);
}

// The texels (bottom row first, premultiplied unless raw) into top-down straight RGBA, 32 rows a task
typedef struct ReadRgbaJob {
    const TlImage* im;
    uint8_t* out;
} ReadRgbaJob;

static void read_rgba_rows(void* arg, int task) {
    const ReadRgbaJob* j = arg;
    const TlImage* im = j->im;
    int y1 = (task + 1) * 32 < im->height ? (task + 1) * 32 : im->height;
    for (int y = task * 32; y < y1; y++) {
        const uint32_t* src = (im->raw ? im->raw : im->texels) + (size_t)(im->height - 1 - y) * im->width;
        uint8_t* p = j->out + (size_t)y * im->width * 4;
        for (int x = 0; x < im->width; x++, p += 4) {
            uint32_t c = src[x], a = c >> 24;
            if (a == 255 || im->raw) { // a movie's frame: opaque, a copy
                p[0] = (uint8_t)c, p[1] = (uint8_t)(c >> 8), p[2] = (uint8_t)(c >> 16), p[3] = (uint8_t)a;
                continue;
            }
            for (int k = 0; k < 3; k++) {
                uint32_t v = (c >> (8 * k)) & 0xff;
                if (a) v = (v * 255 + a / 2) / a;
                p[k] = (uint8_t)(v > 255 ? 255 : v);
            }
            p[3] = (uint8_t)a;
        }
    }
}

uint8_t* video_in_read_rgba(const char* path, int kind, int frame, int* w, int* h) {
    TlImage im;
    memset(&im, 0, sizeof im);
    im.anim_frame = -1;
    if (!video_in_show(path, kind, frame, true, &im)) {
        image_data_free(&im);
        return NULL;
    }
    uint8_t* out = malloc((size_t)im.width * im.height * 4);
    if (out) {
        ReadRgbaJob j = { &im, out };
        tl_parallel_for((im.height + 31) / 32, read_rgba_rows, &j);
        *w = im.width;
        *h = im.height;
    }
    image_data_free(&im);
    return out;
}

static void source_stop(VSrc* s) { // already out of the list: waits for the calls still inside it
    LOCK();
    while (s->users > 0) WAIT();
    s->quit = true;
    WAKE();
    UNLOCK();
    if (s->thread) tl_thread_join(s->thread);
    else dec_free(s->dec);
    LOCK();
    for (int k = 0; k < s->nframes; k++) {
        g_bytes -= s->frames[k].bytes;
        image_data_free(&s->frames[k].img);
    }
    UNLOCK();
    free(s->frames);
    free(s->exists);
    free(s);
}

void video_in_reload(const char* path) {
    for (;;) {
        VSrc* s = NULL;
        LOCK();
        for (int i = 0; path && i < g_src_count && !s; i++)
            if (strcmp(g_src[i]->path, path) == 0) s = g_src[i], g_src[i] = g_src[--g_src_count];
        UNLOCK();
        if (!s) return;
        source_stop(s);
    }
}

void video_in_shutdown(void) {
    while (g_src_count > 0) {
        VSrc* s = g_src[g_src_count - 1];
        LOCK();
        g_src_count--;
        UNLOCK();
        source_stop(s);
    }
    free(g_src);
    g_src = NULL;
    g_src_cap = 0;
    g_bytes = 0;
}

// --- Image users -----------------------------------------------------------------------------------------------------

void image_user_default(ImageUser* u) {
    memset(u, 0, sizeof *u);
    u->frames = 100;
    u->start = 1;
    u->auto_refresh = true;
}

int image_user_frame(const ImageUser* u, int scene_frame) {
    int len = u->frames;
    if (len <= 0) return 0;
    int n = scene_frame - u->start + 1;
    if (u->cyclic) {
        n %= len;
        if (n < 0) n += len;
        if (n == 0) n = len;
    }
    if (n < 0) n = 0;
    if (n > len) n = len;
    return n + u->offset; // after the clamp: frames 100 - 110 can loop
}

void image_user_for_video(ImageUser* u, const VideoInfo* info) {
    image_user_default(u);
    if (!info || info->kind == VIDEO_NONE) return;
    u->frames = info->frame_count > 0 ? info->frame_count : 1;
    u->offset = info->kind == VIDEO_SEQUENCE ? info->first - 1 : 0;
}

void video_in_decode_stats(double* seconds, int* frames, bool reset) {
    LOCK();
    if (seconds) *seconds = g_decode_seconds;
    if (frames) *frames = g_decoded;
    if (reset) g_decode_seconds = 0.0, g_decoded = 0;
    UNLOCK();
}

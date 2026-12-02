// Movie clips: the cached frames (gray pyramids for the trackers, linear RGB for the reconstruction), with a memory
// budget shared by every clip. Entries are allocated one by one and pinned while a caller holds them: any thread can
// acquire frames while others decode more.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "movieclip.h"
#include "platform.h"
#include "video_in.h"

typedef struct FrameEntry {
    ClipGray gray;   // first member: a ClipGray* is its entry
    float* linear;   // 3 per pixel, or NULL
    int lw, lh;
    int frame;
    uint64_t used;   // last use
    size_t bytes;
    int32_t pins;    // callers holding it (lock held while changing)
    bool making;     // a thread is decoding it
} FrameEntry;

typedef struct ClipRt {
    volatile int32_t lock;
    FrameEntry** e;
    int n, cap;
    char path[TL_CLIP_PATH_LEN];
    size_t bytes;
} ClipRt;

static volatile int32_t g_decode_lock;
static volatile int32_t g_rt_lock; // making a clip's runtime
static size_t g_budget = (size_t)1536 << 20;
static volatile int32_t g_use_counter;

static void spin_lock(volatile int32_t* l) {
    int n = 0;
    while (!tl_atomic_cas(l, 0, 1)) {
        if (++n < 64) tl_cpu_relax();
        else tl_yield();
    }
}
static void spin_unlock(volatile int32_t* l) { tl_atomic_store(l, 0); }

void clip_set_cache_budget(size_t bytes) { g_budget = bytes ? bytes : ((size_t)1536 << 20); }

static ClipRt* clip_rt(MovieClip* c) {
    if (c->rt) return c->rt;
    spin_lock(&g_rt_lock);
    if (!c->rt) c->rt = calloc(1, sizeof(ClipRt));
    spin_unlock(&g_rt_lock);
    return c->rt;
}

static void entry_free(FrameEntry* e) {
    if (!e) return;
    for (int l = 0; l < e->gray.levels; l++) free(e->gray.px[l]);
    free(e->linear);
    free(e);
}

void clip_frames_release(MovieClip* c) {
    ClipRt* r = c->rt;
    if (!r) return;
    spin_lock(&r->lock);
    int w = 0;
    for (int i = 0; i < r->n; i++) {
        if (r->e[i]->pins > 0 || r->e[i]->making) {
            r->e[w++] = r->e[i];
            continue;
        }
        r->bytes -= r->e[i]->bytes;
        entry_free(r->e[i]);
    }
    r->n = w;
    spin_unlock(&r->lock);
}

size_t clip_cache_bytes(const MovieClip* c) { return c->rt ? ((ClipRt*)c->rt)->bytes : 0; }

void clip_rt_free(MovieClip* c) {
    ClipRt* r = c->rt;
    if (!r) return;
    for (int i = 0; i < r->n; i++) entry_free(r->e[i]);
    free(r->e);
    free(r);
    c->rt = NULL;
}

// Drops the least recently used free entries above the budget (lock held).
static void enforce_budget(ClipRt* r) {
    while (r->bytes > g_budget && r->n > 1) {
        int best = -1;
        for (int i = 0; i < r->n; i++) {
            FrameEntry* e = r->e[i];
            if (e->pins == 0 && !e->making && (best < 0 || e->used < r->e[best]->used)) best = i;
        }
        if (best < 0) return;
        r->bytes -= r->e[best]->bytes;
        entry_free(r->e[best]);
        r->e[best] = r->e[--r->n];
    }
}

static int video_frame_of(const MovieClip* c, int frame) {
    if (c->source == VIDEO_SEQUENCE) {
        const VideoInfo* in = video_info(c->path, VIDEO_SEQUENCE);
        return (in ? in->first : 1) + frame - 1;
    }
    return frame;
}

uint8_t* clip_frame_rgba(MovieClip* c, int frame, int* w, int* h) {
    if (!c->path[0]) return NULL;
    if (frame < 1) frame = 1;
    if (c->frames > 0 && frame > c->frames) frame = c->frames;
    spin_lock(&g_decode_lock);
    uint8_t* px = video_in_read_rgba(c->path, c->source, video_frame_of(c, frame), w, h);
    spin_unlock(&g_decode_lock);
    return px;
}

static float g_lut[256];
static volatile int32_t g_lut_ready;

static void ensure_lut(void) {
    if (tl_atomic_load(&g_lut_ready)) return;
    for (int i = 0; i < 256; i++) {
        float v = (float)i / 255.0f;
        g_lut[i] = v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f);
    }
    tl_atomic_store(&g_lut_ready, 1);
}

static void downsample(const float* src, int sw, int sh, float* dst, int dw, int dh) {
    for (int y = 0; y < dh; y++) {
        int y0 = y * 2, y1 = y0 + 1 < sh ? y0 + 1 : y0;
        const float* r0 = src + (size_t)y0 * sw;
        const float* r1 = src + (size_t)y1 * sw;
        float* d = dst + (size_t)y * dw;
        for (int x = 0; x < dw; x++) {
            int x0 = x * 2, x1 = x0 + 1 < sw ? x0 + 1 : x0;
            d[x] = 0.25f * (r0[x0] + r0[x1] + r1[x0] + r1[x1]);
        }
    }
}

// Decodes a frame into e (no lock held). False when unreadable.
static bool make_entry(MovieClip* c, FrameEntry* e, bool want_linear) {
    int w = 0, h = 0;
    uint8_t* px = clip_frame_rgba(c, e->frame, &w, &h);
    if (!px) return false;
    ensure_lut();
    bool need_gray = e->gray.levels == 0;
    float* g0 = need_gray ? malloc(sizeof(float) * (size_t)w * h) : NULL;
    float* lin = want_linear && !e->linear ? malloc(sizeof(float) * 3 * (size_t)w * h) : NULL;
    if ((need_gray && !g0) || (want_linear && !e->linear && !lin)) {
        free(px), free(g0), free(lin);
        return false;
    }
    for (size_t i = 0; i < (size_t)w * h; i++) {
        const uint8_t* p = px + i * 4;
        if (g0) g0[i] = (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) * (1.0f / 255.0f);
        if (lin) lin[i * 3] = g_lut[p[0]], lin[i * 3 + 1] = g_lut[p[1]], lin[i * 3 + 2] = g_lut[p[2]];
    }
    free(px);
    if (g0) {
        ClipGray* g = &e->gray;
        g->frame = e->frame;
        g->w[0] = w, g->h[0] = h, g->px[0] = g0;
        g->levels = 1;
        e->bytes += sizeof(float) * (size_t)w * h;
        while (g->levels < 8) {
            int L = g->levels, pw = g->w[L - 1], ph = g->h[L - 1];
            if (pw < 24 || ph < 24) break;
            int nw = (pw + 1) / 2, nh = (ph + 1) / 2;
            g->px[L] = malloc(sizeof(float) * (size_t)nw * nh);
            if (!g->px[L]) break;
            downsample(g->px[L - 1], pw, ph, g->px[L], nw, nh);
            g->w[L] = nw, g->h[L] = nh;
            e->bytes += sizeof(float) * (size_t)nw * nh;
            g->levels++;
        }
    }
    if (lin) {
        e->linear = lin;
        e->lw = w, e->lh = h;
        e->bytes += sizeof(float) * 3 * (size_t)w * h;
    }
    return true;
}

// The entry of a frame, pinned; NULL when unreadable.
static FrameEntry* acquire(MovieClip* c, int frame, bool want_linear) {
    ClipRt* r = clip_rt(c);
    if (!r) return NULL;
    if (frame < 1) frame = 1;
    if (c->frames > 0 && frame > c->frames) frame = c->frames;
    for (;;) {
        spin_lock(&r->lock);
        if (strcmp(r->path, c->path) != 0) { // another file: drop the free entries
            int w = 0;
            for (int i = 0; i < r->n; i++) {
                if (r->e[i]->pins > 0 || r->e[i]->making) r->e[w++] = r->e[i], r->e[i]->frame = -1000000 - i;
                else r->bytes -= r->e[i]->bytes, entry_free(r->e[i]);
            }
            r->n = w;
            snprintf(r->path, sizeof r->path, "%s", c->path);
        }
        FrameEntry* e = NULL;
        for (int i = 0; i < r->n; i++)
            if (r->e[i]->frame == frame) e = r->e[i];
        if (e && e->making) { // another thread decodes it
            spin_unlock(&r->lock);
            tl_yield();
            continue;
        }
        if (e && e->gray.levels > 0 && (!want_linear || e->linear)) {
            e->pins++;
            e->used = (uint64_t)tl_atomic_add(&g_use_counter, 1);
            spin_unlock(&r->lock);
            return e;
        }
        if (!e) {
            if (r->n == r->cap) {
                int nc = r->cap ? r->cap * 2 : 32;
                FrameEntry** ne = realloc(r->e, sizeof *ne * (size_t)nc);
                if (!ne) {
                    spin_unlock(&r->lock);
                    return NULL;
                }
                r->e = ne;
                r->cap = nc;
            }
            e = calloc(1, sizeof *e);
            if (!e) {
                spin_unlock(&r->lock);
                return NULL;
            }
            e->frame = frame;
            r->e[r->n++] = e;
        }
        e->making = true;
        e->pins++;
        size_t before = e->bytes;
        spin_unlock(&r->lock);
        bool ok = make_entry(c, e, want_linear);
        spin_lock(&r->lock);
        e->making = false;
        r->bytes += e->bytes - before;
        if (!ok) {
            e->pins--;
            if (e->pins == 0 && e->gray.levels == 0) { // unreadable: forget it
                for (int i = 0; i < r->n; i++)
                    if (r->e[i] == e) {
                        r->e[i] = r->e[--r->n];
                        break;
                    }
                r->bytes -= e->bytes;
                entry_free(e);
            }
            spin_unlock(&r->lock);
            return NULL;
        }
        e->used = (uint64_t)tl_atomic_add(&g_use_counter, 1);
        enforce_budget(r);
        spin_unlock(&r->lock);
        return e;
    }
}

static void release(MovieClip* c, FrameEntry* e) {
    ClipRt* r = c->rt;
    if (!r || !e) return;
    spin_lock(&r->lock);
    if (e->pins > 0) e->pins--;
    if (e->frame < -999999 && e->pins == 0) { // of a file no longer shown
        for (int i = 0; i < r->n; i++)
            if (r->e[i] == e) {
                r->e[i] = r->e[--r->n];
                break;
            }
        r->bytes -= e->bytes;
        entry_free(e);
    } else {
        enforce_budget(r);
    }
    spin_unlock(&r->lock);
}

const ClipGray* clip_gray_acquire(MovieClip* c, int frame) {
    FrameEntry* e = acquire(c, frame, false);
    return e ? &e->gray : NULL;
}

void clip_gray_release(MovieClip* c, const ClipGray* g) { release(c, (FrameEntry*)g); }

const float* clip_linear_acquire(MovieClip* c, int frame, int* w, int* h) {
    FrameEntry* e = acquire(c, frame, true);
    if (!e) return NULL;
    *w = e->lw, *h = e->lh;
    return e->linear;
}

void clip_linear_release(MovieClip* c, const float* linear) {
    ClipRt* r = c->rt;
    if (!r || !linear) return;
    FrameEntry* found = NULL;
    spin_lock(&r->lock);
    for (int i = 0; i < r->n && !found; i++)
        if (r->e[i]->linear == linear) found = r->e[i];
    spin_unlock(&r->lock);
    if (found) release(c, found);
}

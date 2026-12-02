#include "roto_sam.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

#define SAM_S ROTO_SAM_SIZE
#define SAM_L ROTO_SAM_LOW
#define SAM_FEAT (256 * 64 * 64)
#define SAM_HR0 (32 * 256 * 256)
#define SAM_HR1 (64 * 128 * 128)
#define SAM_MEM (64 * 64 * 64)
#define NUM_MASKMEM 7      // the conditioning frames' + the 6 previous frames' memories
#define MAX_PTRS 16        // object pointers in the memory attention
#define NO_OBJ_SCORE -1024.0f

// --- Pure helpers (also without the runtime) --------------------------------------------------------------------------------

static float cubic(float x) { // PIL's bicubic, a = -0.5
    const float a = -0.5f;
    x = fabsf(x);
    if (x < 1.0f) return ((a + 2.0f) * x - (a + 3.0f)) * x * x + 1.0f;
    if (x < 2.0f) return (((x - 5.0f) * x + 8.0f) * x - 4.0f) * a;
    return 0.0f;
}

// PIL's resampling coefficients (ImagingResample: support grows with the reduction, the antialias)
typedef struct Coeffs {
    int n, ksize;
    int* first;
    float* k; // n * ksize
} Coeffs;

static bool coeffs_make(Coeffs* c, int in, int out) {
    float scale = (float)in / (float)out, fs = scale > 1.0f ? scale : 1.0f, support = 2.0f * fs;
    c->n = out;
    c->ksize = (int)ceilf(support) * 2 + 1;
    c->first = malloc(sizeof(int) * (size_t)out);
    c->k = calloc((size_t)out * c->ksize, sizeof(float));
    if (!c->first || !c->k) return false;
    for (int x = 0; x < out; x++) {
        float center = ((float)x + 0.5f) * scale;
        int x0 = (int)(center - support + 0.5f), x1 = (int)(center + support + 0.5f);
        if (x0 < 0) x0 = 0;
        if (x1 > in) x1 = in;
        float* k = c->k + (size_t)x * c->ksize;
        float sum = 0.0f;
        for (int i = 0; i < x1 - x0 && i < c->ksize; i++) {
            k[i] = cubic(((float)(i + x0) - center + 0.5f) / fs);
            sum += k[i];
        }
        if (sum != 0.0f)
            for (int i = 0; i < c->ksize; i++) k[i] /= sum;
        c->first[x] = x0;
    }
    return true;
}

static void coeffs_free(Coeffs* c) { free(c->first), free(c->k); }

typedef struct PrepJob {
    const RotoRGB* img;
    const Coeffs *cx, *cy;
    float* tmp; // h x SAM_S x 3 (row 0 at the top)
    float* out;
} PrepJob;

static void prep_h(void* arg, int y) { // one source row (top first) to SAM_S columns
    PrepJob* j = arg;
    const RotoRGB* im = j->img;
    const float* src = im->p + (size_t)(im->h - 1 - y) * im->w * 3;
    float* d = j->tmp + (size_t)y * SAM_S * 3;
    for (int x = 0; x < SAM_S; x++) {
        const float* k = j->cx->k + (size_t)x * j->cx->ksize;
        int f = j->cx->first[x];
        float r = 0, g = 0, b = 0;
        for (int i = 0; i < j->cx->ksize && f + i < im->w; i++) {
            const float* p = src + (size_t)(f + i) * 3;
            r += p[0] * k[i], g += p[1] * k[i], b += p[2] * k[i];
        }
        d[x * 3] = r, d[x * 3 + 1] = g, d[x * 3 + 2] = b;
    }
}

static void prep_v(void* arg, int y) { // one output row: the columns, normalized, channels first
    PrepJob* j = arg;
    static const float mean[3] = { 0.485f, 0.456f, 0.406f }, sd[3] = { 0.229f, 0.224f, 0.225f };
    const float* k = j->cy->k + (size_t)y * j->cy->ksize;
    int f = j->cy->first[y];
    int h = j->img->h;
    for (int x = 0; x < SAM_S; x++) {
        float v[3] = { 0, 0, 0 };
        for (int i = 0; i < j->cy->ksize && f + i < h; i++) {
            const float* p = j->tmp + ((size_t)(f + i) * SAM_S + x) * 3;
            v[0] += p[0] * k[i], v[1] += p[1] * k[i], v[2] += p[2] * k[i];
        }
        for (int c = 0; c < 3; c++) {
            float t = v[c] < 0 ? 0 : (v[c] > 1 ? 1 : v[c]); // PIL clips to the 8-bit range
            j->out[(size_t)c * SAM_S * SAM_S + (size_t)y * SAM_S + x] = (t - mean[c]) / sd[c];
        }
    }
}

void roto_sam_preprocess(const RotoRGB* img, float* out) {
    Coeffs cx = { 0 }, cy = { 0 };
    PrepJob j = { img, &cx, &cy, malloc(sizeof(float) * 3 * (size_t)SAM_S * img->h), out };
    if (j.tmp && coeffs_make(&cx, img->w, SAM_S) && coeffs_make(&cy, img->h, SAM_S)) {
        tl_parallel_for(img->h, prep_h, &j);
        tl_parallel_for(SAM_S, prep_v, &j);
    }
    coeffs_free(&cx), coeffs_free(&cy);
    free(j.tmp);
}

void roto_sam_logits_to_mask(const float* lg, int w, int h, uint8_t* out) {
    for (int y = 0; y < h; y++) { // y counts from the top
        float sy = ((float)y + 0.5f) * (float)SAM_L / (float)h - 0.5f;
        if (sy < 0) sy = 0;
        int y0 = (int)sy, y1 = y0 + 1 < SAM_L ? y0 + 1 : SAM_L - 1;
        float fy = sy - (float)y0;
        uint8_t* d = out + (size_t)(h - 1 - y) * w;
        for (int x = 0; x < w; x++) {
            float sx = ((float)x + 0.5f) * (float)SAM_L / (float)w - 0.5f;
            if (sx < 0) sx = 0;
            int x0 = (int)sx, x1 = x0 + 1 < SAM_L ? x0 + 1 : SAM_L - 1;
            float fx = sx - (float)x0;
            float v = (lg[y0 * SAM_L + x0] * (1 - fx) + lg[y0 * SAM_L + x1] * fx) * (1 - fy) +
                      (lg[y1 * SAM_L + x0] * (1 - fx) + lg[y1 * SAM_L + x1] * fx) * fy;
            d[x] = v > 0 ? 255 : 0;
        }
    }
}

void roto_sam_logits_to_prob(const float* lg, int w, int h, float* out) {
    for (int y = 0; y < h; y++) { // y counts from the top
        float sy = ((float)y + 0.5f) * (float)SAM_L / (float)h - 0.5f;
        if (sy < 0) sy = 0;
        int y0 = (int)sy, y1 = y0 + 1 < SAM_L ? y0 + 1 : SAM_L - 1;
        float fy = sy - (float)y0;
        float* d = out + (size_t)(h - 1 - y) * w;
        for (int x = 0; x < w; x++) {
            float sx = ((float)x + 0.5f) * (float)SAM_L / (float)w - 0.5f;
            if (sx < 0) sx = 0;
            int x0 = (int)sx, x1 = x0 + 1 < SAM_L ? x0 + 1 : SAM_L - 1;
            float fx = sx - (float)x0;
            float v = (lg[y0 * SAM_L + x0] * (1 - fx) + lg[y0 * SAM_L + x1] * fx) * (1 - fy) +
                      (lg[y1 * SAM_L + x0] * (1 - fx) + lg[y1 * SAM_L + x1] * fx) * fy;
            d[x] = 1.0f / (1.0f + expf(-v));
        }
    }
}

void roto_sam_fill_holes(float* lg, int area) {
    int* lab = malloc(sizeof(int) * SAM_L * SAM_L);
    int* stack = malloc(sizeof(int) * SAM_L * SAM_L);
    if (!lab || !stack) {
        free(lab), free(stack);
        return;
    }
    for (int i = 0; i < SAM_L * SAM_L; i++) lab[i] = 0;
    for (int s0 = 0; s0 < SAM_L * SAM_L; s0++) {
        if (lab[s0] || lg[s0] > 0) continue;
        // one background component (8-connected): flood, then fill it if small
        int n = 0, top = 0;
        stack[top++] = s0;
        lab[s0] = 1;
        int* comp = stack; // the stack doubles as the list (pushed once each)
        int head = 0;
        while (head < top) {
            int i = comp[head++];
            n++;
            int x = i % SAM_L, y = i / SAM_L;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int nx = x + dx, ny = y + dy;
                    if ((dx | dy) == 0 || nx < 0 || ny < 0 || nx >= SAM_L || ny >= SAM_L) continue;
                    int k = ny * SAM_L + nx;
                    if (lab[k] || lg[k] > 0) continue;
                    lab[k] = 1;
                    comp[top++] = k;
                }
        }
        if (n <= area)
            for (int q = 0; q < top; q++) lg[comp[q]] = 0.1f;
    }
    free(lab), free(stack);
}

// --- The runtime (nn_runtime.c) ---------------------------------------------------------------------------------------------

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "nn_runtime.h"

enum { M_ENC, M_DEC_MULTI, M_DEC_SINGLE, M_MEM_ENC, M_MEM_ATTN, M_MASK_DOWN, M_COUNT };
static const char* const k_files[M_COUNT] = { "sam2_encoder.onnx",      "sam2_decoder_multi.onnx", "sam2_decoder_single.onnx",
                                              "sam2_mem_encoder.onnx",  "sam2_mem_attention.onnx", "sam2_mask_down.onnx" };

struct RotoSam {
    NnSession* sess[M_COUNT];
    bool dml;
    char device[64];
    char model[96];
    float no_mem_embed[256];
    float pos[SAM_FEAT];     // the frame features' position encoding (the same for every frame)
    float mem_pos[SAM_MEM];  // the memories' (idem)
    bool have_pos, have_mem_pos;
};

static RotoSam* g_sam;

void roto_sam_dir(char* out, size_t cap) {
    const char* env = getenv("TLENDER_SAM2_DIR");
    if (env && env[0]) {
        snprintf(out, cap, "%s", env);
        return;
    }
    wchar_t w[1024];
    DWORD n = GetModuleFileNameW(NULL, w, 1024);
    if (n == 0 || n >= 1024) {
        snprintf(out, cap, "sam2");
        return;
    }
    while (n > 0 && w[n - 1] != L'\\' && w[n - 1] != L'/') n--;
    w[n] = 0;
    char dir[2048];
    WideCharToMultiByte(CP_UTF8, 0, w, -1, dir, (int)sizeof dir, NULL, NULL);
    snprintf(out, cap, "%ssam2", dir);
}

static bool file_exists(const char* dir, const char* name) {
    char p[2200];
    snprintf(p, sizeof p, "%s\\%s", dir, name);
    int64_t size = 0, mtime = 0;
    return tl_file_info(p, &size, &mtime);
}

bool roto_sam_available(char* why, size_t cap) {
    char dir[2048];
    roto_sam_dir(dir, sizeof dir);
    const char* need[] = { k_files[0], k_files[1], k_files[2], k_files[3], k_files[4], k_files[5], "sam2_consts.bin" };
    for (size_t i = 0; i < sizeof need / sizeof need[0]; i++)
        if (!file_exists(dir, need[i])) {
            if (why) snprintf(why, cap, TR("SAM 2 não instalado: falta %s em %s (rode tools/fetch_sam2.ps1)."), need[i], dir);
            return false;
        }
    return nn_runtime_available(why, cap);
}

static void sam_free(RotoSam* s) {
    if (!s) return;
    for (int i = 0; i < M_COUNT; i++) nn_close(s->sess[i]);
    free(s);
}

static RotoSam* sam_open(char* err, size_t cap) {
    char dir[2048];
    roto_sam_dir(dir, sizeof dir);
    if (!roto_sam_available(err, cap)) return NULL;
    RotoSam* s = calloc(1, sizeof *s);
    if (!s) return NULL;
    char p[2200];
    const char* cpu_only = getenv("TLENDER_SAM2_CPU");
    bool want_dml = !(cpu_only && cpu_only[0] == '1');
    bool ok = true;
    for (int pass = 0; pass < 2; pass++) { // DirectML for all the models first; all on the CPU when one does not start
        bool dml = want_dml && pass == 0;
        if (pass == 1 && !want_dml) break;
        bool all = true;
        for (int i = 0; i < M_COUNT && all; i++) {
            snprintf(p, sizeof p, "%s\\%s", dir, k_files[i]);
            s->sess[i] = nn_open_file(p, dml ? NN_DEVICE_GPU : NN_DEVICE_CPU, 0, err, cap);
            all = s->sess[i] != NULL;
        }
        if (all) {
            s->dml = nn_device(s->sess[0]) == NN_DEVICE_GPU;
            ok = true;
            break;
        }
        for (int i = 0; i < M_COUNT; i++) nn_close(s->sess[i]), s->sess[i] = NULL;
        ok = false;
        if (!dml) break;
    }
    if (ok) { // the no-memory embedding
        snprintf(p, sizeof p, "%s\\sam2_consts.bin", dir);
        FILE* f = tl_fopen(p, "rb");
        char tag[8];
        uint32_t n = 0;
        ok = f && fread(tag, 1, 8, f) == 8 && memcmp(tag, "TLSAM2C1", 8) == 0 && fread(&n, 4, 1, f) == 1 && n == 256 &&
             fread(s->no_mem_embed, sizeof(float), 256, f) == 256;
        if (f) fclose(f);
        if (!ok) snprintf(err, cap, "%s", TR("sam2_consts.bin inválido."));
    }
    if (!ok) {
        sam_free(s);
        return NULL;
    }
    snprintf(s->device, sizeof s->device, "%s", s->dml ? "DirectML (GPU)" : "CPU");
    snprintf(s->model, sizeof s->model, "SAM 2.1");
    snprintf(p, sizeof p, "%s\\sam2_model.txt", dir);
    FILE* f = tl_fopen(p, "rb");
    if (f) {
        size_t n = fread(s->model, 1, sizeof s->model - 1, f);
        s->model[n] = 0;
        for (size_t i = 0; i < n; i++)
            if (s->model[i] == '\r' || s->model[i] == '\n') s->model[i] = 0;
        fclose(f);
    }
    return s;
}

RotoSam* roto_sam_get(char* err, size_t cap) {
    if (!g_sam) g_sam = sam_open(err, cap);
    return g_sam;
}

static void emb_clear(void);

void roto_sam_release_all(void) {
    emb_clear();
    sam_free(g_sam);
    g_sam = NULL;
}

const char* roto_sam_device(const RotoSam* s) { return s ? s->device : ""; }
const char* roto_sam_model(const RotoSam* s) { return s ? s->model : ""; }
const RotoSam* roto_sam_loaded(void) { return g_sam; }

// --- Running a model ------------------------------------------------------------------------------------------------------

typedef struct In {
    const char* name;
    const void* data;
    int64_t shape[4];
    int nd;
    bool i64;
} In;

// Runs model m: the outputs copied into out[i] (sizes outn[i] floats; NULL skips).
static bool run(RotoSam* s, int m, const In* in, int nin, const char* const* onames, float* const* out, const size_t* outn,
                int nout, char* err, size_t cap) {
    NnTensor t[8];
    NnOutput o[8];
    if (nin > 8 || nout > 8) return false;
    for (int i = 0; i < nin; i++) {
        memset(&t[i], 0, sizeof t[i]);
        t[i].name = in[i].name, t[i].data = in[i].data, t[i].nd = in[i].nd, t[i].type = in[i].i64 ? NN_I64 : NN_F32;
        for (int d = 0; d < in[i].nd; d++) t[i].shape[d] = in[i].shape[d];
    }
    for (int i = 0; i < nout; i++) {
        memset(&o[i], 0, sizeof o[i]);
        o[i].name = onames[i], o[i].data = out[i], o[i].count = out[i] ? outn[i] : 0;
    }
    return nn_run(s->sess[m], t, nin, o, nout, err, cap);
}

// --- A frame's features -------------------------------------------------------------------------------------------------------

typedef struct Entry {
    int frame;
    bool cond, used;
    float* mem; // NULL once out of the memory window
    float ptr[256];
    float score;
} Entry;

struct RotoSamVideo {
    RotoSam* s;
    int w, h, num_frames;
    bool reverse;
    Entry* ent;
    int count, cap;
    float *img, *feat, *hr0, *hr1, *pix, *mask_out; // working buffers
    double t[5];
};

RotoSamVideo* roto_sam_video_begin(RotoSam* s, int w, int h, int num_frames, bool reverse) {
    if (!s) return NULL;
    RotoSamVideo* v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->s = s, v->w = w, v->h = h, v->num_frames = num_frames > 1 ? num_frames : 2, v->reverse = reverse;
    v->img = malloc(sizeof(float) * 3 * SAM_S * SAM_S);
    v->feat = malloc(sizeof(float) * SAM_FEAT);
    v->hr0 = malloc(sizeof(float) * SAM_HR0);
    v->hr1 = malloc(sizeof(float) * SAM_HR1);
    v->pix = malloc(sizeof(float) * SAM_FEAT);
    v->mask_out = malloc(sizeof(float) * 3 * SAM_L * SAM_L);
    if (!v->img || !v->feat || !v->hr0 || !v->hr1 || !v->pix || !v->mask_out) {
        roto_sam_video_end(v);
        return NULL;
    }
    return v;
}

void roto_sam_video_end(RotoSamVideo* v) {
    if (!v) return;
    for (int i = 0; i < v->count; i++) free(v->ent[i].mem);
    free(v->ent);
    free(v->img), free(v->feat), free(v->hr0), free(v->hr1), free(v->pix), free(v->mask_out);
    free(v);
}

void roto_sam_video_times(const RotoSamVideo* v, double t[5]) {
    for (int i = 0; i < 5; i++) t[i] = v ? v->t[i] : 0.0;
}

static Entry* entry_at(RotoSamVideo* v, int frame) {
    for (int i = 0; i < v->count; i++)
        if (v->ent[i].frame == frame) return &v->ent[i];
    return NULL;
}

static Entry* entry_new(RotoSamVideo* v, int frame) {
    Entry* e = entry_at(v, frame);
    if (e) {
        free(e->mem);
        memset(e, 0, sizeof *e);
        e->frame = frame;
        return e;
    }
    if (v->count == v->cap) {
        int nc = v->cap ? v->cap * 2 : 64;
        Entry* ne = realloc(v->ent, sizeof(Entry) * (size_t)nc);
        if (!ne) return NULL;
        v->ent = ne, v->cap = nc;
    }
    e = &v->ent[v->count++];
    memset(e, 0, sizeof *e);
    e->frame = frame;
    return e;
}

// The embedding cache (26/11/2026, the pin without the encoder): the encoder's outputs of the last frames prompted, by a
// fingerprint of the image, so a new pin on the same frame runs only the decoder (~20 ms instead of the preprocessing
// and the encoder, ~150-250 ms). Only the conditioning frames go in (a tracked frame is seen once). Used by whoever
// runs SAM (one job at a time, like the sessions).
#define EMB_CACHE 2
typedef struct EmbCache {
    uint64_t key, stamp;
    float *feat, *hr0, *hr1;
} EmbCache;
static EmbCache g_emb[EMB_CACHE];
static uint64_t g_emb_stamp;
static int g_emb_hits, g_emb_misses;

static void emb_clear(void) {
    for (int i = 0; i < EMB_CACHE; i++) {
        free(g_emb[i].feat), free(g_emb[i].hr0), free(g_emb[i].hr1);
        memset(&g_emb[i], 0, sizeof g_emb[i]);
    }
}

// Every float of the image and its size (a frame of the same clip differs in thousands of pixels; ~3 ms at 1080p).
static uint64_t img_key(const RotoRGB* img) {
    uint64_t h = 1469598103934665603ull ^ ((uint64_t)(uint32_t)img->w << 32 | (uint32_t)img->h);
    const uint32_t* p = (const uint32_t*)img->p;
    size_t n = (size_t)img->w * img->h * 3;
    uint64_t a = h, b = h * 0x9E3779B97F4A7C15ull;
    size_t i = 0;
    for (; i + 1 < n; i += 2) {
        a = (a ^ p[i]) * 0x100000001B3ull;
        b = (b ^ p[i + 1]) * 0x100000001B3ull;
    }
    if (i < n) a = (a ^ p[i]) * 0x100000001B3ull;
    h = a ^ (b >> 1) ^ (b << 63);
    return h ? h : 1;
}

void roto_sam_embed_clear(void) { emb_clear(); }

void roto_sam_embed_stats(int* hits, int* misses, bool reset) {
    if (hits) *hits = g_emb_hits;
    if (misses) *misses = g_emb_misses;
    if (reset) g_emb_hits = g_emb_misses = 0;
}

static bool encode_run(RotoSamVideo* v, const RotoRGB* img, char* err, size_t cap);

// cache: look the frame up (and keep it): the conditioning frames.
static bool encode(RotoSamVideo* v, const RotoRGB* img, bool cache, char* err, size_t cap) {
    if (!cache) return encode_run(v, img, err, cap);
    uint64_t key = img_key(img);
    for (int i = 0; i < EMB_CACHE; i++)
        if (g_emb[i].key == key && g_emb[i].feat && v->s->have_pos) {
            memcpy(v->feat, g_emb[i].feat, sizeof(float) * SAM_FEAT);
            memcpy(v->hr0, g_emb[i].hr0, sizeof(float) * SAM_HR0);
            memcpy(v->hr1, g_emb[i].hr1, sizeof(float) * SAM_HR1);
            g_emb[i].stamp = ++g_emb_stamp;
            g_emb_hits++;
            return true;
        }
    g_emb_misses++;
    if (!encode_run(v, img, err, cap)) return false;
    int slot = 0;
    for (int i = 1; i < EMB_CACHE; i++)
        if (g_emb[i].stamp < g_emb[slot].stamp) slot = i;
    EmbCache* e = &g_emb[slot];
    if (!e->feat) {
        e->feat = malloc(sizeof(float) * SAM_FEAT);
        e->hr0 = malloc(sizeof(float) * SAM_HR0);
        e->hr1 = malloc(sizeof(float) * SAM_HR1);
    }
    if (!e->feat || !e->hr0 || !e->hr1) { // no memory: no cache, the run itself is fine
        free(e->feat), free(e->hr0), free(e->hr1);
        memset(e, 0, sizeof *e);
        return true;
    }
    memcpy(e->feat, v->feat, sizeof(float) * SAM_FEAT);
    memcpy(e->hr0, v->hr0, sizeof(float) * SAM_HR0);
    memcpy(e->hr1, v->hr1, sizeof(float) * SAM_HR1);
    e->key = key, e->stamp = ++g_emb_stamp;
    return true;
}

static bool encode_run(RotoSamVideo* v, const RotoRGB* img, char* err, size_t cap) {
    RotoSam* s = v->s;
    double t0 = tl_time_seconds();
    roto_sam_preprocess(img, v->img);
    double t1 = tl_time_seconds();
    In in[1] = { { "image", v->img, { 1, 3, SAM_S, SAM_S }, 4, false } };
    const char* on[4] = { "feat", "pos", "hr0", "hr1" };
    float* out[4] = { v->feat, s->have_pos ? NULL : s->pos, v->hr0, v->hr1 };
    size_t outn[4] = { SAM_FEAT, SAM_FEAT, SAM_HR0, SAM_HR1 };
    bool ok = run(s, M_ENC, in, 1, on, out, outn, 4, err, cap);
    if (ok) s->have_pos = true;
    v->t[4] += t1 - t0, v->t[0] += tl_time_seconds() - t1;
    return ok;
}

// The decoder on v->pix with points (coords in the 1024 space, top first): the best mask's logits into `logits`, its
// object pointer into `ptr`, the score. multi: the 3 masks (the best by the predicted IoU), else the single one.
static bool decode(RotoSamVideo* v, const float* coords, const float* labels, int npts, const float* mask_in, bool multi,
                   float* logits, float* ptr, float* score, char* err, size_t cap) {
    RotoSam* s = v->s;
    double t0 = tl_time_seconds();
    static float zero_mask[SAM_L * SAM_L];
    float has = mask_in ? 1.0f : 0.0f;
    float c0[2] = { 0, 0 }, l0[1] = { -1.0f };
    if (npts == 0) coords = c0, labels = l0, npts = 1; // the official pads an empty prompt with one padding point
    In in[7] = { { "pix", v->pix, { 1, 256, 64, 64 }, 4, false },
                 { "hr0", v->hr0, { 1, 32, 256, 256 }, 4, false },
                 { "hr1", v->hr1, { 1, 64, 128, 128 }, 4, false },
                 { "coords", coords, { 1, npts, 2 }, 3, false },
                 { "labels", labels, { 1, npts }, 2, false },
                 { "mask_in", mask_in ? mask_in : zero_mask, { 1, 1, SAM_L, SAM_L }, 4, false },
                 { "has_mask", &has, { 1 }, 1, false } };
    int m = multi ? 3 : 1;
    float ious[3], ptrs[3 * 256], sc;
    const char* on[4] = { "masks", "ious", "ptrs", "score" };
    float* out[4] = { v->mask_out, ious, ptrs, &sc };
    size_t outn[4] = { (size_t)m * SAM_L * SAM_L, (size_t)m, (size_t)m * 256, 1 };
    bool ok = run(s, multi ? M_DEC_MULTI : M_DEC_SINGLE, in, 7, on, out, outn, 4, err, cap);
    if (ok) {
        int best = 0;
        for (int i = 1; i < m; i++)
            if (ious[i] > ious[best]) best = i;
        memcpy(logits, v->mask_out + (size_t)best * SAM_L * SAM_L, sizeof(float) * SAM_L * SAM_L);
        if (sc <= 0) // the object is not there: the official keeps no mask (NO_OBJ_SCORE)
            for (int i = 0; i < SAM_L * SAM_L; i++) logits[i] = NO_OBJ_SCORE;
        memcpy(ptr, ptrs + (size_t)best * 256, sizeof(float) * 256);
        *score = sc;
    }
    v->t[2] += tl_time_seconds() - t0;
    return ok;
}

// A frame's memory from its raw features and mask
static bool mem_encode(RotoSamVideo* v, const float* logits, float score, bool from_pts, Entry* e, char* err, size_t cap) {
    RotoSam* s = v->s;
    double t0 = tl_time_seconds();
    e->mem = malloc(sizeof(float) * SAM_MEM);
    if (!e->mem) return false;
    float fp = from_pts ? 1.0f : 0.0f;
    In in[4] = { { "pix", v->feat, { 1, 256, 64, 64 }, 4, false },
                 { "mask", logits, { 1, 1, SAM_L, SAM_L }, 4, false },
                 { "score", &score, { 1, 1 }, 2, false },
                 { "from_pts", &fp, { 1 }, 1, false } };
    const char* on[2] = { "mem", "mem_pos" };
    float* out[2] = { e->mem, s->have_mem_pos ? NULL : s->mem_pos };
    size_t outn[2] = { SAM_MEM, SAM_MEM };
    bool ok = run(s, M_MEM_ENC, in, 4, on, out, outn, 2, err, cap);
    if (ok) s->have_mem_pos = true;
    v->t[3] += tl_time_seconds() - t0;
    return ok;
}

// Frees the memories outside the window the next frames can use (the conditioning frames' stay)
static void prune(RotoSamVideo* v, int frame) {
    for (int i = 0; i < v->count; i++) {
        Entry* e = &v->ent[i];
        if (e->cond || !e->mem) continue;
        int d = v->reverse ? e->frame - frame : frame - e->frame;
        if (d >= NUM_MASKMEM - 1) {
            free(e->mem);
            e->mem = NULL;
        }
    }
}

static void pix_no_mem(RotoSamVideo* v) { // a conditioning frame: the features plus the no-memory embedding
    for (int c = 0; c < 256; c++) {
        float a = v->s->no_mem_embed[c];
        float* d = v->pix + (size_t)c * 4096;
        const float* f = v->feat + (size_t)c * 4096;
        for (int i = 0; i < 4096; i++) d[i] = f[i] + a;
    }
}

bool roto_sam_video_prompt(RotoSamVideo* v, int frame, const RotoRGB* img, const RotoSeedPx* seed, float* logits,
                           float* score, char* err, size_t cap) {
    if (!encode(v, img, true, err, cap)) return false;
    pix_no_mem(v);
    // points: the box's corners first (labels 2 and 3), then the clicks (a pin's center: SAM 2 tiny segments worse with
    // points spread over the pin's circle, measured on the key's scenes; the circle is kept by stamping it into the
    // mask and the trimap, roto_seed_apply_pins), in the 1024 space with y from the top
    int n = 0, maxp = 2 + (seed ? seed->count : 0);
    float* coords = malloc(sizeof(float) * 2 * (size_t)maxp);
    float* labels = malloc(sizeof(float) * (size_t)maxp);
    if (!coords || !labels) {
        free(coords), free(labels);
        return false;
    }
    float sx = (float)SAM_S / (float)v->w, sy = (float)SAM_S / (float)v->h;
    if (seed && seed->box[2] > seed->box[0] && seed->box[3] > seed->box[1]) {
        coords[0] = seed->box[0] * sx, coords[1] = ((float)v->h - seed->box[3]) * sy, labels[0] = 2;
        coords[2] = seed->box[2] * sx, coords[3] = ((float)v->h - seed->box[1]) * sy, labels[1] = 3;
        n = 2;
    }
    for (int k = 0; seed && k < seed->count; k++) {
        float cx = seed->pts[k][0] * sx, cy = ((float)v->h - seed->pts[k][1]) * sy;
        float lab = seed->pts[k][2] > 0.5f ? 1.0f : 0.0f;
        coords[n * 2] = cx, coords[n * 2 + 1] = cy;
        labels[n++] = lab;
    }
    if (n == 0) {
        free(coords), free(labels);
        snprintf(err, cap, "%s", TR("Marque o objeto neste quadro: arraste uma caixa em volta dele ou clique nele."));
        return false;
    }
    Entry* e = entry_new(v, frame);
    float sc = 0;
    // one click: the 3 masks (the best one); more points or a box: the single mask (with the stability fallback)
    bool ok = e && decode(v, coords, labels, n, NULL, n == 1, logits, e->ptr, &sc, err, cap);
    free(coords), free(labels);
    if (!ok) return false;
    roto_sam_fill_holes(logits, 8);
    e->cond = true, e->used = true, e->score = sc;
    // the memory of a clicked frame is the binary mask (binarize_mask_from_pts_for_mem_enc)
    if (!mem_encode(v, logits, sc, true, e, err, cap)) return false;
    *score = sc;
    return true;
}

bool roto_sam_video_mask(RotoSamVideo* v, int frame, const RotoRGB* img, const uint8_t* alpha, char* err, size_t cap) {
    if (!encode(v, img, true, err, cap)) return false;
    // the mask at 1024 x 1024 (bilinear of the 0/1 mask, threshold 0.5), top first
    float* big = malloc(sizeof(float) * SAM_S * SAM_S);
    float* low = malloc(sizeof(float) * SAM_L * SAM_L);
    float* down = malloc(sizeof(float) * SAM_L * SAM_L);
    bool ok = big && low && down;
    int any = 0;
    for (int y = 0; ok && y < SAM_S; y++) {
        float fy = ((float)y + 0.5f) * (float)v->h / (float)SAM_S - 0.5f;
        if (fy < 0) fy = 0;
        int y0 = (int)fy, y1 = y0 + 1 < v->h ? y0 + 1 : v->h - 1;
        float ty = fy - (float)y0;
        for (int x = 0; x < SAM_S; x++) {
            float fx = ((float)x + 0.5f) * (float)v->w / (float)SAM_S - 0.5f;
            if (fx < 0) fx = 0;
            int x0 = (int)fx, x1 = x0 + 1 < v->w ? x0 + 1 : v->w - 1;
            float tx = fx - (float)x0;
#define AV(xx, yy) (alpha[(size_t)(v->h - 1 - (yy)) * v->w + (xx)] >= 128 ? 1.0f : 0.0f)
            float a = (AV(x0, y0) * (1 - tx) + AV(x1, y0) * tx) * (1 - ty) + (AV(x0, y1) * (1 - tx) + AV(x1, y1) * tx) * ty;
#undef AV
            big[(size_t)y * SAM_S + x] = a >= 0.5f ? 1.0f : 0.0f;
            any += a >= 0.5f;
        }
    }
    if (ok && !any) {
        snprintf(err, cap, "%s", TR("A máscara deste quadro está vazia."));
        ok = false;
    }
    if (ok) { // the official's logits from the mask (+-10), averaged down to 256
        for (int y = 0; y < SAM_L; y++)
            for (int x = 0; x < SAM_L; x++) {
                float sum = 0;
                for (int j = 0; j < 4; j++)
                    for (int i = 0; i < 4; i++) sum += big[(size_t)(y * 4 + j) * SAM_S + x * 4 + i];
                low[y * SAM_L + x] = sum / 16.0f * 20.0f - 10.0f;
            }
        // the object pointer: the decoder on the raw features with the mask (downsampled by the model's conv)
        In in[1] = { { "mask", big, { 1, 1, SAM_S, SAM_S }, 4, false } };
        const char* on[1] = { "out" };
        float* out[1] = { down };
        size_t outn[1] = { SAM_L * SAM_L };
        ok = run(v->s, M_MASK_DOWN, in, 1, on, out, outn, 1, err, cap);
    }
    Entry* e = ok ? entry_new(v, frame) : NULL;
    if (e) {
        memcpy(v->pix, v->feat, sizeof(float) * SAM_FEAT);
        float sc;
        float* lg = malloc(sizeof(float) * SAM_L * SAM_L);
        ok = lg && decode(v, NULL, NULL, 0, down, false, lg, e->ptr, &sc, err, cap);
        free(lg);
        if (ok) {
            e->cond = true, e->used = true, e->score = 10.0f;
            ok = mem_encode(v, low, 10.0f, true, e, err, cap);
        }
    } else if (ok) {
        ok = false;
    }
    free(big), free(low), free(down);
    return ok;
}

bool roto_sam_video_track(RotoSamVideo* v, int frame, const RotoRGB* img, float* logits, float* score, char* err,
                          size_t cap) {
    RotoSam* s = v->s;
    int dir = v->reverse ? -1 : 1;
    // the memories: the conditioning frames (temporal index 6) and the 6 previous frames (t_pos 1..6: index 6 - t_pos)
    int nm = 0;
    int idx[64];
    int64_t tidx[64];
    for (int i = 0; i < v->count && nm < 64; i++)
        if (v->ent[i].cond && v->ent[i].mem) idx[nm] = i, tidx[nm] = NUM_MASKMEM - 1, nm++;
    for (int t_pos = 1; t_pos < NUM_MASKMEM && nm < 64; t_pos++) {
        int t_rel = NUM_MASKMEM - t_pos;
        Entry* e = entry_at(v, frame - dir * t_rel);
        if (!e || e->cond || !e->mem) continue;
        idx[nm] = (int)(e - v->ent), tidx[nm] = NUM_MASKMEM - t_pos - 1, nm++;
    }
    if (nm == 0) {
        snprintf(err, cap, "%s", TR("Nenhum quadro marcado antes deste para seguir o objeto."));
        return false;
    }
    // the object pointers: the conditioning frames in the past (signed distance), then up to 15 previous frames
    int max_ptrs = v->num_frames < MAX_PTRS ? v->num_frames : MAX_PTRS;
    float t_diff_max = (float)(max_ptrs - 1);
    float ptrs[MAX_PTRS * 2 * 256], ptr_t[MAX_PTRS * 2];
    int np = 0;
    for (int i = 0; i < v->count && np < MAX_PTRS * 2 - MAX_PTRS; i++) {
        Entry* e = &v->ent[i];
        if (!e->cond || !e->used) continue;
        if (v->reverse ? e->frame < frame : e->frame > frame) continue;
        memcpy(ptrs + (size_t)np * 256, e->ptr, sizeof(float) * 256);
        ptr_t[np++] = (float)((frame - e->frame) * dir) / t_diff_max;
    }
    for (int td = 1; td < max_ptrs; td++) {
        int t = frame - dir * td;
        Entry* e = entry_at(v, t);
        if (!e) {
            // the official stops at the clip's ends; inside, a missing frame is skipped
            continue;
        }
        if (e->cond || !e->used) continue;
        memcpy(ptrs + (size_t)np * 256, e->ptr, sizeof(float) * 256);
        ptr_t[np++] = (float)td / t_diff_max;
    }
    if (!encode(v, img, false, err, cap)) return false;
    double t0 = tl_time_seconds();
    float* mem = malloc(sizeof(float) * (size_t)SAM_MEM * nm);
    float* mpos = malloc(sizeof(float) * (size_t)SAM_MEM * nm);
    bool ok = mem && mpos;
    for (int i = 0; ok && i < nm; i++) {
        memcpy(mem + (size_t)i * SAM_MEM, v->ent[idx[i]].mem, sizeof(float) * SAM_MEM);
        memcpy(mpos + (size_t)i * SAM_MEM, s->mem_pos, sizeof(float) * SAM_MEM);
    }
    if (ok) {
        In in[7] = { { "feat", v->feat, { 1, 256, 64, 64 }, 4, false },
                     { "pos", s->pos, { 1, 256, 64, 64 }, 4, false },
                     { "mem", mem, { nm, 64, 64, 64 }, 4, false },
                     { "mem_pos", mpos, { nm, 64, 64, 64 }, 4, false },
                     { "mem_tidx", tidx, { nm }, 1, true },
                     { "ptr", ptrs, { np, 256 }, 2, false },
                     { "ptr_t", ptr_t, { np }, 1, false } };
        const char* on[1] = { "pix" };
        float* out[1] = { v->pix };
        size_t outn[1] = { SAM_FEAT };
        ok = run(s, M_MEM_ATTN, in, 7, on, out, outn, 1, err, cap);
    }
    free(mem), free(mpos);
    v->t[1] += tl_time_seconds() - t0;
    if (!ok) return false;
    Entry* e = entry_new(v, frame);
    float sc = 0;
    // tracking: no points, the 3 masks (multimask_output_for_tracking), the best one
    if (!e || !decode(v, NULL, NULL, 0, NULL, true, logits, e->ptr, &sc, err, cap)) return false;
    e->used = true, e->score = sc;
    // the memory from the mask before the post-processing (the official encodes inside track_step)
    if (!mem_encode(v, logits, sc, false, e, err, cap)) return false;
    roto_sam_fill_holes(logits, 8);
    prune(v, frame);
    *score = sc;
    return true;
}

#else // not Windows: no runtime

struct RotoSam { int unused; };
void roto_sam_dir(char* out, size_t cap) { snprintf(out, cap, "sam2"); }
bool roto_sam_available(char* why, size_t cap) {
    if (why) snprintf(why, cap, "%s", TR("SAM 2 só está disponível no Windows."));
    return false;
}
RotoSam* roto_sam_get(char* err, size_t cap) { return roto_sam_available(err, cap) ? NULL : NULL; }
void roto_sam_release_all(void) {}
const char* roto_sam_device(const RotoSam* s) { (void)s; return ""; }
const char* roto_sam_model(const RotoSam* s) { (void)s; return ""; }
const RotoSam* roto_sam_loaded(void) { return NULL; }
RotoSamVideo* roto_sam_video_begin(RotoSam* s, int w, int h, int n, bool r) { (void)s, (void)w, (void)h, (void)n, (void)r; return NULL; }
void roto_sam_video_end(RotoSamVideo* v) { (void)v; }
bool roto_sam_video_prompt(RotoSamVideo* v, int f, const RotoRGB* i, const RotoSeedPx* s, float* l, float* sc, char* e, size_t c) { (void)v, (void)f, (void)i, (void)s, (void)l, (void)sc, (void)e, (void)c; return false; }
bool roto_sam_video_mask(RotoSamVideo* v, int f, const RotoRGB* i, const uint8_t* a, char* e, size_t c) { (void)v, (void)f, (void)i, (void)a, (void)e, (void)c; return false; }
bool roto_sam_video_track(RotoSamVideo* v, int f, const RotoRGB* i, float* l, float* sc, char* e, size_t c) { (void)v, (void)f, (void)i, (void)l, (void)sc, (void)e, (void)c; return false; }
void roto_sam_video_times(const RotoSamVideo* v, double t[5]) { (void)v; for (int i = 0; i < 5; i++) t[i] = 0; }
void roto_sam_embed_stats(int* hits, int* misses, bool reset) { (void)reset; if (hits) *hits = 0; if (misses) *misses = 0; }
void roto_sam_embed_clear(void) {}
#endif

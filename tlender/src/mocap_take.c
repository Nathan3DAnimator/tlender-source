// Mocap by video, MC1: the take, its sources and results, the .tlmocap file and the scene's list (mocap_take.h).
#include "mocap_take.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "i18n.h"
#include "platform.h"
#include "video_in.h"

static void set_err(char* err, size_t cap, const char* fmt, const char* arg) {
    if (!err || !cap) return;
    snprintf(err, cap, TR(fmt), arg ? arg : "");
}

static void copy_str(char* dst, size_t cap, const char* src) {
    if (!cap) return;
    snprintf(dst, cap, "%s", src ? src : "");
}

const char* mocap_source_kind_id(int kind) {
    static const char* const ids[MOCAP_SRC_KIND_COUNT] = { "file", "webcam", "phone" };
    return kind >= 0 && kind < MOCAP_SRC_KIND_COUNT ? ids[kind] : "file";
}
const char* mocap_source_kind_label(int kind) {
    static const char* const names[MOCAP_SRC_KIND_COUNT] = { N_("Arquivo de vídeo"), N_("Webcam"), N_("Celular") };
    return kind >= 0 && kind < MOCAP_SRC_KIND_COUNT ? names[kind] : names[0];
}
const char* mocap_role_label(int role) {
    static const char* const names[MOCAP_ROLE_COUNT] = { N_("Corpo"), N_("Rosto"), N_("Os dois") };
    return role >= 0 && role < MOCAP_ROLE_COUNT ? names[role] : names[0];
}
const char* mocap_sync_method_label(int m) {
    static const char* const names[MOCAP_SYNC_METHOD_COUNT] = { N_("Sem sincronia"), N_("Relógio comum"), N_("Som"),
                                                                N_("Imagem"), N_("Movimento"), N_("Manual") };
    return m >= 0 && m < MOCAP_SYNC_METHOD_COUNT ? names[m] : names[0];
}

// --- Sources -------------------------------------------------------------------------------------------------------

void mocap_source_init(MocapSource* s) {
    memset(s, 0, sizeof *s);
    s->sync_scale = 1.0;
    s->role = MOCAP_ROLE_BODY;
}

void mocap_source_free(MocapSource* s) {
    free(s->frame_time);
    s->frame_time = NULL;
    s->frame_count = 0;
}

bool mocap_source_set_times(MocapSource* s, const double* t, int count) {
    if (count < 0) return false;
    for (int i = 1; i < count; i++)
        if (!(t[i] >= t[i - 1])) return false; // also NaN
    double* copy = NULL;
    if (count) {
        copy = malloc((size_t)count * sizeof *copy);
        if (!copy) return false;
        memcpy(copy, t, (size_t)count * sizeof *copy);
    }
    free(s->frame_time);
    s->frame_time = copy;
    s->frame_count = count;
    return true;
}

bool mocap_source_copy(MocapSource* dst, const MocapSource* src) {
    *dst = *src;
    dst->frame_time = NULL;
    dst->frame_count = 0;
    return mocap_source_set_times(dst, src->frame_time, src->frame_count);
}

static const char* base_name(const char* path) {
    const char* b = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

bool mocap_source_from_video(MocapSource* s, const char* path, char* err, size_t err_cap) {
    if (!path || !path[0]) {
        set_err(err, err_cap, N_("Nenhum arquivo de vídeo."), NULL);
        return false;
    }
    const VideoInfo* info = video_info(path, VIDEO_MOVIE);
    if (!info || info->kind != VIDEO_MOVIE) {
        if (err && err_cap) snprintf(err, err_cap, "%s", info && info->error[0] ? info->error : TR("Vídeo ilegível."));
        return false;
    }
    int n = info->frame_count;
    double* t = malloc((size_t)(n > 0 ? n : 1) * sizeof *t);
    if (!t) {
        set_err(err, err_cap, N_("Memória insuficiente."), NULL);
        return false;
    }
    double fps = info->fps > 0.0 ? info->fps : 30.0;
    for (int i = 0; i < n; i++) {
        double sec = video_in_frame_seconds(path, VIDEO_MOVIE, i + 1);
        if (sec < 0.0) sec = i / fps;
        if (i > 0 && sec < t[i - 1]) sec = t[i - 1]; // a file's table that goes back (B-frames reordered badly)
        t[i] = sec;
    }
    MocapSource fresh;
    mocap_source_init(&fresh);
    fresh.kind = MOCAP_SRC_FILE;
    copy_str(fresh.path, sizeof fresh.path, path);
    copy_str(fresh.name, sizeof fresh.name, base_name(path));
    fresh.width = info->width;
    fresh.height = info->height;
    fresh.fps_nominal = fps;
    bool ok = mocap_source_set_times(&fresh, t, n);
    free(t);
    if (!ok) {
        set_err(err, err_cap, N_("Memória insuficiente."), NULL);
        return false;
    }
    mocap_source_free(s);
    *s = fresh;
    return true;
}

double mocap_source_take_time(const MocapSource* s, int frame) {
    if (s->frame_count <= 0) return s->sync_offset;
    if (frame < 0) frame = 0;
    if (frame >= s->frame_count) frame = s->frame_count - 1;
    return s->sync_offset + s->sync_scale * s->frame_time[frame];
}

double mocap_source_local_time(const MocapSource* s, double take_time) {
    double scale = s->sync_scale != 0.0 ? s->sync_scale : 1.0;
    return (take_time - s->sync_offset) / scale;
}

int mocap_source_frame_at(const MocapSource* s, double take_time) {
    int n = s->frame_count;
    if (n <= 0) return -1;
    double local = mocap_source_local_time(s, take_time);
    // a hair of tolerance: a take time computed from the frame's own time must land on that frame
    double eps = 1e-9 * (fabs(local) + 1.0);
    if (local + eps < s->frame_time[0]) return -1;
    int lo = 0, hi = n - 1;
    while (lo < hi) { // the last frame with time <= local
        int mid = lo + (hi - lo + 1) / 2;
        if (s->frame_time[mid] <= local + eps) lo = mid;
        else hi = mid - 1;
    }
    return lo;
}

int mocap_source_frame_nearest(const MocapSource* s, double take_time) {
    int n = s->frame_count;
    if (n <= 0) return -1;
    int f = mocap_source_frame_at(s, take_time);
    if (f < 0) return 0;
    if (f + 1 < n) {
        double local = mocap_source_local_time(s, take_time);
        if (s->frame_time[f + 1] - local < local - s->frame_time[f]) return f + 1;
    }
    return f;
}

double mocap_source_measured_fps(const MocapSource* s) {
    if (s->frame_count < 2) return s->fps_nominal;
    double span = s->frame_time[s->frame_count - 1] - s->frame_time[0];
    return span > 0.0 ? (s->frame_count - 1) / span : s->fps_nominal;
}

static int cmp_double(const void* a, const void* b) {
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y;
}

bool mocap_source_variable_rate(const MocapSource* s) {
    int n = s->frame_count - 1;
    if (n < 2) return false;
    double* gap = malloc((size_t)n * sizeof *gap);
    if (!gap) return false;
    for (int i = 0; i < n; i++) gap[i] = s->frame_time[i + 1] - s->frame_time[i];
    qsort(gap, (size_t)n, sizeof *gap, cmp_double);
    double med = gap[n / 2];
    bool var = med <= 0.0 || gap[0] < med * 0.75 || gap[n - 1] > med * 1.25;
    free(gap);
    return var;
}

void mocap_source_take_span(const MocapSource* s, double* start, double* end) {
    double a = mocap_source_take_time(s, 0), b = mocap_source_take_time(s, s->frame_count - 1);
    if (s->frame_count > 0) { // the last frame lasts one frame
        double fps = mocap_source_measured_fps(s);
        if (fps > 0.0) b += s->sync_scale / fps;
    }
    if (start) *start = a < b ? a : b;
    if (end) *end = a < b ? b : a;
}

// --- The take ------------------------------------------------------------------------------------------------------

void mocap_take_init(MocapTake* k) {
    memset(k, 0, sizeof *k);
    k->fps = 30.0;
    k->created = (double)time(NULL);
    copy_str(k->name, sizeof k->name, "Take");
}

static void track_free(MocapTrack* t) {
    free(t->data);
    t->data = NULL;
}

void mocap_take_free(MocapTake* k) {
    for (int i = 0; i < k->source_count; i++) mocap_source_free(&k->sources[i]);
    for (int i = 0; i < k->track_count; i++) track_free(&k->tracks[i]);
    free(k->tracks);
    for (int i = 0; i < k->extra_count; i++) free(k->extra[i].data);
    free(k->extra);
    memset(k, 0, sizeof *k);
}

static size_t track_floats(const MocapTrack* t) {
    return (size_t)t->frame_count * (size_t)t->point_count * (size_t)t->channels;
}

bool mocap_take_copy(MocapTake* dst, const MocapTake* src) {
    *dst = *src;
    dst->source_count = 0;
    dst->tracks = NULL;
    dst->track_count = dst->track_cap = 0;
    dst->extra = NULL;
    dst->extra_count = 0;
    for (int i = 0; i < src->source_count; i++) {
        if (!mocap_source_copy(&dst->sources[i], &src->sources[i])) goto fail;
        dst->source_count = i + 1;
    }
    if (src->track_count) {
        dst->tracks = calloc((size_t)src->track_count, sizeof *dst->tracks);
        if (!dst->tracks) goto fail;
        dst->track_cap = src->track_count;
        for (int i = 0; i < src->track_count; i++) {
            dst->tracks[i] = src->tracks[i];
            size_t n = track_floats(&src->tracks[i]);
            dst->tracks[i].data = malloc((n ? n : 1) * sizeof(float));
            if (!dst->tracks[i].data) goto fail;
            if (n) memcpy(dst->tracks[i].data, src->tracks[i].data, n * sizeof(float));
            dst->track_count = i + 1;
        }
    }
    if (src->extra_count) {
        dst->extra = calloc((size_t)src->extra_count, sizeof *dst->extra);
        if (!dst->extra) goto fail;
        for (int i = 0; i < src->extra_count; i++) {
            dst->extra[i] = src->extra[i];
            dst->extra[i].data = malloc(src->extra[i].size ? (size_t)src->extra[i].size : 1);
            if (!dst->extra[i].data) goto fail;
            if (src->extra[i].size) memcpy(dst->extra[i].data, src->extra[i].data, (size_t)src->extra[i].size);
            dst->extra_count = i + 1;
        }
    }
    return true;
fail:
    mocap_take_free(dst);
    return false;
}

int mocap_take_add_source(MocapTake* k, const MocapSource* s) {
    if (k->source_count >= MOCAP_MAX_SOURCES) return -1;
    MocapSource* d = &k->sources[k->source_count];
    if (!mocap_source_copy(d, s)) {
        mocap_source_init(d);
        return -1;
    }
    return k->source_count++;
}

void mocap_take_remove_source(MocapTake* k, int index) {
    if (index < 0 || index >= k->source_count) return;
    for (int i = k->track_count - 1; i >= 0; i--) {
        if (k->tracks[i].source == index) mocap_take_remove_track(k, i);
    }
    for (int i = 0; i < k->track_count; i++)
        if (k->tracks[i].source > index) k->tracks[i].source--;
    mocap_source_free(&k->sources[index]);
    memmove(&k->sources[index], &k->sources[index + 1], (size_t)(k->source_count - index - 1) * sizeof *k->sources);
    k->source_count--;
    mocap_source_init(&k->sources[k->source_count]);
}

void mocap_take_update_duration(MocapTake* k) {
    double lo = 0.0, hi = 0.0;
    bool any = false;
    for (int i = 0; i < k->source_count; i++) {
        if (k->sources[i].frame_count <= 0) continue;
        double a, b;
        mocap_source_take_span(&k->sources[i], &a, &b);
        if (!any || a < lo) lo = a;
        if (!any || b > hi) hi = b;
        any = true;
    }
    if (lo > 0.0) lo = 0.0;
    k->duration = any ? hi - lo : 0.0;
}

int mocap_take_find_track(const MocapTake* k, const char* name, int source) {
    for (int i = 0; i < k->track_count; i++)
        if (k->tracks[i].source == source && strcmp(k->tracks[i].name, name) == 0) return i;
    return -1;
}

int mocap_take_add_track(MocapTake* k, const char* name, int kind, int source, int frame_count, int point_count,
                         int channels) {
    if (frame_count < 0 || point_count < 0 || channels < 1 || kind < 0 || kind >= MOCAP_TRACK_KIND_COUNT) return -1;
    size_t n = (size_t)frame_count * (size_t)point_count * (size_t)channels;
    float* data = calloc(n ? n : 1, sizeof(float));
    if (!data) return -1;
    int at = mocap_take_find_track(k, name, source);
    if (at < 0) {
        if (k->track_count == k->track_cap) {
            int cap = k->track_cap ? k->track_cap * 2 : 8;
            MocapTrack* grown = realloc(k->tracks, (size_t)cap * sizeof *grown);
            if (!grown) {
                free(data);
                return -1;
            }
            k->tracks = grown;
            k->track_cap = cap;
        }
        at = k->track_count++;
    } else {
        track_free(&k->tracks[at]);
    }
    MocapTrack* t = &k->tracks[at];
    memset(t, 0, sizeof *t);
    copy_str(t->name, sizeof t->name, name);
    t->kind = kind;
    t->source = source;
    t->frame_count = frame_count;
    t->point_count = point_count;
    t->channels = channels;
    t->data = data;
    return at;
}

void mocap_take_remove_track(MocapTake* k, int index) {
    if (index < 0 || index >= k->track_count) return;
    track_free(&k->tracks[index]);
    memmove(&k->tracks[index], &k->tracks[index + 1], (size_t)(k->track_count - index - 1) * sizeof *k->tracks);
    k->track_count--;
}

float* mocap_track_at(MocapTrack* t, int frame, int point) {
    if (!t || !t->data || frame < 0 || frame >= t->frame_count || point < 0 || point >= t->point_count) return NULL;
    return t->data + ((size_t)frame * (size_t)t->point_count + (size_t)point) * (size_t)t->channels;
}

// --- Paths ---------------------------------------------------------------------------------------------------------

static bool is_sep(char c) { return c == '/' || c == '\\'; }

static bool path_is_absolute(const char* p) {
    if (!p || !p[0]) return false;
    if (is_sep(p[0])) return true;
    return ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':';
}

static char fold(char c) {
    if (c == '\\') return '/';
#ifdef _WIN32
    if (c >= 'A' && c <= 'Z') return (char)(c - 'A' + 'a'); // Windows' paths ignore case
#endif
    return c;
}

void mocap_path_dir(const char* path, char* out, size_t cap) {
    if (!cap) return;
    const char* b = base_name(path ? path : "");
    size_t n = (size_t)(b - (path ? path : ""));
    while (n > 1 && is_sep(path[n - 1]) && !(n == 3 && path[1] == ':')) n--; // keep "C:\" and "/"
    if (n >= cap) n = cap - 1;
    if (n) memcpy(out, path, n);
    out[n] = 0;
}

void mocap_path_relative(const char* path, const char* base_dir, char* out, size_t cap) {
    size_t bl = base_dir ? strlen(base_dir) : 0;
    while (bl > 0 && is_sep(base_dir[bl - 1])) bl--;
    if (bl > 0 && strlen(path) > bl + 1 && is_sep(path[bl])) {
        bool same = true;
        for (size_t i = 0; i < bl && same; i++) same = fold(path[i]) == fold(base_dir[i]);
        if (same) {
            copy_str(out, cap, path + bl + 1);
            return;
        }
    }
    copy_str(out, cap, path);
}

void mocap_path_resolve(const char* path, const char* base_dir, char* out, size_t cap) {
    if (!path || !path[0] || path_is_absolute(path) || !base_dir || !base_dir[0]) {
        copy_str(out, cap, path);
        return;
    }
    size_t bl = strlen(base_dir);
    bool sep = is_sep(base_dir[bl - 1]);
    // the separator the paths already use (the joined path comes out as it went in), else the system's
    const char* join = strchr(base_dir, '\\') ? "\\" : strchr(base_dir, '/') || strchr(path, '/') ? "/" : NULL;
#ifdef _WIN32
    if (!join) join = "\\";
#else
    if (!join) join = "/";
#endif
    snprintf(out, cap, "%s%s%s", base_dir, sep ? "" : join, path);
}

void mocap_take_media_dir(const char* take_path, char* out, size_t cap) {
    char stem[1024];
    copy_str(stem, sizeof stem, take_path);
    size_t n = strlen(stem), el = strlen(MOCAP_TAKE_EXT);
    if (n > el && strcmp(stem + n - el, MOCAP_TAKE_EXT) == 0) stem[n - el] = 0;
    snprintf(out, cap, "%s_fontes", stem);
}

// --- The .tlmocap file ---------------------------------------------------------------------------------------------
// "TLMOCAP\0", u32 file version, u32 0, then chunks: 4-byte tag, u32 chunk version, u64 payload size, the payload.
// Little-endian. Strings: u32 length + bytes. Chunks:
//   "TAKE" v1: name, f64 created, f64 fps, f64 duration, f64 clock_origin
//   "SRC " v1: one per source in order: i32 kind, role, width, height; f64 fps_nominal; f64 sync_offset, sync_scale;
//              f32 sync_confidence; i32 sync_method, rotation, has_audio; f64 clock_error; path (relative to the
//              file's folder when inside it), name, device; i32 frame_count + that many f64 frame times
//   "TRAK" v1: name, i32 kind, source, frame_count, point_count, channels, then the floats
//   "END " v1: empty, the last one
// A reader skips a chunk it does not know (kept in extra) and the fields after the ones it knows inside a known chunk
// of a later version (a chunk only grows at its end).

typedef struct Buf {
    uint8_t* p;
    size_t n, cap;
    bool bad;
} Buf;

static void buf_put(Buf* b, const void* data, size_t n) {
    if (b->bad) return;
    if (b->n + n > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        while (cap < b->n + n) cap *= 2;
        uint8_t* g = realloc(b->p, cap);
        if (!g) {
            b->bad = true;
            return;
        }
        b->p = g;
        b->cap = cap;
    }
    if (n) memcpy(b->p + b->n, data, n);
    b->n += n;
}
static void put_u32(Buf* b, uint32_t v) {
    uint8_t x[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    buf_put(b, x, 4);
}
static void put_i32(Buf* b, int32_t v) { put_u32(b, (uint32_t)v); }
static void put_u64(Buf* b, uint64_t v) {
    put_u32(b, (uint32_t)v);
    put_u32(b, (uint32_t)(v >> 32));
}
static void put_f64(Buf* b, double d) {
    uint64_t v;
    memcpy(&v, &d, 8);
    put_u64(b, v);
}
static void put_f32(Buf* b, float f) {
    uint32_t v;
    memcpy(&v, &f, 4);
    put_u32(b, v);
}
static void put_str(Buf* b, const char* s) {
    uint32_t n = (uint32_t)strlen(s ? s : "");
    put_u32(b, n);
    buf_put(b, s, n);
}
static size_t chunk_begin(Buf* b, const char* tag, uint32_t version) {
    buf_put(b, tag, 4);
    put_u32(b, version);
    size_t at = b->n;
    put_u64(b, 0);
    return at;
}
static void chunk_end(Buf* b, size_t at) {
    if (b->bad) return;
    uint64_t size = (uint64_t)(b->n - at - 8);
    for (int i = 0; i < 8; i++) b->p[at + i] = (uint8_t)(size >> (8 * i));
}

typedef struct Rd {
    const uint8_t* p;
    size_t n, at;
    bool bad;
} Rd;
static bool rd_get(Rd* r, void* out, size_t n) {
    if (r->bad || n > r->n - r->at) {
        r->bad = true;
        if (out) memset(out, 0, n);
        return false;
    }
    if (out) memcpy(out, r->p + r->at, n);
    r->at += n;
    return true;
}
static uint32_t get_u32(Rd* r) {
    uint8_t x[4];
    if (!rd_get(r, x, 4)) return 0;
    return (uint32_t)x[0] | (uint32_t)x[1] << 8 | (uint32_t)x[2] << 16 | (uint32_t)x[3] << 24;
}
static int32_t get_i32(Rd* r) { return (int32_t)get_u32(r); }
static uint64_t get_u64(Rd* r) {
    uint64_t lo = get_u32(r);
    return lo | (uint64_t)get_u32(r) << 32;
}
static double get_f64(Rd* r) {
    uint64_t v = get_u64(r);
    double d;
    memcpy(&d, &v, 8);
    return d;
}
static float get_f32(Rd* r) {
    uint32_t v = get_u32(r);
    float f;
    memcpy(&f, &v, 4);
    return f;
}
static void get_str(Rd* r, char* out, size_t cap) {
    uint32_t n = get_u32(r);
    if (r->bad || n > r->n - r->at) {
        r->bad = true;
        if (cap) out[0] = 0;
        return;
    }
    size_t keep = n < cap ? n : cap - 1;
    if (cap) {
        memcpy(out, r->p + r->at, keep);
        out[keep] = 0;
    }
    r->at += n;
}

static uint8_t* read_whole(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    uint8_t* d = NULL;
    size_t n = 0, cap = 0;
    for (;;) {
        if (n == cap) {
            cap = cap ? cap * 2 : 1 << 16;
            uint8_t* g = realloc(d, cap);
            if (!g) {
                free(d);
                fclose(f);
                return NULL;
            }
            d = g;
        }
        size_t got = fread(d + n, 1, cap - n, f);
        n += got;
        if (got == 0) break;
    }
    fclose(f);
    *len = n;
    return d;
}

static const char MAGIC[8] = { 'T', 'L', 'M', 'O', 'C', 'A', 'P', 0 };

bool mocap_take_save(MocapTake* k, const char* path, char* err, size_t err_cap) {
    char dir[1024];
    mocap_path_dir(path, dir, sizeof dir);
    Buf b = { 0 };
    buf_put(&b, MAGIC, 8);
    put_u32(&b, MOCAP_TAKE_VERSION);
    put_u32(&b, 0);
    size_t c = chunk_begin(&b, "TAKE", 1);
    put_str(&b, k->name);
    put_f64(&b, k->created);
    put_f64(&b, k->fps);
    put_f64(&b, k->duration);
    put_f64(&b, k->clock_origin);
    chunk_end(&b, c);
    for (int i = 0; i < k->source_count; i++) {
        const MocapSource* s = &k->sources[i];
        c = chunk_begin(&b, "SRC ", 1);
        put_i32(&b, s->kind);
        put_i32(&b, s->role);
        put_i32(&b, s->width);
        put_i32(&b, s->height);
        put_f64(&b, s->fps_nominal);
        put_f64(&b, s->sync_offset);
        put_f64(&b, s->sync_scale);
        put_f32(&b, s->sync_confidence);
        put_i32(&b, s->sync_method);
        put_i32(&b, s->rotation);
        put_i32(&b, s->has_audio ? 1 : 0);
        put_f64(&b, s->clock_error);
        char rel[1024];
        mocap_path_relative(s->path, dir, rel, sizeof rel);
        put_str(&b, rel);
        put_str(&b, s->name);
        put_str(&b, s->device);
        put_i32(&b, s->frame_count);
        for (int f = 0; f < s->frame_count; f++) put_f64(&b, s->frame_time[f]);
        chunk_end(&b, c);
    }
    for (int i = 0; i < k->track_count; i++) {
        const MocapTrack* t = &k->tracks[i];
        c = chunk_begin(&b, "TRAK", 1);
        put_str(&b, t->name);
        put_i32(&b, t->kind);
        put_i32(&b, t->source);
        put_i32(&b, t->frame_count);
        put_i32(&b, t->point_count);
        put_i32(&b, t->channels);
        size_t n = track_floats(t);
        for (size_t j = 0; j < n; j++) put_f32(&b, t->data[j]);
        chunk_end(&b, c);
    }
    for (int i = 0; i < k->extra_count; i++) {
        const MocapChunk* x = &k->extra[i];
        c = chunk_begin(&b, x->tag, x->version);
        buf_put(&b, x->data, (size_t)x->size);
        chunk_end(&b, c);
    }
    chunk_end(&b, chunk_begin(&b, "END ", 1));
    if (b.bad) {
        free(b.p);
        set_err(err, err_cap, N_("Memória insuficiente."), NULL);
        return false;
    }
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    bool ok = f && fwrite(b.p, 1, b.n, f) == b.n;
    if (f && fclose(f) != 0) ok = false;
    free(b.p);
    if (ok) ok = tl_replace_file(tmp, path);
    if (!ok) {
        tl_remove_file(tmp);
        set_err(err, err_cap, N_("Não foi possível gravar %s"), path);
        return false;
    }
    if (k->path != path) copy_str(k->path, sizeof k->path, path);
    return true;
}

static bool read_source(Rd* r, MocapSource* s, const char* dir) {
    mocap_source_init(s);
    s->kind = get_i32(r);
    s->role = get_i32(r);
    s->width = get_i32(r);
    s->height = get_i32(r);
    s->fps_nominal = get_f64(r);
    s->sync_offset = get_f64(r);
    s->sync_scale = get_f64(r);
    s->sync_confidence = get_f32(r);
    s->sync_method = get_i32(r);
    s->rotation = get_i32(r);
    s->has_audio = get_i32(r) != 0;
    s->clock_error = get_f64(r);
    char rel[1024];
    get_str(r, rel, sizeof rel);
    mocap_path_resolve(rel, dir, s->path, sizeof s->path);
    get_str(r, s->name, sizeof s->name);
    get_str(r, s->device, sizeof s->device);
    int32_t n = get_i32(r);
    if (r->bad || n < 0 || (uint64_t)n * 8u > r->n - r->at) return false;
    if (s->kind < 0 || s->kind >= MOCAP_SRC_KIND_COUNT) s->kind = MOCAP_SRC_FILE;
    if (s->role < 0 || s->role >= MOCAP_ROLE_COUNT) s->role = MOCAP_ROLE_BODY;
    if (s->sync_method < 0 || s->sync_method >= MOCAP_SYNC_METHOD_COUNT) s->sync_method = MOCAP_SYNC_NONE;
    if (!(s->sync_scale > 0.0)) s->sync_scale = 1.0;
    if (n) {
        s->frame_time = malloc((size_t)n * sizeof *s->frame_time);
        if (!s->frame_time) return false;
        for (int i = 0; i < n; i++) s->frame_time[i] = get_f64(r);
        s->frame_count = n;
    }
    return !r->bad;
}

static bool read_track(Rd* r, MocapTake* k) {
    char name[48];
    get_str(r, name, sizeof name);
    int kind = get_i32(r), source = get_i32(r), frames = get_i32(r), points = get_i32(r), ch = get_i32(r);
    if (r->bad || frames < 0 || points < 0 || ch < 1 || kind < 0 || kind >= MOCAP_TRACK_KIND_COUNT) return false;
    uint64_t n = (uint64_t)frames * (uint64_t)points * (uint64_t)ch;
    if (n * 4u > r->n - r->at) return false;
    if (source >= k->source_count) source = -1;
    int at = mocap_take_add_track(k, name, kind, source, frames, points, ch);
    if (at < 0) return false;
    float* d = k->tracks[at].data;
    for (uint64_t i = 0; i < n; i++) d[i] = get_f32(r);
    return !r->bad;
}

bool mocap_take_load(MocapTake* k, const char* path, char* err, size_t err_cap) {
    size_t len = 0;
    uint8_t* data = read_whole(path, &len);
    if (!data) {
        set_err(err, err_cap, N_("Não foi possível ler %s"), path);
        return false;
    }
    MocapTake t;
    mocap_take_init(&t);
    char dir[1024];
    mocap_path_dir(path, dir, sizeof dir);
    Rd r = { data, len, 0, false };
    char magic[8];
    bool ok = rd_get(&r, magic, 8) && memcmp(magic, MAGIC, 8) == 0;
    if (!ok) {
        free(data);
        set_err(err, err_cap, N_("%s não é um take de mocap do Tlender."), path);
        return false;
    }
    get_u32(&r); // the file's version: chunks decide what is read
    get_u32(&r);
    bool ended = false;
    while (ok && !ended && r.at < r.n) {
        char tag[4];
        rd_get(&r, tag, 4);
        uint32_t ver = get_u32(&r);
        uint64_t size = get_u64(&r);
        if (r.bad || size > r.n - r.at) {
            ok = false;
            break;
        }
        Rd c = { r.p + r.at, (size_t)size, 0, false };
        r.at += (size_t)size;
        if (memcmp(tag, "TAKE", 4) == 0) {
            get_str(&c, t.name, sizeof t.name);
            t.created = get_f64(&c);
            t.fps = get_f64(&c);
            t.duration = get_f64(&c);
            t.clock_origin = get_f64(&c);
            if (!(t.fps > 0.0)) t.fps = 30.0;
            ok = !c.bad;
        } else if (memcmp(tag, "SRC ", 4) == 0) {
            if (t.source_count >= MOCAP_MAX_SOURCES) continue; // more than this program holds: dropped
            ok = read_source(&c, &t.sources[t.source_count], dir);
            t.source_count++; // counted even when broken, so the take frees its times
        } else if (memcmp(tag, "TRAK", 4) == 0) {
            ok = read_track(&c, &t);
        } else if (memcmp(tag, "END ", 4) == 0) {
            ended = true;
        } else { // a later program's chunk: kept as it is
            MocapChunk* g = realloc(t.extra, (size_t)(t.extra_count + 1) * sizeof *g);
            if (!g) {
                ok = false;
                break;
            }
            t.extra = g;
            MocapChunk* x = &t.extra[t.extra_count];
            memcpy(x->tag, tag, 4);
            x->version = ver;
            x->size = size;
            x->data = malloc(size ? (size_t)size : 1);
            if (!x->data) {
                ok = false;
                break;
            }
            if (size) memcpy(x->data, c.p, (size_t)size);
            t.extra_count++;
        }
        (void)ver;
    }
    free(data);
    if (!ok || !ended) {
        mocap_take_free(&t);
        set_err(err, err_cap, N_("Take de mocap danificado: %s"), path);
        return false;
    }
    copy_str(t.path, sizeof t.path, path);
    mocap_take_free(k);
    *k = t;
    return true;
}

// --- The scene's takes ---------------------------------------------------------------------------------------------

int mocap_refs_add(MocapTakeRefs** refs, const char* name, const char* path) {
    if (!*refs) {
        *refs = calloc(1, sizeof **refs);
        if (!*refs) return -1;
    }
    MocapTakeRefs* r = *refs;
    for (int i = 0; i < r->count; i++) {
        bool same = strlen(r->items[i].path) == strlen(path);
        for (size_t j = 0; same && path[j]; j++) same = fold(r->items[i].path[j]) == fold(path[j]);
        if (same) {
            if (name && name[0]) copy_str(r->items[i].name, sizeof r->items[i].name, name);
            return i;
        }
    }
    if (r->count >= MOCAP_TAKEREF_MAX) return -1;
    MocapTakeRef* x = &r->items[r->count];
    copy_str(x->name, sizeof x->name, name && name[0] ? name : base_name(path));
    copy_str(x->path, sizeof x->path, path);
    return r->count++;
}

void mocap_refs_remove(MocapTakeRefs* refs, int index) {
    if (!refs || index < 0 || index >= refs->count) return;
    memmove(&refs->items[index], &refs->items[index + 1], (size_t)(refs->count - index - 1) * sizeof refs->items[0]);
    refs->count--;
    if (refs->active >= refs->count) refs->active = refs->count - 1;
    if (refs->active < 0) refs->active = 0;
}

// Names and paths go on one line: tabs and line breaks become spaces
static void clean_field(char* out, size_t cap, const char* in) {
    copy_str(out, cap, in);
    for (char* p = out; *p; p++)
        if (*p == '\t' || *p == '\n' || *p == '\r') *p = ' ';
}

void mocap_refs_write(FILE* f, const MocapTakeRefs* refs, const char* tlend_path) {
    if (!refs || refs->count <= 0) return;
    char dir[1024];
    mocap_path_dir(tlend_path ? tlend_path : "", dir, sizeof dir);
    fprintf(f, "mocaptakes %d %d\n", refs->count, refs->active);
    for (int i = 0; i < refs->count; i++) {
        char name[64], rel[1024], path[1024];
        clean_field(name, sizeof name, refs->items[i].name);
        mocap_path_relative(refs->items[i].path, dir, rel, sizeof rel);
        clean_field(path, sizeof path, rel);
        fprintf(f, "mocaptake %s\t%s\n", name, path);
    }
}

int mocap_refs_parse_header(const char* line, int* active) {
    int count = -1, act = 0;
    if (sscanf(line, "mocaptakes %d %d", &count, &act) < 1 || count < 0 || count > MOCAP_TAKEREF_MAX) return -1;
    if (active) *active = act;
    return count;
}

bool mocap_refs_parse_line(MocapTakeRefs** refs, const char* line, const char* tlend_path) {
    if (strncmp(line, "mocaptake ", 10) != 0) return false;
    const char* name = line + 10;
    const char* tab = strchr(name, '\t');
    if (!tab || !tab[1]) return false;
    char nm[64], rel[1024], abs[1024], dir[1024];
    size_t nl = (size_t)(tab - name);
    if (nl >= sizeof nm) nl = sizeof nm - 1;
    memcpy(nm, name, nl);
    nm[nl] = 0;
    copy_str(rel, sizeof rel, tab + 1);
    size_t rl = strlen(rel);
    while (rl && (rel[rl - 1] == '\r' || rel[rl - 1] == '\n')) rel[--rl] = 0;
    mocap_path_dir(tlend_path ? tlend_path : "", dir, sizeof dir);
    mocap_path_resolve(rel, dir, abs, sizeof abs);
    return mocap_refs_add(refs, nm, abs) >= 0;
}

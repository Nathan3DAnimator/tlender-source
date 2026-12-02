// Helpers of the mesh interchange formats (io_obj_internal.h): reading, number parsing/formatting, writing, welding,
// mesh building and export gathering.
#include "io_obj_internal.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

int g_iom_text_blocks = 0;

// --- Reading ---------------------------------------------------------------------------------

bool iom_read_file(const char* path, IomFile* f) {
    memset(f, 0, sizeof *f);
    FILE* fp = tl_fopen(path, "rb");
    if (!fp) return false;
    if (_fseeki64(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return false;
    }
    long long size = _ftelli64(fp);
    _fseeki64(fp, 0, SEEK_SET);
    if (size < 0 || (unsigned long long)size > (unsigned long long)SIZE_MAX - 8) {
        fclose(fp);
        return false;
    }
    f->data = malloc((size_t)size + 2);
    if (!f->data) {
        fclose(fp);
        return false;
    }
    size_t got = size ? fread(f->data, 1, (size_t)size, fp) : 0;
    fclose(fp);
    if (got != (size_t)size) {
        iom_file_free(f);
        return false;
    }
    f->size = (size_t)size;
    f->data[f->size] = '\n';
    f->data[f->size + 1] = '\0';
    return true;
}

void iom_file_free(IomFile* f) {
    free(f->data);
    memset(f, 0, sizeof *f);
}

void iom_file_stem(const char* path, char* out, size_t cap) {
    const char* base = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    const char* dot = strrchr(base, '.');
    size_t n = dot && dot > base ? (size_t)(dot - base) : strlen(base);
    snprintf(out, cap, "%.*s", (int)n, base);
}

bool iom_file_exists(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static const double k_pow10[] = { 1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,  1e10, 1e11,
                                   1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };

const char* iom_parse_double(const char* p, double* out) {
    p = iom_skip_space(p);
    const char* s = p;
    bool neg = false;
    if (*p == '-' || *p == '+') neg = *p++ == '-';
    uint64_t mant = 0;
    int digits = 0, exp10 = 0;
    bool any = false;
    while (*p >= '0' && *p <= '9') {
        any = true;
        if (digits < 19) {
            mant = mant * 10 + (uint64_t)(*p - '0');
            if (mant) digits++;
        } else {
            exp10++;
        }
        p++;
    }
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') {
            any = true;
            if (digits < 19) {
                mant = mant * 10 + (uint64_t)(*p - '0');
                if (mant) digits++;
                exp10--;
            }
            p++;
        }
    }
    if (!any) {
        // inf / nan (and Windows' "1.#INF" forms are not numbers): read as 0
        if ((p[0] == 'i' || p[0] == 'I') && (p[1] == 'n' || p[1] == 'N') && (p[2] == 'f' || p[2] == 'F')) {
            p += 3;
            while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) p++;
            *out = 0.0;
            return p;
        }
        if ((p[0] == 'n' || p[0] == 'N') && (p[1] == 'a' || p[1] == 'A') && (p[2] == 'n' || p[2] == 'N')) {
            p += 3;
            *out = 0.0;
            return p;
        }
        (void)s;
        return NULL;
    }
    if (*p == 'e' || *p == 'E') {
        const char* q = p + 1;
        bool eneg = false;
        if (*q == '-' || *q == '+') eneg = *q++ == '-';
        if (*q >= '0' && *q <= '9') {
            int e = 0;
            while (*q >= '0' && *q <= '9') {
                if (e < 100000) e = e * 10 + (*q - '0');
                q++;
            }
            exp10 += eneg ? -e : e;
            p = q;
        }
    }
    double v = (double)mant;
    if (mant) {
        if (exp10 < 0) {
            while (exp10 < -22) {
                v /= 1e22;
                exp10 += 22;
            }
            v /= k_pow10[-exp10];
        } else if (exp10 > 0) {
            while (exp10 > 22) {
                v *= 1e22;
                exp10 -= 22;
            }
            v *= k_pow10[exp10];
        }
    }
    *out = neg ? -v : v;
    return p;
}

const char* iom_parse_float(const char* p, float* out) {
    double d;
    const char* e = iom_parse_double(p, &d);
    if (e) *out = (float)d;
    return e;
}

const char* iom_parse_int(const char* p, int64_t* out) {
    p = iom_skip_space(p);
    bool neg = false;
    if (*p == '-' || *p == '+') neg = *p++ == '-';
    if (*p < '0' || *p > '9') return NULL;
    int64_t v = 0;
    while (*p >= '0' && *p <= '9') {
        if (v < (int64_t)1e15) v = v * 10 + (*p - '0');
        p++;
    }
    *out = neg ? -v : v;
    return p;
}

int iom_split_lines(const char* data, size_t size, int max_chunks, bool continuation, size_t* starts) {
    if (max_chunks < 1) max_chunks = 1;
    int n = 0;
    starts[n++] = 0;
    for (int k = 1; k < max_chunks; k++) {
        size_t pos = (size_t)((double)size * k / max_chunks);
        if (pos <= starts[n - 1]) continue;
        for (;;) {
            while (pos < size && data[pos] != '\n') pos++;
            if (pos >= size) break;
            size_t q = pos; // a line ending with '\' continues on the next one
            while (q > 0 && data[q - 1] == '\r') q--;
            pos++;
            if (!continuation || q == 0 || data[q - 1] != '\\') break;
        }
        if (pos >= size) break;
        if (pos > starts[n - 1]) starts[n++] = pos;
    }
    starts[n] = size;
    return n;
}

// --- Writing ---------------------------------------------------------------------------------

void iom_buf_free(IomBuf* b) {
    free(b->data);
    memset(b, 0, sizeof *b);
}

char* iom_buf_need(IomBuf* b, size_t n) {
    if (b->fail) return NULL;
    if (b->len + n > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        while (cap < b->len + n) cap *= 2;
        char* d = realloc(b->data, cap);
        if (!d) {
            b->fail = true;
            return NULL;
        }
        b->data = d;
        b->cap = cap;
    }
    return b->data + b->len;
}

void iom_buf_put(IomBuf* b, const char* s, size_t n) {
    char* o = iom_buf_need(b, n);
    if (!o) return;
    memcpy(o, s, n);
    b->len += n;
}

void iom_buf_puts(IomBuf* b, const char* s) { iom_buf_put(b, s, strlen(s)); }

void iom_buf_printf(IomBuf* b, const char* fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n < sizeof line) {
        iom_buf_put(b, line, (size_t)n);
        return;
    }
    char* o = iom_buf_need(b, (size_t)n + 1);
    if (!o) return;
    va_start(ap, fmt);
    vsnprintf(o, (size_t)n + 1, fmt, ap);
    va_end(ap);
    b->len += (size_t)n;
}

char* iom_put_uint(char* o, uint64_t v) {
    char tmp[24];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (n) *o++ = tmp[--n];
    return o;
}

// |x| * 10^dec must stay below ~1.8e19 (callers check).
static char* put_fixed_d(char* o, double x, int dec) {
    if (signbit(x)) {
        *o++ = '-';
        x = -x;
    }
    double p = k_pow10[dec];
    uint64_t iv = (uint64_t)(x * p + 0.5);
    uint64_t pi = (uint64_t)p;
    o = iom_put_uint(o, iv / pi);
    if (dec > 0) {
        *o++ = '.';
        uint64_t fp = iv % pi;
        for (int i = dec - 1; i >= 0; i--) {
            o[i] = (char)('0' + fp % 10);
            fp /= 10;
        }
        o += dec;
    }
    return o;
}

char* iom_put_fixed(char* o, float v, int dec) {
    double x = v;
    if (dec < 0) dec = 0;
    if (dec > 9) dec = 9;
    if (x != x || fabs(x) * k_pow10[dec] >= 9e18) return o + sprintf(o, "%.*g", 9, x); // nan, inf, huge
    return put_fixed_d(o, x, dec);
}

char* iom_put_g(char* o, float v) {
    if (v != v) return memcpy(o, "nan", 3), o + 3;
    if (isinf(v)) {
        if (v < 0) *o++ = '-';
        return memcpy(o, "inf", 3), o + 3;
    }
    if (v == 0.0f) {
        if (signbit(v)) *o++ = '-';
        *o++ = '0';
        return o;
    }
    double a = fabs((double)v);
    if (a >= 1e-5 && a < 1e15) {
        int e = 0; // floor(log10(a))
        while (e < 15 && a >= k_pow10[e + 1]) e++;
        while (e > -6 && a < (e >= 0 ? k_pow10[e] : 1.0 / k_pow10[-e])) e--;
        for (int sig = 6; sig <= 9; sig++) {
            int dec = sig - 1 - e;
            if (dec < 0) dec = 0;
            if (dec > 18) dec = 18;
            char tmp[48];
            char* t = put_fixed_d(tmp, (double)v, dec);
            if (dec > 0) { // trim trailing zeros (and the point)
                while (t[-1] == '0') t--;
                if (t[-1] == '.') t--;
            }
            *t = '\0';
            float back;
            if (iom_parse_float(tmp, &back) && back == v) {
                size_t n = (size_t)(t - tmp);
                memcpy(o, tmp, n);
                return o + n;
            }
        }
    }
    return o + sprintf(o, "%.9g", (double)v);
}

bool iom_write_file(const char* path, IomBuf* const* parts, int count, char* err, size_t err_cap) {
    for (int i = 0; i < count; i++)
        if (parts[i] && parts[i]->fail) {
            if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
            return false;
        }
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) {
        if (err && err_cap) snprintf(err, err_cap, TR("Não foi possível criar %s."), path);
        return false;
    }
    bool ok = true;
    for (int i = 0; i < count && ok; i++)
        if (parts[i] && parts[i]->len) ok = fwrite(parts[i]->data, 1, parts[i]->len, f) == parts[i]->len;
    if (fclose(f) != 0) ok = false;
    if (ok) ok = tl_replace_file(tmp, path);
    if (!ok) {
        tl_remove_file(tmp);
        if (err && err_cap) snprintf(err, err_cap, TR("Não foi possível gravar %s."), path);
    }
    return ok;
}

// --- Algorithms ------------------------------------------------------------------------------

uint64_t iom_hash64(uint64_t x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ull;
    x ^= x >> 33;
    return x;
}

#define DEDUPE_PARTS 256
#define DEDUPE_CHUNKS 64

typedef struct Dedupe {
    uint32_t n;
    const uint64_t* hash;
    bool (*equal)(const void*, uint32_t, uint32_t);
    const void* ctx;
    uint32_t* rep;
    uint32_t* order;
    uint32_t* offs; // [DEDUPE_CHUNKS][DEDUPE_PARTS]: counts, then write positions
    uint32_t part_start[DEDUPE_PARTS + 1];
    volatile int32_t fail;
} Dedupe;

static inline uint32_t chunk_lo(uint32_t n, int c) { return (uint32_t)((uint64_t)n * (uint32_t)c / DEDUPE_CHUNKS); }

static void dedupe_count(void* arg, int c) {
    Dedupe* d = arg;
    uint32_t* cnt = d->offs + (size_t)c * DEDUPE_PARTS;
    for (uint32_t i = chunk_lo(d->n, c), e = chunk_lo(d->n, c + 1); i < e; i++) cnt[d->hash[i] >> 56]++;
}

static void dedupe_scatter(void* arg, int c) {
    Dedupe* d = arg;
    uint32_t* pos = d->offs + (size_t)c * DEDUPE_PARTS;
    for (uint32_t i = chunk_lo(d->n, c), e = chunk_lo(d->n, c + 1); i < e; i++) d->order[pos[d->hash[i] >> 56]++] = i;
}

// One hash table over a list of indices in increasing order.
static bool dedupe_list(const uint32_t* idx, uint32_t count, const uint64_t* hash,
                        bool (*equal)(const void*, uint32_t, uint32_t), const void* ctx, uint32_t* rep) {
    if (!count) return true;
    uint32_t cap = 16;
    while (cap < count * 2) cap *= 2;
    uint32_t* table = malloc(sizeof *table * cap);
    if (!table) return false;
    memset(table, 0xff, sizeof *table * cap);
    uint32_t mask = cap - 1;
    for (uint32_t k = 0; k < count; k++) {
        uint32_t i = idx ? idx[k] : k;
        uint64_t h = hash[i];
        uint32_t s = (uint32_t)h & mask;
        for (;;) {
            uint32_t j = table[s];
            if (j == UINT32_MAX) {
                table[s] = i;
                rep[i] = i;
                break;
            }
            if (hash[j] == h && (!equal || equal(ctx, j, i))) {
                rep[i] = j;
                break;
            }
            s = (s + 1) & mask;
        }
    }
    free(table);
    return true;
}

static void dedupe_part(void* arg, int p) {
    Dedupe* d = arg;
    uint32_t a = d->part_start[p], b = d->part_start[p + 1];
    if (!dedupe_list(d->order + a, b - a, d->hash, d->equal, d->ctx, d->rep)) tl_atomic_store(&d->fail, 1);
}

bool iom_dedupe(uint32_t n, const uint64_t* hash, bool (*equal)(const void* ctx, uint32_t a, uint32_t b),
                const void* ctx, uint32_t* rep) {
    if (n < 65536 || tl_pool_threads() <= 1) return dedupe_list(NULL, n, hash, equal, ctx, rep);
    Dedupe d;
    memset(&d, 0, sizeof d);
    d.n = n;
    d.hash = hash;
    d.equal = equal;
    d.ctx = ctx;
    d.rep = rep;
    d.order = malloc(sizeof *d.order * n);
    d.offs = calloc((size_t)DEDUPE_CHUNKS * DEDUPE_PARTS, sizeof *d.offs);
    if (!d.order || !d.offs) {
        free(d.order);
        free(d.offs);
        return false;
    }
    tl_parallel_for(DEDUPE_CHUNKS, dedupe_count, &d);
    uint32_t total = 0;
    for (int p = 0; p < DEDUPE_PARTS; p++) {
        d.part_start[p] = total;
        for (int c = 0; c < DEDUPE_CHUNKS; c++) {
            uint32_t* x = &d.offs[(size_t)c * DEDUPE_PARTS + p];
            uint32_t cnt = *x;
            *x = total;
            total += cnt;
        }
    }
    d.part_start[DEDUPE_PARTS] = total;
    tl_parallel_for(DEDUPE_CHUNKS, dedupe_scatter, &d);
    tl_parallel_for(DEDUPE_PARTS, dedupe_part, &d);
    free(d.order);
    free(d.offs);
    return !d.fail;
}

static inline uint32_t canon_bits(float f) {
    f += 0.0f; // -0 -> +0
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

typedef struct WeldCtx {
    const float (*pos)[3];
    uint64_t* hash;
    uint32_t n;
} WeldCtx;

static bool weld_equal(const void* ctx, uint32_t a, uint32_t b) {
    const WeldCtx* w = ctx;
    return canon_bits(w->pos[a][0]) == canon_bits(w->pos[b][0]) && canon_bits(w->pos[a][1]) == canon_bits(w->pos[b][1]) &&
           canon_bits(w->pos[a][2]) == canon_bits(w->pos[b][2]);
}

static void weld_hash(void* arg, int c) {
    WeldCtx* w = arg;
    for (uint32_t i = chunk_lo(w->n, c), e = chunk_lo(w->n, c + 1); i < e; i++) {
        uint64_t xy = ((uint64_t)canon_bits(w->pos[i][0]) << 32) | canon_bits(w->pos[i][1]);
        w->hash[i] = iom_hash64(xy ^ iom_hash64((uint64_t)canon_bits(w->pos[i][2]) + 0x9E3779B97F4A7C15ull));
    }
}

uint32_t iom_weld_exact(const float (*pos)[3], uint32_t n, uint32_t* remap, uint32_t* first) {
    WeldCtx w = { pos, malloc(sizeof(uint64_t) * (n ? n : 1)), n };
    if (!w.hash) return UINT32_MAX;
    tl_parallel_for(DEDUPE_CHUNKS, weld_hash, &w);
    bool ok = iom_dedupe(n, w.hash, weld_equal, &w, remap);
    free(w.hash);
    if (!ok) return UINT32_MAX;
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i++) { // rep <= i: its new index is known
        if (remap[i] == i) {
            if (first) first[k] = i;
            remap[i] = k++;
        } else {
            remap[i] = remap[remap[i]];
        }
    }
    return k;
}

typedef struct Cell {
    int32_t x, y, z;
    uint32_t head; // first kept point in the cell (chained by next), UINT32_MAX: empty slot
} Cell;

static inline uint32_t cell_hash(int32_t x, int32_t y, int32_t z) {
    return (uint32_t)iom_hash64(((uint64_t)(uint32_t)x * 73856093u) ^ ((uint64_t)(uint32_t)y << 21) ^
                                ((uint64_t)(uint32_t)z << 42));
}

uint32_t iom_weld_distance(const float (*pos)[3], uint32_t n, float dist, uint32_t* remap, uint32_t* first) {
    if (!(dist > 0.0f)) return iom_weld_exact(pos, n, remap, first);
    uint32_t cap = 16;
    while (cap < n * 2) cap *= 2;
    Cell* table = malloc(sizeof *table * cap);
    uint32_t* next = malloc(sizeof *next * (n ? n : 1));
    uint32_t* kept = malloc(sizeof *kept * (n ? n : 1)); // kept point -> its original index
    if (!table || !next || !kept) {
        free(table);
        free(next);
        free(kept);
        return UINT32_MAX;
    }
    for (uint32_t i = 0; i < cap; i++) table[i].head = UINT32_MAX;
    uint32_t mask = cap - 1, k = 0;
    float inv = 1.0f / dist, d2 = dist * dist;
    for (uint32_t i = 0; i < n; i++) {
        const float* p = pos[i];
        int32_t cx = (int32_t)floorf(p[0] * inv), cy = (int32_t)floorf(p[1] * inv), cz = (int32_t)floorf(p[2] * inv);
        uint32_t best = UINT32_MAX;
        for (int dz = -1; dz <= 1; dz++)
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int32_t x = cx + dx, y = cy + dy, z = cz + dz;
                    uint32_t s = cell_hash(x, y, z) & mask;
                    while (table[s].head != UINT32_MAX && !(table[s].x == x && table[s].y == y && table[s].z == z))
                        s = (s + 1) & mask;
                    for (uint32_t j = table[s].head; j != UINT32_MAX; j = next[j]) {
                        const float* q = pos[kept[j]];
                        float ex = p[0] - q[0], ey = p[1] - q[1], ez = p[2] - q[2];
                        if (ex * ex + ey * ey + ez * ez <= d2 && j < best) best = j;
                    }
                }
        if (best != UINT32_MAX) {
            remap[i] = best;
            continue;
        }
        uint32_t s = cell_hash(cx, cy, cz) & mask;
        while (table[s].head != UINT32_MAX && !(table[s].x == cx && table[s].y == cy && table[s].z == cz))
            s = (s + 1) & mask;
        if (table[s].head == UINT32_MAX) {
            table[s].x = cx;
            table[s].y = cy;
            table[s].z = cz;
        }
        kept[k] = i;
        next[k] = table[s].head;
        table[s].head = k;
        if (first) first[k] = i;
        remap[i] = k++;
    }
    free(table);
    free(next);
    free(kept);
    return k;
}

// --- Building meshes ---------------------------------------------------------------------------

bool iom_mesh_alloc(Mesh* m, uint32_t nv, uint32_t nf, uint32_t nl) {
    mesh_reset(m);
    m->co = malloc(sizeof *m->co * (nv ? nv : 1));
    m->vsel = malloc(nv ? nv : 1);
    m->loops = malloc(sizeof *m->loops * (nl ? nl : 1));
    m->uv = calloc(nl ? nl : 1, sizeof *m->uv);
    m->lflag = calloc(nl ? nl : 1, 1);
    m->face_start = malloc(sizeof *m->face_start * (nf ? nf : 1));
    m->face_size = malloc(sizeof *m->face_size * (nf ? nf : 1));
    m->face_mat = calloc(nf ? nf : 1, sizeof *m->face_mat);
    m->face_pick = calloc(nf ? nf : 1, sizeof *m->face_pick);
    m->fflag = calloc(nf ? nf : 1, 1);
    if (!m->co || !m->vsel || !m->loops || !m->uv || !m->lflag || !m->face_start || !m->face_size || !m->face_mat ||
        !m->face_pick || !m->fflag) {
        mesh_free(m);
        return false;
    }
    if (nv) memset(m->vsel, 1, nv);
    m->vert_count = m->vert_cap = nv;
    m->loop_count = m->loop_cap = nl;
    m->face_count = m->face_cap = nf;
    if (!nv) m->vert_cap = 1;
    if (!nl) m->loop_cap = 1;
    if (!nf) m->face_cap = 1;
    return true;
}

int iom_add_mesh_object(Scene* s, const char* name, Mesh* m, const IoImportOptions* opt) {
    if (!scene_reserve_objects(s, s->object_count + 1)) {
        mesh_free(m);
        return -1;
    }
    int mi = scene_alloc_mesh(s);
    if (mi < 0) {
        mesh_free(m);
        return -1;
    }
    s->meshes[mi] = *m;
    s->meshes[mi].used = true;
    s->meshes[mi].refcount = 1;
    memset(m, 0, sizeof *m);
    Object* o = scene_new_object(s, OBJ_MESH, name && name[0] ? name : "Mesh", v3(0, 0, 0));
    o->mesh = mi;
    mat4 r = io_axis_to_tlender(opt->forward, opt->up);
    o->rot = mat4_to_euler_xyz(r);
    float sc = opt->scale > 0.0f ? opt->scale : 1.0f;
    o->scale = v3(sc, sc, sc);
    return s->object_count - 1;
}

typedef struct NormalJob {
    const Mesh* m;
    vec3* fn;     // face normals
    vec3* contrib; // per loop: face normal * corner angle
    vec3* vn;
    int blocks;
} NormalJob;

static void face_normals_block(void* arg, int b) {
    NormalJob* j = arg;
    const Mesh* m = j->m;
    uint32_t a = (uint32_t)((uint64_t)m->face_count * (uint32_t)b / (uint32_t)j->blocks);
    uint32_t e = (uint32_t)((uint64_t)m->face_count * (uint32_t)(b + 1) / (uint32_t)j->blocks);
    for (uint32_t f = a; f < e; f++) {
        vec3 fn = mesh_face_normal(m, f);
        if (j->fn) j->fn[f] = fn;
        if (!j->contrib) continue;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t pa = m->loops[s + (i + n - 1) % n], pb = m->loops[s + i], pc = m->loops[s + (i + 1) % n];
            vec3 e1 = v3_norm(v3_sub(m->co[pa], m->co[pb])), e2 = v3_norm(v3_sub(m->co[pc], m->co[pb]));
            float ang = acosf(clampf(v3_dot(e1, e2), -1.0f, 1.0f));
            j->contrib[s + i] = v3_scale(fn, ang);
        }
    }
}

static void vertex_normalize_block(void* arg, int b) {
    NormalJob* j = arg;
    uint32_t n = j->m->vert_count;
    uint32_t a = (uint32_t)((uint64_t)n * (uint32_t)b / (uint32_t)j->blocks);
    uint32_t e = (uint32_t)((uint64_t)n * (uint32_t)(b + 1) / (uint32_t)j->blocks);
    for (uint32_t v = a; v < e; v++) j->vn[v] = v3_norm(j->vn[v]);
}

vec3* iom_face_normals(const Mesh* m) {
    NormalJob j = { m, malloc(sizeof(vec3) * (m->face_count ? m->face_count : 1)), NULL, NULL, 64 };
    if (!j.fn) return NULL;
    tl_parallel_for(j.blocks, face_normals_block, &j);
    return j.fn;
}

vec3* iom_vertex_normals(const Mesh* m) {
    NormalJob j = { m, NULL, malloc(sizeof(vec3) * (m->loop_count ? m->loop_count : 1)),
                    calloc(m->vert_count ? m->vert_count : 1, sizeof(vec3)), 64 };
    if (!j.contrib || !j.vn) {
        free(j.contrib);
        free(j.vn);
        return NULL;
    }
    tl_parallel_for(j.blocks, face_normals_block, &j);
    for (uint32_t l = 0; l < m->loop_count; l++) j.vn[m->loops[l]] = v3_add(j.vn[m->loops[l]], j.contrib[l]);
    free(j.contrib);
    tl_parallel_for(j.blocks, vertex_normalize_block, &j);
    return j.vn;
}

vec3* iom_normal_items(const IomObj* e, uint32_t* count) {
    const Mesh* m = e->m;
    if (e->smooth == MESH_NORMALS_POINT) {
        *count = m->vert_count;
        return iom_vertex_normals(m);
    }
    if (e->smooth == MESH_NORMALS_CORNER) { // sharp edges or mixed faces: the corner normals Tlender shades with
        *count = m->loop_count;
        vec3* n = malloc(sizeof *n * (m->loop_count ? m->loop_count : 1));
        if (n) mesh_corner_normals(m, n);
        return n;
    }
    *count = m->face_count;
    return iom_face_normals(m);
}

// --- Exporting ---------------------------------------------------------------------------------

int iom_export_objects(Scene* s, const IoExportOptions* opt, IomObj** out) {
    *out = NULL;
    bool* mask = io_export_object_mask(s, opt);
    if (!mask) return -1;
    IomObj* list = malloc(sizeof *list * (size_t)(s->object_count + 1));
    if (!list) {
        free(mask);
        return -1;
    }
    float sc = opt->scale > 0.0f ? opt->scale : 1.0f;
    mat4 conv = mat4_mul(mat4_scale(v3(sc, sc, sc)), io_axis_from_tlender(opt->forward, opt->up));
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!mask[i] || !object_has_mesh(o) || o->mesh >= s->mesh_cap || !s->meshes[o->mesh].used)
            continue;
        const Mesh* m = io_export_mesh(s, o, opt);
        if (!m || (!m->face_count && !m->vert_count)) continue;
        IomObj* e = &list[n++];
        e->object = i;
        e->m = m;
        e->xf = mat4_mul(conv, object_matrix(o));
        mat4 inv;
        if (!mat4_inverse(e->xf, &inv)) inv = mat4_identity();
        mat4 t = inv;
        for (int c = 0; c < 4; c++)
            for (int r = 0; r < 4; r++) t.m[c * 4 + r] = inv.m[r * 4 + c];
        e->nxf = t;
        const float* x = e->xf.m;
        float det = x[0] * (x[5] * x[10] - x[9] * x[6]) - x[4] * (x[1] * x[10] - x[9] * x[2]) +
                    x[8] * (x[1] * x[6] - x[5] * x[2]);
        e->mirrored = det < 0.0f;
        e->smooth = (uint8_t)mesh_normals_domain(e->m);
    }
    free(mask);
    *out = list;
    return n;
}

bool iom_mesh_has_uvs(const Mesh* m) {
    if (!mesh_has_uv(m)) return false; // no map (removed), or all zeros
    for (uint32_t l = 0; l < m->loop_count; l++)
        if (m->uv[l][0] != 0.0f || m->uv[l][1] != 0.0f) return true;
    return false;
}

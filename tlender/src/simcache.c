// The simulations' one cache on disk (simcache.h).
#include "simcache.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "platform_files.h"

#ifdef _WIN32
#include <io.h>
#include <process.h>
#define sc_seek(f, o) _fseeki64(f, (long long)(o), SEEK_SET)
#define sc_tell(f) ((uint64_t)_ftelli64(f))
#define sc_seek_end(f) _fseeki64(f, 0, SEEK_END)
#define sc_pid() ((int)_getpid())
static bool sc_cut(FILE* f, uint64_t len) { return fflush(f) == 0 && _chsize_s(_fileno(f), (long long)len) == 0; }
#else
#include <sys/types.h>
#include <unistd.h>
#define sc_seek(f, o) fseeko(f, (off_t)(o), SEEK_SET)
#define sc_tell(f) ((uint64_t)ftello(f))
#define sc_seek_end(f) fseeko(f, 0, SEEK_END)
#define sc_pid() ((int)getpid())
static bool sc_cut(FILE* f, uint64_t len) { return fflush(f) == 0 && ftruncate(fileno(f), (off_t)len) == 0; }
#endif

#define SC_HEADER 256u
#define SC_REC 32u
#define SC_MAGIC_REC 0x52464c54u // "TLFR"
#define SC_MAGIC_END 0x4e454c54u // "TLEN"
#define SC_VERSION 1u
static const char SC_MAGIC[8] = { 'T', 'L', 'S', 'I', 'M', '0', '1', 0 };

typedef struct Rec {
    uint64_t rec_off; // where the record starts in the file
    uint64_t size, tag, sum;
    void* data;       // in memory (within the program's budget)
    uint64_t stamp;   // when it was last read
    bool present;
} Rec;

struct SimCache {
    FILE* f;
    char path[1200];
    SimCacheInfo info;
    bool write, temp;
    Rec* recs; // one per frame of the range
    int count;
    uint64_t end_off; // the end of the last whole record
    int last;         // index of the frame read last (never dropped from memory), -1
    size_t mem;
};

static SimCache** g_caches;
static int g_cache_count, g_cache_cap;
static size_t g_budget, g_mem;
static bool g_budget_set;
static uint64_t g_stamp, g_reads;
static char g_scene[1100];
static int g_generation;

// --- small things ----------------------------------------------------------------------------------------------------

// The checksum of a frame's bytes, 8 at a time (the last ones padded with zeros). Fed in parts, it gives the same as
// fed at once: a frame written in two parts is read back as one.
typedef struct Sum {
    uint64_t h;
    unsigned char carry[8];
    int n;
} Sum;

static void sum_init(Sum* s) {
    s->h = 1469598103934665603ull;
    s->n = 0;
}

static void sum_feed(Sum* s, const void* data, size_t n) {
    const unsigned char* p = data;
    while (n && s->n) { // finish the word left from the part before
        s->carry[s->n++] = *p++;
        n--;
        if (s->n == 8) {
            uint64_t w;
            memcpy(&w, s->carry, 8);
            s->h = (s->h ^ w) * 1099511628211ull;
            s->n = 0;
        }
    }
    for (; n >= 8; n -= 8, p += 8) {
        uint64_t w;
        memcpy(&w, p, 8);
        s->h = (s->h ^ w) * 1099511628211ull;
    }
    for (; n; n--) s->carry[s->n++] = *p++;
}

static uint64_t sum_end(Sum* s) {
    if (s->n) {
        uint64_t w = 0;
        memcpy(&w, s->carry, (size_t)s->n);
        s->h = (s->h ^ w) * 1099511628211ull;
        s->h = (s->h ^ (uint64_t)s->n) * 1099511628211ull;
    }
    return s->h;
}

static uint64_t checksum(const void* a, size_t na, const void* b, size_t nb) {
    Sum s;
    sum_init(&s);
    if (na) sum_feed(&s, a, na);
    if (nb) sum_feed(&s, b, nb);
    return sum_end(&s);
}

static void put32(unsigned char* b, uint32_t v) { memcpy(b, &v, 4); }
static void put64(unsigned char* b, uint64_t v) { memcpy(b, &v, 8); }
static uint32_t get32(const unsigned char* b) {
    uint32_t v;
    memcpy(&v, b, 4);
    return v;
}
static uint64_t get64(const unsigned char* b) {
    uint64_t v;
    memcpy(&v, b, 8);
    return v;
}

static void temp_root(char* out, int cap) {
    const char* tmp = getenv("TEMP");
    if (!tmp || !tmp[0]) tmp = getenv("TMPDIR");
    snprintf(out, (size_t)cap, "%s/tlender_sim/p%d", tmp && tmp[0] ? tmp : ".", sc_pid());
    for (char* q = out; *q; q++)
        if (*q == '\\') *q = '/';
}

static bool is_temp_path(const char* path) {
    char root[1100];
    temp_root(root, sizeof root);
    size_t n = strlen(root);
    return strlen(path) > n && !memcmp(path, root, n) && path[n] == '/';
}

static void folder_of(const char* path, char* out, int cap) {
    snprintf(out, (size_t)cap, "%s", path);
    char* a = strrchr(out, '\\');
    char* b = strrchr(out, '/');
    char* cut = a > b ? a : b;
    if (cut) *cut = '\0';
}

// A file of the temporary folder is gone: its folders too, when nothing else is in them (<temp>/tlender_sim/p<pid>/<TYPE>).
static void temp_tidy(const char* path) {
    char dir[1200];
    folder_of(path, dir, sizeof dir);
    for (int up = 0; up < 2; up++) {
        tl_remove_empty_dir(dir);
        char parent[1200];
        folder_of(dir, parent, sizeof parent);
        snprintf(dir, sizeof dir, "%s", parent);
    }
}

void simcache_folder(char* out, int cap) {
    if (g_scene[0]) {
        char base[1100];
        snprintf(base, sizeof base, "%s", g_scene);
        char* dot = strrchr(base, '.');
        char* a = strrchr(base, '\\');
        char* b = strrchr(base, '/');
        char* sep = a > b ? a : b;
        if (dot && dot > sep) *dot = '\0';
        snprintf(out, (size_t)cap, "%s_sim", base);
        for (char* q = out; *q; q++)
            if (*q == '\\') *q = '/';
    } else temp_root(out, cap);
}

void simcache_path(const char* type_id, const char* instance, char* out, int cap) {
    char dir[1100], name[200];
    simcache_folder(dir, sizeof dir);
    int n = 0;
    for (const char* p = instance ? instance : ""; *p && n < (int)sizeof name - 1; p++) {
        if (p[0] == ' ' && p[1] == '>' && p[2] == ' ') { // "Object > Modifier"
            name[n++] = '.';
            p += 2;
            continue;
        }
        unsigned char ch = (unsigned char)*p;
        name[n++] = (ch < 32 || strchr("<>:\"/\\|?*", ch)) ? '_' : (char)ch;
    }
    while (n > 0 && (name[n - 1] == ' ' || name[n - 1] == '.')) n--; // Windows drops them from a file name
    if (!n) name[n++] = '_';
    name[n] = '\0';
    snprintf(out, (size_t)cap, "%s/%s/%s.tlsim", dir, type_id && type_id[0] ? type_id : "SIM", name);
}

const char* simcache_scene_file(void) { return g_scene; }
int simcache_generation(void) { return g_generation; }

static bool copy_file(const char* src, const char* dst) {
    FILE* a = tl_fopen(src, "rb");
    FILE* b = a ? tl_fopen(dst, "wb") : NULL;
    bool ok = a && b;
    if (ok) {
        char* buf = malloc(1 << 20);
        size_t n;
        ok = buf != NULL;
        while (ok && (n = fread(buf, 1, 1 << 20, a)) > 0) ok = fwrite(buf, 1, n, b) == n;
        free(buf);
    }
    if (a) fclose(a);
    if (b) ok = fclose(b) == 0 && ok;
    return ok;
}

void simcache_set_scene_file(const char* tlend_path) {
    if (!tlend_path) tlend_path = "";
    if (!strcmp(tlend_path, g_scene)) return;
    char old_root[1100];
    temp_root(old_root, sizeof old_root);
    snprintf(g_scene, sizeof g_scene, "%s", tlend_path);
    g_generation++;
    if (!g_scene[0]) return;
    // The bakes of the scene that had no file yet go next to it.
    char dir[1100];
    simcache_folder(dir, sizeof dir);
    size_t n = strlen(old_root);
    for (int i = 0; i < g_cache_count; i++) {
        SimCache* c = g_caches[i];
        if (!c->temp || !c->f) continue;
        char to[1200], folder[1200];
        snprintf(to, sizeof to, "%s%s", dir, c->path + n);
        folder_of(to, folder, sizeof folder);
        if (!tl_make_dirs(folder)) continue;
        fclose(c->f);
        c->f = NULL;
        bool moved = tl_replace_file(c->path, to);
        if (!moved && copy_file(c->path, to)) {
            tl_remove_file(c->path);
            moved = true;
        }
        if (moved) {
            temp_tidy(c->path);
            snprintf(c->path, sizeof c->path, "%s", to);
            c->temp = false;
        }
        c->f = tl_fopen(c->path, c->write ? "r+b" : "rb");
        if (!c->f) c->write = false; // nothing more can be read from it: the frames in memory are what is left
    }
}

// --- the registry and the memory budget --------------------------------------------------------------------------------

static bool registry_add(SimCache* c) {
    if (g_cache_count >= g_cache_cap) {
        int nc = g_cache_cap ? g_cache_cap * 2 : 16;
        SimCache** n = realloc(g_caches, sizeof *n * (size_t)nc);
        if (!n) return false;
        g_caches = n;
        g_cache_cap = nc;
    }
    g_caches[g_cache_count++] = c;
    return true;
}

static void registry_remove(SimCache* c) {
    for (int i = 0; i < g_cache_count; i++)
        if (g_caches[i] == c) {
            g_caches[i] = g_caches[--g_cache_count];
            return;
        }
}

size_t simcache_budget(void) {
    if (!g_budget_set) {
        const char* e = getenv("TLENDER_SIM_CACHE_MB");
        double mb = e && e[0] ? atof(e) : 1024.0;
        if (mb < 1.0) mb = 1.0;
        g_budget = (size_t)(mb * 1048576.0);
        g_budget_set = true;
    }
    return g_budget;
}

static void rec_drop(SimCache* c, Rec* r) {
    if (!r->data) return;
    free(r->data);
    r->data = NULL;
    c->mem -= (size_t)r->size;
    g_mem -= (size_t)r->size;
}

// Over the budget: the frames shown longest ago leave, of any cache; never the last one read of each.
static void enforce_budget(void) {
    size_t budget = simcache_budget();
    while (g_mem > budget) {
        SimCache* bc = NULL;
        Rec* br = NULL;
        for (int i = 0; i < g_cache_count; i++) {
            SimCache* c = g_caches[i];
            if (!c->mem) continue;
            for (int k = 0; k < c->count; k++) {
                Rec* r = &c->recs[k];
                if (!r->data || k == c->last) continue;
                if (!br || r->stamp < br->stamp) br = r, bc = c;
            }
        }
        if (!br) break; // only the frames being shown are left
        rec_drop(bc, br);
    }
}

void simcache_set_budget(size_t bytes) {
    g_budget = bytes < 1 ? 1 : bytes;
    g_budget_set = true;
    enforce_budget();
}

size_t simcache_memory(void) { return g_mem; }
size_t simcache_memory_of(const SimCache* c) { return c ? c->mem : 0; }
uint64_t simcache_disk_reads(void) { return g_reads; }

// --- the file --------------------------------------------------------------------------------------------------------

static void header_write(unsigned char* h, const SimCacheInfo* in) {
    memset(h, 0, SC_HEADER);
    memcpy(h, SC_MAGIC, 8);
    put32(h + 8, SC_VERSION);
    put32(h + 12, SC_HEADER);
    memcpy(h + 16, in->type, 16);
    memcpy(h + 32, in->name, 128);
    put64(h + 160, in->key);
    put64(h + 168, in->key2);
    put32(h + 176, (uint32_t)in->start);
    put32(h + 180, (uint32_t)in->end);
}

static bool header_read(const unsigned char* h, SimCacheInfo* out) {
    if (memcmp(h, SC_MAGIC, 8) || get32(h + 8) != SC_VERSION || get32(h + 12) != SC_HEADER) return false;
    memset(out, 0, sizeof *out);
    memcpy(out->type, h + 16, 16);
    out->type[15] = '\0';
    memcpy(out->name, h + 32, 128);
    out->name[127] = '\0';
    out->key = get64(h + 160);
    out->key2 = get64(h + 168);
    out->start = (int)get32(h + 176);
    out->end = (int)get32(h + 180);
    return out->end >= out->start && (int64_t)out->end - out->start < (1 << 24);
}

static SimCache* cache_new(const char* path, const SimCacheInfo* info) {
    SimCache* c = calloc(1, sizeof *c);
    if (!c) return NULL;
    snprintf(c->path, sizeof c->path, "%s", path);
    for (char* q = c->path; *q; q++)
        if (*q == '\\') *q = '/';
    c->info = *info;
    c->count = info->end - info->start + 1;
    c->recs = calloc((size_t)c->count, sizeof *c->recs);
    c->last = -1;
    c->temp = is_temp_path(c->path);
    if (!c->recs || !registry_add(c)) {
        free(c->recs);
        free(c);
        return NULL;
    }
    return c;
}

static void cache_free(SimCache* c) {
    for (int k = 0; k < c->count; k++) rec_drop(c, &c->recs[k]);
    registry_remove(c);
    if (c->f) fclose(c->f);
    free(c->recs);
    free(c);
}

static void count_frames(SimCache* c) {
    int n = 0;
    for (int k = 0; k < c->count; k++) n += c->recs[k].present;
    c->info.frames = n;
    c->info.complete = n == c->count;
    c->info.bytes = c->end_off;
}

// Walks the records: the whole ones are indexed, the first one that is not ends the file.
static void scan(SimCache* c) {
    sc_seek_end(c->f);
    uint64_t file_size = sc_tell(c->f);
    uint64_t off = SC_HEADER;
    for (;;) {
        unsigned char h[SC_REC], e[4];
        if (off + SC_REC + 4 > file_size) break;
        if (sc_seek(c->f, off) != 0 || fread(h, SC_REC, 1, c->f) != 1 || get32(h) != SC_MAGIC_REC) break;
        int frame = (int)get32(h + 4);
        uint64_t size = get64(h + 16);
        if (size > file_size || off + SC_REC + size + 4 > file_size) break;
        if (sc_seek(c->f, off + SC_REC + size) != 0 || fread(e, 4, 1, c->f) != 1 || get32(e) != SC_MAGIC_END) break;
        if (frame >= c->info.start && frame <= c->info.end) {
            Rec* r = &c->recs[frame - c->info.start];
            r->rec_off = off;
            r->size = size;
            r->tag = get64(h + 8);
            r->sum = get64(h + 24);
            r->present = true;
        }
        off += SC_REC + size + 4;
    }
    c->end_off = off;
    count_frames(c);
}

SimCache* simcache_create(const char* path, const char* type_id, const char* instance, uint64_t key, uint64_t key2, int start, int end) {
    if (!path || !path[0] || end < start) return NULL;
    char folder[1200];
    folder_of(path, folder, sizeof folder);
    tl_make_dirs(folder);
    SimCacheInfo info;
    memset(&info, 0, sizeof info);
    snprintf(info.type, sizeof info.type, "%s", type_id ? type_id : "");
    snprintf(info.name, sizeof info.name, "%s", instance ? instance : "");
    info.key = key;
    info.key2 = key2;
    info.start = start;
    info.end = end;
    FILE* f = tl_fopen(path, "w+b");
    if (!f) return NULL;
    unsigned char h[SC_HEADER];
    header_write(h, &info);
    if (fwrite(h, SC_HEADER, 1, f) != 1 || fflush(f) != 0) {
        fclose(f);
        tl_remove_file(path);
        return NULL;
    }
    SimCache* c = cache_new(path, &info);
    if (!c) {
        fclose(f);
        return NULL;
    }
    c->f = f;
    c->write = true;
    c->end_off = SC_HEADER;
    count_frames(c);
    return c;
}

SimCache* simcache_open(const char* path, bool write) {
    if (!path || !path[0]) return NULL;
    FILE* f = tl_fopen(path, write ? "r+b" : "rb");
    if (!f) return NULL;
    unsigned char h[SC_HEADER];
    SimCacheInfo info;
    if (fread(h, SC_HEADER, 1, f) != 1 || !header_read(h, &info)) {
        fclose(f);
        return NULL;
    }
    SimCache* c = cache_new(path, &info);
    if (!c) {
        fclose(f);
        return NULL;
    }
    c->f = f;
    c->write = write;
    scan(c);
    if (write) { // what is after the last whole record is a frame that did not end: cut
        sc_seek_end(c->f);
        if (sc_tell(c->f) > c->end_off) sc_cut(c->f, c->end_off);
    }
    return c;
}

void simcache_close(SimCache* c) {
    if (!c) return;
    char path[1200];
    snprintf(path, sizeof path, "%s", c->path);
    bool temp = c->temp;
    cache_free(c);
    if (temp) {
        tl_remove_file(path);
        temp_tidy(path);
    }
}

void simcache_delete(SimCache* c) {
    if (!c) return;
    char path[1200];
    snprintf(path, sizeof path, "%s", c->path);
    bool temp = c->temp;
    cache_free(c);
    tl_remove_file(path);
    if (temp) temp_tidy(path);
}

void simcache_remove_file(const char* path) {
    if (path && path[0]) tl_remove_file(path);
}

bool simcache_probe(const char* path, SimCacheInfo* out) {
    SimCache* c = simcache_open(path, false);
    if (!c) return false;
    if (out) *out = c->info;
    cache_free(c); // never removed: only looked at
    return true;
}

const SimCacheInfo* simcache_info(const SimCache* c) { return &c->info; }
const char* simcache_file(const SimCache* c) { return c->path; }

static Rec* rec_at(const SimCache* c, int frame) {
    if (!c || frame < c->info.start || frame > c->info.end) return NULL;
    Rec* r = &c->recs[frame - c->info.start];
    return r->present ? r : NULL;
}

bool simcache_has(const SimCache* c, int frame) { return rec_at(c, frame) != NULL; }
uint64_t simcache_tag(const SimCache* c, int frame) {
    const Rec* r = rec_at(c, frame);
    return r ? r->tag : 0;
}
size_t simcache_size(const SimCache* c, int frame) {
    const Rec* r = rec_at(c, frame);
    return r ? (size_t)r->size : 0;
}

int simcache_last_contiguous(const SimCache* c) {
    int k = 0;
    while (k < c->count && c->recs[k].present) k++;
    return c->info.start + k - 1;
}

bool simcache_write(SimCache* c, int frame, uint64_t tag, const void* data, size_t size, const void* data2, size_t size2) {
    if (!c || !c->write || !c->f || frame < c->info.start || frame > c->info.end) return false;
    if (!data) size = 0;
    if (!data2) size2 = 0;
    uint64_t sum = checksum(data, size, data2, size2);
    unsigned char h[SC_REC], e[4];
    put32(h, SC_MAGIC_REC);
    put32(h + 4, (uint32_t)frame);
    put64(h + 8, tag);
    put64(h + 16, (uint64_t)size + size2);
    put64(h + 24, sum);
    put32(e, SC_MAGIC_END);
    bool ok = sc_seek(c->f, c->end_off) == 0 && fwrite(h, SC_REC, 1, c->f) == 1 && (!size || fwrite(data, size, 1, c->f) == 1) &&
              (!size2 || fwrite(data2, size2, 1, c->f) == 1) && fwrite(e, 4, 1, c->f) == 1 && fflush(c->f) == 0;
    if (!ok) { // a full disk: the half-written record goes
        clearerr(c->f);
        sc_cut(c->f, c->end_off);
        return false;
    }
    Rec* r = &c->recs[frame - c->info.start];
    rec_drop(c, r);
    r->rec_off = c->end_off;
    r->size = (uint64_t)size + size2;
    r->tag = tag;
    r->sum = sum;
    r->present = true;
    c->end_off += SC_REC + r->size + 4;
    count_frames(c);
    return true;
}

const void* simcache_read(SimCache* c, int frame, size_t* size) {
    Rec* r = rec_at(c, frame);
    if (size) *size = 0;
    if (!r) return NULL;
    if (!r->data) {
        if (!c->f) return NULL;
        void* d = malloc(r->size ? (size_t)r->size : 1);
        if (!d) return NULL;
        bool ok = sc_seek(c->f, r->rec_off + SC_REC) == 0 && (!r->size || fread(d, (size_t)r->size, 1, c->f) == 1) &&
                  checksum(d, (size_t)r->size, NULL, 0) == r->sum;
        if (!ok) {
            free(d);
            return NULL;
        }
        g_reads++;
        r->data = d;
        c->mem += (size_t)r->size;
        g_mem += (size_t)r->size;
    }
    r->stamp = ++g_stamp;
    c->last = frame - c->info.start;
    if (size) *size = (size_t)r->size;
    enforce_budget();
    return r->data;
}

void simcache_truncate(SimCache* c, int frame) {
    if (!c) return;
    uint64_t cut = UINT64_MAX;
    for (int k = 0; k < c->count; k++)
        if (c->recs[k].present && k + c->info.start >= frame && c->recs[k].rec_off < cut) cut = c->recs[k].rec_off;
    if (cut == UINT64_MAX) return;
    for (int k = 0; k < c->count; k++) {
        Rec* r = &c->recs[k];
        if (!r->present || r->rec_off < cut) continue;
        rec_drop(c, r);
        memset(r, 0, sizeof *r);
        if (c->last == k) c->last = -1;
    }
    if (c->write && c->f) sc_cut(c->f, cut);
    c->end_off = cut;
    count_frames(c);
}

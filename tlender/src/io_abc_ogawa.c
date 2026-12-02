// The Ogawa container and Alembic's core layer (AbcCoreOgawa) for io_abc*.c: see io_abc_internal.h for the layout.
#define ABC_CORE_ONLY
#include "io_abc_internal.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

static uint64_t rd64(const uint8_t* p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}
static uint32_t rd32(const uint8_t* p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

// =====================================================================================================================
// Ogawa reader
// =====================================================================================================================

static bool og_check(const OgFile* f, char* err, size_t err_cap) {
    static const uint8_t hdf5[8] = { 0x89, 'H', 'D', 'F', '\r', '\n', 0x1a, '\n' };
    if (f->size >= 8 && memcmp(f->data, hdf5, 8) == 0) {
        set_err(err, err_cap, TR("Arquivo Alembic HDF5 (formato antigo): só arquivos Ogawa são suportados. Converta-o com o abcconvert -toOgawa."));
        return false;
    }
    if (f->size < 16 || memcmp(f->data, "Ogawa", 5) != 0) {
        set_err(err, err_cap, TR("Não é um arquivo Alembic (Ogawa)."));
        return false;
    }
    uint64_t root = rd64(f->data + 8);
    if (root == 0 || root + 8 > f->size) {
        set_err(err, err_cap, TR("Arquivo Alembic incompleto (não foi fechado ao ser gravado)."));
        return false;
    }
    return true;
}

bool og_open_memory(OgFile* f, const void* data, uint64_t size, char* err, size_t err_cap) {
    memset(f, 0, sizeof *f);
    f->data = data;
    f->size = size;
    if (!og_check(f, err, err_cap)) {
        memset(f, 0, sizeof *f);
        return false;
    }
    return true;
}

bool og_open(OgFile* f, const char* path, char* err, size_t err_cap) {
    memset(f, 0, sizeof *f);
#ifdef _WIN32
    wchar_t wpath[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024)) {
        set_err(err, err_cap, TR("Não foi possível abrir o arquivo."));
        return false;
    }
    HANDLE h = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        set_err(err, err_cap, TR("Não foi possível abrir o arquivo."));
        return false;
    }
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 16) {
        CloseHandle(h);
        set_err(err, err_cap, TR("Não é um arquivo Alembic (Ogawa)."));
        return false;
    }
    HANDLE m = CreateFileMappingW(h, NULL, PAGE_READONLY, 0, 0, NULL);
    const void* view = m ? MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : NULL;
    if (!view) {
        if (m) CloseHandle(m);
        CloseHandle(h);
        set_err(err, err_cap, TR("Não foi possível abrir o arquivo."));
        return false;
    }
    f->data = view;
    f->size = (uint64_t)sz.QuadPart;
    f->file = h;
    f->mapping = m;
#else
    int fd = open(path, O_RDONLY);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0 || st.st_size < 16) {
        if (fd >= 0) close(fd);
        set_err(err, err_cap, TR("Não foi possível abrir o arquivo."));
        return false;
    }
    void* view = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (view == MAP_FAILED) {
        set_err(err, err_cap, TR("Não foi possível abrir o arquivo."));
        return false;
    }
    f->data = view;
    f->size = (uint64_t)st.st_size;
    f->mapping = view;
#endif
    if (!og_check(f, err, err_cap)) {
        og_close(f);
        return false;
    }
    return true;
}

void og_close(OgFile* f) {
#ifdef _WIN32
    if (f->mapping) {
        UnmapViewOfFile(f->data);
        CloseHandle(f->mapping);
    }
    if (f->file) CloseHandle(f->file);
#else
    if (f->mapping) munmap((void*)f->data, (size_t)f->size);
#endif
    free(f->owned);
    memset(f, 0, sizeof *f);
}

uint64_t og_root(const OgFile* f) { return f->size >= 16 ? rd64(f->data + 8) : 0; }

uint64_t og_group_count(const OgFile* f, uint64_t g) {
    if (g == 0 || og_is_data(g) || g > f->size - 8) return 0;
    uint64_t n = rd64(f->data + g);
    if (n > (f->size - g - 8) / 8) return 0; // damaged
    return n;
}

uint64_t og_group_child(const OgFile* f, uint64_t g, uint64_t i) {
    if (i >= og_group_count(f, g)) return 0;
    return rd64(f->data + g + 8 + 8 * i);
}

const uint8_t* og_data(const OgFile* f, uint64_t e, uint64_t* size) {
    *size = 0;
    if (!og_is_data(e)) return NULL;
    uint64_t pos = e & ~OG_DATA_BIT;
    if (pos == 0 || pos > f->size - 8) return NULL;
    uint64_t n = rd64(f->data + pos);
    if (n > f->size - pos - 8) return NULL;
    *size = n;
    return f->data + pos + 8;
}

// =====================================================================================================================
// Ogawa writer
// =====================================================================================================================

#define OGW_BUF (1u << 20)

static void ogw_flush(OgWriter* w) {
    if (w->used && !w->failed && fwrite(w->buf, 1, w->used, w->f) != w->used) w->failed = true;
    w->used = 0;
}

static void ogw_write(OgWriter* w, const void* p, uint64_t n) {
    if (w->failed) return;
    if (n >= OGW_BUF) {
        ogw_flush(w);
        if (fwrite(p, 1, (size_t)n, w->f) != n) w->failed = true;
    } else {
        if (w->used + n > w->cap) ogw_flush(w);
        memcpy(w->buf + w->used, p, (size_t)n);
        w->used += (size_t)n;
    }
    w->pos += n;
}

bool ogw_open(OgWriter* w, const char* path) {
    memset(w, 0, sizeof *w);
    w->buf = malloc(OGW_BUF);
    w->cap = OGW_BUF;
    w->f = w->buf ? tl_fopen(path, "wb") : NULL;
    if (!w->f) {
        free(w->buf);
        return false;
    }
    static const uint8_t header[16] = { 'O', 'g', 'a', 'w', 'a', 0, 0, 1 }; // not frozen until closed
    ogw_write(w, header, 16);
    return true;
}

uint64_t ogw_data(OgWriter* w, int n, const void* const* parts, const uint64_t* sizes) {
    uint64_t total = 0;
    for (int i = 0; i < n; i++) total += sizes[i];
    if (total == 0) return OG_EMPTY_DATA;
    uint64_t at = w->pos;
    ogw_write(w, &total, 8);
    for (int i = 0; i < n; i++) ogw_write(w, parts[i], sizes[i]);
    return at | OG_DATA_BIT;
}

uint64_t ogw_group(OgWriter* w, const uint64_t* children, uint64_t n) {
    if (n == 0) return 0;
    uint64_t at = w->pos;
    ogw_write(w, &n, 8);
    ogw_write(w, children, 8 * n);
    return at;
}

bool ogw_close(OgWriter* w, uint64_t root) {
    ogw_flush(w);
    bool ok = !w->failed;
    if (ok) {
        uint8_t tail[9] = { 0xff, 0, 1 };
        ok = fseek(w->f, 8, SEEK_SET) == 0 && fwrite(&root, 8, 1, w->f) == 1 && fseek(w->f, 5, SEEK_SET) == 0 &&
             fwrite(tail, 1, 1, w->f) == 1;
    }
    if (fclose(w->f) != 0) ok = false;
    free(w->buf);
    memset(w, 0, sizeof *w);
    return ok;
}

void ogw_abort(OgWriter* w) {
    if (w->f) fclose(w->f);
    free(w->buf);
    memset(w, 0, sizeof *w);
}

// =====================================================================================================================
// Arena (the archive's names, metadata and header arrays)
// =====================================================================================================================

struct AbcArena {
    struct AbcArena* next;
    size_t used, cap;
    uint8_t data[];
};

static void* arena_alloc(AbcArena** a, size_t n) {
    n = (n + 7) & ~(size_t)7;
    if (!*a || (*a)->used + n > (*a)->cap) {
        size_t cap = n > 65536 ? n : 65536;
        AbcArena* b = malloc(sizeof *b + cap);
        if (!b) return NULL;
        b->next = *a;
        b->used = 0;
        b->cap = cap;
        *a = b;
    }
    void* p = (*a)->data + (*a)->used;
    (*a)->used += n;
    memset(p, 0, n);
    return p;
}

static const char* arena_str(AbcArena** a, const void* s, size_t n) {
    char* p = arena_alloc(a, n + 1);
    if (!p) return "";
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

static void arena_free(AbcArena* a) {
    while (a) {
        AbcArena* n = a->next;
        free(a);
        a = n;
    }
}

// =====================================================================================================================
// Alembic reader
// =====================================================================================================================

int abc_pod_size(int pod) {
    static const int sz[ABC_POD_COUNT] = { 1, 1, 1, 2, 2, 4, 4, 8, 8, 2, 4, 8, 1, 4 };
    return pod >= 0 && pod < ABC_POD_COUNT ? sz[pod] : 1;
}

typedef struct ReadCtx {
    AbcArchive* a;
    const char** meta;   // indexed metadata
    int nmeta;
    bool bad;
} ReadCtx;

// Bounded reader over one data block.
typedef struct Cur {
    const uint8_t* p;
    uint64_t n, at;
    bool bad;
} Cur;

static uint32_t cur_u32(Cur* c) {
    if (c->at + 4 > c->n) { c->bad = true; return 0; }
    uint32_t v = rd32(c->p + c->at);
    c->at += 4;
    return v;
}
static uint32_t cur_hint(Cur* c, int hint) {
    if (hint == 0) {
        if (c->at + 1 > c->n) { c->bad = true; return 0; }
        return c->p[c->at++];
    }
    if (hint == 1) {
        if (c->at + 2 > c->n) { c->bad = true; return 0; }
        uint16_t v;
        memcpy(&v, c->p + c->at, 2);
        c->at += 2;
        return v;
    }
    return cur_u32(c);
}
static const char* cur_str(Cur* c, ReadCtx* r, uint32_t len) {
    if (c->at + len > c->n) { c->bad = true; return ""; }
    const char* s = arena_str(&r->a->arena, c->p + c->at, len);
    c->at += len;
    return s;
}

static void read_compound(ReadCtx* r, AbcProp* cp, uint64_t group, int depth);

static void read_prop_headers(ReadCtx* r, AbcProp* cp, uint64_t group, uint64_t nchild, int depth) {
    uint64_t sz;
    const uint8_t* d = og_data(&r->a->f, og_group_child(&r->a->f, group, nchild - 1), &sz);
    if (!d || !sz) return;
    // count first (two passes keep the array in the arena)
    for (int pass = 0; pass < 2; pass++) {
        Cur c = { d, sz, 0, false };
        int n = 0;
        while (c.at < c.n && !c.bad) {
            uint32_t info = cur_u32(&c);
            int ptype = info & 3, hint = (info >> 2) & 3;
            AbcProp tmp = { 0 };
            AbcProp* p = pass ? &cp->props[n] : &tmp;
            p->ptype = (uint8_t)(ptype == 0 ? ABC_COMPOUND : ptype == 1 ? ABC_SCALAR : ABC_ARRAY);
            p->scalar_like = ptype != 2;
            if (ptype) {
                p->pod = (uint8_t)((info >> 4) & 0xf);
                p->extent = (uint8_t)((info >> 12) & 0xff);
                p->homogenous = (info & 0x400) != 0;
                p->nsamples = cur_hint(&c, hint);
                if (info & 0x200) {
                    p->first = cur_hint(&c, hint);
                    p->last = cur_hint(&c, hint);
                } else if (info & 0x800) {
                    p->first = p->last = 0;
                } else {
                    p->first = 1;
                    p->last = p->nsamples ? p->nsamples - 1 : 0;
                }
                if (info & 0x100) p->ts = cur_hint(&c, hint);
                if (p->pod >= ABC_POD_COUNT || p->ts >= (uint32_t)r->a->nts) c.bad = true;
            }
            uint32_t nl = cur_hint(&c, hint);
            const char* name = pass ? cur_str(&c, r, nl) : (c.at += nl, "");
            uint32_t mi = (info >> 20) & 0xff;
            const char* meta = "";
            if (mi == 0xff) {
                uint32_t ml = cur_hint(&c, hint);
                meta = pass ? cur_str(&c, r, ml) : (c.at += ml, "");
            } else if ((int)mi < r->nmeta) {
                meta = r->meta[mi];
            }
            if (c.at > c.n) c.bad = true;
            if (pass) {
                p->name = name;
                p->meta = meta;
                p->group = og_group_child(&r->a->f, group, (uint64_t)n);
            }
            n++;
        }
        if (c.bad || (uint64_t)n > nchild - 1) { // more headers than groups: damaged
            r->bad = true;
            return;
        }
        if (!pass) {
            cp->props = arena_alloc(&r->a->arena, sizeof *cp->props * (size_t)(n ? n : 1));
            if (!cp->props) { r->bad = true; return; }
            cp->nprops = n;
        }
    }
    for (int i = 0; i < cp->nprops; i++)
        if (cp->props[i].ptype == ABC_COMPOUND) read_compound(r, &cp->props[i], cp->props[i].group, depth + 1);
}

static void read_compound(ReadCtx* r, AbcProp* cp, uint64_t group, int depth) {
    cp->ptype = ABC_COMPOUND;
    cp->group = group;
    if (depth > 200) { r->bad = true; return; }
    uint64_t n = og_group_count(&r->a->f, group);
    if (n > 0 && og_is_data(og_group_child(&r->a->f, group, n - 1))) read_prop_headers(r, cp, group, n, depth);
}

static void read_object(ReadCtx* r, AbcObject* o, uint64_t group, int depth) {
    const OgFile* f = &r->a->f;
    r->a->object_count++;
    if (depth > 200) { r->bad = true; return; }
    uint64_t n = og_group_count(f, group);
    if (n == 0) return;
    uint64_t pg = og_group_child(f, group, 0);
    if (!og_is_data(pg)) read_compound(r, &o->top, pg, depth);
    if (n < 2 || !og_is_data(og_group_child(f, group, n - 1))) return;
    uint64_t sz;
    const uint8_t* d = og_data(f, og_group_child(f, group, n - 1), &sz);
    if (!d || sz <= 32) return;
    for (int pass = 0; pass < 2; pass++) {
        Cur c = { d, sz - 32, 0, false };
        int k = 0;
        while (c.at < c.n && !c.bad) {
            uint32_t nl = cur_u32(&c);
            const char* name = pass ? cur_str(&c, r, nl) : (c.at += nl, "");
            if (c.at + 1 > c.n) { c.bad = true; break; }
            uint8_t mi = c.p[c.at++];
            const char* meta = "";
            if (mi == 0xff) {
                uint32_t ml = cur_u32(&c);
                meta = pass ? cur_str(&c, r, ml) : (c.at += ml, "");
            } else if (mi < r->nmeta) {
                meta = r->meta[mi];
            }
            if (c.at > c.n) c.bad = true;
            if (pass && !c.bad) {
                AbcObject* ch = &o->children[k];
                ch->name = name;
                ch->meta = meta;
                ch->parent = o;
                size_t pl = strlen(o->full), cl = strlen(name);
                char* full = arena_alloc(&r->a->arena, pl + cl + 2);
                if (full) {
                    memcpy(full, o->full, pl);
                    if (pl != 1) full[pl++] = '/';
                    memcpy(full + pl, name, cl + 1);
                    ch->full = full;
                } else {
                    ch->full = name;
                }
            }
            k++;
        }
        if (c.bad || (uint64_t)k + 2 > n) { r->bad = true; return; }
        if (!pass) {
            o->children = arena_alloc(&r->a->arena, sizeof *o->children * (size_t)k);
            if (!o->children) { r->bad = true; return; }
            o->nchildren = k;
        }
    }
    for (int i = 0; i < o->nchildren && !r->bad; i++) {
        uint64_t cg = og_group_child(f, group, (uint64_t)i + 1);
        if (og_is_data(cg)) { r->bad = true; return; }
        read_object(r, &o->children[i], cg, depth + 1);
    }
}

static bool read_time_samplings(AbcArchive* a, uint64_t entry) {
    uint64_t sz;
    const uint8_t* d = og_data(&a->f, entry, &sz);
    for (int pass = 0; pass < 2; pass++) {
        uint64_t at = 0;
        int n = 0;
        while (d && at < sz) {
            if (at + 16 > sz) return false;
            uint32_t maxs = rd32(d + at);
            double tpc;
            memcpy(&tpc, d + at + 4, 8);
            uint32_t nt = rd32(d + at + 12);
            at += 16;
            if (nt > (sz - at) / 8) return false;
            if (pass) {
                AbcTimeSampling* t = &a->ts[n];
                t->max_samples = maxs;
                t->tpc = tpc;
                t->ntimes = nt;
                t->times = arena_alloc(&a->arena, 8 * (size_t)(nt ? nt : 1));
                if (!t->times) return false;
                memcpy(t->times, d + at, 8 * (size_t)nt);
                if (nt == 0) t->times[0] = 0, t->ntimes = 1;
                t->acyclic = tpc >= DBL_MAX / 32.0 * 0.999;
            }
            at += 8 * (uint64_t)nt;
            n++;
        }
        if (!pass) {
            a->nts = n ? n : 1;
            a->ts = arena_alloc(&a->arena, sizeof *a->ts * (size_t)a->nts);
            if (!a->ts) return false;
            if (!n) { // no samplings: the identity
                static double zero = 0;
                a->ts[0].tpc = 1;
                a->ts[0].times = &zero;
                a->ts[0].ntimes = 1;
                return true;
            }
        }
    }
    return true;
}

static bool abc_parse(AbcArchive* a, char* err, size_t err_cap) {
    const OgFile* f = &a->f;
    uint64_t root = og_root(f);
    uint64_t n = og_group_count(f, root);
    if (n < 6 || !og_is_data(og_group_child(f, root, 0)) || !og_is_data(og_group_child(f, root, 1)) ||
        og_is_data(og_group_child(f, root, 2)) || !og_is_data(og_group_child(f, root, n - 1)) ||
        !og_is_data(og_group_child(f, root, n - 2)) || !og_is_data(og_group_child(f, root, n - 3))) {
        set_err(err, err_cap, TR("Arquivo Ogawa que não é um Alembic."));
        return false;
    }
    uint64_t sz;
    const uint8_t* d = og_data(f, og_group_child(f, root, 0), &sz);
    if (d && sz == 4) a->ogawa_version = (int32_t)rd32(d);
    d = og_data(f, og_group_child(f, root, 1), &sz);
    if (d && sz == 4) a->library_version = (int32_t)rd32(d);
    if (a->ogawa_version != 0 || a->library_version < 9999) {
        set_err(err, err_cap, TR("Versão de arquivo Alembic não suportada."));
        return false;
    }
    if (!read_time_samplings(a, og_group_child(f, root, n - 2))) {
        set_err(err, err_cap, TR("Arquivo Alembic danificado."));
        return false;
    }
    d = og_data(f, og_group_child(f, root, n - 3), &sz);
    a->meta = d ? arena_str(&a->arena, d, (size_t)sz) : "";
    ReadCtx r = { a, NULL, 1, false };
    d = og_data(f, og_group_child(f, root, n - 1), &sz);
    int cap = 1;
    for (uint64_t at = 0; d && at < sz; at += 1 + d[at]) cap++;
    r.meta = arena_alloc(&a->arena, sizeof *r.meta * (size_t)cap);
    if (!r.meta) return false;
    r.meta[0] = "";
    for (uint64_t at = 0; d && at < sz && r.nmeta < cap; at += 1 + d[at]) {
        uint8_t len = d[at];
        r.meta[r.nmeta++] = at + 1 + len <= sz ? arena_str(&a->arena, d + at + 1, len) : "";
    }
    a->root.name = "ABC";
    a->root.full = "/";
    a->root.meta = a->meta;
    read_object(&r, &a->root, og_group_child(f, root, 2), 0);
    if (r.bad) {
        set_err(err, err_cap, TR("Arquivo Alembic danificado."));
        return false;
    }
    return true;
}

bool abc_open(AbcArchive* a, const char* path, char* err, size_t err_cap) {
    memset(a, 0, sizeof *a);
    if (!og_open(&a->f, path, err, err_cap)) return false;
    if (!abc_parse(a, err, err_cap)) {
        abc_close(a);
        return false;
    }
    return true;
}

bool abc_open_memory(AbcArchive* a, const void* data, uint64_t size, char* err, size_t err_cap) {
    memset(a, 0, sizeof *a);
    if (!og_open_memory(&a->f, data, size, err, err_cap)) return false;
    if (!abc_parse(a, err, err_cap)) {
        abc_close(a);
        return false;
    }
    return true;
}

void abc_close(AbcArchive* a) {
    og_close(&a->f);
    arena_free(a->arena);
    memset(a, 0, sizeof *a);
}

bool abc_meta_get(const char* meta, const char* key, char* out, size_t cap) {
    if (out && cap) out[0] = 0;
    size_t kl = strlen(key);
    const char* p = meta;
    while (p && *p) {
        const char* end = strchr(p, ';');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len > kl && strncmp(p, key, kl) == 0 && p[kl] == '=') {
            size_t vl = len - kl - 1;
            if (out && cap) {
                if (vl >= cap) vl = cap - 1;
                memcpy(out, p + kl + 1, vl);
                out[vl] = 0;
            }
            return true;
        }
        p = end ? end + 1 : NULL;
    }
    return false;
}

bool abc_meta_is(const char* meta, const char* key, const char* value) {
    char v[128];
    return abc_meta_get(meta, key, v, sizeof v) && strcmp(v, value) == 0;
}

const char* abc_object_schema(const AbcObject* o, char* buf, size_t cap) {
    abc_meta_get(o->meta, "schema", buf, cap);
    return buf;
}

const AbcProp* abc_prop_find(const AbcProp* cp, const char* name) {
    if (!cp) return NULL;
    for (int i = 0; i < cp->nprops; i++)
        if (strcmp(cp->props[i].name, name) == 0) return &cp->props[i];
    return NULL;
}

static const AbcObject* find_rec(const AbcObject* o, const char* full) {
    if (strcmp(o->full, full) == 0) return o;
    size_t l = strlen(o->full);
    if (l > 1 && (strncmp(full, o->full, l) != 0 || full[l] != '/')) return NULL;
    for (int i = 0; i < o->nchildren; i++) {
        const AbcObject* r = find_rec(&o->children[i], full);
        if (r) return r;
    }
    return NULL;
}

const AbcObject* abc_object_find(const AbcArchive* a, const char* full) { return find_rec(&a->root, full); }

double abc_ts_time(const AbcTimeSampling* ts, uint32_t i) {
    if (!ts || ts->ntimes == 0) return i;
    if (ts->acyclic) return ts->times[i < ts->ntimes ? i : ts->ntimes - 1];
    uint32_t cyc = i / ts->ntimes, k = i % ts->ntimes;
    return ts->times[k] + ts->tpc * cyc;
}

void abc_ts_interp(const AbcTimeSampling* ts, uint32_t n, double t, uint32_t* i0, uint32_t* i1, double* bias) {
    *i0 = *i1 = 0;
    *bias = 0;
    if (n <= 1) return;
    double t0 = abc_ts_time(ts, 0), tn = abc_ts_time(ts, n - 1);
    double eps = 1e-6 * (fabs(t) > 1 ? fabs(t) : 1);
    if (t <= t0 + eps) return;
    if (t >= tn - eps) {
        *i0 = *i1 = n - 1;
        return;
    }
    uint32_t lo = 0, hi = n - 1; // time(lo) <= t < time(hi)
    while (hi - lo > 1) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (abc_ts_time(ts, mid) <= t) lo = mid;
        else hi = mid;
    }
    double a = abc_ts_time(ts, lo), b = abc_ts_time(ts, hi);
    if (t - a <= eps) { *i0 = *i1 = lo; return; }
    if (b - t <= eps) { *i0 = *i1 = hi; return; }
    *i0 = lo;
    *i1 = hi;
    *bias = (t - a) / (b - a);
}

const AbcTimeSampling* abc_prop_ts(const AbcArchive* a, const AbcProp* p) {
    return p && p->ts < (uint32_t)a->nts ? &a->ts[p->ts] : (a->nts ? &a->ts[0] : NULL);
}

const uint8_t* abc_sample(const AbcArchive* a, const AbcProp* p, uint32_t i, uint64_t* count, uint32_t* stored) {
    *count = 0;
    if (stored) *stored = 0;
    if (!p || p->ptype == ABC_COMPOUND || p->nsamples == 0) return NULL;
    if (i >= p->nsamples) i = p->nsamples - 1;
    uint32_t s;
    if ((p->first == 0 && p->last == 0) || i < p->first) s = 0;
    else if (i >= p->last) s = p->last - p->first + 1;
    else s = i - p->first + 1;
    if (stored) *stored = s;
    uint64_t sz;
    int vb = abc_pod_size(p->pod) * (p->extent ? p->extent : 1);
    if (p->ptype == ABC_SCALAR) {
        const uint8_t* d = og_data(&a->f, og_group_child(&a->f, p->group, s), &sz);
        if (!d || sz < 16) return NULL;
        *count = p->pod == ABC_STRING || p->pod == ABC_WSTRING ? 1 : (sz - 16) / (uint64_t)vb;
        if (*count > 1) *count = 1;
        return d + 16;
    }
    const uint8_t* d = og_data(&a->f, og_group_child(&a->f, p->group, 2 * (uint64_t)s), &sz);
    if (!d || sz < 16) return NULL;
    uint64_t dsz;
    const uint8_t* dims = og_data(&a->f, og_group_child(&a->f, p->group, 2 * (uint64_t)s + 1), &dsz);
    uint64_t n = (sz - 16) / (uint64_t)vb;
    if (p->pod == ABC_STRING) {
        n = 0;
        for (uint64_t k = 16; k < sz; k++) n += d[k] == 0;
    }
    if (dims && dsz >= 8) {
        uint64_t m = 1;
        for (uint64_t k = 0; k + 8 <= dsz; k += 8) m *= rd64(dims + k);
        if (p->pod != ABC_STRING && m > n) return NULL; // dimensions larger than the data
        n = m;
    }
    *count = n;
    return d + 16;
}

double abc_pod_value(int pod, const uint8_t* d, uint64_t k) {
    switch (pod) {
    case ABC_BOOL: case ABC_U8: return d[k];
    case ABC_I8: return (int8_t)d[k];
    case ABC_U16: { uint16_t v; memcpy(&v, d + 2 * k, 2); return v; }
    case ABC_I16: { int16_t v; memcpy(&v, d + 2 * k, 2); return v; }
    case ABC_U32: { uint32_t v; memcpy(&v, d + 4 * k, 4); return v; }
    case ABC_I32: { int32_t v; memcpy(&v, d + 4 * k, 4); return v; }
    case ABC_U64: { uint64_t v; memcpy(&v, d + 8 * k, 8); return (double)v; }
    case ABC_I64: { int64_t v; memcpy(&v, d + 8 * k, 8); return (double)v; }
    case ABC_F16: {
        uint16_t h;
        memcpy(&h, d + 2 * k, 2);
        int e = (h >> 10) & 31, m = h & 1023;
        double v = e == 0 ? ldexp(m, -24) : e == 31 ? (m ? NAN : INFINITY) : ldexp(m + 1024, e - 25);
        return h & 0x8000 ? -v : v;
    }
    case ABC_F32: { float v; memcpy(&v, d + 4 * k, 4); return v; }
    case ABC_F64: { double v; memcpy(&v, d + 8 * k, 8); return v; }
    default: return 0;
    }
}

static void* sample_conv(const AbcArchive* a, const AbcProp* p, uint32_t i, uint64_t* count, int to) {
    const uint8_t* d = abc_sample(a, p, i, count, NULL);
    if (!d || p->pod >= ABC_STRING) { *count = 0; return NULL; }
    uint64_t n = *count * (p->extent ? p->extent : 1);
    size_t es = to == ABC_F64 ? 8 : 4;
    void* out = malloc((size_t)(n ? n : 1) * es);
    if (!out) { *count = 0; return NULL; }
    if (p->pod == to) {
        memcpy(out, d, (size_t)n * es);
    } else {
        for (uint64_t k = 0; k < n; k++) {
            double v = abc_pod_value(p->pod, d, k);
            if (to == ABC_F64) ((double*)out)[k] = v;
            else if (to == ABC_F32) ((float*)out)[k] = (float)v;
            else ((int32_t*)out)[k] = (int32_t)v;
        }
    }
    return out;
}

float* abc_sample_f32(const AbcArchive* a, const AbcProp* p, uint32_t i, uint64_t* c) { return sample_conv(a, p, i, c, ABC_F32); }
double* abc_sample_f64(const AbcArchive* a, const AbcProp* p, uint32_t i, uint64_t* c) { return sample_conv(a, p, i, c, ABC_F64); }
int32_t* abc_sample_i32(const AbcArchive* a, const AbcProp* p, uint32_t i, uint64_t* c) { return sample_conv(a, p, i, c, ABC_I32); }

// =====================================================================================================================
// Alembic writer
// =====================================================================================================================

typedef struct Key16 { uint64_t a, b; } Key16;

// 128-bit hash of the sample data (Alembic stores a 16-byte key before each sample; readers only use it to tell
// samples apart, so any good hash does).
static Key16 hash128(const void* data, uint64_t n, uint64_t seed) {
    const uint8_t* p = data;
    uint64_t h1 = 0x9E3779B97F4A7C15ull ^ seed ^ n, h2 = 0xC2B2AE3D27D4EB4Full + n;
    uint64_t i = 0;
    for (; i + 16 <= n; i += 16) {
        uint64_t k1, k2;
        memcpy(&k1, p + i, 8);
        memcpy(&k2, p + i + 8, 8);
        k1 *= 0x87c37b91114253d5ull; k1 = (k1 << 31) | (k1 >> 33); k1 *= 0x4cf5ad432745937full; h1 ^= k1;
        h1 = (h1 << 27) | (h1 >> 37); h1 += h2; h1 = h1 * 5 + 0x52dce729;
        k2 *= 0x4cf5ad432745937full; k2 = (k2 << 33) | (k2 >> 31); k2 *= 0x87c37b91114253d5ull; h2 ^= k2;
        h2 = (h2 << 31) | (h2 >> 33); h2 += h1; h2 = h2 * 5 + 0x38495ab5;
    }
    uint64_t t1 = 0, t2 = 0;
    for (uint64_t k = 0; i + k < n; k++) {
        if (k < 8) t1 |= (uint64_t)p[i + k] << (8 * k);
        else t2 |= (uint64_t)p[i + k] << (8 * (k - 8));
    }
    h1 ^= t1 * 0x87c37b91114253d5ull;
    h2 ^= t2 * 0x4cf5ad432745937full;
    h1 += h2; h2 += h1;
    uint64_t* hs[2] = { &h1, &h2 };
    for (int j = 0; j < 2; j++) {
        uint64_t k = *hs[j];
        k ^= k >> 33; k *= 0xff51afd7ed558ccdull; k ^= k >> 33; k *= 0xc4ceb9fe1a85ec53ull; k ^= k >> 33;
        *hs[j] = k;
    }
    h1 += h2; h2 += h1;
    return (Key16){ h1, h2 };
}

typedef struct U64Vec { uint64_t* v; uint32_t n, cap; } U64Vec;
static bool vec_push(U64Vec* v, uint64_t x) {
    if (v->n == v->cap) {
        uint32_t cap = v->cap ? v->cap * 2 : 8;
        uint64_t* nv = realloc(v->v, sizeof *nv * cap);
        if (!nv) return false;
        v->v = nv;
        v->cap = cap;
    }
    v->v[v->n++] = x;
    return true;
}

struct AwProp {
    char* name;
    char* meta;
    int ptype, pod, extent;
    uint32_t ts;
    U64Vec stored;        // scalars: data entries; arrays: data, dims pairs
    uint32_t n, first, last;
    Key16 prev_key;
    uint64_t prev_entry[2];
    uint64_t prev_count;
    bool homogenous, all_one;
    Key16 hash;           // of every sample key (the object's hash)
    AwProp** props;       // compound
    int nprops, cap;
};

struct AwObject {
    char* name;
    char* meta;
    AwProp top;
    AwObject** children;
    int nchildren, cap;
};

typedef struct DedupSlot { Key16 key; uint64_t size, entry; } DedupSlot;

struct AwArchive {
    OgWriter w;
    char* meta;
    AwObject top;
    double* ts_tpc;
    double** ts_times;
    uint32_t* ts_n;
    uint32_t* ts_max;
    uint32_t nts;
    DedupSlot* dedup;
    uint64_t dedup_n, dedup_cap;
    char* meta_index[255]; // indexed metadata (1..254)
    int nmeta;
    bool failed;
};

static char* xstrdup(const char* s) {
    size_t n = strlen(s) + 1;
    char* d = malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

AwArchive* aw_create(const char* path, const char* meta) {
    AwArchive* a = calloc(1, sizeof *a);
    if (!a) return NULL;
    if (!ogw_open(&a->w, path)) {
        free(a);
        return NULL;
    }
    int32_t v0 = 0, v1 = 10803; // Ogawa file version, Alembic 1.8.3 (what Blender 4.x / 5.x writes)
    uint64_t s4 = 4;
    const void* p0 = &v0;
    const void* p1 = &v1;
    ogw_data(&a->w, 1, &p0, &s4);
    ogw_data(&a->w, 1, &p1, &s4);
    a->meta = xstrdup(meta ? meta : "");
    a->top.name = xstrdup("ABC");
    a->top.meta = xstrdup("");
    a->top.top.ptype = ABC_COMPOUND;
    double zero = 0;
    aw_add_time_sampling(a, 1.0, &zero, 1);
    return a;
}

uint32_t aw_add_time_sampling(AwArchive* a, double tpc, const double* times, uint32_t n) {
    uint32_t i = a->nts;
    double* t = malloc(sizeof *t * (n ? n : 1));
    double* tp = realloc(a->ts_tpc, sizeof *tp * (i + 1));
    if (tp) a->ts_tpc = tp;
    double** tt = realloc(a->ts_times, sizeof *tt * (i + 1));
    if (tt) a->ts_times = tt;
    uint32_t* tn = realloc(a->ts_n, sizeof *tn * (i + 1));
    if (tn) a->ts_n = tn;
    uint32_t* tm = realloc(a->ts_max, sizeof *tm * (i + 1));
    if (tm) a->ts_max = tm;
    if (!t || !tp || !tt || !tn || !tm) {
        free(t);
        a->failed = true;
        return 0;
    }
    memcpy(t, times, sizeof *t * n);
    a->ts_tpc[i] = tpc;
    a->ts_times[i] = t;
    a->ts_n[i] = n;
    a->ts_max[i] = 0;
    a->nts++;
    return i;
}

AwObject* aw_top(AwArchive* a) { return &a->top; }

AwObject* aw_object(AwArchive* a, AwObject* parent, const char* name, const char* meta) {
    AwObject* o = calloc(1, sizeof *o);
    if (!o || (parent->nchildren == parent->cap &&
               !(parent->children = realloc(parent->children, sizeof(AwObject*) * (size_t)(parent->cap = parent->cap ? parent->cap * 2 : 4))))) {
        free(o);
        a->failed = true;
        return NULL;
    }
    o->name = xstrdup(name);
    o->meta = xstrdup(meta ? meta : "");
    o->top.ptype = ABC_COMPOUND;
    parent->children[parent->nchildren++] = o;
    return o;
}

AwProp* aw_object_props(AwObject* o) { return &o->top; }

static AwProp* add_prop(AwArchive* a, AwProp* parent, const char* name, const char* meta, int ptype, int pod, int extent, uint32_t ts) {
    if (!parent) return NULL;
    AwProp* p = calloc(1, sizeof *p);
    if (!p || (parent->nprops == parent->cap &&
               !(parent->props = realloc(parent->props, sizeof(AwProp*) * (size_t)(parent->cap = parent->cap ? parent->cap * 2 : 4))))) {
        free(p);
        a->failed = true;
        return NULL;
    }
    p->name = xstrdup(name);
    p->meta = xstrdup(meta ? meta : "");
    p->ptype = ptype;
    p->pod = pod;
    p->extent = extent < 1 ? 1 : extent;
    p->ts = ts < a->nts ? ts : 0;
    p->homogenous = p->all_one = true;
    parent->props[parent->nprops++] = p;
    return p;
}

AwProp* aw_compound(AwArchive* a, AwProp* parent, const char* name, const char* meta) {
    return add_prop(a, parent, name, meta, ABC_COMPOUND, 0, 0, 0);
}
AwProp* aw_scalar(AwArchive* a, AwProp* parent, const char* name, const char* meta, int pod, int extent, uint32_t ts) {
    return add_prop(a, parent, name, meta, ABC_SCALAR, pod, extent, ts);
}
AwProp* aw_array(AwArchive* a, AwProp* parent, const char* name, const char* meta, int pod, int extent, uint32_t ts) {
    return add_prop(a, parent, name, meta, ABC_ARRAY, pod, extent, ts);
}

uint32_t aw_prop_samples(const AwProp* p) { return p ? p->n : 0; }

// The data entry of a sample (shared with an equal sample written before anywhere in the archive).
static uint64_t write_data(AwArchive* a, Key16 key, const void* data, uint64_t bytes) {
    if (a->dedup_n * 2 >= a->dedup_cap) {
        uint64_t cap = a->dedup_cap ? a->dedup_cap * 2 : 1024;
        DedupSlot* t = calloc((size_t)cap, sizeof *t);
        if (t) {
            for (uint64_t i = 0; i < a->dedup_cap; i++) {
                if (!a->dedup[i].entry) continue;
                uint64_t h = a->dedup[i].key.a & (cap - 1);
                while (t[h].entry) h = (h + 1) & (cap - 1);
                t[h] = a->dedup[i];
            }
            free(a->dedup);
            a->dedup = t;
            a->dedup_cap = cap;
        }
    }
    uint64_t h = 0;
    if (a->dedup_cap) {
        h = key.a & (a->dedup_cap - 1);
        while (a->dedup[h].entry) {
            DedupSlot* s = &a->dedup[h];
            if (s->key.a == key.a && s->key.b == key.b && s->size == bytes) return s->entry;
            h = (h + 1) & (a->dedup_cap - 1);
        }
    }
    const void* parts[2] = { &key, data };
    uint64_t sizes[2] = { 16, bytes };
    uint64_t e = ogw_data(&a->w, 2, parts, sizes);
    if (a->dedup_cap && a->dedup_n * 2 < a->dedup_cap) {
        a->dedup[h] = (DedupSlot){ key, bytes, e };
        a->dedup_n++;
    }
    return e;
}

static void store(AwArchive* a, AwProp* p, const uint64_t* e) {
    if (!vec_push(&p->stored, e[0]) || (p->ptype == ABC_ARRAY && !vec_push(&p->stored, e[1]))) a->failed = true;
}

static void sample_bytes(AwArchive* a, AwProp* p, const void* data, uint64_t bytes, uint64_t count) {
    if (!p || p->ptype == ABC_COMPOUND) return;
    Key16 key = hash128(data, bytes, (uint64_t)p->pod << 8 | (uint64_t)p->extent);
    if (p->n > 0 && count != p->prev_count) p->homogenous = false;
    if (count != 1) p->all_one = false;
    if (p->n == 0 || key.a != p->prev_key.a || key.b != p->prev_key.b || count != p->prev_count) {
        for (uint32_t k = p->last + 1; k < p->n; k++) store(a, p, p->prev_entry); // the repeats since the last change
        uint64_t e[2];
        e[0] = write_data(a, key, data, bytes);
        e[1] = OG_EMPTY_DATA;
        if (p->ptype == ABC_ARRAY && (p->pod == ABC_STRING || p->pod == ABC_WSTRING)) {
            const void* dp = &count;
            uint64_t s8 = 8;
            e[1] = ogw_data(&a->w, 1, &dp, &s8);
        }
        store(a, p, e);
        if (p->first == 0) p->first = p->n;
        p->last = p->n;
        p->prev_key = key;
        p->prev_entry[0] = e[0];
        p->prev_entry[1] = e[1];
        p->hash = hash128(&key, 16, p->hash.a ^ p->hash.b);
    }
    p->prev_count = count;
    p->n++;
    if (p->n > a->ts_max[p->ts]) a->ts_max[p->ts] = p->n;
}

void aw_sample(AwArchive* a, AwProp* p, const void* data, uint64_t count) {
    if (!p) return;
    uint64_t bytes = (uint64_t)abc_pod_size(p->pod) * (uint64_t)p->extent * count;
    if (p->pod == ABC_STRING) { // NUL-separated: count strings
        const char* s = data;
        bytes = 0;
        for (uint64_t k = 0; k < count; k++) bytes += strlen(s + bytes) + 1;
    }
    if (p->ptype == ABC_SCALAR) count = 1;
    sample_bytes(a, p, data, bytes, count);
}

void aw_sample_str(AwArchive* a, AwProp* p, const char* text) { aw_sample(a, p, text, 1); }

// --- Closing: groups and headers ---

typedef struct Bytes { uint8_t* p; size_t n, cap; bool bad; } Bytes;
static void b_put(Bytes* b, const void* d, size_t n) {
    if (b->n + n > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 256;
        while (cap < b->n + n) cap *= 2;
        uint8_t* p = realloc(b->p, cap);
        if (!p) { b->bad = true; return; }
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->n, d, n);
    b->n += n;
}
static void b_hint(Bytes* b, int hint, uint32_t v) {
    if (hint == 0) { uint8_t x = (uint8_t)v; b_put(b, &x, 1); }
    else if (hint == 1) { uint16_t x = (uint16_t)v; b_put(b, &x, 2); }
    else b_put(b, &v, 4);
}

static uint32_t meta_index(AwArchive* a, const char* m) {
    size_t n = strlen(m);
    if (n == 0) return 0;
    if (n > 255) return 0xff;
    for (int i = 0; i < a->nmeta; i++)
        if (strcmp(a->meta_index[i], m) == 0) return (uint32_t)i + 1;
    if (a->nmeta >= 254) return 0xff;
    char* d = xstrdup(m);
    if (!d) return 0xff;
    a->meta_index[a->nmeta++] = d;
    return (uint32_t)a->nmeta;
}

static uint64_t write_compound(AwArchive* a, AwProp* c);

static uint64_t write_prop_group(AwArchive* a, AwProp* p) {
    if (p->ptype == ABC_COMPOUND) return write_compound(a, p);
    // the stored list: sample 0, then first..last (the repeats after the last change are implied)
    return ogw_group(&a->w, p->stored.v, p->stored.n);
}

static uint64_t write_compound(AwArchive* a, AwProp* c) {
    uint64_t* ch = malloc(sizeof *ch * (size_t)(c->nprops + 1));
    if (!ch) { a->failed = true; return 0; }
    for (int i = 0; i < c->nprops; i++) ch[i] = write_prop_group(a, c->props[i]);
    Bytes b = { 0 };
    for (int i = 0; i < c->nprops; i++) {
        AwProp* p = c->props[i];
        uint32_t mi = meta_index(a, p->meta);
        uint32_t nl = (uint32_t)strlen(p->name), ml = (uint32_t)strlen(p->meta);
        uint32_t big = nl;
        if (mi == 0xff && ml > big) big = ml;
        uint32_t info = 0;
        bool firstlast = false;
        if (p->ptype != ABC_COMPOUND) {
            if (p->n > big) big = p->n;
            if (p->ts > big) big = p->ts;
            info |= (uint32_t)(p->ptype == ABC_SCALAR ? 1 : (p->all_one && p->n ? 3 : 2));
            info |= (uint32_t)p->pod << 4;
            if (p->ts) info |= 0x100;
            if (p->first == 0 && p->last == 0) info |= 0x800;
            else if (p->first != 1 || p->last != p->n - 1) firstlast = true, info |= 0x200;
            if (p->homogenous) info |= 0x400;
            info |= (uint32_t)p->extent << 12;
        }
        int hint = big < 256 ? 0 : big < 65536 ? 1 : 2;
        info |= (uint32_t)hint << 2;
        info |= mi << 20;
        b_put(&b, &info, 4);
        if (p->ptype != ABC_COMPOUND) {
            b_hint(&b, hint, p->n);
            if (firstlast) {
                b_hint(&b, hint, p->first);
                b_hint(&b, hint, p->last);
            }
            if (p->ts) b_hint(&b, hint, p->ts);
        }
        b_hint(&b, hint, nl);
        b_put(&b, p->name, nl);
        if (mi == 0xff) {
            b_hint(&b, hint, ml);
            b_put(&b, p->meta, ml);
        }
    }
    if (b.bad) a->failed = true;
    int n = c->nprops;
    if (b.n) {
        const void* dp = b.p;
        uint64_t sz = b.n;
        ch[n++] = ogw_data(&a->w, 1, &dp, &sz);
    }
    uint64_t g = ogw_group(&a->w, ch, (uint64_t)n);
    free(b.p);
    free(ch);
    return g;
}

static Key16 prop_hash(const AwProp* c) {
    Key16 h = c->hash;
    for (int i = 0; i < c->nprops; i++) {
        Key16 k = prop_hash(c->props[i]);
        Key16 pair[2] = { h, k };
        h = hash128(pair, sizeof pair, 7);
    }
    return h;
}

static uint64_t write_object(AwArchive* a, AwObject* o, Key16* out_hash) {
    uint64_t* ch = malloc(sizeof *ch * (size_t)(o->nchildren + 2));
    if (!ch) { a->failed = true; return 0; }
    ch[0] = write_compound(a, &o->top);
    Key16 chash = { 0, 0 };
    for (int i = 0; i < o->nchildren; i++) {
        Key16 h;
        ch[i + 1] = write_object(a, o->children[i], &h);
        Key16 pair[2] = { chash, h };
        chash = hash128(pair, sizeof pair, 11);
    }
    Bytes b = { 0 };
    for (int i = 0; i < o->nchildren; i++) {
        AwObject* c = o->children[i];
        uint32_t nl = (uint32_t)strlen(c->name);
        b_put(&b, &nl, 4);
        b_put(&b, c->name, nl);
        uint32_t mi = meta_index(a, c->meta);
        uint8_t m8 = (uint8_t)mi;
        b_put(&b, &m8, 1);
        if (mi == 0xff) {
            uint32_t ml = (uint32_t)strlen(c->meta);
            b_put(&b, &ml, 4);
            b_put(&b, c->meta, ml);
        }
    }
    Key16 phash = prop_hash(&o->top);
    b_put(&b, &phash, 16);
    b_put(&b, &chash, 16);
    if (b.bad) a->failed = true;
    const void* dp = b.p;
    uint64_t sz = b.n;
    ch[o->nchildren + 1] = ogw_data(&a->w, 1, &dp, &sz);
    uint64_t g = ogw_group(&a->w, ch, (uint64_t)o->nchildren + 2);
    Key16 pair[2] = { phash, chash };
    *out_hash = hash128(pair, sizeof pair, 13);
    free(b.p);
    free(ch);
    return g;
}

static void free_prop(AwProp* p, bool self) {
    for (int i = 0; i < p->nprops; i++) free_prop(p->props[i], true);
    free(p->props);
    free(p->name);
    free(p->meta);
    free(p->stored.v);
    if (self) free(p);
}

static void free_object(AwObject* o, bool self) {
    for (int i = 0; i < o->nchildren; i++) free_object(o->children[i], true);
    free(o->children);
    free_prop(&o->top, false);
    free(o->name);
    free(o->meta);
    if (self) free(o);
}

static void free_archive(AwArchive* a) {
    free_object(&a->top, false);
    for (uint32_t i = 0; i < a->nts; i++) free(a->ts_times[i]);
    free(a->ts_tpc);
    free(a->ts_times);
    free(a->ts_n);
    free(a->ts_max);
    free(a->dedup);
    for (int i = 0; i < a->nmeta; i++) free(a->meta_index[i]);
    free(a->meta);
    free(a);
}

bool aw_close(AwArchive* a) {
    if (!a) return false;
    uint64_t root[6];
    root[0] = 0x8000000000000000ull | 16;    // the two version blocks written by aw_create
    root[1] = 0x8000000000000000ull | 28;
    Key16 h;
    root[2] = write_object(a, &a->top, &h);
    Bytes b = { 0 };
    for (uint32_t i = 0; i < a->nts; i++) {
        b_put(&b, &a->ts_max[i], 4);
        b_put(&b, &a->ts_tpc[i], 8);
        b_put(&b, &a->ts_n[i], 4);
        b_put(&b, a->ts_times[i], 8 * (size_t)a->ts_n[i]);
    }
    const void* dp = b.p;
    uint64_t sz = b.n;
    root[4] = ogw_data(&a->w, 1, &dp, &sz);
    dp = a->meta;
    sz = strlen(a->meta);
    root[3] = ogw_data(&a->w, 1, &dp, &sz);
    b.n = 0;
    for (int i = 0; i < a->nmeta; i++) {
        uint8_t l = (uint8_t)strlen(a->meta_index[i]);
        b_put(&b, &l, 1);
        b_put(&b, a->meta_index[i], l);
    }
    dp = b.p;
    sz = b.n;
    root[5] = ogw_data(&a->w, 1, &dp, &sz);
    bool ok = !b.bad && !a->failed;
    free(b.p);
    uint64_t rg = ogw_group(&a->w, root, 6);
    ok = ogw_close(&a->w, rg) && ok;
    free_archive(a);
    return ok;
}

void aw_abort(AwArchive* a) {
    if (!a) return;
    ogw_abort(&a->w);
    free_archive(a);
}

void aw_sample_repeat(AwArchive* a, AwProp* p) {
    if (!p || p->n == 0) return;
    p->n++;
    if (p->n > a->ts_max[p->ts]) a->ts_max[p->ts] = p->n;
}

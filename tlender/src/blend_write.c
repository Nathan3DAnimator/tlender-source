#include "blend_write.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

#define CODE_DATA BLEND_CODE('D', 'A', 'T', 'A')
#define CODE_GLOB BLEND_CODE('G', 'L', 'O', 'B')
#define CODE_REND BLEND_CODE('R', 'E', 'N', 'D')
#define CODE_TEST BLEND_CODE('T', 'E', 'S', 'T')
#define CODE_DNA1 BLEND_CODE('D', 'N', 'A', '1')
#define CODE_ENDB BLEND_CODE('E', 'N', 'D', 'B')
#define CODE_USER BLEND_CODE('U', 'S', 'E', 'R')

static bool is_header_code(uint32_t c) {
    return c == CODE_GLOB || c == CODE_REND || c == CODE_TEST || c == CODE_DNA1 || c == CODE_ENDB || c == CODE_USER;
}

static void set_err(char* err, size_t cap, const char* fmt, ...) {
    if (!err || !cap) return;
    va_list a;
    va_start(a, fmt);
    vsnprintf(err, cap, fmt, a);
    va_end(a);
}

// ---------------------------------------------------------------------------
// Address map
// ---------------------------------------------------------------------------

static size_t hslot(uint64_t k, size_t cap) {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdull;
    k ^= k >> 33;
    return (size_t)k & (cap - 1);
}

static void hput(BlendWriter* w, uint64_t key, int val);

static void hgrow(BlendWriter* w) {
    size_t old = w->hcap;
    uint64_t* ok = w->hkey;
    int* ov = w->hval;
    w->hcap = old ? old * 2 : 4096;
    w->hkey = calloc(w->hcap, sizeof *w->hkey);
    w->hval = malloc(w->hcap * sizeof *w->hval);
    for (size_t i = 0; i < old; i++)
        if (ok[i]) hput(w, ok[i], ov[i]);
    free(ok);
    free(ov);
}

static void hput(BlendWriter* w, uint64_t key, int val) {
    if ((size_t)(w->count + 1) * 2 > w->hcap) hgrow(w);
    size_t i = hslot(key, w->hcap);
    while (w->hkey[i] && w->hkey[i] != key) i = (i + 1) & (w->hcap - 1);
    w->hkey[i] = key;
    w->hval[i] = val;
}

static int hget(const BlendWriter* w, uint64_t key) {
    if (!key || !w->hcap) return -1;
    size_t i = hslot(key, w->hcap);
    while (w->hkey[i]) {
        if (w->hkey[i] == key) return w->hval[i];
        i = (i + 1) & (w->hcap - 1);
    }
    return -1;
}

// ---------------------------------------------------------------------------
// Setup
// ---------------------------------------------------------------------------

bool bw_init(BlendWriter* w, const BlendFile* tpl) {
    memset(w, 0, sizeof *w);
    w->tpl = tpl;
    w->group = -1;
    w->next_addr = 0x10000;
    w->tpl_group = malloc(sizeof(int) * ((size_t)tpl->block_count + 1));
    if (!w->tpl_group) return false;
    int cur = -1;
    for (int i = 0; i < tpl->block_count; i++) {
        uint32_t c = tpl->blocks[i].code;
        if (c == CODE_DATA) w->tpl_group[i] = cur;
        else if (is_header_code(c)) w->tpl_group[i] = -1;
        else w->tpl_group[i] = cur = i;
    }
    hgrow(w);
    return true;
}

void bw_free(BlendWriter* w) {
    for (int i = 0; i < w->count; i++) free(w->blocks[i].data);
    free(w->blocks);
    free(w->tpl_group);
    free(w->hkey);
    free(w->hval);
    memset(w, 0, sizeof *w);
}

static bool debug_on(void) {
    static int on = -1;
    if (on < 0) on = getenv("TLENDER_BLEND_DEBUG") != NULL;
    return on == 1;
}

static void note_missing(BlendWriter* w, const BlendStruct* st, const char* member) {
    w->missing++;
    if (debug_on()) fprintf(stderr, "blend_write: %s.%s não existe nesta versão\n", st ? st->name : "?", member);
}

// ---------------------------------------------------------------------------
// Template lookups
// ---------------------------------------------------------------------------

static int tpl_index(const BlendFile* f, const BlendBlock* b) { return (int)(b - f->blocks); }

const BlendBlock* bw_tpl_id(const BlendWriter* w, const char* id_name) {
    const BlendFile* f = w->tpl;
    for (int i = 0; i < f->block_count; i++) {
        const BlendBlock* b = &f->blocks[i];
        if (w->tpl_group[i] != i) continue;
        BlendRef r = blend_ref_block(f, b, 0);
        BlendRef id = blend_member(r, "id");
        if (!blend_ok(id)) continue;
        const BlendField* fd = blend_field(f, id.st, "name");
        if (fd && strncmp((const char*)id.p + fd->offset, id_name, (size_t)fd->size) == 0) return b;
    }
    return NULL;
}

BlendRef bw_tpl_id_ref(const BlendWriter* w, const char* id_name) {
    const BlendBlock* b = bw_tpl_id(w, id_name);
    return b ? blend_ref_block(w->tpl, b, 0) : blend_null();
}

const BlendStruct* bw_struct(const BlendWriter* w, const char* type_name) { return blend_struct_by_name(w->tpl, type_name); }
bool bw_has_struct(const BlendWriter* w, const char* type_name) { return bw_struct(w, type_name) != NULL; }
bool bw_struct_has(const BlendWriter* w, const char* type_name, const char* member) {
    const BlendStruct* st = bw_struct(w, type_name);
    return st && blend_field(w->tpl, st, member);
}

static int struct_index(const BlendWriter* w, const BlendStruct* st) { return st ? (int)(st - w->tpl->structs) : 0; }

// ---------------------------------------------------------------------------
// Blocks
// ---------------------------------------------------------------------------

static int add_block(BlendWriter* w, uint32_t code, int sdna, size_t len, size_t nr) {
    if (w->count == w->cap) {
        int ncap = w->cap ? w->cap * 2 : 1024;
        BwBlock* nb = realloc(w->blocks, sizeof *nb * (size_t)ncap);
        if (!nb) return -1;
        w->blocks = nb;
        w->cap = ncap;
    }
    uint8_t* data = calloc(len ? len : 1, 1);
    if (!data) return -1;
    int i = w->count++;
    BwBlock* b = &w->blocks[i];
    b->code = code;
    b->sdna = sdna;
    b->addr = w->next_addr;
    w->next_addr += ((len + 15) & ~(size_t)15) + 16;
    b->len = len;
    b->nr = nr;
    b->data = data;
    b->group = (code == CODE_DATA) ? w->group : -1;
    b->mark = false;
    hput(w, b->addr, i);
    return i;
}

static BwRef ref_of(BlendWriter* w, int block, const BlendStruct* st) {
    BwRef r = { 0 };
    if (block < 0) return r;
    r.w = w;
    r.st = st;
    r.p = w->blocks[block].data;
    r.addr = w->blocks[block].addr;
    return r;
}

BwRef bw_new_id(BlendWriter* w, uint32_t code, const char* type_name) {
    const BlendStruct* st = bw_struct(w, type_name);
    if (!st) return (BwRef){ 0 };
    int i = add_block(w, code, struct_index(w, st), (size_t)st->size, 1);
    w->group = i;
    return ref_of(w, i, st);
}

BwRef bw_new(BlendWriter* w, const char* type_name, size_t nr) {
    const BlendStruct* st = bw_struct(w, type_name);
    if (!st || !nr) return (BwRef){ 0 };
    int i = add_block(w, CODE_DATA, struct_index(w, st), (size_t)st->size * nr, nr);
    return ref_of(w, i, st);
}

uint8_t* bw_raw_alloc(BlendWriter* w, size_t len, const char* sdna_type, uint64_t* addr) {
    int sdna = 0;
    if (sdna_type) {
        const BlendStruct* st = bw_struct(w, sdna_type);
        if (st && st->size && len % (size_t)st->size == 0) sdna = struct_index(w, st);
    }
    size_t nr = 1;
    if (sdna) nr = len / (size_t)w->tpl->structs[sdna].size;
    int i = add_block(w, CODE_DATA, sdna, len, nr);
    if (i < 0) {
        *addr = 0;
        return NULL;
    }
    *addr = w->blocks[i].addr;
    return w->blocks[i].data;
}

uint64_t bw_raw(BlendWriter* w, const void* data, size_t len, const char* sdna_type) {
    uint64_t a = 0;
    uint8_t* p = bw_raw_alloc(w, len, sdna_type, &a);
    if (p && data && len) memcpy(p, data, len);
    return a;
}

uint64_t bw_string(BlendWriter* w, const char* s) { return bw_raw(w, s, strlen(s) + 1, NULL); }

BwRef bw_new_header(BlendWriter* w, uint32_t code, const char* type_name, const void* raw, size_t raw_len) {
    if (type_name) {
        const BlendStruct* st = bw_struct(w, type_name);
        if (!st) return (BwRef){ 0 };
        int i = add_block(w, code, struct_index(w, st), (size_t)st->size, 1);
        if (i >= 0) w->blocks[i].group = -1;
        return ref_of(w, i, st);
    }
    int i = add_block(w, code, 0, raw_len, 1);
    if (i < 0) return (BwRef){ 0 };
    w->blocks[i].group = -1;
    if (raw) memcpy(w->blocks[i].data, raw, raw_len);
    BwRef r = ref_of(w, i, NULL);
    return r;
}

BwBlock* bw_block_at(BlendWriter* w, uint64_t addr) {
    int i = hget(w, addr);
    return i >= 0 ? &w->blocks[i] : NULL;
}

void bw_set_group(BlendWriter* w, BwRef id) {
    int i = hget(w, id.addr);
    if (i >= 0) w->group = i;
}

int bw_group(const BlendWriter* w) { return w->group; }
void bw_set_group_index(BlendWriter* w, int group) { w->group = group; }

BwRef bw_elem(BwRef r, size_t index) {
    if (!bw_ok(r)) return r;
    int i = hget(r.w, r.addr);
    if (i < 0 || (index + 1) * (size_t)r.st->size > r.w->blocks[i].len) return (BwRef){ 0 };
    r.p += index * (size_t)r.st->size;
    r.addr += index * (size_t)r.st->size;
    return r;
}

BwRef bw_at(BlendWriter* w, uint64_t addr, const char* type_name) {
    int i = hget(w, addr);
    if (i < 0) return (BwRef){ 0 };
    const BlendStruct* st = type_name ? bw_struct(w, type_name) : (w->blocks[i].sdna ? &w->tpl->structs[w->blocks[i].sdna] : NULL);
    if (!st || (size_t)st->size > w->blocks[i].len) return (BwRef){ 0 };
    return ref_of(w, i, st);
}

// ---------------------------------------------------------------------------
// Clone
// ---------------------------------------------------------------------------

typedef struct Clone {
    BlendWriter* w;
    const char* skip;
    BwIdMap map;
    void* user;
    int group;          // template group being cloned
    int* memo_src;      // template block index -> output block index (pairs)
    int* memo_dst;
    int memo_count, memo_cap;
} Clone;

static bool skip_has(const char* skip, const char* st, const char* field) {
    if (!skip) return false;
    size_t fl = strlen(field), sl = strlen(st);
    const char* p = skip;
    while (*p) {
        while (*p == ' ') p++;
        const char* e = p;
        while (*e && *e != ' ') e++;
        size_t n = (size_t)(e - p);
        if (n) {
            const char* dot = memchr(p, '.', n);
            if (dot) {
                size_t pre = (size_t)(dot - p), post = n - pre - 1;
                bool st_ok = pre == 0 || (pre == sl && strncmp(p, st, sl) == 0);
                if (st_ok && post == fl && strncmp(dot + 1, field, fl) == 0) return true;
            }
        }
        p = e;
    }
    return false;
}

static int memo_find(const Clone* c, int src) {
    for (int i = c->memo_count - 1; i >= 0; i--)
        if (c->memo_src[i] == src) return c->memo_dst[i];
    return -1;
}

static void memo_add(Clone* c, int src, int dst) {
    if (c->memo_count == c->memo_cap) {
        c->memo_cap = c->memo_cap ? c->memo_cap * 2 : 64;
        c->memo_src = realloc(c->memo_src, sizeof(int) * (size_t)c->memo_cap);
        c->memo_dst = realloc(c->memo_dst, sizeof(int) * (size_t)c->memo_cap);
    }
    c->memo_src[c->memo_count] = src;
    c->memo_dst[c->memo_count++] = dst;
}

static uint64_t rd_ptr(const uint8_t* p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}
static void wr_ptr(uint8_t* p, uint64_t v) { memcpy(p, &v, 8); }

static int clone_block(Clone* c, int src);

// Template block holding exactly this address (Blender 4.x/5.x pointers name block starts), or -1.
static int tpl_block_exact(const BlendFile* f, uint64_t v) {
    size_t off = 0;
    const BlendBlock* b = blend_block_at(f, v, &off);
    if (!b || off) return -1;
    return tpl_index(f, b);
}

static uint64_t clone_resolve(Clone* c, uint64_t v) {
    if (!v) return 0;
    const BlendFile* f = c->w->tpl;
    int b = tpl_block_exact(f, v);
    if (b < 0) return 0;
    int done = memo_find(c, b); // already cloned (the root ID itself: owner_id of embedded IDs)
    if (done >= 0) return c->w->blocks[done].addr;
    if (c->w->tpl_group[b] == b) return c->map ? c->map(c->user, v) : 0; // an ID
    if (f->blocks[b].code != CODE_DATA || c->w->tpl_group[b] != c->group) return 0;
    int d = clone_block(c, b);
    return d >= 0 ? c->w->blocks[d].addr : 0;
}

static int clone_ptr_array(Clone* c, int src) {
    int d = memo_find(c, src);
    if (d >= 0) return d;
    const BlendBlock* b = &c->w->tpl->blocks[src];
    d = add_block(c->w, CODE_DATA, b->sdna, b->len, b->nr);
    if (d < 0) return -1;
    memo_add(c, src, d);
    size_t n = b->len / 8;
    for (size_t i = 0; i < n; i++) {
        uint64_t nv = clone_resolve(c, rd_ptr(b->data + i * 8));
        wr_ptr(c->w->blocks[d].data + i * 8, nv);
    }
    return d;
}

static void clone_fix_struct(Clone* c, const BlendStruct* st, uint8_t* p) {
    const BlendFile* f = c->w->tpl;
    for (int k = 0; k < st->field_count; k++) {
        const BlendField* fd = &st->fields[k];
        uint8_t* q = p + fd->offset;
        bool id_link = strcmp(st->name, "ID") == 0 && (strcmp(fd->name, "next") == 0 || strcmp(fd->name, "prev") == 0 ||
                                                         strcmp(fd->name, "newid") == 0 || strcmp(fd->name, "orig_id") == 0);
        if (id_link || skip_has(c->skip, st->name, fd->name) || strcmp(fd->name, "sharing_info") == 0) {
            memset(q, 0, (size_t)fd->size);
            continue;
        }
        if (fd->func) {
            memset(q, 0, (size_t)fd->size);
            continue;
        }
        if (fd->ptr_level == 1) {
            for (int i = 0; i < fd->count; i++) wr_ptr(q + i * 8, clone_resolve(c, rd_ptr(q + i * 8)));
        } else if (fd->ptr_level >= 2) {
            for (int i = 0; i < fd->count; i++) {
                uint64_t v = rd_ptr(q + i * 8);
                int b = v ? tpl_block_exact(f, v) : -1;
                uint64_t nv = 0;
                if (b >= 0 && f->blocks[b].code == CODE_DATA && c->w->tpl_group[b] == c->group) {
                    int d = clone_ptr_array(c, b);
                    nv = d >= 0 ? c->w->blocks[d].addr : 0;
                }
                wr_ptr(q + i * 8, nv);
            }
        } else {
            int s = f->struct_of_type[fd->type];
            if (s >= 0)
                for (int i = 0; i < fd->count; i++) clone_fix_struct(c, &f->structs[s], q + (size_t)i * (size_t)f->structs[s].size);
        }
    }
}

static int clone_block(Clone* c, int src) {
    int d = memo_find(c, src);
    if (d >= 0) return d;
    const BlendBlock* b = &c->w->tpl->blocks[src];
    d = add_block(c->w, CODE_DATA, b->sdna, b->len, b->nr);
    if (d < 0) return -1;
    memcpy(c->w->blocks[d].data, b->data, b->len);
    memo_add(c, src, d);
    if (b->sdna > 0) {
        const BlendStruct* st = &c->w->tpl->structs[b->sdna];
        size_t n = st->size ? b->len / (size_t)st->size : 0;
        for (size_t i = 0; i < n; i++) clone_fix_struct(c, st, c->w->blocks[d].data + i * (size_t)st->size);
    }
    return d;
}

BwRef bw_clone(BlendWriter* w, BlendRef src, uint32_t code, const char* skip, BwIdMap map, void* user) {
    if (!blend_ok(src) || !src.block) return (BwRef){ 0 };
    const BlendFile* f = w->tpl;
    int sb = tpl_index(f, src.block);
    Clone c = { w, skip, map, user, w->tpl_group[sb], NULL, NULL, 0, 0 };
    size_t off = (size_t)(src.p - src.block->data);
    int d;
    if (code) { // a new ID: its block starts a group
        d = add_block(w, code, struct_index(w, src.st), (size_t)src.st->size, 1);
        if (d < 0) return (BwRef){ 0 };
        w->blocks[d].group = -1;
        w->group = d;
        memcpy(w->blocks[d].data, src.p, (size_t)src.st->size);
        if (off == 0) memo_add(&c, sb, d);
        clone_fix_struct(&c, src.st, w->blocks[d].data);
    } else if (off == 0 && src.block->len == (size_t)src.st->size) {
        d = clone_block(&c, sb);
    } else { // one element of an array block
        d = add_block(w, CODE_DATA, struct_index(w, src.st), (size_t)src.st->size, 1);
        if (d < 0) return (BwRef){ 0 };
        memcpy(w->blocks[d].data, src.p, (size_t)src.st->size);
        clone_fix_struct(&c, src.st, w->blocks[d].data);
    }
    free(c.memo_src);
    free(c.memo_dst);
    return ref_of(w, d, src.st);
}

BwRef bw_clone_id(BlendWriter* w, const char* tpl_id_name, const char* skip, BwIdMap map, void* user) {
    const BlendBlock* b = bw_tpl_id(w, tpl_id_name);
    if (!b) return (BwRef){ 0 };
    return bw_clone(w, blend_ref_block(w->tpl, b, 0), b->code, skip, map, user);
}

// ---------------------------------------------------------------------------
// Members
// ---------------------------------------------------------------------------

static const BlendField* field_of(BwRef r, const char* member) {
    if (!bw_ok(r)) return NULL;
    const BlendField* fd = blend_field(r.w->tpl, r.st, member);
    if (!fd) note_missing(r.w, r.st, member);
    return fd;
}

bool bw_has(BwRef r, const char* member) { return bw_ok(r) && blend_field(r.w->tpl, r.st, member) != NULL; }

BwRef bw_member(BwRef r, const char* member) { return bw_member_elem(r, member, 0); }

BwRef bw_member_elem(BwRef r, const char* member, int index) {
    const BlendField* fd = field_of(r, member);
    if (!fd || fd->ptr_level || fd->func || index < 0 || index >= fd->count) return (BwRef){ 0 };
    int s = r.w->tpl->struct_of_type[fd->type];
    if (s < 0) return (BwRef){ 0 };
    BwRef o = r;
    o.st = &r.w->tpl->structs[s];
    o.p = r.p + fd->offset + (size_t)index * (size_t)o.st->size;
    o.addr = r.addr + (uint64_t)fd->offset + (uint64_t)index * (uint64_t)o.st->size;
    return o;
}

static void put_num(const BlendFile* f, const BlendField* fd, uint8_t* q, double v) {
    const char* tn = blend_type_name(f, fd->type);
    if (strcmp(tn, "float") == 0) {
        float x = (float)v;
        memcpy(q, &x, 4);
        return;
    }
    if (strcmp(tn, "double") == 0) {
        memcpy(q, &v, 8);
        return;
    }
    long long i = (long long)(v < 0 ? v - 0.5 : v + 0.5);
    if (v != v) i = 0;
    switch (fd->elem_size) {
    case 1: { uint8_t x = (uint8_t)i; memcpy(q, &x, 1); break; }
    case 2: { uint16_t x = (uint16_t)i; memcpy(q, &x, 2); break; }
    case 4: { uint32_t x = (uint32_t)i; memcpy(q, &x, 4); break; }
    case 8: { uint64_t x = (uint64_t)i; memcpy(q, &x, 8); break; }
    default: break;
    }
}

static double get_num(const BlendFile* f, const BlendField* fd, const uint8_t* q) {
    const char* tn = blend_type_name(f, fd->type);
    if (strcmp(tn, "float") == 0) { float x; memcpy(&x, q, 4); return x; }
    if (strcmp(tn, "double") == 0) { double x; memcpy(&x, q, 8); return x; }
    bool u = tn[0] == 'u' || strcmp(tn, "bool") == 0 || strcmp(tn, "char") == 0;
    switch (fd->elem_size) {
    case 1: return u ? (double)q[0] : (double)(int8_t)q[0];
    case 2: { uint16_t x; memcpy(&x, q, 2); return u ? (double)x : (double)(int16_t)x; }
    case 4: { uint32_t x; memcpy(&x, q, 4); return u ? (double)x : (double)(int32_t)x; }
    case 8: { uint64_t x; memcpy(&x, q, 8); return u ? (double)x : (double)(int64_t)x; }
    default: return 0;
    }
}

bool bw_set_num(BwRef r, const char* member, int index, double v) {
    const BlendField* fd = field_of(r, member);
    if (!fd || fd->ptr_level || fd->func || index < 0 || index >= fd->count) return false;
    if (r.w->tpl->struct_of_type[fd->type] >= 0) return false;
    put_num(r.w->tpl, fd, r.p + fd->offset + (size_t)index * (size_t)fd->elem_size, v);
    return true;
}

bool bw_set_fv(BwRef r, const char* member, const float* v, int n) {
    const BlendField* fd = field_of(r, member);
    if (!fd || fd->ptr_level || fd->func || r.w->tpl->struct_of_type[fd->type] >= 0) return false;
    for (int i = 0; i < n && i < fd->count; i++) put_num(r.w->tpl, fd, r.p + fd->offset + (size_t)i * (size_t)fd->elem_size, v[i]);
    return true;
}

bool bw_set_str(BwRef r, const char* member, const char* s) {
    const BlendField* fd = field_of(r, member);
    if (!fd) return false;
    if (fd->ptr_level == 1) { // char*: its own block
        return bw_set_ptr(r, member, 0, s && s[0] ? bw_string(r.w, s) : 0);
    }
    if (fd->ptr_level || fd->elem_size != 1) return false;
    uint8_t* q = r.p + fd->offset;
    memset(q, 0, (size_t)fd->size);
    size_t n = strlen(s);
    if (n >= (size_t)fd->size) n = (size_t)fd->size - 1;
    // Never cut a UTF-8 sequence in half
    while (n > 0 && ((uint8_t)s[n] & 0xC0) == 0x80) n--;
    memcpy(q, s, n);
    return true;
}

bool bw_set_ptr(BwRef r, const char* member, int index, uint64_t addr) {
    const BlendField* fd = field_of(r, member);
    if (!fd || !(fd->ptr_level || fd->func) || index < 0 || index >= fd->count) return false;
    wr_ptr(r.p + fd->offset + (size_t)index * 8, addr);
    return true;
}

bool bw_set_flag(BwRef r, const char* member, long long bit, bool on) {
    const BlendField* fd = field_of(r, member);
    if (!fd || fd->ptr_level || fd->func) return false;
    long long v = (long long)get_num(r.w->tpl, fd, r.p + fd->offset);
    v = on ? (v | bit) : (v & ~bit);
    put_num(r.w->tpl, fd, r.p + fd->offset, (double)v);
    return true;
}

double bw_get_num(BwRef r, const char* member, int index, double def) {
    const BlendField* fd = field_of(r, member);
    if (!fd || fd->ptr_level || fd->func || index < 0 || index >= fd->count) return def;
    if (r.w->tpl->struct_of_type[fd->type] >= 0) return def;
    return get_num(r.w->tpl, fd, r.p + fd->offset + (size_t)index * (size_t)fd->elem_size);
}

uint64_t bw_get_ptr(BwRef r, const char* member, int index) {
    const BlendField* fd = field_of(r, member);
    if (!fd || !(fd->ptr_level || fd->func) || index < 0 || index >= fd->count) return 0;
    return rd_ptr(r.p + fd->offset + (size_t)index * 8);
}

BwRef bw_deref(BwRef r, const char* member, const char* type_name) {
    uint64_t a = bw_get_ptr(r, member, 0);
    if (!a) return (BwRef){ 0 };
    if (!type_name) { // the block's own type (a derived struct: IDPropertyUIDataFloat for an IDPropertyUIData*)
        BwBlock* b = bw_block_at(r.w, a);
        if (b && b->sdna > 0) return bw_at(r.w, a, NULL);
        const BlendField* fd = blend_field(r.w->tpl, r.st, member);
        int s = fd ? r.w->tpl->struct_of_type[fd->type] : -1;
        if (s >= 0) type_name = r.w->tpl->structs[s].name;
    }
    return bw_at(r.w, a, type_name);
}

void bw_zero(BwRef r, const char* member) {
    const BlendField* fd = field_of(r, member);
    if (fd) memset(r.p + fd->offset, 0, (size_t)fd->size);
}

void bw_set_id_name(BwRef id, const char* code2, const char* name) {
    BwRef idm = bw_member(id, "id");
    if (!bw_ok(idm)) idm = id;
    char buf[300];
    snprintf(buf, sizeof buf, "%s%s", code2, name);
    bw_set_str(idm, "name", buf);
}

void bw_list_clear(BwRef owner, const char* listbase) { bw_zero(owner, listbase); }

// The struct holding a list element's next / prev: itself, or its first member (HookModifierData starts with a
// ModifierData that has them).
static BwRef list_link(BwRef elem) {
    while (bw_ok(elem) && !blend_field(elem.w->tpl, elem.st, "next") && elem.st->field_count > 0) {
        const BlendField* fd = &elem.st->fields[0];
        int s = elem.w->tpl->struct_of_type[fd->type];
        if (fd->ptr_level || fd->func || s < 0) return (BwRef){ 0 };
        elem.st = &elem.w->tpl->structs[s];
    }
    return elem;
}

void bw_list_append(BwRef owner, const char* listbase, BwRef elem) {
    BwRef lb = bw_member(owner, listbase);
    BwRef link = list_link(elem);
    if (!bw_ok(lb) || !bw_ok(link)) return;
    uint64_t last = bw_get_ptr(lb, "last", 0);
    bw_set_ptr(link, "next", 0, 0);
    bw_set_ptr(link, "prev", 0, last);
    if (last) {
        BwRef l = list_link(bw_at(owner.w, last, NULL)); // the previous element as its own type (a list of modifiers mixes them)
        if (bw_ok(l)) bw_set_ptr(l, "next", 0, elem.addr);
    } else {
        bw_set_ptr(lb, "first", 0, elem.addr);
    }
    bw_set_ptr(lb, "last", 0, elem.addr);
}

uint64_t bw_ptr_array(BlendWriter* w, const uint64_t* addrs, size_t n) {
    if (!n) return 0;
    return bw_raw(w, addrs, n * 8, NULL);
}

// ---------------------------------------------------------------------------
// Writing
// ---------------------------------------------------------------------------

typedef struct Out {
    uint8_t* buf;
    size_t len, cap;
    bool fail;
} Out;

static void out_put(Out* o, const void* p, size_t n) {
    if (o->fail) return;
    if (o->len + n > o->cap) {
        size_t nc = o->cap ? o->cap : 1 << 20;
        while (nc < o->len + n) nc *= 2;
        uint8_t* nb = realloc(o->buf, nc);
        if (!nb) {
            o->fail = true;
            return;
        }
        o->buf = nb;
        o->cap = nc;
    }
    memcpy(o->buf + o->len, p, n);
    o->len += n;
}

static bool tpl_large(const BlendFile* f) { return f->buf[7] >= '0' && f->buf[7] <= '9'; }

static void out_bhead(Out* o, bool large, uint32_t code, int sdna, uint64_t old, size_t len, size_t nr) {
    if (large) {
        uint8_t h[32];
        int64_t l = (int64_t)len, n = (int64_t)nr;
        memcpy(h, &code, 4);
        memcpy(h + 4, &sdna, 4);
        memcpy(h + 8, &old, 8);
        memcpy(h + 16, &l, 8);
        memcpy(h + 24, &n, 8);
        out_put(o, h, 32);
    } else {
        uint8_t h[24];
        int32_t l = (int32_t)len, n = (int32_t)nr;
        memcpy(h, &code, 4);
        memcpy(h + 4, &l, 4);
        memcpy(h + 8, &old, 8);
        memcpy(h + 16, &sdna, 4);
        memcpy(h + 20, &n, 4);
        out_put(o, h, 24);
    }
}

static void mark_from(BlendWriter* w, int block, int group, int* stack, int* sp);

static void mark_struct(BlendWriter* w, const BlendStruct* st, const uint8_t* p, int group, int* stack, int* sp) {
    const BlendFile* f = w->tpl;
    for (int k = 0; k < st->field_count; k++) {
        const BlendField* fd = &st->fields[k];
        const uint8_t* q = p + fd->offset;
        if (fd->func) continue;
        if (fd->ptr_level >= 1) {
            for (int i = 0; i < fd->count; i++) {
                int b = hget(w, rd_ptr(q + i * 8));
                if (b < 0 || w->blocks[b].group != group || w->blocks[b].mark) continue;
                w->blocks[b].mark = true;
                if (fd->ptr_level >= 2) { // an array of pointers: each one
                    size_t n = w->blocks[b].len / 8;
                    for (size_t e = 0; e < n; e++) {
                        int t = hget(w, rd_ptr(w->blocks[b].data + e * 8));
                        if (t >= 0 && w->blocks[t].group == group && !w->blocks[t].mark) {
                            w->blocks[t].mark = true;
                            stack[(*sp)++] = t;
                        }
                    }
                } else {
                    stack[(*sp)++] = b;
                }
            }
        } else {
            int s = f->struct_of_type[fd->type];
            if (s >= 0)
                for (int i = 0; i < fd->count; i++)
                    mark_struct(w, &f->structs[s], q + (size_t)i * (size_t)f->structs[s].size, group, stack, sp);
        }
    }
}

static void mark_from(BlendWriter* w, int block, int group, int* stack, int* sp) {
    const BwBlock* b = &w->blocks[block];
    if (b->sdna <= 0) return;
    const BlendStruct* st = &w->tpl->structs[b->sdna];
    size_t n = st->size ? b->len / (size_t)st->size : 0;
    for (size_t i = 0; i < n; i++) mark_struct(w, st, b->data + i * (size_t)st->size, group, stack, sp);
}

static void mark_all(BlendWriter* w) {
    int* stack = malloc(sizeof(int) * ((size_t)w->count + 1));
    for (int i = 0; i < w->count; i++) w->blocks[i].mark = false;
    for (int i = 0; i < w->count; i++) {
        if (w->blocks[i].code == CODE_DATA || w->blocks[i].group != -1 || is_header_code(w->blocks[i].code)) continue;
        int sp = 0;
        w->blocks[i].mark = true;
        stack[sp++] = i;
        while (sp) {
            int b = stack[--sp];
            mark_from(w, b, i, stack, &sp);
        }
    }
    free(stack);
}

uint8_t* bw_write_memory(BlendWriter* w, size_t* size) {
    const BlendFile* f = w->tpl;
    bool large = tpl_large(f);
    Out o = { 0 };
    out_put(&o, f->buf, large ? 17 : 12); // the template's header: version, pointer size, endianness
    mark_all(w);
    for (int i = 0; i < w->count; i++) { // header blocks first (REND, GLOB)
        const BwBlock* b = &w->blocks[i];
        if (!is_header_code(b->code)) continue;
        out_bhead(&o, large, b->code, b->sdna, b->addr, b->len, b->nr);
        out_put(&o, b->data, b->len);
    }
    // IDs, each followed by its reached DATA blocks (in creation order)
    int* by_group = malloc(sizeof(int) * ((size_t)w->count + 1));
    int* first = malloc(sizeof(int) * ((size_t)w->count + 1));
    for (int i = 0; i < w->count; i++) first[i] = -1;
    for (int i = w->count - 1; i >= 0; i--) {
        const BwBlock* b = &w->blocks[i];
        if (b->code != CODE_DATA || b->group < 0 || !b->mark) continue;
        by_group[i] = first[b->group];
        first[b->group] = i;
    }
    for (int i = 0; i < w->count; i++) {
        const BwBlock* b = &w->blocks[i];
        if (b->code == CODE_DATA || is_header_code(b->code)) continue;
        out_bhead(&o, large, b->code, b->sdna, b->addr, b->len, b->nr);
        out_put(&o, b->data, b->len);
        for (int d = first[i]; d >= 0; d = by_group[d]) {
            const BwBlock* db = &w->blocks[d];
            out_bhead(&o, large, db->code, db->sdna, db->addr, db->len, db->nr);
            out_put(&o, db->data, db->len);
        }
    }
    free(by_group);
    free(first);
    for (int i = 0; i < f->block_count; i++) {
        const BlendBlock* b = &f->blocks[i];
        if (b->code != CODE_DNA1) continue;
        out_bhead(&o, large, CODE_DNA1, 0, w->next_addr, b->len, 1);
        out_put(&o, b->data, b->len);
        break;
    }
    out_bhead(&o, large, CODE_ENDB, 0, 0, 0, 0);
    if (o.fail) {
        free(o.buf);
        return NULL;
    }
    *size = o.len;
    return o.buf;
}

bool bw_write_file(BlendWriter* w, const char* path, char* err, size_t err_cap) {
    size_t n = 0;
    uint8_t* data = bw_write_memory(w, &n);
    if (!data) {
        set_err(err, err_cap, N_("Memória insuficiente."));
        return false;
    }
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* fp = tl_fopen(tmp, "wb");
    if (!fp) {
        free(data);
        set_err(err, err_cap, N_("Não foi possível criar o arquivo."));
        return false;
    }
    bool ok = fwrite(data, 1, n, fp) == n;
    ok = fclose(fp) == 0 && ok;
    free(data);
    if (!ok) {
        tl_remove_file(tmp);
        set_err(err, err_cap, N_("Erro ao gravar o arquivo."));
        return false;
    }
    if (!tl_replace_file(tmp, path)) {
        tl_remove_file(tmp);
        set_err(err, err_cap, N_("Não foi possível substituir o arquivo."));
        return false;
    }
    return true;
}

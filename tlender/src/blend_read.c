#include "blend_read.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"
#include "zstd.h"

#ifdef _WIN32
#define tl_fseek64 _fseeki64
#define tl_ftell64 _ftelli64
#else
#define tl_fseek64 fseeko
#define tl_ftell64 ftello
#endif

static void set_err(char* err, size_t cap, const char* fmt, ...) {
    if (!err || !cap) return;
    va_list a;
    va_start(a, fmt);
    vsnprintf(err, cap, fmt, a);
    va_end(a);
}

// ---------------------------------------------------------------------------
// Byte order
// ---------------------------------------------------------------------------

static uint16_t rd16(const BlendFile* f, const uint8_t* p) {
    return f->big_endian ? (uint16_t)((p[0] << 8) | p[1]) : (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const BlendFile* f, const uint8_t* p) {
    if (f->big_endian) return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const BlendFile* f, const uint8_t* p) {
    uint64_t a = rd32(f, p), b = rd32(f, p + 4);
    return f->big_endian ? (a << 32) | b : (b << 32) | a;
}

uint64_t blend_read_ptr(const BlendFile* f, const uint8_t* p) { return f->ptr_size == 8 ? rd64(f, p) : rd32(f, p); }
int32_t blend_read_i32(const BlendFile* f, const uint8_t* p) { return (int32_t)rd32(f, p); }
float blend_read_f32(const BlendFile* f, const uint8_t* p) {
    uint32_t u = rd32(f, p);
    float v;
    memcpy(&v, &u, 4);
    return v;
}

// ---------------------------------------------------------------------------
// Decompression
// ---------------------------------------------------------------------------

#define ZSTD_SEEKABLE_MAGIC 0x8F92EAB1u

// Total decompressed size from the seek table Blender appends (zstd "seekable format"), or 0 if absent.
static size_t seek_table_size(const uint8_t* data, size_t size) {
    if (size < 9) return 0;
    const uint8_t* foot = data + size - 9;
    uint32_t frames = (uint32_t)foot[0] | ((uint32_t)foot[1] << 8) | ((uint32_t)foot[2] << 16) | ((uint32_t)foot[3] << 24);
    uint8_t desc = foot[4];
    uint32_t magic = (uint32_t)foot[5] | ((uint32_t)foot[6] << 8) | ((uint32_t)foot[7] << 16) | ((uint32_t)foot[8] << 24);
    if (magic != ZSTD_SEEKABLE_MAGIC) return 0;
    size_t entry = (desc & 0x80) ? 12 : 8;
    if ((size_t)frames * entry + 9 > size) return 0;
    const uint8_t* e = foot - (size_t)frames * entry;
    uint64_t total = 0;
    for (uint32_t i = 0; i < frames; i++, e += entry)
        total += (uint32_t)e[4] | ((uint32_t)e[5] << 8) | ((uint32_t)e[6] << 16) | ((uint32_t)e[7] << 24);
    return (size_t)total;
}

// A8: the frames of Blender's zstd "seekable format" are independent: with the seek table each one decompresses on
// its own thread straight into its place in the output. Any inconsistency (sizes that do not add up, a frame that does
// not fill its slot) gives NULL and the caller falls back to the stream.
typedef struct ZFrame {
    const uint8_t* src;
    size_t csize;
    uint8_t* dst;
    size_t dsize;
    int ok;
} ZFrame;

static void zframe_job(void* arg, int i) {
    ZFrame* z = (ZFrame*)arg + i;
    size_t r = ZSTD_decompress(z->dst, z->dsize, z->src, z->csize);
    z->ok = !ZSTD_isError(r) && r == z->dsize;
}

static uint8_t* zstd_decompress_seekable(const uint8_t* src, size_t src_size, size_t* out_size) {
    if (src_size < 17) return NULL;
    const uint8_t* foot = src + src_size - 9;
    uint32_t frames = (uint32_t)foot[0] | ((uint32_t)foot[1] << 8) | ((uint32_t)foot[2] << 16) | ((uint32_t)foot[3] << 24);
    uint8_t desc = foot[4];
    uint32_t magic = (uint32_t)foot[5] | ((uint32_t)foot[6] << 8) | ((uint32_t)foot[7] << 16) | ((uint32_t)foot[8] << 24);
    if (magic != ZSTD_SEEKABLE_MAGIC || frames < 2 || frames > (1u << 24)) return NULL;
    size_t entry = (desc & 0x80) ? 12 : 8;
    size_t table = (size_t)frames * entry + 9 + 8; // + the skippable frame's header
    if (table > src_size) return NULL;
    const uint8_t* e = foot - (size_t)frames * entry;
    ZFrame* z = malloc(sizeof *z * frames);
    if (!z) return NULL;
    size_t cpos = 0, dpos = 0;
    for (uint32_t i = 0; i < frames; i++, e += entry) {
        z[i].csize = (uint32_t)e[0] | ((uint32_t)e[1] << 8) | ((uint32_t)e[2] << 16) | ((uint32_t)e[3] << 24);
        z[i].dsize = (uint32_t)e[4] | ((uint32_t)e[5] << 8) | ((uint32_t)e[6] << 16) | ((uint32_t)e[7] << 24);
        z[i].src = src + cpos;
        z[i].ok = 0;
        cpos += z[i].csize;
        dpos += z[i].dsize;
    }
    if (cpos + table > src_size) { // the frames do not fit before the table
        free(z);
        return NULL;
    }
    uint8_t* out = malloc(dpos + 1);
    if (!out) {
        free(z);
        return NULL;
    }
    size_t at = 0;
    for (uint32_t i = 0; i < frames; i++) z[i].dst = out + at, at += z[i].dsize;
    tl_parallel_for((int)frames, zframe_job, z);
    bool ok = true;
    for (uint32_t i = 0; i < frames && ok; i++) ok = z[i].ok != 0;
    free(z);
    if (!ok) {
        free(out);
        return NULL;
    }
    *out_size = dpos;
    return out;
}

static uint8_t* zstd_decompress_all(const uint8_t* src, size_t src_size, size_t* out_size, char* err, size_t err_cap) {
    bool off = getenv("TLENDER_A8_OFF") != NULL; // the serial stream, as before A8 (the test compares both)
    uint8_t* par = off ? NULL : zstd_decompress_seekable(src, src_size, out_size); // A8: the frames on every core
    if (par) return par;
    size_t cap = seek_table_size(src, src_size);
    bool exact = cap > 0;
    if (!cap) {
        unsigned long long fs = ZSTD_getFrameContentSize(src, src_size);
        cap = (fs != ZSTD_CONTENTSIZE_UNKNOWN && fs != ZSTD_CONTENTSIZE_ERROR) ? (size_t)fs : src_size * 4;
    }
    if (cap < 4096) cap = 4096;
    uint8_t* out = malloc(cap + 1);
    ZSTD_DStream* ds = ZSTD_createDStream();
    if (!out || !ds) {
        free(out);
        ZSTD_freeDStream(ds);
        set_err(err, err_cap, TR("Memória insuficiente."));
        return NULL;
    }
    ZSTD_initDStream(ds);
    ZSTD_inBuffer in = { src, src_size, 0 };
    size_t len = 0;
    for (;;) {
        if (len == cap) {
            if (exact) { // seek table was wrong: keep going anyway
                exact = false;
            }
            size_t ncap = cap * 2;
            uint8_t* n = realloc(out, ncap + 1);
            if (!n) {
                free(out);
                ZSTD_freeDStream(ds);
                set_err(err, err_cap, TR("Memória insuficiente."));
                return NULL;
            }
            out = n;
            cap = ncap;
        }
        ZSTD_outBuffer ob = { out, cap, len };
        size_t r = ZSTD_decompressStream(ds, &ob, &in);
        len = ob.pos;
        if (ZSTD_isError(r)) {
            free(out);
            ZSTD_freeDStream(ds);
            set_err(err, err_cap, TR("Arquivo compactado corrompido (%s)."), ZSTD_getErrorName(r));
            return NULL;
        }
        if (in.pos >= in.size && ob.pos < ob.size) break; // all input consumed and nothing more to flush
    }
    ZSTD_freeDStream(ds);
    *out_size = len;
    return out;
}

// Inflate (RFC 1951) inside gzip (RFC 1952): the compressed files of Blender 2.8x-2.9x (3.0 moved to zstd). Canonical
// Huffman codes decoded a bit at a time, as zlib's puff does.
typedef struct Inflate {
    const uint8_t* in;
    size_t in_len, pos;
    uint32_t bitbuf;
    int bitcnt;
    uint8_t* out;
    size_t len, cap;
    bool bad;
} Inflate;

typedef struct Huffman {
    uint16_t count[16];   // codes of each length
    uint16_t symbol[320]; // symbols ordered by code
} Huffman;

static int inf_bits(Inflate* s, int need) {
    uint32_t val = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->pos >= s->in_len) {
            s->bad = true;
            return 0;
        }
        val |= (uint32_t)s->in[s->pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = val >> need;
    s->bitcnt -= need;
    return (int)(val & ((1u << need) - 1));
}

static bool inf_put(Inflate* s, uint8_t b) {
    if (s->len == s->cap) {
        size_t nc = s->cap ? s->cap * 2 : 1 << 20;
        uint8_t* n = realloc(s->out, nc + 1);
        if (!n) return false;
        s->out = n;
        s->cap = nc;
    }
    s->out[s->len++] = b;
    return true;
}

static void huff_build(Huffman* h, const uint8_t* lengths, int n) {
    uint16_t offs[16];
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++) h->count[lengths[i]]++;
    h->count[0] = 0;
    offs[1] = 0;
    for (int len = 1; len < 15; len++) offs[len + 1] = (uint16_t)(offs[len] + h->count[len]);
    for (int i = 0; i < n; i++)
        if (lengths[i]) h->symbol[offs[lengths[i]]++] = (uint16_t)i;
}

static int huff_decode(Inflate* s, const Huffman* h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        code |= inf_bits(s, 1);
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
        if (s->bad) return -1;
    }
    s->bad = true;
    return -1;
}

static bool inf_codes(Inflate* s, const Huffman* lencode, const Huffman* distcode) {
    static const uint16_t lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99,
                                        115, 131, 163, 195, 227, 258 };
    static const uint8_t lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static const uint16_t dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025,
                                        1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    static const uint8_t dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12,
                                      13, 13 };
    for (;;) {
        int sym = huff_decode(s, lencode);
        if (sym < 0 || s->bad) return false;
        if (sym < 256) {
            if (!inf_put(s, (uint8_t)sym)) return false;
        } else if (sym == 256) {
            return true;
        } else {
            sym -= 257;
            if (sym >= 29) return false;
            int len = lbase[sym] + inf_bits(s, lext[sym]);
            int ds = huff_decode(s, distcode);
            if (ds < 0 || ds >= 30) return false;
            size_t dist = (size_t)dbase[ds] + (size_t)inf_bits(s, dext[ds]);
            if (s->bad || dist > s->len) return false;
            for (int i = 0; i < len; i++)
                if (!inf_put(s, s->out[s->len - dist])) return false;
        }
    }
}

static bool inf_stream(Inflate* s) {
    static const uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    int last;
    do {
        last = inf_bits(s, 1);
        int type = inf_bits(s, 2);
        if (s->bad) return false;
        if (type == 0) { // stored
            s->bitbuf = 0;
            s->bitcnt = 0;
            if (s->pos + 4 > s->in_len) return false;
            unsigned len = s->in[s->pos] | (s->in[s->pos + 1] << 8);
            s->pos += 4;
            if (s->pos + len > s->in_len) return false;
            for (unsigned i = 0; i < len; i++)
                if (!inf_put(s, s->in[s->pos + i])) return false;
            s->pos += len;
        } else if (type == 1 || type == 2) {
            uint8_t lengths[320];
            Huffman lencode, distcode;
            int nlen = 288, ndist = 30;
            if (type == 1) { // fixed codes
                for (int i = 0; i < 144; i++) lengths[i] = 8;
                for (int i = 144; i < 256; i++) lengths[i] = 9;
                for (int i = 256; i < 280; i++) lengths[i] = 7;
                for (int i = 280; i < 288; i++) lengths[i] = 8;
                huff_build(&lencode, lengths, 288);
                for (int i = 0; i < 30; i++) lengths[i] = 5;
                huff_build(&distcode, lengths, 30);
            } else { // dynamic codes
                nlen = inf_bits(s, 5) + 257;
                ndist = inf_bits(s, 5) + 1;
                int ncode = inf_bits(s, 4) + 4;
                if (s->bad || nlen > 286 || ndist > 30) return false;
                memset(lengths, 0, sizeof lengths);
                for (int i = 0; i < ncode; i++) lengths[order[i]] = (uint8_t)inf_bits(s, 3);
                huff_build(&lencode, lengths, 19);
                int index = 0;
                while (index < nlen + ndist) {
                    int sym = huff_decode(s, &lencode);
                    if (sym < 0) return false;
                    if (sym < 16) {
                        lengths[index++] = (uint8_t)sym;
                        continue;
                    }
                    int len = 0, rep;
                    if (sym == 16) {
                        if (index == 0) return false;
                        len = lengths[index - 1];
                        rep = 3 + inf_bits(s, 2);
                    } else if (sym == 17) {
                        rep = 3 + inf_bits(s, 3);
                    } else {
                        rep = 11 + inf_bits(s, 7);
                    }
                    if (index + rep > nlen + ndist) return false;
                    while (rep--) lengths[index++] = (uint8_t)len;
                }
                huff_build(&lencode, lengths, nlen);
                huff_build(&distcode, lengths + nlen, ndist);
            }
            if (!inf_codes(s, &lencode, &distcode)) return false;
        } else {
            return false;
        }
    } while (!last);
    return true;
}

static uint8_t* gzip_decompress_all(const uint8_t* src, size_t size, size_t* out_size, char* err, size_t err_cap) {
    // Header: magic, method 8, flags, mtime, extra flags, OS; then the optional fields of the flags
    if (size < 18 || src[2] != 8) {
        set_err(err, err_cap, TR("Arquivo compactado corrompido (%s)."), "gzip");
        return NULL;
    }
    int flags = src[3];
    size_t pos = 10;
    if (flags & 4) pos += 2 + (size_t)(src[pos] | (src[pos + 1] << 8)); // FEXTRA
    if (flags & 8) while (pos < size && src[pos++]) {}                   // FNAME
    if (flags & 16) while (pos < size && src[pos++]) {}                  // FCOMMENT
    if (flags & 2) pos += 2;                                             // FHCRC
    Inflate s;
    memset(&s, 0, sizeof s);
    s.in = src;
    s.in_len = size;
    s.pos = pos;
    // ISIZE (the size mod 2^32) as the first guess
    uint32_t isize = (uint32_t)src[size - 4] | ((uint32_t)src[size - 3] << 8) | ((uint32_t)src[size - 2] << 16) |
                     ((uint32_t)src[size - 1] << 24);
    s.cap = isize > 0 ? isize : size * 4;
    s.out = malloc(s.cap + 1);
    if (!s.out || pos >= size || !inf_stream(&s)) {
        bool oom = !s.out;
        free(s.out);
        if (oom) set_err(err, err_cap, TR("Memória insuficiente."));
        else set_err(err, err_cap, TR("Arquivo compactado corrompido (%s)."), "gzip");
        return NULL;
    }
    *out_size = s.len;
    return s.out;
}

// ---------------------------------------------------------------------------
// SDNA
// ---------------------------------------------------------------------------

static const char* bare_name(const char* decl, char* out, size_t cap, int* ptr_level, bool* func, int* count) {
    *ptr_level = 0;
    *func = false;
    *count = 1;
    const char* p = decl;
    if (p[0] == '(' && p[1] == '*') { // function pointer "(*name)()"
        *func = true;
        p += 2;
    }
    while (*p == '*') {
        (*ptr_level)++;
        p++;
    }
    size_t n = 0;
    while (*p && *p != '[' && *p != ')' && *p != '(' && n + 1 < cap) out[n++] = *p++;
    out[n] = '\0';
    // Array dimensions
    while (*p) {
        if (*p == '[') {
            int dim = atoi(p + 1);
            if (dim > 0) *count *= dim;
            while (*p && *p != ']') p++;
        }
        if (*p) p++;
    }
    return out;
}

static bool parse_sdna(BlendFile* f, const uint8_t* d, size_t len, char* err, size_t err_cap) {
    const uint8_t* end = d + len;
    const uint8_t* p = d;
#define NEED(n) do { if ((size_t)(end - p) < (size_t)(n)) goto bad; } while (0)
#define ALIGN4() do { p = d + ((size_t)(p - d) + 3 & ~(size_t)3); } while (0)
    NEED(8);
    if (memcmp(p, "SDNA", 4) != 0 || memcmp(p + 4, "NAME", 4) != 0) goto bad;
    p += 8;
    NEED(4);
    f->name_count = (int)rd32(f, p);
    p += 4;
    if (f->name_count < 0 || f->name_count > 1000000) goto bad;
    f->names = calloc((size_t)f->name_count + 1, sizeof *f->names);
    for (int i = 0; i < f->name_count; i++) {
        const uint8_t* z = memchr(p, 0, (size_t)(end - p));
        if (!z) goto bad;
        f->names[i] = (char*)p;
        p = z + 1;
    }
    ALIGN4();
    NEED(8);
    if (memcmp(p, "TYPE", 4) != 0) goto bad;
    p += 4;
    f->type_count = (int)rd32(f, p);
    p += 4;
    if (f->type_count < 0 || f->type_count > 1000000) goto bad;
    f->types = calloc((size_t)f->type_count + 1, sizeof *f->types);
    for (int i = 0; i < f->type_count; i++) {
        const uint8_t* z = memchr(p, 0, (size_t)(end - p));
        if (!z) goto bad;
        f->types[i] = (char*)p;
        p = z + 1;
    }
    ALIGN4();
    NEED(4 + 2 * (size_t)f->type_count);
    if (memcmp(p, "TLEN", 4) != 0) goto bad;
    p += 4;
    f->type_sizes = malloc(sizeof *f->type_sizes * ((size_t)f->type_count + 1));
    for (int i = 0; i < f->type_count; i++, p += 2) f->type_sizes[i] = (int16_t)rd16(f, p);
    ALIGN4();
    NEED(8);
    if (memcmp(p, "STRC", 4) != 0) goto bad;
    p += 4;
    f->struct_count = (int)rd32(f, p);
    p += 4;
    if (f->struct_count < 0 || f->struct_count > 1000000) goto bad;
    f->structs = calloc((size_t)f->struct_count + 1, sizeof *f->structs);
    f->struct_of_type = malloc(sizeof(int) * ((size_t)f->type_count + 1));
    for (int i = 0; i < f->type_count; i++) f->struct_of_type[i] = -1;
    for (int s = 0; s < f->struct_count; s++) {
        NEED(4);
        BlendStruct* st = &f->structs[s];
        st->type = rd16(f, p);
        st->field_count = rd16(f, p + 2);
        p += 4;
        if (st->type >= f->type_count) goto bad;
        st->name = f->types[st->type];
        st->size = (uint16_t)f->type_sizes[st->type];
        f->struct_of_type[st->type] = s;
        NEED(4 * (size_t)st->field_count);
        st->fields = calloc((size_t)st->field_count + 1, sizeof *st->fields);
        if (!st->fields) goto bad;
        int offset = 0;
        for (int k = 0; k < st->field_count; k++, p += 4) {
            BlendField* fd = &st->fields[k];
            fd->type = rd16(f, p);
            int name = rd16(f, p + 2);
            if (fd->type >= f->type_count || name >= f->name_count) goto bad;
            fd->decl = f->names[name];
            char tmp[256];
            bare_name(fd->decl, tmp, sizeof tmp, &fd->ptr_level, &fd->func, &fd->count);
            char* copy = malloc(strlen(tmp) + 1);
            if (!copy) goto bad;
            strcpy(copy, tmp);
            fd->name = copy;
            fd->elem_size = (fd->ptr_level || fd->func) ? f->ptr_size : (uint16_t)f->type_sizes[fd->type];
            fd->size = fd->elem_size * fd->count;
            fd->offset = offset;
            offset += fd->size;
        }
    }
    // Large structs: the 16-bit TLEN is not enough for some (newer files may exceed 32 KB); use the field sum.
    for (int s = 0; s < f->struct_count; s++) {
        BlendStruct* st = &f->structs[s];
        if (st->field_count) {
            BlendField* last = &st->fields[st->field_count - 1];
            int sum = last->offset + last->size;
            if (sum > st->size) st->size = sum;
        }
    }
    return true;
#undef NEED
#undef ALIGN4
bad:
    set_err(err, err_cap, TR("Catálogo SDNA inválido."));
    return false;
}

// ---------------------------------------------------------------------------
// Blocks
// ---------------------------------------------------------------------------

static const BlendFile* g_sort_file;
static int cmp_addr(const void* a, const void* b) {
    int i = *(const int*)a, j = *(const int*)b;
    uint64_t x = g_sort_file->blocks[i].old, y = g_sort_file->blocks[j].old;
    if (x != y) return (x > y) - (x < y);
    return (i > j) - (i < j); // stable: equal addresses keep the file order
}

static bool parse(BlendFile* f, char* err, size_t err_cap) {
    const uint8_t* d = f->buf;
    size_t size = f->size;
    if (size < 12 || memcmp(d, "BLENDER", 7) != 0) {
        set_err(err, err_cap, TR("Este não é um arquivo do Blender."));
        return false;
    }
    size_t pos;
    bool large = false;
    if (d[7] == '_' || d[7] == '-') { // legacy: BLENDER + ptr + endian + 3-digit version
        f->ptr_size = d[7] == '_' ? 4 : 8;
        f->big_endian = d[8] == 'V';
        f->version = (d[9] - '0') * 100 + (d[10] - '0') * 10 + (d[11] - '0');
        pos = 12;
    } else if (size >= 17 && d[7] >= '0' && d[7] <= '9' && d[9] == '-') {
        // BLENDER + header size ("17") + '-' + format version ("01") + endian + 4-digit version
        int header_size = (d[7] - '0') * 10 + (d[8] - '0');
        int format = (d[10] - '0') * 10 + (d[11] - '0');
        if (header_size != 17 || format != 1) {
            set_err(err, err_cap, TR("Formato de arquivo .blend desconhecido (cabeçalho %d, formato %d)."), header_size, format);
            return false;
        }
        f->ptr_size = 8;
        f->big_endian = d[12] == 'V';
        f->version = (d[13] - '0') * 1000 + (d[14] - '0') * 100 + (d[15] - '0') * 10 + (d[16] - '0');
        pos = 17;
        large = true;
    } else {
        set_err(err, err_cap, TR("Cabeçalho .blend inválido."));
        return false;
    }
    size_t bhead = large ? 32 : (f->ptr_size == 8 ? 24 : 20);

    int cap = 1024;
    f->blocks = malloc(sizeof *f->blocks * (size_t)cap);
    const uint8_t* dna = NULL;
    size_t dna_len = 0;
    bool ended = false;
    while (pos + bhead <= size) {
        const uint8_t* h = d + pos;
        BlendBlock b;
        b.code = (uint32_t)h[0] | ((uint32_t)h[1] << 8) | ((uint32_t)h[2] << 16) | ((uint32_t)h[3] << 24);
        uint64_t len, nr;
        if (large) {
            b.sdna = (int)rd32(f, h + 4);
            b.old = rd64(f, h + 8);
            len = rd64(f, h + 16);
            nr = rd64(f, h + 24);
        } else {
            len = rd32(f, h + 4);
            b.old = f->ptr_size == 8 ? rd64(f, h + 8) : rd32(f, h + 8);
            b.sdna = (int)rd32(f, h + 8 + (size_t)f->ptr_size);
            nr = rd32(f, h + 12 + (size_t)f->ptr_size);
        }
        pos += bhead;
        if (b.code == BLEND_CODE('E', 'N', 'D', 'B')) {
            ended = true;
            break;
        }
        if (len > size - pos) {
            set_err(err, err_cap, TR("Arquivo .blend truncado."));
            return false;
        }
        b.len = (size_t)len;
        b.nr = (size_t)nr;
        b.data = d + pos;
        pos += b.len;
        if (b.code == BLEND_CODE('D', 'N', 'A', '1')) {
            dna = b.data;
            dna_len = b.len;
        }
        if (f->block_count == cap) {
            cap *= 2;
            BlendBlock* nb = realloc(f->blocks, sizeof *f->blocks * (size_t)cap);
            if (!nb) {
                set_err(err, err_cap, TR("Memória insuficiente."));
                return false;
            }
            f->blocks = nb;
        }
        f->blocks[f->block_count++] = b;
    }
    (void)ended; // a missing ENDB (truncated tail) is tolerated as long as the SDNA was found
    if (!dna) {
        set_err(err, err_cap, TR("Arquivo .blend sem catálogo SDNA."));
        return false;
    }
    if (!parse_sdna(f, dna, dna_len, err, err_cap)) return false;
    for (int i = 0; i < f->block_count; i++)
        if (f->blocks[i].sdna < 0 || f->blocks[i].sdna >= f->struct_count) f->blocks[i].sdna = 0;

    // Data blocks belong to the ID block before them: Blender reads an ID's data into an address map of its own, so
    // newer files reuse the same data addresses in different IDs.
    f->group = malloc(sizeof(int) * ((size_t)f->block_count + 1));
    int group = -1;
    for (int i = 0; i < f->block_count; i++) {
        if (f->blocks[i].code != BLEND_CODE('D', 'A', 'T', 'A')) group = i;
        f->group[i] = group;
    }
    f->by_addr = malloc(sizeof(int) * ((size_t)f->block_count + 1));
    for (int i = 0; i < f->block_count; i++) f->by_addr[i] = i;
    g_sort_file = f;
    qsort(f->by_addr, (size_t)f->block_count, sizeof(int), cmp_addr);
    g_sort_file = NULL;

    for (int i = 0; i < f->block_count; i++) {
        if (f->blocks[i].code != BLEND_CODE('G', 'L', 'O', 'B')) continue;
        BlendRef g = blend_ref_block(f, &f->blocks[i], 0);
        f->subversion = blend_int(g, "subversion", 0);
        break;
    }
    return true;
}

bool blend_open_memory(BlendFile* f, const void* data, size_t size, char* err, size_t err_cap) {
    memset(f, 0, sizeof *f);
    const uint8_t* src = data;
    if (size >= 4 && src[0] == 0x28 && src[1] == 0xB5 && src[2] == 0x2F && src[3] == 0xFD) {
        f->buf = zstd_decompress_all(src, size, &f->size, err, err_cap);
        if (!f->buf) return false;
        f->compressed = true;
    } else if (size >= 2 && src[0] == 0x1F && src[1] == 0x8B) {
        f->buf = gzip_decompress_all(src, size, &f->size, err, err_cap);
        if (!f->buf) return false;
        f->compressed = true;
    } else {
        f->buf = malloc(size + 1);
        if (!f->buf) {
            set_err(err, err_cap, TR("Memória insuficiente."));
            return false;
        }
        memcpy(f->buf, src, size);
        f->size = size;
    }
    if (!parse(f, err, err_cap)) {
        blend_close(f);
        return false;
    }
    return true;
}

bool blend_open(BlendFile* f, const char* path, char* err, size_t err_cap) {
    memset(f, 0, sizeof *f);
    FILE* fp = tl_fopen(path, "rb");
    if (!fp) {
        set_err(err, err_cap, TR("Não foi possível abrir o arquivo."));
        return false;
    }
    tl_fseek64(fp, 0, SEEK_END);
    long long n = tl_ftell64(fp);
    tl_fseek64(fp, 0, SEEK_SET);
    if (n <= 0) {
        fclose(fp);
        set_err(err, err_cap, TR("Arquivo vazio."));
        return false;
    }
    uint8_t* raw = malloc((size_t)n);
    if (!raw) {
        fclose(fp);
        set_err(err, err_cap, TR("Memória insuficiente."));
        return false;
    }
    // In blocks until done: on streamed file systems (Google Drive, network shares) one large read comes back short
    size_t got = 0;
    while (got < (size_t)n) {
        size_t want = (size_t)n - got > ((size_t)16 << 20) ? ((size_t)16 << 20) : (size_t)n - got;
        size_t r = fread(raw + got, 1, want, fp);
        if (r == 0) break;
        got += r;
    }
    fclose(fp);
    if (got != (size_t)n) {
        free(raw);
        set_err(err, err_cap, TR("Erro ao ler o arquivo."));
        return false;
    }
    bool ok;
    bool compressed = n >= 4 && ((raw[0] == 0x28 && raw[1] == 0xB5 && raw[2] == 0x2F && raw[3] == 0xFD) || (raw[0] == 0x1F && raw[1] == 0x8B));
    if (compressed) {
        ok = blend_open_memory(f, raw, (size_t)n, err, err_cap);
        free(raw);
    } else {
        // Uncompressed: take ownership of the buffer instead of copying it.
        memset(f, 0, sizeof *f);
        f->buf = raw;
        f->size = (size_t)n;
        ok = parse(f, err, err_cap);
        if (!ok) blend_close(f);
    }
    return ok;
}

void blend_close(BlendFile* f) {
    if (f->structs) {
        for (int s = 0; s < f->struct_count; s++) {
            for (int k = 0; f->structs[s].fields && k < f->structs[s].field_count; k++) // a damaged SDNA stops halfway
                free((char*)f->structs[s].fields[k].name);
            free(f->structs[s].fields);
        }
    }
    free(f->structs);
    free(f->struct_of_type);
    free(f->names);
    free(f->types);
    free(f->type_sizes);
    free(f->blocks);
    free(f->by_addr);
    free(f->group);
    free(f->buf);
    memset(f, 0, sizeof *f);
}

// ---------------------------------------------------------------------------
// Lookups
// ---------------------------------------------------------------------------

// True when `name` equals one of the '|'-separated alternatives in `pattern`.
static bool name_matches(const char* name, const char* pattern) {
    const char* alt = pattern;
    for (;;) {
        const char* bar = strchr(alt, '|');
        size_t n = bar ? (size_t)(bar - alt) : strlen(alt);
        if (strncmp(name, alt, n) == 0 && name[n] == '\0') return true;
        if (!bar) return false;
        alt = bar + 1;
    }
}

const BlendStruct* blend_struct_by_name(const BlendFile* f, const char* type_name) {
    for (int s = 0; s < f->struct_count; s++)
        if (name_matches(f->structs[s].name, type_name)) return &f->structs[s];
    return NULL;
}

const BlendStruct* blend_block_struct(const BlendFile* f, const BlendBlock* b) {
    return (b->sdna >= 0 && b->sdna < f->struct_count) ? &f->structs[b->sdna] : NULL;
}

const char* blend_type_name(const BlendFile* f, int type) {
    return (type >= 0 && type < f->type_count) ? f->types[type] : "";
}

const BlendField* blend_field(const BlendFile* f, const BlendStruct* st, const char* name) {
    (void)f;
    if (!st || !name) return NULL;
    const char* alt = name;
    while (*alt) {
        const char* bar = strchr(alt, '|');
        size_t n = bar ? (size_t)(bar - alt) : strlen(alt);
        for (int k = 0; k < st->field_count; k++) {
            const char* fn = st->fields[k].name;
            if (strncmp(fn, alt, n) == 0 && fn[n] == '\0') return &st->fields[k];
        }
        if (!bar) break;
        alt = bar + 1;
    }
    return NULL;
}

// Block holding an old address. Newer files reuse data addresses in each ID, so an exact address may name several
// blocks: an ID block when the pointer is typed as an ID, else a block of the referring block's ID, else an ID block,
// else the first one.
static const BlendBlock* block_lookup(const BlendFile* f, uint64_t old, const BlendBlock* ctx, bool want_id,
                                      size_t* offset) {
    if (!old || !f->block_count) return NULL;
    int lo = 0, hi = f->block_count; // first position with an address >= old
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (f->blocks[f->by_addr[mid]].old < old) lo = mid + 1;
        else hi = mid;
    }
    if (lo < f->block_count && f->blocks[f->by_addr[lo]].old == old) {
        int ctx_group = ctx ? f->group[ctx - f->blocks] : -2;
        int best = f->by_addr[lo], rank = 99;
        for (int k = lo; k < f->block_count && f->blocks[f->by_addr[k]].old == old; k++) {
            int i = f->by_addr[k];
            bool is_id = f->blocks[i].code != BLEND_CODE('D', 'A', 'T', 'A');
            int r = want_id && is_id ? 0 : f->group[i] == ctx_group ? 1 : is_id ? 2 : 3;
            if (r < rank) {
                rank = r;
                best = i;
            }
        }
        if (offset) *offset = 0;
        return &f->blocks[best];
    }
    // Blender 4.x/5.x write unique ids instead of real addresses, so pointers always name a block start (and the ids
    // of other blocks may fall inside this block's range). Older files hold real addresses, where a pointer into the
    // middle of a block is resolved by range.
    if (lo == 0) return NULL;
    const BlendBlock* b = &f->blocks[f->by_addr[lo - 1]];
    uint64_t off = old - b->old;
    if (off >= b->len) return NULL;
    if (offset) *offset = (size_t)off;
    return b;
}

const BlendBlock* blend_block_at(const BlendFile* f, uint64_t old, size_t* offset) {
    return block_lookup(f, old, NULL, false, offset);
}

static const uint8_t* addr_data(const BlendFile* f, uint64_t old, const BlendBlock* ctx, size_t* avail) {
    size_t off = 0;
    const BlendBlock* b = block_lookup(f, old, ctx, false, &off);
    if (!b) {
        if (avail) *avail = 0;
        return NULL;
    }
    if (avail) *avail = b->len - off;
    return b->data + off;
}

const uint8_t* blend_addr_data(const BlendFile* f, uint64_t old, size_t* avail) { return addr_data(f, old, NULL, avail); }

const uint8_t* blend_addr_data_in(BlendRef ctx, uint64_t old, size_t* avail) {
    if (!ctx.f) {
        if (avail) *avail = 0;
        return NULL;
    }
    return addr_data(ctx.f, old, ctx.block, avail);
}

BlendRef blend_ref_block(const BlendFile* f, const BlendBlock* b, size_t index) {
    BlendRef r = { 0 };
    const BlendStruct* st = blend_block_struct(f, b);
    if (!st || (size_t)st->size * (index + 1) > b->len) return r;
    r.f = f;
    r.st = st;
    r.p = b->data + (size_t)st->size * index;
    r.block = b;
    return r;
}

static BlendRef ref_at(const BlendFile* f, const BlendBlock* b, size_t off, const BlendStruct* st) {
    BlendRef r = { 0 };
    if (!b) return r;
    if (!st) st = blend_block_struct(f, b);
    if (!st || off + (size_t)st->size > b->len) return r;
    r.f = f;
    r.st = st;
    r.p = b->data + off;
    r.block = b;
    return r;
}

static bool struct_is_id(const BlendFile* f, const BlendStruct* st) {
    if (!st) return false;
    if (strcmp(st->name, "ID") == 0) return true;
    return st->field_count > 0 && strcmp(st->fields[0].name, "id") == 0 && !st->fields[0].ptr_level &&
           strcmp(f->types[st->fields[0].type], "ID") == 0;
}

BlendRef blend_ref_addr(const BlendFile* f, uint64_t old, const char* type_name) {
    const BlendStruct* st = type_name ? blend_struct_by_name(f, type_name) : NULL;
    if (type_name && !st) return blend_null();
    size_t off = 0;
    const BlendBlock* b = block_lookup(f, old, NULL, struct_is_id(f, st), &off);
    return ref_at(f, b, off, st);
}

BlendRef blend_ref_addr_in(BlendRef ctx, uint64_t old, const char* type_name) {
    if (!ctx.f) return blend_null();
    const BlendFile* f = ctx.f;
    const BlendStruct* st = type_name ? blend_struct_by_name(f, type_name) : NULL;
    if (type_name && !st) return blend_null();
    size_t off = 0;
    const BlendBlock* b = block_lookup(f, old, ctx.block, struct_is_id(f, st), &off);
    return ref_at(f, b, off, st);
}

bool blend_is(BlendRef r, const char* type_name) { return blend_ok(r) && name_matches(r.st->name, type_name); }

bool blend_has(BlendRef r, const char* member) { return blend_ok(r) && blend_field(r.f, r.st, member) != NULL; }

BlendRef blend_member(BlendRef r, const char* member) {
    BlendRef out = { 0 };
    if (!blend_ok(r)) return out;
    const BlendField* fd = blend_field(r.f, r.st, member);
    if (!fd || fd->ptr_level || fd->func) return out;
    int s = r.f->struct_of_type[fd->type];
    if (s < 0) return out;
    out.f = r.f;
    out.st = &r.f->structs[s];
    out.p = r.p + fd->offset;
    out.block = r.block;
    return out;
}

// The struct at an old address, typed by the pointer member's struct type (member_type, -1: the target block's SDNA).
static BlendRef deref_addr(const BlendFile* f, uint64_t old, int member_type, size_t index, const BlendBlock* ctx) {
    int s = member_type >= 0 ? f->struct_of_type[member_type] : -1;
    const BlendStruct* st = s >= 0 ? &f->structs[s] : NULL;
    size_t off = 0;
    const BlendBlock* b = block_lookup(f, old, ctx, struct_is_id(f, st), &off);
    if (!b) return blend_null();
    // A generic ID pointer (Object.data, bNode.id in newer files) takes the type of the ID block it points to
    if (st && strcmp(st->name, "ID") == 0 && b->code != BLEND_CODE('D', 'A', 'T', 'A') && off == 0) {
        const BlendStruct* bst = blend_block_struct(f, b);
        if (bst && struct_is_id(f, bst)) st = bst;
    }
    if (!st) st = blend_block_struct(f, b);
    if (!st) return blend_null();
    return ref_at(f, b, off + (size_t)st->size * index, st);
}

BlendRef blend_deref_array(BlendRef r, const char* member, int index) {
    if (!blend_ok(r)) return blend_null();
    const BlendField* fd = blend_field(r.f, r.st, member);
    if (!fd || !fd->ptr_level || index < 0) return blend_null();
    uint64_t addr;
    const BlendBlock* ctx = r.block;
    if (fd->ptr_level == 2) { // T** : pointer to an array of pointers
        uint64_t arr = blend_read_ptr(r.f, r.p + fd->offset);
        size_t off = 0;
        const BlendBlock* b = block_lookup(r.f, arr, r.block, false, &off);
        if (!b || off + (size_t)(index + 1) * (size_t)r.f->ptr_size > b->len) return blend_null();
        addr = blend_read_ptr(r.f, b->data + off + (size_t)index * (size_t)r.f->ptr_size);
        ctx = b;
    } else {
        if (index >= fd->count) return blend_null();
        addr = blend_read_ptr(r.f, r.p + fd->offset + (size_t)index * (size_t)r.f->ptr_size);
    }
    return deref_addr(r.f, addr, fd->type, 0, ctx);
}

BlendRef blend_deref(BlendRef r, const char* member) {
    if (!blend_ok(r)) return blend_null();
    const BlendField* fd = blend_field(r.f, r.st, member);
    if (!fd || fd->ptr_level != 1) return blend_null();
    return deref_addr(r.f, blend_read_ptr(r.f, r.p + fd->offset), fd->type, 0, r.block);
}

BlendRef blend_deref_index(BlendRef r, const char* member, size_t index) {
    if (!blend_ok(r)) return blend_null();
    const BlendField* fd = blend_field(r.f, r.st, member);
    if (!fd || fd->ptr_level != 1) return blend_null();
    return deref_addr(r.f, blend_read_ptr(r.f, r.p + fd->offset), fd->type, index, r.block);
}

uint64_t blend_ptr(BlendRef r, const char* member, int index) {
    if (!blend_ok(r)) return 0;
    const BlendField* fd = blend_field(r.f, r.st, member);
    if (!fd || !(fd->ptr_level || fd->func) || index < 0 || index >= fd->count) return 0;
    return blend_read_ptr(r.f, r.p + fd->offset + (size_t)index * (size_t)r.f->ptr_size);
}

uint64_t blend_ptr_array_elem(BlendRef r, const char* member, int index) {
    if (!blend_ok(r)) return 0;
    const BlendField* fd = blend_field(r.f, r.st, member);
    if (!fd || fd->ptr_level != 2 || index < 0) return 0;
    uint64_t arr = blend_read_ptr(r.f, r.p + fd->offset);
    size_t off = 0;
    const BlendBlock* b = block_lookup(r.f, arr, r.block, false, &off);
    if (!b || off + (size_t)(index + 1) * (size_t)r.f->ptr_size > b->len) return 0;
    return blend_read_ptr(r.f, b->data + off + (size_t)index * (size_t)r.f->ptr_size);
}

static double read_basic(const BlendFile* f, const char* type, int size, const uint8_t* p) {
    if (strcmp(type, "float") == 0) return blend_read_f32(f, p);
    if (strcmp(type, "double") == 0) {
        uint64_t u = rd64(f, p);
        double v;
        memcpy(&v, &u, 8);
        return v;
    }
    bool is_unsigned = type[0] == 'u' || strcmp(type, "bool") == 0;
    switch (size) {
    case 1: return is_unsigned ? (double)p[0] : (double)(int8_t)p[0];
    case 2: return is_unsigned ? (double)rd16(f, p) : (double)(int16_t)rd16(f, p);
    case 4: return is_unsigned ? (double)rd32(f, p) : (double)(int32_t)rd32(f, p);
    case 8: return is_unsigned ? (double)rd64(f, p) : (double)(int64_t)rd64(f, p);
    default: return 0.0;
    }
}

double blend_num(BlendRef r, const char* member, int index, double def) {
    if (!blend_ok(r)) return def;
    const BlendField* fd = blend_field(r.f, r.st, member);
    if (!fd || fd->ptr_level || fd->func || index < 0 || index >= fd->count) return def;
    if (r.f->struct_of_type[fd->type] >= 0) return def;
    return read_basic(r.f, r.f->types[fd->type], fd->elem_size, r.p + fd->offset + (size_t)index * (size_t)fd->elem_size);
}

int blend_floats(BlendRef r, const char* member, float* out, int n) {
    if (!blend_ok(r)) return 0;
    const BlendField* fd = blend_field(r.f, r.st, member);
    if (!fd || fd->ptr_level || fd->func || r.f->struct_of_type[fd->type] >= 0) return 0;
    for (int i = 0; i < n && i < fd->count; i++)
        out[i] = (float)read_basic(r.f, r.f->types[fd->type], fd->elem_size, r.p + fd->offset + (size_t)i * (size_t)fd->elem_size);
    return fd->count;
}

const char* blend_str(BlendRef r, const char* member, char* out, size_t cap) {
    if (!cap) return out;
    out[0] = '\0';
    if (!blend_ok(r)) return out;
    const BlendField* fd = blend_field(r.f, r.st, member);
    if (!fd) return out;
    if (fd->ptr_level == 1) { // char* string stored in its own block
        size_t avail = 0;
        const uint8_t* s = addr_data(r.f, blend_read_ptr(r.f, r.p + fd->offset), r.block, &avail);
        size_t n = 0;
        while (s && n < avail && n + 1 < cap && s[n]) {
            out[n] = (char)s[n];
            n++;
        }
        out[n] = '\0';
        return out;
    }
    if (fd->ptr_level || fd->elem_size != 1) return out;
    size_t n = 0;
    const uint8_t* s = r.p + fd->offset;
    while (n < (size_t)fd->count && n + 1 < cap && s[n]) {
        out[n] = (char)s[n];
        n++;
    }
    out[n] = '\0';
    return out;
}

const uint8_t* blend_ptr_data(BlendRef r, const char* member, size_t* avail) {
    if (avail) *avail = 0;
    uint64_t a = blend_ptr(r, member, 0);
    return a ? addr_data(r.f, a, r.block, avail) : NULL;
}

BlendRef blend_list_first(BlendRef r, const char* listbase_member) {
    BlendRef lb = blend_member(r, listbase_member);
    if (!blend_ok(lb)) return blend_null();
    uint64_t first = blend_ptr(lb, "first", 0);
    return first ? deref_addr(r.f, first, -1, 0, r.block) : blend_null();
}

BlendRef blend_list_next(BlendRef it) {
    if (!blend_ok(it)) return blend_null();
    // a list has no more elements than the file has blocks: past that it loops (a damaged file; found by the importers'
    // fuzz, a bone list that never ended)
    if (it.step > (uint32_t)it.f->block_count + 16u) return blend_null();
    // Elements that start with their base struct (HookModifierData starts with a ModifierData): the link is in it
    if (!blend_has(it, "next") && it.st->field_count > 0) {
        const BlendField* f0 = &it.st->fields[0];
        if (f0->offset == 0 && f0->ptr_level == 0 && !f0->func && it.f->struct_of_type[f0->type] >= 0) {
            BlendRef m = blend_member(it, f0->name);
            m.step = it.step;
            return blend_list_next(m);
        }
    }
    uint64_t next = blend_ptr(it, "next", 0);
    if (!next) return blend_null();
    // Keep the element type when the next block is untyped (raw DATA with SDNA 0).
    BlendRef n = deref_addr(it.f, next, -1, 0, it.block);
    if (blend_ok(n) && n.st != it.st && n.block && n.block->sdna == 0) {
        n.st = it.st;
        if ((size_t)(n.p - n.block->data) + (size_t)n.st->size > n.block->len) return blend_null();
    }
    n.step = it.step + 1;
    return n;
}

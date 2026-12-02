// USD binary layers (.usdc, Pixar's "crate" format), written from the format as USD's crateFile.cpp defines it:
// a bootstrap header pointing to a table of sections (TOKENS, STRINGS, FIELDS, FIELDSETS, PATHS, SPECS), values packed
// in 64-bit ValueReps (type, array/inlined/compressed bits, inline data or file offset), the structural tables
// compressed with LZ4 (TfFastCompression framing) over USD's integer coding. Reads crate versions 0.4.0 and later;
// writes 0.8.0, which every USD since 2019 reads.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "io_usd_internal.h"

// --- LZ4 -----------------------------------------------------------------------------------------------------------

size_t usd_lz4_bound(size_t n) { return n + n / 255 + 16 + 1; }

static size_t lz4_block(const uint8_t* src, size_t n, uint8_t* dst) {
    enum { HASH_BITS = 16, MIN_MATCH = 4, LAST_LITERALS = 5, MF_LIMIT = 12 };
    uint8_t* op = dst;
    const uint8_t* ip = src;
    const uint8_t* anchor = src;
    const uint8_t* end = src + n;
    uint32_t* table = calloc(1u << HASH_BITS, sizeof(uint32_t));
    if (!table) return 0;
    if (n >= MF_LIMIT + 1) {
        const uint8_t* limit = end - MF_LIMIT;
        while (ip < limit) {
            uint32_t seq;
            memcpy(&seq, ip, 4);
            uint32_t h = (seq * 2654435761u) >> (32 - HASH_BITS);
            const uint8_t* ref = src + table[h];
            table[h] = (uint32_t)(ip - src);
            uint32_t rseq;
            memcpy(&rseq, ref, 4);
            if (ref >= ip || ip - ref > 65535 || rseq != seq) {
                ip++;
                continue;
            }
            // Extend the match (it must end 5 bytes before the end)
            const uint8_t* mend = end - LAST_LITERALS;
            const uint8_t* p = ip + MIN_MATCH;
            const uint8_t* r = ref + MIN_MATCH;
            while (p < mend && *p == *r) p++, r++;
            size_t lit = (size_t)(ip - anchor), mlen = (size_t)(p - ip) - MIN_MATCH;
            uint8_t* token = op++;
            *token = (uint8_t)((lit >= 15 ? 15 : lit) << 4 | (mlen >= 15 ? 15 : mlen));
            if (lit >= 15) {
                size_t l = lit - 15;
                for (; l >= 255; l -= 255) *op++ = 255;
                *op++ = (uint8_t)l;
            }
            memcpy(op, anchor, lit);
            op += lit;
            uint16_t off = (uint16_t)(ip - ref);
            *op++ = (uint8_t)off;
            *op++ = (uint8_t)(off >> 8);
            if (mlen >= 15) {
                size_t l = mlen - 15;
                for (; l >= 255; l -= 255) *op++ = 255;
                *op++ = (uint8_t)l;
            }
            // Index a position inside the match for later ones
            if (p - 2 > src) {
                uint32_t s2;
                memcpy(&s2, p - 2, 4);
                table[(s2 * 2654435761u) >> (32 - HASH_BITS)] = (uint32_t)(p - 2 - src);
            }
            ip = anchor = p;
        }
    }
    size_t lit = (size_t)(end - anchor);
    *op++ = (uint8_t)((lit >= 15 ? 15 : lit) << 4);
    if (lit >= 15) {
        size_t l = lit - 15;
        for (; l >= 255; l -= 255) *op++ = 255;
        *op++ = (uint8_t)l;
    }
    memcpy(op, anchor, lit);
    op += lit;
    free(table);
    return (size_t)(op - dst);
}

size_t usd_lz4_compress(const uint8_t* src, size_t n, uint8_t* dst) {
    dst[0] = 0; // one chunk (inputs under LZ4's 2 GB limit)
    return 1 + lz4_block(src, n, dst + 1);
}

static bool lz4_unblock(const uint8_t* src, size_t n, uint8_t* dst, size_t cap, size_t* out_len) {
    const uint8_t* ip = src;
    const uint8_t* iend = src + n;
    uint8_t* op = dst;
    uint8_t* oend = dst + cap;
    while (ip < iend) {
        unsigned token = *ip++;
        size_t lit = token >> 4;
        if (lit == 15) {
            unsigned b;
            do {
                if (ip >= iend) return false;
                b = *ip++;
                lit += b;
            } while (b == 255);
        }
        if ((size_t)(iend - ip) < lit || (size_t)(oend - op) < lit) return false;
        memcpy(op, ip, lit);
        ip += lit;
        op += lit;
        if (ip >= iend) break; // the last sequence holds literals only
        if (iend - ip < 2) return false;
        size_t off = (size_t)ip[0] | (size_t)ip[1] << 8;
        ip += 2;
        if (off == 0 || off > (size_t)(op - dst)) return false;
        size_t mlen = token & 15;
        if (mlen == 15) {
            unsigned b;
            do {
                if (ip >= iend) return false;
                b = *ip++;
                mlen += b;
            } while (b == 255);
        }
        mlen += 4;
        if ((size_t)(oend - op) < mlen) return false;
        const uint8_t* m = op - off;
        if (off >= mlen) memcpy(op, m, mlen), op += mlen;
        else
            for (size_t i = 0; i < mlen; i++) *op++ = *m++;
    }
    *out_len = (size_t)(op - dst);
    return true;
}

bool usd_lz4_decompress(const uint8_t* src, size_t n, uint8_t* dst, size_t cap, size_t* out_len) {
    if (n < 1) return false;
    int chunks = src[0];
    if (chunks == 0) return lz4_unblock(src + 1, n - 1, dst, cap, out_len);
    size_t pos = 1, total = 0;
    for (int i = 0; i < chunks; i++) {
        if (pos + 4 > n) return false;
        int32_t sz;
        memcpy(&sz, src + pos, 4);
        pos += 4;
        if (sz < 0 || pos + (size_t)sz > n) return false;
        size_t got;
        if (!lz4_unblock(src + pos, (size_t)sz, dst + total, cap - total, &got)) return false;
        total += got;
        pos += (size_t)sz;
    }
    *out_len = total;
    return true;
}

// --- Integer coding ------------------------------------------------------------------------------------------------

size_t usd_int_encoded_bound(size_t n, bool wide) { return (wide ? 8 : 4) + (n * 2 + 7) / 8 + n * (wide ? 8 : 4); }

static int64_t delta_at(const void* ints, size_t i, bool wide) {
    if (wide) {
        const int64_t* v = ints;
        return (int64_t)((uint64_t)v[i] - (uint64_t)(i ? v[i - 1] : 0));
    }
    const int32_t* v = ints;
    return (int64_t)(int32_t)((uint32_t)v[i] - (uint32_t)(i ? v[i - 1] : 0));
}

size_t usd_int_encode(const void* ints, size_t n, bool wide, uint8_t* out) {
    // The most common delta (the largest on ties, as USD picks it), counted in a bounded hash table: once it fills,
    // only the deltas already in it are counted (any choice decodes; this one compresses like USD's on index arrays)
    int64_t common = 0;
    if (n) {
        size_t cap = 64;
        while (cap < n * 2 && cap < 65536) cap <<= 1;
        int64_t* key = malloc(sizeof(int64_t) * cap);
        uint32_t* cnt = calloc(cap, sizeof(uint32_t));
        if (!key || !cnt) {
            free(key);
            free(cnt);
            return 0;
        }
        size_t used = 0;
        uint32_t best = 0;
        for (size_t i = 0; i < n; i++) {
            int64_t x = delta_at(ints, i, wide);
            size_t j = (size_t)(((uint64_t)x * 0x9E3779B97F4A7C15ull) >> 40) & (cap - 1);
            while (cnt[j] && key[j] != x) j = (j + 1) & (cap - 1);
            if (!cnt[j]) {
                if (used * 2 >= cap) continue; // full
                key[j] = x;
                used++;
            }
            uint32_t c = ++cnt[j];
            if (c > best || (c == best && x > common)) best = c, common = x;
        }
        free(key);
        free(cnt);
    }
    size_t cw = wide ? 8 : 4;
    if (wide) memcpy(out, &common, 8);
    else {
        int32_t c32 = (int32_t)common;
        memcpy(out, &c32, 4);
    }
    uint8_t* codes = out + cw;
    size_t ncodes = (n * 2 + 7) / 8;
    memset(codes, 0, ncodes);
    uint8_t* vals = codes + ncodes;
    for (size_t i = 0; i < n; i++) {
        int64_t x = delta_at(ints, i, wide);
        int code;
        if (x == common) code = 0;
        else if (wide ? (x >= INT16_MIN && x <= INT16_MAX) : (x >= INT8_MIN && x <= INT8_MAX)) code = 1;
        else if (wide ? (x >= INT32_MIN && x <= INT32_MAX) : (x >= INT16_MIN && x <= INT16_MAX)) code = 2;
        else code = 3;
        codes[i / 4] |= (uint8_t)(code << (2 * (i % 4)));
        if (code == 0) continue;
        if (wide) {
            if (code == 1) { int16_t v = (int16_t)x; memcpy(vals, &v, 2); vals += 2; }
            else if (code == 2) { int32_t v = (int32_t)x; memcpy(vals, &v, 4); vals += 4; }
            else { memcpy(vals, &x, 8); vals += 8; }
        } else {
            if (code == 1) { int8_t v = (int8_t)x; memcpy(vals, &v, 1); vals += 1; }
            else if (code == 2) { int16_t v = (int16_t)x; memcpy(vals, &v, 2); vals += 2; }
            else { int32_t v = (int32_t)x; memcpy(vals, &v, 4); vals += 4; }
        }
    }
    return (size_t)(vals - out);
}

bool usd_int_decode(const uint8_t* in, size_t len, size_t n, bool wide, void* out) {
    size_t cw = wide ? 8 : 4, ncodes = (n * 2 + 7) / 8;
    if (len < cw + ncodes) return false;
    int64_t common;
    if (wide) memcpy(&common, in, 8);
    else {
        int32_t c;
        memcpy(&c, in, 4);
        common = c;
    }
    const uint8_t* codes = in + cw;
    const uint8_t* v = codes + ncodes;
    const uint8_t* end = in + len;
    int64_t prev = 0;
    for (size_t i = 0; i < n; i++) {
        int code = (codes[i / 4] >> (2 * (i % 4))) & 3;
        int64_t x;
        int bytes = code == 0 ? 0 : wide ? (code == 1 ? 2 : code == 2 ? 4 : 8) : (code == 1 ? 1 : code == 2 ? 2 : 4);
        if (v + bytes > end) return false;
        if (code == 0) x = common;
        else if (bytes == 1) x = (int8_t)v[0];
        else if (bytes == 2) { int16_t t; memcpy(&t, v, 2); x = t; }
        else if (bytes == 4) { int32_t t; memcpy(&t, v, 4); x = t; }
        else memcpy(&x, v, 8);
        v += bytes;
        if (wide) {
            prev = (int64_t)((uint64_t)prev + (uint64_t)x);
            ((int64_t*)out)[i] = prev;
        } else {
            prev = (int32_t)((uint32_t)prev + (uint32_t)x);
            ((int32_t*)out)[i] = (int32_t)prev;
        }
    }
    return true;
}

// --- Reader --------------------------------------------------------------------------------------------------------

enum { SPEC_ATTRIBUTE = 1, SPEC_CONNECTION, SPEC_EXPRESSION, SPEC_MAPPER, SPEC_MAPPER_ARG, SPEC_PRIM, SPEC_PSEUDO_ROOT,
       SPEC_RELATIONSHIP, SPEC_REL_TARGET, SPEC_VARIANT, SPEC_VARIANT_SET };

typedef struct Crate {
    const uint8_t* d;
    size_t n;
    UsdStage* st;
    UsdArena* a;
    UsdLayer* layer;
    int ver;                 // major * 10000 + minor * 100 + patch
    const char** tok;
    uint32_t ntok;
    uint32_t* str;
    uint32_t nstr;
    uint32_t* ftok;
    uint64_t* frep;
    uint32_t nfields;
    uint32_t* fsets;
    uint32_t nfsets;
    uint32_t npaths;
    int32_t* pparent;        // parent path index, -1 for the root
    int32_t* ptok;           // element token (negative: a property)
    const char** pstr;       // the path strings (made when asked)
    UsdPrim** pnode;
    bool fail;
} Crate;

static bool cr_fail(Crate* c, const char* what) {
    if (!c->fail) snprintf(c->st->err, sizeof c->st->err, "usdc: %s", what);
    c->fail = true;
    return false;
}

static bool cr_has(const Crate* c, uint64_t pos, uint64_t n) { return pos <= c->n && n <= c->n - pos; }
static uint32_t cr_u32(const Crate* c, uint64_t pos) {
    uint32_t v = 0;
    if (cr_has(c, pos, 4)) memcpy(&v, c->d + pos, 4);
    return v;
}
static uint64_t cr_u64(const Crate* c, uint64_t pos) {
    uint64_t v = 0;
    if (cr_has(c, pos, 8)) memcpy(&v, c->d + pos, 8);
    return v;
}

// A compressed integer array at *pos (uint64 compressed size, then the LZ4 data of the coded integers).
static bool cr_ints(Crate* c, uint64_t* pos, size_t count, bool wide, void* out) {
    uint64_t csize = cr_u64(c, *pos);
    *pos += 8;
    if (!cr_has(c, *pos, csize)) return cr_fail(c, "truncated integers");
    size_t ws = usd_int_encoded_bound(count, wide);
    uint8_t* tmp = malloc(ws ? ws : 1);
    if (!tmp) return cr_fail(c, "out of memory");
    size_t got = 0;
    bool ok = usd_lz4_decompress(c->d + *pos, (size_t)csize, tmp, ws, &got) && usd_int_decode(tmp, got, count, wide, out);
    free(tmp);
    *pos += csize;
    return ok || cr_fail(c, "bad compressed integers");
}

static const char* cr_token(const Crate* c, uint64_t i) { return i < c->ntok ? c->tok[i] : ""; }
static const char* cr_string(const Crate* c, uint64_t i) { return i < c->nstr ? cr_token(c, c->str[i]) : ""; }

static const char* cr_path(Crate* c, uint32_t i) {
    if (i >= c->npaths) return "";
    if (c->pstr[i]) return c->pstr[i];
    if (c->pparent[i] < 0) return c->pstr[i] = "/";
    const char* parent = cr_path(c, (uint32_t)c->pparent[i]);
    int32_t t = c->ptok[i];
    const char* name = cr_token(c, (uint64_t)(t < 0 ? -(int64_t)t : t));
    char buf[2048];
    if (t < 0) snprintf(buf, sizeof buf, "%s.%s", parent, name);
    else if (name[0] == '{' || strcmp(parent, "/") == 0) snprintf(buf, sizeof buf, "%s%s", parent, name);
    else if (parent[strlen(parent) - 1] == '}') snprintf(buf, sizeof buf, "%s%s", parent, name);
    else snprintf(buf, sizeof buf, "%s/%s", parent, name);
    return c->pstr[i] = ua_strdup(c->a, buf);
}

static bool cr_section(const Crate* c, uint64_t toc, const char* name, uint64_t* start, uint64_t* size) {
    uint64_t n = cr_u64(c, toc);
    for (uint64_t i = 0; i < n && i < 64; i++) {
        uint64_t p = toc + 8 + i * 32;
        if (!cr_has(c, p, 32)) return false;
        if (strncmp((const char*)c->d + p, name, 16) == 0) {
            *start = cr_u64(c, p + 16);
            *size = cr_u64(c, p + 24);
            return cr_has(c, *start, *size);
        }
    }
    return false;
}

static void cr_value(Crate* c, uint64_t rep, UsdValue* out, int depth);

static int type_of(uint64_t rep) { return (int)((rep >> 48) & 0xff); }

// Inline payload of a scalar (the low 48 bits; values that fit in 32).
static void cr_inline(Crate* c, int t, uint64_t rep, UsdValue* v) {
    uint32_t pl = (uint32_t)(rep & 0xffffffffu);
    v->type = (uint16_t)t;
    v->n = 1;
    if (t == UT_VALUE_BLOCK) {
        v->n = 0;
        return;
    }
    if (t == UT_TOKEN || t == UT_ASSET || t == UT_STRING) {
        const char** s = ua_alloc_raw(c->a, sizeof(char*));
        if (!s) return;
        *s = t == UT_STRING ? cr_string(c, pl) : cr_token(c, pl);
        v->p = s;
        return;
    }
    int comps = usd_type_comps(t);
    int sz = usd_type_storage(t);
    if (t == UT_DICT || t == UT_TOKEN_VECTOR || t == UT_STRING_VECTOR || t == UT_PATH_VECTOR ||
        t == UT_DOUBLE_VECTOR || (t >= UT_TOKEN_LISTOP && t <= UT_UINT64_LISTOP) || t == UT_PAYLOAD_LISTOP) {
        v->type = UT_NONE; // empty containers
        v->n = 0;
        return;
    }
    void* p = ua_alloc(c->a, (size_t)comps * (size_t)sz);
    if (!p) return;
    v->p = p;
    if (t == UT_BOOL || t == UT_UCHAR) *(uint8_t*)p = (uint8_t)pl;
    else if (t == UT_INT || t == UT_SPECIFIER || t == UT_VARIABILITY || t == UT_PERMISSION) *(int32_t*)p = (int32_t)pl;
    else if (t == UT_UINT) *(uint32_t*)p = pl;
    else if (t == UT_INT64) *(int64_t*)p = (int32_t)pl;
    else if (t == UT_UINT64) *(uint64_t*)p = pl;
    else if (t == UT_HALF) *(float*)p = usd_half_to_float((uint16_t)pl);
    else if (t == UT_FLOAT) memcpy(p, &pl, 4);
    else if (t == UT_DOUBLE || t == UT_TIMECODE) {
        float f;
        memcpy(&f, &pl, 4);
        *(double*)p = f;
    } else if (comps > 1) { // vectors: int8 components; matrices: the diagonal
        bool matrix = t == UT_MATRIX2D || t == UT_MATRIX3D || t == UT_MATRIX4D;
        int dim = t == UT_MATRIX2D ? 2 : t == UT_MATRIX3D ? 3 : 4;
        for (int k = 0; k < (matrix ? dim : comps); k++) {
            int8_t x = (int8_t)(pl >> (8 * k));
            int idx = matrix ? k * dim + k : k;
            if (usd_type_is_float(t)) ((float*)p)[idx] = x;
            else if (usd_type_is_double(t)) ((double*)p)[idx] = x;
            else ((int32_t*)p)[idx] = x;
        }
        if (t == UT_QUATF || t == UT_QUATH || t == UT_QUATD) { // stored x y z w
            double q[4];
            for (int k = 0; k < 4; k++) q[k] = usd_type_is_double(t) ? ((double*)p)[k] : ((float*)p)[k];
            for (int k = 0; k < 4; k++) {
                double x = q[(k + 3) % 4];
                if (usd_type_is_double(t)) ((double*)p)[k] = x;
                else ((float*)p)[k] = (float)x;
            }
        }
    }
}

// count elements of numeric type t at pos (raw storage) into v.
static void cr_raw_elems(Crate* c, int t, uint64_t pos, uint64_t count, UsdValue* v) {
    int comps = usd_type_comps(t);
    size_t file_sz = (t == UT_HALF || t == UT_VEC2H || t == UT_VEC3H || t == UT_VEC4H || t == UT_QUATH) ? 2
                     : usd_type_is_double(t) || t == UT_INT64 || t == UT_UINT64 ? 8
                     : t == UT_BOOL || t == UT_UCHAR ? 1 : 4;
    size_t total = (size_t)count * (size_t)comps;
    if (!cr_has(c, pos, total * file_sz)) {
        cr_fail(c, "truncated value");
        return;
    }
    size_t mem_sz = (size_t)usd_type_storage(t);
    void* p = ua_alloc_raw(c->a, total * mem_sz + 1);
    if (!p) return;
    const uint8_t* src = c->d + pos;
    if (file_sz == 2) {
        for (size_t i = 0; i < total; i++) {
            uint16_t h;
            memcpy(&h, src + i * 2, 2);
            ((float*)p)[i] = usd_half_to_float(h);
        }
    } else memcpy(p, src, total * file_sz);
    if (t == UT_QUATF || t == UT_QUATH || t == UT_QUATD) // x y z w -> w x y z
        for (size_t e = 0; e < count; e++) {
            if (t == UT_QUATD) {
                double* q = (double*)p + e * 4;
                double w = q[3];
                memmove(q + 1, q, 3 * sizeof(double));
                q[0] = w;
            } else {
                float* q = (float*)p + e * 4;
                float w = q[3];
                memmove(q + 1, q, 3 * sizeof(float));
                q[0] = w;
            }
        }
    v->type = (uint16_t)t;
    v->n = (uint32_t)count;
    v->p = p;
}

static void cr_array(Crate* c, int t, uint64_t rep, UsdValue* v) {
    v->type = (uint16_t)t;
    v->array = true;
    uint64_t pos = rep & 0xffffffffffffull;
    if (pos == 0) { // an empty array
        v->n = 0;
        v->p = ua_alloc(c->a, 16);
        return;
    }
    bool compressed = (rep >> 61) & 1;
    uint64_t count;
    if (c->ver < 700) {
        count = cr_u32(c, pos);
        pos += 4;
    } else {
        count = cr_u64(c, pos);
        pos += 8;
    }
    if (count > ((uint64_t)1 << 32) || count > c->n * 8) {
        cr_fail(c, "array too large");
        return;
    }
    if (usd_type_is_string(t)) {
        if (!cr_has(c, pos, count * 4)) {
            cr_fail(c, "truncated array");
            return;
        }
        const char** s = ua_alloc_raw(c->a, sizeof(char*) * (size_t)(count ? count : 1));
        if (!s) return;
        for (uint64_t i = 0; i < count; i++) {
            uint32_t ix = cr_u32(c, pos + i * 4);
            s[i] = t == UT_STRING ? cr_string(c, ix) : cr_token(c, ix);
        }
        v->n = (uint32_t)count;
        v->p = (void*)s;
        return;
    }
    if (compressed && (t == UT_INT || t == UT_UINT || t == UT_INT64 || t == UT_UINT64)) {
        bool wide = t == UT_INT64 || t == UT_UINT64;
        void* p = ua_alloc_raw(c->a, (size_t)count * (wide ? 8 : 4) + 1);
        if (!p || !cr_ints(c, &pos, (size_t)count, wide, p)) return;
        v->n = (uint32_t)count;
        v->p = p;
        return;
    }
    if (compressed && (t == UT_HALF || t == UT_FLOAT || t == UT_DOUBLE)) {
        uint8_t code = cr_has(c, pos, 1) ? c->d[pos] : 0;
        pos++;
        bool dbl = t == UT_DOUBLE;
        void* p = ua_alloc_raw(c->a, (size_t)count * (dbl ? 8 : 4) + 1);
        if (!p) return;
        if (code == 'i') {
            int32_t* ints = malloc(sizeof(int32_t) * (size_t)(count ? count : 1));
            if (!ints) return;
            if (cr_ints(c, &pos, (size_t)count, false, ints))
                for (uint64_t i = 0; i < count; i++) {
                    if (dbl) ((double*)p)[i] = ints[i];
                    else ((float*)p)[i] = (float)ints[i];
                }
            free(ints);
        } else if (code == 't') {
            uint32_t lut_n = cr_u32(c, pos);
            pos += 4;
            size_t esz = t == UT_HALF ? 2 : dbl ? 8 : 4;
            if (!cr_has(c, pos, (uint64_t)lut_n * esz)) {
                cr_fail(c, "truncated table");
                return;
            }
            const uint8_t* lut = c->d + pos;
            pos += (uint64_t)lut_n * esz;
            uint32_t* idx = malloc(sizeof(uint32_t) * (size_t)(count ? count : 1));
            if (!idx) return;
            if (cr_ints(c, &pos, (size_t)count, false, idx))
                for (uint64_t i = 0; i < count; i++) {
                    uint32_t k = idx[i] < lut_n ? idx[i] : 0;
                    if (t == UT_HALF) {
                        uint16_t h;
                        memcpy(&h, lut + k * 2, 2);
                        ((float*)p)[i] = usd_half_to_float(h);
                    } else memcpy((uint8_t*)p + i * esz, lut + k * esz, esz);
                }
            free(idx);
        } else {
            cr_fail(c, "unknown float array coding");
            return;
        }
        v->n = (uint32_t)count;
        v->p = p;
        return;
    }
    if (usd_type_is_float(t) || usd_type_is_double(t) || usd_type_is_int(t)) {
        cr_raw_elems(c, t, pos, count, v);
        v->array = true;
        return;
    }
    v->type = UT_NONE; // arrays of other types: not used
    v->n = 0;
}

static const char** cr_index_list(Crate* c, uint64_t* pos, int kind, uint32_t* count) {
    uint64_t n = cr_u64(c, *pos);
    *pos += 8;
    if (!cr_has(c, *pos, n * 4)) {
        cr_fail(c, "truncated list");
        *count = 0;
        return NULL;
    }
    const char** s = ua_alloc_raw(c->a, sizeof(char*) * (size_t)(n ? n : 1));
    if (!s) return NULL;
    for (uint64_t i = 0; i < n; i++) {
        uint32_t ix = cr_u32(c, *pos + i * 4);
        s[i] = kind == UT_PATH ? cr_path(c, ix) : kind == UT_STRING ? cr_string(c, ix) : cr_token(c, ix);
    }
    *pos += n * 4;
    *count = (uint32_t)n;
    return s;
}

static uint64_t cr_dict_at(Crate* c, uint64_t pos, UsdDict* d, int depth) {
    uint64_t n = cr_u64(c, pos);
    pos += 8;
    if (n > 100000) {
        cr_fail(c, "bad dictionary");
        return pos;
    }
    d->n = 0;
    d->keys = ua_alloc_raw(c->a, sizeof(char*) * (size_t)(n ? n : 1));
    d->vals = ua_alloc(c->a, sizeof(UsdValue) * (size_t)(n ? n : 1));
    if (!d->keys || !d->vals) return pos;
    for (uint64_t i = 0; i < n && !c->fail; i++) {
        d->keys[i] = cr_string(c, cr_u32(c, pos));
        pos += 4;
        int64_t jump = (int64_t)cr_u64(c, pos);
        uint64_t rp = pos + (uint64_t)jump;
        cr_value(c, cr_u64(c, rp), &d->vals[i], depth + 1);
        pos = rp + 8;
        d->n++;
    }
    return pos;
}

// Items of a list op: header byte, then the lists that are present (explicit, added, prepended, appended, deleted,
// ordered); the deleted and ordered ones are dropped.
static void cr_listop(Crate* c, int t, uint64_t pos, UsdValue* v) {
    uint8_t h = cr_has(c, pos, 1) ? c->d[pos] : 0;
    pos++;
    static const uint8_t bits[6] = { 2, 4, 32, 64, 8, 16 };
    int item = t == UT_TOKEN_LISTOP ? UT_TOKEN : t == UT_STRING_LISTOP ? UT_STRING : t == UT_PATH_LISTOP ? UT_PATH
             : (t == UT_REFERENCE_LISTOP || t == UT_PAYLOAD_LISTOP) ? t : UT_INT;
    v->type = (uint16_t)(item == UT_INT ? UT_INT : item);
    v->array = true;
    v->n = 0;
    void* all = NULL;
    uint32_t total = 0;
    for (int k = 0; k < 6 && !c->fail; k++) {
        if (!(h & bits[k])) continue;
        bool keep = k < 4;
        if (item == UT_TOKEN || item == UT_STRING || item == UT_PATH) {
            uint32_t n;
            const char** s = cr_index_list(c, &pos, item, &n);
            if (!keep || !s || !n) continue;
            const char** m = ua_alloc_raw(c->a, sizeof(char*) * (total + n));
            if (!m) return;
            if (total) memcpy(m, all, sizeof(char*) * total);
            memcpy(m + total, s, sizeof(char*) * n);
            all = (void*)m;
            total += n;
        } else if (item == UT_REFERENCE_LISTOP || item == UT_PAYLOAD_LISTOP) {
            uint64_t n = cr_u64(c, pos);
            pos += 8;
            if (n > 100000) {
                cr_fail(c, "bad reference list");
                return;
            }
            UsdRef* m = ua_alloc(c->a, sizeof(UsdRef) * (size_t)(total + n + 1));
            if (!m) return;
            if (total) memcpy(m, all, sizeof(UsdRef) * total);
            for (uint64_t i = 0; i < n && !c->fail; i++) {
                UsdRef r = { cr_string(c, cr_u32(c, pos)), cr_path(c, cr_u32(c, pos + 4)), 0.0, 1.0, c->layer };
                if (strcmp(r.prim, "/") == 0 || !r.prim[0]) r.prim = "";
                pos += 8;
                if (item == UT_REFERENCE_LISTOP || c->ver >= 800) { // layer offset
                    memcpy(&r.offset, c->d + pos, 8);
                    memcpy(&r.scale, c->d + pos + 8, 8);
                    pos += 16;
                }
                if (item == UT_REFERENCE_LISTOP) { // customData
                    UsdDict d;
                    pos = cr_dict_at(c, pos, &d, 1);
                }
                if (keep) m[total++] = r;
            }
            all = m;
        } else { // integer list ops: skipped over
            uint64_t n = cr_u64(c, pos);
            pos += 8 + n * (t == UT_INT64_LISTOP || t == UT_UINT64_LISTOP ? 8 : 4);
        }
    }
    v->n = total;
    v->p = all ? all : ua_alloc(c->a, 16);
}

static void cr_value(Crate* c, uint64_t rep, UsdValue* v, int depth) {
    memset(v, 0, sizeof *v);
    if (depth > 16) return;
    int t = type_of(rep);
    if ((rep >> 63) & 1) {
        cr_array(c, t, rep, v);
        return;
    }
    if ((rep >> 62) & 1) {
        cr_inline(c, t, rep, v);
        return;
    }
    uint64_t pos = rep & 0xffffffffffffull;
    switch (t) {
    case UT_TOKEN_VECTOR:
    case UT_STRING_VECTOR:
    case UT_PATH_VECTOR: {
        uint32_t n;
        const char** s = cr_index_list(c, &pos, t == UT_TOKEN_VECTOR ? UT_TOKEN : t == UT_STRING_VECTOR ? UT_STRING : UT_PATH, &n);
        v->type = t == UT_TOKEN_VECTOR ? UT_TOKEN : t == UT_STRING_VECTOR ? UT_STRING : UT_PATH;
        v->array = true;
        v->n = n;
        v->p = s;
        return;
    }
    case UT_DOUBLE_VECTOR: {
        uint64_t n = cr_u64(c, pos);
        cr_raw_elems(c, UT_DOUBLE, pos + 8, n, v);
        v->array = true;
        return;
    }
    case UT_DICT:
    case UT_VARIANT_SELECTION: {
        UsdDict* d = ua_alloc(c->a, sizeof *d);
        if (!d) return;
        if (t == UT_DICT) cr_dict_at(c, pos, d, depth);
        else {
            uint64_t n = cr_u64(c, pos);
            pos += 8;
            if (n > 100000) return;
            d->keys = ua_alloc_raw(c->a, sizeof(char*) * (size_t)(n ? n : 1));
            d->vals = ua_alloc(c->a, sizeof(UsdValue) * (size_t)(n ? n : 1));
            if (!d->keys || !d->vals) return;
            for (uint64_t i = 0; i < n; i++, pos += 8) {
                d->keys[i] = cr_string(c, cr_u32(c, pos));
                d->vals[i] = usd_v_str(c->a, UT_STRING, cr_string(c, cr_u32(c, pos + 4)));
                d->n++;
            }
        }
        v->type = (uint16_t)t;
        v->n = 1;
        v->p = d;
        return;
    }
    case UT_TOKEN_LISTOP:
    case UT_STRING_LISTOP:
    case UT_PATH_LISTOP:
    case UT_REFERENCE_LISTOP:
    case UT_PAYLOAD_LISTOP:
    case UT_INT_LISTOP:
    case UT_INT64_LISTOP:
    case UT_UINT_LISTOP:
    case UT_UINT64_LISTOP: cr_listop(c, t, pos, v); return;
    case UT_PAYLOAD: {
        UsdRef* r = ua_alloc(c->a, sizeof *r);
        if (!r) return;
        r->asset = cr_string(c, cr_u32(c, pos));
        r->prim = cr_path(c, cr_u32(c, pos + 4));
        if (strcmp(r->prim, "/") == 0) r->prim = "";
        r->scale = 1.0;
        r->layer = c->layer;
        v->type = UT_PAYLOAD_LISTOP;
        v->array = true;
        v->n = 1;
        v->p = r;
        return;
    }
    case UT_VALUE: {
        int64_t jump = (int64_t)cr_u64(c, pos);
        cr_value(c, cr_u64(c, pos + (uint64_t)jump), v, depth + 1);
        return;
    }
    case UT_STRING:
    case UT_TOKEN:
    case UT_ASSET: { // not inlined (older writers)
        cr_inline(c, t, (uint64_t)cr_u32(c, pos), v);
        return;
    }
    default:
        if (usd_type_is_float(t) || usd_type_is_double(t) || usd_type_is_int(t)) cr_raw_elems(c, t, pos, 1, v);
        return;
    }
}

// Time samples at the value's offset: a jump to the times' ValueRep, a jump to the count and the values' ValueReps.
static void cr_samples(Crate* c, uint64_t rep, UsdProp* pr) {
    uint64_t pos = rep & 0xffffffffffffull;
    int64_t j1 = (int64_t)cr_u64(c, pos);
    pos += (uint64_t)j1;
    uint64_t times_rep = cr_u64(c, pos);
    pos += 8;
    int64_t j2 = (int64_t)cr_u64(c, pos);
    pos += (uint64_t)j2;
    uint64_t n = cr_u64(c, pos);
    pos += 8;
    UsdValue tv;
    cr_value(c, times_rep, &tv, 1);
    if (n > 10000000 || !cr_has(c, pos, n * 8)) {
        cr_fail(c, "bad time samples");
        return;
    }
    double* times = ua_alloc_raw(c->a, sizeof(double) * (size_t)(n ? n : 1));
    UsdValue* vals = ua_alloc(c->a, sizeof(UsdValue) * (size_t)(n ? n : 1));
    if (!times || !vals) return;
    usd_value_doubles(&tv, times, (int)n);
    for (uint64_t i = 0; i < n && !c->fail; i++) cr_value(c, cr_u64(c, pos + i * 8), &vals[i], 1);
    pr->times = times;
    pr->samples = vals;
    pr->nsamples = (int)n;
    pr->scap = (int)n;
}

// The node of a prim path (created under its parent's), the layer's pseudo-root for "/".
static UsdPrim* cr_node(Crate* c, uint32_t pi, int depth) {
    if (pi >= c->npaths || depth > 256) return NULL;
    if (c->pnode[pi]) return c->pnode[pi];
    if (c->pparent[pi] < 0) return c->pnode[pi] = c->layer->root;
    UsdPrim* parent = cr_node(c, (uint32_t)c->pparent[pi], depth + 1);
    if (!parent || c->ptok[pi] < 0) return NULL;
    const char* name = cr_token(c, (uint64_t)c->ptok[pi]);
    UsdPrim* p;
    if (name[0] == '{') { // {set=variant}
        char set[256], var[256];
        const char* eq = strchr(name, '=');
        const char* close = strchr(name, '}');
        if (!eq || !close || close < eq) return NULL;
        snprintf(set, sizeof set, "%.*s", (int)(eq - name - 1), name + 1);
        snprintf(var, sizeof var, "%.*s", (int)(close - eq - 1), eq + 1);
        UsdVariantSet* vs = usd_vset(c->a, parent, set, true);
        if (!vs) return NULL;
        if (!var[0]) return c->pnode[pi] = parent; // the variant set itself
        p = usd_variant(c->a, vs, var, true);
    } else {
        p = usd_child(parent, name);
        if (!p) {
            p = usd_new_prim(c->a, parent, name, "", USD_SPEC_OVER);
            if (p) p->defined = false;
        }
    }
    if (p) p->layer = c->layer;
    return c->pnode[pi] = p;
}

static void reorder_kids(UsdPrim* p, const UsdValue* order) {
    int k = 0;
    for (uint32_t i = 0; i < order->n; i++) {
        const char* name = usd_value_str(order, (int)i);
        for (int j = k; j < p->nkids; j++)
            if (strcmp(p->kids[j]->name, name) == 0) {
                UsdPrim* t = p->kids[j];
                memmove(p->kids + k + 1, p->kids + k, sizeof(UsdPrim*) * (size_t)(j - k));
                p->kids[k++] = t;
                break;
            }
    }
}

static void reorder_props(UsdPrim* p, const UsdValue* order) {
    int k = 0;
    for (uint32_t i = 0; i < order->n; i++) {
        const char* name = usd_value_str(order, (int)i);
        for (int j = k; j < p->nprops; j++)
            if (strcmp(p->props[j]->name, name) == 0) {
                UsdProp* t = p->props[j];
                memmove(p->props + k + 1, p->props + k, sizeof(UsdProp*) * (size_t)(j - k));
                p->props[k++] = t;
                break;
            }
    }
}

static void cr_prim_field(Crate* c, UsdPrim* p, const char* f, uint64_t rep, UsdValue* kids, UsdValue* props) {
    UsdArena* a = c->a;
    UsdLayer* L = c->layer;
    UsdValue v;
    cr_value(c, rep, &v, 0);
    if (p == L->root) { // layer metadata
        if (strcmp(f, "defaultPrim") == 0) L->default_prim = usd_value_str(&v, 0);
        else if (strcmp(f, "upAxis") == 0) L->up_axis = usd_value_str(&v, 0);
        else if (strcmp(f, "documentation") == 0) L->doc = usd_value_str(&v, 0);
        else if (strcmp(f, "metersPerUnit") == 0) L->mpu = usd_value_double(&v, 0.01), L->has_mpu = true;
        else if (strcmp(f, "startTimeCode") == 0) L->start = usd_value_double(&v, 0), L->has_start = true;
        else if (strcmp(f, "endTimeCode") == 0) L->end = usd_value_double(&v, 0), L->has_end = true;
        else if (strcmp(f, "timeCodesPerSecond") == 0) L->tcps = usd_value_double(&v, 24), L->has_tcps = true;
        else if (strcmp(f, "framesPerSecond") == 0) L->fps = usd_value_double(&v, 24), L->has_fps = true;
        else if (strcmp(f, "subLayers") == 0 && usd_type_is_string(v.type)) {
            L->sublayers = (const char**)v.p;
            L->nsub = (int)v.n;
        } else if (strcmp(f, "primChildren") == 0) *kids = v;
        return;
    }
    if (strcmp(f, "specifier") == 0) {
        int s = (int)usd_value_double(&v, 0);
        p->spec = (uint8_t)(s >= 0 && s <= 2 ? s : 0);
        p->defined = p->spec == USD_SPEC_DEF;
    } else if (strcmp(f, "typeName") == 0) p->type_name = usd_value_str(&v, 0) ? usd_value_str(&v, 0) : "";
    else if (strcmp(f, "primChildren") == 0) *kids = v;
    else if (strcmp(f, "properties") == 0) *props = v;
    else if (strcmp(f, "active") == 0) p->active = usd_value_double(&v, 1) != 0.0, p->has_active = true;
    else if (strcmp(f, "instanceable") == 0) p->instanceable = usd_value_double(&v, 0) != 0.0, p->has_instanceable = true;
    else if (strcmp(f, "kind") == 0) p->kind = usd_value_str(&v, 0);
    else if (strcmp(f, "apiSchemas") == 0) {
        for (uint32_t i = 0; i < v.n; i++)
            if (usd_value_str(&v, (int)i)) usd_add_api(a, p, usd_value_str(&v, (int)i));
    } else if (strcmp(f, "references") == 0 || strcmp(f, "payload") == 0) {
        bool payload = f[0] == 'p';
        // only a reference or payload value holds UsdRefs (a damaged file can give the field another type: found by the
        // importers' fuzz, a token list read as references)
        const UsdRef* r = v.type == UT_REFERENCE_LISTOP || v.type == UT_PAYLOAD_LISTOP ? v.p : NULL;
        for (uint32_t i = 0; r && i < v.n; i++) {
            UsdRef* n = ua_alloc_raw(a, sizeof *n * (size_t)(p->nrefs + 1));
            bool* np = ua_alloc_raw(a, sizeof *np * (size_t)(p->nrefs + 1));
            if (!n || !np) return;
            if (p->nrefs) {
                memcpy(n, p->refs, sizeof *n * (size_t)p->nrefs);
                memcpy(np, p->ref_payload, sizeof *np * (size_t)p->nrefs);
            }
            n[p->nrefs] = r[i];
            np[p->nrefs] = payload;
            p->refs = n;
            p->ref_payload = np;
            p->nrefs++;
        }
    } else if (strcmp(f, "inheritPaths") == 0 || strcmp(f, "inherits") == 0 || strcmp(f, "specializes") == 0) {
        if (v.type == UT_PATH && v.n) {
            const char** m = ua_alloc_raw(a, sizeof(char*) * (size_t)(p->ninherits + (int)v.n));
            if (!m) return;
            if (p->ninherits) memcpy(m, p->inherits, sizeof(char*) * (size_t)p->ninherits);
            memcpy(m + p->ninherits, v.p, sizeof(char*) * v.n);
            p->inherits = m;
            p->ninherits += (int)v.n;
        }
    } else if (strcmp(f, "variantSelection") == 0) {
        const UsdDict* d = v.type == UT_DICT || v.type == UT_VARIANT_SELECTION ? v.p : NULL;
        for (int i = 0; d && i < d->n; i++)
            if (usd_value_str(&d->vals[i], 0)) usd_set_vsel(a, p, d->keys[i], usd_value_str(&d->vals[i], 0));
    } else if (strcmp(f, "customData") == 0 || strcmp(f, "assetInfo") == 0) usd_add_meta(a, p, f, v);
}

static void cr_prop_field(Crate* c, UsdProp* pr, const char* f, uint64_t rep) {
    if (strcmp(f, "timeSamples") == 0 && type_of(rep) == UT_TIME_SAMPLES) {
        cr_samples(c, rep, pr);
        return;
    }
    UsdValue v;
    cr_value(c, rep, &v, 0);
    if (strcmp(f, "default") == 0) pr->def = v;
    else if (strcmp(f, "typeName") == 0) pr->type_name = usd_value_str(&v, 0);
    else if (strcmp(f, "variability") == 0) pr->uniform = usd_value_double(&v, 0) == 1.0;
    else if (strcmp(f, "custom") == 0) pr->custom = usd_value_double(&v, 0) != 0.0;
    else if (strcmp(f, "interpolation") == 0) pr->interpolation = usd_value_str(&v, 0);
    else if (strcmp(f, "colorSpace") == 0) pr->color_space = usd_value_str(&v, 0);
    else if (strcmp(f, "elementSize") == 0) pr->element_size = (int)usd_value_double(&v, 0);
    else if (strcmp(f, "targetPaths") == 0 || strcmp(f, "connectionPaths") == 0) {
        pr->has_targets = true;
        pr->ntargets = 0;
        for (uint32_t i = 0; i < v.n; i++)
            if (usd_value_str(&v, (int)i)) usd_add_target(c->a, pr, usd_value_str(&v, (int)i));
    }
}

bool usdc_parse(UsdStage* st, UsdLayer* layer, const uint8_t* data, size_t len) {
    Crate c = { data, len, st, &st->arena, layer, 0 };
    if (len < 88 || memcmp(data, "PXR-USDC", 8) != 0) return cr_fail(&c, "not a crate file");
    c.ver = data[8] * 10000 + data[9] * 100 + data[10];
    if (c.ver < 400) return cr_fail(&c, "crate version older than 0.4.0 not supported");
    if (data[8] != 0 || c.ver > 1299) return cr_fail(&c, "crate version too new");
    uint64_t toc = cr_u64(&c, 16);
    if (!cr_has(&c, toc, 8)) return cr_fail(&c, "bad table of contents");
    uint64_t s, z;
    // Tokens
    if (!cr_section(&c, toc, "TOKENS", &s, &z)) return cr_fail(&c, "no TOKENS");
    {
        uint64_t ntok = cr_u64(&c, s), usize = cr_u64(&c, s + 8), csize = cr_u64(&c, s + 16);
        if (ntok > len || usize > len * 255 || !cr_has(&c, s + 24, csize)) return cr_fail(&c, "bad TOKENS");
        char* buf = ua_alloc_raw(c.a, (size_t)usize + 1);
        size_t got = 0;
        if (!buf || !usd_lz4_decompress(data + s + 24, (size_t)csize, (uint8_t*)buf, (size_t)usize, &got))
            return cr_fail(&c, "bad TOKENS data");
        buf[got] = '\0';
        c.tok = ua_alloc_raw(c.a, sizeof(char*) * (size_t)(ntok ? ntok : 1));
        if (!c.tok) return cr_fail(&c, "out of memory");
        size_t p = 0;
        for (uint64_t i = 0; i < ntok; i++) {
            if (p > got) return cr_fail(&c, "missing tokens");
            c.tok[i] = buf + p;
            p += strlen(buf + p) + 1;
        }
        c.ntok = (uint32_t)ntok;
    }
    // Strings
    if (cr_section(&c, toc, "STRINGS", &s, &z)) {
        uint64_t n = cr_u64(&c, s);
        if (!cr_has(&c, s + 8, n * 4)) return cr_fail(&c, "bad STRINGS");
        c.str = ua_alloc_raw(c.a, sizeof(uint32_t) * (size_t)(n ? n : 1));
        if (!c.str) return cr_fail(&c, "out of memory");
        memcpy(c.str, data + s + 8, (size_t)n * 4);
        c.nstr = (uint32_t)n;
    }
    // Fields
    if (!cr_section(&c, toc, "FIELDS", &s, &z)) return cr_fail(&c, "no FIELDS");
    {
        uint64_t pos = s, n = cr_u64(&c, pos);
        pos += 8;
        if (n > len) return cr_fail(&c, "bad FIELDS");
        c.ftok = ua_alloc_raw(c.a, sizeof(uint32_t) * (size_t)(n ? n : 1));
        c.frep = ua_alloc_raw(c.a, sizeof(uint64_t) * (size_t)(n ? n : 1));
        if (!c.ftok || !c.frep || !cr_ints(&c, &pos, (size_t)n, false, c.ftok)) return false;
        uint64_t rsize = cr_u64(&c, pos);
        pos += 8;
        size_t got = 0;
        if (!cr_has(&c, pos, rsize) ||
            !usd_lz4_decompress(data + pos, (size_t)rsize, (uint8_t*)c.frep, (size_t)n * 8, &got) || got != n * 8)
            return cr_fail(&c, "bad FIELDS values");
        c.nfields = (uint32_t)n;
    }
    // Field sets
    if (!cr_section(&c, toc, "FIELDSETS", &s, &z)) return cr_fail(&c, "no FIELDSETS");
    {
        uint64_t pos = s, n = cr_u64(&c, pos);
        pos += 8;
        if (n > len) return cr_fail(&c, "bad FIELDSETS");
        c.fsets = ua_alloc_raw(c.a, sizeof(uint32_t) * (size_t)(n ? n : 1));
        if (!c.fsets || !cr_ints(&c, &pos, (size_t)n, false, c.fsets)) return false;
        c.nfsets = (uint32_t)n;
    }
    // Paths
    if (!cr_section(&c, toc, "PATHS", &s, &z)) return cr_fail(&c, "no PATHS");
    {
        uint64_t pos = s, np = cr_u64(&c, pos);
        uint64_t ne = cr_u64(&c, pos + 8);
        pos += 16;
        if (np > len || ne > len) return cr_fail(&c, "bad PATHS");
        c.npaths = (uint32_t)np;
        c.pparent = ua_alloc_raw(c.a, sizeof(int32_t) * (size_t)(np ? np : 1));
        c.ptok = ua_alloc_raw(c.a, sizeof(int32_t) * (size_t)(np ? np : 1));
        c.pstr = ua_alloc(c.a, sizeof(char*) * (size_t)(np ? np : 1));
        c.pnode = ua_alloc(c.a, sizeof(UsdPrim*) * (size_t)(np ? np : 1));
        uint32_t* pidx = malloc(sizeof(uint32_t) * (size_t)(ne ? ne : 1));
        int32_t* etok = malloc(sizeof(int32_t) * (size_t)(ne ? ne : 1));
        int32_t* jump = malloc(sizeof(int32_t) * (size_t)(ne ? ne : 1));
        int64_t* stack = malloc(sizeof(int64_t) * 2 * (size_t)(ne + 1));
        bool ok = c.pparent && c.ptok && c.pstr && c.pnode && pidx && etok && jump && stack &&
                  cr_ints(&c, &pos, (size_t)ne, false, pidx) && cr_ints(&c, &pos, (size_t)ne, false, etok) &&
                  cr_ints(&c, &pos, (size_t)ne, false, jump);
        if (ok) {
            for (uint64_t i = 0; i < np; i++) c.pparent[i] = -1, c.ptok[i] = 0;
            // Depth first: each entry is followed by its first child; a positive jump also points to its sibling
            int64_t sp = 0;
            if (ne) stack[sp++] = 0, stack[sp++] = -1;
            bool root_seen = false;
            while (sp > 0 && ok) {
                int64_t parent = stack[--sp];
                int64_t cur = stack[--sp];
                for (;;) {
                    if (cur < 0 || (uint64_t)cur >= ne) {
                        ok = false;
                        break;
                    }
                    int64_t ti = cur++;
                    uint32_t pi = pidx[ti];
                    if (pi >= np) {
                        ok = false;
                        break;
                    }
                    if (!root_seen && parent < 0) root_seen = true;
                    else {
                        c.pparent[pi] = (int32_t)parent;
                        c.ptok[pi] = etok[ti];
                    }
                    bool child = jump[ti] > 0 || jump[ti] == -1, sib = jump[ti] >= 0;
                    if (child) {
                        if (sib) {
                            stack[sp++] = ti + jump[ti];
                            stack[sp++] = parent;
                        }
                        parent = pi;
                    }
                    if (!child && !sib) break;
                }
            }
        }
        free(pidx);
        free(etok);
        free(jump);
        free(stack);
        if (!ok) return cr_fail(&c, "bad path tree");
    }
    // Specs
    if (!cr_section(&c, toc, "SPECS", &s, &z)) return cr_fail(&c, "no SPECS");
    uint64_t pos = s, ns = cr_u64(&c, pos);
    pos += 8;
    if (ns > len) return cr_fail(&c, "bad SPECS");
    uint32_t* spath = malloc(sizeof(uint32_t) * (size_t)(ns ? ns : 1));
    uint32_t* sfset = malloc(sizeof(uint32_t) * (size_t)(ns ? ns : 1));
    uint32_t* stype = malloc(sizeof(uint32_t) * (size_t)(ns ? ns : 1));
    UsdValue* kids_order = calloc((size_t)c.npaths + 1, sizeof(UsdValue));
    UsdValue* props_order = calloc((size_t)c.npaths + 1, sizeof(UsdValue));
    bool ok = spath && sfset && stype && kids_order && props_order && cr_ints(&c, &pos, (size_t)ns, false, spath) &&
              cr_ints(&c, &pos, (size_t)ns, false, sfset) && cr_ints(&c, &pos, (size_t)ns, false, stype);
    for (uint64_t i = 0; ok && i < ns && !c.fail; i++) {
        uint32_t pi = spath[i], type = stype[i];
        if (pi >= c.npaths || sfset[i] >= c.nfsets) {
            ok = cr_fail(&c, "bad spec");
            break;
        }
        UsdPrim* p = NULL;
        UsdProp* pr = NULL;
        if (type == SPEC_PRIM || type == SPEC_PSEUDO_ROOT || type == SPEC_VARIANT) p = cr_node(&c, pi, 0);
        else if (type == SPEC_ATTRIBUTE || type == SPEC_RELATIONSHIP) {
            if (c.ptok[pi] >= 0 || c.pparent[pi] < 0) continue;
            UsdPrim* owner = cr_node(&c, (uint32_t)c.pparent[pi], 0);
            if (!owner) continue;
            pr = usd_add_prop(c.a, owner, cr_token(&c, (uint64_t)(-(int64_t)c.ptok[pi])));
            if (!pr) continue;
            pr->rel = type == SPEC_RELATIONSHIP;
            pr->layer = layer;
        } else continue;
        if (!p && !pr) continue;
        for (uint32_t k = sfset[i]; k < c.nfsets && c.fsets[k] != 0xffffffffu && !c.fail; k++) {
            uint32_t fi = c.fsets[k];
            if (fi >= c.nfields) break;
            const char* fname = cr_token(&c, c.ftok[fi]);
            if (p) cr_prim_field(&c, p, fname, c.frep[fi], &kids_order[pi], &props_order[pi]);
            else cr_prop_field(&c, pr, fname, c.frep[fi]);
        }
        if (p && p != layer->root && type == SPEC_PRIM) p->defined = p->spec == USD_SPEC_DEF;
    }
    for (uint32_t pi = 0; ok && pi < c.npaths; pi++) {
        UsdPrim* p = c.pnode[pi];
        if (!p) continue;
        if (kids_order[pi].n) reorder_kids(p, &kids_order[pi]);
        if (props_order[pi].n) reorder_props(p, &props_order[pi]);
    }
    free(spath);
    free(sfset);
    free(stype);
    free(kids_order);
    free(props_order);
    return ok && !c.fail;
}

// --- Writer --------------------------------------------------------------------------------------------------------

typedef struct WBuf {
    uint8_t* p;
    size_t n, cap;
    bool fail;
} WBuf;

static bool wb_need(WBuf* b, size_t more) {
    if (b->n + more <= b->cap) return true;
    size_t c = b->cap ? b->cap * 2 : 1 << 16;
    while (c < b->n + more) c *= 2;
    uint8_t* q = realloc(b->p, c);
    if (!q) {
        b->fail = true;
        return false;
    }
    b->p = q;
    b->cap = c;
    return true;
}

static void wb_put(WBuf* b, const void* d, size_t n) {
    if (!wb_need(b, n)) return;
    memcpy(b->p + b->n, d, n);
    b->n += n;
}
static void wb_u8(WBuf* b, uint8_t v) { wb_put(b, &v, 1); }
static void wb_u32(WBuf* b, uint32_t v) { wb_put(b, &v, 4); }
static void wb_u64(WBuf* b, uint64_t v) { wb_put(b, &v, 8); }

// String -> index tables (open addressing)
typedef struct StrMap {
    const char** keys;
    uint32_t* vals;
    uint32_t cap, count;
} StrMap;

static uint64_t hash_str(const char* s) {
    uint64_t h = 1469598103934665603ull;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 1099511628211ull;
    return h;
}

static bool sm_grow(StrMap* m) {
    uint32_t cap = m->cap ? m->cap * 2 : 1024;
    const char** k = calloc(cap, sizeof *k);
    uint32_t* v = calloc(cap, sizeof *v);
    if (!k || !v) {
        free(k);
        free(v);
        return false;
    }
    for (uint32_t i = 0; i < m->cap; i++)
        if (m->keys[i]) {
            uint32_t j = (uint32_t)hash_str(m->keys[i]) & (cap - 1);
            while (k[j]) j = (j + 1) & (cap - 1);
            k[j] = m->keys[i];
            v[j] = m->vals[i];
        }
    free(m->keys);
    free(m->vals);
    m->keys = k;
    m->vals = v;
    m->cap = cap;
    return true;
}

// The index of s, or `next` stored for it when it is new (*added true).
static uint32_t sm_get(StrMap* m, const char* s, uint32_t next, bool* added) {
    *added = false;
    if ((m->count + 1) * 2 > m->cap && !sm_grow(m)) return 0;
    uint32_t j = (uint32_t)hash_str(s) & (m->cap - 1);
    while (m->keys[j]) {
        if (strcmp(m->keys[j], s) == 0) return m->vals[j];
        j = (j + 1) & (m->cap - 1);
    }
    m->keys[j] = s;
    m->vals[j] = next;
    m->count++;
    *added = true;
    return next;
}

typedef struct CW {
    WBuf out;
    StrMap tokmap, strmap;
    UsdArena arena;            // the tokens' text
    const char** tok;
    uint32_t ntok, tokcap;
    uint32_t* str; // token of each string
    uint32_t nstr, strcap;
    uint32_t* ftok;
    uint64_t* frep;
    uint32_t nfields, fcap;
    uint32_t* fsets;
    uint32_t nfsets, fscap;
    // Path tree: parent, element token (negative for properties), first child / next sibling
    int32_t* pparent;
    int32_t* ptok;
    int32_t* pfirst;
    int32_t* plast;
    int32_t* pnext;
    uint32_t npaths, pcap;
    StrMap pathmap;            // "parent index/token/prop" key -> path index
    char** pathkeys;           // owned keys
    uint32_t* specs;           // path, fieldset, type
    uint32_t nspecs, scap;
    bool fail;
} CW;

static bool cw_grow(void** p, uint32_t* cap, uint32_t need, size_t elem) {
    if (need <= *cap) return true;
    uint32_t c = *cap ? *cap * 2 : 256;
    while (c < need) c *= 2;
    void* q = realloc(*p, elem * c);
    if (!q) return false;
    *p = q;
    *cap = c;
    return true;
}

static bool sm_find(const StrMap* m, const char* s, uint32_t* out) {
    if (!m->cap) return false;
    uint32_t j = (uint32_t)hash_str(s) & (m->cap - 1);
    while (m->keys[j]) {
        if (strcmp(m->keys[j], s) == 0) {
            *out = m->vals[j];
            return true;
        }
        j = (j + 1) & (m->cap - 1);
    }
    return false;
}

// The token's index; a new token keeps its own copy of the text (callers may pass a scratch buffer).
static uint32_t cw_token(CW* w, const char* s) {
    uint32_t i;
    if (sm_find(&w->tokmap, s, &i)) return i;
    const char* own = ua_strdup(&w->arena, s);
    bool added;
    i = sm_get(&w->tokmap, own, w->ntok, &added);
    if (added) {
        if (!cw_grow((void**)&w->tok, &w->tokcap, w->ntok + 1, sizeof(char*))) {
            w->fail = true;
            return 0;
        }
        w->tok[w->ntok++] = own;
    }
    return i;
}

static uint32_t cw_string(CW* w, const char* s) {
    bool added;
    uint32_t i = sm_get(&w->strmap, s, w->nstr, &added);
    if (added) {
        if (!cw_grow((void**)&w->str, &w->strcap, w->nstr + 1, sizeof(uint32_t))) {
            w->fail = true;
            return 0;
        }
        w->str[w->nstr++] = cw_token(w, s);
    }
    return i;
}

static int32_t cw_path_child(CW* w, int32_t parent, const char* name, bool prop) {
    uint32_t t = cw_token(w, name);
    char key[64];
    snprintf(key, sizeof key, "%d/%u/%d", parent, t, prop);
    char* own = malloc(strlen(key) + 1); // the map keeps the key pointer
    if (!own) {
        w->fail = true;
        return 0;
    }
    strcpy(own, key);
    bool added;
    uint32_t idx = sm_get(&w->pathmap, own, w->npaths, &added);
    if (!added) {
        free(own);
        return (int32_t)idx;
    }
    if (w->npaths + 1 > w->pcap) {
        uint32_t cap = w->pcap ? w->pcap * 2 : 256;
        void* arrs[6] = { w->pparent, w->ptok, w->pfirst, w->plast, w->pnext, w->pathkeys };
        size_t sizes[6] = { 4, 4, 4, 4, 4, sizeof(char*) };
        for (int k = 0; k < 6; k++) {
            void* q = realloc(arrs[k], sizes[k] * cap);
            if (!q) {
                w->fail = true;
                return 0;
            }
            arrs[k] = q;
        }
        w->pparent = arrs[0];
        w->ptok = arrs[1];
        w->pfirst = arrs[2];
        w->plast = arrs[3];
        w->pnext = arrs[4];
        w->pathkeys = arrs[5];
        w->pcap = cap;
    }
    uint32_t i = w->npaths++;
    w->pathkeys[i] = own;
    w->pparent[i] = parent;
    w->ptok[i] = prop ? -(int32_t)t : (int32_t)t;
    w->pfirst[i] = w->plast[i] = w->pnext[i] = -1;
    if (parent >= 0) {
        if (w->plast[parent] < 0) w->pfirst[parent] = (int32_t)i;
        else w->pnext[w->plast[parent]] = (int32_t)i;
        w->plast[parent] = (int32_t)i;
    }
    return (int32_t)i;
}

// The index of an absolute path string ("/a/b", "/a/b.prop"), its prefixes added.
static int32_t cw_path(CW* w, const char* path) {
    int32_t cur = 0;
    const char* c = path;
    while (*c == '/') c++;
    char name[512];
    while (*c) {
        size_t n = 0;
        while (c[n] && c[n] != '/' && c[n] != '.' && n + 1 < sizeof name) name[n] = c[n], n++;
        name[n] = '\0';
        cur = cw_path_child(w, cur, name, false);
        c += n;
        if (*c == '.') {
            c++;
            snprintf(name, sizeof name, "%s", c);
            char* br = strchr(name, '[');
            if (br) *br = '\0';
            return cw_path_child(w, cur, name, true);
        }
        while (*c == '/') c++;
    }
    return cur;
}

static void cw_field(CW* w, const char* name, uint64_t rep) {
    if (w->nfields + 1 > w->fcap) {
        uint32_t cap = w->fcap ? w->fcap * 2 : 1024;
        uint32_t* t = realloc(w->ftok, sizeof(uint32_t) * cap);
        if (t) w->ftok = t;
        uint64_t* r = realloc(w->frep, sizeof(uint64_t) * cap);
        if (r) w->frep = r;
        if (!t || !r) {
            w->fail = true;
            return;
        }
        w->fcap = cap;
    }
    uint32_t i = w->nfields++;
    w->ftok[i] = cw_token(w, name);
    w->frep[i] = rep;
    if (!cw_grow((void**)&w->fsets, &w->fscap, w->nfsets + 1, sizeof(uint32_t))) {
        w->fail = true;
        return;
    }
    w->fsets[w->nfsets++] = i;
}

static uint64_t rep_of(int type, bool array, bool inlined, uint64_t payload) {
    return (array ? 1ull << 63 : 0) | (inlined ? 1ull << 62 : 0) | ((uint64_t)(type & 0xff) << 48) |
           (payload & 0xffffffffffffull);
}

static uint64_t inline_u32(int type, uint32_t v) { return rep_of(type, false, true, v); }

// Integers, compressed when there are 16 or more (crate 0.5.0+).
static void cw_ints(CW* w, const void* ints, size_t n, bool wide) {
    size_t eb = usd_int_encoded_bound(n, wide);
    uint8_t* enc = malloc(eb);
    uint8_t* cmp = malloc(usd_lz4_bound(eb) + 1);
    if (!enc || !cmp) {
        free(enc);
        free(cmp);
        w->fail = true;
        return;
    }
    size_t en = usd_int_encode(ints, n, wide, enc);
    size_t cn = usd_lz4_compress(enc, en, cmp);
    wb_u64(&w->out, cn);
    wb_put(&w->out, cmp, cn);
    free(enc);
    free(cmp);
}

static uint64_t cw_value(CW* w, const UsdValue* v);

static uint64_t cw_scalar(CW* w, const UsdValue* v) {
    int t = v->type;
    if (t == UT_VALUE_BLOCK) return inline_u32(UT_VALUE_BLOCK, 0);
    if (t == UT_TOKEN || t == UT_ASSET) return inline_u32(t, cw_token(w, usd_value_str(v, 0)));
    if (t == UT_STRING) return inline_u32(t, cw_string(w, usd_value_str(v, 0)));
    if (t == UT_BOOL || t == UT_UCHAR) return inline_u32(t, *(const uint8_t*)v->p);
    if (t == UT_INT || t == UT_UINT || t == UT_SPECIFIER || t == UT_VARIABILITY || t == UT_PERMISSION)
        return inline_u32(t, *(const uint32_t*)v->p);
    if (t == UT_FLOAT) return inline_u32(t, *(const uint32_t*)v->p);
    if (t == UT_HALF) return inline_u32(t, usd_float_to_half(*(const float*)v->p));
    if (t == UT_DOUBLE || t == UT_TIMECODE) {
        double d = *(const double*)v->p;
        float f = (float)d;
        if ((double)f == d) {
            uint32_t bits;
            memcpy(&bits, &f, 4);
            return inline_u32(t, bits);
        }
    }
    if (t == UT_DICT) {
        const UsdDict* d = v->p;
        uint64_t* reps = calloc((size_t)d->n + 1, sizeof(uint64_t));
        if (!reps) {
            w->fail = true;
            return 0;
        }
        for (int i = 0; i < d->n; i++) reps[i] = cw_value(w, &d->vals[i]);
        uint64_t at = w->out.n;
        wb_u64(&w->out, (uint64_t)d->n);
        for (int i = 0; i < d->n; i++) {
            wb_u32(&w->out, cw_string(w, d->keys[i]));
            wb_u64(&w->out, 8); // the value's rep follows
            wb_u64(&w->out, reps[i]);
        }
        free(reps);
        return rep_of(UT_DICT, false, false, at);
    }
    // Other numbers: raw at an offset
    uint64_t at = w->out.n;
    int comps = usd_type_comps(t);
    if (t == UT_QUATF || t == UT_QUATH || t == UT_QUATD) {
        for (int k = 0; k < 4; k++) {
            int s = (k + 1) & 3; // x y z w from w x y z
            if (t == UT_QUATD) wb_put(&w->out, (const double*)v->p + s, 8);
            else if (t == UT_QUATF) wb_put(&w->out, (const float*)v->p + s, 4);
            else {
                uint16_t h = usd_float_to_half(((const float*)v->p)[s]);
                wb_put(&w->out, &h, 2);
            }
        }
    } else if (t == UT_VEC2H || t == UT_VEC3H || t == UT_VEC4H) {
        for (int k = 0; k < comps; k++) {
            uint16_t h = usd_float_to_half(((const float*)v->p)[k]);
            wb_put(&w->out, &h, 2);
        }
    } else wb_put(&w->out, v->p, (size_t)comps * (size_t)usd_type_storage(t));
    return rep_of(t, false, false, at);
}

static uint64_t cw_array(CW* w, const UsdValue* v) {
    int t = v->type;
    uint64_t at = w->out.n;
    size_t n = v->n, comps = (size_t)usd_type_comps(t);
    wb_u64(&w->out, (uint64_t)n);
    if (usd_type_is_string(t)) {
        for (size_t i = 0; i < n; i++)
            wb_u32(&w->out, t == UT_STRING ? cw_string(w, usd_value_str(v, (int)i)) : cw_token(w, usd_value_str(v, (int)i)));
        return rep_of(t, true, false, at);
    }
    if ((t == UT_INT || t == UT_UINT || t == UT_INT64 || t == UT_UINT64) && n >= 16) {
        cw_ints(w, v->p, n, t == UT_INT64 || t == UT_UINT64);
        return rep_of(t, true, false, at) | (1ull << 61);
    }
    if (t == UT_QUATF || t == UT_QUATH || t == UT_QUATD) {
        for (size_t e = 0; e < n; e++)
            for (int k = 0; k < 4; k++) {
                int s = (k + 1) & 3;
                if (t == UT_QUATD) wb_put(&w->out, (const double*)v->p + e * 4 + s, 8);
                else if (t == UT_QUATF) wb_put(&w->out, (const float*)v->p + e * 4 + s, 4);
                else {
                    uint16_t h = usd_float_to_half(((const float*)v->p)[e * 4 + s]);
                    wb_put(&w->out, &h, 2);
                }
            }
        return rep_of(t, true, false, at);
    }
    if (t == UT_HALF || t == UT_VEC2H || t == UT_VEC3H || t == UT_VEC4H) {
        if (!wb_need(&w->out, n * comps * 2)) return 0;
        for (size_t i = 0; i < n * comps; i++) {
            uint16_t h = usd_float_to_half(((const float*)v->p)[i]);
            memcpy(w->out.p + w->out.n + i * 2, &h, 2);
        }
        w->out.n += n * comps * 2;
        return rep_of(t, true, false, at);
    }
    wb_put(&w->out, v->p, n * comps * (size_t)usd_type_storage(t));
    return rep_of(t, true, false, at);
}

static uint64_t cw_value(CW* w, const UsdValue* v) {
    if (v->array) return cw_array(w, v);
    return cw_scalar(w, v);
}

static uint64_t cw_token_vector(CW* w, int type, const char* const* names, int n) {
    uint64_t at = w->out.n;
    wb_u64(&w->out, (uint64_t)n);
    for (int i = 0; i < n; i++) wb_u32(&w->out, type == UT_STRING_VECTOR ? cw_string(w, names[i]) : cw_token(w, names[i]));
    return rep_of(type, false, false, at);
}

static uint64_t cw_path_listop(CW* w, const char* const* paths, int n) {
    int32_t* idx = malloc(sizeof(int32_t) * (size_t)(n ? n : 1));
    if (!idx) {
        w->fail = true;
        return 0;
    }
    for (int i = 0; i < n; i++) idx[i] = cw_path(w, paths[i]);
    uint64_t at = w->out.n;
    wb_u8(&w->out, n ? 1 | 2 : 1); // explicit (with items)
    if (n) {
        wb_u64(&w->out, (uint64_t)n);
        for (int i = 0; i < n; i++) wb_u32(&w->out, (uint32_t)idx[i]);
    }
    free(idx);
    return rep_of(UT_PATH_LISTOP, false, false, at);
}

static uint64_t cw_samples(CW* w, const UsdProp* pr) {
    uint64_t* reps = malloc(sizeof(uint64_t) * (size_t)pr->nsamples);
    if (!reps) {
        w->fail = true;
        return 0;
    }
    uint64_t tat = w->out.n;
    wb_u64(&w->out, (uint64_t)pr->nsamples);
    wb_put(&w->out, pr->times, sizeof(double) * (size_t)pr->nsamples);
    uint64_t times_rep = rep_of(UT_DOUBLE_VECTOR, false, false, tat);
    for (int i = 0; i < pr->nsamples; i++) reps[i] = cw_value(w, &pr->samples[i]);
    uint64_t at = w->out.n;
    wb_u64(&w->out, 8);
    wb_u64(&w->out, times_rep);
    wb_u64(&w->out, 8);
    wb_u64(&w->out, (uint64_t)pr->nsamples);
    wb_put(&w->out, reps, sizeof(uint64_t) * (size_t)pr->nsamples);
    free(reps);
    return rep_of(UT_TIME_SAMPLES, false, false, at);
}

static void cw_spec(CW* w, int32_t path, uint32_t fset, uint32_t type) {
    if (!cw_grow((void**)&w->specs, &w->scap, w->nspecs * 3 + 3, sizeof(uint32_t))) {
        w->fail = true;
        return;
    }
    w->specs[w->nspecs * 3] = (uint32_t)path;
    w->specs[w->nspecs * 3 + 1] = fset;
    w->specs[w->nspecs * 3 + 2] = type;
    w->nspecs++;
}

static void cw_end_fset(CW* w) {
    if (!cw_grow((void**)&w->fsets, &w->fscap, w->nfsets + 1, sizeof(uint32_t))) {
        w->fail = true;
        return;
    }
    w->fsets[w->nfsets++] = 0xffffffffu;
}

static void cw_prim(CW* w, const UsdPrim* p, int32_t path) {
    // Children and properties first (their paths), then this spec's fields
    const char** knames = malloc(sizeof(char*) * (size_t)(p->nkids + 1));
    const char** pnames = malloc(sizeof(char*) * (size_t)(p->nprops + 1));
    if (!knames || !pnames) {
        free(knames);
        free(pnames);
        w->fail = true;
        return;
    }
    for (int i = 0; i < p->nkids; i++) knames[i] = p->kids[i]->name;
    for (int i = 0; i < p->nprops; i++) pnames[i] = p->props[i]->name;
    uint32_t fset = w->nfsets;
    cw_field(w, "specifier", inline_u32(UT_SPECIFIER, p->spec));
    if (p->type_name[0]) cw_field(w, "typeName", inline_u32(UT_TOKEN, cw_token(w, p->type_name)));
    if (p->napi) {
        uint64_t at = w->out.n;
        wb_u8(&w->out, 32); // prepended items
        wb_u64(&w->out, (uint64_t)p->napi);
        for (int i = 0; i < p->napi; i++) wb_u32(&w->out, cw_token(w, p->api[i]));
        cw_field(w, "apiSchemas", rep_of(UT_TOKEN_LISTOP, false, false, at));
    }
    int nref = 0;
    for (int i = 0; i < p->nrefs; i++) nref += !(p->ref_payload && p->ref_payload[i]);
    if (nref) { // M6c: references, prepended (asset, prim path, layer offset, empty customData)
        uint32_t* sidx = malloc(sizeof(uint32_t) * (size_t)nref * 2);
        if (sidx) {
            int k = 0;
            for (int i = 0; i < p->nrefs; i++) {
                if (p->ref_payload && p->ref_payload[i]) continue;
                sidx[2 * k] = cw_string(w, p->refs[i].asset);
                sidx[2 * k + 1] = (uint32_t)cw_path(w, p->refs[i].prim[0] ? p->refs[i].prim : "/");
                k++;
            }
            uint64_t at = w->out.n;
            wb_u8(&w->out, 32);
            wb_u64(&w->out, (uint64_t)nref);
            k = 0;
            for (int i = 0; i < p->nrefs; i++) {
                if (p->ref_payload && p->ref_payload[i]) continue;
                wb_u32(&w->out, sidx[2 * k]);
                wb_u32(&w->out, sidx[2 * k + 1]);
                double off = p->refs[i].offset, sc = p->refs[i].scale != 0 ? p->refs[i].scale : 1.0;
                wb_put(&w->out, &off, 8);
                wb_put(&w->out, &sc, 8);
                wb_u64(&w->out, 0); // customData: an empty dictionary
                k++;
            }
            free(sidx);
            cw_field(w, "references", rep_of(UT_REFERENCE_LISTOP, false, false, at));
        } else w->fail = true;
    }
    for (int i = 0; i < p->nmeta; i++) cw_field(w, p->meta[i].key, cw_value(w, &p->meta[i].v));
    if (p->kind) cw_field(w, "kind", inline_u32(UT_TOKEN, cw_token(w, p->kind)));
    if (p->has_active && !p->active) cw_field(w, "active", inline_u32(UT_BOOL, 0));
    if (p->has_instanceable) cw_field(w, "instanceable", inline_u32(UT_BOOL, p->instanceable));
    if (p->nkids) cw_field(w, "primChildren", cw_token_vector(w, UT_TOKEN_VECTOR, knames, p->nkids));
    if (p->nprops) cw_field(w, "properties", cw_token_vector(w, UT_TOKEN_VECTOR, pnames, p->nprops));
    cw_end_fset(w);
    cw_spec(w, path, fset, SPEC_PRIM);
    for (int i = 0; i < p->nprops && !w->fail; i++) {
        const UsdProp* pr = p->props[i];
        int32_t pp = cw_path_child(w, path, pr->name, true);
        uint32_t fs = w->nfsets;
        if (pr->rel) {
            if (pr->custom) cw_field(w, "custom", inline_u32(UT_BOOL, 1));
            if (pr->has_targets) cw_field(w, "targetPaths", cw_path_listop(w, pr->targets, pr->ntargets));
            cw_field(w, "variability", inline_u32(UT_VARIABILITY, 1));
            cw_end_fset(w);
            cw_spec(w, pp, fs, SPEC_RELATIONSHIP);
            continue;
        }
        if (pr->has_targets) cw_field(w, "connectionPaths", cw_path_listop(w, pr->targets, pr->ntargets));
        if (pr->custom) cw_field(w, "custom", inline_u32(UT_BOOL, 1));
        if (pr->def.type) cw_field(w, "default", cw_value(w, &pr->def));
        if (pr->element_size) cw_field(w, "elementSize", inline_u32(UT_INT, (uint32_t)pr->element_size));
        if (pr->interpolation) cw_field(w, "interpolation", inline_u32(UT_TOKEN, cw_token(w, pr->interpolation)));
        if (pr->color_space) cw_field(w, "colorSpace", inline_u32(UT_TOKEN, cw_token(w, pr->color_space)));
        if (pr->nsamples) cw_field(w, "timeSamples", cw_samples(w, pr));
        cw_field(w, "typeName", inline_u32(UT_TOKEN, cw_token(w, pr->type_name ? pr->type_name : "token")));
        if (pr->uniform) cw_field(w, "variability", inline_u32(UT_VARIABILITY, 1));
        cw_end_fset(w);
        cw_spec(w, pp, fs, SPEC_ATTRIBUTE);
    }
    for (int i = 0; i < p->nkids && !w->fail; i++) cw_prim(w, p->kids[i], cw_path_child(w, path, p->kids[i]->name, false));
    free(knames);
    free(pnames);
}

static void cw_section_ints(CW* w, const uint32_t* v, size_t n) { cw_ints(w, v, n, false); }

static void cw_emit_paths(CW* w, int32_t first, uint32_t* pidx, int32_t* etok, int32_t* jump, uint32_t* count) {
    // Iterative: a stack of the chains being walked
    int32_t* stack = malloc(sizeof(int32_t) * (size_t)(w->npaths + 1) * 2);
    if (!stack) {
        w->fail = true;
        return;
    }
    int sp = 0;
    int32_t n = first;
    for (;;) {
        while (n >= 0) {
            uint32_t idx = (*count)++;
            pidx[idx] = (uint32_t)n;
            etok[idx] = w->ptok[n];
            bool child = w->pfirst[n] >= 0, sib = w->pnext[n] >= 0;
            jump[idx] = child && sib ? 0 : sib ? 0 : child ? -1 : -2; // child+sibling fixed when the sibling starts
            if (child) {
                stack[sp++] = (int32_t)idx;
                stack[sp++] = w->pnext[n];
                n = w->pfirst[n];
            } else n = w->pnext[n];
        }
        if (sp == 0) break;
        n = stack[--sp];
        int32_t from = stack[--sp];
        if (n >= 0) jump[from] = (int32_t)(*count - (uint32_t)from); // its sibling starts here
    }
    free(stack);
}

static size_t value_bytes(const UsdValue* v) {
    if (!v->type || !v->p) return 0;
    return 16 + (size_t)v->n * (size_t)usd_type_comps(v->type) * (size_t)usd_type_storage(v->type);
}

// About the size of a tree's values in the file (to size the output once).
static size_t prim_bytes(const UsdPrim* p, int depth) {
    size_t n = 64;
    if (depth > 512) return n;
    for (int i = 0; i < p->nprops; i++) {
        const UsdProp* pr = p->props[i];
        n += 64 + value_bytes(&pr->def);
        for (int k = 0; k < pr->nsamples; k++) n += 24 + value_bytes(&pr->samples[k]);
    }
    for (int i = 0; i < p->nkids; i++) n += prim_bytes(p->kids[i], depth + 1);
    return n;
}

bool usdc_write(const UsdLayer* l, uint8_t** out_data, size_t* out_len) {
    CW w;
    memset(&w, 0, sizeof w);
    *out_data = NULL;
    *out_len = 0;
    wb_need(&w.out, 88 + prim_bytes(l->root, 0) + (1u << 20)); // the whole file at once (no copies as it grows)
    memset(w.out.p, 0, 88);
    w.out.n = 88;
    cw_token(&w, ""); // token 0: no property may have it (its index is negated)
    int32_t root = cw_path_child(&w, -1, "", false);
    // Pseudo-root
    {
        const char** knames = malloc(sizeof(char*) * (size_t)(l->root->nkids + 1));
        if (!knames) return false;
        for (int i = 0; i < l->root->nkids; i++) knames[i] = l->root->kids[i]->name;
        uint32_t fset = w.nfsets;
        if (l->default_prim) cw_field(&w, "defaultPrim", inline_u32(UT_TOKEN, cw_token(&w, l->default_prim)));
        if (l->doc) cw_field(&w, "documentation", inline_u32(UT_STRING, cw_string(&w, l->doc)));
        UsdValue d = { UT_DOUBLE, false, 1, NULL };
        double x;
        d.p = &x;
        if (l->has_end) x = l->end, cw_field(&w, "endTimeCode", cw_value(&w, &d));
        if (l->has_fps) x = l->fps, cw_field(&w, "framesPerSecond", cw_value(&w, &d));
        if (l->has_mpu) x = l->mpu, cw_field(&w, "metersPerUnit", cw_value(&w, &d));
        if (l->has_start) x = l->start, cw_field(&w, "startTimeCode", cw_value(&w, &d));
        if (l->has_tcps) x = l->tcps, cw_field(&w, "timeCodesPerSecond", cw_value(&w, &d));
        if (l->up_axis) cw_field(&w, "upAxis", inline_u32(UT_TOKEN, cw_token(&w, l->up_axis)));
        if (l->nsub) cw_field(&w, "subLayers", cw_token_vector(&w, UT_STRING_VECTOR, l->sublayers, l->nsub)); // P6
        if (l->root->nkids) cw_field(&w, "primChildren", cw_token_vector(&w, UT_TOKEN_VECTOR, knames, l->root->nkids));
        cw_end_fset(&w);
        cw_spec(&w, root, fset, SPEC_PSEUDO_ROOT);
        free(knames);
    }
    for (int i = 0; i < l->root->nkids && !w.fail; i++)
        cw_prim(&w, l->root->kids[i], cw_path_child(&w, root, l->root->kids[i]->name, false));

    // Sections
    struct { const char* name; uint64_t start, size; } sec[6];
    int nsec = 0;
#define SEC_BEGIN(nm) (sec[nsec].name = (nm), sec[nsec].start = w.out.n)
#define SEC_END() (sec[nsec].size = w.out.n - sec[nsec].start, nsec++)
    SEC_BEGIN("TOKENS");
    {
        size_t total = 0;
        for (uint32_t i = 0; i < w.ntok; i++) total += strlen(w.tok[i]) + 1;
        uint8_t* raw = malloc(total + 1);
        uint8_t* cmp = malloc(usd_lz4_bound(total) + 1);
        if (!raw || !cmp) {
            free(raw);
            free(cmp);
            w.fail = true;
        } else {
            size_t p = 0;
            for (uint32_t i = 0; i < w.ntok; i++) {
                size_t n = strlen(w.tok[i]) + 1;
                memcpy(raw + p, w.tok[i], n);
                p += n;
            }
            size_t cn = usd_lz4_compress(raw, total, cmp);
            wb_u64(&w.out, w.ntok);
            wb_u64(&w.out, total);
            wb_u64(&w.out, cn);
            wb_put(&w.out, cmp, cn);
            free(raw);
            free(cmp);
        }
    }
    SEC_END();
    SEC_BEGIN("STRINGS");
    wb_u64(&w.out, w.nstr);
    wb_put(&w.out, w.str, sizeof(uint32_t) * w.nstr);
    SEC_END();
    SEC_BEGIN("FIELDS");
    wb_u64(&w.out, w.nfields);
    cw_section_ints(&w, w.ftok, w.nfields);
    {
        uint8_t* cmp = malloc(usd_lz4_bound((size_t)w.nfields * 8) + 1);
        if (!cmp) w.fail = true;
        else {
            size_t cn = usd_lz4_compress((const uint8_t*)w.frep, (size_t)w.nfields * 8, cmp);
            wb_u64(&w.out, cn);
            wb_put(&w.out, cmp, cn);
            free(cmp);
        }
    }
    SEC_END();
    SEC_BEGIN("FIELDSETS");
    wb_u64(&w.out, w.nfsets);
    cw_section_ints(&w, w.fsets, w.nfsets);
    SEC_END();
    SEC_BEGIN("PATHS");
    {
        uint32_t* pidx = malloc(sizeof(uint32_t) * (w.npaths + 1));
        int32_t* etok = malloc(sizeof(int32_t) * (w.npaths + 1));
        int32_t* jump = malloc(sizeof(int32_t) * (w.npaths + 1));
        uint32_t count = 0;
        if (!pidx || !etok || !jump) w.fail = true;
        else cw_emit_paths(&w, root, pidx, etok, jump, &count);
        wb_u64(&w.out, w.npaths);
        wb_u64(&w.out, count);
        if (!w.fail) {
            cw_section_ints(&w, pidx, count);
            cw_section_ints(&w, (const uint32_t*)etok, count);
            cw_section_ints(&w, (const uint32_t*)jump, count);
        }
        free(pidx);
        free(etok);
        free(jump);
    }
    SEC_END();
    SEC_BEGIN("SPECS");
    {
        uint32_t* a = malloc(sizeof(uint32_t) * (w.nspecs + 1));
        if (!a) w.fail = true;
        else {
            wb_u64(&w.out, w.nspecs);
            for (int k = 0; k < 3; k++) {
                for (uint32_t i = 0; i < w.nspecs; i++) a[i] = w.specs[i * 3 + (uint32_t)k];
                cw_section_ints(&w, a, w.nspecs);
            }
            free(a);
        }
    }
    SEC_END();
    uint64_t toc = w.out.n;
    wb_u64(&w.out, (uint64_t)nsec);
    for (int i = 0; i < nsec; i++) {
        char name[16] = { 0 };
        snprintf(name, sizeof name, "%s", sec[i].name);
        wb_put(&w.out, name, 16);
        wb_u64(&w.out, sec[i].start);
        wb_u64(&w.out, sec[i].size);
    }
    if (!w.out.fail && w.out.p) {
        memcpy(w.out.p, "PXR-USDC", 8);
        w.out.p[8] = 0;
        w.out.p[9] = 8;
        w.out.p[10] = 0;
        memcpy(w.out.p + 16, &toc, 8);
    }
    bool ok = !w.fail && !w.out.fail;
    free(w.tokmap.keys);
    free(w.tokmap.vals);
    free(w.strmap.keys);
    free(w.strmap.vals);
    for (uint32_t i = 0; i < w.npaths; i++) free(w.pathkeys[i]);
    free(w.pathkeys);
    free(w.pathmap.keys);
    free(w.pathmap.vals);
    free(w.tok);
    ua_free(&w.arena);
    free(w.str);
    free(w.ftok);
    free(w.frep);
    free(w.fsets);
    free(w.pparent);
    free(w.ptok);
    free(w.pfirst);
    free(w.plast);
    free(w.pnext);
    free(w.specs);
    if (!ok) {
        free(w.out.p);
        return false;
    }
    *out_data = w.out.p;
    *out_len = w.out.n;
    return true;
}

// --- usdz ----------------------------------------------------------------------------------------------------------

static uint32_t crc32_of(const uint8_t* d, size_t n) {
    static uint32_t table[256];
    static bool init;
    if (!init) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        init = true;
    }
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; i++) c = table[(c ^ d[i]) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

static void le16(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static void le32(uint8_t* p, uint32_t v) { le16(p, v), le16(p + 2, v >> 16); }

bool usd_zip_write(FILE* f, const UsdZipFile* files, int count) {
    uint32_t* offs = calloc((size_t)count + 1, sizeof(uint32_t));
    uint32_t* crcs = calloc((size_t)count + 1, sizeof(uint32_t));
    uint16_t* pads = calloc((size_t)count + 1, sizeof(uint16_t));
    if (!offs || !crcs || !pads) {
        free(offs);
        free(crcs);
        free(pads);
        return false;
    }
    uint64_t pos = 0;
    bool ok = true;
    for (int i = 0; i < count && ok; i++) {
        size_t nlen = strlen(files[i].name);
        // Data aligned to 64 bytes: padding in an extra field (id 0x1986, as USD's writer)
        uint64_t data_at = pos + 30 + nlen + 4;
        uint32_t pad = (uint32_t)((64 - data_at % 64) % 64);
        uint32_t elen = 4 + pad;
        offs[i] = (uint32_t)pos;
        crcs[i] = crc32_of(files[i].data, files[i].size);
        pads[i] = (uint16_t)elen;
        uint8_t h[30];
        le32(h, 0x04034b50);
        le16(h + 4, 20);
        le16(h + 6, 0);
        le16(h + 8, 0);
        le16(h + 10, 0);
        le16(h + 12, 0x21);
        le32(h + 14, crcs[i]);
        le32(h + 18, (uint32_t)files[i].size);
        le32(h + 22, (uint32_t)files[i].size);
        le16(h + 26, (uint32_t)nlen);
        le16(h + 28, elen);
        uint8_t ex[68] = { 0 };
        le16(ex, 0x1986);
        le16(ex + 2, pad);
        ok = fwrite(h, 1, 30, f) == 30 && fwrite(files[i].name, 1, nlen, f) == nlen && fwrite(ex, 1, elen, f) == elen &&
             fwrite(files[i].data, 1, files[i].size, f) == files[i].size;
        pos += 30 + nlen + elen + files[i].size;
        if (pos > 0xffffffffu) ok = false; // no zip64 here: packages stay under 4 GB
    }
    uint64_t cd = pos;
    for (int i = 0; i < count && ok; i++) {
        size_t nlen = strlen(files[i].name);
        uint8_t h[46];
        memset(h, 0, sizeof h);
        le32(h, 0x02014b50);
        le16(h + 4, 20);
        le16(h + 6, 20);
        le16(h + 12, 0);
        le16(h + 14, 0x21);
        le32(h + 16, crcs[i]);
        le32(h + 20, (uint32_t)files[i].size);
        le32(h + 24, (uint32_t)files[i].size);
        le16(h + 28, (uint32_t)nlen);
        le32(h + 42, offs[i]);
        ok = fwrite(h, 1, 46, f) == 46 && fwrite(files[i].name, 1, nlen, f) == nlen;
        pos += 46 + nlen;
    }
    uint8_t e[22];
    memset(e, 0, sizeof e);
    le32(e, 0x06054b50);
    le16(e + 8, (uint32_t)count);
    le16(e + 10, (uint32_t)count);
    le32(e + 12, (uint32_t)(pos - cd));
    le32(e + 16, (uint32_t)cd);
    if (ok) ok = fwrite(e, 1, 22, f) == 22;
    free(offs);
    free(crcs);
    free(pads);
    return ok;
}

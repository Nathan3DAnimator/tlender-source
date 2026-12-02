#include "asset_pack.h"

#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#include "i18n.h"
#include "io_fbx_internal.h" // fbx_inflate / fbx_deflate (zlib)
#include "platform.h"
#include "platform_files.h"
#include "zstd.h"

#define HEADER_AREA 4096u
#define SLOT_SIZE 128u
#define BLOCK_HEADER 40u
#define INDEX_DEFLATE_MAX (8u << 20)
static const uint32_t PACK_MAGIC = 0x4B504C54u;  // "TLPK"
static const uint32_t BLOCK_MAGIC = 0x314B4C42u; // "BLK1"
static const uint32_t INDEX_MAGIC = 0x31584449u; // "IDX1"

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

// ---------------------------------------------------------------------------
// Hashing
// ---------------------------------------------------------------------------

static inline uint64_t rotl64(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
static inline uint64_t rd64(const uint8_t* p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}
static inline uint64_t fmix64(uint64_t k) {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdull;
    k ^= k >> 33;
    k *= 0xc4ceb9fe1a85ec53ull;
    k ^= k >> 33;
    return k;
}

// MurmurHash3 x64-128's structure (two lanes mixed together), 16 bytes per step.
AssetHash asset_hash128(const void* data, size_t n, uint64_t seed) {
    const uint8_t* p = data;
    uint64_t h1 = seed ^ 0x9E3779B97F4A7C15ull, h2 = seed ^ 0xC2B2AE3D27D4EB4Full;
    const uint64_t c1 = 0x87c37b91114253d5ull, c2 = 0x4cf5ad432745937full;
    size_t blocks = n / 16;
    for (size_t i = 0; i < blocks; i++) {
        uint64_t k1 = rd64(p + i * 16), k2 = rd64(p + i * 16 + 8);
        k1 *= c1;
        k1 = rotl64(k1, 31);
        k1 *= c2;
        h1 ^= k1;
        h1 = rotl64(h1, 27);
        h1 += h2;
        h1 = h1 * 5 + 0x52dce729;
        k2 *= c2;
        k2 = rotl64(k2, 33);
        k2 *= c1;
        h2 ^= k2;
        h2 = rotl64(h2, 31);
        h2 += h1;
        h2 = h2 * 5 + 0x38495ab5;
    }
    uint8_t tail[16] = { 0 };
    memcpy(tail, p + blocks * 16, n & 15);
    uint64_t k1 = rd64(tail), k2 = rd64(tail + 8);
    k1 *= c1;
    k1 = rotl64(k1, 31);
    k1 *= c2;
    h1 ^= k1;
    k2 *= c2;
    k2 = rotl64(k2, 33);
    k2 *= c1;
    h2 ^= k2;
    h1 ^= (uint64_t)n;
    h2 ^= (uint64_t)n;
    h1 += h2;
    h2 += h1;
    h1 = fmix64(h1);
    h2 = fmix64(h2);
    h1 += h2;
    h2 += h1;
    AssetHash h = { h1, h2 };
    if (asset_hash_zero(h)) h.lo = 1; // zero means "no id"
    return h;
}

void asset_hash_hex(AssetHash h, char out[33]) {
    snprintf(out, 33, "%016llx%016llx", (unsigned long long)h.hi, (unsigned long long)h.lo);
}

bool asset_hash_from_hex(const char* s, AssetHash* out) {
    uint64_t v[2] = { 0, 0 };
    for (int i = 0; i < 32; i++) {
        char c = s[i];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return false;
        v[i < 16 ? 0 : 1] = v[i < 16 ? 0 : 1] << 4 | (uint64_t)d;
    }
    out->hi = v[0];
    out->lo = v[1];
    return true;
}

uint32_t asset_crc32(const void* data, size_t n) {
    static uint32_t table[256];
    static int ready;
    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = 1;
    }
    const uint8_t* p = data;
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// ---------------------------------------------------------------------------
// Growable arrays and the string arena
// ---------------------------------------------------------------------------

static bool grow(void** arr, uint32_t* cap, uint32_t need, size_t elem) {
    if (need <= *cap) return true;
    uint32_t c = *cap ? *cap : 16;
    while (c < need) c = c * 2;
    void* n = realloc(*arr, (size_t)c * elem);
    if (!n) return false;
    *arr = n;
    *cap = c;
    return true;
}
#define GROW(p, arr, count, cap, extra) grow((void**)&(p)->arr, &(p)->cap, (p)->count + (extra), sizeof *(p)->arr)

uint32_t asset_pack_intern(AssetPack* p, const char* s) {
    if (!s || !s[0]) return 0;
    uint32_t n = (uint32_t)strlen(s) + 1;
    if (!grow((void**)&p->str, &p->str_cap, p->str_len + n, 1)) return 0;
    uint32_t off = p->str_len;
    memcpy(p->str + off, s, n);
    p->str_len += n;
    return off;
}

static uint32_t intern_n(AssetPack* p, const char* s, size_t n) {
    if (!n) return 0;
    if (!grow((void**)&p->str, &p->str_cap, p->str_len + (uint32_t)n + 1, 1)) return 0;
    uint32_t off = p->str_len;
    memcpy(p->str + off, s, n);
    p->str[off + n] = '\0';
    p->str_len += (uint32_t)n + 1;
    return off;
}

// --- Hash tables ----------------------------------------------------------------------------------------------------

static bool id_table_rebuild(AssetPack* p, uint32_t want) {
    uint32_t cap = 64;
    while (cap < want * 2 + 16) cap *= 2;
    uint32_t* t = calloc(cap, sizeof *t);
    if (!t) return false;
    for (uint32_t i = 0; i < p->asset_count; i++) {
        uint32_t h = (uint32_t)(p->assets[i].id.lo ^ p->assets[i].id.hi) & (cap - 1);
        while (t[h]) h = (h + 1) & (cap - 1);
        t[h] = i + 1;
    }
    free(p->id_table);
    p->id_table = t;
    p->id_table_cap = cap;
    return true;
}

int asset_pack_find(const AssetPack* p, AssetHash id) {
    if (!p->id_table_cap) return -1;
    uint32_t m = p->id_table_cap - 1, h = (uint32_t)(id.lo ^ id.hi) & m;
    for (uint32_t k; (k = p->id_table[h]) != 0; h = (h + 1) & m)
        if (asset_hash_eq(p->assets[k - 1].id, id)) return (int)k - 1;
    return -1;
}

static bool hash_table_rebuild(AssetPack* p, uint32_t want) {
    uint32_t cap = 64;
    while (cap < want * 2 + 16) cap *= 2;
    uint32_t* t = calloc(cap, sizeof *t);
    if (!t) return false;
    for (uint32_t i = 0; i < p->block_count; i++) {
        uint32_t h = (uint32_t)p->blocks[i].hash.lo & (cap - 1);
        while (t[h]) h = (h + 1) & (cap - 1);
        t[h] = i + 1;
    }
    free(p->hash_table);
    p->hash_table = t;
    p->hash_table_cap = cap;
    return true;
}

static int block_find(const AssetPack* p, AssetHash hash, uint64_t raw) {
    if (!p->hash_table_cap) return -1;
    uint32_t m = p->hash_table_cap - 1, h = (uint32_t)hash.lo & m;
    for (uint32_t k; (k = p->hash_table[h]) != 0; h = (h + 1) & m) {
        const PackBlock* b = &p->blocks[k - 1];
        if (asset_hash_eq(b->hash, hash) && b->raw == raw) return (int)k - 1;
    }
    return -1;
}

static bool block_insert(AssetPack* p, const PackBlock* b) {
    if (!GROW(p, blocks, block_count, block_cap, 1)) return false;
    if ((p->block_count + 1) * 2 > p->hash_table_cap && !hash_table_rebuild(p, p->block_count + 1)) return false;
    p->blocks[p->block_count] = *b;
    uint32_t m = p->hash_table_cap - 1, h = (uint32_t)b->hash.lo & m;
    while (p->hash_table[h]) h = (h + 1) & m;
    p->hash_table[h] = ++p->block_count;
    return true;
}

// ---------------------------------------------------------------------------
// Storage: the file (mapped for reading) or the bytes of a memory pack
// ---------------------------------------------------------------------------

static void put32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }
static void put64(uint8_t* p, uint64_t v) { memcpy(p, &v, 8); }
static uint32_t get32(const uint8_t* p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}
static uint64_t get64(const uint8_t* p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}

static bool ensure_writer(AssetPack* p) {
    if (p->mem || p->wf) return true;
    if (!p->writable) return false;
    p->wf = tl_fopen_share(p->path, "r+b", true);
    return p->wf != NULL;
}

static bool store_write(AssetPack* p, uint64_t off, const void* data, size_t n) {
    if (!n) return true;
    if (!p->path[0]) { // memory
        if (off + n > p->mem_cap) {
            uint64_t c = p->mem_cap ? p->mem_cap : 1 << 16;
            while (c < off + n) c *= 2;
            uint8_t* m = realloc(p->mem, (size_t)c);
            if (!m) return false;
            memset(m + p->mem_cap, 0, (size_t)(c - p->mem_cap));
            p->mem = m;
            p->mem_cap = c;
        }
        memcpy(p->mem + off, data, n);
        if (off + n > p->mem_len) p->mem_len = off + n;
        return true;
    }
    if (!ensure_writer(p)) return false;
#ifdef _WIN32
    if (_fseeki64(p->wf, (long long)off, SEEK_SET) != 0) return false;
#else
    if (fseeko(p->wf, (off_t)off, SEEK_SET) != 0) return false;
#endif
    return fwrite(data, 1, n, p->wf) == n;
}

static bool store_read(AssetPack* p, uint64_t off, void* out, size_t n) {
    if (!n) return true;
    if (!p->path[0]) {
        if (off + n > p->mem_len) return false;
        memcpy(out, p->mem + off, n);
        return true;
    }
    if (p->map_data && off + n <= p->map_size) {
        memcpy(out, p->map_data + off, n);
        return true;
    }
    // Written after the view was made: through the writer (or a reader of our own)
    FILE* f = p->wf;
    bool own = false;
    if (f) fflush(f);
    else {
        f = tl_fopen(p->path, "rb");
        own = true;
    }
    if (!f) return false;
#ifdef _WIN32
    bool ok = _fseeki64(f, (long long)off, SEEK_SET) == 0 && fread(out, 1, n, f) == n;
#else
    bool ok = fseeko(f, (off_t)off, SEEK_SET) == 0 && fread(out, 1, n, f) == n;
#endif
    if (own) fclose(f);
    return ok;
}

static void remap(AssetPack* p) {
    tl_unmap_file(p->map);
    p->map = NULL;
    p->map_data = NULL;
    p->map_size = 0;
    if (p->path[0]) p->map = tl_map_file(p->path, &p->map_data, &p->map_size);
}

// ---------------------------------------------------------------------------
// Blocks
// ---------------------------------------------------------------------------

typedef struct Chunk {
    const uint8_t* src;
    size_t n;
    AssetHash hash;
    int existing;      // block index when deduplicated, else -1
    int dup_of;        // an earlier chunk of the same file with these bytes, -1
    uint8_t* packed;   // deflated (malloc'd), NULL = stored
    size_t packed_n;
    bool compress;
} Chunk;

static void chunk_hash_job(void* arg, int i) {
    Chunk* c = &((Chunk*)arg)[i];
    c->hash = asset_hash128(c->src, c->n, 0);
}

static void chunk_pack_job(void* arg, int i) {
    Chunk* c = &((Chunk*)arg)[i];
    if (c->existing >= 0 || c->dup_of >= 0 || !c->compress || c->n < 64) return;
    size_t out = 0;
    uint8_t* z = fbx_deflate(c->src, c->n, &out);
    if (z && out + c->n / 20 < c->n) {
        c->packed = z;
        c->packed_n = out;
    } else {
        free(z);
    }
}

// Writes one block at the end of the data. Returns its index, -1.
static int block_write(AssetPack* p, const uint8_t* raw, size_t n, AssetHash hash, const uint8_t* stored, size_t sn,
                       int codec) {
    uint8_t h[BLOCK_HEADER];
    put32(h, BLOCK_MAGIC);
    put32(h + 4, (uint32_t)codec);
    put64(h + 8, n);
    put64(h + 16, stored ? sn : n);
    put64(h + 24, hash.lo);
    put64(h + 32, hash.hi);
    uint64_t off = p->data_end;
    if (!store_write(p, off, h, BLOCK_HEADER) || !store_write(p, off + BLOCK_HEADER, stored ? stored : raw, stored ? sn : n))
        return -1;
    PackBlock b = { off, stored ? sn : n, n, hash, (uint8_t)codec, 0 };
    if (!block_insert(p, &b)) return -1;
    p->data_end = off + BLOCK_HEADER + b.stored;
    return (int)p->block_count - 1;
}

uint8_t* asset_pack_read_block(AssetPack* p, uint32_t index, size_t* n) {
    if (index >= p->block_count) return NULL;
    const PackBlock* b = &p->blocks[index];
    if (b->raw > ((uint64_t)1 << 34) || b->stored > ((uint64_t)1 << 34)) return NULL;
    uint8_t h[BLOCK_HEADER];
    if (!store_read(p, b->offset, h, BLOCK_HEADER) || get32(h) != BLOCK_MAGIC || get64(h + 8) != b->raw ||
        get64(h + 16) != b->stored)
        return NULL;
    uint8_t* out = malloc(b->raw ? (size_t)b->raw : 1);
    if (!out) return NULL;
    bool ok;
    if (b->codec == PACK_STORED) {
        ok = b->stored == b->raw && store_read(p, b->offset + BLOCK_HEADER, out, (size_t)b->raw);
    } else {
        uint8_t* s = malloc(b->stored ? (size_t)b->stored : 1);
        ok = s && store_read(p, b->offset + BLOCK_HEADER, s, (size_t)b->stored);
        if (ok && b->codec == PACK_DEFLATE) ok = fbx_inflate(s, (size_t)b->stored, out, (size_t)b->raw);
        else if (ok && b->codec == PACK_ZSTD) {
            size_t r = ZSTD_decompress(out, (size_t)b->raw, s, (size_t)b->stored);
            ok = !ZSTD_isError(r) && r == b->raw;
        } else ok = false;
        free(s);
    }
    if (ok && !asset_hash_eq(asset_hash128(out, (size_t)b->raw, 0), b->hash)) ok = false;
    if (!ok) {
        free(out);
        return NULL;
    }
    if (n) *n = (size_t)b->raw;
    return out;
}

bool asset_pack_verify(AssetPack* p, uint32_t* bad) {
    for (uint32_t i = 0; i < p->block_count; i++) {
        if (!p->blocks[i].refs) continue;
        size_t n;
        uint8_t* d = asset_pack_read_block(p, i, &n);
        if (!d) {
            if (bad) *bad = i;
            return false;
        }
        free(d);
    }
    return true;
}

// ---------------------------------------------------------------------------
// Assets
// ---------------------------------------------------------------------------

int asset_pack_add_asset(AssetPack* p, AssetHash id, const char* type, const char* name) {
    if (asset_hash_zero(id)) return -1;
    int old = asset_pack_find(p, id);
    if (old >= 0 && !p->assets[old].deleted) return -1;
    if (old >= 0) { // a deleted asset with the id: the old record gives up its id
        p->assets[old].id.lo = ~p->assets[old].id.lo;
        p->assets[old].id.hi ^= 0x5bd1e995ull;
        if (!id_table_rebuild(p, p->asset_count + 1)) return -1;
    }
    if (!GROW(p, assets, asset_count, asset_cap, 1)) return -1;
    if ((p->asset_count + 1) * 2 > p->id_table_cap && !id_table_rebuild(p, p->asset_count + 1)) return -1;
    PackAsset* a = &p->assets[p->asset_count];
    memset(a, 0, sizeof *a);
    a->id = id;
    a->type = asset_pack_intern(p, type);
    a->name = asset_pack_intern(p, name);
    a->created = a->modified = tl_unix_time();
    a->thumb = -1;
    uint32_t m = p->id_table_cap - 1, h = (uint32_t)(id.lo ^ id.hi) & m;
    while (p->id_table[h]) h = (h + 1) & m;
    p->id_table[h] = ++p->asset_count;
    p->dirty = true;
    return (int)p->asset_count - 1;
}

void asset_pack_set_str(AssetPack* p, int asset, uint32_t* field, const char* s) {
    if (asset < 0 || (uint32_t)asset >= p->asset_count) return;
    if (!strcmp(pack_str(p, *field), s ? s : "")) return;
    *field = asset_pack_intern(p, s);
    p->assets[asset].modified = tl_unix_time();
    p->dirty = true;
}

// Moves an asset's sub-list to the end of its array so it can grow (the old entries become garbage).
static bool relocate_files(AssetPack* p, PackAsset* a, uint32_t extra) {
    if (a->file_first + a->file_count == p->file_count) return GROW(p, files, file_count, file_cap, extra);
    if (!GROW(p, files, file_count, file_cap, a->file_count + extra)) return false;
    memmove(p->files + p->file_count, p->files + a->file_first, sizeof *p->files * a->file_count);
    a->file_first = p->file_count;
    p->file_count += a->file_count;
    return true;
}

bool asset_pack_add_file(AssetPack* p, int asset, const char* name, const void* data, size_t n, bool compress) {
    if (asset < 0 || (uint32_t)asset >= p->asset_count || (!p->writable && p->path[0])) return false;
    if (!relocate_files(p, &p->assets[asset], 1)) return false;
    uint32_t count = (uint32_t)((n + ASSET_PACK_CHUNK - 1) / ASSET_PACK_CHUNK);
    Chunk* ch = calloc(count ? count : 1, sizeof *ch);
    if (!ch || !GROW(p, chunks, chunk_count, chunk_cap, count)) {
        free(ch);
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        ch[i].src = (const uint8_t*)data + (size_t)i * ASSET_PACK_CHUNK;
        ch[i].n = i + 1 < count ? ASSET_PACK_CHUNK : n - (size_t)i * ASSET_PACK_CHUNK;
        ch[i].compress = compress;
    }
    if (count > 1) tl_parallel_for((int)count, chunk_hash_job, ch);
    else if (count) chunk_hash_job(ch, 0);
    for (uint32_t i = 0; i < count; i++) {
        ch[i].existing = block_find(p, ch[i].hash, ch[i].n);
        ch[i].dup_of = -1;
        for (uint32_t k = 0; k < i && ch[i].existing < 0 && ch[i].dup_of < 0; k++) // the same chunk twice in this file
            if (ch[k].existing < 0 && ch[k].dup_of < 0 && asset_hash_eq(ch[k].hash, ch[i].hash) && ch[k].n == ch[i].n)
                ch[i].dup_of = (int)k;
        if (ch[i].dup_of >= 0) ch[i].compress = false;
    }
    // Compress the new ones in parallel
    if (count > 1) tl_parallel_for((int)count, chunk_pack_job, ch);
    else if (count) chunk_pack_job(ch, 0);
    bool ok = true;
    uint32_t first = p->chunk_count;
    for (uint32_t i = 0; i < count && ok; i++) {
        int b = ch[i].existing;
        if (ch[i].dup_of >= 0) b = (int)p->chunks[first + (uint32_t)ch[i].dup_of]; // an earlier chunk of this file
        else if (b < 0)
            b = block_write(p, ch[i].src, ch[i].n, ch[i].hash, ch[i].packed, ch[i].packed_n,
                            ch[i].packed ? PACK_DEFLATE : PACK_STORED);
        if (b < 0) {
            ok = false;
            break;
        }
        p->blocks[b].refs++;
        p->chunks[p->chunk_count++] = (uint32_t)b;
    }
    // The file's hash: of its chunk hashes (the same bytes give the same file hash)
    AssetHash fh = { 0, 0 };
    if (ok) {
        AssetHash* hs = malloc(sizeof *hs * (count ? count : 1));
        if (hs) {
            for (uint32_t i = 0; i < count; i++) hs[i] = ch[i].hash;
            fh = asset_hash128(hs, sizeof *hs * count, n);
            free(hs);
        } else ok = false;
    }
    for (uint32_t i = 0; i < count; i++) free(ch[i].packed);
    free(ch);
    if (!ok) return false;
    PackAsset* a = &p->assets[asset];
    PackFile* f = &p->files[a->file_first + a->file_count];
    f->name = asset_pack_intern(p, name);
    f->size = n;
    f->chunk_first = first;
    f->chunk_count = count;
    f->hash = fh;
    if (p->file_count < a->file_first + a->file_count + 1) p->file_count = a->file_first + a->file_count + 1;
    a->file_count++;
    a->size += n;
    a->modified = tl_unix_time();
    p->dirty = true;
    return true;
}

int asset_pack_file_find(const AssetPack* p, int asset, const char* name) {
    if (asset < 0 || (uint32_t)asset >= p->asset_count) return -1;
    const PackAsset* a = &p->assets[asset];
    for (uint32_t i = 0; i < a->file_count; i++)
        if (!strcmp(pack_str(p, p->files[a->file_first + i].name), name)) return (int)i;
    return -1;
}

uint8_t* asset_pack_read_file(AssetPack* p, int asset, uint32_t file, size_t* n) {
    if (asset < 0 || (uint32_t)asset >= p->asset_count || file >= p->assets[asset].file_count) return NULL;
    const PackFile* f = &p->files[p->assets[asset].file_first + file];
    if (f->size > ((uint64_t)1 << 36)) return NULL;
    uint8_t* out = malloc(f->size ? (size_t)f->size : 1);
    if (!out) return NULL;
    uint64_t at = 0;
    for (uint32_t c = 0; c < f->chunk_count; c++) {
        size_t bn = 0;
        uint8_t* b = asset_pack_read_block(p, p->chunks[f->chunk_first + c], &bn);
        if (!b || at + bn > f->size) {
            free(b);
            free(out);
            return NULL;
        }
        memcpy(out + at, b, bn);
        at += bn;
        free(b);
    }
    if (at != f->size) {
        free(out);
        return NULL;
    }
    if (n) *n = (size_t)f->size;
    return out;
}

bool asset_pack_set_meta(AssetPack* p, int asset, const char* key, const char* value) {
    if (asset < 0 || (uint32_t)asset >= p->asset_count) return false;
    PackAsset* a = &p->assets[asset];
    for (uint32_t i = 0; i < a->meta_count; i++)
        if (!strcmp(pack_str(p, p->metas[a->meta_first + i].key), key)) {
            if (strcmp(pack_str(p, p->metas[a->meta_first + i].value), value ? value : "")) {
                p->metas[a->meta_first + i].value = asset_pack_intern(p, value);
                p->dirty = true;
            }
            return true;
        }
    if (a->meta_first + a->meta_count != p->meta_count) { // move the list to the end
        if (!GROW(p, metas, meta_count, meta_cap, a->meta_count + 1)) return false;
        memmove(p->metas + p->meta_count, p->metas + a->meta_first, sizeof *p->metas * a->meta_count);
        a->meta_first = p->meta_count;
        p->meta_count += a->meta_count;
    } else if (!GROW(p, metas, meta_count, meta_cap, 1)) return false;
    p->metas[p->meta_count].key = asset_pack_intern(p, key);
    p->metas[p->meta_count].value = asset_pack_intern(p, value);
    p->meta_count++;
    a->meta_count++;
    p->dirty = true;
    return true;
}

const char* asset_pack_meta(const AssetPack* p, int asset, const char* key) {
    if (asset < 0 || (uint32_t)asset >= p->asset_count) return NULL;
    const PackAsset* a = &p->assets[asset];
    for (uint32_t i = 0; i < a->meta_count; i++)
        if (!strcmp(pack_str(p, p->metas[a->meta_first + i].key), key)) return pack_str(p, p->metas[a->meta_first + i].value);
    return NULL;
}

bool asset_pack_set_deps(AssetPack* p, int asset, const AssetHash* deps, int n) {
    if (asset < 0 || (uint32_t)asset >= p->asset_count || n < 0) return false;
    if (!GROW(p, deps, dep_count, dep_cap, (uint32_t)n)) return false;
    PackAsset* a = &p->assets[asset];
    memcpy(p->deps + p->dep_count, deps, sizeof *deps * (size_t)n);
    a->dep_first = p->dep_count;
    a->dep_count = (uint32_t)n;
    p->dep_count += (uint32_t)n;
    p->dirty = true;
    return true;
}

bool asset_pack_set_thumb(AssetPack* p, int asset, const void* png, size_t n) {
    if (asset < 0 || (uint32_t)asset >= p->asset_count) return false;
    PackAsset* a = &p->assets[asset];
    int b = -1;
    if (png && n) {
        AssetHash h = asset_hash128(png, n, 0);
        b = block_find(p, h, n);
        if (b < 0) b = block_write(p, png, n, h, NULL, 0, PACK_STORED); // PNG is compressed already
        if (b < 0) return false;
        p->blocks[b].refs++;
    }
    if (a->thumb >= 0 && (uint32_t)a->thumb < p->block_count && p->blocks[a->thumb].refs) p->blocks[a->thumb].refs--;
    a->thumb = b;
    p->dirty = true;
    return true;
}

void asset_pack_delete(AssetPack* p, int asset) {
    if (asset < 0 || (uint32_t)asset >= p->asset_count || p->assets[asset].deleted) return;
    PackAsset* a = &p->assets[asset];
    for (uint32_t i = 0; i < a->file_count; i++) {
        const PackFile* f = &p->files[a->file_first + i];
        for (uint32_t c = 0; c < f->chunk_count; c++) {
            PackBlock* b = &p->blocks[p->chunks[f->chunk_first + c]];
            if (b->refs) b->refs--;
        }
    }
    if (a->thumb >= 0 && p->blocks[a->thumb].refs) p->blocks[a->thumb].refs--;
    a->deleted = true;
    p->dirty = true;
}

bool asset_pack_change_id(AssetPack* p, int asset, AssetHash id) {
    if (asset < 0 || (uint32_t)asset >= p->asset_count || asset_hash_zero(id)) return false;
    int other = asset_pack_find(p, id);
    if (other == asset) return true;
    if (other >= 0 && !p->assets[other].deleted) return false;
    if (other >= 0) {
        p->assets[other].id.lo = ~p->assets[other].id.lo;
        p->assets[other].id.hi ^= 0x5bd1e995ull;
    }
    p->assets[asset].id = id;
    p->dirty = true;
    return id_table_rebuild(p, p->asset_count);
}

static int copy_block(AssetPack* p, AssetPack* src, uint32_t sb) {
    const PackBlock* b = &src->blocks[sb];
    int k = block_find(p, b->hash, b->raw);
    if (k >= 0) return k;
    if (b->stored > ((uint64_t)1 << 34)) return -1;
    uint8_t* s = malloc(b->stored ? (size_t)b->stored : 1);
    if (!s || !store_read(src, b->offset + BLOCK_HEADER, s, (size_t)b->stored)) {
        free(s);
        return -1;
    }
    // The stored bytes as they are (no recompression); a raw block passes the raw pointer
    k = b->codec == PACK_STORED ? block_write(p, s, (size_t)b->raw, b->hash, NULL, 0, PACK_STORED)
                                : block_write(p, NULL, (size_t)b->raw, b->hash, s, (size_t)b->stored, b->codec);
    free(s);
    return k;
}

int asset_pack_copy_asset(AssetPack* p, const AssetPack* csrc, int asset) {
    AssetPack* src = (AssetPack*)csrc; // reading may open the file
    if (asset < 0 || (uint32_t)asset >= src->asset_count) return -1;
    const PackAsset* sa = &src->assets[asset];
    int d = asset_pack_find(p, sa->id);
    if (d >= 0 && !p->assets[d].deleted) return -1;
    if (d >= 0) { // a deleted asset with the id comes back: the old record gives up its id
        p->assets[d].id.lo = ~p->assets[d].id.lo;
        p->assets[d].id.hi ^= 0x5bd1e995ull;
        if (!id_table_rebuild(p, p->asset_count)) return -1;
    }
    d = asset_pack_add_asset(p, sa->id, pack_str(src, sa->type), pack_str(src, sa->name));
    if (d < 0) return -1;
    PackAsset* a = &p->assets[d];
    a->catalog = asset_pack_intern(p, pack_str(src, sa->catalog));
    a->tags = asset_pack_intern(p, pack_str(src, sa->tags));
    a->author = asset_pack_intern(p, pack_str(src, sa->author));
    a->description = asset_pack_intern(p, pack_str(src, sa->description));
    a->source = asset_pack_intern(p, pack_str(src, sa->source));
    a->created = sa->created;
    a->modified = sa->modified;
    a->flags = sa->flags;
    for (uint32_t i = 0; i < sa->meta_count; i++)
        asset_pack_set_meta(p, d, pack_str(src, src->metas[sa->meta_first + i].key),
                            pack_str(src, src->metas[sa->meta_first + i].value));
    asset_pack_set_deps(p, d, src->deps + sa->dep_first, (int)sa->dep_count);
    a = &p->assets[d];
    if (!relocate_files(p, a, sa->file_count)) return -1;
    for (uint32_t i = 0; i < sa->file_count; i++) {
        const PackFile* sf = &src->files[sa->file_first + i];
        if (!GROW(p, chunks, chunk_count, chunk_cap, sf->chunk_count)) return -1;
        uint32_t first = p->chunk_count;
        for (uint32_t c = 0; c < sf->chunk_count; c++) {
            int b = copy_block(p, src, src->chunks[sf->chunk_first + c]);
            if (b < 0) return -1;
            p->blocks[b].refs++;
            p->chunks[p->chunk_count++] = (uint32_t)b;
        }
        a = &p->assets[d];
        PackFile* f = &p->files[a->file_first + a->file_count];
        f->name = asset_pack_intern(p, pack_str(src, sf->name));
        f->size = sf->size;
        f->chunk_first = first;
        f->chunk_count = sf->chunk_count;
        f->hash = sf->hash;
        if (p->file_count < a->file_first + a->file_count + 1) p->file_count = a->file_first + a->file_count + 1;
        a->file_count++;
        a->size += sf->size;
    }
    if (sa->thumb >= 0) {
        int b = copy_block(p, src, (uint32_t)sa->thumb);
        if (b >= 0) {
            p->blocks[b].refs++;
            p->assets[d].thumb = b;
        }
    }
    p->dirty = true;
    return d;
}

bool asset_pack_add_folder(AssetPack* p, const char* path) {
    if (!path || !path[0]) return false;
    for (uint32_t i = 0; i < p->folder_count; i++)
        if (!strcmp(pack_str(p, p->folders[i]), path)) return true;
    if (!GROW(p, folders, folder_count, folder_cap, 1)) return false;
    p->folders[p->folder_count++] = asset_pack_intern(p, path);
    p->dirty = true;
    return true;
}

bool asset_pack_remove_folder(AssetPack* p, const char* path) {
    for (uint32_t i = 0; i < p->folder_count; i++)
        if (!strcmp(pack_str(p, p->folders[i]), path)) {
            p->folders[i] = p->folders[--p->folder_count];
            p->dirty = true;
            return true;
        }
    return false;
}

AssetHash asset_pack_resolve(const AssetPack* p, AssetHash id) {
    for (int hop = 0; hop < 16; hop++) {
        bool moved = false;
        for (uint32_t i = 0; i + 1 < p->redirect_count; i += 2)
            if (asset_hash_eq(p->redirects[i], id)) {
                id = p->redirects[i + 1];
                moved = true;
                break;
            }
        if (!moved) break;
    }
    return id;
}

bool asset_pack_add_redirect(AssetPack* p, AssetHash from, AssetHash to) {
    if (asset_hash_eq(from, to)) return true;
    for (uint32_t i = 0; i + 1 < p->redirect_count; i += 2)
        if (asset_hash_eq(p->redirects[i], from)) {
            p->redirects[i + 1] = to;
            p->dirty = true;
            return true;
        }
    if (!GROW(p, redirects, redirect_count, redirect_cap, 2)) return false;
    p->redirects[p->redirect_count++] = from;
    p->redirects[p->redirect_count++] = to;
    p->dirty = true;
    return true;
}

// ---------------------------------------------------------------------------
// Index (de)serialization
// ---------------------------------------------------------------------------

typedef struct Buf {
    uint8_t* d;
    size_t n, cap;
    bool fail;
} Buf;

static void buf_put(Buf* b, const void* p, size_t n) {
    if (b->fail) return;
    if (b->n + n > b->cap) {
        size_t c = b->cap ? b->cap : 4096;
        while (c < b->n + n) c *= 2;
        uint8_t* d = realloc(b->d, c);
        if (!d) {
            b->fail = true;
            return;
        }
        b->d = d;
        b->cap = c;
    }
    memcpy(b->d + b->n, p, n);
    b->n += n;
}
static void buf_var(Buf* b, uint64_t v) {
    uint8_t t[10];
    int n = 0;
    do {
        t[n++] = (uint8_t)((v & 0x7F) | (v > 0x7F ? 0x80 : 0));
        v >>= 7;
    } while (v);
    buf_put(b, t, (size_t)n);
}
static void buf_svar(Buf* b, int64_t v) { buf_var(b, ((uint64_t)v << 1) ^ (uint64_t)(v >> 63)); }
static void buf_hash(Buf* b, AssetHash h) {
    buf_put(b, &h.lo, 8);
    buf_put(b, &h.hi, 8);
}
static void buf_str(Buf* b, const char* s) {
    size_t n = strlen(s);
    buf_var(b, n);
    buf_put(b, s, n);
}

typedef struct Rd {
    const uint8_t* p;
    size_t n, at;
    bool fail;
} Rd;
static uint64_t rd_var(Rd* r) {
    uint64_t v = 0;
    for (int s = 0; s < 64; s += 7) {
        if (r->at >= r->n) {
            r->fail = true;
            return 0;
        }
        uint8_t c = r->p[r->at++];
        v |= (uint64_t)(c & 0x7F) << s;
        if (!(c & 0x80)) return v;
    }
    r->fail = true;
    return 0;
}
static int64_t rd_svar(Rd* r) {
    uint64_t v = rd_var(r);
    return (int64_t)(v >> 1) ^ -(int64_t)(v & 1);
}
static AssetHash rd_hash(Rd* r) {
    AssetHash h = { 0, 0 };
    if (r->at + 16 > r->n) {
        r->fail = true;
        return h;
    }
    memcpy(&h.lo, r->p + r->at, 8);
    memcpy(&h.hi, r->p + r->at + 8, 8);
    r->at += 16;
    return h;
}
static uint32_t rd_str(Rd* r, AssetPack* p) {
    uint64_t n = rd_var(r);
    if (r->fail || n > r->n - r->at) {
        r->fail = true;
        return 0;
    }
    uint32_t off = intern_n(p, (const char*)r->p + r->at, (size_t)n);
    r->at += (size_t)n;
    return off;
}
// A count that can't be more than the bytes left (every item takes at least one byte)
static uint32_t rd_count(Rd* r) {
    uint64_t n = rd_var(r);
    if (n > r->n - r->at || n > 0x7FFFFFFF) {
        r->fail = true;
        return 0;
    }
    return (uint32_t)n;
}

static bool index_write(const AssetPack* p, Buf* b) {
    // Live blocks only, renumbered
    uint32_t* remap_b = malloc(sizeof *remap_b * (p->block_count ? p->block_count : 1));
    if (!remap_b) return false;
    uint32_t live = 0;
    for (uint32_t i = 0; i < p->block_count; i++) remap_b[i] = p->blocks[i].refs ? live++ : UINT32_MAX;
    uint32_t v = INDEX_MAGIC;
    buf_put(b, &v, 4);
    buf_var(b, live);
    for (uint32_t i = 0; i < p->block_count; i++) {
        const PackBlock* k = &p->blocks[i];
        if (!k->refs) continue;
        buf_var(b, k->offset);
        buf_var(b, k->stored);
        buf_var(b, k->raw);
        buf_put(b, &k->codec, 1);
        buf_hash(b, k->hash);
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < p->asset_count; i++) n += !p->assets[i].deleted;
    buf_var(b, n);
    for (uint32_t i = 0; i < p->asset_count; i++) {
        const PackAsset* a = &p->assets[i];
        if (a->deleted) continue;
        buf_hash(b, a->id);
        buf_str(b, pack_str(p, a->type));
        buf_str(b, pack_str(p, a->name));
        buf_str(b, pack_str(p, a->catalog));
        buf_str(b, pack_str(p, a->tags));
        buf_str(b, pack_str(p, a->author));
        buf_str(b, pack_str(p, a->description));
        buf_str(b, pack_str(p, a->source));
        buf_svar(b, a->created);
        buf_svar(b, a->modified);
        buf_var(b, a->flags);
        buf_var(b, a->thumb >= 0 && remap_b[a->thumb] != UINT32_MAX ? (uint64_t)remap_b[a->thumb] + 1 : 0);
        buf_var(b, a->file_count);
        for (uint32_t f = 0; f < a->file_count; f++) {
            const PackFile* pf = &p->files[a->file_first + f];
            buf_str(b, pack_str(p, pf->name));
            buf_var(b, pf->size);
            buf_hash(b, pf->hash);
            buf_var(b, pf->chunk_count);
            for (uint32_t c = 0; c < pf->chunk_count; c++) buf_var(b, remap_b[p->chunks[pf->chunk_first + c]]);
        }
        buf_var(b, a->meta_count);
        for (uint32_t m = 0; m < a->meta_count; m++) {
            buf_str(b, pack_str(p, p->metas[a->meta_first + m].key));
            buf_str(b, pack_str(p, p->metas[a->meta_first + m].value));
        }
        buf_var(b, a->dep_count);
        for (uint32_t d = 0; d < a->dep_count; d++) buf_hash(b, p->deps[a->dep_first + d]);
    }
    buf_var(b, p->folder_count);
    for (uint32_t i = 0; i < p->folder_count; i++) buf_str(b, pack_str(p, p->folders[i]));
    buf_var(b, p->redirect_count / 2);
    for (uint32_t i = 0; i < p->redirect_count; i++) buf_hash(b, p->redirects[i]);
    free(remap_b);
    return !b->fail;
}

static void pack_clear_index(AssetPack* p) {
    p->str_len = 1; // "" at 0
    p->block_count = p->chunk_count = p->file_count = p->meta_count = p->dep_count = 0;
    p->asset_count = p->folder_count = p->redirect_count = 0;
}

static bool index_read(AssetPack* p, const uint8_t* d, size_t n, uint64_t file_end) {
    Rd r = { d, n, 0, false };
    if (n < 4 || get32(d) != INDEX_MAGIC) return false;
    r.at = 4;
    pack_clear_index(p);
    uint32_t nb = rd_count(&r);
    if (r.fail || !grow((void**)&p->blocks, &p->block_cap, nb, sizeof *p->blocks)) return false;
    for (uint32_t i = 0; i < nb && !r.fail; i++) {
        PackBlock* k = &p->blocks[i];
        k->offset = rd_var(&r);
        k->stored = rd_var(&r);
        k->raw = rd_var(&r);
        k->codec = r.at < r.n ? r.p[r.at++] : (r.fail = true, 0);
        k->hash = rd_hash(&r);
        k->refs = 0;
        if (k->offset < HEADER_AREA || k->offset + BLOCK_HEADER + k->stored > file_end || k->codec > PACK_ZSTD) r.fail = true;
    }
    p->block_count = r.fail ? 0 : nb;
    uint32_t na = rd_count(&r);
    if (r.fail || !grow((void**)&p->assets, &p->asset_cap, na, sizeof *p->assets)) return false;
    for (uint32_t i = 0; i < na && !r.fail; i++) {
        PackAsset* a = &p->assets[i];
        memset(a, 0, sizeof *a);
        a->id = rd_hash(&r);
        a->type = rd_str(&r, p);
        a->name = rd_str(&r, p);
        a->catalog = rd_str(&r, p);
        a->tags = rd_str(&r, p);
        a->author = rd_str(&r, p);
        a->description = rd_str(&r, p);
        a->source = rd_str(&r, p);
        a->created = rd_svar(&r);
        a->modified = rd_svar(&r);
        a->flags = (uint32_t)rd_var(&r);
        uint64_t th = rd_var(&r);
        a->thumb = th && th <= p->block_count ? (int32_t)(th - 1) : -1;
        if (a->thumb >= 0) p->blocks[a->thumb].refs++;
        uint32_t nf = rd_count(&r);
        if (r.fail || !GROW(p, files, file_count, file_cap, nf)) return false;
        a->file_first = p->file_count;
        for (uint32_t f = 0; f < nf && !r.fail; f++) {
            PackFile* pf = &p->files[p->file_count];
            pf->name = rd_str(&r, p);
            pf->size = rd_var(&r);
            pf->hash = rd_hash(&r);
            uint32_t nc = rd_count(&r);
            if (r.fail || !GROW(p, chunks, chunk_count, chunk_cap, nc)) return false;
            pf->chunk_first = p->chunk_count;
            pf->chunk_count = nc;
            uint64_t total = 0;
            for (uint32_t c = 0; c < nc && !r.fail; c++) {
                uint64_t bi = rd_var(&r);
                if (bi >= p->block_count) {
                    r.fail = true;
                    break;
                }
                p->blocks[bi].refs++;
                total += p->blocks[bi].raw;
                p->chunks[p->chunk_count++] = (uint32_t)bi;
            }
            if (total != pf->size) r.fail = true;
            p->file_count++;
            a->size += pf->size;
        }
        a->file_count = nf;
        uint32_t nm = rd_count(&r);
        if (r.fail || !GROW(p, metas, meta_count, meta_cap, nm)) return false;
        a->meta_first = p->meta_count;
        for (uint32_t m = 0; m < nm && !r.fail; m++) {
            p->metas[p->meta_count].key = rd_str(&r, p);
            p->metas[p->meta_count].value = rd_str(&r, p);
            p->meta_count++;
        }
        a->meta_count = nm;
        uint32_t nd = rd_count(&r);
        if (r.fail || !GROW(p, deps, dep_count, dep_cap, nd)) return false;
        a->dep_first = p->dep_count;
        for (uint32_t k = 0; k < nd && !r.fail; k++) p->deps[p->dep_count++] = rd_hash(&r);
        a->dep_count = nd;
        p->asset_count = i + 1;
    }
    uint32_t nfo = rd_count(&r);
    if (r.fail || !GROW(p, folders, folder_count, folder_cap, nfo)) return false;
    for (uint32_t i = 0; i < nfo && !r.fail; i++) p->folders[p->folder_count++] = rd_str(&r, p);
    uint32_t nr = rd_count(&r);
    if (r.fail || !GROW(p, redirects, redirect_count, redirect_cap, nr * 2)) return false;
    for (uint32_t i = 0; i < nr * 2 && !r.fail; i++) p->redirects[p->redirect_count++] = rd_hash(&r);
    if (r.fail) return false;
    return id_table_rebuild(p, p->asset_count) && hash_table_rebuild(p, p->block_count);
}

// ---------------------------------------------------------------------------
// Headers, open, commit
// ---------------------------------------------------------------------------

typedef struct Slot {
    uint64_t generation, index_offset, index_stored, index_raw, data_end;
    uint32_t index_codec;
    AssetHash index_hash;
} Slot;

static void slot_write(uint8_t* s, const Slot* h) {
    memset(s, 0, SLOT_SIZE);
    put32(s, PACK_MAGIC);
    put32(s + 4, ASSET_PACK_VERSION);
    put64(s + 8, h->generation);
    put64(s + 16, h->index_offset);
    put64(s + 24, h->index_stored);
    put64(s + 32, h->index_raw);
    put32(s + 40, h->index_codec);
    put64(s + 48, h->index_hash.lo);
    put64(s + 56, h->index_hash.hi);
    put64(s + 64, h->data_end);
    put32(s + SLOT_SIZE - 4, asset_crc32(s, SLOT_SIZE - 4));
}

static bool slot_read(const uint8_t* s, Slot* h) {
    if (get32(s) != PACK_MAGIC || get32(s + 4) != ASSET_PACK_VERSION) return false;
    if (get32(s + SLOT_SIZE - 4) != asset_crc32(s, SLOT_SIZE - 4)) return false;
    h->generation = get64(s + 8);
    h->index_offset = get64(s + 16);
    h->index_stored = get64(s + 24);
    h->index_raw = get64(s + 32);
    h->index_codec = get32(s + 40);
    h->index_hash.lo = get64(s + 48);
    h->index_hash.hi = get64(s + 56);
    h->data_end = get64(s + 64);
    return true;
}

static AssetPack* pack_alloc(void) {
    AssetPack* p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->str = calloc(1, 64);
    if (!p->str) {
        free(p);
        return NULL;
    }
    p->str_cap = 64;
    p->str_len = 1;
    p->data_end = HEADER_AREA;
    p->index_end = HEADER_AREA;
    return p;
}

// Reads the newest valid generation from the bytes source (the map or memory). False when none is valid.
static bool load_from(AssetPack* p, uint64_t total) {
    uint8_t head[2 * SLOT_SIZE];
    if (total < HEADER_AREA || !store_read(p, 0, head, sizeof head)) return false;
    Slot s[2];
    bool ok[2] = { slot_read(head, &s[0]), slot_read(head + SLOT_SIZE, &s[1]) };
    int order[2] = { 0, 1 };
    if (ok[0] && ok[1] && s[1].generation > s[0].generation) {
        order[0] = 1;
        order[1] = 0;
    }
    for (int k = 0; k < 2; k++) {
        int i = order[k];
        if (!ok[i]) continue;
        const Slot* h = &s[i];
        if (h->index_offset < HEADER_AREA || h->index_offset + h->index_stored > total || h->index_raw > (1ull << 32) ||
            h->index_stored > (1ull << 32) || h->data_end > h->index_offset)
            continue;
        uint8_t* st = malloc(h->index_stored ? (size_t)h->index_stored : 1);
        uint8_t* raw = NULL;
        bool good = st && store_read(p, h->index_offset, st, (size_t)h->index_stored);
        if (good && h->index_codec == PACK_DEFLATE) {
            raw = malloc(h->index_raw ? (size_t)h->index_raw : 1);
            good = raw && fbx_inflate(st, (size_t)h->index_stored, raw, (size_t)h->index_raw);
        } else if (good && h->index_codec == PACK_STORED && h->index_stored == h->index_raw) {
            raw = st;
            st = NULL;
        } else good = false;
        if (good) good = asset_hash_eq(asset_hash128(raw, (size_t)h->index_raw, 0), h->index_hash);
        if (good) good = index_read(p, raw, (size_t)h->index_raw, h->index_offset);
        free(st);
        free(raw);
        if (!good) continue;
        p->generation = h->generation;
        p->index_end = h->index_offset + h->index_stored;
        p->data_end = p->index_end; // new blocks never overwrite a committed index
        p->dirty = false;
        return true;
    }
    pack_clear_index(p);
    return false;
}

AssetPack* asset_pack_open(const char* path, bool writable, char* err, size_t err_cap) {
    AssetPack* p = pack_alloc();
    if (!p) {
        set_err(err, err_cap, TR("Memória insuficiente."));
        return NULL;
    }
    snprintf(p->path, sizeof p->path, "%s", path);
    p->writable = writable;
    uint64_t size = 0;
    bool exists = tl_file_stat(path, &size, NULL, NULL);
    if (!exists || size == 0) {
        if (!writable) {
            set_err(err, err_cap, TR("Pacote de assets não encontrado"));
            asset_pack_close(p);
            return NULL;
        }
        FILE* f = tl_fopen(path, "wb"); // a new pack: an empty committed index
        if (!f) {
            set_err(err, err_cap, TR("Não foi possível criar o pacote de assets"));
            asset_pack_close(p);
            return NULL;
        }
        fclose(f);
        p->dirty = true;
        if (!asset_pack_commit(p, err, err_cap)) {
            asset_pack_close(p);
            return NULL;
        }
        return p;
    }
    if (writable) {
        p->wf = tl_fopen_share(path, "r+b", true);
        if (!p->wf) {
            set_err(err, err_cap, TR("O pacote de assets está em uso por outro programa"));
            asset_pack_close(p);
            return NULL;
        }
    }
    remap(p);
    if (!p->map || !load_from(p, p->map_size)) {
        set_err(err, err_cap, TR("Pacote de assets danificado"));
        asset_pack_close(p);
        return NULL;
    }
    return p;
}

AssetPack* asset_pack_new_memory(void) {
    AssetPack* p = pack_alloc();
    if (!p) return NULL;
    p->writable = true;
    uint8_t zero[HEADER_AREA] = { 0 };
    if (!store_write(p, 0, zero, HEADER_AREA) || !id_table_rebuild(p, 0) || !hash_table_rebuild(p, 0)) {
        asset_pack_close(p);
        return NULL;
    }
    return p;
}

AssetPack* asset_pack_open_bytes(const void* data, size_t n, char* err, size_t err_cap) {
    AssetPack* p = pack_alloc();
    if (!p || !store_write(p, 0, data, n) || !load_from(p, n)) {
        set_err(err, err_cap, TR("Pacote de assets danificado"));
        asset_pack_close(p);
        return NULL;
    }
    p->writable = false;
    return p;
}

void asset_pack_close(AssetPack* p) {
    if (!p) return;
    if (p->wf) fclose(p->wf);
    tl_unmap_file(p->map);
    free(p->str);
    free(p->blocks);
    free(p->chunks);
    free(p->files);
    free(p->metas);
    free(p->deps);
    free(p->assets);
    free(p->folders);
    free(p->redirects);
    free(p->id_table);
    free(p->hash_table);
    free(p->mem);
    free(p);
}

static bool flush_to_disk(AssetPack* p) {
    if (!p->wf) return true;
    if (fflush(p->wf) != 0) return false;
#ifdef _WIN32
    _commit(_fileno(p->wf));
#else
    fsync(fileno(p->wf));
#endif
    return true;
}

bool asset_pack_commit(AssetPack* p, char* err, size_t err_cap) {
    if (!p->dirty) return true;
    if (!p->writable) {
        set_err(err, err_cap, TR("A biblioteca é somente leitura"));
        return false;
    }
    Buf b = { 0 };
    if (!index_write(p, &b)) {
        free(b.d);
        set_err(err, err_cap, TR("Memória insuficiente."));
        return false;
    }
    Slot h = { 0 };
    h.generation = p->generation + 1;
    h.index_raw = b.n;
    h.index_hash = asset_hash128(b.d, b.n, 0);
    uint8_t* z = NULL;
    size_t zn = 0;
    if (b.n <= INDEX_DEFLATE_MAX) z = fbx_deflate(b.d, b.n, &zn);
    h.index_codec = z ? PACK_DEFLATE : PACK_STORED;
    h.index_stored = z ? zn : b.n;
    h.index_offset = p->data_end;
    h.data_end = p->data_end;
    bool ok = store_write(p, h.index_offset, z ? z : b.d, (size_t)h.index_stored) && flush_to_disk(p);
    free(z);
    free(b.d);
    if (ok) {
        uint8_t s[SLOT_SIZE];
        slot_write(s, &h);
        ok = store_write(p, (h.generation & 1) * SLOT_SIZE, s, SLOT_SIZE) && flush_to_disk(p);
    }
    if (!ok) {
        set_err(err, err_cap, TR("Erro ao gravar o pacote de assets"));
        return false;
    }
    p->generation = h.generation;
    p->index_end = h.index_offset + h.index_stored;
    p->data_end = p->index_end;
    p->dirty = false;
    if (p->path[0] && p->index_end > p->map_size) remap(p);
    return true;
}

const uint8_t* asset_pack_bytes(const AssetPack* p, size_t* n) {
    if (n) *n = p->path[0] ? 0 : (size_t)p->index_end;
    return p->path[0] ? NULL : p->mem;
}

bool asset_pack_compact(AssetPack* p, uint64_t* saved, char* err, size_t err_cap) {
    if (saved) *saved = 0;
    if (!p->writable || !p->path[0]) {
        set_err(err, err_cap, TR("A biblioteca é somente leitura"));
        return false;
    }
    if (!asset_pack_commit(p, err, err_cap)) return false;
    uint64_t before = p->index_end;
    // A new pack in memory with the live blocks copied as stored, then written to a .tmp and moved over the file
    AssetPack* q = asset_pack_new_memory();
    if (!q) {
        set_err(err, err_cap, TR("Memória insuficiente."));
        return false;
    }
    bool ok = true;
    for (uint32_t i = 0; i < p->asset_count && ok; i++)
        if (!p->assets[i].deleted) ok = asset_pack_copy_asset(q, p, (int)i) >= 0;
    for (uint32_t i = 0; i < p->folder_count && ok; i++) ok = asset_pack_add_folder(q, pack_str(p, p->folders[i]));
    for (uint32_t i = 0; i + 1 < p->redirect_count && ok; i += 2)
        ok = asset_pack_add_redirect(q, p->redirects[i], p->redirects[i + 1]);
    q->generation = p->generation;
    q->dirty = true;
    if (ok) ok = asset_pack_commit(q, err, err_cap);
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", p->path);
    if (ok) {
        FILE* f = tl_fopen(tmp, "wb");
        ok = f && fwrite(q->mem, 1, (size_t)q->index_end, f) == q->index_end;
        if (f) {
            ok = fflush(f) == 0 && ok;
#ifdef _WIN32
            _commit(_fileno(f));
#endif
            fclose(f);
        }
    }
    uint64_t after = q->index_end;
    asset_pack_close(q);
    if (ok) { // release our handles, move the copy over and open it again
        if (p->wf) fclose(p->wf);
        p->wf = NULL;
        tl_unmap_file(p->map);
        p->map = NULL;
        p->map_data = NULL;
        ok = tl_replace_file(tmp, p->path);
        p->wf = tl_fopen_share(p->path, "r+b", true);
        remap(p);
        if (!p->map || !load_from(p, p->map_size)) ok = false;
    }
    if (!ok) {
        tl_remove_file(tmp);
        set_err(err, err_cap, TR("Erro ao compactar o pacote de assets"));
        return false;
    }
    if (saved) *saved = before > after ? before - after : 0;
    return true;
}

void asset_pack_stats(const AssetPack* p, PackStats* st) {
    memset(st, 0, sizeof *st);
    st->file_size = p->index_end;
    st->blocks = p->block_count;
    for (uint32_t i = 0; i < p->block_count; i++)
        if (p->blocks[i].refs) {
            st->live_blocks++;
            st->live_bytes += BLOCK_HEADER + p->blocks[i].stored;
        }
    for (uint32_t i = 0; i < p->asset_count; i++)
        if (!p->assets[i].deleted) {
            st->assets++;
            st->raw_bytes += p->assets[i].size;
        }
    st->dead_bytes = st->file_size > st->live_bytes + HEADER_AREA ? st->file_size - st->live_bytes - HEADER_AREA : 0;
}

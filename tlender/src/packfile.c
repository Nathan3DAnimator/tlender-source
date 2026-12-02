#include "packfile.h"

#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "platform_files.h"

typedef struct Entry {
    PackedInfo info;
    uint32_t stamp;
} Entry;

static Entry* s_e;
static int s_n, s_cap;
static volatile int32_t s_count; // read without the lock by packfile_redirect's quick path
static volatile int32_t s_lock;
static volatile int32_t s_stamp_next = 1;
static volatile int32_t s_last_stamp;
static _Thread_local uint32_t t_stamp;

static void lock(void) {
    while (!tl_atomic_cas(&s_lock, 0, 1)) tl_cpu_relax();
}
static void unlock(void) { tl_atomic_store(&s_lock, 0); }

static int lower(int c) {
#ifdef _WIN32
    if (c == '\\') return '/';
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
#else
    return c;
#endif
}

bool packfile_same_path(const char* a, const char* b) {
    if (!a || !b) return false;
    for (;; a++, b++) {
        int x = lower((unsigned char)*a), y = lower((unsigned char)*b);
        if (x != y) return false;
        if (!x) return true;
    }
}

static int find_locked(const char* path) {
    for (int i = 0; i < s_n; i++)
        if (packfile_same_path(s_e[i].info.path, path)) return i;
    return -1;
}

bool packfile_redirect(const char* path, char* out, size_t cap) {
    if (tl_atomic_load(&s_count) == 0 || !path || !path[0]) return false;
    lock();
    int i = find_locked(path);
    bool ok = i >= 0 && strlen(s_e[i].info.cache) < cap;
    if (ok) memcpy(out, s_e[i].info.cache, strlen(s_e[i].info.cache) + 1);
    unlock();
    return ok;
}

bool packfile_find(const char* path, PackedInfo* out) {
    if (tl_atomic_load(&s_count) == 0 || !path || !path[0]) return false;
    lock();
    int i = find_locked(path);
    if (i >= 0 && out) *out = s_e[i].info;
    unlock();
    return i >= 0;
}

bool packfile_is_packed(const char* path) { return packfile_find(path, NULL); }

static bool insert(const PackedInfo* info) {
    lock();
    int i = find_locked(info->path);
    if (i < 0) {
        if (s_n == s_cap) {
            int nc = s_cap ? s_cap * 2 : 16;
            Entry* ne = realloc(s_e, sizeof *ne * (size_t)nc);
            if (!ne) {
                unlock();
                return false;
            }
            s_e = ne;
            s_cap = nc;
        }
        i = s_n++;
    }
    s_e[i].info = *info;
    s_e[i].stamp = t_stamp;
    tl_atomic_store(&s_count, s_n);
    unlock();
    return true;
}

bool packfile_add_cached(const char* path, const char* cache, uint64_t size, uint64_t hash) {
    if (!path || !path[0] || !cache || !cache[0]) return false;
    PackedInfo in;
    memset(&in, 0, sizeof in);
    snprintf(in.path, sizeof in.path, "%s", path);
    snprintf(in.cache, sizeof in.cache, "%s", cache);
    in.size = size;
    in.hash = hash;
    return insert(&in);
}

bool packfile_remove(const char* path) {
    lock();
    int i = find_locked(path);
    if (i >= 0) {
        s_e[i] = s_e[--s_n];
        tl_atomic_store(&s_count, s_n);
    }
    unlock();
    return i >= 0;
}

bool packfile_rename(const char* old_path, const char* new_path) {
    lock();
    int i = find_locked(old_path);
    if (i >= 0) snprintf(s_e[i].info.path, sizeof s_e[i].info.path, "%s", new_path);
    unlock();
    return i >= 0;
}

int packfile_count(void) { return tl_atomic_load(&s_count); }

bool packfile_get(int index, PackedInfo* out) {
    lock();
    bool ok = index >= 0 && index < s_n;
    if (ok) *out = s_e[index].info;
    unlock();
    return ok;
}

void packfile_clear(void) {
    lock();
    s_n = 0;
    tl_atomic_store(&s_count, 0);
    unlock();
}

uint32_t packfile_stamp_begin(void) {
    t_stamp = (uint32_t)tl_atomic_add(&s_stamp_next, 1);
    return t_stamp;
}

void packfile_stamp_end(void) {
    tl_atomic_store(&s_last_stamp, (int32_t)t_stamp);
    t_stamp = 0;
}

uint32_t packfile_last_stamp(void) { return (uint32_t)tl_atomic_load(&s_last_stamp); }

void packfile_keep_stamp(uint32_t stamp) {
    lock();
    for (int i = 0; i < s_n;)
        if (s_e[i].stamp != stamp) s_e[i] = s_e[--s_n];
        else i++;
    tl_atomic_store(&s_count, s_n);
    unlock();
}

bool packfile_cache_dir(char* out, size_t cap) {
    char base[1024];
    if (!tl_config_dir(base, sizeof base)) return false;
    snprintf(out, cap, "%s/packed", base);
    return tl_make_dirs(out);
}

// --- Hash (xxHash64's rounds over 1 MB chunks, each chunk's hash folded into the file's) -------------------------------

static const uint64_t P1 = 0x9E3779B185EBCA87ull, P2 = 0xC2B2AE3D27D4EB4Full, P3 = 0x165667B19E3779F9ull,
                      P4 = 0x85EBCA77C2B2AE63ull, P5 = 0x27D4EB2F165667C5ull;
static inline uint64_t rotl(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
static inline uint64_t rd64(const uint8_t* p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}
static inline uint64_t round1(uint64_t acc, uint64_t in) { return rotl(acc + in * P2, 31) * P1; }
static inline uint64_t merge(uint64_t acc, uint64_t v) { return (acc ^ round1(0, v)) * P1 + P4; }

uint64_t packfile_hash(const void* data, size_t len, uint64_t seed) {
    const uint8_t* p = data;
    const uint8_t* end = p + len;
    uint64_t h;
    if (len >= 32) {
        uint64_t v1 = seed + P1 + P2, v2 = seed + P2, v3 = seed, v4 = seed - P1;
        for (; p + 32 <= end; p += 32) {
            v1 = round1(v1, rd64(p));
            v2 = round1(v2, rd64(p + 8));
            v3 = round1(v3, rd64(p + 16));
            v4 = round1(v4, rd64(p + 24));
        }
        h = rotl(v1, 1) + rotl(v2, 7) + rotl(v3, 12) + rotl(v4, 18);
        h = merge(merge(merge(merge(h, v1), v2), v3), v4);
    } else {
        h = seed + P5;
    }
    h += (uint64_t)len;
    for (; p + 8 <= end; p += 8) h = rotl(h ^ round1(0, rd64(p)), 27) * P1 + P4;
    for (; p < end; p++) h = rotl(h ^ (*p * P5), 11) * P1;
    h ^= h >> 33;
    h *= P2;
    h ^= h >> 29;
    h *= P3;
    h ^= h >> 32;
    return h;
}

#define CHUNK (1u << 20)

bool packfile_hash_file(const char* path, uint64_t* hash, uint64_t* size) {
    *hash = 0;
    if (size) *size = 0;
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    uint8_t* buf = malloc(CHUNK);
    uint64_t h = 0x7470616B, total = 0;
    size_t n;
    bool ok = buf != NULL;
    while (ok && (n = fread(buf, 1, CHUNK, f)) > 0) {
        h = packfile_hash(buf, n, h ^ total);
        total += n;
    }
    if (ferror(f)) ok = false;
    fclose(f);
    free(buf);
    if (!ok) return false;
    *hash = h ? h : 1;
    if (size) *size = total;
    return true;
}

static const char* base_name(const char* p) {
    const char* b = p;
    for (const char* c = p; *c; c++)
        if (*c == '/' || *c == '\\') b = c + 1;
    return b;
}

bool packfile_add(const char* path, char* err, size_t err_cap) {
    if (err && err_cap) err[0] = '\0';
    if (!path || !path[0]) return false;
    if (packfile_is_packed(path)) return true;
    uint64_t hash = 0, size = 0;
    if (!packfile_hash_file(path, &hash, &size)) {
        if (err) snprintf(err, err_cap, "%s", "file");
        return false;
    }
    char dir[1024], cache[PACKFILE_PATH_LEN];
    if (!packfile_cache_dir(dir, sizeof dir)) {
        if (err) snprintf(err, err_cap, "%s", "cache");
        return false;
    }
    snprintf(cache, sizeof cache, "%s/%016llx_%s", dir, (unsigned long long)hash, base_name(path));
    uint64_t have = 0;
    bool is_dir = false;
    if (!tl_file_stat(cache, &have, NULL, &is_dir) || is_dir || have != size) {
        FILE* in = tl_fopen(path, "rb");
        bool ok = in && packfile_write_from(in, size, cache);
        if (in) fclose(in);
        if (!ok) {
            if (err) snprintf(err, err_cap, "%s", "copy");
            return false;
        }
    }
    return packfile_add_cached(path, cache, size, hash);
}

bool packfile_write_from(FILE* f, uint64_t n, const char* path) {
    char tmp[PACKFILE_PATH_LEN + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* o = tl_fopen(tmp, "wb");
    uint8_t* buf = malloc(CHUNK);
    bool ok = o && buf;
    uint64_t left = n;
    while (left > 0) {
        size_t want = left > CHUNK ? CHUNK : (size_t)left;
        if (!buf) { // still consume the bytes
            int c = fgetc(f);
            if (c == EOF) break;
            left--;
            continue;
        }
        size_t got = fread(buf, 1, want, f);
        if (got == 0) {
            ok = false;
            break;
        }
        if (o && fwrite(buf, 1, got, o) != got) ok = false;
        left -= got;
    }
    free(buf);
    if (o && fclose(o) != 0) ok = false;
    if (left) ok = false;
    if (!ok) {
        tl_remove_file(tmp);
        return false;
    }
    if (!tl_replace_file(tmp, path)) {
        tl_remove_file(tmp);
        return false;
    }
    return true;
}

bool packfile_copy_into(FILE* f, const char* path, uint64_t size) {
    FILE* in = tl_fopen(path, "rb");
    if (!in) return false;
    uint8_t* buf = malloc(CHUNK);
    bool ok = buf != NULL;
    uint64_t left = size;
    while (ok && left > 0) {
        size_t want = left > CHUNK ? CHUNK : (size_t)left;
        size_t got = fread(buf, 1, want, in);
        if (got != want || fwrite(buf, 1, got, f) != got) ok = false;
        left -= got;
    }
    free(buf);
    fclose(in);
    return ok && left == 0;
}

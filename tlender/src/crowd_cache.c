// Crowds: the bake on disk (crowd_internal.h). A crowd baked with "Bake on disk" keeps its frames in a folder:
// header.tlcc (text: the format, the crowd's key, its frame range and agent count) and frame_<n>.tlcc per frame, the
// agents' records (CrowdAgentFrame) with their bytes shuffled by column (byte k of every record together: the same
// fields side by side compress far better) and compressed with LZ4 (the USD crate's codec). The header goes last: a
// bake cut short is never read back. Reading a frame undoes both; a frame that is missing or damaged reads as none.
#include "crowd_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io_common.h"
#include "io_usd_internal.h"
#include "platform.h"

#define CACHE_MAGIC 0x434C5454u // "TTLC"
#define CACHE_VERSION 1

static char g_base[1024] = ".";

void crowd_set_base_dir(const char* dir) { snprintf(g_base, sizeof g_base, "%s", dir && dir[0] ? dir : "."); }

void crowd_cache_resolve(const char* name, const char* label, char* out, int cap) {
    const char* p = name && name[0] ? name : "//crowd_cache";
    char dir[1024];
    if (strncmp(p, "//", 2) == 0) snprintf(dir, sizeof dir, "%s/%s", g_base, p + 2);
    else snprintf(dir, sizeof dir, "%s", p);
    size_t n = strlen(dir);
    while (n > 0 && (dir[n - 1] == '/' || dir[n - 1] == '\\')) dir[--n] = 0;
    char safe[64];
    size_t k = 0;
    for (const char* c = label && label[0] ? label : "crowd"; *c && k + 1 < sizeof safe; c++)
        safe[k++] = (*c == '/' || *c == '\\' || *c == ':' || *c == '*' || *c == '?' || *c == '"' || *c == '<' || *c == '>' || *c == '|') ? '_' : *c;
    safe[k] = 0;
    snprintf(out, (size_t)cap, "%s/%s", dir, safe);
}

// Every folder of the path (io_make_dir makes one).
static bool make_dirs(const char* dir) {
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", dir);
    for (char* p = tmp + 1; *p; p++) {
        if (*p != '/' && *p != '\\') continue;
        if (p[-1] == ':') continue; // "C:\"
        char c = *p;
        *p = 0;
        io_make_dir(tmp);
        *p = c;
    }
    return io_make_dir(tmp);
}

static void frame_path(const char* dir, int frame, char* out, size_t cap) { snprintf(out, cap, "%s/frame_%06d.tlcc", dir, frame); }

bool crowd_cache_write_header(const char* dir, uint64_t key, int start, int end, int agents) {
    if (!make_dirs(dir)) return false;
    char path[1100], tmp[1110];
    snprintf(path, sizeof path, "%s/header.tlcc", dir);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) return false;
    fprintf(f, "tlcrowd %d\nkey %016llx\nrange %d %d\nagents %d\nrecord %d\n", CACHE_VERSION, (unsigned long long)key, start, end,
            agents, (int)sizeof(CrowdAgentFrame));
    bool ok = fclose(f) == 0;
    if (!ok || !tl_replace_file(tmp, path)) {
        tl_remove_file(tmp);
        return false;
    }
    return true;
}

bool crowd_cache_read_header(const char* dir, uint64_t* key, int* start, int* end, int* agents) {
    char path[1100];
    snprintf(path, sizeof path, "%s/header.tlcc", dir);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    int ver = 0, rec = 0;
    unsigned long long k = 0;
    bool ok = fscanf(f, "tlcrowd %d key %llx range %d %d agents %d record %d", &ver, &k, start, end, agents, &rec) == 6;
    fclose(f);
    *key = k;
    return ok && ver == CACHE_VERSION && rec == (int)sizeof(CrowdAgentFrame);
}

typedef struct FrameHead {
    uint32_t magic, version, frame, agents, record;
    uint32_t raw, packed; // bytes before and after the compression
} FrameHead;

bool crowd_cache_write_frame(const char* dir, int frame, const CrowdAgentFrame* fr, int n) {
    if (!make_dirs(dir)) return false;
    size_t rec = sizeof(CrowdAgentFrame), raw = rec * (size_t)n;
    uint8_t* shuf = malloc(raw ? raw : 1);
    uint8_t* out = malloc(usd_lz4_bound(raw ? raw : 1));
    if (!shuf || !out) {
        free(shuf), free(out);
        return false;
    }
    const uint8_t* src = (const uint8_t*)fr;
    for (size_t b = 0; b < rec; b++) // byte b of every record, side by side
        for (int i = 0; i < n; i++) shuf[b * (size_t)n + (size_t)i] = src[(size_t)i * rec + b];
    size_t packed = raw ? usd_lz4_compress(shuf, raw, out) : 0;
    FrameHead h = { CACHE_MAGIC, CACHE_VERSION, (uint32_t)frame, (uint32_t)n, (uint32_t)rec, (uint32_t)raw, (uint32_t)packed };
    char path[1100], tmp[1110];
    frame_path(dir, frame, path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    bool ok = f && (raw == 0 || packed > 0);
    if (ok) ok = fwrite(&h, sizeof h, 1, f) == 1 && (packed == 0 || fwrite(out, 1, packed, f) == packed);
    if (f && fclose(f) != 0) ok = false;
    free(shuf), free(out);
    if (!ok || !tl_replace_file(tmp, path)) {
        tl_remove_file(tmp);
        return false;
    }
    return true;
}

CrowdAgentFrame* crowd_cache_read_frame(const char* dir, int frame, int n) {
    char path[1100];
    frame_path(dir, frame, path, sizeof path);
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    FrameHead h;
    size_t rec = sizeof(CrowdAgentFrame);
    CrowdAgentFrame* fr = NULL;
    uint8_t *packed = NULL, *shuf = NULL;
    if (fread(&h, sizeof h, 1, f) != 1 || h.magic != CACHE_MAGIC || h.version != CACHE_VERSION || h.record != rec ||
        (int)h.agents != n || h.raw != rec * (size_t)n)
        goto done;
    packed = malloc(h.packed ? h.packed : 1);
    shuf = malloc(h.raw ? h.raw : 1);
    fr = malloc(h.raw ? h.raw : rec);
    if (!packed || !shuf || !fr || (h.packed && fread(packed, 1, h.packed, f) != h.packed)) {
        free(fr);
        fr = NULL;
        goto done;
    }
    size_t got = 0;
    if (h.raw && (!usd_lz4_decompress(packed, h.packed, shuf, h.raw, &got) || got != h.raw)) {
        free(fr);
        fr = NULL;
        goto done;
    }
    uint8_t* dst = (uint8_t*)fr;
    for (size_t b = 0; b < rec; b++)
        for (int i = 0; i < n; i++) dst[(size_t)i * rec + b] = shuf[b * (size_t)n + (size_t)i];
done:
    fclose(f);
    free(packed), free(shuf);
    return fr;
}

typedef struct DelCtx {
    const char* dir;
} DelCtx;

static void del_one(void* user, const char* name) {
    DelCtx* d = user;
    size_t n = strlen(name);
    if (n < 5 || strcmp(name + n - 5, ".tlcc") != 0) return; // only the cache's own files
    char path[1400];
    snprintf(path, sizeof path, "%s/%s", d->dir, name);
    tl_remove_file(path);
}

void crowd_cache_delete(const char* dir) {
    DelCtx d = { dir };
    tl_list_dir(dir, del_one, &d);
}

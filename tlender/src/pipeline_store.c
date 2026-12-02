// One driver cache per pipeline (pipeline_store.h).
#include "pipeline_store.h"

#include "io_common.h"
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

uint64_t pipe_store_key(VkPhysicalDevice gpu, const uint32_t* code, size_t code_size, const void* extra, size_t extra_size) {
    VkPhysicalDeviceProperties p;
    vkGetPhysicalDeviceProperties(gpu, &p);
    uint64_t h = 1469598103934665603ull;
    uint32_t version = 1; // of this key
    h = fnv(h, &version, sizeof version);
    h = fnv(h, &p.vendorID, sizeof p.vendorID);
    h = fnv(h, &p.deviceID, sizeof p.deviceID);
    h = fnv(h, &p.driverVersion, sizeof p.driverVersion);
    h = fnv(h, p.pipelineCacheUUID, VK_UUID_SIZE);
    h = fnv(h, code, code_size);
    if (extra && extra_size) h = fnv(h, extra, extra_size);
    return h;
}

// Vulkan's header of a cache's data: this GPU and driver only
static bool header_valid(VkPhysicalDevice gpu, const uint8_t* data, size_t n) {
    VkPhysicalDeviceProperties p;
    vkGetPhysicalDeviceProperties(gpu, &p);
    uint32_t h[4];
    if (n < 16 + VK_UUID_SIZE) return false;
    memcpy(h, data, sizeof h);
    return h[0] >= 16 + VK_UUID_SIZE && h[1] == VK_PIPELINE_CACHE_HEADER_VERSION_ONE && h[2] == p.vendorID &&
           h[3] == p.deviceID && memcmp(data + 16, p.pipelineCacheUUID, VK_UUID_SIZE) == 0;
}

void pipe_store_open(PipeStore* ps, VkDevice dev, VkPhysicalDevice gpu, const char* dir, uint64_t key) {
    memset(ps, 0, sizeof *ps);
    if (!dir || !dir[0]) return;
    snprintf(ps->path, sizeof ps->path, "%s/%016llx.pc", dir, (unsigned long long)key);
    VkPipelineCacheCreateInfo ci = { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
    // one thread uses it: the driver needs no lock around it (VK_EXT_pipeline_creation_cache_control is core in 1.3;
    // the flag is only a hint, so it is not set on a 1.2 device)
    void* data = NULL;
    FILE* f = tl_fopen(ps->path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (n > 0 && (data = malloc((size_t)n)) && fread(data, 1, (size_t)n, f) == (size_t)n &&
            header_valid(gpu, data, (size_t)n)) {
            ci.initialDataSize = (size_t)n;
            ci.pInitialData = data;
            ps->had_file = true;
        }
        fclose(f);
    }
    if (vkCreatePipelineCache(dev, &ci, NULL, &ps->cache) != VK_SUCCESS) {
        ps->cache = VK_NULL_HANDLE;
        ps->had_file = false;
    }
    free(data);
}

void pipe_store_close(PipeStore* ps, VkDevice dev, bool created, double seconds) {
    if (!ps->cache) return;
    // a hit comes back in well under a second; a slow create with the file means the driver compiled again (a layout
    // changed under the same key): then the file is written anew too
    bool save = created && (!ps->had_file || seconds > 1.0);
    if (save) {
        size_t n = 0;
        void* data = NULL;
        if (vkGetPipelineCacheData(dev, ps->cache, &n, NULL) == VK_SUCCESS && n > 0 && (data = malloc(n)) &&
            vkGetPipelineCacheData(dev, ps->cache, &n, data) == VK_SUCCESS) {
            char dir[1200], tmp[1240];
            snprintf(dir, sizeof dir, "%s", ps->path);
            char* slash = strrchr(dir, '/');
            if (slash) *slash = '\0';
            snprintf(tmp, sizeof tmp, "%s.tmp%p", ps->path, (void*)ps); // threads may write the same key side by side
            FILE* f = io_make_dir(dir) ? tl_fopen(tmp, "wb") : NULL;
            if (f) {
                bool ok = fwrite(data, 1, n, f) == n;
                ok = fclose(f) == 0 && ok;
                if (!ok || !tl_replace_file(tmp, ps->path)) tl_remove_file(tmp);
            }
        }
        free(data);
    } else if (created && ps->had_file) {
        tl_touch_file(ps->path); // used now: the pruning keeps it
    }
    vkDestroyPipelineCache(dev, ps->cache, NULL);
    ps->cache = VK_NULL_HANDLE;
}

typedef struct PruneFile {
    char name[80];
    int64_t size, mtime;
} PruneFile;

typedef struct PruneList {
    const char* dir;
    PruneFile* f;
    int n, cap;
    int64_t total;
} PruneList;

static void prune_add(void* user, const char* name) {
    PruneList* l = user;
    size_t len = strlen(name);
    bool ours = len < sizeof l->f[0].name && len > 4 &&
                (strcmp(name + len - 3, ".pc") == 0 || strcmp(name + len - 4, ".spv") == 0);
    if (!ours) return;
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 256;
        PruneFile* g = realloc(l->f, sizeof *g * (size_t)cap);
        if (!g) return;
        l->f = g;
        l->cap = cap;
    }
    char path[1300];
    snprintf(path, sizeof path, "%s/%s", l->dir, name);
    PruneFile* e = &l->f[l->n];
    if (!tl_file_info(path, &e->size, &e->mtime)) return;
    snprintf(e->name, sizeof e->name, "%s", name);
    l->total += e->size;
    l->n++;
}

static int by_age(const void* a, const void* b) {
    int64_t x = ((const PruneFile*)a)->mtime, y = ((const PruneFile*)b)->mtime;
    return x < y ? -1 : x > y;
}

void pipe_store_prune(const char* dir, int64_t budget) {
    static bool done;
    if (done || !dir || !dir[0]) return;
    done = true;
    PruneList l = { dir, NULL, 0, 0, 0 };
    if (!tl_list_dir(dir, prune_add, &l) || l.total <= budget) {
        free(l.f);
        return;
    }
    qsort(l.f, (size_t)l.n, sizeof *l.f, by_age);
    int removed = 0;
    for (int i = 0; i < l.n && l.total > budget * 7 / 10; i++) { // down to 70%: not again at the next start
        char path[1300];
        snprintf(path, sizeof path, "%s/%s", dir, l.f[i].name);
        tl_remove_file(path);
        l.total -= l.f[i].size;
        removed++;
    }
    printf("[Tlender] Kernels guardados: %d arquivos mais antigos removidos (pasta acima de %lld MB)\n", removed,
           (long long)(budget >> 20));
    free(l.f);
}

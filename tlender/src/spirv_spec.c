// Specializing SPIR-V before the driver sees it (spirv_spec.h).
#include "spirv_spec.h"

#include "io_common.h"
#include "pipeline_store.h"
#include "platform.h"

#ifndef TL_NO_SPIRV_OPT
#include <spirv-tools/libspirv.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SPV_MAGIC 0x07230203u
#define OP_DECORATE 71u
#define OP_SPEC_TRUE 48u
#define OP_SPEC_FALSE 49u
#define OP_SPEC_CONSTANT 50u
#define DECORATION_SPEC_ID 1u

// Fold the frozen constants, then drop what they switched off (the cases of node groups that are off, the features'
// branches). The module comes already optimized (tools/spirv_opt_pt.cfg): only the dead code goes. Measured on the path
// tracer with nodes (pt_10, Principled + image + mapping + math): 2 s here, the driver's compile 26 s -> 16 s.
static const char* const k_passes[] = {
    "--freeze-spec-const",           "--fold-spec-const-op-composite", "--ccp",
    "--eliminate-dead-branches",     "--eliminate-dead-code-aggressive", "--merge-blocks",
    "--ccp",                         "--simplify-instructions",       "--eliminate-dead-branches",
    "--eliminate-dead-code-aggressive", "--merge-blocks",            "--ccp",
    "--eliminate-dead-branches",     "--eliminate-dead-code-aggressive", "--compact-ids",
};
// The later --ccp rounds (relatório #110): each cleanup exposes constants the previous --ccp couldn't see (an
// `if (-1 >= 0)` around the IES lookup, the light's profile index folded to -1), and the dead branch kept a read at
// index -1 that the validation layer rejects as invalid SPIR-V. Three rounds leave every specialized module valid.
#define SPEC_PASSES_VERSION 3u // in the files' hash: a new pass list makes new files

// The constants' values as the module's defaults (freeze-spec-const then takes them). Every constant is 32-bit.
static void set_defaults(uint32_t* w, size_t n, const SpirvConst* consts, int count) {
    uint32_t ids[64], specs[64];
    int found = 0;
    for (size_t i = 5; i < n && (w[i] >> 16);) {
        uint32_t op = w[i] & 0xffffu, len = w[i] >> 16;
        if (i + len > n) break;
        if (op == OP_DECORATE && len >= 4 && w[i + 2] == DECORATION_SPEC_ID && found < 64) {
            ids[found] = w[i + 1];
            specs[found++] = w[i + 3];
        } else if ((op == OP_SPEC_CONSTANT && len == 4) || op == OP_SPEC_TRUE || op == OP_SPEC_FALSE) {
            uint32_t id = w[i + 2];
            for (int k = 0; k < found; k++) {
                if (ids[k] != id) continue;
                for (int c = 0; c < count; c++) {
                    if (consts[c].id != specs[k]) continue;
                    if (op == OP_SPEC_CONSTANT) w[i + 3] = consts[c].value;
                    else w[i] = (len << 16) | (consts[c].value ? OP_SPEC_TRUE : OP_SPEC_FALSE);
                }
            }
        } else if (op == 54u) { // OpFunction: the constants are all above
            break;
        }
        i += len;
    }
}

uint32_t* spirv_specialize(const uint32_t* code, size_t size, const SpirvConst* consts, int count, size_t* out_size) {
    size_t n = size / 4;
    if (n < 5 || code[0] != SPV_MAGIC) return NULL;
    uint32_t* w = malloc(n * 4);
    if (!w) return NULL;
    memcpy(w, code, n * 4);
    set_defaults(w, n, consts, count);
    uint32_t* out = NULL;
#ifdef TL_NO_SPIRV_OPT
    // Tlender Mobile: no SPIRV-Tools optimizer built for Android yet; the driver folds the constants itself
    (void)out_size;
    free(w);
    return NULL;
#else
    spv_optimizer_t* opt = spvOptimizerCreate(SPV_ENV_VULKAN_1_2);
    spv_optimizer_options o = spvOptimizerOptionsCreate();
    if (opt && o) {
        spvOptimizerOptionsSetRunValidator(o, false); // the module came out of spirv-val'd builds
        spvOptimizerOptionsSetMaxIdBound(o, 16777215u);
        spv_binary bin = NULL;
        if (spvOptimizerRegisterPassesFromFlags(opt, (const char**)k_passes, sizeof k_passes / sizeof k_passes[0]) &&
            spvOptimizerRun(opt, w, n, &bin, o) == SPV_SUCCESS && bin && bin->wordCount >= 5 &&
            (out = malloc(bin->wordCount * 4))) {
            memcpy(out, bin->code, bin->wordCount * 4);
            *out_size = bin->wordCount * 4;
        }
        if (bin) spvBinaryDestroy(bin);
    }
    if (o) spvOptimizerOptionsDestroy(o);
    if (opt) spvOptimizerDestroy(opt);
    free(w);
    return out;
#endif
}

typedef struct DirCount {
    const char* dir;
    int files;
    bool remove;
} DirCount;

static void dir_file(void* user, const char* name) {
    DirCount* c = user;
    size_t n = strlen(name);
    if (n < 4 || strcmp(name + n - 4, ".spv") != 0) return;
    c->files++;
    if (c->remove) {
        char path[1200];
        snprintf(path, sizeof path, "%s/%s", c->dir, name);
        tl_remove_file(path);
    }
}

void spirv_spec_dir(const char* cache_path, char* out, size_t cap) {
    static bool pruned;
    out[0] = 0;
    if (!cache_path || !cache_path[0]) return;
    const char* slash = strrchr(cache_path, '/');
    const char* back = strrchr(cache_path, '\\');
    if (back && (!slash || back > slash)) slash = back;
    int len = slash ? (int)(slash - cache_path) : 0;
    snprintf(out, cap, "%.*s%skernels", len, cache_path, len ? "/" : "");
    if (pruned) return;
    pruned = true;
    // past 1.5 GB (the specialized modules and the pipelines' driver caches, pipeline_store.h), the ones used longest ago
    // go (before: past 400 files every one went, and the next start compiled everything again)
    pipe_store_prune(out, (int64_t)1536 << 20);
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const unsigned char* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

uint32_t* spirv_specialize_cached(const char* dir, const uint32_t* code, size_t size, const SpirvConst* consts, int count,
                                  size_t* out_size) {
    if (!dir || !dir[0]) return spirv_specialize(code, size, consts, count, out_size);
    uint64_t h = 1469598103934665603ull;
    uint32_t version = SPEC_PASSES_VERSION;
    h = fnv(h, &version, sizeof version);
    h = fnv(h, code, size);
    h = fnv(h, consts, (size_t)count * sizeof consts[0]);
    char path[1200], tmp[1220];
    snprintf(path, sizeof path, "%s/%016llx.spv", dir, (unsigned long long)h);
    FILE* f = tl_fopen(path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint32_t* w = n >= 20 && n % 4 == 0 ? malloc((size_t)n) : NULL;
        bool ok = w && fread(w, 1, (size_t)n, f) == (size_t)n && w[0] == SPV_MAGIC;
        fclose(f);
        if (ok) {
            *out_size = (size_t)n;
            return w;
        }
        free(w);
    }
    uint32_t* w = spirv_specialize(code, size, consts, count, out_size);
    if (w && io_make_dir(dir)) {
        snprintf(tmp, sizeof tmp, "%s.tmp%p", path, (void*)w); // threads write different modules side by side
        FILE* o = tl_fopen(tmp, "wb");
        if (o) {
            bool ok = fwrite(w, 1, *out_size, o) == *out_size;
            ok = fclose(o) == 0 && ok;
            if (!ok || !tl_replace_file(tmp, path)) tl_remove_file(tmp);
        }
    }
    return w;
}

// Measuring cold compiles (TLENDER_COLD_PIPES=1): the NVIDIA driver keeps its own shader cache outside Tlender, which
// answers even without gpu_pipelines.bin. A module with an OpSourceExtension "nonce-<n>" after its execution modes is
// new to it every time (the string changes nothing else). NULL when the module has no such place.
uint32_t* spirv_with_nonce(const uint32_t* code, size_t size, size_t* out_size) {
    static long counter;
    size_t n = size / 4, at = 0;
    for (size_t i = 5; i < n && (code[i] >> 16);) {
        uint32_t op = code[i] & 0xffffu;
        if (op == 15 || op == 16 || op == 331) at = i + (code[i] >> 16); // OpEntryPoint, OpExecutionMode(Id)
        if (op == 71 || op == 72 || op == 54) break;                     // decorations, functions: past the place
        i += code[i] >> 16;
    }
    if (!at) return NULL;
    char tag[48];
    snprintf(tag, sizeof tag, "nonce-%.0f-%ld", tl_time_seconds() * 1e6, ++counter);
    size_t words = strlen(tag) / 4 + 1;
    uint32_t* w = calloc(n + 1 + words, 4);
    if (!w) return NULL;
    memcpy(w, code, at * 4);
    w[at] = (uint32_t)((1 + words) << 16) | 4u; // OpSourceExtension
    memcpy(w + at + 1, tag, strlen(tag));
    memcpy(w + at + 1 + words, code + at, (n - at) * 4);
    *out_size = (n + 1 + words) * 4;
    return w;
}

bool spirv_cold_pipes(void) {
    const char* env = getenv("TLENDER_COLD_PIPES");
    return env && env[0] == '1';
}

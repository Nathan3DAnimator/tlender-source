// The live Texture Graph outputs on the GPU (texgraph_live_gpu.h): texgraph.c's GPU hooks and image.c's GPU sources.
#include "texgraph_live_gpu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "scene.h"
#include "texgraph.h"
#include "texgraph_gpu.h"

static TexGraphGpu* g_tg;
static TexGraphLiveGpuStats g_st;

// A graph's cache key on the GPU: its name (a renamed graph starts over; its old images go with the budget)
static uint64_t graph_key(const TexGraph* g) {
    uint64_t h = 1469598103934665603ull;
    for (const char* p = g->name; *p; p++) h = (h ^ (uint8_t)*p) * 1099511628211ull;
    return h;
}

// The format of a cached output's texels: RGBA16 for an opaque one (its entry keeps tex16), RGBA8 with alpha
static int entry_format(const TlImage* im) { return im && im->tex16 ? KIMG_FORMAT_RGBA16 : KIMG_FORMAT_RGBA8; }

// Opaque as the cache decides it (every alpha 65535 at 16 bits)
static bool opaque(const TexImage* im) {
    if (im->channels < 4) return true;
    size_t n = (size_t)im->width * im->height;
    for (size_t i = 0; i < n; i++)
        if (!(im->data[i * 4 + 3] * 65535.0f + 0.5f >= 65535.0f)) return false;
    return true;
}

// A float image as the cache's texels (RGBA16 bottom row first -> the 8-bit associated ones and, opaque, the RGBA16)
static uint16_t* rgba16_bottom(const TexImage* im) {
    size_t n = (size_t)im->width * im->height;
    uint16_t* s16 = malloc(n * 4 * sizeof(uint16_t));
    for (size_t i = 0; s16 && i < n; i++) {
        const float* p = im->data + i * (size_t)im->channels;
        float c[4] = { p[0], im->channels > 1 ? p[1] : p[0], im->channels > 1 ? p[2] : p[0], im->channels >= 4 ? p[3] : 1.0f };
        for (int k = 0; k < 4; k++) {
            float v = c[k] < 0 ? 0 : c[k] > 1 ? 1 : c[k];
            s16[i * 4 + k] = (uint16_t)(v * 65535.0f + 0.5f);
        }
    }
    return s16;
}

// The graph and the Output node of a live key
static TexGraph* key_output(const char* key, int* node) {
    char gname[TEXG_NAME_LEN + 8], out_id[128];
    Scene* s = texgraph_live_scene();
    if (!s || !texgraph_parse_key(key, gname, sizeof gname, out_id, sizeof out_id)) return NULL;
    TexGraph* g = texgraph_at(s, texgraph_find(s, gname));
    *node = g ? texgraph_output_find(g->tree, out_id) : -1;
    return *node >= 0 ? g : NULL;
}

// First loads (and texgraph_live_sync): the output at `size`, read back once; packed for the renderers in the format
// the cache will keep it in
static bool gpu_eval(Scene* s, int gi, int node, int size, TexImage* out, char* err, size_t cap) {
    TexGraph* g = texgraph_at(s, gi);
    if (!g || !texgraph_gpu_ok(g_tg)) return false;
    TexGraphCtx ctx = { size, size, NULL, (unsigned)g->seed };
    uint64_t key = graph_key(g);
    if (!texgraph_gpu_eval(g_tg, key, g->tree, &ctx, &node, 1, NULL, err, cap) || !texgraph_gpu_read(g_tg, key, node, out)) {
        g_st.failed++;
        fprintf(stderr, "[Tlender] grafo de texturas na GPU, primeira carga: %s (%s)%c", err, texgraph_gpu_warning(g_tg), 10);
        return false;
    }
    int pack = opaque(out) ? KIMG_FORMAT_RGBA16 : KIMG_FORMAT_RGBA8;
    texgraph_gpu_eval(g_tg, key, g->tree, &ctx, &node, 1, &pack, err, cap); // only the pack: the node's image is kept
    return true;
}

// A graph's stale cached outputs at `size`: on the GPU; an entry of that size takes the new content in place
// (image_cache_gpu_touch), one of another size (the viewport's size changed, a stand-in) gets new texels
static bool gpu_refresh(Scene* s, int gi, const int* outs, int n, int size) {
    TexGraph* g = texgraph_at(s, gi);
    if (!g || !texgraph_gpu_ok(g_tg) || n > 32) return false;
    char keys[32][TL_IMAGE_PATH_LEN];
    int packs[32];
    for (int k = 0; k < n; k++) {
        char id[128];
        texgraph_output_id(g->tree, outs[k], id, sizeof id);
        texgraph_image_key(g->name, id, keys[k], sizeof keys[k]);
        const TlImage* im = image_cache_peek(keys[k]);
        packs[k] = im && im->width == size && im->height == size ? entry_format(im) : TEXG_PACK_NONE;
    }
    TexGraphCtx ctx = { size, size, NULL, (unsigned)g->seed };
    char err[256];
    uint64_t key = graph_key(g);
    if (!texgraph_gpu_eval(g_tg, key, g->tree, &ctx, outs, n, packs, err, sizeof err)) { // the CPU's way (it shows the error)
        g_st.failed++;
        fprintf(stderr, "[Tlender] grafo de texturas na GPU: %s\n", err);
        return false;
    }
    TexGraphGpuStats st;
    texgraph_gpu_stats(g_tg, &st);
    g_st.graphs++;
    g_st.nodes_run += st.nodes_run, g_st.nodes_cpu += st.nodes_cpu, g_st.cpu_ms += st.cpu_ms;
    for (int k = 0; k < n; k++) {
        if (packs[k] != TEXG_PACK_NONE) {
            image_cache_gpu_touch(keys[k]);
            g_st.touched++;
            continue;
        }
        TexImage im;
        if (!texgraph_gpu_read(g_tg, key, outs[k], &im)) {
            g_st.failed++;
            fprintf(stderr, "[Tlender] grafo de texturas na GPU: leitura de volta (%s)%c", texgraph_gpu_warning(g_tg), 10);
            continue;
        }
        uint16_t* s16 = rgba16_bottom(&im);
        uint32_t *texels = NULL, *tex16 = NULL;
        bool alpha = false;
        if (s16) image_texels_from_rgba16(s16, im.width, im.height, true, &texels, &tex16, &alpha);
        free(s16);
        if (texels) image_cache_put_ready(keys[k], im.width, im.height, texels, tex16, alpha);
        int pack = alpha ? KIMG_FORMAT_RGBA8 : KIMG_FORMAT_RGBA16; // packed for the next frames
        texgraph_gpu_eval(g_tg, key, g->tree, &ctx, &outs[k], 1, &pack, err, sizeof err);
        teximage_free(&im);
        g_st.reloaded++;
    }
    return true;
}

static bool source(const TlImage* im, ImageGpuSource* out) {
    int node;
    TexGraph* g = texgraph_is_key(im->path) ? key_output(im->path, &node) : NULL;
    TexGraphGpuPacked p;
    if (!g || !texgraph_gpu_packed(g_tg, graph_key(g), node, &p) || p.width != im->width || p.height != im->height ||
        p.format != entry_format(im))
        return false;
    out->buffer = (void*)p.buffer;
    out->bytes = p.bytes;
    out->format = p.format;
    out->rev = p.rev;
    return true;
}

// The texels read back: RGBA16 into tex16 and the 8-bit view made from it (as the cache does), or RGBA8 into texels
static bool sync(TlImage* im) {
    int node;
    TexGraph* g = texgraph_is_key(im->path) ? key_output(im->path, &node) : NULL;
    if (!g) return false;
    size_t n = (size_t)im->width * im->height;
    if (!im->tex16) return texgraph_gpu_read_packed(g_tg, graph_key(g), node, im->texels, n);
    if (!texgraph_gpu_read_packed(g_tg, graph_key(g), node, im->tex16, n * 2)) return false;
    uint32_t *t8 = NULL, *t16 = NULL;
    bool alpha = false;
    image_texels_from_rgba16((const uint16_t*)im->tex16, im->width, im->height, true, &t8, &t16, &alpha); // R | G << 16: RGBA16
    if (t8) memcpy(im->texels, t8, sizeof(uint32_t) * n);
    free(t8);
    free(t16);
    return t8 != NULL;
}

bool texgraph_live_gpu_install(VkPhysicalDevice gpu, VkDevice device, VkQueue queue, uint32_t family) {
    const char* env = getenv("TLENDER_TEXGRAPH_GPU");
    if (env && env[0] == '0') return false;
    if (g_tg) return true;
    g_tg = texgraph_gpu_create(gpu, device, queue, family);
    if (!texgraph_gpu_ok(g_tg)) {
        fprintf(stderr, "[Tlender] grafo de texturas na GPU indisponível: %s\n", texgraph_gpu_error(g_tg));
        texgraph_gpu_destroy(g_tg);
        g_tg = NULL;
        return false;
    }
    texgraph_live_set_gpu(gpu_refresh, gpu_eval);
    image_set_gpu_hooks(source, sync);
    return true;
}

void texgraph_live_gpu_shutdown(void) {
    if (!g_tg) return;
    texgraph_live_set_gpu(NULL, NULL);
    image_set_gpu_hooks(NULL, NULL);
    texgraph_gpu_destroy(g_tg);
    g_tg = NULL;
}

TexGraphGpu* texgraph_live_gpu(void) { return g_tg; }

void texgraph_live_gpu_stats(TexGraphLiveGpuStats* out) {
    *out = g_st;
    TexGraphGpuStats st;
    texgraph_gpu_stats(g_tg, &st);
    out->gpu_ms = st.gpu_ms;
}

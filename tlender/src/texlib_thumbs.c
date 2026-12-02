// The library's thumbnails (texlib.h): a material (smart material, smart mask) on its preview shape (texthumb.h, a few
// tens of ms each, made in the tick's budget); alphas, brushes and textures straight from their images, texgen's
// procedurals and filters from a small evaluation. The shelf uses the asset database's thumbnails (texasset.c), made
// by the same texthumb.h.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "platform.h"
#include "scene.h"
#include "texcomp.h"
#include "texgen.h"
#include "texlib.h"
#include "texthumb.h"

#define T TEXLIB_THUMB

static uint8_t** g_thumbs; // per asset index
static bool* g_queued;
static int g_cap;
static int* g_queue;
static int g_qn, g_qcap;
static uint32_t g_serial;

uint32_t texlib_thumbs_serial(void) { return g_serial; }

static bool fit(int n) {
    if (n <= g_cap) return true;
    int c = g_cap ? g_cap : 256;
    while (c < n) c *= 2;
    uint8_t** t = realloc(g_thumbs, sizeof *t * (size_t)c);
    if (!t) return false;
    g_thumbs = t;
    bool* q = realloc(g_queued, sizeof *q * (size_t)c);
    if (!q) return false;
    g_queued = q;
    for (int i = g_cap; i < c; i++) {
        g_thumbs[i] = NULL;
        g_queued[i] = false;
    }
    g_cap = c;
    return true;
}

const uint8_t* texlib_thumbnail(int i) {
    if (i < 0 || i >= texlib_count() || !fit(texlib_count())) return NULL;
    if (g_thumbs[i]) return g_thumbs[i];
    if (!g_queued[i]) {
        if (g_qn == g_qcap) {
            int c = g_qcap ? g_qcap * 2 : 256;
            int* q = realloc(g_queue, sizeof *q * (size_t)c);
            if (!q) return NULL;
            g_queue = q;
            g_qcap = c;
        }
        g_queue[g_qn++] = i;
        g_queued[i] = true;
    }
    return NULL;
}

// A 1-channel image (row 0 the bottom) as a gray thumbnail over a dark checker.
static uint8_t* from_gray(const TexImage* im) {
    uint8_t* out = malloc((size_t)T * T * 4);
    if (!out) return NULL;
    for (int y = 0; y < T; y++)
        for (int x = 0; x < T; x++) {
            int sx = x * im->width / T, sy = (T - 1 - y) * im->height / T;
            float v = im->data[((size_t)sy * im->width + sx) * im->channels];
            v = v < 0 ? 0 : v > 1 ? 1 : v;
            float bg = (((x / 12) + (y / 12)) & 1) ? 0.16f : 0.12f;
            float c = bg + (0.92f - bg) * v;
            uint8_t* o = out + ((size_t)y * T + x) * 4;
            o[0] = o[1] = o[2] = (uint8_t)(c * 255.0f + 0.5f);
            o[3] = 255;
        }
    return out;
}

static uint8_t* from_file(const char* path) {
    int w = 0, h = 0;
    char err[128];
    uint8_t* rgba = png_read_rgba(path, &w, &h, err, sizeof err);
    if (!rgba) return NULL;
    uint8_t* out = malloc((size_t)T * T * 4);
    if (out)
        for (int y = 0; y < T; y++)
            for (int x = 0; x < T; x++) {
                const uint8_t* p = rgba + ((size_t)(y * h / T) * w + x * w / T) * 4;
                uint8_t* o = out + ((size_t)y * T + x) * 4;
                memcpy(o, p, 4);
                o[3] = 255;
            }
    free(rgba);
    return out;
}

// A material-like asset on its preview shape (texthumb.h), at once.
static uint8_t* shape_thumb(const TexAsset* a) {
    TexThumb th;
    char err[160];
    uint8_t* rgba = NULL;
    if (texthumb_begin(&th, texthumb_shape_for(a->type), 512, err, sizeof err)) {
        TexPaintData* d = texpaint_data(&th.scene);
        TexSet* t = th.set;
        if (a->type == TAT_MATERIAL) texlib_apply_material(d, t, a);
        else if (a->type == TAT_SMART_MATERIAL) texlib_apply_smart_material(d, t, a);
        else if (a->type == TAT_SMART_MASK) { // a light fill revealed by the mask over a dark one
            texsource_uniform(&t->layers[0].content[0].fill.src[TCH_BASE_COLOR], 0.30f, 0.31f, 0.33f);
            texsource_uniform(&t->layers[0].content[0].fill.src[TCH_ROUGHNESS], 0.85f, 0.85f, 0.85f);
            TexFill light;
            texfill_default(&light);
            texsource_uniform(&light.src[TCH_BASE_COLOR], 0.86f, 0.84f, 0.80f);
            int l = texset_add_fill(d, t, &light, "mask");
            if (l >= 0) texlib_apply_smart_mask(d, t, l, a);
        }
        rgba = malloc((size_t)T * T * 4);
        if (rgba && !texthumb_render(&th, T, rgba)) {
            free(rgba);
            rgba = NULL;
        }
    }
    texthumb_end(&th);
    return rgba;
}

void texlib_thumbs_free(void) {
    for (int i = 0; i < g_cap; i++) free(g_thumbs[i]);
    free(g_thumbs);
    free(g_queued);
    free(g_queue);
    g_thumbs = NULL;
    g_queued = NULL;
    g_queue = NULL;
    g_cap = g_qn = g_qcap = 0;
}

int texlib_thumbs_tick(double budget_ms) {
    double t0 = tl_time_seconds();
    for (;;) {
        if (!g_qn) return 0;
        if ((tl_time_seconds() - t0) * 1000.0 > budget_ms) return g_qn;
        int i = g_queue[--g_qn];
        const TexAsset* a = texlib_get(i);
        if (!a || i >= g_cap) continue;
        uint8_t* direct = NULL;
        if (a->type == TAT_ALPHA) {
            const TexImage* im = texlib_alpha_image(a);
            if (im) direct = from_gray(im);
        } else if (a->type == TAT_BRUSH) {
            TexBrush b;
            texbrush_default(&b);
            if (texlib_load_brush(a, &b) && b.alpha_img) direct = from_gray(b.alpha_img);
            else { // a round falloff
                TexImage disc = { 0 }; // teximage_alloc frees what it holds first
                if (teximage_alloc(&disc, 64, 64, 1)) {
                    for (int y = 0; y < 64; y++)
                        for (int x = 0; x < 64; x++) {
                            float dx = (x + .5f) / 32 - 1, dy = (y + .5f) / 32 - 1, r = sqrtf(dx * dx + dy * dy) / 0.85f;
                            float h = b.hardness > 0.99f ? 0.99f : b.hardness;
                            float v = r >= 1 ? 0 : r <= h ? 1 : 1 - (r - h) / (1 - h);
                            disc.data[y * 64 + x] = v;
                        }
                    direct = from_gray(&disc);
                    teximage_free(&disc);
                }
            }
        } else if (a->type == TAT_TEXTURE) {
            direct = from_file(a->path);
        } else if (a->type == TAT_PROCEDURAL || a->type == TAT_FILTER) {
            const TexGenDef* d = texgen_def(a->def);
            if (d && d->kind == TEXGEN_PROCEDURAL) {
                TexGenInput in;
                memset(&in, 0, sizeof in);
                in.width = in.height = T;
                in.uv_scale = 1;
                float pr[256];
                if (d->param_count <= 64) {
                    texgen_params_default(d, pr);
                    TexImage im;
                    memset(&im, 0, sizeof im);
                    char err[64];
                    if (texgen_eval(d, pr, &in, &im, err, sizeof err) && im.data) direct = from_gray(&im);
                    teximage_free(&im);
                }
            }
            if (!direct) { // a filter: a plain tile
                TexImage im = { 0 }; // teximage_alloc frees what it holds first
                if (teximage_alloc(&im, 8, 8, 1)) {
                    for (int k = 0; k < 64; k++) im.data[k] = 0.35f;
                    direct = from_gray(&im);
                    teximage_free(&im);
                }
            }
        } else { // the preview shape
            direct = shape_thumb(a);
        }
        if (direct) {
            free(g_thumbs[i]);
            g_thumbs[i] = direct;
            g_serial++;
        }
    }
}

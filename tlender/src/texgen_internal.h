// Shared by texgen.c (the table, generators and procedurals) and texgen_filters.c (the filters).
#pragma once
// texgen's row loops: the shared pool, or the calling thread's own threads (texgen_private_threads)
void tg_parallel_for(int count, void (*fn)(void* arg, int index), void* arg);
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"
#include "texgen.h"

typedef struct TgEval {
    const TexGenDef* d;
    int impl;          // TgImpl
    const float* p;    // 4 floats per parameter
    const TexGenInput* in;
    uint32_t seed;
    int W, H;
    const TexImage* map[MESHMAP_COUNT]; // NULL where the input lacks it
    TexImage* out;
} TgEval;

#define TGF(e, i) ((e)->p[(i) * 4])
#define TGI(e, i) ((int)floorf((e)->p[(i) * 4] + 0.5f))
#define TGB(e, i) ((e)->p[(i) * 4] >= 0.5f)

// Bilinear sample of a map at uv (pixel centers at (i + 0.5) / size), clamped; ch values written.
void tg_map_sample(const TexImage* im, float u, float v, float* out);

// The filters (texgen_filters.c), whole images: false with err.
bool tg_filter_eval(TgEval* e, char* err, size_t err_cap);

// Implementations of the filters (TGF_*), in the table's order after the generators and procedurals
#include "kernel/texgen_impl.h"

// Box blur of a whole image, wrapping at the edges (tileable textures): 3 passes approximate a gaussian of sigma.
void tg_blur_image(float* data, int W, int H, int ch, float sigma);

// For the GPU evaluator (texgraph_gpu.c): a kernel's implementation number (TG_*; the filters TG_FILTER_BASE + TGF_*),
// -1 unknown; the Curves filter's table (TG_CURVE_LUT values over 0..1) from its parameters (4 floats each).
int texgen_impl(const TexGenDef* d);
void tg_curves_table(const float* params, float* lut);

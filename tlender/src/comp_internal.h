// Inside the compositor (compositor.c and the node implementations comp_*.c): values, domains and helpers.
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "comp_nodes.h"
#include "compositor.h"

typedef enum CompKind { CV_FLOAT = 1, CV_VECTOR = 2, CV_COLOR = 3 } CompKind;

// Pixels shared by several values (a pass-through output shares its input's): reference counted.
typedef struct CompBuf {
    volatile long refs;
    size_t floats;
    float* data;
} CompBuf;

// A socket value: a single value, or an image with its domain. The domain's transformation maps the image's
// centered pixel space (the image's center at the origin, one unit per pixel) to the virtual compositing space,
// x' = xf[0] x + xf[1] y + xf[2], y' = xf[3] x + xf[4] y + xf[5].
typedef struct CompVal {
    uint8_t kind;  // CompKind
    bool image;
    float v[4];    // single value (Float: v[0]; Vector: xyz + w; Color: rgba)
    int w, h;
    CompBuf* buf;  // w * h * (1 or 4) floats, row 0 at the bottom
    float xf[6];
    uint8_t interp, ext_x, ext_y; // how a realization samples it (CMP_INTERP_*, CMP_EXT_*)
} CompVal;

static inline int cv_channels(int kind) { return kind == CV_FLOAT ? 1 : 4; }
static inline float* cv_data(const CompVal* v) { return v->buf ? v->buf->data : NULL; }
static inline bool xf_is_identity(const float* xf, float eps) {
    return fabsf(xf[0] - 1) <= eps && fabsf(xf[1]) <= eps && fabsf(xf[2]) <= eps && fabsf(xf[3]) <= eps &&
           fabsf(xf[4] - 1) <= eps && fabsf(xf[5]) <= eps;
}
static inline void xf_identity(float* xf) {
    xf[0] = xf[4] = 1;
    xf[1] = xf[2] = xf[3] = xf[5] = 0;
}

typedef struct CompCtx {
    Compositor* c;
    const CompInput* in;
    const NodeTree* t;
    int render_w, render_h;
    char* err;
    size_t err_cap;
    bool failed;
} CompCtx;

bool comp_cancelled(const CompCtx* x);
void comp_fail(CompCtx* x, const char* msg); // out of memory and such (keeps the first message)

// Values
void cv_single(CompVal* v, int kind, float a, float b, float c, float d);
bool cv_alloc(CompCtx* x, CompVal* v, int kind, int w, int h, const float* xf); // an uninitialized image (xf NULL: identity)
bool cv_alloc_like(CompCtx* x, CompVal* v, int kind, const CompVal* domain);
void cv_release(CompVal* v);
void cv_share(CompVal* dst, const CompVal* src); // dst references src's pixels
// Converts a value to a kind with Blender's implicit conversions (color -> float: luminance; float -> color: gray,
// alpha 1; vector <-> color: xyz / rgb).
bool cv_convert(CompCtx* x, const CompVal* src, int kind, CompVal* dst);
// The value at a pixel as 4 floats (single values everywhere).
static inline void cv_get(const CompVal* v, int px, float out[4]) {
    if (!v->image) {
        out[0] = v->v[0], out[1] = v->v[1], out[2] = v->v[2], out[3] = v->v[3];
        return;
    }
    const float* d = v->buf->data;
    if (v->kind == CV_FLOAT) {
        out[0] = out[1] = out[2] = d[px];
        out[3] = 1.0f;
    } else {
        d += (size_t)px * 4;
        out[0] = d[0], out[1] = d[1], out[2] = d[2], out[3] = d[3];
    }
}
// Texel load with Blender's boundary rules: zero outside, or clamped (extended).
void cv_load_zero(const CompVal* v, int x, int y, float out[4]);
void cv_load_extended(const CompVal* v, int x, int y, float out[4]);
// Blender's Result::sample at normalized coordinates (texel space / size), with an interpolation and extensions.
void cv_sample(const CompVal* v, float u, float w, int interp, int ext_x, int ext_y, float out[4]);
static inline void cv_sample_bilinear_extended(const CompVal* v, float u, float w, float out[4]) {
    cv_sample(v, u, w, CMP_INTERP_BILINEAR, CMP_EXT_EXTEND, CMP_EXT_EXTEND, out);
}
static inline void cv_sample_bilinear_zero(const CompVal* v, float u, float w, float out[4]) {
    cv_sample(v, u, w, CMP_INTERP_BILINEAR, CMP_EXT_CLIP, CMP_EXT_CLIP, out);
}

// Realizes an image onto a target domain (size and transformation): Blender's RealizeOnDomainOperation. dst gets
// the target's size and transformation; single values are copied.
bool cv_realize(CompCtx* x, const CompVal* src, int w, int h, const float* xf, CompVal* dst);
// Realizes the rotation and scale of an image's transformation, keeping the translation (the domain of nodes that
// need an axis-aligned grid: filters).
bool cv_realize_rotation_scale(CompCtx* x, const CompVal* src, CompVal* dst);

// Runs fn(arg, y0, y1) over the rows [0, h) in chunks, on the thread pool.
void comp_parallel_rows(int h, void (*fn)(void* arg, int y0, int y1), void* arg);

// --- Node implementations: each returns false on failure (comp_fail set) -------------------------------------------
// in: the input values, converted to the sockets' kinds (unlinked inputs: their single values; images not realized);
// out: the outputs to fill (kinds set by the caller).
typedef bool (*CompExecFn)(CompCtx* x, const Node* n, CompVal* in, CompVal* out);
bool comp_exec_pixel(CompCtx* x, const Node* n, CompVal* in, CompVal* out);      // compositor.c: pixel-wise nodes
bool comp_is_pixel_node(int type);
bool comp_exec_filter(CompCtx* x, const Node* n, CompVal* in, CompVal* out);     // comp_filter.c
bool comp_exec_glare(CompCtx* x, const Node* n, CompVal* in, CompVal* out);      // comp_glare.c
bool comp_exec_defocus(CompCtx* x, const Node* n, CompVal* in, CompVal* out);    // comp_defocus.c
bool comp_exec_transform(CompCtx* x, const Node* n, CompVal* in, CompVal* out);  // comp_transform.c
bool comp_exec_matte(CompCtx* x, const Node* n, CompVal* in, CompVal* out);      // comp_matte.c
bool comp_exec_tracking(CompCtx* x, const Node* n, CompVal* in, CompVal* out);   // comp_tracking.c

// Blurs a 1 or 4 channel image (in place in the value's buffer) with Blender's symmetric separable blur of a filter
// kernel (blur type value) of radius rx / ry pixels, extended boundaries.
bool comp_blur_separable(CompCtx* x, CompVal* v, float rx, float ry, int blur_type);
// Blender's recursive Gaussian (Fast Gaussian): direct below sigma 3, Deriche above.
bool comp_blur_recursive(CompCtx* x, CompVal* v, float rx, float ry);
// Menu value of an input socket (in[i][0] of the node, as an int).
static inline int cmp_menu(const Node* n, int i) { return (int)lrintf(n->in[i][0]); }
static inline bool cmp_bool(const Node* n, int i) { return n->in[i][0] != 0.0f; }

// RGB <-> HSV as Blender's rgb_to_hsv_v / hsv_to_rgb_v.
void comp_rgb_to_hsv(const float* rgb, float* hsv);
void comp_hsv_to_rgb(const float* hsv, float* rgb);

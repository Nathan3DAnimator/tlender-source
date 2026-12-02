// Mask rasterization (mask.h): each spline is flattened, offset by its feather and rasterized into a buffer of its own
// bounding box: the fill by exact area coverage (the signed-area accumulation of font rasterizers: anti-aliased edges
// without supersampling), the feather band as triangles whose value goes from 1 at the inner edge to 0 at the outer
// one, shaped by the layer's falloff. The splines of a layer are rasterized in parallel and combined (Union: max;
// Holes: even-odd), then the layers blend like Blender's BKE_maskrasterize (alpha, invert, the blend modes).
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mask.h"
#include "platform.h"

void mask_raster_options_default(MaskRasterOptions* o, int w, int h, float frame) {
    memset(o, 0, sizeof *o);
    o->width = w, o->height = h, o->frame = frame;
    o->feather = true;
    o->samples = 16;
    o->shutter = 0.5f;
    o->only_layer = -1;
}

static float falloff(int type, float t) {
    if (t <= 0.0f) return 0.0f;
    if (t >= 1.0f) return 1.0f;
    switch (type) {
    case MASK_FALLOFF_SMOOTH: return t * t * (3.0f - 2.0f * t);
    case MASK_FALLOFF_SPHERE: return sqrtf(2.0f * t - t * t);
    case MASK_FALLOFF_ROOT: return sqrtf(t);
    case MASK_FALLOFF_SHARP: return t * t;
    case MASK_FALLOFF_CONSTANT: return 1.0f;
    case MASK_FALLOFF_INVSQUARE: return t * (2.0f - t);
    default: return t;
    }
}

// --- A spline's buffer: its bounding box in output pixels ---------------------------------------------------------------

typedef struct SBuf {
    int x0, y0, w, h; // box in output pixels
    float* v;         // w * h
} SBuf;

// Exact coverage accumulation (font-rs's draw_line), into acc (w + 2 per row), coordinates relative to the box. The
// segment must lie within [0, w] in x (acc_line splits it): a part left of the box is the vertical line x = 0 (it
// covers column 0 fully), a part right of it the line x = w (the spare column, never read).
static void acc_seg(float* acc, int w, int h, float x0, float y0, float x1, float y1) {
    if (y0 == y1) return;
    float dir = 1.0f;
    if (y0 > y1) {
        float t = x0;
        x0 = x1, x1 = t;
        t = y0;
        y0 = y1, y1 = t;
        dir = -1.0f;
    }
    float dxdy = (x1 - x0) / (y1 - y0);
    float ystart = y0 < 0 ? 0.0f : y0;
    float x = x0 + (ystart - y0) * dxdy;
    int ys = (int)floorf(ystart);
    int ye = (int)ceilf(y1);
    if (ye > h) ye = h;
    int stride = w + 2;
    for (int y = ys; y < ye; y++) {
        float ya = (float)y > ystart ? (float)y : ystart;
        float yb = (float)(y + 1) < y1 ? (float)(y + 1) : y1;
        float dy = yb - ya;
        if (dy <= 0) continue;
        float xnext = x + dxdy * dy;
        float d = dy * dir;
        float xa = x < xnext ? x : xnext, xb = x < xnext ? xnext : x;
        // clamp into [0, w] (coverage left of the box accumulates at column 0, right of it in the spare column)
        if (xa < 0) xa = 0;
        if (xb < 0) xb = 0;
        if (xa > (float)w) xa = (float)w;
        if (xb > (float)w) xb = (float)w;
        float* row = acc + (size_t)y * stride;
        float x0f = floorf(xa);
        int x0i = (int)x0f;
        float x1c = ceilf(xb);
        int x1i = (int)x1c;
        if (x1i <= x0i + 1) {
            float xmf = 0.5f * (xa + xb) - x0f;
            row[x0i] += d - d * xmf;
            row[x0i + 1] += d * xmf;
        } else {
            float s = 1.0f / (xb - xa);
            float x0frac = xa - x0f;
            float a0 = 0.5f * s * (1.0f - x0frac) * (1.0f - x0frac);
            float x1frac = xb - x1c + 1.0f;
            float am = 0.5f * s * x1frac * x1frac;
            row[x0i] += d * a0;
            if (x1i == x0i + 2) {
                row[x0i + 1] += d * (1.0f - a0 - am);
            } else {
                float a1 = s * (1.5f - x0frac);
                row[x0i + 1] += d * (a1 - a0);
                for (int xi = x0i + 2; xi < x1i - 1; xi++) row[xi] += d * s;
                float a2 = a1 + (float)(x1i - x0i - 3) * s;
                row[x1i - 1] += d * (1.0f - a2 - am);
            }
            row[x1i] += d * am;
        }
        x = xnext;
    }
}

static inline float clamp_x(float x, int w) { return x < 0 ? 0.0f : x > (float)w ? (float)w : x; }

// An edge, split where it crosses x = 0 and x = w so each piece lies on one side of them: clamping x of an edge that
// crosses a side within a row would spread the outside part's coverage over the border column (A4, 2026-11-25).
static void acc_line(float* acc, int w, int h, float x0, float y0, float x1, float y1) {
    if (y0 == y1) return;
    float fw = (float)w;
    if (x0 >= 0 && x1 >= 0 && x0 <= fw && x1 <= fw) { // the common case: inside the box
        acc_seg(acc, w, h, x0, y0, x1, y1);
        return;
    }
    float dx = x1 - x0, dy = y1 - y0, ts[4];
    int nt = 0;
    ts[nt++] = 0.0f;
    if (dx != 0.0f) {
        float ta = (0.0f - x0) / dx, tb = (fw - x0) / dx;
        if (ta > tb) { float t = ta; ta = tb, tb = t; }
        if (ta > 0.0f && ta < 1.0f) ts[nt++] = ta;
        if (tb > 0.0f && tb < 1.0f) ts[nt++] = tb;
    }
    ts[nt++] = 1.0f;
    float px = x0, py = y0;
    for (int i = 1; i < nt; i++) {
        bool last = i == nt - 1;
        float qx = last ? x1 : x0 + dx * ts[i], qy = last ? y1 : y0 + dy * ts[i];
        acc_seg(acc, w, h, clamp_x(px, w), py, clamp_x(qx, w), qy);
        px = qx, py = qy;
    }
}

// Fills polygon pts (n points, box coordinates) into v by area coverage (nonzero, clamped to 1): max into v.
static void fill_polygon(SBuf* b, const float* pts, int n) {
    int stride = b->w + 2;
    float* acc = calloc((size_t)stride * b->h, sizeof(float));
    if (!acc) return;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        acc_line(acc, b->w, b->h, pts[i * 2], pts[i * 2 + 1], pts[j * 2], pts[j * 2 + 1]);
    }
    for (int y = 0; y < b->h; y++) {
        float a = 0.0f;
        const float* row = acc + (size_t)y * stride;
        float* o = b->v + (size_t)y * b->w;
        for (int x = 0; x < b->w; x++) {
            a += row[x];
            float c = fabsf(a);
            if (c > 1.0f) c = 1.0f;
            if (c > o[x]) o[x] = c;
        }
    }
    free(acc);
}

// A triangle with values at its corners (box coordinates), sampled at pixel centers, max into v; values shaped by f.
static void tri_raster(SBuf* b, const float* a, const float* c1, const float* c2, float va, float v1, float v2, int ftype) {
    float minx = fminf(a[0], fminf(c1[0], c2[0])), maxx = fmaxf(a[0], fmaxf(c1[0], c2[0]));
    float miny = fminf(a[1], fminf(c1[1], c2[1])), maxy = fmaxf(a[1], fmaxf(c1[1], c2[1]));
    int x0 = (int)floorf(minx - 0.5f), x1 = (int)ceilf(maxx - 0.5f);
    int y0 = (int)floorf(miny - 0.5f), y1 = (int)ceilf(maxy - 0.5f);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > b->w - 1) x1 = b->w - 1;
    if (y1 > b->h - 1) y1 = b->h - 1;
    float den = (c1[1] - c2[1]) * (a[0] - c2[0]) + (c2[0] - c1[0]) * (a[1] - c2[1]);
    if (fabsf(den) < 1e-12f) return;
    float id = 1.0f / den;
    const float eps = -1e-5f;
    for (int y = y0; y <= y1; y++) {
        float py = (float)y + 0.5f;
        float* row = b->v + (size_t)y * b->w;
        for (int x = x0; x <= x1; x++) {
            float px = (float)x + 0.5f;
            float l0 = ((c1[1] - c2[1]) * (px - c2[0]) + (c2[0] - c1[0]) * (py - c2[1])) * id;
            float l1 = ((c2[1] - a[1]) * (px - c2[0]) + (a[0] - c2[0]) * (py - c2[1])) * id;
            float l2 = 1.0f - l0 - l1;
            if (l0 < eps || l1 < eps || l2 < eps) continue;
            float t = l0 * va + l1 * v1 + l2 * v2;
            float v = falloff(ftype, t);
            if (v > row[x]) row[x] = v;
        }
    }
}

typedef struct SplineJob {
    const Mask* m;
    const MaskLayer* l;
    float frame;
    int ow, oh;
    float sx, sy;  // clip pixels -> output pixels
    bool feather;
    SBuf* bufs;    // per spline
} SplineJob;

static void spline_raster(void* arg, int si) {
    SplineJob* j = arg;
    const MaskSpline* sp = &j->l->splines[si];
    SBuf* b = &j->bufs[si];
    memset(b, 0, sizeof *b);
    if (sp->point_count < 1) return;
    float* xy = NULL;
    float* fe = NULL;
    float tol = 0.02f / fmaxf(j->sx, j->sy); // the chords cut the curve: area lost ~ tol * perimeter
    int n = mask_spline_flatten(j->m, j->l, sp, j->frame, tol, &xy, &fe);
    if (n <= 0) return;
    bool closed = sp->cyclic && n >= 3;
    bool filled = closed && sp->fill;
    float px1 = 1.0f / fmaxf(j->sx, j->sy); // one output pixel in clip pixels
    float stroke = sp->stroke * mask_feather_scale(j->m);
    // to output pixels later; offsets in clip pixels now
    // normals per vertex (averaged, miter limited) and the outward orientation
    float area = 0.0f;
    for (int i = 0; i < n; i++) {
        int k = (i + 1) % n;
        area += xy[i * 2] * xy[k * 2 + 1] - xy[k * 2] * xy[i * 2 + 1];
    }
    float orient = area >= 0.0f ? 1.0f : -1.0f; // CCW (y up): the right of the direction is outside
    float* nrm = malloc(sizeof(float) * 2 * (size_t)n);
    float* inner = malloc(sizeof(float) * 2 * (size_t)n);
    float* outer = malloc(sizeof(float) * 2 * (size_t)n);
    float* inner2 = malloc(sizeof(float) * 2 * (size_t)n); // open strokes: the other side
    float* outer2 = malloc(sizeof(float) * 2 * (size_t)n);
    if (!nrm || !inner || !outer || !inner2 || !outer2) goto done;
    bool loop = closed; // closed outlines (filled or not) wrap
    for (int i = 0; i < n; i++) {
        int ip = loop ? (i - 1 + n) % n : (i > 0 ? i - 1 : i);
        int in = loop ? (i + 1) % n : (i < n - 1 ? i + 1 : i);
        float e0x = xy[i * 2] - xy[ip * 2], e0y = xy[i * 2 + 1] - xy[ip * 2 + 1];
        float e1x = xy[in * 2] - xy[i * 2], e1y = xy[in * 2 + 1] - xy[i * 2 + 1];
        float l0 = sqrtf(e0x * e0x + e0y * e0y), l1 = sqrtf(e1x * e1x + e1y * e1y);
        float n0x = 0, n0y = 0, n1x = 0, n1y = 0;
        if (l0 > 1e-9f) n0x = e0y / l0 * orient, n0y = -e0x / l0 * orient;
        if (l1 > 1e-9f) n1x = e1y / l1 * orient, n1y = -e1x / l1 * orient;
        if (l0 <= 1e-9f) n0x = n1x, n0y = n1y;
        if (l1 <= 1e-9f) n1x = n0x, n1y = n0y;
        float ax = n0x + n1x, ay = n0y + n1y, al = sqrtf(ax * ax + ay * ay);
        if (al < 1e-9f) ax = n1x, ay = n1y, al = 1.0f;
        ax /= al, ay /= al;
        float c = ax * n1x + ay * n1y; // miter: 1 / cos(half angle), limited to 2
        float miter = c > 0.5f ? 1.0f / c : 2.0f;
        nrm[i * 2] = ax * miter, nrm[i * 2 + 1] = ay * miter;
    }
    for (int i = 0; i < n; i++) {
        float f = j->feather ? fe[i] : 0.0f;
        float x = xy[i * 2], y = xy[i * 2 + 1], nx = nrm[i * 2], ny = nrm[i * 2 + 1];
        if (filled) {
            float fi = f < 0 ? f : 0, fo = f > 0 ? f : 0;
            inner[i * 2] = x + nx * fi, inner[i * 2 + 1] = y + ny * fi;
            outer[i * 2] = x + nx * fo, outer[i * 2 + 1] = y + ny * fo;
        } else { // a stroke: the core half width, then the feather (at least a pixel: anti-aliasing) on both sides
            float core = fmaxf(stroke, 0.0f), soft = fmaxf(fabsf(f), px1);
            inner[i * 2] = x + nx * core, inner[i * 2 + 1] = y + ny * core;
            outer[i * 2] = x + nx * (core + soft), outer[i * 2 + 1] = y + ny * (core + soft);
            inner2[i * 2] = x - nx * core, inner2[i * 2 + 1] = y - ny * core;
            outer2[i * 2] = x - nx * (core + soft), outer2[i * 2 + 1] = y - ny * (core + soft);
        }
    }
    // to output pixels, and the box
    float bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f;
    float* arrs[4] = { inner, outer, inner2, outer2 };
    int narr = filled ? 2 : 4;
    for (int a = 0; a < narr; a++)
        for (int i = 0; i < n; i++) {
            float* p = arrs[a] + i * 2;
            p[0] *= j->sx, p[1] *= j->sy;
            bx0 = fminf(bx0, p[0]), by0 = fminf(by0, p[1]), bx1 = fmaxf(bx1, p[0]), by1 = fmaxf(by1, p[1]);
        }
    int ix0 = (int)floorf(bx0) - 1, iy0 = (int)floorf(by0) - 1, ix1 = (int)ceilf(bx1) + 1, iy1 = (int)ceilf(by1) + 1;
    if (ix0 < 0) ix0 = 0;
    if (iy0 < 0) iy0 = 0;
    if (ix1 > j->ow) ix1 = j->ow;
    if (iy1 > j->oh) iy1 = j->oh;
    if (ix1 <= ix0 || iy1 <= iy0) goto done;
    b->x0 = ix0, b->y0 = iy0, b->w = ix1 - ix0, b->h = iy1 - iy0;
    b->v = calloc((size_t)b->w * b->h, sizeof(float));
    if (!b->v) {
        b->w = b->h = 0;
        goto done;
    }
    for (int a = 0; a < narr; a++)
        for (int i = 0; i < n; i++) arrs[a][i * 2] -= (float)ix0, arrs[a][i * 2 + 1] -= (float)iy0;
    int ft = j->l->falloff;
    if (filled) {
        fill_polygon(b, inner, n);
        for (int i = 0; i < n; i++) {
            int k = (i + 1) % n;
            const float *i0 = inner + i * 2, *i1 = inner + k * 2, *o0 = outer + i * 2, *o1 = outer + k * 2;
            if (fabsf(o0[0] - i0[0]) + fabsf(o0[1] - i0[1]) + fabsf(o1[0] - i1[0]) + fabsf(o1[1] - i1[1]) < 1e-6f) continue;
            tri_raster(b, i0, o0, o1, 1, 0, 0, ft);
            tri_raster(b, i0, o1, i1, 1, 0, 1, ft);
        }
    } else {
        int segs = loop ? n : n - 1;
        for (int i = 0; i < segs; i++) {
            int k = (i + 1) % n;
            const float *a0 = inner + i * 2, *a1 = inner + k * 2, *b0 = inner2 + i * 2, *b1 = inner2 + k * 2;
            const float *o0 = outer + i * 2, *o1 = outer + k * 2, *q0 = outer2 + i * 2, *q1 = outer2 + k * 2;
            // core (value 1), then both feather bands
            tri_raster(b, a0, b0, b1, 1, 1, 1, ft);
            tri_raster(b, a0, b1, a1, 1, 1, 1, ft);
            tri_raster(b, a0, o0, o1, 1, 0, 0, ft);
            tri_raster(b, a0, o1, a1, 1, 0, 1, ft);
            tri_raster(b, b0, q0, q1, 1, 0, 0, ft);
            tri_raster(b, b0, q1, b1, 1, 0, 1, ft);
        }
        if (n == 1) { // a lone point: a dot of the stroke's size
            float r = (fmaxf(stroke, 0.0f) + fmaxf(fabsf(j->feather ? fe[0] : 0.0f), px1)) * j->sx;
            float c[2] = { xy[0] * j->sx - (float)ix0, xy[1] * j->sy - (float)iy0 };
            for (int y = 0; y < b->h; y++)
                for (int x = 0; x < b->w; x++) {
                    float d = sqrtf(((float)x + 0.5f - c[0]) * ((float)x + 0.5f - c[0]) +
                                    ((float)y + 0.5f - c[1]) * ((float)y + 0.5f - c[1]));
                    float v = falloff(ft, 1.0f - d / fmaxf(r, 1e-6f));
                    if (v > b->v[(size_t)y * b->w + x]) b->v[(size_t)y * b->w + x] = v;
                }
        }
    }
done:
    free(nrm), free(inner), free(outer), free(inner2), free(outer2);
    free(xy), free(fe);
}

static bool layer_raster(const Mask* m, const MaskLayer* l, float frame, int w, int h, bool feather, float* out) {
    memset(out, 0, sizeof(float) * (size_t)w * h);
    if (l->kind == MASK_LAYER_MATTE) {
        int mw = 0, mh = 0;
        uint16_t* a = mask_matte_get16(l, (int)lrintf(frame), &mw, &mh); // 8 or 16 bits (the key's continuous alpha)
        if (!a) return true;
        // bilinear onto the output (pixel centers)
        for (int y = 0; y < h; y++) {
            float sy = ((float)y + 0.5f) * (float)mh / (float)h - 0.5f;
            int y0 = (int)floorf(sy);
            float fy = sy - (float)y0;
            int ya = y0 < 0 ? 0 : (y0 >= mh ? mh - 1 : y0), yb = y0 + 1 < 0 ? 0 : (y0 + 1 >= mh ? mh - 1 : y0 + 1);
            for (int x = 0; x < w; x++) {
                float sx = ((float)x + 0.5f) * (float)mw / (float)w - 0.5f;
                int x0 = (int)floorf(sx);
                float fx = sx - (float)x0;
                int xa = x0 < 0 ? 0 : (x0 >= mw ? mw - 1 : x0), xb = x0 + 1 < 0 ? 0 : (x0 + 1 >= mw ? mw - 1 : x0 + 1);
                float v00 = a[(size_t)ya * mw + xa], v10 = a[(size_t)ya * mw + xb], v01 = a[(size_t)yb * mw + xa],
                      v11 = a[(size_t)yb * mw + xb];
                float v = (v00 * (1 - fx) + v10 * fx) * (1 - fy) + (v01 * (1 - fx) + v11 * fx) * fy;
                out[(size_t)y * w + x] = v / 65535.0f;
            }
        }
        free(a);
        return true;
    }
    if (l->spline_count == 0) return true;
    SplineJob j;
    j.m = m, j.l = l, j.frame = frame, j.ow = w, j.oh = h, j.feather = feather;
    float pw = m->width > 0 ? (float)m->width : (float)w, ph = m->height > 0 ? (float)m->height : (float)h;
    j.sx = (float)w / pw, j.sy = (float)h / ph;
    j.bufs = calloc((size_t)l->spline_count, sizeof *j.bufs);
    if (!j.bufs) return false;
    if (l->spline_count == 1) spline_raster(&j, 0);
    else tl_parallel_for(l->spline_count, spline_raster, &j);
    for (int s = 0; s < l->spline_count; s++) {
        SBuf* b = &j.bufs[s];
        if (!b->v) continue;
        for (int y = 0; y < b->h; y++) {
            const float* src = b->v + (size_t)y * b->w;
            float* dst = out + (size_t)(y + b->y0) * w + b->x0;
            if (l->holes)
                for (int x = 0; x < b->w; x++) dst[x] = dst[x] + src[x] - 2.0f * dst[x] * src[x]; // soft even-odd
            else
                for (int x = 0; x < b->w; x++) dst[x] = src[x] > dst[x] ? src[x] : dst[x];
        }
        free(b->v);
    }
    free(j.bufs);
    return true;
}

bool mask_rasterize_layer(const Mask* m, int layer, float frame, int w, int h, bool feather, float* out) {
    if (layer < 0 || layer >= m->layer_count || w <= 0 || h <= 0) return false;
    return layer_raster(m, &m->layers[layer], frame, w, h, feather, out);
}

static bool raster_frame(const Mask* m, const MaskRasterOptions* o, float frame, float* out, float* tmp) {
    size_t np = (size_t)o->width * o->height;
    memset(out, 0, sizeof(float) * np);
    for (int li = 0; li < m->layer_count; li++) {
        const MaskLayer* l = &m->layers[li];
        if (o->only_layer >= 0 && li != o->only_layer) continue;
        if (o->only_layer < 0 && (o->render ? l->hide_render : l->hide)) continue;
        if (!layer_raster(m, l, frame, o->width, o->height, o->feather, tmp)) return false;
        if (o->only_layer >= 0) {
            memcpy(out, tmp, sizeof(float) * np);
            continue;
        }
        float a = l->alpha;
        bool inv = l->invert;
        int blend = l->blend;
        for (size_t p = 0; p < np; p++) {
            float lv = tmp[p];
            if (inv) lv = 1.0f - lv;
            float v = out[p];
            if (blend == MASK_BLEND_REPLACE) {
                v = v * (1.0f - a) + lv * a;
            } else {
                lv *= a;
                switch (blend) {
                case MASK_BLEND_MERGE_ADD: v += lv * (1.0f - v); break;
                case MASK_BLEND_MERGE_SUBTRACT: v -= lv * v; break;
                case MASK_BLEND_ADD: v += lv; break;
                case MASK_BLEND_SUBTRACT: v -= lv; break;
                case MASK_BLEND_LIGHTEN: v = v > lv ? v : lv; break;
                case MASK_BLEND_DARKEN: v = v < lv ? v : lv; break;
                case MASK_BLEND_MUL: v *= lv; break;
                case MASK_BLEND_DIFFERENCE: v = fabsf(v - lv); break;
                default: v += lv * (1.0f - v); break;
                }
            }
            out[p] = v;
        }
    }
    for (size_t p = 0; p < np; p++) out[p] = out[p] < 0.0f ? 0.0f : (out[p] > 1.0f ? 1.0f : out[p]);
    return true;
}

bool mask_rasterize(const Mask* m, const MaskRasterOptions* o, float* out) {
    if (!m || !o || o->width <= 0 || o->height <= 0 || !out) return false;
    size_t np = (size_t)o->width * o->height;
    float* tmp = malloc(sizeof(float) * np);
    if (!tmp) return false;
    bool ok;
    int ns = o->samples < 2 ? 2 : (o->samples > 64 ? 64 : o->samples);
    if (!o->motion_blur || o->shutter <= 0.0f) {
        ok = raster_frame(m, o, o->frame, out, tmp);
    } else {
        float* one = malloc(sizeof(float) * np);
        ok = one != NULL;
        if (ok) memset(out, 0, sizeof(float) * np);
        for (int s = 0; ok && s < ns; s++) {
            float f = o->frame + o->shutter * ((float)s / (float)(ns - 1) - 0.5f);
            ok = raster_frame(m, o, f, one, tmp);
            for (size_t p = 0; ok && p < np; p++) out[p] += one[p];
        }
        if (ok)
            for (size_t p = 0; p < np; p++) out[p] /= (float)ns;
        free(one);
    }
    free(tmp);
    return ok;
}

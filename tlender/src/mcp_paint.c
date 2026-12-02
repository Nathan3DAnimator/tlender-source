// The pure part of mcp_paint.h (MCP fase 2, F9): the paint calls by UV circles and by 3D spheres, the decals (an image
// sent inline or a text rasterized here, projected on the surface) and the numbers of a set's composite.
#include "mcp_paint.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "io_gltf_internal.h"
#include "mcp_tool_util.h"
#include "mesh.h"
#include "platform.h"
#include "text3d.h"

#define TK_BASE_T const uint32_t*
#define TK_WORD(base, i) ((base)[i])
#define TK_SAMPLE(plane, x, y, tile) tk4(0.0f, 0.0f, 0.0f, 0.0f)
#define TK_OP(i) 0u
#include "kernel/texpaint_kernel.h"

// --- Paint ------------------------------------------------------------------------------------------------------------

// A block some dab may reach: its dabs and the call's opacity of its texels.
typedef struct PaintBlock {
    int tile, bx, by;
    uint32_t first, count; // its dabs in PaintJob.list
    uint32_t texels;       // with opacity above zero
    float* alpha;
} PaintBlock;

typedef struct PaintJob {
    int width, height;
    const TexPosMap* pm;    // NULL: by UV
    const float* uv;        // by UV: the centers
    const vec3 *pts, *nrm;  // surface: the centers and their normals (nrm may be NULL)
    const McpPaintBrush* b;
    const McpPaintValues* v;
    PaintBlock* blocks;
    int nblocks;
    uint32_t* list;
    uint8_t* hit;           // per dab: met a texel (only ever set to 1)
    TexPlane* target[TCH_COUNT];
    bool mask;
    const McpDecal* decal;   // NULL: dabs
    vec3 right, up, out_n;   // the decal's frame: the image's right and top, and out of the surface
    float depth;
} PaintJob;

// The decal's image at (s from the left, tt from the top), 0..1: bilinear over the premultiplied texels (no dark or
// colored fringe from the clear ones), clamped at the edges. out: straight color and alpha, 0..1.
static void raster_sample(const McpRaster* r, float s, float tt, float out[4]) {
    float x = s * r->w - 0.5f, y = tt * r->h - 0.5f;
    x = x < 0.0f ? 0.0f : x > (float)(r->w - 1) ? (float)(r->w - 1) : x;
    y = y < 0.0f ? 0.0f : y > (float)(r->h - 1) ? (float)(r->h - 1) : y;
    int x0 = (int)x, y0 = (int)y, x1 = x0 + 1 < r->w ? x0 + 1 : x0, y1 = y0 + 1 < r->h ? y0 + 1 : y0;
    float fx = x - x0, fy = y - y0;
    const int at[4][2] = { { x0, y0 }, { x1, y0 }, { x0, y1 }, { x1, y1 } };
    const float w[4] = { (1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy };
    float sum[4] = { 0 };
    for (int k = 0; k < 4; k++) {
        const uint8_t* p = r->rgba + ((size_t)at[k][1] * r->w + at[k][0]) * 4;
        float a = w[k] * (p[3] / 255.0f);
        for (int q = 0; q < 3; q++) sum[q] += a * (p[q] / 255.0f);
        sum[3] += a;
    }
    for (int q = 0; q < 3; q++) out[q] = sum[3] > 1e-8f ? fminf(sum[q] / sum[3], 1.0f) : 0.0f;
    out[3] = fminf(sum[3], 1.0f);
}

// What the decal has at a texel of the position map; false outside its box or on a face turned away.
static bool decal_at(const PaintJob* j, const TexPosBlock* pb, int i, float out[4]) {
    uint32_t tri;
    float b1, b2;
    if (!pb || !texpos_texel(pb, i, &tri, &b1, &b2)) return false;
    const McpDecal* d = j->decal;
    vec3 o = v3_sub(texgeom_tri_point(j->pm->mesh, tri, b1, b2), d->center);
    float x = v3_dot(o, j->right) / d->width, y = v3_dot(o, j->up) / d->height;
    if (!(fabsf(x) <= 0.5f && fabsf(y) <= 0.5f && fabsf(v3_dot(o, j->out_n)) <= j->depth)) return false;
    if (!(v3_dot(texgeom_tri_face_normal(j->pm->mesh, tri), j->out_n) >= d->min_facing)) return false;
    raster_sample(d->img, d->mirror_x ? 0.5f - x : 0.5f + x, 0.5f - y, out);
    return true;
}

// The dab can reach a texel of block (tile, bx, by).
static bool dab_reaches(const PaintJob* j, int tile, int bx, int by, uint32_t d) {
    float r = j->b->radius;
    if (!j->pm) {
        float u = j->uv[2 * d] * j->width, v = j->uv[2 * d + 1] * j->height, rx = r * j->width, ry = r * j->height;
        return tile == 0 && u + rx >= bx * TEX_BLOCK && u - rx <= (bx + 1) * TEX_BLOCK && v + ry >= by * TEX_BLOCK &&
               v - ry <= (by + 1) * TEX_BLOCK;
    }
    const TexPosBlock* pb = j->pm->blocks[(tile * j->pm->bh + by) * j->pm->bw + bx];
    if (!pb) return false;
    if (j->decal) { // the bounds of the decal's box against the block's
        const McpDecal* dc = j->decal;
        const float mid[3] = { dc->center.x, dc->center.y, dc->center.z };
        const float a[3] = { j->right.x, j->right.y, j->right.z }, u[3] = { j->up.x, j->up.y, j->up.z },
                    nn[3] = { j->out_n.x, j->out_n.y, j->out_n.z };
        for (int k = 0; k < 3; k++) {
            float e = fabsf(a[k]) * dc->width * 0.5f + fabsf(u[k]) * dc->height * 0.5f + fabsf(nn[k]) * j->depth;
            if (pb->bmin[k] > mid[k] + e || pb->bmax[k] < mid[k] - e) return false;
        }
        return true;
    }
    const float c[3] = { j->pts[d].x, j->pts[d].y, j->pts[d].z };
    float d2 = 0.0f;
    for (int k = 0; k < 3; k++) {
        float o = c[k] < pb->bmin[k] ? pb->bmin[k] - c[k] : c[k] > pb->bmax[k] ? c[k] - pb->bmax[k] : 0.0f;
        d2 += o * o;
    }
    return d2 <= r * r;
}

static void paint_alpha(void* arg, int index) {
    PaintJob* j = arg;
    PaintBlock* k = &j->blocks[index];
    const TexPosBlock* pb = j->pm ? j->pm->blocks[(k->tile * j->pm->bh + k->by) * j->pm->bw + k->bx] : NULL;
    float r = j->b->radius, r2 = r * r;
    for (int i = 0; i < TEX_BLOCK_TEXELS; i++) {
        int x = k->bx * TEX_BLOCK + i % TEX_BLOCK, y = k->by * TEX_BLOCK + i / TEX_BLOCK;
        if (x >= j->width || y >= j->height) continue;
        if (j->decal) {
            float img[4];
            k->alpha[i] = decal_at(j, pb, i, img) ? j->b->opacity * img[3] : 0.0f;
            if (k->alpha[i] > 0.0f) k->texels++, j->hit[0] = 1;
            continue;
        }
        vec3 p = v3(0, 0, 0), n = v3(0, 0, 0);
        float u = 0, v = 0;
        if (j->pm) {
            uint32_t tri;
            float b1, b2;
            if (!texpos_texel(pb, i, &tri, &b1, &b2)) continue;
            p = texgeom_tri_point(j->pm->mesh, tri, b1, b2);
            if (!j->b->backface && j->nrm) n = texgeom_tri_face_normal(j->pm->mesh, tri);
        } else {
            u = (x + 0.5f) / j->width;
            v = (y + 0.5f) / j->height;
        }
        float best = 0.0f;
        for (uint32_t q = 0; q < k->count; q++) {
            uint32_t d = j->list[k->first + q];
            float d2;
            if (j->pm) {
                vec3 o = v3_sub(p, j->pts[d]);
                d2 = v3_dot(o, o);
            } else {
                float du = u - j->uv[2 * d], dv = v - j->uv[2 * d + 1];
                d2 = du * du + dv * dv;
            }
            if (d2 >= r2) continue;
            if (j->pm && !j->b->backface && j->nrm && v3_dot(n, j->nrm[d]) <= 1e-4f) continue;
            float w = j->b->opacity * tk_falloff(sqrtf(d2) / r, j->b->hardness);
            if (w <= 0.0f) continue;
            j->hit[d] = 1;
            if (w > best) best = w;
        }
        k->alpha[i] = best;
        if (best > 0.0f) k->texels++;
    }
}

// The brush's value over the texel by the call's opacity there: texbrush.c's Paint tool (value and coverage), the
// mask's gray for a mask. The block was made writable before.
static void paint_write(void* arg, int index) {
    PaintJob* j = arg;
    const PaintBlock* k = &j->blocks[index];
    if (!k->texels) return;
    for (int ch = 0; ch < TCH_COUNT; ch++) {
        TexPlane* tg = j->target[ch];
        if (!tg) continue;
        TexBlock* blk = tg->blocks[texplane_block_index(tg, k->tile, k->bx, k->by)];
        const float* val = j->v->v[j->mask ? 0 : ch];
        int kind = texchannel_def(ch)->kind;
        // a decal's image gives the base color texel by texel
        bool from_image = j->decal && ch == TCH_BASE_COLOR;
        const TexPosBlock* pb = from_image ? j->pm->blocks[(k->tile * j->pm->bh + k->by) * j->pm->bw + k->bx] : NULL;
        for (int i = 0; i < TEX_BLOCK_TEXELS; i++) {
            float s = k->alpha[i];
            if (s <= 0.0f) continue;
            float bv[4], out[4], img[4];
            if (from_image) {
                if (!decal_at(j, pb, i, img)) continue;
                val = img;
            }
            texblock_fetch(blk, tg->fmt, i, bv);
            if (j->mask) {
                out[0] = out[1] = out[2] = bv[0] + (val[0] - bv[0]) * s;
                out[3] = bv[3];
            } else {
                float ao = s + bv[3] * (1.0f - s);
                for (int q = 0; q < 3; q++) {
                    float cv = kind == TCK_GRAY ? val[0] : val[q];
                    out[q] = ao > 1e-8f ? (cv * s + bv[q] * bv[3] * (1.0f - s)) / ao : cv;
                }
                out[3] = ao;
                if (kind == TCK_NORMAL) {
                    vec3 nn = tk_normal_encode(tk_normal_decode(v3(out[0], out[1], out[2])));
                    out[0] = nn.x;
                    out[1] = nn.y;
                    out[2] = nn.z;
                }
            }
            texblock_store(blk, tg->fmt, i, out);
        }
    }
}

// The targets back to their blocks from before the call.
static void restore_targets(PaintJob* j, TexPlane** before) {
    for (int ch = 0; ch < TCH_COUNT; ch++) {
        if (!j->target[ch] || !before[ch]) continue;
        TexBlock** tmp = j->target[ch]->blocks;
        j->target[ch]->blocks = before[ch]->blocks;
        before[ch]->blocks = tmp;
        float def[4];
        memcpy(def, j->target[ch]->def, sizeof def);
        texplane_set_default(j->target[ch], def); // a new revision: the composite caches look again
    }
}

static int paint_run(PaintJob* j, TexSet* t, TexLayer* l, uint32_t n, McpPaintReport* rep) {
    memset(rep, 0, sizeof *rep);
    if (!n || !(j->b->radius > 0.0f)) return 0;
    j->width = t->width;
    j->height = t->height;
    for (int ch = 0; ch < TCH_COUNT; ch++) {
        bool want = j->mask ? ch == 0 : ((j->v->ch_mask >> ch) & 1u) && t->ch[ch].on;
        if (want) j->target[ch] = texlayer_paint_plane(l, t, j->mask, -1, ch);
        if (want && !j->target[ch]) return -1;
    }
    int bw = (t->width + TEX_BLOCK - 1) / TEX_BLOCK, bh = (t->height + TEX_BLOCK - 1) / TEX_BLOCK;
    int tiles = j->pm ? j->pm->tiles : 1;
    size_t cells = (size_t)bw * bh * tiles;
    int result = -1;
    TexPlane* before[TCH_COUNT] = { 0 };
    float* alpha = NULL;
    size_t pairs = 0;
    j->blocks = calloc(cells, sizeof *j->blocks);
    j->hit = calloc(n, 1);
    if (!j->blocks || !j->hit) goto done;
    // each block's dabs: counted, then listed
    for (size_t cell = 0; cell < cells; cell++) {
        int tile = (int)(cell / ((size_t)bw * bh)), rem = (int)(cell % ((size_t)bw * bh)), by = rem / bw, bx = rem % bw;
        uint32_t count = 0;
        for (uint32_t d = 0; d < n; d++) count += dab_reaches(j, tile, bx, by, d);
        if (!count) continue;
        j->blocks[j->nblocks++] = (PaintBlock){ tile, bx, by, (uint32_t)pairs, count, 0, NULL };
        pairs += count;
    }
    j->list = malloc(sizeof *j->list * (pairs ? pairs : 1));
    alpha = malloc(sizeof *alpha * TEX_BLOCK_TEXELS * (size_t)(j->nblocks ? j->nblocks : 1));
    if (!j->list || !alpha) goto done;
    memset(alpha, 0, sizeof *alpha * TEX_BLOCK_TEXELS * (size_t)j->nblocks);
    for (int i = 0; i < j->nblocks; i++) {
        PaintBlock* k = &j->blocks[i];
        k->alpha = alpha + (size_t)i * TEX_BLOCK_TEXELS;
        uint32_t at = k->first;
        for (uint32_t d = 0; d < n; d++)
            if (dab_reaches(j, k->tile, k->bx, k->by, d)) j->list[at++] = d;
    }
    tl_parallel_for(j->nblocks, paint_alpha, j);
    // every block that gets paint made writable (copy on write) before the first texel
    for (int ch = 0; ch < TCH_COUNT; ch++)
        if (j->target[ch] && !(before[ch] = texplane_copy(j->target[ch]))) goto done;
    for (int i = 0; i < j->nblocks; i++) {
        const PaintBlock* k = &j->blocks[i];
        if (!k->texels) continue;
        for (int ch = 0; ch < TCH_COUNT; ch++)
            if (j->target[ch] && !texplane_block_write(j->target[ch], k->tile, k->bx, k->by)) {
                restore_targets(j, before);
                goto done;
            }
        rep->texels += k->texels;
        rep->blocks++;
    }
    tl_parallel_for(j->nblocks, paint_write, j);
    for (uint32_t d = 0; d < n; d++) rep->missed += !j->hit[d];
    result = 0;
done:
    if (result) memset(rep, 0, sizeof *rep);
    for (int ch = 0; ch < TCH_COUNT; ch++) texplane_free(before[ch]);
    free(alpha);
    free(j->list);
    free(j->blocks);
    free(j->hit);
    return result;
}

int mcp_paint_uv(TexSet* t, TexLayer* l, bool mask, const float* uv, uint32_t n, const McpPaintBrush* b,
                 const McpPaintValues* v, McpPaintReport* rep) {
    PaintJob j;
    memset(&j, 0, sizeof j);
    j.uv = uv;
    j.b = b;
    j.v = v;
    j.mask = mask;
    return paint_run(&j, t, l, n, rep);
}

int mcp_paint_surface(TexSet* t, TexLayer* l, bool mask, const TexPosMap* pm, const vec3* pts, const vec3* nrm,
                      uint32_t n, const McpPaintBrush* b, const McpPaintValues* v, McpPaintReport* rep) {
    if (!pm || pm->width != t->width || pm->height != t->height || pm->tiles != t->tile_count) {
        memset(rep, 0, sizeof *rep);
        return -1;
    }
    PaintJob j;
    memset(&j, 0, sizeof j);
    j.pm = pm;
    j.pts = pts;
    j.nrm = nrm;
    j.b = b;
    j.v = v;
    j.mask = mask;
    return paint_run(&j, t, l, n, rep);
}

// --- Decals -----------------------------------------------------------------------------------------------------------

void mcp_raster_free(McpRaster* r) {
    free(r->rgba);
    memset(r, 0, sizeof *r);
}

int mcp_paint_decal(TexSet* t, TexLayer* l, const TexPosMap* pm, const McpDecal* d, float opacity, const McpPaintValues* v,
                    McpPaintReport* rep) {
    memset(rep, 0, sizeof *rep);
    if (!pm || pm->width != t->width || pm->height != t->height || pm->tiles != t->tile_count || !d->img || !d->img->rgba ||
        d->img->w < 1 || d->img->h < 1 || !(d->width > 0.0f) || !(d->height > 0.0f) || !(v3_len(d->normal) > 1e-8f))
        return -1;
    PaintJob j;
    memset(&j, 0, sizeof j);
    McpPaintBrush b = { 1.0f, 1.0f, opacity, false };
    j.pm = pm;
    j.b = &b;
    j.v = v;
    j.decal = d;
    j.depth = d->depth > 0.0f ? d->depth : 0.25f * fminf(d->width, d->height);
    j.out_n = v3_norm(d->normal);
    vec3 up = v3_sub(d->up, v3_scale(j.out_n, v3_dot(d->up, j.out_n)));
    if (!(v3_len(up) > 1e-5f)) { // none, or along the normal: the mesh's +Z, or +Y
        vec3 ref = fabsf(j.out_n.z) < 0.999f ? v3(0, 0, 1) : v3(0, 1, 0);
        up = v3_sub(ref, v3_scale(j.out_n, v3_dot(ref, j.out_n)));
    }
    j.up = v3_norm(up);
    j.right = v3_cross(j.up, j.out_n); // the right of whoever looks along -normal with up above
    return paint_run(&j, t, l, 1, rep);
}

static uint32_t png_u32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

// The pixels an inline PNG says it has, checked before the decoder allocates for them: one IHDR, the first chunk (the
// chunks are walked as png_decode_rgba walks them, which takes the last IHDR it meets).
static bool png_header_ok(const uint8_t* d, size_t len, uint32_t* w, uint32_t* h) {
    if (len < 33 || png_u32(d + 8) != 13 || memcmp(d + 12, "IHDR", 4) != 0) return false;
    *w = png_u32(d + 16);
    *h = png_u32(d + 20);
    for (size_t pos = 33; pos + 12 <= len;) {
        uint32_t n = png_u32(d + pos);
        if (n > len - pos - 12) break;
        if (memcmp(d + pos + 4, "IHDR", 4) == 0) return false;
        if (memcmp(d + pos + 4, "IEND", 4) == 0) break;
        pos += 12 + (size_t)n;
    }
    return *w && *h;
}

bool mcp_arg_png(McpCall* c, const char* key, McpRaster* out) {
    memset(out, 0, sizeof *out);
    const JsonValue* v = mcp_arg(c, key);
    if (!v || v->type != JSON_STRING || !v->str[0]) {
        mcp_fail(c, "\"%s\" is the bytes of a PNG file as base64", key);
        return false;
    }
    const char* s = v->str;
    if (strncmp(s, "data:image/png;base64,", 22) == 0) s += 22;
    size_t n = strlen(s);
    // 4 characters per 3 bytes, with room for line breaks
    size_t most = (MCP_DECAL_MAX_PNG + 2) / 3 * 4;
    if (n > most + most / 32) {
        mcp_fail(c, "\"%s\" is too long: a PNG of at most %u MB (make the image smaller)", key, MCP_DECAL_MAX_PNG >> 20);
        return false;
    }
    bool clean = true; // the decoder skips what is not base64: a path or a URL must not get that far
    for (size_t i = 0; i < n && clean; i++) {
        char ch = s[i];
        clean = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '+' || ch == '/' ||
                ch == '=' || ch == '-' || ch == '_' || ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t';
    }
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    size_t len = 0;
    uint8_t* data = clean ? gltf_base64_decode(s, n, &len) : NULL;
    if (clean && !data) {
        mcp_fail(c, "out of memory reading the PNG");
        return false;
    }
    if (!data || len < 8 || memcmp(data, sig, 8) != 0) {
        char start[17] = "";
        for (int i = 0; i < 16 && v->str[i]; i++)
            start[i] = (unsigned char)v->str[i] >= 32 && (unsigned char)v->str[i] < 127 ? v->str[i] : '?';
        free(data);
        mcp_fail(c, "\"%s\" is not a PNG (it starts with \"%s\"): send the file's bytes as base64 (a path or a URL is never read)",
                 key, start);
        return false;
    }
    uint32_t w = 0, h = 0;
    if (len > MCP_DECAL_MAX_PNG) {
        mcp_fail(c, "the PNG of \"%s\" has more than %u MB: make the image smaller", key, MCP_DECAL_MAX_PNG >> 20);
    } else if (!png_header_ok(data, len, &w, &h)) {
        mcp_fail(c, "\"%s\" is a damaged PNG (its IHDR header is missing, repeated or empty)", key);
    } else if (w > MCP_DECAL_MAX_PIXELS || h > MCP_DECAL_MAX_PIXELS || (uint64_t)w * h > MCP_DECAL_MAX_PIXELS) {
        mcp_fail(c, "the PNG of \"%s\" is %u x %u pixels: at most %d pixels in all (2048 x 2048); make the image smaller", key, w, h,
                 MCP_DECAL_MAX_PIXELS);
    } else {
        char err[160] = "";
        int rw = 0, rh = 0;
        out->rgba = png_decode_rgba(data, len, &rw, &rh, err, sizeof err);
        if (out->rgba && (uint32_t)rw == w && (uint32_t)rh == h) {
            out->w = rw;
            out->h = rh;
        } else {
            mcp_raster_free(out);
            mcp_fail(c, "\"%s\" is a damaged or unsupported PNG (it could not be decoded): export it again as an RGBA PNG", key);
        }
    }
    free(data);
    return out->rgba != NULL;
}

// --- Text -------------------------------------------------------------------------------------------------------------

#define TEXT_SAMPLES 4        // per pixel side
#define TEXT_CURVE_STEPS 12
#define TEXT_MAX_CROSSINGS (8u << 20)
#define TEXT_NO_FONT "no system font: send the inscription as png_base64"

// The outlines of `text` (em of 1) as a temporary curve, and their box (x0 > x1: no outline). True: curve_free it.
static bool text_outlines(const char* text, Curve* cu, float box[4]) {
    TextData td;
    text3d_defaults(&td);
    snprintf(td.text, sizeof td.text, "%s", text);
    td.align = TEXT_ALIGN_CENTER;
    curve_reset(cu);
    char err[128] = "";
    if (!text3d_set(cu, &td, err, sizeof err)) {
        curve_free(cu);
        return false;
    }
    box[0] = box[1] = 1e30f;
    box[2] = box[3] = -1e30f;
    for (int s = 0; s < cu->spline_count; s++) {
        int n = spline_eval_points(&cu->splines[s], TEXT_CURVE_STEPS, NULL, 0, NULL);
        vec3* pts = n > 0 ? malloc(sizeof *pts * (size_t)n) : NULL;
        n = pts ? spline_eval_points(&cu->splines[s], TEXT_CURVE_STEPS, pts, n, NULL) : 0;
        for (int i = 0; i < n; i++) {
            box[0] = fminf(box[0], pts[i].x), box[1] = fminf(box[1], pts[i].y);
            box[2] = fmaxf(box[2], pts[i].x), box[3] = fmaxf(box[3], pts[i].y);
        }
        free(pts);
    }
    return true;
}

typedef struct Crossing {
    int row;
    float x;
    int dir; // +1 the outline goes down the picture there, -1 up
} Crossing;

static int crossing_cmp(const void* a, const void* b) {
    const Crossing *p = a, *q = b;
    if (p->row != q->row) return p->row - q->row;
    return p->x < q->x ? -1 : p->x > q->x;
}

bool mcp_text_raster(const char* utf8, int height_px, const float color[4], const float bg[4], int pad, McpRaster* out,
                     char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    size_t bytes = utf8 ? strlen(utf8) : 0;
    if (!bytes || bytes > MCP_TEXT_MAX_BYTES || height_px < 1 || height_px > MCP_TEXT_MAX_HEIGHT || pad < 0 ||
        pad > MCP_TEXT_MAX_HEIGHT) {
        snprintf(err, err_cap, "the text has 1 to %d bytes of UTF-8, height_px 1 to %d and pad 0 to %d", MCP_TEXT_MAX_BYTES,
                 MCP_TEXT_MAX_HEIGHT, MCP_TEXT_MAX_HEIGHT);
        return false;
    }
    int lines = 1;
    for (const char* p = utf8; *p; p++) lines += *p == '\n';
    // the font's line height, and where a line's ink sits in it, from reference letters (an accent and a descender)
    Curve cu;
    float one[4], two[4], text[4];
    if (!text3d_default_font()[0] || !text_outlines("\xC3\x89g|", &cu, one)) {
        snprintf(err, err_cap, TEXT_NO_FONT);
        return false;
    }
    curve_free(&cu);
    if (!text_outlines("\xC3\x89g|\n\xC3\x89g|", &cu, two)) {
        snprintf(err, err_cap, TEXT_NO_FONT);
        return false;
    }
    curve_free(&cu);
    float line = (two[3] - two[1]) - (one[3] - one[1]);
    if (!(one[3] > one[1]) || !(line > 0.01f)) {
        snprintf(err, err_cap, TEXT_NO_FONT);
        return false;
    }
    if (!text_outlines(utf8, &cu, text)) {
        snprintf(err, err_cap, "the text could not be built (out of memory)");
        return false;
    }
    bool ok = false;
    Crossing* cross = NULL;
    uint16_t* cover = NULL;
    vec3* pts = NULL;
    size_t count = 0, cap = 0;
    if (!(text[2] > text[0] && text[3] > text[1])) {
        snprintf(err, err_cap, "the text has nothing to draw (spaces only, or characters the system's font does not have)");
        goto done;
    }
    double scale = (double)height_px / line;
    double top = (one[3] + one[1]) * 0.5 + line * 0.5, bottom = top - (double)line * lines;
    if (text[3] > top) top = text[3]; // ink past its line's slot is not cut
    if (text[1] < bottom) bottom = text[1];
    double fw = ceil((text[2] - text[0]) * scale) + 2.0 * pad, fh = ceil((top - bottom) * scale - 1e-3) + 2.0 * pad;
    if (fw < 1.0) fw = 1.0;
    if (fh < 1.0) fh = 1.0;
    if (!(fw * fh <= (double)MCP_DECAL_MAX_PIXELS)) {
        snprintf(err, err_cap,
                 "the text would be %.0f x %.0f pixels, at most %d in all (2048 x 2048): use a smaller height_px or less text", fw,
                 fh, MCP_DECAL_MAX_PIXELS);
        goto done;
    }
    int w = (int)fw, h = (int)fh, rows = h * TEXT_SAMPLES;
    // where every outline crosses the centers of the sample rows, then filled by the non-zero rule: a font's holes run
    // the other way round from their outline, and outlines that overlap (two glyphs, an accent) fill as their union
    for (int s = 0; s < cu.spline_count; s++) {
        int n = spline_eval_points(&cu.splines[s], TEXT_CURVE_STEPS, NULL, 0, NULL);
        if (n < 3) continue;
        free(pts);
        pts = malloc(sizeof *pts * (size_t)n);
        if (!pts) goto no_memory;
        n = spline_eval_points(&cu.splines[s], TEXT_CURVE_STEPS, pts, n, NULL);
        for (int i = 0; i < n; i++) {
            const vec3 a = pts[i], b = pts[(i + 1) % n];
            double ax = ((a.x - text[0]) * scale + pad) * TEXT_SAMPLES, ay = ((top - a.y) * scale + pad) * TEXT_SAMPLES;
            double bx = ((b.x - text[0]) * scale + pad) * TEXT_SAMPLES, by = ((top - b.y) * scale + pad) * TEXT_SAMPLES;
            if (ay == by) continue;
            double lo = ay < by ? ay : by, hi = ay < by ? by : ay;
            int r0 = (int)ceil(lo - 0.5), r1 = (int)ceil(hi - 0.5); // rows with lo <= r + 0.5 < hi
            if (r0 < 0) r0 = 0;
            if (r1 > rows) r1 = rows;
            for (int r = r0; r < r1; r++) {
                if (count == cap) {
                    size_t grown = cap ? cap * 2 : 4096;
                    Crossing* q = grown <= TEXT_MAX_CROSSINGS ? realloc(cross, sizeof *q * grown) : NULL;
                    if (!q) goto no_memory;
                    cross = q;
                    cap = grown;
                }
                cross[count++] = (Crossing){ r, (float)(ax + (bx - ax) * ((r + 0.5 - ay) / (by - ay))), by > ay ? 1 : -1 };
            }
        }
    }
    if (count) qsort(cross, count, sizeof *cross, crossing_cmp);
    cover = calloc((size_t)w * h, sizeof *cover);
    out->rgba = malloc((size_t)w * h * 4);
    if (!cover || !out->rgba) goto no_memory;
    int winding = 0;
    for (size_t i = 0; i + 1 < count; i++) { // the span from a crossing to the next one of its row
        winding += cross[i].dir;
        if (cross[i].row != cross[i + 1].row) {
            winding = 0;
            continue;
        }
        if (!winding) continue;
        int s0 = (int)ceilf(cross[i].x - 0.5f), s1 = (int)ceilf(cross[i + 1].x - 0.5f);
        if (s0 < 0) s0 = 0;
        if (s1 > w * TEXT_SAMPLES) s1 = w * TEXT_SAMPLES;
        uint16_t* at = cover + (size_t)(cross[i].row / TEXT_SAMPLES) * w;
        for (int x = s0; x < s1; x++) at[x / TEXT_SAMPLES]++;
    }
    for (size_t i = 0; i < (size_t)w * h; i++) {
        float a = fminf(cover[i] / (float)(TEXT_SAMPLES * TEXT_SAMPLES), 1.0f) * color[3];
        float under = bg[3] * (1.0f - a), total = a + under;
        for (int q = 0; q < 3; q++) {
            float cv = total > 1e-6f ? (color[q] * a + bg[q] * under) / total : color[q];
            out->rgba[4 * i + q] = (uint8_t)(fminf(fmaxf(cv, 0.0f), 1.0f) * 255.0f + 0.5f);
        }
        out->rgba[4 * i + 3] = (uint8_t)(fminf(fmaxf(total, 0.0f), 1.0f) * 255.0f + 0.5f);
    }
    out->w = w;
    out->h = h;
    ok = true;
    goto done;
no_memory:
    snprintf(err, err_cap, "too much text for one picture (or out of memory): use less text or a smaller height_px");
done:
    if (!ok) mcp_raster_free(out);
    free(pts);
    free(cross);
    free(cover);
    curve_free(&cu);
    return ok;
}

// --- Reading a set ----------------------------------------------------------------------------------------------------

void mcp_tex_stats(const uint8_t* rgba, int w, int h, const TexPosMap* pm, McpTexStats* out) {
    memset(out, 0, sizeof *out);
    double sum[4] = { 0 };
    uint8_t lo[4] = { 255, 255, 255, 255 }, hi[4] = { 0 };
    size_t n = 0;
    for (int y = 0; y < h; y++) // y from the bottom (the position map's rows); the picture's first row is the top
        for (int x = 0; x < w; x++) {
            if (pm) {
                const TexPosBlock* b = pm->blocks[(y / TEX_BLOCK) * pm->bw + x / TEX_BLOCK];
                if (!b || b->tri[(y % TEX_BLOCK) * TEX_BLOCK + x % TEX_BLOCK] == TEXPOS_NONE) continue;
            }
            const uint8_t* p = rgba + ((size_t)(h - 1 - y) * w + x) * 4;
            for (int k = 0; k < 4; k++) {
                sum[k] += p[k];
                if (p[k] < lo[k]) lo[k] = p[k];
                if (p[k] > hi[k]) hi[k] = p[k];
            }
            n++;
        }
    if (!n) return;
    for (int k = 0; k < 4; k++) {
        out->mean[k] = (float)(sum[k] / (255.0 * (double)n));
        out->min[k] = lo[k] / 255.0f;
        out->max[k] = hi[k] / 255.0f;
    }
    out->covered = pm ? (float)((double)n / ((double)w * h)) : 0.0f;
}
